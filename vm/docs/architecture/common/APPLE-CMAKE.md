# Apple CMake Integration (macOS, iOS & iPadOS)

QuickJS-Turbo uses **zero JIT** and allocates **0 RWX** memory pages, making it directly compliant with Apple Hardened Runtime and App Store review policies across macOS, iOS, and iPadOS.

## Backend Selection Matrix

| Target Platform | Architecture | Recommended Backend | Notes |
| --- | --- | --- | --- |
| macOS (Apple Silicon) | `arm64` | `MACOS_ARM64` *(default via `AUTO`)* | Native Mach-O register VM + CVM (`Release` / `RelWithDebInfo`); Ninja for source builds, Xcode or any generator with `QJS_USE_PREGEN_ASM=ON`. |
| macOS (Intel) | `x86_64` | `MACOS_X86_64` *(default via `AUTO`)* | Native Mach-O register VM + CVM; Ninja for source builds or `QJS_USE_PREGEN_ASM=ON`. |
| iOS & iPadOS Device | `arm64` (`iphoneos`) | `PORTABLE` *(default via `AUTO`)* | Static `libqjs.a`, `QJS_BUILD_CLI=OFF` auto-defaulted, 0 RWX. |
| iOS & iPadOS Simulator | `arm64` / `x86_64` (`iphonesimulator`) | `PORTABLE` *(default via `AUTO`)* | Static `libqjs.a`, `QJS_BUILD_CLI=OFF` auto-defaulted. |
| Debug / Sanitizers / Universal single-pass | any | `PORTABLE` *(auto fallback)* | `AUTO` falls back safely when `-O0`, `Debug`, sanitizers, or multi-arch fat flags are active. |

---

## 1. Embedding Directly via `add_subdirectory` or `FetchContent`

Works identically for **macOS**, **iOS**, and **iPadOS** CMake projects (`QJS_BUILD_CLI` and `QJS_ENABLE_INSTALL` automatically default to `OFF` when embedded):

```cmake
cmake_minimum_required(VERSION 3.20)
project(MyAppleApp LANGUAGES C CXX OBJC OBJCXX)

# Optional: force AUTO (native on macOS Release, PORTABLE on iOS/iPadOS/Debug)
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
    GIT_TAG        v0.17.0-turbo.9
    SOURCE_SUBDIR  vm
)
set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)
FetchContent_MakeAvailable(quickjs_turbo)

target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

> **Note for Xcode multi-config generators (`-G Xcode`) on macOS**:
> - Source-generated native assembly requires `-G Ninja` (for `compile_commands.json` / build ordering).
> - To use `-G Xcode` with the **native `MACOS_ARM64` / `MACOS_X86_64` backend**, first export a Python-free pregen bundle once with Ninja (`python3 vm/tools/common/export-pregen.py`), then pass `-DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=<path>` to your Xcode project (and build a `Release` / `RelWithDebInfo` configuration).
> - If you use `-G Xcode` without pregen (or build `Debug`), `QJS_FRAME_BACKEND=AUTO` automatically selects `PORTABLE`.

---

## 2. Standalone CMake Commands

### macOS Apple Silicon (`MACOS_ARM64` native)

```sh
# Full wrapper (build + CTest + install SDK)
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk-macos-arm64

# Or direct CMake:
cmake -S vm -B build/macos-arm64 -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
  -DQJS_FRAME_BACKEND=MACOS_ARM64 \
  -DCMAKE_INSTALL_PREFIX=out/sdk-macos-arm64
cmake --build build/macos-arm64 --parallel
cmake --install build/macos-arm64
```

### macOS Intel (`MACOS_X86_64` native)

```sh
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk-macos-x86_64
```

### macOS Universal (`arm64` + `x86_64`)

Because native Mach-O assembly is architecture-specific, build each slice separately and combine with `lipo`:

```sh
lipo -create \
  out/sdk-macos-arm64/lib/libqjs.a \
  out/sdk-macos-x86_64/lib/libqjs.a \
  -output out/libqjs-macos-universal.a
```

### iOS & iPadOS Device (`iphoneos`, `arm64`)

Requires full Xcode (`xcode-select -s /Applications/Xcode.app/Contents/Developer`). `QJS_BUILD_CLI` defaults to `OFF` automatically for `iOS`, `tvOS`, `watchOS`, and `visionOS`.

```sh
cmake -S vm -B build/ios-device -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DQJS_FRAME_BACKEND=PORTABLE \
  -DCMAKE_INSTALL_PREFIX=out/sdk-ios-device
cmake --build build/ios-device --parallel
cmake --install build/ios-device
```

### iOS & iPadOS Simulator (`iphonesimulator`, `arm64` / `x86_64`)

```sh
# Apple Silicon host simulator (arm64); use "arm64;x86_64" for fat simulator static lib
cmake -S vm -B build/ios-sim -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DQJS_FRAME_BACKEND=PORTABLE \
  -DCMAKE_INSTALL_PREFIX=out/sdk-ios-sim
cmake --build build/ios-sim --parallel
cmake --install build/ios-sim
```

### Consuming an Installed SDK via `find_package`

```cmake
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/out/sdk-macos-arm64") # or out/sdk-ios-device
find_package(quickjs-turbo CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

---

## 3. Building an Apple `XCFramework` (Xcode / Swift / Obj-C++)

For Xcode app targets (iOS, iPadOS, macOS) or Swift Package Manager binary targets, use the provided packaging script:

```sh
# iOS + iPadOS (device + simulator) XCFramework:
bash vm/tools/arm64/build/product-ios-arm64.sh build/apple-sdk out/apple-sdk

# Include native MACOS_ARM64 slice in the same XCFramework:
bash vm/tools/arm64/build/product-ios-arm64.sh build/apple-sdk out/apple-sdk --with-macos
```

This produces `out/apple-sdk/QuickJSTurbo.xcframework` with a generated `module.modulemap` (`module QuickJSTurbo`) so Swift files can directly `import QuickJSTurbo` and C/Objective-C++ files can `#include "quickjs.h"` and `#include "quickjs-turbo.h"`.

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
