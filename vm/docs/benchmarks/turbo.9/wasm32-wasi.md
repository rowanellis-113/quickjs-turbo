# Post-`v0.17.0-turbo.9` Dev Snapshot (`80f3ca32`) · WebAssembly `wasm32` (`WASM32_TURBO`)

Toolchain: `wasi-sdk-34 · Clang 23.1.0 -O3 -DNDEBUG · 1 MiB WASI stack (-Wl,-z,stack-size=1048576)` · Date: `2026-12-07` · Cohort: post-`v0.17.0-turbo.9` dev snapshot (`80f3ca32`, Ryzen 3 3300X WSL2 CPU 2) · Runtimes: **Node.js v24.13.0** (V8 TurboFan, zero CLI flags) and **Wasmtime 48.0.11** (Cranelift AOT).

All four engines (`QuickJS-NG 0.17.0`, `Bellard QuickJS 2026-06-04`, `QuickJS-Turbo PORTABLE`, and `QuickJS-Turbo WASM32_TURBO`) were compiled with the identical `wasi-sdk-34` toolchain, `-O3 -DNDEBUG`, and 1 MiB WASI linear stack. `WASM32_TURBO` uses a zero-shadow-stack (`0 $__stack_pointer` refs, `18,714` WAT lines) Hot-Core Split-Loop, 256 KiB BSS In-Loop Arena JS→JS frames, and zero-flag automatic V8 TurboFan OSR. See [WASM32-TURBO.md](../../architecture/wasm/WASM32-TURBO.md) for architecture, compile-time `PORTABLE` downgrade (`-DQJS_WASM_TAILCALL=OFF` / `-DQJS_WASM_TAILCALL=0`), and Python-free Pregen instructions. Note: `micro56 total ns` reports the `tests/microbench.js` aggregate `total` line (ns), distinct from the per-case geometric mean (`ns/op`) used in native platform tables.

## Dual-Runtime Summary

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags)

| Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ | V8-v7 Linear Peak MiB ↓ | Startup Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| **QuickJS-Turbo `WASM32_TURBO`** | **1,322.0** | **8,521.5** | **160.70** | **94.25** | **1.62** |
| QuickJS-Turbo `PORTABLE` | 1,197.3 | 9,545.4 | 169.91 | 94.00 | 1.38 |
| Bellard QuickJS `2026-06-04` | 926.8 | 15,007.6 | 215.92 | 126.88 | 1.25 |
| QuickJS-NG `0.17.0` | 911.4 | 11,133.8 | 229.99 | 94.81 | 2.31 |

- **vs Stock QuickJS-NG 0.17.0**: **1.45×** V8-v7 · **1.31×** micro56 · **1.43×** JetStream-11.
- **vs Bellard QuickJS `2026-06-04`**: **1.43×** V8-v7 · **1.76×** micro56 · **1.34×** JetStream-11.
- **vs Turbo `PORTABLE` (same overlays)**: **1.10×** V8-v7 (`8/8` subtests ahead) · **1.12×** micro56 · **1.06×** JetStream-11.

### Wasmtime 48.0.11 (Cranelift AOT)

| Engine | V8-v7 score ↑ | micro56 total ns ↓ | JetStream-11 body ms ↓ | V8-v7 Peak RSS MiB ↓ | Startup Peak RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| **QuickJS-Turbo `WASM32_TURBO`** | **1,073.4** | **9,139.5** | **177.14** | **113.08** | **22.00** |
| QuickJS-Turbo `PORTABLE` | 923.6 | 10,883.9 | 194.04 | 112.87 | 22.00 |
| Bellard QuickJS `2026-06-04` | 790.5 | 15,747.3 | 244.27 | 145.17 | 19.88 |
| QuickJS-NG `0.17.0` | 753.8 | 12,790.0 | 259.83 | 112.38 | 20.25 |

- **vs Stock QuickJS-NG 0.17.0**: **1.42×** V8-v7 · **1.40×** micro56 · **1.47×** JetStream-11.
- **vs Bellard QuickJS `2026-06-04`**: **1.36×** V8-v7 · **1.72×** micro56 · **1.38×** JetStream-11.
- **vs Turbo `PORTABLE` (same overlays)**: **1.16×** V8-v7 (`8/8` subtests ahead) · **1.19×** micro56 · **1.10×** JetStream-11.

