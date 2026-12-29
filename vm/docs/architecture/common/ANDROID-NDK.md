# Android NDK Build & Integration Guide

QuickJS-Turbo supports **Android NDK r26+ (CI tested on r29)** (Clang + Bionic) with automatic backend selection via `-DQJS_FRAME_BACKEND=AUTO`:

- **`arm64-v8a` (64-bit ARM64)** → **`ANDROID_ARM64` native Turbo register-frame ASM VM** (`161` native AArch64 opcodes + zero-spill AArch64 CVM coroutine executor + Tier-5 VA constructors + default-on three-tier `QJS_BASELINE_JIT` `TJIT` + `RJIT` + Property IC + Hybrid GC + Portable RegExp + Realm Isolation + OOM-proof Hard Unwind).
- **`x86_64` (64-bit x86-64)** → **`ANDROID_X86_64` native Turbo register-frame ASM VM** (`198` native ELF64 x86-64 handlers + native CVM coroutine executor + `82` C bridge targets + default-on three-tier `QJS_BASELINE_JIT` `TJIT` + `RJIT` + Property IC + Hybrid GC + Portable RegExp + Realm Isolation + OOM-proof Hard Unwind).
- **`armeabi-v7a`, `x86` (32-bit ABIs)** → **`PORTABLE` C** with the full cross-architecture Turbo overlay stack (Property IC, Hybrid GC, Portable RegExp, Realm Isolation, OOM-proof Hard Unwind, optional CDP debugger).
- **`BUILD_SHARED_LIBS=ON`, `CMAKE_BUILD_TYPE=Debug` (non-`NDEBUG` / `sizeof(JSString)==40`), `QJS_PROPERTY_IC=OFF`, or Sanitizers (`ASan`/`UBSan`)** → automatically falls back to **`PORTABLE` C** under `AUTO` (explicit `-DQJS_FRAME_BACKEND=ANDROID_ARM64` or `-DQJS_FRAME_BACKEND=ANDROID_X86_64` fails fast at configure time with a clear diagnostic).

## Backend & Compatibility Matrix

| Android ABI | Default (`AUTO`) Backend | Backend ID | PIC / `dlopen()` Safe | 16 KB ELF Page Alignment | API Level |
| :--- | :--- | ---: | :--- | :--- | :--- |
| `arm64-v8a` (static `libqjs.a` in JNI `.so`) | **`ANDROID_ARM64`** (native ASM VM + default-on `TJIT`/`RJIT`) | `6` | Yes (zero `:tprel_*`, zero `x18`, 4-slot `tpidr_el0` TCB cache) | Yes (`-Wl,-z,max-page-size=16384`) | API 21–35+ |
| `x86_64` (static `libqjs.a` in JNI `.so`) | **`ANDROID_X86_64`** (native ASM VM + default-on `TJIT`/`RJIT`) | `8` | Yes (`-fPIC`, zero local-exec/initial-exec TLS, 4-slot read-only `%fs:0` TCB cache, zero `__cpu_model`) | Yes (`-Wl,-z,max-page-size=16384`) | API 21–35+ |
| `armeabi-v7a` | `PORTABLE` | `0` | Yes | N/A (32-bit) | API 21–35+ |
| `x86` | `PORTABLE` | `0` | Yes | N/A (32-bit) | API 21–35+ |

### Android-Specific Hardening (`ANDROID_ARM64` & `ANDROID_X86_64`)

1. **Zero `x18` platform register usage (`ANDROID_ARM64`)**: Android reserves `x18` for ShadowCallStack (SCS) on ARM64. All `ANDROID_ARM64` assembly sources, generated handlers, and AArch64 `TJIT`/`RJIT` emitters are verified to contain zero `x18`/`w18` references.
2. **PIC-safe Bionic TLS across API 21–35+ (`ANDROID_ARM64` & `ANDROID_X86_64`)**:
   - `ANDROID_ARM64` consolidates its ten fast-VM inline caches into a single 64-byte-aligned `_Thread_local` struct (`QJSAndroidArm64FastVMTLS`, 2,752 B) accessed via a PIC-safe 4-slot read-only `tpidr_el0` TCB cache (`qjs_android_arm64_get_fast_vm_tls()`) and cached once per frame in `[x29, #112]`.
   - `ANDROID_X86_64` compiles all C and ELF64 assembly sources with `-fPIC`, consolidates the same ten hot caches into a PIC-safe 4-slot read-only `%fs:0` TCB unified TLS cache (`QJSAndroidX86FastVMTLS`, zero `@TPOFF`/`tls_model("local-exec"/"initial-exec")`), and validates `libqjs.a` for zero `R_X86_64_TPOFF32`, `R_X86_64_TPOFF64`, `R_X86_64_GOTTPOFF`, `R_X86_64_32`, `R_X86_64_32S`, and `__cpu_model` relocations. Both API 21–28 (`emutls`, with DSO constructor key ordering) and API 29+ (`TLSLD` + `__tls_get_addr`) link cleanly into `dlopen()`-ed JNI `.so` libraries with `-Wl,-z,text` (`0 TEXTREL`).
