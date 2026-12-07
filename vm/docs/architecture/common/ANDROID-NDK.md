# Android NDK Build & Integration Guide

QuickJS-Turbo supports **Android NDK r26+ (CI tested on r29)** (Clang + Bionic) with automatic backend selection via `-DQJS_FRAME_BACKEND=AUTO`:

- **`arm64-v8a` (64-bit ARM64)** → **`ANDROID_ARM64` native Turbo register-frame ASM VM** (`161` native AArch64 opcodes + zero-spill AArch64 CVM coroutine executor + Tier-5 VA constructors + Property IC + Hybrid GC + Portable RegExp + Realm Isolation + OOM-proof Hard Unwind).
- **`armeabi-v7a`, `x86_64`, `x86`** → **`PORTABLE` C** with the full cross-architecture Turbo overlay stack (Property IC, Hybrid GC, Portable RegExp, Realm Isolation, OOM-proof Hard Unwind, optional CDP debugger).
- **`BUILD_SHARED_LIBS=ON`, `CMAKE_BUILD_TYPE=Debug` (non-`NDEBUG` / `sizeof(JSString)==40`), `QJS_PROPERTY_IC=OFF`, or Sanitizers (`ASan`/`UBSan`)** → automatically falls back to **`PORTABLE` C** under `AUTO` (explicit `-DQJS_FRAME_BACKEND=ANDROID_ARM64` fails fast at configure time with a clear diagnostic).

## Backend & Compatibility Matrix

| Android ABI | Default (`AUTO`) Backend | Backend ID | PIC / `dlopen()` Safe | 16 KB ELF Page Alignment | API Level |
| :--- | :--- | ---: | :--- | :--- | :--- |
| `arm64-v8a` (static `libqjs.a` in JNI `.so`) | **`ANDROID_ARM64`** (native ASM VM) | `6` | Yes (zero `:tprel_*`, zero `x18`) | Yes (`-Wl,-z,max-page-size=16384`) | API 21–35+ |
| `armeabi-v7a` | `PORTABLE` | `0` | Yes | N/A (32-bit) | API 21–35+ |
| `x86_64` | `PORTABLE` | `0` | Yes | Yes (`-Wl,-z,max-page-size=16384`) | API 21–35+ |
| `x86` | `PORTABLE` | `0` | Yes | N/A (32-bit) | API 21–35+ |

### Android-Specific Hardening (`ANDROID_ARM64`)

1. **Zero `x18` platform register usage**: Android reserves `x18` for ShadowCallStack (SCS) on ARM64. All `ANDROID_ARM64` assembly sources and generated handlers are verified to contain zero `x18`/`w18` references.
2. **PIC-safe Bionic TLS across API 21–35+**: Instead of Linux local-exec `:tprel_*` TLS relocations (which fail inside `dlopen()`-ed Android JNI `.so` libraries and under API 21–28 `emutls`), `ANDROID_ARM64` consolidates its five fast-VM inline caches into a single 64-byte-aligned `_Thread_local` struct (`QJSAndroidArm64FastVMTLS`, 2,752 B) accessed via `qjs_android_arm64_get_fast_vm_tls()` and cached once per frame in `[x29, #112]`. This works identically under both `emutls` (API 21–28) and native Bionic `TLSDESC` (API 29+), and satisfies Bionic ARM64's `PT_TLS >= 64 B` alignment contract.
3. **Android 15+ 16 KB ELF page size**: Enabled by default (`QJS_ANDROID_16KB_PAGE_SIZE=ON`), propagating `-Wl,-z,max-page-size=16384` via `quickjs-turbo::qjs` `INTERFACE` link options so downstream Android 64-bit JNI `.so` libraries have all `PT_LOAD` segments aligned to `0x4000` (16 KB) with zero `TEXTREL` and Bionic-only `NEEDED` entries (`libm.so`, `libdl.so`, `libc.so`).
4. **Bionic pthreads**: CMake skips `-lpthread` on Android because Bionic provides POSIX threads directly in `libc.so`.

## Quick Build Commands

### 1. Single-ABI `arm64-v8a` Native ASM VM (`product-android-arm64.sh`)

```sh
export ANDROID_NDK_HOME=/path/to/android-ndk-r27c
bash vm/tools/arm64/build/product-android-arm64.sh build/android-arm64 out/sdk-android-arm64
```

Optional environment variables:

- `ANDROID_API=24` (default `24`; supports `21`–`35+`)
- `QJS_DEBUGGER=ON` (default `OFF`; also builds `libqjs-cdp-core.a` and `libqjs-cdp.a`)
- `QJS_BUILD_CLI=ON` (default `OFF`; also builds Android `qjs` and `qjsc` binaries)
- `QJS_BUILD_JOBS=8`

