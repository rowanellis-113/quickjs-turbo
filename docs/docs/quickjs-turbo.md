---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.9

QuickJS-Turbo ships zero-JIT (`0 RWX`) native interpreter backends for Linux x86-64, Linux ARM64, Android `arm64-v8a` (`ANDROID_ARM64`), Windows x64, macOS x86-64/ARM64, and iOS/iPadOS (`MACOS_ARM64` / `MACOS_X86_64`), plus portable C builds for other Android ABIs (`armeabi-v7a`, `x86_64`, `x86`), Debug, and sanitizers. The public C API uses QuickJS-NG 0.17.0 at revision `7b5f588e0f`. [Release SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)

## Build and embed

Build from the `vm` directory with CMake 3.20 or later. Installed SDKs export the CMake target `quickjs-turbo::qjs`. The Chrome DevTools inspector is optional and defaults to off.

```sh
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo
```

[Build and embedding guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/architecture/common/BUILDING.txt) · [Apple CMake guide (macOS / iOS / iPadOS)](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [Inspector guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/architecture/common/CDP-DEBUGGING.md)

## Runtime and performance changes in turbo.9

- **Cross-platform Web Framework & Modern-JS Fast-Path Parity (Waves F1–F11 + L1–L3)**: shape-cached `JSON.stringify` with direct ISO-8601 `Date` serialization and single-attempt decline (`10.75×–15.11×` faster on mixed-Date payloads vs `turbo.8`, `3.42×–4.32×` faster than Node `--jitless`), native `#private`/brand/`OP_define_field` O(1) `JS_IC_TRANSITION` & 5-byte `OP_fclosure` fast leaves, pure-ASM `charCodeAt` & `Math.imul`, `new Array(n)`/`Map`/`Set`/`Proxy` & bytecode `for..of` fusion, `Reflect.apply` / `BoundFunction` / `Object.create(null)` quota-gated inline slots, template/rope 128 B/256 B pre-growth, and `JS_TAG_STRING_ROPE` prototype property loads across `WIN_X86_64`, `LINUX_X86_64`, `MACOS_X86_64`, and `LINUX_AARCH64`.
- **JetStream-17 & Web Framework gains**: JetStream-17 body time drops **-2.17% to -4.83%** across all five measured cohorts (`127.30 ms` Linux x86-64, `204.57 ms` Graviton2 ARM64, `137.31 ms` Windows MSVC `/MT`, `127.07 ms` Windows MinGW, `151.05 ms` Intel macOS x86-64). Real-world 6-endpoint Web Framework Orders API throughput rises **+35.39%** on Linux x86-64, **+61.33%** on Windows MSVC `/MT`, and **+52.48%** on Windows MinGW vs `turbo.8`.
- **Capsid Stage 1 embedder hardening & inherited memory reductions**: safe `JS_NewArrayBuffer` / embedder API guards alongside `turbo.8`'s shared immutable source slabs (`-51.5%` to `-58.7%` compile heap), `QJS_REALM_ISOLATION=ON` default, and extended RegExp capture encoding.

## Performance

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,376.5 | 36.08 | 127.30 | 171.8 |
| Linux ARM64 | 1,364.4 | 57.35 | 204.57 | 172.5 |
| Android `arm64-v8a` *(Graviton2 static Bionic, no Node)* | 1,305.8 | 58.98 | 226.40 | 173.1 |
| Windows x64 MSVC | 2,208.7 | 38.72 | 137.31 | 204.5 |
| Windows x64 MinGW | 2,342.6 | 36.75 | 127.07 | 204.6 |
| macOS x86-64 (i5-7360U) | 2,034.8 | 43.68 | 151.05 | 179.6 |
| macOS ARM64 (Apple M1) | 3,402.0 | 21.55 | 80.28 | 178.9 |

The December 5, 2026 measurements compare six configurations on each host (`turbo.9` default and density, `turbo.8`, stock QuickJS-NG `0.17.0`, Bellard QuickJS `2026-06-04`, and Node `24.13.0 --jitless`). On Windows MSVC, stock NG completed 16 of 17 JetStream cases at its default stack limit; the report includes a separate 2 MiB comparison (Turbo 137.49 ms vs NG 286.50 ms). [Per-workload results, methods and binary hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/benchmarks/turbo.9/BENCHMARK-turbo.9.md) · [Audit summary](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/benchmarks/turbo.9/AUDIT-SUMMARY-turbo.9.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)
