# Native macOS ARM64 (`MACOS_ARM64`)

`MACOS_ARM64` runs the native register VM and coroutine executor on little-endian LP64 Darwin ARM64. Compatible Apple Silicon configurations select it automatically with `QJS_FRAME_BACKEND=AUTO`. An explicit `MACOS_ARM64` request reports unsupported configurations during configure. Select `PORTABLE` for a C-only build; `AUTO` falls back to `PORTABLE` for shared libraries, sanitizer builds, and other unsupported toolchain or VM options.

Use an optimized configuration with `NDEBUG` defined. `Debug`, an explicit `-O0` in the selected C flags, or `QJS_AARCH64_VM_INSTRUMENT=ON` triggers the same fallback. A multi-config pregen build selects the backend once, so every configuration listed in `CMAKE_CONFIGURATION_TYPES` must satisfy these conditions. Single-config builds inspect only the selected configuration. Inherited C options are checked after their configuration and language expressions are evaluated; if options or definitions depend on a parent target, the isolated ABI probe cannot qualify them (`AUTO` selects `PORTABLE`, and an explicit native request reports the reason).

Source and pregen builds require fast VM, number dataflow, linear return, and the native worker features enabled by default. Source builds can disable `QJS_INTERP_FRAME_ARRAY_OWN` and `QJS_INTERP_FRAME_STACK_INSERT`; for pregen builds these settings must match the values recorded in `VM.json`.

## Source and SDK Build

Use an ARM64 Apple Clang toolchain, CMake 3.20+, Ninja, Python 3.9+, and Xcode Command Line Tools providing `otool` and `dwarfdump`:

```sh
cmake -S vm -B build/macos-arm64 -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=MACOS_ARM64 \
  -DQJS_FRAME_BUILD_TESTS=ON
cmake --build build/macos-arm64 --parallel
ctest --test-dir build/macos-arm64 --output-on-failure
cmake --install build/macos-arm64 --prefix out/sdk-macos-arm64
```

Check `interpreter-backend.json` for the effective backend. Source builds also write `BUILD.json` and `native-macho-arm64.txt`. The installed SDK supports `find_package(quickjs-turbo CONFIG REQUIRED)` with `quickjs-turbo::qjs`. The public QuickJS-NG `0.17.0` C ABI and bytecode version are shared with the other backends.

## Python-Free Pregen Build

Export from the completed native source build. The exporter verifies the Mach-O adaptation receipt and the generated C dispatch and opcode includes before writing the file manifest:

```sh
python3 vm/tools/common/export-pregen.py --source vm \
  --build build/macos-arm64 --output out/pregen
cmake -S vm -B build/macos-arm64-pregen -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=MACOS_ARM64 \
  -DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR="$PWD/out/pregen"
cmake --build build/macos-arm64-pregen --parallel
```

`QJS_PREGEN_DIR` points to the parent of `macos_arm64`. Use a bundle from the matching source and build configuration. CMake verifies the manifest, upstream revision, and file hashes. `QJS_FRAME_BUILD_TESTS` enables test tools that use Python; leave it off for Python-free SDK builds.

To test backend selection and bundle compatibility on Apple Silicon:

```sh
python3 vm/tests/arm64/test_macos_arm64_config.py \
  --pregen out/pregen --output build/macos-arm64-config-review
```

## Architecture

`vm/tools/arm64/macos/` translates the generated AArch64 VM and C overlays to Darwin AAPCS64 and Mach-O. The native VM and CVM occupy 128-byte-aligned `__TEXT,__qjs_vm` and `__TEXT,__qjs_cvm` sections. The CLI uses an `ld64` order file tracked as a link dependency, and the SDK retains native unwind information.

## `v0.17.0-turbo.9` Alignment & 5-Role Peer Receipt (2026-12-06)

