# Apple CMake Integration (macOS, iOS & iPadOS)

On **macOS (`TARGET_OS_OSX`)**, QuickJS-Turbo enables its native Mach-O register VMs (`MACOS_ARM64` and `MACOS_X86_64`) together with the three-tier Baseline JIT (`TJIT+RJIT`) by default under hardware-enforced W^X (`MAP_JIT` + Apple Silicon APRR thread write-protect / Intel strict `mprotect` `RW` → `RX`, **0 simultaneous RWX**; if Hardened Runtime lacks `com.apple.security.cs.allow-jit`, TJIT+RJIT gracefully falls back at runtime to the ahead-of-time Mach-O register VM, or can be compiled out completely via `-DQJS_BASELINE_JIT=OFF`). On **iOS, iPadOS, tvOS, watchOS, visionOS, and Mac Catalyst**, CMake and `<TargetConditionals.h>` strictly compile out all TJIT+RJIT code (`QJS_BASELINE_JIT_EFFECTIVE=OFF`, zero `MAP_JIT` / `pthread_jit_write_protect_np` symbols) while keeping the full ahead-of-time native Mach-O register VMs (`MACOS_ARM64` / `MACOS_X86_64`) active for 100% App Store compliance.

## Backend Selection Matrix

`QJS_FRAME_BACKEND=AUTO` inspects `CMAKE_OSX_ARCHITECTURES` on Apple platforms (`Darwin`, `iOS`, `tvOS`, `watchOS`, `visionOS`) so both native and cross-architecture builds automatically select the matching Mach-O register VM:

| Target Platform | Architecture | Selected Backend (`AUTO`) | Notes |
| --- | --- | --- | --- |
| macOS (Apple Silicon) | `arm64` | **`MACOS_ARM64`** | Native Mach-O ARM64 register VM + CVM + default-ON TJIT+RJIT (`MAP_JIT` APRR W^X; pass `-DQJS_BASELINE_JIT=OFF` for zero-JIT builds); cross-compilable from Intel macOS too. |
| macOS (Intel) | `x86_64` | **`MACOS_X86_64`** | Native Mach-O x86-64 register VM + CVM + default-ON TJIT+RJIT (strict W^X; pass `-DQJS_BASELINE_JIT=OFF` for zero-JIT builds); cross-compilable from Apple Silicon too. |
| iOS & iPadOS Device / Mac Catalyst | `arm64` (`iphoneos` / `macabi`) | **`MACOS_ARM64`** | Native Mach-O ARM64 register VM + CVM (**zero JIT**, 0 RWX, App Store compliant); `QJS_BUILD_CLI=OFF` auto-defaulted on iOS. |
| iOS & iPadOS Simulator | `arm64` (`iphonesimulator`) | **`MACOS_ARM64`** | Native Mach-O ARM64 register VM + CVM (**zero JIT**); `QJS_BUILD_CLI=OFF` auto-defaulted. |
| iOS & iPadOS Simulator / Mac Catalyst | `x86_64` (`iphonesimulator` / `macabi`) | **`MACOS_X86_64`** | Native Mach-O x86-64 register VM + CVM (**zero JIT**); `QJS_BUILD_CLI=OFF` auto-defaulted on iOS. |
| Property inline caches disabled | `arm64` | `PORTABLE` | The native ARM64 generator requires `QJS_PROPERTY_IC=ON`. |
| Single-pass fat / Sanitizers / `arm64e` / `Debug` | `arm64;x86_64` / `arm64e` / ASan / `Debug` | `PORTABLE` *(auto fallback)* | Build per-arch slices separately for native Mach-O backends, or let `AUTO` fall back to `PORTABLE`. Default `Debug` builds (without `-DNDEBUG`, 40-byte `JSString`) fall back to `PORTABLE` on both `arm64` and `x86_64` (and fail fast when `MACOS_ARM64` or `MACOS_X86_64` is explicitly requested). |

---

## 1. Embedding Directly via `add_subdirectory` or `FetchContent`

