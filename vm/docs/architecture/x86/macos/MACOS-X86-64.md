# macOS x86-64 Native Mach-O ASM VM (`MACOS_X86_64`)

The `v0.17.0-turbo.12` macOS x86-64 cohort (V8-v7, `micro56`, and JetStream-17) was freshly measured on real Intel Mac hardware (2026-12-11, `release/v0.17.0-turbo.12@fac9250c`, [turbo.12/macos-x86_64.md](../../../benchmarks/turbo.12/macos-x86_64.md)), alongside the `v0.17.0-turbo.11` 8-platform `perf-site` cohort ([turbo.11/macos-x86_64.md](../../../benchmarks/turbo.11/macos-x86_64.md)). Historical `v0.17.0-turbo.10`, `v0.17.0-turbo.9`, `v0.17.0-turbo.8`, `v0.17.0-turbo.5`, and `v0.15.1` runs remain dated below.

## Overview

`MACOS_X86_64` provides the native Mach-O register-frame assembly VM for Intel macOS (Darwin x86-64 LP64) with Apple Clang 15+ and Xcode Command Line Tools (`otool`, `dwarfdump`). On Apple Silicon, `AUTO` selects `MACOS_ARM64` when its requirements are met (see [MACOS-ARM64-RELEASE.md](../../arm64/MACOS-ARM64-RELEASE.md) and [APPLE-CMAKE.md](../../common/APPLE-CMAKE.md)). Default sanitizer builds without `-DQJS_SANITIZE_NATIVE_VM=ON`, TSan/MSan, and instrumented fuzz builds use `PORTABLE` (see [STABILITY-TESTING.md](../../common/STABILITY-TESTING.md) for native VM sanitizer support).

## Build and Mechanism

```sh
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk-macos-x86_64
```

- **Source translation**: `vm/tools/x86/macos/adapt_macho.py` translates the generated Linux x86-64 SysV/ELF runtime and assembly outputs to Mach-O ABI/section directives (`_symbol` prefixes, `__TEXT`/`__DATA` segments, RIP-relative addressing, DWARF EH frames), records per-file SHA-256 receipts for all adapted includes in `MACOS-ADAPT.json`, activates `QJS_FAST_SLOW_OP_ATTR` for Apple Clang (`#if defined(__ELF__) || defined(__APPLE__)`) with `__TEXT,__qjs_opt,regular,pure_instructions` so all 18 `JS_Fast*` C leaves co-locate with Wave L1–L3 ASM opt stubs inside the contiguous pure-instructions VM island (keeping `flags=0x80000400` in `ld64` instead of demoting `__qjs_opt` behind `__const`/`__cstring`), and restores `always_inline` with exact anchor-count assertions on small hot helpers (`js_linux_try_dense_next`, `js_linux_regexp_empty_guard`, `js_linux_regexp_split_guard`, `js_str_key_cache_probe`, `qjs_fast_op_idx_to_str`, `qjs_int_to_string_fast`, `js_new_string_char`, `qjs_json_buf_ensure8`, `qjs_json_putc8_fast`) that Apple Clang otherwise leaves out-of-line.
- **Apple Clang `indirectbr` codegen mitigation** (`vm/cmake/x86/macos/Interpreter.cmake`, `vm/CMakeLists.txt`): when `quickjs-linux-foundation.c` defines both `JS_LegacyCallInternal` and `JS_CVMResumeInternal` in the same TU, Apple Clang 15's pre-RA early tail duplication expands the shared `indirectbr` block across ~300 opcode blocks, causing `RAGreedy` to emit stack-to-stack copies across every opcode boundary (`21,742` vs `1,352` [`16.1×`] stack-addressing instructions in `_JS_LegacyCallInternal`; `10,310` vs `1,501` [`6.87×`] in `_JS_CVMResumeInternal`). Combined compiler-flag probing enables `-mllvm -tail-dup-indirect-size=4` and `-mllvm -tail-dup-placement-threshold=8` on `qjs_macos_core`, while `Release`/`MinSizeRel` builds enable `-fomit-frame-pointer` on `qjs-core`/`qjs` (preserving frame pointers in `Debug` and `RelWithDebInfo`).