## Binary Size Comparison

| Engine | Raw `.wasm` | `llvm-strip` | `code` / `data` | `gzip -9` | `wasm-opt -Oz` | `-Oz` + `gzip -9` | Init Linear Memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `qjs-ng` 0.17.0 | 1,572.4 KiB | 1,151.9 KiB | 1,015.8 / 131.6 KiB | 399.7 KiB | 1,039.8 KiB | 381.8 KiB | 35 pages (2,240 KiB) |
| `qjs-260604` *(minimal runner)* | 1,339.5 KiB | 973.4 KiB | 878.0 / 92.0 KiB | 330.2 KiB | 887.4 KiB | 317.7 KiB | 18 pages (1,152 KiB) |
| `qjs-portable` | 1,870.5 KiB | 1,444.1 KiB | 1,234.4 / 204.9 KiB | 510.3 KiB | 1,316.3 KiB | 491.2 KiB | 20 pages (1,280 KiB) |
| **`qjs-turbo` (`WASM32_TURBO`)** | **1,950.5 KiB** | **1,522.9 KiB** | **1,313.1 / 205.0 KiB** | **526.9 KiB** | **1,389.8 KiB** | **505.9 KiB** | **24 pages (1,536 KiB)** |

Measured with the identical single pipeline (`wasi-sdk-34` Clang `23.1.0` → `llvm-strip` → `wasm-opt --all-features -Oz` Binaryen 134 → GNU `gzip 1.12 -n -9`; `WASM32_TURBO` raw `1,997,267 B` / `SHA-256 = 5b1dfabc0933…`, `PORTABLE` raw `1,915,428 B` / `SHA-256 = 1a32435acce5…`; `qjs_wasm_hot_loop` has `158` direct `call` + `1` `call_indirect`): `WASM32_TURBO` adds **`+78.9 KiB` (`+5.5%`, `+80,771 B`)** stripped / **`+16.6 KiB` (`+3.3%`, `+17,034 B`)** `gzip -n -9` / **`+14.8 KiB` (`+3.0%`, `+15,121 B`)** after `wasm-opt --all-features -Oz + gzip -n -9` vs `PORTABLE`, and `+256 KiB` static BSS (`qjs_wasm_arena_buf`; thread-local per thread when built with atomics) while staying `704 KiB` below `qjs-ng`'s initial memory footprint. Note: `qjs-260604` links a minimal WASI host harness without `quickjs-libc`, `repl`, or `standalone`.

## Runtime Memory Comparison (Exact Wasm Linear Peak & Wasmtime Peak RSS)

| Workload | Linear Peak: NG / 260604 / PORT / **TURBO** (MiB ↓) | TURBO vs PORT | TURBO vs NG | Wasmtime Peak RSS: NG / 260604 / PORT / **TURBO** (MiB ↓) |
| --- | ---: | ---: | ---: | ---: |
| `startup` (`-e '1+1'`) | 2.31 / 1.25 / 1.38 / **1.62** | +0.25 MiB | **-29.7%** | 20.25 / 19.88 / 22.00 / **22.00** |
| `V8-v7` | 94.81 / 126.88 / 94.00 / **94.25** | +0.25 MiB | **-0.6%** | 112.38 / 145.17 / 112.87 / **113.08** |
| `Air` | 4.12 / 4.69 / 3.38 / **3.62** | +0.25 MiB | **-12.1%** | 21.47 / 22.70 / 22.35 / **22.45** |
| `cdjs` | 4.00 / 57.38 / 3.25 / **3.50** | +0.25 MiB | **-12.5%** | 21.56 / 75.33 / 22.06 / **22.20** |
| `pdfjs` | 13.19 / 12.00 / 11.81 / **12.06** | +0.25 MiB | **-8.5%** | 30.47 / 30.04 / 30.73 / **30.86** |
| `typescript-octane` | 65.62 / 128.94 / 74.12 / **74.38** | +0.25 MiB | +13.3% | 82.94 / 146.62 / 93.24 / **93.46** |
| `json-parse-inspector` | 80.00 / 66.88 / 69.44 / **69.69** | +0.25 MiB | **-12.9%** | 93.93 / 83.87 / 88.01 / **88.51** |
| `bigint-noble-ed25519` | 8.69 / 8.00 / 6.31 / **6.56** | +0.25 MiB | **-24.5%** | 26.11 / 25.95 / 25.40 / **25.32** |

