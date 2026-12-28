# v0.18.0-turbo.pr64 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0` · Date: `2026-12-28` · Engine commit: `03a91cc85e6e749ace85e668dd0c60d9b7b56ee1` · Affinity: `darwin-default-qos-unpinned`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 6,143.2 | 17.87 | 49.48 | 210.9 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 3,379.8 | 21.30 | 79.94 | 165.4 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 2,580.4 | 31.57 | 93.23 | 161.2 |
| Bellard QuickJS 2026-06-04 | 2,022.1 | 36.92 | 121.68 | 152.3 |
| QuickJS-NG 0.18.0 | 1,801.6 | 38.20 | 131.70 | 161.2 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 0.370 | 16.691 | 56.540 | 19.539 | 204.06 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 0.360 | 19.824 | 81.499 | 10.750 | 140.41 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 1.560 | 29.946 | 93.472 | 10.352 | 122.17 |
| Bellard QuickJS 2026-06-04 | 1.640 | 34.960 | 122.977 | 9.766 | 139.70 |
| QuickJS-NG 0.18.0 | 1.565 | 36.114 | 131.799 | 10.508 | 130.09 |

> **Same-session 5-way comparison (`v0.18.0-turbo.pr64`)**: Turbo TJIT V8-v7 `6,143.2` (`1.82×` Turbo TVM, `2.38×` Turbo PORTABLE, `3.41×` QuickJS-NG, `3.04×` Bellard), micro56 `17.87 ns/op` (`2.14×` NG, `2.07×` Bellard), and JetStream-17 `49.48 ms` (`1.62×` TVM, `1.88×` PORTABLE, `17/17` vs NG `2.66×`, `17/17` vs Bellard `2.46×`) at `19.54 MiB` median JetStream peak RSS.

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 6,275.3, 6,140.8, 6,109.2, 6,145.5 | 17.86–18.37 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 3,418.5, 3,402.2, 3,309.7, 3,357.5 | 21.28–21.37 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 2,594.7, 2,580.7, 2,576.1, 2,580.0 | 31.54–31.60 |
| Bellard QuickJS 2026-06-04 | 2,032.7, 2,026.3, 2,017.8, 2,016.7 | 36.85–37.08 |
| QuickJS-NG 0.18.0 | 1,809.0, 1,802.3, 1,787.6, 1,800.8 | 38.14–38.23 |

## V8-v7 scores ↑

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 3139.100 | 1830.562 | 1354.922 | 1292.011 | 1188.147 |
| DeltaBlue | 2788.168 | 2091.236 | 1443.663 | 1306.447 | 1151.158 |
| Crypto | 7148.104 | 2190.750 | 1457.161 | 1531.602 | 1433.497 |
| RayTrace | 8372.127 | 5179.566 | 2824.090 | 2960.427 | 2403.926 |
| EarleyBoyer | 5787.340 | 4545.600 | 3774.081 | 3734.222 | 3214.083 |
| RegExp | 6417.843 | 3490.380 | 3442.587 | 521.739 | 454.929 |
| Splay | 9425.376 | 6974.483 | 6544.101 | 6317.249 | 5655.782 |
| NavierStokes | 11190.615 | 3530.110 | 2853.532 | 3008.423 | 2823.107 |

