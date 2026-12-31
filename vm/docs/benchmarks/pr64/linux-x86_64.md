# v0.18.0-turbo.pr64 · Linux x86-64 (`LINUX_X86_64`)

> **Reference version.** The archived binary with SHA-256 `1bf48c8ed4b0…` in the table below reports `0.19.0` with `qjs-ng --version`. Turbo embeds QuickJS-NG `0.18.0`. The December 31 version correction leaves the measurements unchanged.

Host: `AMD Ryzen 3 3300X 4-Core Processor · Linux 6.6.87.2-microsoft-standard-WSL2 x86_64 · GCC 13.3.0 (-O3)` · Date: `2026-12-29` · Affinity: `taskset -c 2`

> **Session note**: `QuickJS-Turbo TJIT` was built at `9cabaf0b` (x86-64 codegen identical to `ff5ddf55` / `43e39488`) and benchmarked on the same host (`taskset -c 2`) against the `03a91cc8` peer cohort (`turbo-tvm`, `portable`, `bellard`, `ng`); `nsh_jscall` was measured in 5 interleaved rounds across all 4 engines. `micro56` reports the true 56-case geometric mean (`ns/op`, excluding `sort_bench`); `sort_bench` (`sum_us`) and the legacy 57-case index are listed separately below.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-10 body ms ↓ | nsh_jscall all-6 ns ↓ | nsh_jscall reactive ns ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 3,765.0 | 17.35 | 80.79 | 64.47 | 238.35 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 2,337.0 | 30.51 | 134.95 | 73.17 | 285.90 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 1,643.0 | 41.57 | 185.74 | 78.33 | 292.42 |
| Bellard QuickJS 2026-06-04 | 1,320.0 | — | — | — | — |
| QuickJS-NG 0.19.0 | 1,147.0 | 53.49 | 385.34 | 99.93 | 429.70 |

## Sorting and legacy micro57 index

| Engine | sort_bench (sum_us) ↓ | Legacy micro57 index ↓ |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 0.470 | 16.29 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 0.460 | 28.35 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 1.680 | 39.29 |
| QuickJS-NG 0.19.0 | 1.480 | 50.23 |

> **Summary (`v0.18.0-turbo.pr64`, `taskset -c 2`)**: Turbo TJIT V8-v7 `3,765.0` (`1.61×` TVM, `2.29×` PORTABLE, `2.85×` Bellard, `3.28×` NG; RayTrace `4,556.0`), micro56 `17.35 ns/op` (`1.76×` TVM, `2.40×` PORTABLE, `3.08×` NG), JetStream-10 `80.79 ms` (`1.67×` TVM, `2.30×` PORTABLE, `4.77×` NG), and nsh_jscall `64.47 ns` all-6 / `238.35 ns` reactive (`1.55×` / `1.80×` NG).

## V8-v7 scores ↑

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 2690.0 | 1462.0 | 918.0 | 881.0 | 712.0 |
| DeltaBlue | 2288.0 | 1288.0 | 929.0 | 908.0 | 785.0 |
| Crypto | 3507.0 | 1674.0 | 943.0 | 947.0 | 900.0 |
| RayTrace | 4556.0 | 3284.0 | 1619.0 | 1608.0 | 1355.0 |
| EarleyBoyer | 3821.0 | 2588.0 | 2178.0 | 2274.0 | 1932.0 |
| RegExp | 4470.0 | 2298.0 | 2295.0 | 471.0 | 360.0 |
| Splay | 6104.0 | 4197.0 | 3879.0 | 3582.0 | 3061.0 |
| NavierStokes | 5031.0 | 3456.0 | 2142.0 | 1959.0 | 2046.0 |
| **Score** | **3765.0** | **2337.0** | **1643.0** | **1320.0** | **1147.0** |

