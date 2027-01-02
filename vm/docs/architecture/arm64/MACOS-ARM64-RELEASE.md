# Native macOS ARM64 (`MACOS_ARM64`)

Current release: [`v0.18.0-turbo.6`](../../releases/v0.18.0-turbo.6.md) · `f74ea02a` · [5-engine TJIT/TVM/PORTABLE/Bellard/NG suite & C→JS report](../../benchmarks/turbo.6/macos-arm64.md) ([JSON receipt](../../benchmarks/turbo.6/macos-arm64.json)). Historical interpreter baseline: **v0.18.0-turbo.4 on Apple M1** · `803b431c` · [suite results](../../benchmarks/turbo.4/macos-arm64-pr56.md) and [C→JS timings](../../benchmarks/turbo.4/nsh-jscall-macos-arm64-pr56.md) compared with turbo.3.

`MACOS_ARM64` runs the native register VM, coroutine executor, and (on macOS `TARGET_OS_OSX`, default-ON `QJS_BASELINE_JIT=AUTO`) three-tier Baseline JIT (`TJIT+RJIT`) on little-endian LP64 Darwin ARM64 (iOS, iPadOS, tvOS, watchOS, visionOS, and Mac Catalyst compile with zero JIT / zero RWX). Compatible Apple Silicon configurations select it automatically with `QJS_FRAME_BACKEND=AUTO` (and support native VM ASan/UBSan + `QJS_ASAN_POISON_ARENA=ON` with `-DQJS_SANITIZE_NATIVE_VM=ON`; see [STABILITY-TESTING.md](../common/STABILITY-TESTING.md)). An explicit `MACOS_ARM64` request reports unsupported configurations during configure. Select `PORTABLE` for a C-only build; `AUTO` falls back to `PORTABLE` for shared libraries, default sanitizer builds without `QJS_SANITIZE_NATIVE_VM=ON`, TSan/MSan, and other unsupported toolchain or VM options.

Use an optimized configuration with `NDEBUG` defined. `Debug` or an explicit `-O0` in the selected C flags triggers the same fallback. A multi-config pregen build selects the backend once, so every configuration listed in `CMAKE_CONFIGURATION_TYPES` must satisfy these conditions. Single-config builds inspect only the selected configuration. Inherited C options are checked after their configuration and language expressions are evaluated; if options or definitions depend on a parent target, the isolated ABI probe cannot qualify them (`AUTO` selects `PORTABLE`, and an explicit native request reports the reason).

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

Check `interpreter-backend.json` for the effective backend. Source builds also write `BUILD.json` and `native-macho-arm64.txt`. The installed SDK supports `find_package(quickjs-turbo CONFIG REQUIRED)` with `quickjs-turbo::qjs`. The public QuickJS-NG `0.18.0` C ABI and bytecode version are shared with the other backends.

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

## `v0.18.0-turbo.3` 6-Role Peer & `nsh_jscall` Receipt (2026-12-17, `b4f21ad4`)