### 2. Multi-ABI Android NDK SDK + Verification (`vm/ci/build_android_ndk.py`)

Build `arm64-v8a` (`ANDROID_ARM64`), `armeabi-v7a` (`PORTABLE`), `x86_64` (`PORTABLE`), and optionally `x86` (`PORTABLE`), export the offline `android_arm64` pregen bundle, and verify ELF 16 KB alignment + JNI `.so` consumers:

```sh
python3 -B vm/ci/build_android_ndk.py \
  --ndk "$ANDROID_NDK_HOME" \
  --build build/android-ndk \
  --out out/sdk-android-ndk \
  --abis arm64-v8a,armeabi-v7a,x86_64 \
  --api 24 \
  --export-pregen \
  --verify-pregen \
  --verify-consumer \
  --verify-elf \
  --jobs 8
```

To also link static Bionic `arm64-v8a` test binaries and run them live under `qemu-aarch64` (requires `--api >= 29` and `qemu-user`):

```sh
python3 -B vm/ci/build_android_ndk.py \
  --ndk "$ANDROID_NDK_HOME" \
  --build build/android-ndk-api29 \
  --out out/sdk-android-ndk-api29 \
  --abis arm64-v8a,armeabi-v7a,x86_64,x86 \
  --api 29 \
  --debugger ON \
  --export-pregen \
  --verify-pregen \
  --verify-consumer \
  --verify-elf \
  --verify-qemu \
  --jobs 8
```

Output SDK layout:

```text
out/sdk-android-ndk/
├── arm64-v8a/          # ANDROID_ARM64 native ASM VM (lib/libqjs.a, include/, lib/cmake/quickjs-turbo/)
├── armeabi-v7a/        # PORTABLE C + full Turbo overlays
├── x86_64/             # PORTABLE C + full Turbo overlays
├── pregen/
│   └── android_arm64/  # Python-free offline ASM bundle + PREGEN-MANIFEST.json
└── android-ndk-manifest.json
```

## Integrating into Android Apps (Gradle + CMake)

### Option A: Vendor Source with `add_subdirectory()`

In `app/build.gradle.kts`:

```kotlin
android {
    defaultConfig {
        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a", "x86_64")
        }
        externalNativeBuild {
            cmake {
                arguments(
                    "-DQJS_FRAME_BACKEND=AUTO",
                    "-DQJS_PROPERTY_IC=ON",
                    // Optional: enable Chrome DevTools Protocol engine
                    // "-DQJS_DEBUGGER=ON",
                    // Optional: Python-free offline build using exported android_arm64 bundle
                    // "-DQJS_USE_PREGEN_ASM=ON",
                    // "-DQJS_PREGEN_DIR=${rootDir}/third_party/quickjs-turbo-pregen",
                )
            }
        }
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
        }
    }
}
```

In `app/src/main/cpp/CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.22)
project(my_js_jni LANGUAGES C CXX)

add_subdirectory(third_party/quickjs-turbo/vm quickjs-turbo-build)

add_library(my_js_jni SHARED jni_bridge.cpp)
target_link_libraries(my_js_jni PRIVATE quickjs-turbo::qjs log)
# Optional when -DQJS_DEBUGGER=ON:
# target_link_libraries(my_js_jni PRIVATE quickjs-turbo::qjs-cdp-core)
```

Under `add_subdirectory()`, `QJS_BUILD_CLI` and `QJS_ENABLE_INSTALL` automatically default to `OFF`, host LTO (`-flto`) stays enabled on your JNI library while `qjs`/`qjs-core` isolate `-fno-lto` locally, and `quickjs-turbo::qjs` automatically propagates `-Wl,-z,max-page-size=16384` to `my_js_jni` on 64-bit Android.

### Option B: Consume Prebuilt Multi-ABI SDK via `find_package()`

Android's `android.toolchain.cmake` sets `CMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY`, so append the per-ABI SDK directory from the unpacked `quickjs-turbo-<tag>-android-ndk-sdk.tar.gz` to `CMAKE_FIND_ROOT_PATH`:

```cmake
list(APPEND CMAKE_FIND_ROOT_PATH "${QUICKJS_TURBO_ANDROID_SDK}/${ANDROID_ABI}")
find_package(quickjs-turbo CONFIG REQUIRED)

add_library(my_js_jni SHARED jni_bridge.cpp)
target_link_libraries(my_js_jni PRIVATE quickjs-turbo::qjs log)
```

### Runtime Verification via `quickjs-turbo.h`

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

