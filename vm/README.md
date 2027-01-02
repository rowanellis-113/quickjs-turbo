# ⚡ Building QuickJS-Turbo (`vm/`)

`vm/` contains the interpreter, JIT compilers, assembly generators, build rules, tests and ABI checks. The 19 pinned QuickJS-NG `0.18.0` (`d7215b0ad3`) files at the repository root retain their upstream hashes. See the [README](../README.md) for embedding examples.

[SDKs for `v0.18.0-turbo.6`](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) · [Release notes](docs/releases/v0.18.0-turbo.6.md)

## Backend selection

Configure from the repository root with `-S vm` and `-DQJS_FRAME_BACKEND=AUTO`. Check the selected backend in `interpreter-backend.json` or call `QJS_GetTurboInfo(rt, &info)`.

| Target | Backend | Toolchain and ABI |
| --- | --- | --- |
| Linux `x86-64` | `LINUX_X86_64` | GCC 13+, `glibc` or `musl`, CET-IBT `endbr64` on coroutine dispatch targets, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`) |
| Linux `ARM64` | `LINUX_AARCH64` | GCC 13+, `glibc` or `musl`, `161` native opcodes, AArch64 coroutine executor, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`) |
| Windows `x86-64` | `WIN_X86_64` | MSVC or `clang-cl` with `ml64`, or MinGW GCC 13+ with PE TLS, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`) |
| macOS `x86-64` | `MACOS_X86_64` | Apple Clang 15+, Mach-O, DWARF CFI, `indirectbr` spill handling, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT` on macOS) |
| Apple `ARM64` | `MACOS_ARM64` | Apple Clang 14+, `161` native opcodes, default-ON `QJS_BASELINE_JIT=AUTO` on macOS (`TARGET_OS_OSX`); Mach-O XCFrameworks for iOS, iPadOS, tvOS, watchOS, visionOS, and Mac Catalyst (`0` JIT / `0 RWX`) |
| Android `arm64-v8a` | `ANDROID_ARM64` | NDK Clang, Bionic, `161` native opcodes, PIC TLS, reserved `x18`, 16 KiB ELF alignment, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`) |
| Android `x86_64` | `ANDROID_X86_64` | NDK Clang, Bionic, native register-frame ASM VM + CVM, PIC TLS, 16 KiB ELF alignment, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`) |
| WebAssembly `wasm32` | `WASM32_TURBO` | `wasi-sdk` or Emscripten, separate hot and cold loops, 256 KiB arena, `AUTO` uses Tier-0 until the host binds the Layer 2 compiler |

`AUTO` selects `PORTABLE` for shared libraries, single-pass universal builds, Debug builds without `-DNDEBUG`, 32-bit Android `armeabi-v7a`/`x86`, TSan/MSan and `FORCE_GC_AT_MALLOC`.

Native ASan/UBSan builds require `-DQJS_SANITIZE_NATIVE_VM=ON` and support `QJS_ASAN_POISON_ARENA=ON`. Otherwise they use `PORTABLE`. WASM32 UBSan-trap builds retain `WASM32_TURBO` under `AUTO`. See [STABILITY-TESTING.md](docs/architecture/common/STABILITY-TESTING.md).

To select `PORTABLE` on WebAssembly, pass `-DQJS_WASM_TAILCALL=OFF` to CMake or `-DQJS_WASM_TAILCALL=0` to the C compiler.

Link `quickjs-turbo::qjs` with `add_subdirectory()` or the SDK. Host LTO settings stay local. `quickjs-turbo.h` exposes cache controls including `JS_PurgePropertyIC`. To build without Python, supply a matching assembly bundle and enable `QJS_USE_PREGEN_ASM`.

[OPTIMIZATIONS.md](docs/architecture/common/OPTIMIZATIONS.md) · [HYBRID-GC.md](docs/architecture/common/HYBRID-GC.md) · [ABI-AND-BASELINE-JIT.md](docs/architecture/common/ABI-AND-BASELINE-JIT.md)

### Loading precompiled scripts and modules (Unified QBC v2)

Use bytecode only with trusted caches from a compatible build. `QJS_WriteLazyBytecode`
and `JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY)` emit unified
**QBC v2** (`QBC\0`, version `2`) for classic scripts, non-capturing closures, and
unevaluated ES modules (`JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY`, automatically
detected via `JS_TAG_MODULE`; `QJS_WRITE_OBJ_LAZY_MODULE` is retained as a `0` no-op
macro for source compatibility). `qjsc` emits unified QBC v2 by default; pass
`--legacy-bytecode` to emit stock QuickJS-NG v29 eager bytecode.

Install the module loader before reading. A module QBC v2 image contains one module's
linkage records and functions. Dependencies are resolved by name. Import attributes are
rejected by `QJS_WriteLazyBytecode` and fall back to standard `.qbc` in `JS_WriteObject`.
Use `JS_ResolveModule` on the returned module before passing it to `JS_EvalFunction`.
Drain pending jobs and check the evaluation promise, including for top-level `await`.