## micro56 latency (ns/op) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| empty_loop | 2.31 | 5.08 | 12.62 | 12.65 |
| date_now | 38.26 | 50.90 | 61.85 | 76.20 |
| prop_read | 2.72 | 5.70 | 10.70 | 17.54 |
| prop_write | 3.51 | 5.78 | 9.05 | 12.71 |
| prop_create | 22.75 | 25.15 | 47.88 | 79.00 |
| prop_delete | 14.91 | 24.66 | 40.03 | 54.67 |
| array_read | 3.64 | 5.54 | 12.26 | 12.28 |
| array_write | 3.35 | 4.49 | 8.05 | 7.89 |
| array_prop_create | 7.54 | 10.35 | 13.11 | 13.51 |
| array_length_decr | 3.55 | 20.42 | 25.05 | 25.98 |
| array_hole_length_decr | 4.63 | 23.86 | 35.71 | 38.32 |
| array_push | 5.96 | 32.60 | 43.98 | 47.10 |
| array_pop | 13.22 | 46.66 | 87.60 | 90.30 |
| typed_array_read | 3.86 | 5.39 | 12.93 | 13.30 |
| typed_array_write | 3.35 | 4.93 | 11.72 | 11.43 |
| global_read | 1.27 | 3.65 | 5.51 | 5.68 |
| global_write | 1.58 | 3.37 | 7.84 | 5.89 |
| global_write_strict | 1.59 | 3.41 | 7.83 | 5.84 |
| local_destruct | 8.72 | 32.92 | 30.00 | 43.00 |
| global_destruct | 10.26 | 44.56 | 38.31 | 55.38 |
| global_destruct_strict | 10.65 | 44.58 | 39.08 | 55.25 |
| func_call | 7.66 | 16.29 | 27.28 | 27.98 |
| closure_var | 14.93 | 21.30 | 28.15 | 29.20 |
| int_arith | 2.69 | 9.66 | 12.55 | 12.33 |
| float_arith | 5.28 | 13.67 | 26.20 | 27.25 |
| map_set | 79.00 | 154.00 | 155.15 | 255.60 |
| map_delete | 168.80 | 29.44 | 26.40 | 266.40 |
| weak_map_set | 33.70 | 3.86 | 26.64 | 110.80 |
| weak_map_delete | 94.80 | 53.10 | 20.34 | 253.50 |
| array_for | 6.51 | 8.51 | 18.20 | 14.94 |
| array_for_in | 15.20 | 21.32 | 69.20 | 76.40 |
| array_for_of | 3.16 | 24.10 | 14.90 | 25.50 |
| math_min | 8.91 | 36.74 | 42.00 | 55.00 |
| object_null | 18.20 | 34.90 | 41.20 | 43.45 |
| regexp_ascii | 135.55 | 224.60 | 211.20 | 309.60 |
| regexp_utf16 | 163.40 | 223.10 | 214.70 | 303.10 |
| string_build1 | 13.95 | 34.65 | 43.90 | 85.48 |
| string_build2 | 28.20 | 45.60 | 73.34 | 12.02 |
| string_concat0 | 21.24 | 51.45 | 66.85 | 82.72 |
| string_concat1 | 36.71 | 85.00 | 92.08 | 105.45 |
| string_concat2 | 215.60 | 231.00 | 348.65 | 369.40 |
| string_concat3 | 1574.40 | 1388.50 | 2179.00 | 2183.00 |
| string_slice1 | 12.28 | 47.54 | 51.26 | 80.54 |
| string_slice2 | 27.14 | 124.90 | 127.65 | 135.15 |
| string_slice3 | 26.05 | 53.34 | 64.12 | 79.90 |
| int_to_string | 24.10 | 26.60 | 35.67 | 50.27 |
| int_toString | 26.83 | 44.00 | 44.80 | 3.37 |
| float_to_string | 74.83 | 71.93 | 83.33 | 325.00 |
| float_toString | 82.33 | 82.00 | 98.00 | 350.17 |
| float_toFixed | 105.83 | 140.00 | 133.33 | 145.00 |
| float_toPrecision | 123.73 | 150.47 | 152.00 | 159.83 |
| float_toExponential | 125.87 | 154.33 | 152.87 | 160.00 |
| string_to_int | 30.23 | 57.10 | 43.60 | 125.40 |
| string_to_float | 59.70 | 59.60 | 57.70 | 165.20 |
| bigint64_arith | 40.40 | 46.00 | 59.16 | 68.40 |
| bigint256_arith | 56.00 | 62.15 | 95.80 | 138.00 |
| **Geomean (56 cases)** | **17.35** | **30.51** | **41.57** | **53.49** |

## JetStream-10 body time (ms) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| Air | 32.96 | 34.67 | 41.58 | 61.91 |
| Babylon | 45.79 | 79.22 | 88.98 | 95.84 |
| FlightPlanner | 21.57 | 34.84 | 39.53 | 62.60 |
| OfflineAssembler | 115.67 | 229.46 | 324.87 | 94440.90 |
| cdjs | 153.40 | 285.89 | 423.88 | 493.36 |
| crypto | 36.11 | 72.81 | 130.02 | 135.38 |
| delta-blue | 61.00 | 102.51 | 141.77 | 167.61 |
| pdfjs | 75.30 | 157.60 | 246.02 | 285.87 |
| richards | 72.66 | 116.81 | 208.90 | 244.14 |
| typescript-octane | 1701.36 | 2323.17 | 2561.97 | 2633.32 |
| **Geomean** | **80.79** | **134.95** | **185.74** | **385.34** |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, 5 interleaved rounds median, ns ↓)

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 13.1 | 12.4 | 17.5 | 18.1 |
| 0b. closure_leaf (captured k) | 25.3 | 25.7 | 19.2 | 19.1 |
| 0c. js_loop_closure_leaf (JS->JS) | 16.0 | 20.6 | 27.5 | 36.3 |
| 1. reactive_thunk (2x C+concat) | 184.7 | 169.0 | 165.4 | 226.7 |
| 2. prop_getter_thunk (get+C) | 231.5 | 251.1 | 237.1 | 309.0 |
| 3. mount_component (5x fclosure) | 316.7 | 550.7 | 637.6 | 1132.6 |
| **All-6 geomean (ns)** | **64.47** | **73.17** | **78.33** | **99.93** |
| **Reactive 1–3 geomean (ns)** | **238.35** | **285.90** | **292.42** | **429.70** |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 9cabaf0bd3fce0654f96ad3953b3b8eafa46486a | 4bbe3c9305ae84af986b3700b446a5a553832872407d97c79dce6f74a9d28cd4 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 03a91cc85e6e | c1a068dff4df3834cf58955be96cf662a87e1b22bd657af5074e9764eb5fcb75 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 03a91cc85e6e | 1c96c9982343754da78744be3c4b2de823c5831a0adad70524d69d1fa43d7cc4 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 543c0fc5895c3ad6fe2aee524a28a8e2b1cf28a99b2f89ec197b25e9f7ea4632 |
| QuickJS-NG 0.19.0 | v0.19.0 | 1bf48c8ed4b055afc84af5b8a74f13ae8d25926462fad3af787c8983628d60ca |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) (`nsh_jscall`) | 9cabaf0bd3fce0654f96ad3953b3b8eafa46486a | 6c12740ca89d1c4bc27ae989a288ca554d4ab1c510e9541a76712cea50d3f6af |

[Raw runs, inputs and validation fingerprints](linux-x86_64.json)