After merging `main` (`turbo.9+`, Waves F1–F11 / L1–L3, CDP hard-unwind), unifying Darwin TLS and hot codegen, and modularizing the Mach-O adapter, a full five-role same-host receipt (Apple M1 `iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims`) recorded:

| Suite | Turbo .9 | Density | Node `--jitless` | Bellard `-O3` | Stock NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,402.0** | 3,403.8 | 3,172.5 | 2,083.3 | 1,834.6 |
| micro56 ns/op (6 blocks) ↓ | **21.55** | 21.55 | 30.30 | 37.04 | 38.25 |
| JetStream-17 body ms ↓ | **80.28** | 80.10 | 79.62 | 119.72 | 131.20 |
| JetStream-17 cold ms ↓ | **80.46** | 80.34 | 85.19 | 120.51 | 132.06 |
| JetStream-17 median MiB ↓ | **11.30** | 11.24 | 73.65 | 9.90 | 10.30 |

- **vs Stock NG**: `1.85×` V8-v7 · `1.77×` micro56 · `1.63×` JetStream-17 (`16/17`).
- **vs Bellard `2026-06-04` (`-O3 -DNDEBUG`)**: `1.63×` V8-v7 · `1.72×` micro56 · `1.49×` JS-17.
- **vs Node `v20.10.0 --jitless`**: **+7.2%** V8-v7 · **1.41×** micro56 · `99.2%` JS-17 warm (`8/17` wins) · **+5.9%** JS-17 cold · **6.5×** lower median JetStream peak RSS.
- **`typescript-octane` peak RSS note**: the `~222 MiB` peak RSS (vs `~130 MiB` Stock NG) is shared across non-Windows builds (`PORTABLE` also peaks at `~213 MiB`) and comes from the low-yield full-GC threshold backoff in `vm/src/common/memory/hybrid-gc.inc` (`#ifndef _WIN32`). Disabling partial-cycle GC (`QJS_DISABLE_PARTIAL_CYCLE=1`) reduces peak RSS to `147.0 MiB` (Darwin physical peak memory footprint `125.2 MiB` vs Stock `118.3 MiB`).

## Historical Bring-Up Qualification (2026-12-03, `f9cda55` + port)

Built on an Apple M1 Pro running macOS 27.2.1 with Apple Clang 21:

- Source-built `qjs` SHA-256: `9d514a5f17e0feb80d3ad81e2b9b40e19a1248e5764ca3d22b9fdf912a4807f8`
- Pregen `qjs` SHA-256 (`pregenerated_asm=1`): `1e0033ed7bbe9bd1bd8f2fa83680eeb5cdcab84f49d26d953957a12099edb523`
- Both passed `251/251` CTest cases, all 3 SDK consumer tests (including native unwind), `82,220` Test262 tests (`40` inherited Stock failures, `0` new), `672` differential fuzz checks across `96` seeds, and all 19 pinned upstream SHA-256 hashes.

| Suite (12 blocks, 176 serial launches) | Candidate | `PORTABLE` | Prior native | Stock NG |
| --- | ---: | ---: | ---: | ---: |
| V8-v7 score ↑ | 3,436.998 | 2,628.077 | 3,380.212 | 1,858.831 |
| micro56 ns/op ↓ | 20.627 | 30.248 | 22.454 | 36.414 |
| JetStream-17 body ms ↓ | 77.970 | 100.762 | 80.158 | 126.738 |

A separate six-block `micro56` check compared direct loading (`20.785` vs `36.465 ns/op`, `1.754×`) and `std.loadScript` (`21.197` vs `37.506 ns/op`, `1.769×`). Peak RSS and post-GC compiler heap measurements are in [macos-arm64-memory.md](../../benchmarks/turbo.8/macos-arm64-memory.md).

- Full `turbo.9` receipt and per-workload tables: [macos-arm64.md](../../benchmarks/turbo.9/macos-arm64.md)
- Apple CMake & iOS/iPadOS integration: [APPLE-CMAKE.md](../common/APPLE-CMAKE.md)
