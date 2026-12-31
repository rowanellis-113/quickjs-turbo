# Building and Embedding QuickJS-Turbo

Current pinned base: **QuickJS-NG `0.18.0`** (`d7215b0ad3fc2c562e8317fd9bca058fd4863804`, `BC_VERSION 29`). Updating upstream is a reviewed port validated by [`vm/cmake/QuickJSUpstreamPin.cmake`](../../../cmake/QuickJSUpstreamPin.cmake), not part of a normal build.

> [!NOTE]
> Preserve LF line endings (`core.autocrlf=false`) in Git checkouts; source pins and native input receipts are SHA-256 verified.

## Prerequisites

All native platforms require **CMake 3.20+**, **Ninja**, **Python 3.9+** (`3.10+` on Linux/Windows/Android; zero Python required when building from an exported `QJS_USE_PREGEN_ASM=ON` bundle), and a 64-bit C11 compiler:

| Target | Backend | Toolchain Requirements |
| --- | --- | --- |
| Linux `x86-64` | `LINUX_X86_64` | GCC 13/14+ (`glibc` / `musl`), GNU binutils (`readelf`, `objdump`, `as`), default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`; pass `-DQJS_BASELINE_JIT=OFF` for zero JIT) |
| Linux `ARM64` | `LINUX_AARCH64` | Native GCC 13/14+ or `aarch64-linux-gnu-gcc` + `qemu-aarch64` (`qemu-user`) for cross-testing, default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT`) |
| Android `arm64-v8a` & `x86_64` | `ANDROID_ARM64`, `ANDROID_X86_64` | Android NDK r26+ (CI: r29) Clang + Bionic (`ANDROID_NDK_HOME`; default-ON `QJS_BASELINE_JIT=AUTO` on 64-bit ABIs; `PORTABLE` on 32-bit `armeabi-v7a`, `x86`). See [ANDROID-NDK.md](ANDROID-NDK.md) |
| macOS `x86-64` | `MACOS_X86_64` | Apple Clang 15+, Xcode Command Line Tools (`otool`, `dwarfdump`), default-ON `QJS_BASELINE_JIT=AUTO` (`TJIT+RJIT` on macOS). See [MACOS-X86-64.md](../x86/macos/MACOS-X86-64.md) |
| macOS / iOS `ARM64` | `MACOS_ARM64` | Apple Clang 14+, Xcode Command Line Tools (`otool`, `dwarfdump`), default-ON `QJS_BASELINE_JIT=AUTO` on macOS (`TARGET_OS_OSX`); `0` JIT / `0 RWX` on iOS, iPadOS, tvOS, watchOS, visionOS, and Mac Catalyst. See [APPLE-CMAKE.md](APPLE-CMAKE.md) & [MACOS-ARM64-RELEASE.md](../arm64/MACOS-ARM64-RELEASE.md) |
| Windows `x86-64` | `WIN_X86_64` | MSVC 19+ (`cl` + `ml64`), LLVM `clang-cl`, or MinGW-w64 GCC 13+ (zero GNU binutils required for MSVC/`clang-cl`; default-ON `QJS_BASELINE_JIT=AUTO` `TJIT+RJIT`; keep MinGW `bin/` first on `PATH` so 32-bit `libwinpthread-1.dll` cannot shadow 64-bit DLLs). See [WIN-X86-64.md](../x86/win64/WIN-X86-64.md) |
| WebAssembly `wasm32` | `WASM32_TURBO` | `wasi-sdk` (`wasm32-wasip1`, Clang + WASI sysroot) or Emscripten (`emcmake`), default-ON dual-layer `QJS_WASM_JIT=AUTO`. See [WASM32-TURBO.md](../wasm/WASM32-TURBO.md) |

