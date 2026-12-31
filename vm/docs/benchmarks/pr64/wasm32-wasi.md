# v0.18.0-turbo.pr64 · WebAssembly 32-bit WASI (`WASM32_TURBO` + WJIT)

> **Reference version.** The archived binary with SHA-256 `b4e3e7a28f05…` in the table below reports `0.19.0` with `wasmtime qjs-wasm-ng.wasm --version`. Turbo embeds QuickJS-NG `0.18.0`. The December 31 version correction leaves the measurements unchanged.

Host: `AMD Ryzen 3 3300X 4-Core Processor · Linux 6.6.87.2-microsoft-standard-WSL2 x86_64 · wasmtime 48.0.11` · Date: `2026-12-29` · Engine commit: `03a91cc85e6e` (WASI/WJIT codegen unchanged) · Affinity: `taskset -c 2`

| Engine | V8-v7 score ↑ | JetStream-11 body ms ↓ | micro56 ns/op ↓ | nsh_jscall all-6 ns ↓ | nsh_jscall reactive ns ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TVM+WJIT (`WASM32_TURBO`) | 1,051.0 | 180.53 | 71.26 | 143.94 | 493.89 |
| QuickJS-Turbo PORTABLE+WJIT | 933.0 | 191.93 | 82.06 | 158.71 | 527.49 |
| Bellard QuickJS WASI | 783.0 | 244.52 | — | — | — |
| QuickJS-NG 0.19.0 WASI | 712.0 | 274.33 | 108.07 | 160.94 | 699.01 |

## Sorting and legacy micro57 index

| Engine | sort_bench (sum_us) ↓ | Legacy micro57 index ↓ |
| --- | ---: | ---: |
| QuickJS-Turbo TVM+WJIT (`WASM32_TURBO`) | 2.830 | 67.34 |
| QuickJS-Turbo PORTABLE+WJIT | 2.830 | 77.36 |
| QuickJS-NG 0.19.0 WASI | 2.710 | 101.30 |

> **Same-host WASI comparison (`wasmtime 48.0.11`, `taskset -c 2`)**: Turbo TVM+WJIT V8-v7 `1,051.0` (`1.13×` PORTABLE+WJIT, `1.34×` Bellard, `1.48×` NG), JetStream-11 `180.53 ms` (`1.06×` PORTABLE+WJIT, `1.35×` Bellard, `1.52×` NG), micro56 `71.26 ns/op` (`1.15×` PORTABLE+WJIT, `1.52×` NG), and nsh_jscall `143.94 ns` all-6 (`1.10×` PORTABLE+WJIT, `1.12×` NG).

## V8-v7 scores ↑

| Workload | Turbo TVM+WJIT | Turbo PORTABLE+WJIT | Bellard WASI | QuickJS-NG 0.19.0 WASI |
| --- | ---: | ---: | ---: | ---: |
| Richards | 530.0 | 444.0 | 498.0 | 465.0 |
| DeltaBlue | 651.0 | 515.0 | 586.0 | 559.0 |
| Crypto | 488.0 | 445.0 | 508.0 | 452.0 |
| RayTrace | 991.0 | 944.0 | 981.0 | 865.0 |
| EarleyBoyer | 1690.0 | 1514.0 | 1411.0 | 1257.0 |
| RegExp | 1267.0 | 1258.0 | 286.0 | 247.0 |
| Splay | 3115.0 | 2763.0 | 2532.0 | 2233.0 |
| NavierStokes | 1318.0 | 1145.0 | 945.0 | 969.0 |
| **Score** | **1051.0** | **933.0** | **783.0** | **712.0** |

## JetStream-11 body time (ms) ↓

| Workload | Turbo TVM+WJIT | Turbo PORTABLE+WJIT | Bellard WASI | QuickJS-NG 0.19.0 WASI |
| --- | ---: | ---: | ---: | ---: |
| Air | 63.67 | 72.60 | 86.75 | 99.52 |
| Babylon | 117.03 | 128.22 | 139.78 | 149.96 |
| cdjs | 640.41 | 717.94 | 700.91 | 798.12 |
| FlightPlanner | 58.33 | 60.50 | 77.07 | 91.03 |
| pdfjs | 384.81 | 404.90 | 431.47 | 495.43 |
| typescript-octane | 3431.82 | 3676.04 | 3500.05 | 3784.51 |
| json-parse-inspector | 116.22 | 115.82 | 121.30 | 119.36 |
| json-stringify-inspector | 26.62 | 26.27 | 137.89 | 180.91 |
| lazy-collections | 118.51 | 126.98 | 135.70 | 142.85 |
| js-tokens | 167.65 | 187.63 | 231.94 | 270.81 |
| bigint-noble-ed25519 | 293.81 | 298.37 | 358.72 | 389.92 |
| **Geomean** | **180.53** | **191.93** | **244.52** | **274.33** |

## micro56 latency (ns/op) ↓