3. **Android 15+ 16 KB ELF page size & Dynamic W^X JIT Arena**: Enabled by default (`QJS_ANDROID_16KB_PAGE_SIZE=ON`), propagating `-Wl,-z,max-page-size=16384` via `quickjs-turbo::qjs` `INTERFACE` link options so downstream Android 64-bit JNI `.so` libraries have all `PT_LOAD` segments aligned to `0x4000` (16 KB) with zero `TEXTREL` and Bionic-only `NEEDED` entries (`libm.so`, `libdl.so`, `libc.so`). With default `QJS_BASELINE_JIT=AUTO` (enabled on `ANDROID_ARM64` and `ANDROID_X86_64`), `tjit_os_page_size()` queries `sysconf(_SC_PAGESIZE)` dynamically (supporting both `4 KiB` and `16 KiB` kernels), emits ASLR-safe 64-bit indirect calls across `> 2 GiB` `mmap` distances, and falls back gracefully to Tier-0 TVM if SELinux denies `PROT_EXEC` (or pass `-DQJS_BASELINE_JIT=OFF` / `QJS_BASELINE_JIT=0` for strict zero-JIT).
4. **Bionic pthreads**: CMake skips `-lpthread` on Android because Bionic provides POSIX threads directly in `libc.so`.

## Quick Build Commands

### 1. Single-ABI Native ASM VM (`product-android-arm64.sh` & `build_android_ndk.py`)

```sh
export ANDROID_NDK_HOME=/path/to/android-ndk-r27c

# arm64-v8a (ANDROID_ARM64):
bash vm/tools/arm64/build/product-android-arm64.sh build/android-arm64 out/sdk-android-arm64

# x86_64 (ANDROID_X86_64):
python3 -B vm/ci/build_android_ndk.py \
  --ndk "$ANDROID_NDK_HOME" \
  --build build/android-x86_64 \
  --out out/sdk-android-x86_64 \
  --abis x86_64 \
  --api 24
```

Optional environment variables:

- `ANDROID_API=24` (default `24`; supports `21`–`35+`)
- `QJS_BASELINE_JIT=AUTO|ON|OFF` (default `AUTO`, which follows TVM and enables three-tier `TJIT` + `RJIT` on `ANDROID_ARM64` and `ANDROID_X86_64`, and disables JIT on `PORTABLE` ABIs)
- `QJS_DEBUGGER=ON` (default `OFF`; also builds `libqjs-cdp-core.a` and `libqjs-cdp.a`)
- `QJS_BUILD_CLI=ON` (default `OFF`; also builds Android `qjs` and `qjsc` binaries)
- `QJS_BUILD_JOBS=8`

### 2. Multi-ABI Android NDK SDK + Verification (`vm/ci/build_android_ndk.py`)

Build `arm64-v8a` (`ANDROID_ARM64`), `armeabi-v7a` (`PORTABLE`), `x86_64` (`ANDROID_X86_64`), and optionally `x86` (`PORTABLE`), export the offline `android_arm64` and `android_x86_64` pregen bundles, and verify ELF 16 KB alignment + JNI `.so` consumers:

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

To also link static Bionic `arm64-v8a` and `x86_64` test binaries (with default-ON `QJS_BASELINE_JIT=AUTO` or explicit `--baseline-jit ON`) and run them live under `qemu-aarch64` / `qemu-x86_64` on both `4 KiB` and `16 KiB` (`-p 16384`) page sizes (requires `--api >= 29` and `qemu-user`):

