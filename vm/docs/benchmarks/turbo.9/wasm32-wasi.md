# Post-`v0.17.0-turbo.9` Dev Snapshot (`5771403a+wasm32-turbo`) · WebAssembly `wasm32` (`WASM32_TURBO`)

Toolchain: `wasi-sdk-34 · Clang 23.1.0 -O3 -DNDEBUG · 1 MiB WASI stack (-Wl,-z,stack-size=1048576)` · Date: `2026-12-06` · Cohort: post-`v0.17.0-turbo.9` dev snapshot (`5771403a+wasm32-turbo`; not included in the `v0.17.0-turbo.9` tag release assets) · Runtimes: **Node.js v24.13.0** (V8 TurboFan, zero CLI flags) and **Wasmtime 48.0.11** (Cranelift AOT).

All four engines (`QuickJS-NG 0.17.0`, `Bellard QuickJS 2026-06-04`, `QuickJS-Turbo PORTABLE`, and `QuickJS-Turbo WASM32_TURBO`) were compiled with the identical `wasi-sdk-34` toolchain, `-O3 -DNDEBUG`, and 1 MiB WASI linear stack. `WASM32_TURBO` uses a zero-shadow-stack (`0 $__stack_pointer` refs, `18,714` WAT lines) Hot-Core Split-Loop, 256 KiB BSS In-Loop Arena JS→JS frames, and zero-flag automatic V8 TurboFan OSR. See [WASM32-TURBO.md](../../architecture/wasm/WASM32-TURBO.md) for architecture, compile-time `PORTABLE` downgrade (`-DQJS_WASM_TAILCALL=OFF` / `-DQJS_WASM_TAILCALL=0`), and Python-free Pregen instructions. Note: `micro56 total ns` reports the `tests/microbench.js` aggregate `total` line (ns), distinct from the per-case geometric mean (`ns/op`) used in native platform tables.

## Dual-Runtime Summary

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags)

| Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ | V8-v7 Linear Peak MiB ↓ | Startup Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| **QuickJS-Turbo `WASM32_TURBO`** | **1,342.4** | **8,673.6** | **153.71** | **94.19** | **1.69** |
| QuickJS-Turbo `PORTABLE` | 1,193.7 | 9,640.2 | 161.98 | 93.94 | 1.44 |
| Bellard QuickJS `2026-06-04` | 970.5 | 14,495.0 | 204.20 | 127.44 | 1.25 |
| QuickJS-NG `0.17.0` | 936.4 | 11,227.0 | 227.50 | 94.81 | 2.31 |

- **vs Stock QuickJS-NG 0.17.0**: **1.43×** V8-v7 · **1.29×** micro56 · **1.48×** JetStream-11.
- **vs Bellard QuickJS `2026-06-04`**: **1.38×** V8-v7 · **1.67×** micro56 · **1.33×** JetStream-11.
- **vs Turbo `PORTABLE` (same overlays)**: **1.12×** V8-v7 (`8/8` subtests ahead) · **1.11×** micro56 · **1.05×** JetStream-11 (zero workloads lagging `PORTABLE` by `> 3%`).

### Wasmtime 48.0.11 (Cranelift AOT)

| Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ | V8-v7 Peak RSS MiB ↓ | Startup Peak RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| **QuickJS-Turbo `WASM32_TURBO`** | **1,080.2** | **9,192.4** | **176.09** | **113.09** | **22.12** |
| QuickJS-Turbo `PORTABLE` | 924.3 | 10,812.7 | 194.58 | 113.11 | 21.75 |
| Bellard QuickJS `2026-06-04` | 801.1 | 15,661.9 | 247.72 | 144.82 | 19.88 |
| QuickJS-NG `0.17.0` | 744.6 | 12,661.9 | 260.34 | 112.18 | 20.75 |

- **vs Stock QuickJS-NG 0.17.0**: **1.45×** V8-v7 · **1.38×** micro56 · **1.48×** JetStream-11.
- **vs Bellard QuickJS `2026-06-04`**: **1.35×** V8-v7 · **1.70×** micro56 · **1.41×** JetStream-11.
- **vs Turbo `PORTABLE` (same overlays)**: **1.17×** V8-v7 (`8/8` subtests ahead) · **1.18×** micro56 · **1.11×** JetStream-11 (zero workloads lagging `PORTABLE` by `> 3%`).