Works identically for **macOS (`arm64` / `x86_64`)**, **iOS**, and **iPadOS** CMake projects (`QJS_BUILD_CLI` and `QJS_ENABLE_INSTALL` automatically default to `OFF` when embedded):

```cmake
cmake_minimum_required(VERSION 3.20)
project(MyAppleApp LANGUAGES C CXX OBJC OBJCXX)

# AUTO selects MACOS_ARM64 on arm64 (macOS / iOS / iPadOS) and MACOS_X86_64 on x86_64
set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)
set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)

add_subdirectory(third_party/quickjs-turbo/vm EXCLUDE_FROM_ALL)

add_executable(my_app main.mm)
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

With `FetchContent`:

```cmake
include(FetchContent)
FetchContent_Declare(
    quickjs_turbo
    GIT_REPOSITORY https://github.com/rowanellis-113/quickjs-turbo.git
    GIT_TAG        main # or a release tag such as v0.18.0-turbo.6
    SOURCE_SUBDIR  vm
)
set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)
FetchContent_MakeAvailable(quickjs_turbo)

target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

> **Note for multi-config generators (`-G Xcode`, `-G "Ninja Multi-Config"`)**:
> - Source-generated native assembly requires `-G Ninja` (for `compile_commands.json` and build ordering).
> - To use `-G Xcode` or `-G "Ninja Multi-Config"` with a Release pregen bundle (`MACOS_ARM64` / `MACOS_X86_64`), export the bundle once with Ninja (`python3 vm/tools/common/export-pregen.py`), then pass `-DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=<path> -DCMAKE_CONFIGURATION_TYPES=Release` (or another Release-ABI configuration list without `Debug`, because `Debug` and `Release` have incompatible `JSString` struct layouts: `40 B` vs `24 B`). For **iOS / tvOS / watchOS / visionOS / Mac Catalyst** (or `-DQJS_BASELINE_JIT=OFF` macOS builds), configure the Ninja export build with `-DQJS_BASELINE_JIT=OFF` (or `-DCMAKE_SYSTEM_NAME=iOS`) so `PREGEN-MANIFEST.json` records `"baseline_jit": "OFF"`; if a `baseline_jit=ON` macOS bundle is passed to an iOS/Catalyst `AUTO` build, CMake automatically falls back to `PORTABLE`.
> - If `CMAKE_CONFIGURATION_TYPES` still includes `Debug` (without `-DNDEBUG`), `QJS_FRAME_BACKEND=AUTO` falls back to `PORTABLE` for the entire multi-config tree on both `arm64` and `x86_64`, while explicit `MACOS_ARM64` / `MACOS_X86_64` fails fast at configure time with the ABI reason.
> - Without pregen, `QJS_FRAME_BACKEND=AUTO` falls back to `PORTABLE` on multi-config generators and on default `Debug` builds (without `-DNDEBUG`) on both `arm64` and `x86_64`. On `x86_64`, single-config `Debug` with explicit `-DNDEBUG` (24-byte `JSString`) remains compatible with `MACOS_X86_64` (source and Release pregen).
> - In single-pass `add_subdirectory` embedding, configure-time checks reject known incompatibilities (`Debug` without `-DNDEBUG`, sanitizers, multi-arch fat builds, unsupported compiler flags), while final ABI verification (`NDEBUG`, `sizeof(JSString)`, force-included headers, conditional interface target flags, and `MACOS_ARM64` effective compile options) is enforced directly on the real `qjs-core` and `qjs` targets.

---

## 2. Standalone CMake Commands (macOS `arm64` + `x86_64` & iOS / iPadOS)

### macOS Apple Silicon (`MACOS_ARM64` native)

```sh
# Full wrapper (build + CTest + install SDK)
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk-macos-arm64

# Or direct CMake (works natively on Apple Silicon or cross-compiled from Intel Mac):
cmake -S vm -B build/macos-arm64 -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
  -DQJS_FRAME_BACKEND=AUTO \
  -DCMAKE_INSTALL_PREFIX=out/sdk-macos-arm64
cmake --build build/macos-arm64 --parallel
cmake --install build/macos-arm64
```