| Workload | Turbo TVM+WJIT | Turbo PORTABLE+WJIT | QuickJS-NG 0.19.0 WASI |
| --- | ---: | ---: | ---: |
| empty_loop | 9.22 | 10.35 | 31.20 |
| date_now | 182.90 | 197.20 | 211.00 |
| prop_read | 23.55 | 27.75 | 29.11 |
| prop_write | 16.25 | 19.30 | 18.25 |
| prop_create | 84.10 | 88.38 | 135.00 |
| prop_delete | 148.70 | 171.20 | 192.40 |
| array_read | 15.90 | 19.45 | 23.95 |
| array_write | 12.36 | 15.80 | 16.86 |
| array_prop_create | 25.70 | 27.90 | 33.00 |
| array_length_decr | 25.29 | 40.46 | 44.12 |
| array_hole_length_decr | 26.53 | 57.30 | 78.54 |
| array_push | 66.16 | 76.72 | 83.48 |
| array_pop | 141.60 | 157.20 | 166.40 |
| typed_array_read | 16.67 | 21.00 | 27.55 |
| typed_array_write | 13.85 | 24.30 | 24.15 |
| global_read | 7.97 | 8.09 | 12.45 |
| global_write | 7.34 | 7.97 | 12.48 |
| global_write_strict | 7.34 | 7.73 | 12.65 |
| local_destruct | 53.88 | 56.83 | 73.00 |
| global_destruct | 69.25 | 76.00 | 98.25 |
| global_destruct_strict | 69.00 | 75.88 | 99.00 |
| func_call | 40.20 | 57.50 | 47.88 |
| closure_var | 40.70 | 60.80 | 50.38 |
| int_arith | 22.40 | 23.54 | 35.80 |
| float_arith | 27.04 | 29.00 | 48.55 |
| map_set | 238.00 | 262.00 | 414.00 |
| map_delete | 328.00 | 399.00 | 438.00 |
| weak_map_set | 93.80 | 130.30 | 150.75 |
| weak_map_delete | 280.00 | 303.50 | 384.00 |
| array_for | 25.88 | 29.70 | 37.80 |
| array_for_in | 148.00 | 149.00 | 146.50 |
| array_for_of | 22.55 | 24.12 | 50.98 |
| math_min | 63.62 | 60.85 | 76.40 |
| object_null | 78.80 | 80.50 | 92.15 |
| regexp_ascii | 369.50 | 393.40 | 502.10 |
| regexp_utf16 | 392.90 | 416.80 | 524.50 |
| string_build1 | 50.80 | 52.00 | 137.50 |
| string_build2 | 125.35 | 133.50 | 152.00 |
| string_concat0 | 98.40 | 144.50 | 132.15 |
| string_concat1 | 153.50 | 212.40 | 189.70 |
| string_concat2 | 504.00 | 578.00 | 665.40 |
| string_concat3 | 2863.00 | 3076.00 | 4114.00 |
| string_slice1 | 92.16 | 92.06 | 142.30 |
| string_slice2 | 172.25 | 183.90 | 201.60 |
| string_slice3 | 101.80 | 119.85 | 133.75 |
| int_to_string | 57.53 | 61.17 | 94.67 |
| int_toString | 72.67 | 93.33 | 125.00 |
| float_to_string | 170.00 | 169.33 | 457.83 |
| float_toString | 181.67 | 217.67 | 483.83 |
| float_toFixed | 246.00 | 254.67 | 247.50 |
| float_toPrecision | 262.00 | 283.33 | 278.00 |
| float_toExponential | 273.33 | 277.33 | 272.00 |
| string_to_int | 64.40 | 71.06 | 228.50 |
| string_to_float | 77.50 | 112.00 | 253.50 |
| bigint64_arith | 123.00 | 109.40 | 152.00 |
| bigint256_arith | 219.80 | 197.50 | 260.00 |
| **Geomean (56 cases)** | **71.26** | **82.06** | **108.07** |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)

| Workload | Turbo TVM+WJIT | Turbo PORTABLE+WJIT | QuickJS-NG 0.19.0 WASI |
| --- | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 37.3 | 40.8 | 25.8 |
| 0b. closure_leaf (captured k) | 38.5 | 41.7 | 27.7 |
| 0c. js_loop_closure_leaf (JS->JS) | 51.4 | 64.0 | 71.2 |
| 1. reactive_thunk (2x C+concat) | 326.7 | 322.2 | 423.9 |
| 2. prop_getter_thunk (get+C) | 430.5 | 503.4 | 527.8 |
| 3. mount_component (5x fclosure) | 856.6 | 904.9 | 1526.6 |
| **All-6 geomean (ns)** | **143.94** | **158.71** | **160.94** |
| **Reactive 1–3 geomean (ns)** | **493.89** | **527.49** | **699.01** |

## Executables

| Configuration | Binary | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TVM+WJIT (`WASM32_TURBO`) | qjs-wasm-turbo-tjit.wasm | f7dded293f240b64f6ebfe514eb87f653d715da278199a178e2657d0d0944f4c |
| QuickJS-Turbo PORTABLE+WJIT | qjs-wasm-portable.wasm | a8ce04b5b69c6f6aa277566d44d5846f7048796c1cc55516dbceb684194052c7 |
| Bellard QuickJS WASI | qjs-wasm-bellard.wasm | e8be973317114f86f5cc003d5db13e439642c18110abbe99139596ef39ec67ed |
| QuickJS-NG 0.19.0 WASI | qjs-wasm-ng.wasm | b4e3e7a28f05f29c3c199263b6a581334d886300af3a53704d90d0b32a91afea |

[Raw runs, inputs and validation fingerprints](wasm32-wasi.json)