| Reader | Image lifetime |
|---|---|
| `JS_ReadObject` with `JS_READ_OBJ_BYTECODE` | The runtime copies the QBC image. The caller can release its input immediately. |
| `JS_ReadObject` with `JS_READ_OBJ_BYTECODE \| QJS_READ_OBJ_STATIC_BUF` | Zero-copy read of immutable static storage (such as `qjsc -e` `.rodata` arrays) that outlives the `JSRuntime`. |
| `QJS_ReadLazyBytecode` | The runtime borrows the bytes until the release callback runs. Keep the image immutable until then. |

Pass `QJS_READ_OBJ_LAZY_METHODS` to either reader when most class methods go
unused. Eligible non-capturing methods are created on first property or
descriptor access. First access costs more and can keep the image alive
longer. The default creates method objects during evaluation. Both modes
release the module entry after successful evaluation and retain live exports.

When using `JS_WRITE_OBJ_SOURCE_OFFSETS`, register the matching source with
`QJS_SetImmutableSource` before reading each image. Keep all registered
source buffers alive until the runtime is destroyed. Registering new source
does not redirect deferred functions from earlier images.

For optional host APIs, `QJS_DefineLazyGlobal` installs an absent global as
a data property. Its loader receives the property name. A successful lookup
caches the value. If the loader throws, the next access retries. The loader can
delete the property, assign to it or redefine it with `Object.defineProperty`.
A successful replacement takes precedence over the return value. Normal
property permissions apply. Reading the same property recursively throws.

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

## Platform builds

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

See [LINUX-PORT.md](docs/architecture/x86/linux/LINUX-PORT.md), [LINUX-RELEASE.md](docs/architecture/x86/linux/LINUX-RELEASE.md), and the [turbo.6 Linux benchmark](docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md).

### macOS x86-64 (`MACOS_X86_64`)

```sh
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk-macos-x86_64
```

See [MACOS-X86-64.md](docs/architecture/x86/macos/MACOS-X86-64.md), the [turbo.6 macOS x86-64 5-engine benchmark](docs/benchmarks/turbo.6/macos-x86_64.md), and the [turbo.4 interpreter archive](docs/benchmarks/turbo.4/macos-x86_64-pr56.md).

### macOS ARM64 & Apple Targets (`MACOS_ARM64`)

```sh
# macOS Apple Silicon native ASM VM SDK:
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk-macos-arm64

# Apple XCFramework (iOS + iOS Simulator + optional macOS ARM64):
bash vm/tools/arm64/build/product-ios-arm64.sh build/apple-arm64 out/xcframework --with-macos
```

See [APPLE-CMAKE.md](docs/architecture/common/APPLE-CMAKE.md), [MACOS-ARM64-RELEASE.md](docs/architecture/arm64/MACOS-ARM64-RELEASE.md), the [turbo.6 macOS ARM64 5-engine benchmark](docs/benchmarks/turbo.6/macos-arm64.md), and the [turbo.4 interpreter archive](docs/benchmarks/turbo.4/macos-arm64-pr56.md).

### Linux ARM64 (`LINUX_AARCH64`)

```sh
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk-arm64
# Portable C fallback on ARM64:
bash vm/tools/arm64/build/product-linux-aarch64-portable.sh build/arm64-c out/sdk-arm64-c
```

See [LINUX-AARCH64-RELEASE.md](docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) and [LINUX-AARCH64-HARDWARE.md](docs/architecture/arm64/LINUX-AARCH64-HARDWARE.md).

### Android NDK (`ANDROID_ARM64`, `ANDROID_X86_64` + Multi-ABI)

```sh
# Single-ABI arm64-v8a or x86_64 native ASM VM SDK:
ANDROID_NDK_HOME=/path/to/android-ndk bash vm/tools/arm64/build/product-android-arm64.sh build/android-arm64 out/sdk-android-arm64
python3 -B vm/ci/build_android_ndk.py --ndk "$ANDROID_NDK_HOME" --build build/android-x86_64 --out out/sdk-android-x86_64 --abis x86_64 --api 24

# Multi-ABI SDK (arm64-v8a ANDROID_ARM64 + x86_64 ANDROID_X86_64 + armeabi-v7a PORTABLE) + pregen & ELF/JNI verification:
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

See [WASM32-TURBO.md](docs/architecture/wasm/WASM32-TURBO.md) for the interpreter design and the [turbo.4 WASI results](docs/benchmarks/turbo.4/wasm32-wasi.md) for timings, size and linear memory.

## Benchmarking execution modes

Run `qjs --std app.js` and `qjs --no-jit --std app.js` in fresh processes with the same executable. In Wasmtime, pass `--no-jit` after the module name. Standalone `WASM32_TURBO` already uses Tier-0 under `AUTO`. To measure Layer 2, bind the host compiler and keep the host fixed.

The [turbo.6 report](docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) covers ten configurations. The [cross-platform suite](docs/benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md) includes a JavaScript loop in its six-case call statistic. The separate Linux test measures five calls across the C boundary.

The [benchmark runner](tools/common/bench/README.md) also supports separate builds of TJIT, TVM and PORTABLE. It defaults to NG `0.19.0`. Pass `--ng-src .` from the repository root for the pinned `0.18.0` control.

[PR #64 development builds](docs/benchmarks/turbo.5/BENCHMARK-turbo.5.md#development-builds-from-pr-64) · [Eight-platform turbo.4 archive](docs/benchmarks/turbo.4/BENCHMARK-turbo.4.md)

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