## Verification & Benchmarks

### `v0.17.0-turbo.12` Cohort (2026-12-11, `release/v0.17.0-turbo.12@fac9250c`, Apple Clang 15.0, Darwin 22.6.0, Core i5-7360U)

- Full 6-engine same-host cohort via [`vm/tools/x86/macos/bench_macos.py`](../../../../tools/x86/macos/bench_macos.py) ([turbo.12/macos-x86_64.md](../../../benchmarks/turbo.12/macos-x86_64.md) · [macos-x86_64.json](../../../benchmarks/turbo.12/macos-x86_64.json), `MacBookPro14,1`, Core i5-7360U, serial under `caffeinate -ims` with Darwin `THREAD_AFFINITY_POLICY` tag 1, alternating forward/reverse blocks):
  - **V8-v7** (4 blocks): **`2,093.3`** (`density 2,104.3`; **`+0.51%`** vs same-session `v0.17.0-turbo.11` `2,082.8`, winning `6/8` subtests including `Crypto +3.14%`, `Splay +1.58%`, `RegExp +0.72%`, `RayTrace +0.43%`; `95.2%` of Node `v26.4.0 --jitless` `2,198.3` at `2.09×` lower peak RSS [`188.8` vs `393.7 MiB`]; `2.04×` stock NG `1,026.7` [`8/8`]; `1.75×` Bellard `1,198.4` [`8/8`]).
  - **JetStream-17** (102/102 exact compat checks + 2 bench blocks): **`148.54 ms`** (`density 149.35 ms`; **`-0.76%`** vs `v0.17.0-turbo.11` `149.68 ms` [`10/17` wins]; `1.75×` stock NG `260.13 ms` [`17/17` sweep]; `1.59×` Bellard `235.54 ms` [`17/17` sweep]; `82.0%` of Node `v26.4.0 --jitless` `121.76 ms` [`4/17` wins: `crypto`, `bigint-noble-ed25519`, `lazy-collections`, `js-tokens`] at `6.83×` lower median peak RSS [`10.72` vs `73.24 MiB`, below both stock NG `11.57 MiB` and Bellard `11.39 MiB`]).
  - **`micro56`** (6 blocks): **`44.28 ns/op`** (`sort_bench 0.790`, `density 44.29 ns/op`; **`-0.65%`** vs `v0.17.0-turbo.11` `44.57 ns/op` [`29/56` cases]; `97.4%` of Node `43.13 ns/op`, `1.76×` stock NG `78.03`, `1.65×` Bellard `72.89`).

### `v0.17.0-turbo.11` Refresh (2026-12-09, `main@6508eee`, Apple Clang 15.0, Darwin 22.6.0, Core i5-7360U)

