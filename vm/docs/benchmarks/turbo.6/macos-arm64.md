# v0.18.0-turbo.6 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0` · Date: `2027-01-02` · Engine commit: `f74ea02a0301e764e0e3998b09ede3cf0a86de79` · Affinity: `darwin-default-qos-unpinned`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | 5,251.7 | 13.45 | 59.44 | 210.9 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | 2,860.9 | 22.86 | 91.64 | 164.8 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | 2,183.2 | 34.14 | 104.80 | 161.1 |
| Bellard QuickJS 2026-06-04 | 1,773.6 | 39.74 | 143.96 | 152.0 |
| QuickJS-NG 0.18.0 | 1,562.4 | 41.41 | 155.97 | 160.8 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | 0.390 | 12.637 | 65.781 | 19.734 | 188.09 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | 0.385 | 21.279 | 92.720 | 10.570 | 140.32 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | 1.650 | 32.372 | 106.078 | 10.383 | 121.92 |
| Bellard QuickJS 2026-06-04 | 1.700 | 37.601 | 142.849 | 9.773 | 139.52 |
| QuickJS-NG 0.18.0 | 1.710 | 39.160 | 155.731 | 10.492 | 129.98 |

> **Same-session 5-way comparison (`v0.18.0-turbo.6`)**: Turbo TJIT V8-v7 `5,251.7` (`1.84×` Turbo TVM, `2.41×` Turbo PORTABLE, `3.36×` QuickJS-NG, `2.96×` Bellard), micro56 `13.45 ns/op` (`3.08×` NG, `2.96×` Bellard), and JetStream-17 `59.44 ms` (`1.54×` TVM, `1.76×` PORTABLE, `17/17` vs NG `2.62×`, `17/17` vs Bellard `2.42×`) at `19.73 MiB` median JetStream peak RSS.

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | 5,411.6, 5,163.9, 5,218.0, 5,285.4 | 13.11–13.61 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | 2,862.1, 2,859.7, 2,876.5, 2,859.4 | 22.00–23.21 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | 2,181.0, 2,185.5, 2,189.1, 2,148.9 | 32.58–34.46 |
| Bellard QuickJS 2026-06-04 | 1,746.0, 1,766.5, 1,784.2, 1,780.7 | 37.94–40.69 |
| QuickJS-NG 0.18.0 | 1,491.2, 1,567.1, 1,578.2, 1,557.7 | 39.39–41.75 |

## V8-v7 scores ↑

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 2695.708 | 1515.657 | 1132.894 | 1142.232 | 1052.021 |
| DeltaBlue | 2460.260 | 1541.169 | 1207.571 | 1153.032 | 1030.151 |
| Crypto | 6327.211 | 1929.277 | 1226.945 | 1320.590 | 1222.841 |
| RayTrace | 6973.444 | 4588.680 | 2379.651 | 2595.141 | 2055.459 |
| EarleyBoyer | 4507.949 | 3958.182 | 3216.129 | 3180.958 | 2731.610 |
| RegExp | 5583.109 | 3036.183 | 2933.817 | 487.586 | 416.172 |
| Splay | 7973.642 | 6022.331 | 5568.767 | 5366.950 | 4700.769 |
| NavierStokes | 9926.888 | 3020.352 | 2454.416 | 2584.137 | 2434.310 |

