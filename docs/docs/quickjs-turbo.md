---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.11

QuickJS-Turbo ships zero-JIT (`0 RWX`) native interpreter backends for Linux x86-64, Linux ARM64, Android `arm64-v8a` (`ANDROID_ARM64`), Windows x64, macOS x86-64/ARM64 (`MACOS_ARM64`), and WebAssembly `wasm32` (`WASM32_TURBO` for WASI & Emscripten), plus portable C fallback builds for other Android ABIs (`armeabi-v7a`, `x86_64`, `x86`), Debug, shared libraries, and TSan/MSan (native ASM VMs support ASan/UBSan + `QJS_ASAN_POISON_ARENA=ON` via `-DQJS_SANITIZE_NATIVE_VM=ON`, and `WASM32_TURBO` runs UBSan-trap directly under `AUTO`). The public C API uses QuickJS-NG 0.17.0 at revision `7b5f588e0f`. [Release SDKs and checksums (`v0.17.0-turbo.11`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.11) · [Release notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.17.0-turbo.11.md)

## Build and embed

Run immediately with the multi-arch GHCR Docker image (`linux/amd64` + `linux/arm64`, built-in Chrome DevTools inspector), or build from the `vm` directory with CMake 3.20 or later. Installed SDKs export the CMake target `quickjs-turbo::qjs`. The Chrome DevTools inspector defaults to on in the Docker image and opt-in (`-DQJS_DEBUGGER=ON`) in source/SDK builds.

```sh
# Zero-setup multi-arch Docker image (POSIX shells & Windows PowerShell)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Or build from source
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo
```

[Build and embedding guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32_TURBO guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [Inspector guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Documentation index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## What's new in v0.17.0-turbo.11

- **Multi-arch GHCR runtime Docker image (`linux/amd64` & `linux/arm64`)**: distroless native ASM VM container with `qjs`, `qjsc`, `tzdata`, and built-in Chrome DevTools inspector (`-p 127.0.0.1:9229:9229`), automatically tagged and anonymously verified by `release.yml`.
- **Native Turbo VM & Hybrid GC sanitizer coverage (#14)**: `-DQJS_SANITIZE_NATIVE_VM=ON` + `-DQJS_ASAN_POISON_ARENA=ON` on `LINUX_X86_64`, `LINUX_AARCH64`, and `MACOS_ARM64`, `ANDROID_ARM64` & `WASM32_TURBO` UBSan-trap, `LINUX_X86_64` Valgrind Memcheck nightly smoke, `fuzz_gc_graph`, and scheduled native ASan+UBSan Test262.
- **Wave 1–8B runtime optimizations, 100 npm suite & WASI CDP (#13)**: direct-frame getters/`JS_IC_SETTER`, `rt->fast_pools`, dense Array/RegExp/string fast paths, RegExp recovery (`+0.82%` V8-v7 score / `−11.55%` Air steady-state in Linux x86-64 paired checks vs `turbo.10`), 100-package Real-World JS harness, and Round-4 WASI CDP bridge hardening.
- **Security, correctness & packaging audit closures**: fixed `JS_ReadModule` double-`js_dup` leak and 4-table OOM cleanup order, `WASM32_TURBO` accessor arena fallback, zero-alloc CDP destroy dispatch, locale-independent JSON `js_atod`, ARM64 `-mbranch-protection` ASM forwarding, and relocatable multi-platform `pkg-config`.

## Runtime and performance changes (turbo.9 baseline)

- **Cross-platform Web Framework & Modern-JS Fast-Path Parity (Waves F1–F11 + L1–L3)**: shape-cached `JSON.stringify` with direct ISO-8601 `Date` serialization and single-attempt decline (`10.75×–15.11×` faster on mixed-Date payloads vs `turbo.8`, `3.42×–4.32×` faster than Node `--jitless`), native `#private`/brand/`OP_define_field` O(1) `JS_IC_TRANSITION` & 5-byte `OP_fclosure` fast leaves, pure-ASM `charCodeAt` & `Math.imul`, `new Array(n)`/`Map`/`Set`/`Proxy` & bytecode `for..of` fusion, `Reflect.apply` / `BoundFunction` / `Object.create(null)` quota-gated inline slots, template/rope 128 B/256 B pre-growth, and `JS_TAG_STRING_ROPE` prototype property loads across `WIN_X86_64`, `LINUX_X86_64`, `MACOS_X86_64`, `LINUX_AARCH64`, `MACOS_ARM64`, and `ANDROID_ARM64`.
- **JetStream-17 & Web Framework gains**: JetStream-17 body time drops **-2.44% to -4.83%** across all five cohorts with same-session `turbo.8` baselines (`128.66 ms` Linux x86-64, `205.29 ms` Graviton2 ARM64, `137.31 ms` Windows MSVC `/MT`, `129.77 ms` Windows MinGW, `153.20 ms` Intel macOS x86-64), while the native `MACOS_ARM64` backend reaches `79.91 ms` on Apple M1. Real-world 6-endpoint Web Framework Orders API throughput rises **+35.39%** on Linux x86-64, **+61.33%** on Windows MSVC `/MT`, and **+52.48%** on Windows MinGW vs `turbo.8`.
- **Capsid Stage 1 embedder hardening & inherited memory reductions**: safe `JS_NewArrayBuffer` / embedder API guards alongside `turbo.8`'s shared immutable source slabs (`-51.5%` to `-58.7%` compile heap), `QJS_REALM_ISOLATION=ON` default, and extended RegExp capture encoding.

## Performance

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`6508eeea`) | 2,425.6 | 35.25 | 124.74 | 172.0 |
| Linux ARM64 (`6508eeea`) | 1,359.0 | 55.23 | 206.54 | 171.7 |
| Android `arm64-v8a` *(`6508eeea`, Graviton2 static Bionic NDK r27c API 29, no Node)* | 1,322.6 | 50.45 | 224.87 | 173.2 |
| Windows x64 MSVC `/MT` (`6508eeea`) | 2,253.0 | 38.29 | 132.83 | 204.6 |
| Windows x64 MinGW (`6508eeea`) | 2,336.6 | 36.57 | 127.10 | 205.3 |
| macOS x86-64 (i5-7360U, `6508eeea`) | 2,060.6 | 44.52 | 148.57 | 179.5 |
| macOS ARM64 (Apple M1, `dd01b293`) | 3,405.2 | 21.46 | 80.63 | 162.3 |
| WebAssembly `wasm32` *(`6508eeea`, WASI / Node v24)* | 1,298.0 | 8,341.4 *(total)* | 158.30 *(JS-11)* | 95.2 *(linear)* |

The December 9–10, 2026 `v0.17.0-turbo.11` cohorts (`6508eeea` across Linux x86-64, Linux ARM64, Android `arm64-v8a`, Windows MSVC `/MT`, Windows MinGW, Intel macOS x86-64, WebAssembly `wasm32`, and the 100-package Real-World npm corpus; plus Apple M1 `dd01b293` locked to Performance cores with `−16.2 MiB` V8 peak RSS reduction) compare up to six configurations on each host (`turbo.11` default and density, `turbo.10` where applicable, stock QuickJS-NG `0.17.0`, Bellard QuickJS `2026-06-04`, and Node `--jitless`), cutting JetStream-17 body time **-0.47% to -3.58%** across all five `turbo.10`-paired same-host cohorts (`124.74 ms` Linux x86-64, `206.54 ms` Graviton2 ARM64, `132.83 ms` Windows MSVC `/MT`, `127.10 ms` Windows MinGW, `148.57 ms` Intel macOS x86-64) while Apple M1 reaches `3,405.2` V8-v7 (`162.3 MiB` peak RSS) and `80.63 ms` JetStream-17 (`101.1%` vs Node `--jitless`). [Per-workload results, methods and binary hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.11/BENCHMARK-turbo.11.md) · [Audit summary](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.11/AUDIT-SUMMARY-turbo.11.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly (`WASM32_TURBO`)

Zero-shadow-stack Hot-Core Split-Loop (`0 $__stack_pointer`, `167+1` calls) + 256 KiB BSS arena (`_Thread_local` under atomics) + zero-flag V8 TurboFan OSR for WASI & Emscripten (`wasi-sdk-34`, 2 MiB stack, commit `6508eeea`):

| Engine | V8-v7 (Node/WT) ↑ | JS-11 ms (Node/WT) ↓ | `-Oz`+gz ↓ | Linear Peak (V8/JSON) ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,298.0 / 1,073.0** | **158.30 / 177.23** | **513.0 KiB** | **95.25 / 70.88 MiB** |
| PORTABLE | 1,197.0 / 951.0 | 165.81 / 192.37 | 499.2 KiB | 95.00 / 70.62 MiB |
| Bellard 260604 | 940.0 / 802.0 | 214.03 / 244.05 | 316.9 KiB\* | 127.81 / 67.88 MiB |
| QuickJS-NG 0.17 | 935.0 / 764.0 | 229.22 / 259.49 | 381.8 KiB | 94.81 / 80.00 MiB |

- **Speed**: **1.39×–1.46×** vs NG · **1.34×–1.38×** vs Bellard · **1.08×–1.13×** V8-v7 vs `PORTABLE`
- **Footprint**: **`+13.7 KiB` (`+2.8%`)** `-Oz`+gz · **`+4` pages (`+0.25 MiB`)** linear peak vs `PORTABLE` (exact 64 KiB pages across all 8 workloads)
- **Downgrade & Pregen**: `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro / zero-Python Pregen) → `PORTABLE` (`*` minimal runner)

[Architecture & build guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.10/wasm32-wasi.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)