## Binary Size Comparison

| Engine | Raw `.wasm` | `llvm-strip` | `code` / `data` | `gzip -9` | `wasm-opt -Oz` | `-Oz` + `gzip -9` | Init Linear Memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `qjs-ng` 0.17.0 | 1,572.4 KiB | 1,151.9 KiB | 1,015.8 / 131.6 KiB | 398.7 KiB | 1,038.8 KiB | 380.8 KiB | 35 pages (2,240 KiB) |
| `qjs-260604` *(minimal runner)* | 1,336.4 KiB | 970.5 KiB | 875.2 / 91.9 KiB | 329.6 KiB | 885.1 KiB | 317.0 KiB | 18 pages (1,152 KiB) |
| `qjs-portable` | 1,868.5 KiB | 1,442.1 KiB | 1,232.4 / 204.9 KiB | 509.7 KiB | 1,314.5 KiB | 491.3 KiB | 20 pages (1,280 KiB) |
| **`qjs-turbo` (`WASM32_TURBO`)** | **1,948.5 KiB** | **1,521.0 KiB** | **1,311.2 / 205.0 KiB** | **526.2 KiB** | **1,388.0 KiB** | **505.4 KiB** | **24 pages (1,536 KiB)** |

Measured with the identical single pipeline (`wasi-sdk-34` Clang `23.1.0` → `llvm-strip` → `wasm-opt --all-features -Oz` Binaryen 134 → GNU `gzip 1.12 -n -9`; `WASM32_TURBO` raw `1,995,224 B` / `SHA-256 = 50b54a56565e…`, `PORTABLE` raw `1,913,385 B` / `SHA-256 = 765d162333cd…`; `qjs_wasm_hot_loop` has `158` direct `call` + `1` `call_indirect`): `WASM32_TURBO` adds **`+78.9 KiB` (`+5.5%`, `+80,771 B`)** stripped / **`+16.6 KiB` (`+3.3%`, `+16,971 B`)** `gzip -n -9` / **`+14.1 KiB` (`+2.9%`, `+14,443 B`)** after `wasm-opt --all-features -Oz + gzip -n -9` vs `PORTABLE`, and `+256 KiB` static BSS (`qjs_wasm_arena_buf`; thread-local per thread when built with atomics) while staying `704 KiB` below `qjs-ng`'s initial memory footprint. Note: `qjs-260604` links a minimal WASI host harness without `quickjs-libc`, `repl`, or `standalone`.

## Runtime Memory Comparison (Exact Wasm Linear Peak & Wasmtime Peak RSS)

| Workload | Linear Peak: NG / 260604 / PORT / **TURBO** (MiB ↓) | TURBO vs PORT | TURBO vs NG | Wasmtime Peak RSS: NG / 260604 / PORT / **TURBO** (MiB ↓) |
| --- | ---: | ---: | ---: | ---: |
| `startup` (`-e '1+1'`) | 2.31 / 1.25 / 1.44 / **1.69** | +0.25 MiB | **-26.8%** | 20.75 / 19.88 / 21.75 / **22.12** |
| `V8-v7` | 94.81 / 127.44 / 93.94 / **94.19** | +0.25 MiB | **-0.7%** | 112.18 / 144.82 / 113.11 / **113.09** |
| `Air` | 4.25 / 4.75 / 3.38 / **3.62** | +0.25 MiB | **-14.8%** | 21.49 / 22.65 / 22.04 / **22.39** |
| `cdjs` | 3.94 / 57.44 / 3.31 / **3.56** | +0.25 MiB | **-9.6%** | 21.14 / 75.05 / 22.05 / **22.25** |
| `pdfjs` | 13.25 / 12.00 / 12.00 / **12.25** | +0.25 MiB | **-7.5%** | 30.47 / 29.64 / 30.49 / **30.75** |
| `typescript-octane` | 65.88 / 129.00 / 72.31 / **72.56** | +0.25 MiB | +10.1% | 83.05 / 146.64 / 91.39 / **91.50** |
| `json-parse-inspector` | 76.94 / 58.00 / 54.00 / **54.25** | +0.25 MiB | **-29.5%** | 90.88 / 74.98 / 72.80 / **73.01** |
| `bigint-noble-ed25519` | 8.69 / 8.00 / 6.31 / **6.56** | +0.25 MiB | **-24.5%** | 26.21 / 25.58 / 25.12 / **25.66** |