Across all 8 single-threaded workloads, `WASM32_TURBO` adds a constant **`+0.25 MiB`** (+4 Wasm pages for the 256 KiB BSS frame arena; thread-local per thread when atomics are enabled) to linear memory peak over `PORTABLE`, and uses **0.6%–29.7% less linear memory** (computed from exact 64 KiB Wasm page counts) than `QuickJS-NG 0.17.0` on 7/8 workloads (`V8-v7` `1,517 → 1,508` pages / `94.81 → 94.25 MiB` / `-0.6%`; `startup` `37 → 26` pages / `-29.7%`; `pdfjs` `211 → 193` pages / `-8.5%`; `typescript-octane` is `1,050 → 1,190` pages / `+13.3%`).

## V8-v7 Subtest Scores ↑

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags; `WASM32_TURBO` 3-run median: 1322.0, 1296.3, 1324.5)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 786.8 | 637.0 | 689.4 | 611.4 | 1.29× | 1.14× | 1.24× |
| DeltaBlue | 818.0 | 740.8 | 751.4 | 690.6 | 1.18× | 1.09× | 1.10× |
| Crypto | 664.9 | 605.2 | 647.3 | 619.6 | 1.07× | 1.03× | 1.10× |
| RayTrace | 1,187.9 | 1,168.7 | 1,136.1 | 1,030.4 | 1.15× | 1.05× | 1.02× |
| EarleyBoyer | 1,994.0 | 1,809.4 | 1,064.7 | 1,531.5 | 1.30× | 1.87× | 1.10× |
| RegExp | 1,498.5 | 1,489.1 | 396.8 | 321.8 | 4.66× | 3.78× | 1.01× |
| Splay | 3,637.9 | 3,147.0 | 2,897.3 | 2,614.7 | 1.39× | 1.26× | 1.16× |
| NavierStokes | 1,647.2 | 1,473.4 | 1,180.9 | 1,499.8 | 1.10× | 1.39× | 1.12× |
| **Score (version 7)** | **1,322.0** | **1,197.3** | **926.8** | **911.4** | **1.45×** | **1.43×** | **1.10×** |

### Wasmtime 48.0.11 (Cranelift AOT; `WASM32_TURBO` 3-run median: 1074.0, 1055.3, 1073.4)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 560.4 | 450.8 | 539.7 | 535.6 | 1.05× | 1.04× | 1.24× |
| DeltaBlue | 701.6 | 573.2 | 614.7 | 630.8 | 1.11× | 1.14× | 1.22× |
| Crypto | 608.6 | 468.1 | 522.4 | 490.8 | 1.24× | 1.17× | 1.30× |
| RayTrace | 1,017.8 | 936.3 | 960.8 | 920.7 | 1.11× | 1.06× | 1.09× |
| EarleyBoyer | 1,758.9 | 1,503.1 | 1,399.6 | 1,379.9 | 1.27× | 1.26× | 1.17× |
| RegExp | 1,229.2 | 1,221.9 | 278.2 | 217.2 | 5.66× | 4.42× | 1.01× |
| Splay | 3,173.8 | 2,728.7 | 2,587.8 | 2,357.0 | 1.35× | 1.23× | 1.16× |
| NavierStokes | 1,045.7 | 960.7 | 921.1 | 967.1 | 1.08× | 1.14× | 1.09× |
| **Score (version 7)** | **1,073.4** | **923.6** | **790.5** | **753.8** | **1.42×** | **1.36×** | **1.16×** |

## JetStream-11 Pure-JS Body Time (ms ↓)