## micro56 latency (ns/op) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 0.730 | 3.300 | 11.300 | 11.095 | 10.885 |
| date_now | 30.300 | 27.525 | 38.880 | 35.055 | 46.445 |
| prop_read | 2.790 | 4.885 | 8.990 | 8.580 | 8.750 |
| prop_write | 0.400 | 2.790 | 7.190 | 6.460 | 6.480 |
| prop_create | 16.950 | 18.755 | 32.095 | 42.350 | 50.000 |
| prop_delete | 48.950 | 60.360 | 74.310 | 68.070 | 73.550 |
| array_read | 2.470 | 3.880 | 6.760 | 6.665 | 6.705 |
| array_write | 0.720 | 3.400 | 5.020 | 4.980 | 5.145 |
| array_prop_create | 3.290 | 8.470 | 13.210 | 14.065 | 12.280 |
| array_length_decr | 4.150 | 8.140 | 15.810 | 15.260 | 16.065 |
| array_hole_length_decr | 4.300 | 13.600 | 24.915 | 24.235 | 24.835 |
| array_push | 11.440 | 19.800 | 35.880 | 33.000 | 33.790 |
| array_pop | 12.560 | 26.910 | 56.950 | 56.800 | 60.650 |
| typed_array_read | 2.380 | 3.790 | 9.385 | 8.680 | 9.580 |
| typed_array_write | 1.620 | 3.565 | 8.825 | 8.220 | 8.890 |
| global_read | 2.830 | 3.260 | 7.200 | 6.830 | 7.630 |
| global_write | 1.590 | 3.340 | 7.390 | 5.850 | 7.400 |
| global_write_strict | 1.615 | 3.225 | 7.390 | 5.860 | 7.400 |
| local_destruct | 8.110 | 17.375 | 19.825 | 23.540 | 25.125 |
| global_destruct | 11.760 | 21.995 | 28.160 | 29.290 | 36.065 |
| global_destruct_strict | 11.555 | 22.140 | 28.160 | 31.970 | 36.915 |
| func_call | 8.430 | 19.680 | 21.050 | 20.900 | 19.495 |
| closure_var | 9.060 | 16.100 | 22.480 | 21.195 | 22.230 |
| int_arith | 1.400 | 6.210 | 11.090 | 11.940 | 10.895 |
| float_arith | 2.800 | 10.250 | 15.855 | 13.750 | 15.645 |
| map_set | 71.250 | 120.150 | 114.200 | 159.175 | 173.850 |
| map_delete | 135.550 | 165.800 | 162.625 | 165.650 | 187.450 |
| weak_map_set | 41.965 | 61.515 | 66.650 | 63.340 | 114.650 |
| weak_map_delete | 87.200 | 142.550 | 147.800 | 149.800 | 207.450 |
| array_for | 4.240 | 7.300 | 11.620 | 11.080 | 11.375 |
| array_for_in | 11.855 | 18.370 | 46.400 | 42.760 | 51.380 |
| array_for_of | 2.680 | 7.960 | 12.780 | 18.730 | 21.820 |
| math_min | 7.780 | 13.120 | 34.815 | 28.990 | 38.035 |
| object_null | 33.590 | 26.800 | 36.550 | 46.620 | 39.900 |
| regexp_ascii | 83.500 | 139.050 | 120.450 | 141.850 | 188.050 |
| regexp_utf16 | 92.300 | 139.825 | 117.625 | 153.575 | 213.350 |
| string_build1 | 14.350 | 17.850 | 28.400 | 26.950 | 67.640 |
| string_build2 | 16.675 | 32.375 | 60.020 | 54.740 | 64.800 |
| string_concat0 | 18.800 | 39.770 | 52.850 | 49.870 | 55.220 |
| string_concat1 | 31.275 | 58.420 | 63.140 | 66.170 | 70.415 |
| string_concat2 | 191.225 | 191.750 | 242.200 | 430.400 | 269.200 |
| string_concat3 | 1565.750 | 1416.250 | 1809.000 | 3324.000 | 1836.500 |
| string_slice1 | 15.460 | 35.330 | 39.490 | 41.680 | 50.740 |
| string_slice2 | 27.630 | 58.100 | 92.440 | 92.840 | 101.150 |
| string_slice3 | 27.775 | 44.170 | 46.925 | 1326.750 | 50.380 |
| int_to_string | 17.830 | 20.640 | 23.930 | 27.130 | 31.870 |
| int_toString | 25.335 | 33.875 | 36.800 | 38.750 | 43.735 |
| float_to_string | 66.900 | 57.900 | 61.400 | 166.170 | 169.835 |
| float_toString | 64.585 | 63.950 | 65.750 | 173.420 | 178.585 |
| float_toFixed | 76.380 | 68.750 | 87.030 | 81.065 | 85.380 |
| float_toPrecision | 81.730 | 73.065 | 97.965 | 91.265 | 96.435 |
| float_toExponential | 79.465 | 73.100 | 100.370 | 93.320 | 98.820 |
| string_to_int | 20.500 | 30.105 | 25.100 | 68.075 | 66.600 |
| string_to_float | 31.015 | 32.715 | 35.740 | 101.875 | 95.325 |
| bigint64_arith | 4.460 | 11.895 | 40.550 | 27.125 | 45.200 |
| bigint256_arith | 42.575 | 36.550 | 65.125 | 72.610 | 87.170 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 24.840 | 25.938 | 28.482 | 36.460 | 40.951 |
| Babylon | 35.149 | 39.148 | 49.406 | 49.382 | 53.447 |
| FlightPlanner | 11.102 | 21.862 | 22.623 | 32.395 | 38.802 |
| acorn-wtb | 698.556 | 1054.470 | 1247.146 | 1808.350 | 1936.240 |
| async-fs | 58.159 | 75.421 | 77.795 | 224.203 | 161.819 |
| bigint-noble-ed25519 | 76.127 | 112.335 | 103.795 | 136.633 | 199.038 |
| cdjs | 129.679 | 213.562 | 300.801 | 300.471 | 342.321 |
| crypto | 20.520 | 62.025 | 100.427 | 92.114 | 101.730 |
| delta-blue | 68.234 | 81.879 | 105.535 | 112.503 | 124.243 |
| js-tokens | 44.495 | 67.124 | 67.578 | 96.440 | 115.396 |
| json-parse-inspector | 16.059 | 18.300 | 18.468 | 65.266 | 52.883 |
| json-stringify-inspector | 10.232 | 16.168 | 15.296 | 65.020 | 80.034 |
| lazy-collections | 25.213 | 56.926 | 48.246 | 52.541 | 54.810 |
| pdfjs | 62.537 | 122.678 | 200.453 | 200.746 | 216.584 |
| prettier-wtb | 293.284 | 454.568 | 449.450 | 467.666 | 508.341 |
| richards | 70.131 | 114.894 | 157.972 | 161.415 | 169.904 |
| typescript-octane | 1119.436 | 1454.897 | 1655.585 | 1494.280 | 1666.878 |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)