```sh
python3 -B vm/ci/build_android_ndk.py \
  --ndk "$ANDROID_NDK_HOME" \
  --build build/android-ndk-api29 \
  --out out/sdk-android-ndk-api29 \
  --abis arm64-v8a,armeabi-v7a,x86_64,x86 \
  --api 29 \
  --debugger ON \
  --baseline-jit ON \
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
├── arm64-v8a/            # ANDROID_ARM64 native ASM VM (+ default-on TJIT/RJIT)
├── armeabi-v7a/          # PORTABLE C + full Turbo overlays
├── x86_64/               # ANDROID_X86_64 native ASM VM (+ default-on TJIT/RJIT)
├── pregen/
│   ├── android_arm64/    # Python-free offline ASM bundle + PREGEN-MANIFEST.json
│   └── android_x86_64/   # Python-free offline ASM bundle + PREGEN-MANIFEST.json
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
                    // QJS_BASELINE_JIT defaults to AUTO (enables TJIT+RJIT on arm64-v8a & x86_64).
                    // Optional: force strict zero-JIT / zero-RWX mode:
                    // "-DQJS_BASELINE_JIT=OFF",
                    // Optional: enable Chrome DevTools Protocol engine
                    // "-DQJS_DEBUGGER=ON",
                    // Optional: Python-free offline build using exported android_arm64 / android_x86_64 bundles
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
 * On x86_64:    info.backend == QJS_TURBO_BACKEND_ANDROID_X86_64 (8),
 *               strcmp(info.backend_name, "ANDROID_X86_64") == 0.
 * On armeabi-v7a / x86: info.backend == QJS_TURBO_BACKEND_C_FALLBACK (0). */
```

## Offline Python-Free Android Builds (`QJS_USE_PREGEN_ASM=ON`)

Gradle CI machines without Python can build `ANDROID_ARM64` and `ANDROID_X86_64` directly from the exported `android_arm64` and `android_x86_64` bundles (verified by SHA-256 against `PREGEN-MANIFEST.json`):

```sh
cmake -S vm -B build/android-x86_64-offline -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=x86_64 \
  -DANDROID_PLATFORM=android-24 \
  -DCMAKE_BUILD_TYPE=Release \
  -DQJS_FRAME_BACKEND=ANDROID_X86_64 \
  -DQJS_PROPERTY_IC=ON \
  -DQJS_USE_PREGEN_ASM=ON \
  -DQJS_PREGEN_DIR=/path/to/pregen
cmake --build build/android-x86_64-offline --parallel
```

> [!NOTE]
> The pregen bundle's `property_ic`, `debugger`, `realm_isolation`, `baseline_jit`, and `debug_build` settings must match the consumer CMake options (validated automatically at configure time).

## Chrome DevTools Inspector on Android (`QJS_DEBUGGER=ON`)

- Link `quickjs-turbo::qjs-cdp-core` to embed the zero-socket CDP JSON protocol engine (`quickjs-turbo-debug.h`) over your own Android bridge (e.g., ADB forward, OkHttp WebSocket, or Flipper/DevTools transport) with zero `socket`/`pthread` dependencies in `libqjs-cdp-core.a`.
- Or link `quickjs-turbo::qjs-cdp` to use the built-in loopback POSIX WebSocket inspector server (`adb forward tcp:9229 tcp:9229`).

## Native Benchmarking on Linux Hosts (Static Bionic, without `node --jitless`)

Because Android `arm64-v8a` / `x86_64` and Linux `aarch64` / `x86_64` share their respective ISAs and Linux kernel syscall ABIs, a static Bionic API 29+ `qjs-static-bionic` CLI (`--build-static-bench-cli`) executes natively at full hardware speed on matching Linux hosts (zero QEMU overhead).

`vm/tools/common/bench/linux-build-peers.py --android-cohort` builds the static Bionic Android binary (and optional `--android-portable` baseline) and generates `engines.json` for `linux-peers.py` **excluding `node --jitless`**:

```sh
python3 -B vm/tools/common/bench/linux-build-peers.py \
  --output /var/tmp/qjs-android-bench \
  --android-cohort \
  --android-ndk "$ANDROID_NDK_HOME" \
  --qjs-tjit /path/to/linux-aarch64/qjs-tjit \
  --skip-primjs \
  --skip-hermes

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