Across all 8 single-threaded workloads, `WASM32_TURBO` adds a constant **`+0.25 MiB`** (+4 Wasm pages for the 256 KiB BSS frame arena; thread-local per thread when atomics are enabled) to linear memory peak over `PORTABLE`, and uses **0.7%–29.5% less linear memory** than `QuickJS-NG 0.17.0` on 7/8 workloads (`V8-v7` `94.81 → 94.19 MiB` / `-0.7%`, up to `-29.5%` on `json-parse-inspector`; `typescript-octane` is `65.88 → 72.56 MiB` / `+10.1%`), and up to **43.8%–93.8% less** than `qjs-260604` on `typescript-octane` and `cdjs`.

## V8-v7 Subtest Scores ↑

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags; `WASM32_TURBO` 3-run median: 1353.1, 1342.4, 1324.6)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 831.4 | 626.4 | 726.4 | 638.9 | 1.30× | 1.14× | 1.33× |
| DeltaBlue | 845.9 | 726.5 | 739.3 | 697.1 | 1.21× | 1.14× | 1.16× |
| Crypto | 669.5 | 619.3 | 687.7 | 648.0 | 1.03× | 0.97× | 1.08× |
| RayTrace | 1,233.8 | 1,188.5 | 1,209.1 | 1,040.6 | 1.19× | 1.02× | 1.04× |
| EarleyBoyer | 2,033.9 | 1,819.9 | 1,171.4 | 1,586.6 | 1.28× | 1.74× | 1.12× |
| RegExp | 1,446.5 | 1,441.1 | 393.0 | 313.3 | 4.62× | 3.68× | 1.00× |
| Splay | 3,725.8 | 3,196.5 | 2,996.3 | 2,638.7 | 1.41× | 1.24× | 1.17× |
| NavierStokes | 1,643.8 | 1,468.2 | 1,277.4 | 1,501.0 | 1.10× | 1.29× | 1.12× |
| **Score (version 7)** | **1,342.4** | **1,193.7** | **970.5** | **936.4** | **1.43×** | **1.38×** | **1.12×** |

### Wasmtime 48.0.11 (Cranelift AOT; `WASM32_TURBO` 3-run median: 1085.5, 1080.2, 1079.4)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 582.8 | 451.8 | 533.5 | 537.9 | 1.08× | 1.09× | 1.29× |
| DeltaBlue | 713.1 | 576.5 | 648.5 | 584.7 | 1.22× | 1.10× | 1.24× |
| Crypto | 596.7 | 467.2 | 529.2 | 481.8 | 1.24× | 1.13× | 1.28× |
| RayTrace | 1,040.0 | 944.7 | 979.7 | 927.5 | 1.12× | 1.06× | 1.10× |
| EarleyBoyer | 1,683.4 | 1,517.7 | 1,451.3 | 1,347.1 | 1.25× | 1.16× | 1.11× |
| RegExp | 1,214.7 | 1,205.9 | 266.9 | 219.9 | 5.52× | 4.55× | 1.01× |
| Splay | 3,224.8 | 2,624.1 | 2,539.2 | 2,332.4 | 1.38× | 1.27× | 1.23× |
| NavierStokes | 1,099.5 | 965.0 | 961.8 | 973.0 | 1.13× | 1.14× | 1.14× |
| **Score (version 7)** | **1,080.2** | **924.3** | **801.1** | **744.6** | **1.45×** | **1.35×** | **1.17×** |