- Full 6-engine same-host cohort ([turbo.11/macos-x86_64.md](../../../benchmarks/turbo.11/macos-x86_64.md) · [macos-x86_64.json](../../../benchmarks/turbo.11/macos-x86_64.json), `MacBookPro14,1`, Core i5-7360U, serial under `caffeinate -ims` with Darwin `THREAD_AFFINITY_POLICY` tag 1, alternating forward/reverse blocks):
  - **V8-v7** (4 blocks): **`2,060.6`** (`density 2,066.3`; **`+0.70%`** vs same-session `v0.17.0-turbo.10` `2,046.3`, winning `6/8` subtests including `NavierStokes +4.77%`, `Splay +2.85%`, `EarleyBoyer +1.45%`, `RegExp +0.27%`; `94.0%` of Node `v26.4.0 --jitless` `2,191.0` at `1.97×` lower peak RSS [`179.5` vs `354.0 MiB`]; `2.01×` stock NG `1,024.3` [`8/8`]; `1.71×` Bellard `1,201.8` [`8/8`]).
  - **JetStream-17** (102/102 exact compat checks + 2 bench blocks): **`148.57 ms`** (`density 148.19 ms`; **`-1.70%`** vs `v0.17.0-turbo.10` `151.14 ms` [`10/17` wins]; `1.74×` stock NG `258.94 ms` [`17/17` sweep]; `1.58×` Bellard `234.32 ms` [`17/17` sweep]; `81.8%` of Node `v26.4.0 --jitless` `121.50 ms` [`4/17` wins: `crypto`, `bigint-noble-ed25519`, `lazy-collections`, `js-tokens`] at `6.06×` lower median peak RSS [`12.08` vs `73.24 MiB`, below both stock NG `13.24 MiB` and Bellard `13.16 MiB`]; `typescript-octane` peak RSS drops `-6.2%` [`155.37 -> 145.67 MiB`, `-45.2%` below Node's `265.71 MiB`]).
  - **`micro56`** (6 blocks): **`44.52 ns/op`** (`sort_bench 0.820`, `density 44.56 ns/op`; `96.8%` of Node `43.09 ns/op`, `1.75×` stock NG `78.12`, `1.64×` Bellard `72.87`).

### `v0.17.0-turbo.9` Alignment & Refresh (2026-12-07, `main@3081acec`, Apple Clang 15.0, Darwin 22.6.0, Core i5-7360U)

- `adapt_macho.py` adapts `35` C/H files, `33` includes (SHA-256 verified), and `3` assembly files, enforcing `always_inline` on `qjs_json_buf_ensure8` and `qjs_json_putc8_fast` (eliminating out-of-line JSON serializer calls emitted by Apple Clang 15, cutting mixed-Date `JSON.stringify` latency `-3.8%` [`7.76 -> 7.46 µs`] across 4/4 alternating rounds).
- `record-native.py` verifies all `18` `QJS_FAST_SLOW_OP_ATTR` C leaves and `12` Wave L1–L3 ASM opt stubs inside `__TEXT,__qjs_opt` (`S_ATTR_PURE_INSTRUCTIONS`, placed before `__TEXT,__const`), `__TEXT,__qjs_cspc` (`S_ATTR_PURE_INSTRUCTIONS` containing `qjs_linux_charcodeat_private` and `qjs_linux_math_imul_private`), `JS_LinuxHostExtraFast`, and exact Mach-O symbol address identity across all `8` `qjs_linux_core_*` aliases.
- Full native CTest (`QJS_DEBUGGER=OFF`, `-DQJS_FRAME_BUILD_TESTS=ON`): `976/976` passed, plus zero-Python `QJS_USE_PREGEN_ASM=ON` build (`136` files), `test_macho_x86.py`, `validate_layout.py --require-native`, `test_arch_boundaries.py`, and `515/515` source receipts (`0` stale).
- Full 6-engine same-host cohort ([macos-x86_64.md](../../../benchmarks/turbo.10/macos-x86_64.md) · [macos-x86_64.json](../../../benchmarks/turbo.10/macos-x86_64.json), `MacBookPro14,1`, Core i5-7360U, serial under `caffeinate -ims` with Darwin `THREAD_AFFINITY_POLICY` core pinning tag 1, alternating forward/reverse blocks):
  - **JetStream-17** (102 compat checks + 2 bench blocks): **`153.20 ms`** (`density 154.99 ms`; **`-4.05%`** vs `v0.17.0-turbo.8` `159.66 ms` [`11/17` wins]; `1.72×` stock NG `263.96 ms` [`17/17` sweep]; `1.55×` Bellard `237.92 ms` [`16/17`]; `81.0%` of Node `v26.4.0 --jitless` `124.11 ms` [`4/17` wins: `crypto 1.56×`, `bigint-noble-ed25519 1.31×`, `lazy-collections 1.27×`, `js-tokens 1.12×`] at `5.61×` lower median peak RSS [`13.04` vs `73.21 MiB`]; Hybrid GC RSS bounding cuts `typescript-octane` peak RSS **`-29.6%`** [`230.56 -> 162.22 MiB`]).
  - **`micro56`** (6 blocks): **`43.58 ns/op`** (`sort_bench 0.820`; `99.0%` of Node `43.15 ns/op`, `1.79×` stock NG `78.02`, `1.69×` Bellard `73.57`).
  - **V8-v7** (4 blocks): **`2,035.9`** (`density 2,068.2`; `92.6%` of Node `2,198.4` at `2.02×` lower peak RSS [`186.4` vs `375.7 MiB`], `2.00×` stock NG `1,017.2` [`8/8`], `1.70×` Bellard `1,200.6` [`8/8`]).

### `v0.17.0-turbo.8` Alignment (2026-12-04)

- `adapt_macho.py` adapted `35` C/H files, `31` includes, and `3` assembly files; `JS_CVMRunFastSegment` spanned `13,128` bytes with matching `13,128`-byte DWARF FDE (`MACOS_CVM_UNWIND_OK` in both `QJS_DEBUGGER=OFF` and `ON`).
- Full native CTest (`QJS_DEBUGGER=OFF`): `975/975` passed; native Debugger/CDP (`vm/ci/check_debugger.py`, `.github/workflows/debugger.yml`): `4/4` suites passed, pause latency `p50=0.002 ms / p99=0.012 ms`, real Chrome 158 DevTools Frontend `DEVTOOLS_FRONTEND_PASS`, SDK consumer `2/2` (`OFF`) & `3/3` (`ON`), zero-Python pregen `134` (`OFF`) / `138` (`ON`) files.
- Full 6-engine cohort ([turbo.8/macos-x86_64.md](../../../benchmarks/turbo.8/macos-x86_64.md) · [JSON](../../../benchmarks/turbo.8/macos-x86_64.json)): V8-v7 `2,092.9` (`95.5%` Node, `1.75×` Bellard, `2.08×` NG), `micro56` `43.56 ns/op` (`99.0%` Node, `-8.87%` vs `turbo.5`), `JetStream-17` `152.85 ms` (`17/17` sweep vs NG, `16/17` vs Bellard).
- Detached `micro56` OFF vs ON screen (`6`-run interleaved `ABBAAB`, raw receipt in [v0.17.0-turbo.8-micro56.json](benchmarks/v0.17.0-turbo.8-micro56.json)): `turbo.5` `45.51 ns/op` → `turbo.8 OFF` `42.36 ns/op` (`-6.92%`) vs `turbo.8 ON` detached `42.44 ns/op` (`+0.18%`).

### Historical Verification (`v0.17.0-turbo.5`, 2026-11-28)

- Host: `MacBookPro14,1` (Intel Core i5-7360U, Darwin 22.6.0, Apple Clang 15.0.0.15000100). Benchmarked binary SHA-256 `c013c6bbdc3731d5bacbd4fa6a1d83aa432ce325ad233b499fd62eed00206486`; CFI-unwind-hardened final binary SHA-256 `2da16defd7958e133ae23f2f8df455720fc2524a3f1fa0b54cef24c83bdf5693`.
- Full native CTest: `962/962` passed (`macos-x86-cvm-unwind` runtime Darwin `libunwind` recovery across exact `getsectiondata("__TEXT", "__qjs_cvm")` bounds), `133`-file receipt-driven pregen, and dual-prefix C/C++11 SDK consumer (`2/2`).
- V8-v7 (5-engine 2-ABBA): `2,054.5` (`1.96×` NG `1,049.5`, `1.69×` Bellard `-O3` `1,215.5`, `1.44×` `PORTABLE` `1,427.5`, `92.9%` of Node `v26.4.0 --jitless` `2,211.5` at `2.26×` lower RSS [`179.3` vs `405.1 MiB`]).
- `micro56`: `45.49 ns/op` (`sort_bench 0.83 sum_us`, `1.66×` NG `75.59`, `1.59×` Bellard `72.48`, `1.34×` `PORTABLE` `60.90`); paired vs Node `45.53` vs `42.17 ns/op` (`92.6%`, `26.9×` lower RSS).
- `JetStream-17`: `152.40 ms` (`1.68×` NG `256.50`, `1.52×` Bellard `232.17`, `1.36×` `PORTABLE` `207.49`, `80.3%` of Node `122.40 ms` [`5/17` wins] at `6.00×` lower median RSS [`12.45` vs `74.66 MiB`]).
- Prior `v0.15.1-turbo.6-.8` baseline (before `0.17.0` rebase): V8-v7 `1,741.5` (`1.45×` Bellard `-O3` `1,202.0`, `1.47×` `PORTABLE` `1,185.0`).
- Historical `v0.17.0-turbo.6` build and SDK checks are listed in [PRODUCT-BASELINE.md](../../common/PRODUCT-BASELINE.md).
