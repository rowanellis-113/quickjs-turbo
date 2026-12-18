# ⚡ QuickJS-Turbo (`vm/` Overlay & Build Guide)

## Overview

`vm/` contains all **QuickJS-Turbo** optimizations, native register-frame VMs,
zero-spill native CVM coroutine executors, Tier-5 VA constructor compilers,
specialized builtins, ABI contracts, CMake build rules, tests, and architecture
documentation layered cleanly over unmodified QuickJS-NG `0.18.0` (`d7215b0ad3`).

See the repository root [README](../README.md) for the project overview and embedding quick start.

## [v0.18.0-turbo.4](docs/releases/v0.18.0-turbo.4.md)

Custom allocators can opt in to fast value pools. See the [production guide](docs/architecture/common/PRODUCTION.md) for the effect of memory limits and how to reclaim idle caches.

[Release SDKs (`v0.18.0-turbo.4`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.4) · [Release notes](docs/releases/v0.18.0-turbo.4.md)

## Eight-platform measurements for `v0.18.0-turbo.3`

On Linux x86-64 (`60cf9195`), `v0.18.0-turbo.3` scored **2,433.0** on V8-v7 (**105.4% of Node v24.13.0 --jitless**, **1.70× Bellard QuickJS 2026-06-04**, **2.09× Stock QuickJS-NG 0.18.0**), led Node `--jitless` on micro56 (**35.54** vs **38.58 ns/op**, **1.086×**), and measured **-0.60%** on JetStream-17 body time vs `turbo.2` (**124.08** vs **124.82 ms**).

[Eight-platform benchmarks](docs/benchmarks/turbo.3/BENCHMARK-turbo.3.md) · [Audit summary](docs/benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md)

## Getting Started

The 19 pinned upstream source files at the repository root retain their original hashes. The
product configuration (`-S vm`) automatically selects the native register-frame
ASM VM on supported platforms via `-DQJS_FRAME_BACKEND=AUTO`:

- **Linux `x86-64`** (`LINUX_X86_64`, `glibc` & `musl`, GCC 13/14+, native ASM VM + CET-IBT `endbr64` CVM)
- **macOS `x86-64`** (`MACOS_X86_64`, Apple Clang 15+, Mach-O ASM VM + CVM, full DWARF CFI + Clang `indirectbr` spill tuning)
- **macOS `ARM64` & Apple Targets** (`MACOS_ARM64`, Apple Clang 14+, Mach-O `161`-opcode ASM VM + CVM + Tier-5 VA constructors, iOS/tvOS/visionOS XCFramework)
- **Windows `x86-64`** (`WIN_X86_64`, MSVC / `clang-cl` + `ml64` with zero GNU binutils, or MinGW GCC 13+ with native PE TLS)
- **Linux `ARM64`** (`LINUX_AARCH64`, `glibc` & `musl`, GCC 13/14+, `161` native opcodes + zero-spill AArch64 CVM + Tier-5 VA constructors)
- **Android `arm64-v8a`** (`ANDROID_ARM64`, Android NDK Clang + Bionic, PIC-safe TLS, zero `x18`, 16 KB ELF alignment, `161` native opcodes + CVM + Tier-5 VA constructors; `armeabi-v7a`/`x86_64`/`x86` auto-route to `PORTABLE` C + full Turbo overlays)
- **WebAssembly `wasm32`** (`WASM32_TURBO`, `wasi-sdk` / Emscripten, zero-shadow-stack Hot-Core Split-Loop, 256 KiB BSS In-Loop Arena, zero-flag V8 TurboFan OSR, Python-free Pregen, and compile-time `PORTABLE` downgrade via `-DQJS_WASM_TAILCALL=OFF` or `-DQJS_WASM_TAILCALL=0`)
- **`PORTABLE` fallback**: auto-selected on non-`arm64-v8a` Android ABIs, Debug builds without `-DNDEBUG`, single-pass universal/fat builds, shared builds, TSan/MSan (or ASan/UBSan without `-DQJS_SANITIZE_NATIVE_VM=ON`, except `WASM32_TURBO` UBSan-trap which stays native under `AUTO`), and `FORCE_GC_AT_MALLOC`. Native ASM VMs support ASan/UBSan + `QJS_ASAN_POISON_ARENA=ON` with `-DQJS_SANITIZE_NATIVE_VM=ON` (see [STABILITY-TESTING.md](docs/architecture/common/STABILITY-TESTING.md)).

Embedders can link `quickjs-turbo::qjs` (with local host-LTO isolation and
`add_subdirectory()` support), configure density/IC behavior via `quickjs-turbo.h`
(`JS_PurgePropertyIC`), and export Python-free offline assembly bundles with
`QJS_USE_PREGEN_ASM`. See [OPTIMIZATIONS.md](docs/architecture/common/OPTIMIZATIONS.md),
[HYBRID-GC.md](docs/architecture/common/HYBRID-GC.md), and
[ABI-AND-BASELINE-JIT.md](docs/architecture/common/ABI-AND-BASELINE-JIT.md).

### Realm and RegExp compatibility

With the default `QJS_REALM_ISOLATION=ON`, Promise reaction jobs use their
handler's Realm and callbacks created by `JS_NewCFunctionData` use their
creation context. Embedders that depend on the caller context can configure
`-DQJS_REALM_ISOLATION=OFF`. A pre-generated bundle and its consumer must use
the same setting. Released bundles predating this option use `OFF`.

RegExp literals with up to 254 explicit capture groups retain their v29
encoding and can be exchanged with earlier QuickJS-Turbo builds. Patterns
with 255 to 65,535 groups use the extended representation and require an
updated reader. Group zero represents the whole match in both formats.

To list changes to pinned sources and native owners during a port, run
`python vm/ci/guard_vm_integration.py --range main..HEAD`. Add `--check` to
make protected-file changes fail the command.

### Windows x86-64 (`WIN_X86_64`)

```powershell
cmake -S vm -B build/win-x86_64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO -DQJS_PROPERTY_IC=ON
cmake --build build/win-x86_64 --parallel

# Static CRT (/MT, zero VC++ redistributable runtime DLLs):
cmake -S vm -B build/win-msvc-mt -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build/win-msvc-mt --parallel
```

See [WIN-X86-64.md](docs/architecture/x86/win64/WIN-X86-64.md) for ABI, SEH unwind, `/MT` PE import checks, and benchmarks.

### Linux x86-64 (`LINUX_X86_64`)

```sh
bash vm/tools/x86/linux/build/product-linux.sh build/linux-native out/sdk-linux-native
QJS_EXPERIMENT_ALLOCATOR=512 ./out/sdk-linux-native/bin/qjs -e 'print(1 + 2)'
```

See [LINUX-PORT.md](docs/architecture/x86/linux/LINUX-PORT.md), [LINUX-RELEASE.md](docs/architecture/x86/linux/LINUX-RELEASE.md), and the [turbo.3 Linux benchmark](docs/benchmarks/turbo.3/linux-x86_64.md).

### macOS x86-64 (`MACOS_X86_64`)

```sh
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk-macos-x86_64
```

See [MACOS-X86-64.md](docs/architecture/x86/macos/MACOS-X86-64.md) and [macos-x86_64.md](docs/benchmarks/turbo.3/macos-x86_64.md).

### macOS ARM64 & Apple Targets (`MACOS_ARM64`)

```sh
# macOS Apple Silicon native ASM VM SDK:
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk-macos-arm64

# Apple XCFramework (iOS + iOS Simulator + optional macOS ARM64):
bash vm/tools/arm64/build/product-ios-arm64.sh build/apple-arm64 out/xcframework --with-macos
```

See [APPLE-CMAKE.md](docs/architecture/common/APPLE-CMAKE.md), [MACOS-ARM64-RELEASE.md](docs/architecture/arm64/MACOS-ARM64-RELEASE.md), and [macos-arm64.md](docs/benchmarks/turbo.3/macos-arm64.md).

### Linux ARM64 (`LINUX_AARCH64`)

```sh
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk-arm64
# Portable C fallback on ARM64:
bash vm/tools/arm64/build/product-linux-aarch64-portable.sh build/arm64-c out/sdk-arm64-c
```

See [LINUX-AARCH64-RELEASE.md](docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) and [LINUX-AARCH64-HARDWARE.md](docs/architecture/arm64/LINUX-AARCH64-HARDWARE.md).

### Android NDK (`ANDROID_ARM64` + Multi-ABI)

```sh
# Single-ABI arm64-v8a native ASM VM SDK:
ANDROID_NDK_HOME=/path/to/android-ndk bash vm/tools/arm64/build/product-android-arm64.sh build/android-arm64 out/sdk-android-arm64

# Multi-ABI SDK (arm64-v8a ANDROID_ARM64 + armeabi-v7a/x86_64 PORTABLE) + pregen & ELF/JNI verification:
python3 -B vm/ci/build_android_ndk.py --ndk "$ANDROID_NDK_HOME" --build build/android-ndk --out out/sdk-android-ndk --abis arm64-v8a,armeabi-v7a,x86_64 --api 24 --export-pregen --verify-pregen --verify-consumer --verify-elf
```

See [ANDROID-NDK.md](docs/architecture/common/ANDROID-NDK.md) for Gradle/CMake integration, API 21–35+ TLS, 16 KB page alignment, and offline `QJS_USE_PREGEN_ASM=ON` builds.

### WebAssembly `wasm32` (`WASM32_TURBO`, WASI & Emscripten)

```sh
# WASI Release CLI + libqjs.a (AUTO selects WASM32_TURBO):
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel

# Compile-time downgrade to PORTABLE (CMake option or C macro for Pregen bundles):
cmake -S . -B build/wasi-portable -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_WASM_TAILCALL=OFF
# or with C preprocessor macro: -DCMAKE_C_FLAGS="-DQJS_WASM_TAILCALL=0"
```

See [WASM32-TURBO.md](docs/architecture/wasm/WASM32-TURBO.md) and [wasm32-wasi.md](docs/benchmarks/turbo.3/wasm32-wasi.md) for architecture, dual-runtime benchmarks (`60cf9195`: `1.40×–1.43×` vs NG, `1.32×–1.40×` vs Bellard, `1.03×–1.14×` vs `PORTABLE`), binary size (`535.6 KiB` `-Oz`+gz, `+15.6 KiB` / `+3.0%` vs `PORTABLE`), and single-thread linear memory footprint (`+4` Wasm pages / `+0.25 MiB` fixed 256 KiB BSS arena vs `PORTABLE`).

## Documentation Index

| Category | Guides |
| --- | --- |
| **Core Guides** | [Build & Embed](docs/architecture/common/BUILDING.md) · [CDP Inspector](docs/architecture/common/CDP-DEBUGGING.md) · [Apple CMake](docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](docs/architecture/common/ANDROID-NDK.md) · [WASM32_TURBO](docs/architecture/wasm/WASM32-TURBO.md) · [Upstream Manual](../docs/docs/intro.md) |
| **Architecture** | [Full Index](docs/architecture/common/README.md) · [Optimizations](docs/architecture/common/OPTIMIZATIONS.md) · [Hybrid GC](docs/architecture/common/HYBRID-GC.md) · [ABI & Baseline JIT](docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Directory Layout](docs/architecture/common/DIRECTORY-LAYOUT.md) |
| **Quality & Baselines** | [Product Baseline](docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](docs/architecture/common/FORMAT.md) · [Engineering Policy](AGENTS.md) |

## Authors

Built on QuickJS-NG by [@bnoordhuis], [@saghul], and [contributors], and the [original QuickJS project] by Fabrice Bellard and Charlie Gordon.

[original QuickJS project]: https://bellard.org/quickjs
[@bnoordhuis]: https://github.com/bnoordhuis
[@saghul]: https://github.com/saghul
[contributors]: https://github.com/quickjs-ng/quickjs/graphs/contributors