## JetStream-11 Pure-JS Body Time (ms ↓)

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 79.74 | 79.20 | 72.68 | 85.69 | 1.07× | 0.91× | 0.99× |
| `Babylon` | 98.10 | 105.02 | 111.53 | 119.37 | 1.22× | 1.14× | 1.07× |
| `cdjs` | 494.59 | 573.79 | 675.59 | 635.36 | 1.28× | 1.37× | 1.16× |
| `FlightPlanner` | 48.23 | 51.78 | 61.95 | 88.22 | 1.83× | 1.28× | 1.07× |
| `pdfjs` | 335.38 | 368.09 | 347.64 | 384.81 | 1.15× | 1.04× | 1.10× |
| `typescript-octane` | 2,951.22 | 3,137.86 | 3,092.40 | 3,034.83 | 1.03× | 1.05× | 1.06× |
| `json-parse-inspector` | 102.22 | 102.17 | 109.42 | 101.50 | 0.99× | 1.07× | 1.00× |
| `json-stringify-inspector` | 20.33 | 20.61 | 121.07 | 167.88 | 8.26× | 5.96× | 1.01× |
| `lazy-collections` | 90.72 | 89.12 | 99.67 | 107.10 | 1.18× | 1.10× | 0.98× |
| `js-tokens` | 136.70 | 148.43 | 176.46 | 217.83 | 1.59× | 1.29× | 1.09× |
| `bigint-noble-ed25519` | 237.83 | 253.25 | 302.87 | 317.42 | 1.33× | 1.27× | 1.06× |
| **11-Case Geomean** | **153.71** | **161.98** | **204.20** | **227.50** | **1.48×** | **1.33×** | **1.05×** |

### Wasmtime 48.0.11 (Cranelift AOT)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 67.43 | 79.31 | 86.17 | 92.53 | 1.37× | 1.28× | 1.18× |
| `Babylon` | 110.25 | 126.30 | 138.83 | 136.65 | 1.24× | 1.26× | 1.15× |
| `cdjs` | 609.07 | 723.57 | 704.32 | 727.86 | 1.20× | 1.16× | 1.19× |
| `FlightPlanner` | 55.08 | 59.58 | 76.29 | 87.15 | 1.58× | 1.39× | 1.08× |
| `pdfjs` | 377.88 | 450.49 | 417.38 | 457.89 | 1.21× | 1.10× | 1.19× |
| `typescript-octane` | 3,311.43 | 3,788.16 | 3,473.73 | 3,458.95 | 1.04× | 1.05× | 1.14× |
| `json-parse-inspector` | 118.19 | 117.46 | 128.19 | 124.49 | 1.05× | 1.08× | 0.99× |
| `json-stringify-inspector` | 28.05 | 27.55 | 148.54 | 188.95 | 6.74× | 5.30× | 0.98× |
| `lazy-collections` | 105.92 | 109.41 | 139.84 | 122.35 | 1.16× | 1.32× | 1.03× |
| `js-tokens` | 167.31 | 194.38 | 235.35 | 274.48 | 1.64× | 1.41× | 1.16× |
| `bigint-noble-ed25519` | 275.37 | 298.44 | 369.01 | 371.02 | 1.35× | 1.34× | 1.08× |
| **11-Case Geomean** | **176.09** | **194.58** | **247.72** | **260.34** | **1.48×** | **1.41×** | **1.11×** |

## Cold-Opcode Profile & Optimization Stop Criteria

Measured with opt-in `-DQJS_WASM_PROFILE_COLD=1` (zero codegen when unset):
- `NavierStokes`: `0.00%` cold (`72 / 1,424,096,671` ops)
- `pdfjs`: `0.00%` cold (`1,496 / 167,076,018` ops)
- `bigint-noble-ed25519`: `0.02%` cold (highest single op `OP_dec_loc` `0.010%`)
- `V8-v7`: `0.03%` cold (highest single op `OP_set_name` `0.014%`, `call_misses = 9,036 / 90.53M calls = 0.010%`)
- `lazy-collections`: `0.24%` cold (highest single op `OP_for_of_start` `0.046%`)
- `Air`: `0.38%` cold (highest single op `OP_get_var` `0.158%`)