### Node.js v24.13.0 (V8 TurboFan, Zero CLI Flags)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 80.40 | 90.59 | 79.42 | 85.11 | 1.06× | 0.99× | 1.13× |
| `Babylon` | 104.57 | 114.45 | 119.41 | 126.30 | 1.21× | 1.14× | 1.09× |
| `cdjs` | 535.94 | 611.62 | 593.30 | 648.98 | 1.21× | 1.11× | 1.14× |
| `FlightPlanner` | 51.66 | 56.62 | 70.30 | 81.34 | 1.57× | 1.36× | 1.10× |
| `pdfjs` | 351.40 | 365.92 | 365.03 | 388.13 | 1.10× | 1.04× | 1.04× |
| `typescript-octane` | 3,140.97 | 3,337.64 | 3,793.96 | 3,091.20 | 0.98× | 1.21× | 1.06× |
| `json-parse-inspector` | 103.90 | 102.66 | 107.15 | 105.32 | 1.01× | 1.03× | 0.99× |
| `json-stringify-inspector` | 21.34 | 21.24 | 125.12 | 170.07 | 7.97× | 5.86× | 1.00× |
| `lazy-collections` | 97.12 | 94.64 | 109.30 | 106.53 | 1.10× | 1.13× | 0.97× |
| `js-tokens` | 133.39 | 149.60 | 184.59 | 222.75 | 1.67× | 1.38× | 1.12× |
| `bigint-noble-ed25519` | 250.14 | 251.63 | 321.03 | 329.11 | 1.32× | 1.28× | 1.01× |
| **11-Case Geomean** | **160.70** | **169.91** | **215.92** | **229.99** | **1.43×** | **1.34×** | **1.06×** |

### Wasmtime 48.0.11 (Cranelift AOT)

| Workload | WASM32_TURBO | PORTABLE | Bellard 260604 | Stock NG 0.17 | vs NG | vs Bellard | vs Portable |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 67.93 | 75.22 | 88.08 | 91.58 | 1.35× | 1.30× | 1.11× |
| `Babylon` | 109.62 | 127.49 | 138.15 | 138.91 | 1.27× | 1.26× | 1.16× |
| `cdjs` | 606.88 | 714.97 | 705.60 | 734.91 | 1.21× | 1.16× | 1.18× |
| `FlightPlanner` | 53.49 | 59.55 | 77.88 | 86.82 | 1.62× | 1.46× | 1.11× |
| `pdfjs` | 375.79 | 441.67 | 427.79 | 446.21 | 1.19× | 1.14× | 1.18× |
| `typescript-octane` | 3,327.83 | 3,775.33 | 3,468.53 | 3,439.40 | 1.03× | 1.04× | 1.13× |
| `json-parse-inspector` | 118.59 | 121.05 | 119.91 | 121.13 | 1.02× | 1.01× | 1.02× |
| `json-stringify-inspector` | 28.08 | 27.98 | 141.75 | 191.39 | 6.82× | 5.05× | 1.00× |
| `lazy-collections` | 114.72 | 110.35 | 131.24 | 123.81 | 1.08× | 1.14× | 0.96× |
| `js-tokens` | 169.19 | 193.67 | 232.53 | 272.01 | 1.61× | 1.37× | 1.14× |
| `bigint-noble-ed25519` | 275.80 | 297.92 | 358.91 | 374.67 | 1.36× | 1.30× | 1.08× |
| **11-Case Geomean** | **177.14** | **194.04** | **244.27** | **259.83** | **1.47×** | **1.38×** | **1.10×** |

## Cold-Opcode Profile & Optimization Stop Criteria

Measured with opt-in `-DQJS_WASM_PROFILE_COLD=1` (zero codegen when unset):
- `NavierStokes`: `0.00%` cold (`72 / 1,424,096,671` ops)
- `pdfjs`: `0.00%` cold (`1,496 / 167,076,018` ops)
- `bigint-noble-ed25519`: `0.02%` cold (highest single op `OP_dec_loc` `0.010%`)
- `V8-v7`: `0.03%` cold (highest single op `OP_set_name` `0.014%`, `call_misses = 9,036 / 90.53M calls = 0.010%`)
- `lazy-collections`: `0.24%` cold (highest single op `OP_for_of_start` `0.046%`)
- `Air`: `0.38%` cold (highest single op `OP_get_var` `0.158%`)

[Raw runs, binary SHA-256 receipts, and memory metrics](wasm32-wasi.json)
