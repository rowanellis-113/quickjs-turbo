# Non-macOS benchmarks for the turbo.4 candidate

December 19, 2026 · `faa017e4` vs. `60cf9195` · [Candidate](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4d304f9d0a30d61d7fa20142540407cec) · [Turbo.3 archive](../turbo.3/BENCHMARK-turbo.3.md) · [Version comparison](comparison.csv) · [Case repeats](repeats-by-case.csv) · [Summary CSV](summary.csv) · [Case comparisons](comparison-by-case.csv) · [C→JS CSV](calls.csv) · [Summary JSON](summary.json)

These measurements cover six targets. The WASI module ran under two hosts. The candidate includes the changes through [#57](https://github.com/rowanellis-113/quickjs-turbo/pull/57). Each target reran the archived turbo.3 build on the same machine. The binary hashes match the turbo.3 records. This snapshot excludes macOS.

## Results against turbo.3

JetStream took less time in all seven configurations. Linux x86-64 took 3.54% longer across the five C→JS calls in the 32-block repeat. The ARM Micro 56 increases did not recur in the 12-block repeats.

Parentheses show `100 × (candidate / turbo.3 − 1)`. Higher V8 scores are better. Lower times and memory use are better. Compare versions within each row.

| Target | V8-v7 score ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ | V8 peak MiB ↓ | nsh, six cases ns ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,397.23 (+0.39%) | 35.15 (-0.24%) | 126.13 (-0.23%) | 172.05 (-0.01%) | 75.76 (+4.40%) |
| Linux ARM64 | 1,359.75 (-0.76%) | 56.50 (+3.05%) | 202.77 (-0.92%) | 171.87 (+0.01%) | 134.51 (+0.04%) |
| Android ARM64 | 1,286.16 (-2.75%) | 51.19 (+2.43%) | 219.26 (-1.07%) | 173.13 (-0.06%) | 132.34 (-0.77%) |
| Windows MSVC | 2,173.03 (-0.47%) | 38.73 (+0.66%) | 138.16 (-0.44%) | 204.97 (-0.08%) | 120.02 (-0.05%) |
| Windows MinGW | 2,328.05 (-0.56%) | 36.27 (+0.46%) | 125.75 (-0.93%) | 205.13 (-0.04%) | 88.62 (+0.16%) |
| WASI · Wasmtime | 1,021.00 (-3.31%) | 72.07 (-0.46%) | 181.05 (-1.74%) | — | 152.70 (-1.98%) |
| WASI · Node.js | 1,292.00 (+0.94%) | 63.00 (+0.20%) | 161.57 (-2.72%) | — | — |

Native and Android runs cover 17 JetStream cases. WASI covers 11. The [WASI report](wasm32-wasi.md) separates linear memory from host RSS. Of the two WASI hosts, only Wasmtime ran the C→JS suite.

## C→JS calls

The five-call average includes `leaf_floor`, `closure_leaf`, `reactive_thunk`, `prop_getter_thunk` and `mount_component`. The historical six-case index also includes `js_loop_closure_leaf`, which measures a loop inside JavaScript. Each block contributes one geometric mean. The tables use the median across blocks.

The main table uses five blocks with peers. The two-version comparisons below alternated launch order in each block. The 32-block repeats ran after the local suites. All blocks count, including slower launches after WSL startup. “Slower” counts blocks in which the five-call average rose.

| Target | Blocks | Turbo.3 (5 calls, ns) | Candidate (5 calls, ns) | Slower | Mount ns | Captured add ns | Six-case Δ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 20 | 93.33 | 96.01 (+2.87%) | 19/20 | 620.20 (+4.08%) | 24.90 (+5.29%) | +2.42% |
| Linux x86-64 | 32 | 93.26 | 96.56 (+3.54%) | 27/32 | 632.35 (+6.67%) | 25.05 (+6.60%) | +2.86% |
| Linux ARM64 | 20 | 168.39 | 167.56 (-0.49%) | 1/20 | 753.10 (-3.86%) | 50.90 (+0.20%) | -0.35% |
| Android ARM64 | 20 | 166.56 | 164.94 (-0.97%) | 0/20 | 743.60 (-2.78%) | 47.25 (-1.15%) | -0.79% |
| Windows MSVC | 20 | 165.88 | 166.97 (+0.66%) | 15/20 | 773.45 (+4.11%) | 41.35 (-0.12%) | +0.39% |
| Windows MSVC | 32 | 165.97 | 166.99 (+0.61%) | 27/32 | 772.40 (+3.96%) | 41.30 (+0.00%) | +0.23% |
| Windows MinGW | 20 | 115.59 | 115.67 (+0.07%) | 13/20 | 610.80 (+0.65%) | 24.55 (+0.20%) | +1.03% |
| Windows MinGW | 32 | 115.40 | 115.77 (+0.31%) | 22/32 | 607.15 (+0.26%) | 24.50 (+0.20%) | +0.30% |
| WASI · Wasmtime | 20 | 191.38 | 189.05 (-1.22%) | 6/20 | 854.60 (-6.56%) | 41.90 (+0.72%) | -1.96% |
| WASI · Wasmtime | 32 | 190.17 | 188.92 (-0.65%) | 12/32 | 858.30 (-5.16%) | 41.35 (-0.48%) | -1.68% |

Linux x86-64 took longer in 19 of 20 and 27 of 32 paired blocks. MSVC `mount_component` took about 4% longer in both comparisons. On both ARM targets the same case took less time in all 20 pairs. See [all case measurements](calls.csv).

## Repeat measurements

The first results above remain unchanged. The ARM repeat used all 57 microbenchmarks with the same clock, calibration and script hash. Both V8 repeats used the original eight workloads and reversed the order of the two binaries after each block.

| Target | Suite | First run | Repeat turbo.3 | Repeat candidate | Blocks |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Micro 56 ns/op | 56.50 (+3.05%) | 56.42 | 56.17 (-0.44%) | 12 |
| Android ARM64 | Micro 56 ns/op | 51.19 (+2.43%) | 49.98 | 49.50 (-0.96%) | 12 |
| Android ARM64 | V8-v7 score | 1,286.16 (-2.75%) | 1320.95 | 1315.21 (-0.43%) | 8 |
| WASI · Wasmtime | V8-v7 score | 1,021.00 (-3.31%) | 1044.00 | 1030.50 (-1.29%) | 6 |

The Android V8 score ranged from 1,177.5 to 1,319.1 in the first four blocks. Its eight-block median was 0.43% below turbo.3. The Wasmtime score was 1.29% lower in the six-block comparison and 3.31% lower in the first run.

[Full ARM microbenchmarks](raw/repeat-arm.json) · [Android V8](raw/repeat-android-v8.json) · [Wasmtime V8](raw/repeat-wasmtime-v8.json) · [Separate ARM spot checks](raw/arm-retest.json)

### Individual microbenchmarks

For each x86-64 build we repeated up to four cases whose median time increased by at least 10%. We ran the selected cases with `tests/microbench.js` and its adaptive loop counts. MinGW had no case above this threshold. The ARM rows use the complete 12-block repeat. These measurements do not replace full-suite scores.

| Target | Case | First Δ | Repeat turbo.3 ns/op | Repeat candidate ns/op | Slower |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | `array_for` | +45.93% | 8.49 | 8.52 (+0.29%) | 8/12 |
| Linux x86-64 | `float_toString` | +17.02% | 81.23 | 90.08 (+10.89%) | 12/12 |
| Linux x86-64 | `string_concat0` | +11.04% | 51.26 | 57.57 (+12.31%) | 12/12 |
| Windows MSVC | `global_destruct` | +15.90% | 36.31 | 40.38 (+11.19%) | 12/12 |
| Windows MSVC | `global_destruct_strict` | +15.61% | 36.25 | 40.41 (+11.48%) | 12/12 |
| Windows MSVC | `regexp_ascii` | +12.63% | 243.20 | 273.45 (+12.44%) | 12/12 |
| Windows MSVC | `local_destruct` | +11.04% | 26.21 | 29.17 (+11.29%) | 12/12 |
| Linux ARM64 | `prop_delete` | +136.73% | 84.82 | 53.40 (-37.04%) | 7/12 |
| Linux ARM64 | `math_min` | +39.11% | 34.45 | 34.50 (+0.15%) | 6/12 |
| Linux ARM64 | `string_concat1` | +19.43% | 154.68 | 158.60 (+2.54%) | 11/12 |
| Linux ARM64 | `weak_map_delete` | +17.99% | 331.50 | 333.00 (+0.45%) | 8/12 |
| Linux ARM64 | `string_concat0` | +11.43% | 91.23 | 90.95 (-0.31%) | 3/12 |
| Android ARM64 | `prop_delete` | +84.70% | 32.45 | 31.77 (-2.08%) | 5/12 |
| Android ARM64 | `map_delete` | +76.89% | 62.70 | 48.90 (-22.01%) | 2/12 |
| Android ARM64 | `float_arith` | +12.99% | 24.70 | 25.07 (+1.52%) | 5/12 |
| Android ARM64 | `string_slice2` | +11.78% | 82.40 | 84.00 (+1.94%) | 8/12 |

Linux x86-64 `float_toString` and `string_concat0` took longer in every repeat. The increase in `array_for` fell from 45.93% to 0.29%. On MSVC all four selected cases took 11–13% longer in the repeat.

## npm100

All 100 package digests matched the Node.js reference on native Linux, Wasmtime and Node WASI. Each time below is the geometric mean in milliseconds across 100 packages, with two timed blocks in opposite order. The npm100 run did not include turbo.3.

| Runtime | Turbo.4 ms | Portable ms | QuickJS-NG 0.18.0 ms |
| --- | ---: | ---: | ---: |
| Linux x86-64 | 32.345 | 33.269 | 45.581 |
| Wasmtime | 57.450 | 62.117 | 73.433 |
| Node WASI | 92.932 | 115.914 | 122.286 |

Bellard QuickJS could not run `p-queue`. The native build reported a missing `DOMException` and both WASI hosts returned no result marker. Its means in the [package report](realworld-npm100.md) cover 99 packages. [Package medians and errors](raw/realworld-npm100-raw.json) · [Bundle hashes](raw/npm100-bundles.sha256)

## Machines and methods

- Linux x86-64 used WSL2 and GCC 13.3. Windows used MSVC 19.50 `/MT` and MinGW GCC 13.1. All ran on a Ryzen 3 3300X, pinned to logical CPU 2. WASI ran on that CPU under WSL2 with Wasmtime 48.0.11 and Node.js 24.13.0.
- Linux ARM64 used GCC 13.4 on Graviton2, pinned to CPU 1. Android used static Bionic programs on the same Linux host, built with NDK r27c Clang 18.0.3, API 29 and 16 KiB load alignment. These measurements exclude Android device and framework overhead.
- Each machine ran its timing jobs serially. The native Turbo builds used Release mode with property IC enabled and the debugger disabled. The density configuration uses the same image with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`.
- Native and Android suites alternate the order of engines. V8-v7 uses the median of four scores. Micro 56 uses the geometric mean of six-block case medians after dropping `sort_bench`. JetStream uses two blocks of two body timings per case, then the median of the block means and the geometric mean across cases.
- WASI uses three runs. The original runner’s `micro56` field includes all 57 cases. We recomputed Micro 56 from the recorded case timings, using the same exclusion as native. [Samples and iteration counts](raw/wasm32-wasi-samples.json) include the original 57 cases.
- Stock QuickJS-NG hit its stack limit in `prettier-wtb` on MSVC. Its JetStream total is blank. Both Turbo builds completed every primary suite.

### Build notes

The Windows builds used `QJS_BUILD_WERROR=OFF`. MinGW reported an unused `js_ready_generator_direct_try`. GCC 13.4 reported `-Wdangling-pointer` for `scope` in `interpreter-c-entry-fast.inc` on Linux ARM64. The timing runs do not establish whether these warnings affect execution.

## Platform records

| Target | Report | Measurements | C→JS | Paired calls | Extra runs |
| --- | --- | --- | --- | --- | --- |
| Linux x86-64 | [Report](linux-x86_64.md) | [JSON](linux-x86_64.json) | [Cases](nsh-jscall-linux-x86_64.md) · [Runs](nsh-jscall-linux-x86_64.json) | [20](raw/paired-nsh-linux-x86_64.json) · [32](raw/recheck-nsh-linux-x86_64.json) | [Counts](raw/linux-x86_64-iterations.json) · [Subset](raw/repeat-linux-x86_64.json) |
| Linux ARM64 | [Report](linux-aarch64.md) | [JSON](linux-aarch64.json) | [Cases](nsh-jscall-linux-aarch64.md) · [Runs](nsh-jscall-linux-aarch64.json) | [20](raw/paired-nsh-linux-aarch64.json) | [ARM repeat](raw/repeat-arm.json) |
| Android ARM64 | [Report](android-arm64.md) | [JSON](android-arm64.json) | [Cases](nsh-jscall-android-arm64.md) · [Runs](nsh-jscall-android-arm64.json) | [20](raw/paired-nsh-android-arm64.json) | [Raw Android](raw/android-arm64-raw.json) |
| Windows MSVC | [Report](win64-msvc.md) | [JSON](win64-msvc.json) | [Cases](nsh-jscall-win64-msvc.md) · [Runs](nsh-jscall-win64-msvc.json) | [20](raw/paired-nsh-win64-msvc.json) · [32](raw/recheck-nsh-win64-msvc.json) | [Counts](raw/win64-msvc-iterations.json) · [Subset](raw/repeat-win64-msvc.json) |
| Windows MinGW | [Report](win64-mingw.md) | [JSON](win64-mingw.json) | [Cases](nsh-jscall-win64-mingw.md) · [Runs](nsh-jscall-win64-mingw.json) | [20](raw/paired-nsh-win64-mingw.json) · [32](raw/recheck-nsh-win64-mingw.json) | [Counts](raw/win64-mingw-iterations.json) |
| WASI (both hosts) | [Report](wasm32-wasi.md) | [JSON](wasm32-wasi.json) | [Cases](nsh-jscall-wasm32-wasi.md) · [Runs](nsh-jscall-wasm32-wasi.json) | [20](raw/paired-nsh-wasm32-wasi.json) · [32](raw/recheck-nsh-wasm32-wasi.json) | [WASI samples](raw/wasm32-wasi-samples.json) |

The JSON records retain timing values and binary hashes. The x86-64 microbenchmark records and the ARM repeat also retain adaptive iteration counts. Local directories in diagnostic messages and module paths are relative. [SHA-256 checksums](SHA256SUMS) cover this snapshot.