QJSTurboInfo info = {0};
info.struct_size = (uint32_t)sizeof(info);
QJS_GetTurboInfo(rt, &info);
/* On arm64-v8a: info.backend == QJS_TURBO_BACKEND_ANDROID_ARM64 (6),
 *               strcmp(info.backend_name, "ANDROID_ARM64") == 0.
 * On armeabi-v7a / x86_64 / x86: info.backend == QJS_TURBO_BACKEND_C_FALLBACK (0). */
```

## Offline Python-Free Android Builds (`QJS_USE_PREGEN_ASM=ON`)

Gradle CI machines without Python can build `ANDROID_ARM64` directly from the exported `android_arm64` bundle (verified by SHA-256 against `PREGEN-MANIFEST.json`):

```sh
cmake -S vm -B build/android-arm64-offline -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24 \
  -DCMAKE_BUILD_TYPE=Release \
  -DQJS_FRAME_BACKEND=ANDROID_ARM64 \
  -DQJS_PROPERTY_IC=ON \
  -DQJS_USE_PREGEN_ASM=ON \
  -DQJS_PREGEN_DIR=/path/to/pregen
cmake --build build/android-arm64-offline --parallel
```

> [!NOTE]
> The pregen bundle's `property_ic`, `debugger`, and `realm_isolation` settings must match the consumer CMake options (validated automatically at configure time).

## Chrome DevTools Inspector on Android (`QJS_DEBUGGER=ON`)

- Link `quickjs-turbo::qjs-cdp-core` to embed the zero-socket CDP JSON protocol engine (`quickjs-turbo-debug.h`) over your own Android bridge (e.g., ADB forward, OkHttp WebSocket, or Flipper/DevTools transport) with zero `socket`/`pthread` dependencies in `libqjs-cdp-core.a`.
- Or link `quickjs-turbo::qjs-cdp` to use the built-in loopback POSIX WebSocket inspector server (`adb forward tcp:9229 tcp:9229`).

## Native Benchmarking on Linux ARM64 Hosts (Static Bionic, without `node --jitless`)

Because Android `arm64-v8a` and Linux `aarch64` share the AArch64 ISA and Linux kernel syscall ABI, a static Bionic API 29+ `qjs-static-bionic` CLI (`--build-static-bench-cli`) executes natively at full hardware speed on Linux ARM64 hosts (`e_machine == 183`, zero QEMU overhead).

`vm/tools/common/bench/linux-build-peers.py --android-cohort` builds the static Bionic Android `ANDROID_ARM64` binary (and optional `--android-portable` baseline) and generates `engines.json` for `linux-peers.py` **excluding `node --jitless`**:

```sh
python3 -B vm/tools/common/bench/linux-build-peers.py \
  --output /var/tmp/qjs-android-bench \
  --android-cohort \
  --android-ndk "$ANDROID_NDK_HOME" \
  --qjs /path/to/linux-aarch64/qjs

python3 -B vm/tools/common/bench/linux-peers.py all \
  --corpus /path/to/corpus \
  --engines /var/tmp/qjs-android-bench/engines.json \
  --output /var/tmp/qjs-android-bench-results \
  --cpu 1
```

### Measured Graviton2 Results (post-`turbo.9` dev snapshot `0c9dce8c`, 2026-12-06, CPU 1, static Bionic NDK r27c API 29, no `node --jitless`)

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Android `arm64-v8a` (`ANDROID_ARM64`, `0c9dce8c`)** | **1,305.8** | **58.98** | **226.40** | 173.1 | 10.05 | 203.93 |
| Android `arm64-v8a` (`PORTABLE`, `0c9dce8c`) | 1,034.7 | 82.97 | 252.42 | 155.7 | 9.12 | 213.48 |
| Linux ARM64 (`LINUX_AARCH64`, GCC 13) | 1,356.6 | 57.39 | 206.07 | 172.1 | 11.92 | 199.53 |
| Stock QuickJS-NG `0.17.0` | 710.1 | 104.37 | 343.45 | 155.4 | 10.21 | 138.21 |

`ANDROID_ARM64` delivers **1.84×** V8-v7, **1.77×** micro56, and **1.52×** JetStream-17 over Stock QuickJS-NG `0.17.0`, and **+26.2%** V8-v7 / **1.41×** micro56 / **−10.3%** JetStream-17 over Android `PORTABLE`. In a separate single-case follow-up binary (`8b121a08`, Hybrid GC fix), Android `typescript-octane` peak RSS dropped from **203.93 MiB → 146.16 MiB** (**−28.3%**). See [full per-workload report & binary SHA-256 receipts](../../benchmarks/turbo.10/android-arm64.md).