`QJS_FRAME_BACKEND=AUTO` (default for `-S .`, `-S vm`, and `add_subdirectory(.../vm)`) selects the native register-frame ASM VM on supported targets (including `MACOS_ARM64`, `MACOS_X86_64`, `ANDROID_ARM64`, `ANDROID_X86_64`, and `WASM32_TURBO`) and automatically falls back to `PORTABLE` C for non-`Ninja` generators (when `QJS_USE_PREGEN_ASM=OFF` on Linux/macOS/Android), single-pass multi-arch fat builds, shared libraries (`BUILD_SHARED_LIBS=ON`), default `Debug` builds without `-DNDEBUG` (40-byte `JSString`, on both `arm64` and `x86_64`; single-config `x86_64` `Debug` with explicit `-DNDEBUG` keeps `MACOS_X86_64`), sanitizers (`ASan`/`UBSan`/`TSan`/`MSan`/Fuzz), and `FORCE_GC_AT_MALLOC`. Strict backend names fail at configure time if prerequisites are missing. Call `QJS_GetTurboInfo(rt, &info)` at runtime (inspecting `backend_name`, `native_vm_active`, `jit_compiled`, and `jit_enabled`, or check `interpreter-backend.json`) to verify the effective backend and JIT state. Pass `qjs --no-jit` (or C API `opts.flags = QJS_TURBO_OPT_JIT_OFF` via `QJS_SetTurboDefaults()` / `JS_SetRuntimeTurboOptions()`) to disable JIT at runtime without leaving the active TVM / `WASM32_TURBO` interpreter.

## Build Commands by Platform

### Linux x86-64 (`LINUX_X86_64`)

```sh
# Full product wrapper + SDK + CTest (-fPIC enabled by default for .so / .node / cdylib embedding)
bash vm/tools/x86/linux/build/product-linux.sh build/linux out/sdk-linux
QJS_EXPERIMENT_ALLOCATOR=512 ./out/sdk-linux/bin/qjs -e 'print(1 + 2)'

# Minimal CMake build
cmake -S vm -B build/linux-min -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/linux-min --parallel
```

### Linux ARM64 (`LINUX_AARCH64`)

```sh
# Native or x86 cross + QEMU (-fPIC enabled by default; uses PIC/TLSDESC-safe fast-VM IC storage)
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk-arm64

# Portable C fallback on ARM64
bash vm/tools/arm64/build/product-linux-aarch64-portable.sh build/arm64-c out/sdk-arm64-c
```

- Official Linux glibc release SDKs (`linux-x86_64-sdk.tar.gz`, `linux-aarch64-sdk.tar.gz`) are built in `manylinux_2_28` containers (`GLIBC <= 2.28`, `-fPIC`) for broad distro compatibility (Debian 10+, Ubuntu 20.04+, RHEL/Rocky/Alma 8+, Amazon Linux 2023); standalone Alpine musl SDKs (`linux-x86_64-musl-sdk.tar.gz`, `linux-aarch64-musl-sdk.tar.gz`, also `-fPIC`) are published separately. `vm/ci/verify_elf_sdk.py` enforces glibc ceilings, musl purity, zero non-PIC/static-TLS relocations, and `dlopen()` `.so` hygiene.

### Android NDK (`ANDROID_ARM64`, `ANDROID_X86_64` + Multi-ABI)

See [ANDROID-NDK.md](ANDROID-NDK.md) for full Gradle/CMake integration details.

```sh
ANDROID_NDK_HOME=/path/to/android-ndk bash vm/tools/arm64/build/product-android-arm64.sh build/android-arm64 out/sdk-android-arm64

# Multi-ABI SDK + pregen export + ELF/JNI consumer verification
python3 -B vm/ci/build_android_ndk.py --ndk "$ANDROID_NDK_HOME" --build build/android-ndk --out out/sdk-android-ndk --abis arm64-v8a,armeabi-v7a,x86_64 --api 24 --export-pregen --verify-pregen --verify-consumer --verify-elf
```

### macOS x86-64 & ARM64 (`MACOS_X86_64`, `MACOS_ARM64`)

See [APPLE-CMAKE.md](APPLE-CMAKE.md) for iOS/iPadOS/XCFramework builds.