Built on official QuickJS-NG `v0.18.0` (`d7215b0ad3`) with unified QBC v2 lazy bytecode & multi-entry closures (#41, #45), Capsid `v0.6.1` memory-density & embedder safety guards (#44), and 2026-12-16 audit closures (#43, #46; `274/274` CTest 100% PASS), a full 6-engine same-session receipt including `v0.18.0-turbo.2` (`04dc9686`) on Apple M1 (`iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core lock) recorded:

| Suite | Turbo 0.18-t.3 | Turbo 0.18-t.2 | Density | Node `--jitless` | Bellard `-O3` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,537.5** | 3,465.4 | 3,530.6 | 3,173.9 | 2,077.7 | 1,849.8 |
| V8-v7 peak MiB ↓ | **163.5** | 163.3 | 163.6 | 321.3 | 152.4 | 160.9 |
| micro56 ns/op (6 blocks) ↓ | **21.40** | 21.54 | 21.45 | 30.31 | 37.06 | 38.16 |
| JetStream-17 body ms ↓ | **77.98** | 78.72 | 78.10 | 79.45 | 119.65 | 130.69 |
| JetStream-17 cold ms ↓ | **79.61** | 80.56 | 79.69 | 84.73 | 120.43 | 131.36 |
| JetStream-17 median MiB ↓ | **10.33** | 10.44 | 10.09 | 73.67 | 9.92 | 10.39 |

- **vs same-session `v0.18.0-turbo.2` (`04dc9686`)**: **+2.08%** V8-v7 (`3,465.4 → 3,537.5`, **8/8** subtests improved including **`Crypto` +12.33%** `1,985.9 → 2,230.7`, `DeltaBlue` **+1.69%**, `RayTrace` **+1.01%**), **−0.67%** micro56 (`21.54 → 21.40 ns/op`), **−0.95%** JetStream-17 body (`78.72 → 77.98 ms`, **12/17** faster including `crypto` **−9.75%**, `Air` **−4.68%**, `pdfjs` **−3.29%**, `prettier-wtb` **−2.61%**, `bigint-noble-ed25519` **−2.14%**, `lazy-collections` **−2.09%**, `acorn-wtb` **−1.96%**), and **−1.18%** JetStream-17 cold (`80.56 → 79.61 ms`).
- **vs Node `v20.10.0 --jitless`**: **+11.5%** V8-v7 (`5/8`) · **1.42×** micro56 · **101.89%** JS-17 warm (`77.98` vs `79.45 ms`, `8/17` wins) · **+6.4%** JS-17 cold · **2.0×** lower V8 peak RSS and **7.1×** lower median JetStream peak RSS (`10.33` vs `73.67 MiB`).
- **C→JS Root Call (`nsh_jscall`, 6 alternating blocks, median ns/call)**: geomean **54.33 ns** (**−18.8%** vs `NO_SL_FILTER` `66.92 ns`, **1.21×** NG `0.18.0` `65.71 ns`) — `reactive_thunk` **107.60 ns** (**−40.3%** vs `NO_SL`, **1.40×** NG), `prop_getter_thunk` **155.90 ns** (**−35.9%**, **1.18×** NG), `mount_component` **308.35 ns** (**−27.4%**, **1.72×** NG), while `js_loop_closure_leaf` reaches **16.15 ns** (**−25.2%** vs `NO_MIN_FRAME` `21.60 ns`, **1.69×** NG).

## `v0.18.0-turbo.2` 6-Role Peer & `nsh_jscall` Receipt (2026-12-15, `4581f664`)

Built on official QuickJS-NG `v0.18.0` (`d7215b0ad3`) with Hybrid GC Wave G1 (#37), opt-in GUI Frame-Budget GC Scheduler Wave G1.5 (#38), and 2026-12-15 audit closures (`274/274` CTest including `HYBRID_GC_WAVE1_PASS` and `GC_FRAME_SCHEDULER_PASS`), a full 6-engine same-session receipt including `v0.18.0-turbo.1` (`c77992b4`) on Apple M1 (`iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core lock) recorded:

| Suite | Turbo 0.18-t.2 | Turbo 0.18-t.1 | Density | Node `--jitless` | Bellard `-O3` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,462.1** | 3,467.4 | 3,458.3 | 3,176.2 | 2,079.1 | 1,845.3 |
| V8-v7 peak MiB ↓ | **163.5** | 163.4 | 163.4 | 321.4 | 152.4 | 161.0 |
| micro56 ns/op (6 blocks) ↓ | **21.57** | 21.39 | 21.58 | 30.33 | 37.42 | 38.15 |
| JetStream-17 body ms ↓ | **78.74** | 78.51 | 78.84 | 79.40 | 120.61 | 131.24 |
| JetStream-17 cold ms ↓ | **80.63** | 80.23 | 81.40 | 84.88 | 120.32 | 131.75 |
| JetStream-17 median MiB ↓ | **10.45** | 10.20 | 10.01 | 73.48 | 9.91 | 10.39 |

- **vs same-session `v0.18.0-turbo.1` (`c77992b4`)**: **`EarleyBoyer` +1.48%** (`4,794.9 → 4,865.9`), `Air` −0.81%, `cdjs` −0.57%, `typescript-octane` −0.49%, and `nsh_jscall` geomean **−0.6%** (`54.15 → 53.80 ns/call`), with default-OFF Wave G1.5 overhead within noise across V8-v7 (−0.15%) and JetStream-17 (+0.29%).
- **vs Node `v20.10.0 --jitless`**: **+9.0%** V8-v7 (`5/8`) · **1.41×** micro56 · **100.84%** JS-17 warm (`78.74` vs `79.40 ms`, `8/17` wins) · **+5.3%** JS-17 cold · **2.0×** lower V8 peak RSS and **7.0×** lower median JetStream peak RSS (`10.45` vs `73.48 MiB`).
- **C→JS Root Call (`nsh_jscall`, 6 alternating blocks, median ns/call)**: geomean **53.80 ns** (**−20.0%** vs `NO_SL_FILTER` `67.22 ns`, **1.22×** NG `0.18.0` `65.88 ns`) — `reactive_thunk` **107.00 ns** (**−41.3%** vs `NO_SL`, **1.45×** NG), `prop_getter_thunk` **155.70 ns** (**−36.0%**, **1.18×** NG), `mount_component` **306.50 ns** (**−29.1%**, **1.74×** NG), while `js_loop_closure_leaf` reaches **15.60 ns** (**−27.8%** vs `NO_MIN_FRAME` `21.60 ns`, **1.71×** NG).

## `v0.18.0-turbo.1` 5-Role Peer & `nsh_jscall` Receipt (2026-12-14, `f2187e99`)

Aligned to official QuickJS-NG `v0.18.0` (`d7215b0ad3`) with PR #32–#35 hardening, a full same-host receipt (Apple M1 `iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core lock) recorded:

| Suite | Turbo 0.18-t.1 | Density | Node `--jitless` | Bellard `-O3` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,479.1** | 3,467.9 | 3,176.4 | 2,087.1 | 1,839.2 |
| V8-v7 peak MiB ↓ | **163.4** | 163.2 | 323.1 | 152.4 | 161.0 |
| micro56 ns/op (6 blocks) ↓ | **21.38** | 21.40 | 30.32 | 37.25 | 38.10 |
| JetStream-17 body ms ↓ | **78.38** | 78.66 | 79.29 | 119.30 | 130.06 |
| JetStream-17 cold ms ↓ | **80.10** | 80.16 | 84.56 | 120.18 | 130.91 |
| JetStream-17 median MiB ↓ | **10.27** | 9.92 | 73.55 | 9.91 | 10.31 |

- **vs `v0.17.0-turbo.13` (`4f390cbd`)**: **+0.32%** V8-v7 (`3,468.0 → 3,479.1`) · **−0.06%** micro56 (`21.40 → 21.38 ns/op`) · **−0.10%** JetStream-17 body (`78.46 → 78.38 ms`, `9/17` faster) · parity JetStream-17 cold (`80.10 ms`).
- **vs Node `v20.10.0 --jitless`**: **+9.5%** V8-v7 (`5/8`) · **1.42×** micro56 · **101.15%** JS-17 warm (`78.38` vs `79.29 ms`, `8/17` wins) · **+5.6%** JS-17 cold · **2.0×** lower V8 peak RSS and **7.2×** lower median JetStream peak RSS (`10.27` vs `73.55 MiB`).
- **C→JS Root Call (`nsh_jscall`, 6 alternating blocks, median ns/call)**: geomean **54.03 ns** (**−19.9%** vs `NO_SL_FILTER` `67.42 ns`, **1.22×** NG `0.18.0` `65.70 ns`) — `reactive_thunk` **107.15 ns** (**−41.3%** vs `NO_SL`, **1.42×** NG), `prop_getter_thunk` **155.10 ns** (**−36.0%**, **1.19×** NG), `mount_component` **306.55 ns** (**−29.0%**, **1.74×** NG), while `js_loop_closure_leaf` stays at **15.80 ns** (**−26.9%** vs `NO_MIN_FRAME` `21.60 ns`, **1.72×** NG).

## `v0.17.0-turbo.13` 5-Role Peer & `nsh_jscall` Receipt (2026-12-12, `4f390cbd`)

With PR #25 (dual-delimiter greedy RegExp & borrowed property null/branch fusion), PR #26 (O(1) IC invalidation/eviction, cold slab gating & Hybrid GC backoff), PR #27/#29 (cold-root straightline bypass & small-heap minor-GC skip), and PR #28 (2026-12-12 audit closures), a full same-host receipt (Apple M1 `iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core lock) recorded:

| Suite | Turbo .13 | Density | Node `--jitless` | Bellard `-O3` | Stock NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,468.0** | 3,456.2 | 3,173.1 | 2,086.2 | 1,841.3 |
| V8-v7 peak MiB ↓ | **163.3** | 163.2 | 323.1 | 152.4 | 160.8 |
| micro56 ns/op (6 blocks) ↓ | **21.40** | 21.42 | 30.31 | 37.11 | 38.12 |
| JetStream-17 body ms ↓ | **78.46** | 78.67 | 79.23 | 119.56 | 130.34 |
| JetStream-17 cold ms ↓ | **80.10** | 80.40 | 84.61 | 120.25 | 131.18 |
| JetStream-17 median MiB ↓ | **10.20** | 9.98 | 73.48 | 9.91 | 10.44 |

- **vs `v0.17.0-turbo.12` (`fac9250c`)**: **+0.39%** V8-v7 (`3,454.5 → 3,468.0`, `RegExp` **+1.63%**, `Richards` **+1.02%**) · flat micro56 (`21.40 ns/op`) · **−1.22%** JetStream-17 body (`79.43 → 78.46 ms`, **14/17** workloads faster including `typescript-octane` **−5.26%** `1,261.03 → 1,194.75 ms`, overtaking Bellard for `16/17` wins) · **−1.88%** JetStream-17 cold (`81.64 → 80.10 ms`).
- **vs Node `v20.10.0 --jitless`**: **+9.3%** V8-v7 (`5/8`) · **1.42×** micro56 · **100.99%** JS-17 warm (`78.46` vs `79.23 ms`, `8/17` wins) · **+5.6%** JS-17 cold · **2.0×** lower V8 peak RSS and **7.2×** lower median JetStream peak RSS (`10.20` vs `73.48 MiB`).
- **C→JS Root Call (`nsh_jscall`, 6 alternating blocks, median ns/call)**: `reactive_thunk` **107.9 ns** (**−41.0%** vs `NO_SL_FILTER` `183.0 ns`, **1.40×** NG), `prop_getter_thunk` **156.1 ns** (**−35.7%** vs `NO_SL` `242.9 ns`, **1.18×** NG), `mount_component` **307.5 ns** (**−28.8%** vs `NO_SL` `431.7 ns`, **1.73×** NG), while `js_loop_closure_leaf` stays at **15.7 ns** (**−26.3%** vs `NO_MIN_FRAME` `21.3 ns`, **1.72×** NG).

## `v0.17.0-turbo.12` Alignment & 5-Role Peer Receipt (2026-12-11, `fac9250c`)

With PR #21 ARM64 alignment (per-runtime prototype `length` getter cache `.Lfast_obj_len_cache`, plain non-exotic `JS_CLASS_OBJECT` `OP_get_array_el2`, and `js_try_fast_borrowed_leaf` parity) and PR #23 CDP audit hardening, a full same-host receipt (Apple M1 `iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core lock) recorded:

| Suite | Turbo .12 | Density | Node `--jitless` | Bellard `-O3` | Stock NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,454.5** | 3,457.7 | 3,169.2 | 2,072.8 | 1,853.3 |
| V8-v7 peak MiB ↓ | **163.3** | 163.2 | 319.0 | 152.4 | 161.0 |
| micro56 ns/op (6 blocks) ↓ | **21.38** | 21.42 | 30.41 | 36.76 | 38.11 |
| JetStream-17 body ms ↓ | **79.43** | 79.63 | 79.47 | 119.68 | 131.35 |
| JetStream-17 cold ms ↓ | **81.64** | 81.86 | 84.74 | 120.59 | 131.91 |
| JetStream-17 median MiB ↓ | **10.23** | 9.88 | 73.42 | 9.92 | 10.33 |

- **vs `v0.17.0-turbo.11` (`dd01b293`)**: **+1.45%** V8-v7 (`3,405.2 → 3,454.5`, 8/8 subtests improved) · **−0.38%** micro56 (`21.46 → 21.38 ns/op`) · **−1.48%** JetStream-17 (`80.63 → 79.43 ms`, 15/17 faster including `typescript-octane` **−8.72%**).
- **vs Stock NG**: `1.86×` V8-v7 · `1.78×` micro56 · `1.65×` JetStream-17 (`16/17`) · lower JetStream median peak RSS (`10.23` vs `10.33 MiB`).
- **vs Bellard `2026-06-04` (`-O3 -DNDEBUG`)**: `1.67×` V8-v7 · `1.72×` micro56 · `1.51×` JS-17 (`15/17`) · lower `typescript-octane` peak RSS (`137.20` vs `140.02 MiB`).
- **vs Node `v20.10.0 --jitless`**: **+9.0%** V8-v7 · **1.42×** micro56 · **100.05%** JS-17 warm (`79.43` vs `79.47 ms`, `7/17` wins) · **+3.8%** JS-17 cold · **2.0×** lower V8 peak RSS and **7.2×** lower median JetStream peak RSS (`10.23` vs `73.42 MiB`).
- **Targeted PR #21 microbenchmarks (Apple M1 P-core locked)**: `proto_priv_length` **4.1×**, `proto_field_length` **3.4×**, `proto_const_length` **3.5×**, `plain_obj_el2_call` **1.77×**.

## `v0.17.0-turbo.11` Alignment & 5-Role Peer Receipt (2026-12-10, `dd01b293`)

After Wave 1–8B cross-platform parity (#13), native sanitizer coverage (#14), and PR #15 (Apple ARM64 on-demand flat string sizing, 64-bit word RegExp bitmap fill, `qjs_inline_property_current` `always_inline`, and `hot-order.txt` alignment), a full same-host receipt (Apple M1 `iMac21,2`, Darwin 25.5.0, Apple Clang 14.0.3, `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core lock) recorded:

| Suite | Turbo .11 | Density | Node `--jitless` | Bellard `-O3` | Stock NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| V8-v7 score (4 blocks) ↑ | **3,405.2** | 3,403.7 | 3,155.8 | 2,057.2 | 1,839.1 |
| V8-v7 peak MiB ↓ | **162.3** | 162.5 | 320.7 | 152.2 | 161.0 |
| micro56 ns/op (6 blocks) ↓ | **21.46** | 21.49 | 30.40 | 36.79 | 38.20 |
| JetStream-17 body ms ↓ | **80.63** | 80.71 | 81.49 | 121.43 | 134.71 |
| JetStream-17 cold ms ↓ | **83.76** | 82.87 | 87.34 | 122.31 | 134.09 |
| JetStream-17 median MiB ↓ | **10.06** | 9.75 | 73.74 | 9.91 | 10.31 |

- **vs Stock NG**: `1.85×` V8-v7 · `1.78×` micro56 · `1.67×` JetStream-17 (`16/17`) · matching V8 peak RSS (`162.3` vs `161.0 MiB`) and lower JetStream median peak RSS (`10.06` vs `10.31 MiB`).
- **vs Bellard `2026-06-04` (`-O3 -DNDEBUG`)**: `1.66×` V8-v7 · `1.71×` micro56 · `1.51×` JS-17 (`14/17`) · lower `typescript-octane` peak RSS (`136.65` vs `140.02 MiB`).
- **vs Node `v20.10.0 --jitless`**: **+7.9%** V8-v7 · **1.42×** micro56 · **101.1%** JS-17 warm (`8/17` wins) · **+4.3%** JS-17 cold · **2.0×** lower V8 peak RSS and **7.3×** lower median JetStream peak RSS (`10.06` vs `73.74 MiB`).
- **Same-session PR #15 A/B vs `main@37473c5`**: V8-v7 peak RSS dropped **−16.2 MiB** (`178.5 → 162.3 MiB`, **−9.1%**) while keeping Splay **+0.47%** (`7,297.7` vs `7,263.7`) and micro56 flat (`21.46 ns/op`).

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

- Full `v0.18.0-turbo.3` receipt, per-workload tables, and `nsh_jscall`: [macos-arm64.md](../../benchmarks/turbo.3/macos-arm64.md) · [nsh-jscall-macos-arm64.md](../../benchmarks/turbo.3/nsh-jscall-macos-arm64.md) (previous `turbo.2`: [macos-arm64.md](../../benchmarks/turbo.2/macos-arm64.md))
- Apple CMake & iOS/iPadOS integration: [APPLE-CMAKE.md](../common/APPLE-CMAKE.md)