## micro56 latency (ns/op) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.500 | 3.300 | 9.980 | 9.780 | 9.600 |
| date_now | 30.900 | 27.300 | 38.600 | 33.900 | 46.150 |
| prop_read | 2.840 | 4.610 | 8.060 | 7.900 | 7.670 |
| prop_write | 4.190 | 2.640 | 6.780 | 5.700 | 5.780 |
| prop_create | 15.400 | 17.475 | 28.250 | 37.315 | 43.865 |
| prop_delete | 44.600 | 53.900 | 69.000 | 60.070 | 64.800 |
| array_read | 4.300 | 3.420 | 6.000 | 6.195 | 5.920 |
| array_write | 4.180 | 3.390 | 4.440 | 4.380 | 4.560 |
| array_prop_create | 5.300 | 8.300 | 11.700 | 12.400 | 11.250 |
| array_length_decr | 18.840 | 8.030 | 13.960 | 13.470 | 14.230 |
| array_hole_length_decr | 26.410 | 12.860 | 21.985 | 21.400 | 21.945 |
| array_push | 6.020 | 19.640 | 34.700 | 31.100 | 33.400 |
| array_pop | 9.800 | 26.750 | 54.200 | 50.200 | 53.800 |
| typed_array_read | 2.360 | 3.340 | 8.180 | 7.650 | 8.440 |
| typed_array_write | 1.970 | 3.530 | 8.020 | 8.145 | 8.400 |
| global_read | 2.760 | 3.250 | 6.330 | 6.700 | 6.690 |
| global_write | 2.150 | 2.940 | 6.510 | 5.150 | 6.530 |
| global_write_strict | 2.150 | 2.940 | 6.510 | 5.150 | 6.530 |
| local_destruct | 7.920 | 16.790 | 17.420 | 20.750 | 22.940 |
| global_destruct | 10.380 | 21.555 | 24.500 | 28.250 | 34.380 |
| global_destruct_strict | 10.365 | 21.555 | 24.500 | 28.250 | 34.380 |
| func_call | 7.700 | 9.880 | 19.150 | 18.490 | 17.250 |
| closure_var | 8.270 | 10.415 | 20.600 | 19.850 | 20.075 |
| int_arith | 1.400 | 6.000 | 10.540 | 10.500 | 10.540 |
| float_arith | 11.000 | 9.100 | 14.250 | 12.100 | 13.800 |
| map_set | 70.200 | 114.650 | 111.750 | 149.550 | 167.000 |
| map_delete | 127.400 | 153.200 | 155.500 | 157.500 | 165.350 |
| weak_map_set | 39.075 | 56.630 | 62.350 | 55.170 | 111.175 |
| weak_map_delete | 76.450 | 140.000 | 139.250 | 135.750 | 198.250 |
| array_for | 4.420 | 6.605 | 10.585 | 9.840 | 10.130 |
| array_for_in | 37.500 | 16.115 | 40.875 | 39.105 | 45.350 |
| array_for_of | 2.660 | 8.070 | 11.275 | 17.800 | 19.260 |
| math_min | 7.360 | 12.900 | 35.200 | 28.900 | 37.975 |
| object_null | 35.290 | 24.200 | 33.900 | 43.100 | 39.400 |
| regexp_ascii | 75.200 | 135.300 | 109.500 | 138.100 | 175.300 |
| regexp_utf16 | 87.700 | 134.300 | 108.900 | 147.650 | 188.450 |
| string_build1 | 47.230 | 15.750 | 25.000 | 23.700 | 59.700 |
| string_build2 | 46.940 | 29.450 | 57.030 | 53.290 | 59.280 |
| string_concat0 | 19.560 | 35.390 | 52.320 | 47.180 | 52.580 |
| string_concat1 | 33.835 | 51.550 | 58.165 | 58.230 | 62.690 |
| string_concat2 | 208.250 | 190.550 | 242.050 | 425.600 | 267.750 |
| string_concat3 | 1568.500 | 1417.000 | 1810.500 | 3318.500 | 1839.750 |
| string_slice1 | 14.945 | 32.730 | 36.490 | 36.810 | 44.910 |
| string_slice2 | 26.700 | 57.090 | 93.330 | 91.140 | 94.580 |
| string_slice3 | 26.060 | 37.765 | 43.160 | 1397.750 | 44.890 |
| int_to_string | 21.200 | 19.600 | 20.600 | 23.915 | 28.130 |
| int_toString | 23.000 | 31.100 | 32.200 | 34.330 | 38.670 |
| float_to_string | 65.830 | 56.750 | 61.000 | 165.750 | 169.250 |
| float_toString | 63.830 | 63.670 | 65.170 | 173.085 | 178.165 |
| float_toFixed | 76.265 | 68.700 | 86.100 | 80.030 | 83.965 |
| float_toPrecision | 79.470 | 70.670 | 95.765 | 89.735 | 94.470 |
| float_toExponential | 77.770 | 70.800 | 99.335 | 93.000 | 97.530 |
| string_to_int | 19.700 | 27.300 | 23.500 | 68.000 | 66.160 |
| string_to_float | 30.900 | 32.000 | 35.000 | 100.000 | 94.800 |
| bigint64_arith | 33.100 | 11.740 | 36.100 | 26.400 | 39.900 |
| bigint256_arith | 54.200 | 36.420 | 60.150 | 68.000 | 80.500 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 22.370 | 23.354 | 24.379 | 30.480 | 34.044 |
| Babylon | 27.020 | 34.061 | 41.206 | 43.553 | 47.595 |
| FlightPlanner | 8.984 | 16.920 | 18.331 | 27.791 | 31.917 |
| acorn-wtb | 578.822 | 927.800 | 1013.526 | 1565.399 | 1653.250 |
| async-fs | 48.648 | 63.588 | 63.226 | 182.033 | 133.645 |
| bigint-noble-ed25519 | 58.847 | 93.957 | 86.651 | 117.557 | 175.145 |
| cdjs | 98.778 | 184.986 | 250.411 | 253.069 | 287.103 |
| crypto | 18.139 | 55.155 | 82.324 | 78.389 | 83.413 |
| delta-blue | 49.572 | 61.501 | 89.519 | 98.756 | 111.766 |
| js-tokens | 37.128 | 57.377 | 56.319 | 82.299 | 97.767 |
| json-parse-inspector | 14.789 | 26.730 | 48.102 | 52.437 | 43.894 |
| json-stringify-inspector | 10.990 | 13.847 | 13.792 | 55.052 | 68.381 |
| lazy-collections | 20.652 | 45.581 | 39.704 | 43.023 | 44.138 |
| pdfjs | 51.660 | 106.171 | 166.889 | 167.879 | 183.597 |
| prettier-wtb | 232.804 | 387.190 | 372.006 | 394.789 | 424.424 |
| richards | 56.782 | 95.157 | 129.044 | 136.614 | 146.607 |
| typescript-octane | 940.610 | 1253.497 | 1354.795 | 1253.453 | 1360.492 |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 17.0 | 15.2 | 13.5 | 13.7 |
| 0b. closure_leaf (captured k) | 13.4 | 23.4 | 13.9 | 14.5 |
| 0c. js_loop_closure_leaf (JS->JS) | 9.2 | 15.9 | 21.3 | 27.2 |
| 1. reactive_thunk (2x C+concat) | 120.5 | 115.5 | 108.1 | 152.7 |
| 2. prop_getter_thunk (get+C) | 155.9 | 170.0 | 153.7 | 184.9 |
| 3. mount_component (5x fclosure) | 190.4 | 320.6 | 295.9 | 535.8 |
| **All-6 geomean (ns)** | 44.24 | 57.36 | 51.95 | 65.88 |
| **Reactive 1–3 geomean (ns)** | 152.93 | 184.64 | 170.04 | 247.32 |
| Peak RSS (MiB) | 5.9 | 3.0 | 2.5 | 2.2 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 03a91cc85e6e749ace85e668dd0c60d9b7b56ee1 | 645c4a3f27aa0d2571e18e8eecaafb8c765efa36af1d90d58b44a99c9e6ecd20 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 03a91cc85e6e749ace85e668dd0c60d9b7b56ee1 | 645c4a3f27aa0d2571e18e8eecaafb8c765efa36af1d90d58b44a99c9e6ecd20 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 03a91cc85e6e749ace85e668dd0c60d9b7b56ee1 | 56fb12449bb6693b84c0b998a47624c27e208cc8ffbfd8da8e9d9d927d5dd2bc |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 99d283a88b0e87375b661921698683fe2c7741349d0eeb3ec867fc1396520e95 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | f671a2bc6e77468803b170fb30c8bee1a26f076f3b062a4d6c8d1adfb3908066 |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) (`nsh_jscall`) | 03a91cc85e6e749ace85e668dd0c60d9b7b56ee1 | 10d2ea1c96f2d7efadc5cf9c1bfec452844ef5dc1fd5a31eec456be7bd78aa10 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) (`nsh_jscall`) | 03a91cc85e6e749ace85e668dd0c60d9b7b56ee1 | 10d2ea1c96f2d7efadc5cf9c1bfec452844ef5dc1fd5a31eec456be7bd78aa10 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) (`nsh_jscall`) | 03a91cc85e6e749ace85e668dd0c60d9b7b56ee1 | aa2543b122be8f21e3653a9e32d4c3efe19708c2f3d18bb41aec438cddb72002 |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 57ea9cfa0b4dca95e9ddee385b324c0cd13b8d4f6266525b8db53715b675ecb5 |

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