```sh
# Intel macOS (MACOS_X86_64)
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk-macos

# Apple Silicon macOS (MACOS_ARM64)
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk-macos-arm64
```

### Windows x86-64 (`WIN_X86_64`)

Unified CMake flow for MSVC, `clang-cl`, or MinGW:

```powershell
cmake -S vm -B build/win-x86_64 -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DQJS_FRAME_BACKEND=AUTO -DQJS_PROPERTY_IC=ON -DQJS_FRAME_BUILD_TESTS=ON
cmake --build build/win-x86_64 --parallel
ctest --test-dir build/win-x86_64 --output-on-failure
```

- MSVC defaults to `/MD`; pass `-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` for static CRT `/MT` (`vm/ci/verify_pe_imports.py` checks `KERNEL32.dll`-only PE imports).

### Portable C Fallback (`PORTABLE`)

```sh
cmake -S vm -B build/portable -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=PORTABLE -DQJS_FRAME_BUILD_TESTS=ON
cmake --build build/portable --parallel
ctest --test-dir build/portable --output-on-failure
```

To build without the Turbo core overlay, add `-DQJS_ENABLE_TURBO_CORE_OVERLAY=OFF` to the
portable configure command above. In a fresh build directory, the property IC, portable RegExp
backport and coroutine segments then default to off. If you reuse a build directory, CMake keeps
the cached settings and rejects any of these options that are still on.

### WebAssembly `wasm32` (`WASM32_TURBO`)

See [WASM32-TURBO.md](../wasm/WASM32-TURBO.md) for WASI/Emscripten integration and memory/size measurements.

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel

# Compile-time downgrade to PORTABLE (CMake or C macro, including Pregen bundles):
#   -DQJS_WASM_TAILCALL=OFF                 (CMake configure-time downgrade)
#   -DCMAKE_C_FLAGS="-DQJS_WASM_TAILCALL=0" (C preprocessor downgrade; 0 hot-loop symbols)
```

## Embedding (`quickjs-turbo::qjs` & `quickjs-turbo.h`)

Consume either an installed SDK via `find_package(quickjs-turbo CONFIG REQUIRED)` or vendor `add_subdirectory(vendor/quickjs-turbo/vm)` directly:

```cmake
target_link_libraries(your_app PRIVATE quickjs-turbo::qjs)
```

- Under `add_subdirectory()`, `QJS_BUILD_CLI` and `QJS_ENABLE_INSTALL` default to `OFF`.
- Host LTO (`-flto`, `/GL`) stays enabled for the application; native ASM/bridge objects isolate `-fno-lto` / `/GL-` locally on `qjs` / `qjs-core`.
- When built with `-DQJS_DEBUGGER=ON`, two additional CMake targets are exported: `quickjs-turbo::qjs-cdp-core` (serverless JSON-RPC CDP protocol engine with zero sockets/threads) and `quickjs-turbo::qjs-cdp` (adds the built-in HTTP/WebSocket inspector server). See [CDP-DEBUGGING.md](CDP-DEBUGGING.md).
- Use `#include "quickjs-turbo.h"` for additive embedder controls and helpers without `getenv()`: `QJS_TurboOptionsInit`, `QJS_SetTurboDefaults`, `QJS_GetTurboDefaults`, `JS_SetRuntimeTurboOptions`, `JS_PurgePropertyIC`, `QJS_GetTurboInfo`, `QJS_GetDateValue`, `QJS_NewArrayBufferAlias`, `JS_IsHardUnwindActive`, `JS_ConsumeHardUnwindException`, `QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode`, `QJS_RunGCIdle`, `JS_WRITE_OBJ_SOURCE_OFFSETS`, `JS_WRITE_OBJ_INLINE_PC2LINE`, `QJS_SetImmutableSource`, `QJS_SetAllowDynamicCode`, `QJS_GetAllowDynamicCode`, `QJS_GetErrorSourceLocation`, `QJS_DefineLazyGlobal`, `QJS_WRITE_OBJ_LAZY`, `QJS_READ_OBJ_LAZY_METHODS`, `QJS_READ_OBJ_STATIC_BUF`, `QJS_WriteLazyBytecode`, `QJS_WriteLazyBytecodeEntries`, `QJS_ReadLazyBytecode`, `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage`, `QJS_NewLazyClosure`, `QJS_GetLazyBytecodeStats`, `QJS_BeginStartupGCWindow`, and `QJS_EndStartupGCWindow`.
- Diagnostic `QJS_DISABLE_*` environment variables use **presence semantics** (`getenv(name) != NULL`, including `=0` or empty string; unset the variable to re-enable). Production embedders wanting explicit typed `ON`/`OFF` controls should use `QJS_SetTurboDefaults()` / `JS_SetRuntimeTurboOptions()` instead of environment variables. When hot-toggling `binding_cell` via `JS_SetRuntimeTurboOptions()`, `ON`→`OFF` invalidates cached cells immediately and `OFF`→`ON` re-learns global read sites, while already-warmed global write sites (`OP_put_var`) on an existing IC slab stay on hash fallback across an `ON`→`OFF`→`ON` cycle unless idle IC slabs are purged via `JS_PurgePropertyIC(rt)`.
- Since `v0.17.0-turbo.7`, `QJS_REALM_ISOLATION` defaults to `ON`. A pre-generated SDK must match the consumer setting (bundles produced before this option use `OFF`).