### macOS Intel (`MACOS_X86_64` native)

```sh
# Full wrapper on Intel Mac (build + CTest + install SDK)
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk-macos-x86_64

# Or direct CMake (works natively on Intel Mac or cross-compiled from Apple Silicon):
cmake -S vm -B build/macos-x86_64 -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=x86_64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
  -DQJS_FRAME_BACKEND=AUTO \
  -DCMAKE_INSTALL_PREFIX=out/sdk-macos-x86_64
cmake --build build/macos-x86_64 --parallel
cmake --install build/macos-x86_64
```

### iOS & iPadOS Device (`iphoneos`, `arm64` → native `MACOS_ARM64`)

Requires full Xcode (`xcode-select -s /Applications/Xcode.app/Contents/Developer`). `QJS_BUILD_CLI` defaults to `OFF` automatically for `iOS`, `tvOS`, `watchOS`, and `visionOS`.

```sh
cmake -S vm -B build/ios-device -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DQJS_FRAME_BACKEND=AUTO \
  -DCMAKE_INSTALL_PREFIX=out/sdk-ios-device
cmake --build build/ios-device --parallel
cmake --install build/ios-device
```

### iOS & iPadOS Simulator (`iphonesimulator`, `arm64` or `x86_64` → native VM)

```sh
# Apple Silicon simulator (selects MACOS_ARM64); change arch to x86_64 for Intel simulator (selects MACOS_X86_64)
cmake -S vm -B build/ios-sim-arm64 -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DQJS_FRAME_BACKEND=AUTO \
  -DCMAKE_INSTALL_PREFIX=out/sdk-ios-sim-arm64
cmake --build build/ios-sim-arm64 --parallel
cmake --install build/ios-sim-arm64
```

### Consuming an Installed SDK via `find_package`

```cmake
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/out/sdk-macos-arm64") # or sdk-macos-x86_64 / sdk-ios-device
find_package(quickjs-turbo CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

---

## 3. Optional Apple `XCFramework` Packaging (Xcode / Swift / Obj-C++)

In normal CMake projects (`add_subdirectory` / `FetchContent` / `find_package`), each target architecture builds its own native library directly via `-DQJS_FRAME_BACKEND=AUTO` — no fat-binary merge is required.

If your Xcode / Swift project prefers a prebuilt `XCFramework` for iOS / iPadOS (optionally including macOS ARM64), run:

```sh
# iOS / iPadOS native MACOS_ARM64 XCFramework (device + simulator):
bash vm/tools/arm64/build/product-ios-arm64.sh build/apple-arm64 out/apple-arm64

# Include macOS ARM64 slice in the same XCFramework:
bash vm/tools/arm64/build/product-ios-arm64.sh build/apple-arm64 out/apple-arm64 --with-macos
```

Each slice installs a `module.modulemap` (`module QuickJSTurbo`), so Swift targets can directly `import QuickJSTurbo` and C/Objective-C++ targets can `#include "quickjs.h"` and `#include "quickjs-turbo.h"`.

### Recommended Mobile / Low-Memory Runtime Configuration

On iOS / iPadOS (especially inside App Extensions with tight memory limits), combine `JS_SetMemoryLimit` with `quickjs-turbo.h` density tuning:

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

QJSTurboOptions opts;
QJS_TurboOptionsInit(&opts);
opts.own_bytecode_tail = QJS_TURBO_OFF; /* lower per-function memory */
opts.property_ic_warmup = 16;           /* lazy IC allocation */
QJS_SetTurboDefaults(&opts);

JSRuntime *rt = JS_NewRuntime();
JS_SetMemoryLimit(rt, 64 * 1024 * 1024); /* example: 64 MiB cap */
/* On iOS didReceiveMemoryWarning: */
JS_PurgePropertyIC(rt);
JS_RunGC(rt);
```