The five-call row excludes `js_loop_closure_leaf`, which stays in JavaScript. It reports the median of 5 block geometric means. The six-case result includes the loop.

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 16.1 | 15.8 | 14.9 | 15.1 |
| 0b. closure_leaf (captured k) | 24.7 | 26.5 | 15.6 | 15.9 |
| 0c. js_loop_closure_leaf (JS->JS) | 9.0 | 18.3 | 23.8 | 29.8 |
| 1. reactive_thunk (2x C+concat) | 108.8 | 122.8 | 115.0 | 180.4 |
| 2. prop_getter_thunk (get+C) | 158.6 | 195.8 | 169.7 | 212.0 |
| 3. mount_component (5x fclosure) | 178.1 | 366.6 | 344.3 | 606.1 |
| **Five C → JS cases (ns)** | 66.30 | 82.16 | 68.99 | 88.12 |
| **All-6 geomean (ns)** | 47.16 | 63.82 | 57.77 | 74.12 |
| **Reactive 1–3 geomean (ns)** | 145.39 | 206.57 | 188.70 | 285.13 |
| Peak RSS (MiB) | 5.8 | 2.9 | 2.4 | 2.2 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 09e3fbe0a4818c19ade77c2e5813ae98b0bdf95fc3ebf9bc2bef7c2bd1760573 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 09e3fbe0a4818c19ade77c2e5813ae98b0bdf95fc3ebf9bc2bef7c2bd1760573 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 6d2cc4340d23775578a4712acb11406919b1ec940d99383bab0878423f72bc64 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 4b9ebc0da875d7523fc37de8432091522299885155a7b43deea0d1187df4222b |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | f671a2bc6e77468803b170fb30c8bee1a26f076f3b062a4d6c8d1adfb3908066 |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) (`nsh_jscall`) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 8cd5a06339bd669c8516798e97169229243fd0cf10f9b635fa9b57a1370b41e8 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) (`nsh_jscall`) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 8cd5a06339bd669c8516798e97169229243fd0cf10f9b635fa9b57a1370b41e8 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) (`nsh_jscall`) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 09e66c91f38f665ddc1b475ba60be36aee55381d9652437cde2cfcfef4059148 |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 57ea9cfa0b4dca95e9ddee385b324c0cd13b8d4f6266525b8db53715b675ecb5 |

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