## Offline Python-Free Builds (`QJS_USE_PREGEN_ASM`)

For a desktop release SDK, set `<pregen-dir>` to `<sdk>/share/quickjs-turbo/pregen`. For the Android NDK SDK, use `<sdk>/pregen` with `ANDROID_ARM64` or `ANDROID_X86_64`. Use the matching QuickJS-Turbo source revision. WASI requires a separate export from a `WASM32_TURBO` build.

Linux x86-64 SDKs since `turbo.4` include two independently generated variants. CMake selects the one matching GCC's `__CET__` value (undefined or 0, and 3 for full protection). Keep the compiler's protection settings. For branch-only or return-only protection, export a bundle with the same flags as the offline target. All configurations sharing a build directory must use the same CET profile.

To create your own bundle, run the export command once on a machine with Python after a native build. Skip this step if you already have a matching SDK bundle.

```sh
python3 -B vm/tools/common/export-pregen.py --source vm --build <build-dir> --output <pregen-dir>
```

On the offline machine, configure and build without Python.

```sh
cmake -S vm -B build/offline -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQJS_FRAME_BACKEND=<LINUX_X86_64|LINUX_AARCH64|ANDROID_ARM64|ANDROID_X86_64|MACOS_X86_64|MACOS_ARM64|WIN_X86_64|WASM32_TURBO> \
  -DQJS_PROPERTY_IC=ON -DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=<pregen-dir>
cmake --build build/offline --target qjs_exe
```

## Full Test262 Verification

```sh
git -c core.autocrlf=false -c submodule.test262.update=checkout submodule update --init test262
python3 -B vm/ci/verify_test262.py --runner build/linux/run-test262 --name linux-x86_64 \
  --threads 8 --output build/linux/test262-report.json
```

The [build at `47b2755e`](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/50246543498) ran 82,220 cases on each of seven configurations (Linux x86-64 and ARM64, macOS x86-64 and ARM64, Windows MSVC and MinGW, and `PORTABLE`). Each reported 39 known failures and one passing case on the upstream failure list. The cases match [turbo.3](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/49968560935). See the [turbo.3 audit](../../benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md) for the previous benchmark results.

The [turbo.4 measurement checks](../../benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) list the source revisions and test coverage for the [eight-platform comparison](../../benchmarks/turbo.4/BENCHMARK-turbo.4.md).

Formatting setup and boundary checks: see [FORMAT.md](FORMAT.md).
