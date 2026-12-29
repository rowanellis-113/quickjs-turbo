# v0.18.0-turbo.pr64 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0` · Date: `2026-12-29` · Engine commit: `43e3948860e98a9f4d990bdbe110fcef4ff5630f` · Affinity: `darwin-default-qos-unpinned`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 5,519.4 | 12.82 | 57.00 | 211.3 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 3,054.5 | 21.48 | 91.28 | 165.1 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 2,264.8 | 32.63 | 109.02 | 161.1 |
| Bellard QuickJS 2026-06-04 | 1,828.7 | 37.91 | 140.12 | 152.0 |
| QuickJS-NG 0.18.0 | 1,615.2 | 39.21 | 153.41 | 161.2 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 0.385 | 12.059 | 62.879 | 19.469 | 200.60 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 0.385 | 20.013 | 91.859 | 10.648 | 140.23 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 1.610 | 30.953 | 107.984 | 10.352 | 122.50 |
| Bellard QuickJS 2026-06-04 | 1.685 | 35.892 | 139.948 | 9.656 | 139.50 |
| QuickJS-NG 0.18.0 | 1.620 | 37.080 | 153.394 | 10.492 | 129.99 |

> **Same-session 5-way comparison (`v0.18.0-turbo.pr64`)**: Turbo TJIT V8-v7 `5,519.4` (`1.81×` Turbo TVM, `2.44×` Turbo PORTABLE, `3.42×` QuickJS-NG, `3.02×` Bellard), micro56 `12.82 ns/op` (`3.06×` NG, `2.96×` Bellard), and JetStream-17 `57.00 ms` (`1.60×` TVM, `1.91×` PORTABLE, `17/17` vs NG `2.69×`, `17/17` vs Bellard `2.46×`) at `19.47 MiB` median JetStream peak RSS.

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 5,947.6, 5,526.1, 5,512.7, 5,452.1 | 12.76–12.97 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 3,215.0, 3,068.3, 3,038.6, 3,040.7 | 21.37–21.97 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 2,346.6, 2,266.7, 2,246.2, 2,262.8 | 32.19–33.74 |
| Bellard QuickJS 2026-06-04 | 1,843.7, 1,843.6, 1,812.6, 1,813.8 | 37.53–38.93 |
| QuickJS-NG 0.18.0 | 1,661.2, 1,629.4, 1,600.7, 1,601.1 | 39.11–39.58 |

## V8-v7 scores ↑

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 2725.455 | 1716.465 | 1151.493 | 1172.170 | 1077.231 |
| DeltaBlue | 2474.148 | 1865.444 | 1252.482 | 1199.115 | 1055.451 |
| Crypto | 6480.689 | 2008.583 | 1281.958 | 1362.059 | 1257.739 |
| RayTrace | 7464.427 | 4730.983 | 2453.709 | 2682.998 | 2116.710 |
| EarleyBoyer | 5026.330 | 4189.632 | 3337.698 | 3267.186 | 2825.114 |
| RegExp | 5821.645 | 3153.914 | 3147.133 | 499.148 | 432.144 |
| Splay | 8848.501 | 6302.687 | 5872.208 | 5670.712 | 5035.541 |
| NavierStokes | 10294.687 | 3082.740 | 2528.331 | 2655.932 | 2513.263 |

## micro56 latency (ns/op) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 0.730 | 3.300 | 10.325 | 10.700 | 10.170 |
| date_now | 30.400 | 27.290 | 38.710 | 34.040 | 46.145 |
| prop_read | 2.790 | 4.615 | 8.390 | 8.110 | 7.735 |
| prop_write | 0.400 | 2.660 | 7.150 | 6.210 | 6.315 |
| prop_create | 15.780 | 17.445 | 29.790 | 37.715 | 44.645 |
| prop_delete | 44.725 | 56.620 | 70.650 | 62.975 | 67.145 |
| array_read | 2.460 | 3.430 | 6.320 | 6.235 | 6.245 |
| array_write | 0.720 | 3.390 | 4.680 | 4.565 | 4.725 |
| array_prop_create | 3.290 | 8.310 | 11.835 | 13.065 | 11.865 |
| array_length_decr | 4.140 | 8.020 | 14.730 | 14.270 | 16.130 |
| array_hole_length_decr | 4.270 | 12.585 | 24.770 | 22.495 | 24.875 |
| array_push | 6.020 | 19.490 | 34.840 | 31.070 | 33.490 |
| array_pop | 7.930 | 27.020 | 55.370 | 51.940 | 54.780 |
| typed_array_read | 2.380 | 3.450 | 8.470 | 7.905 | 8.895 |
| typed_array_write | 1.620 | 3.560 | 8.370 | 8.300 | 8.450 |
| global_read | 2.840 | 3.250 | 6.650 | 6.720 | 6.960 |
| global_write | 1.590 | 3.100 | 7.390 | 5.340 | 6.895 |
| global_write_strict | 1.590 | 3.100 | 7.400 | 5.440 | 7.400 |
| local_destruct | 7.895 | 16.670 | 19.020 | 20.815 | 23.215 |
| global_destruct | 10.505 | 21.435 | 25.375 | 28.975 | 35.285 |
| global_destruct_strict | 10.555 | 21.445 | 26.855 | 28.810 | 35.190 |
| func_call | 7.530 | 9.880 | 19.890 | 19.175 | 17.995 |
| closure_var | 8.000 | 10.565 | 21.190 | 20.080 | 20.670 |
| int_arith | 1.400 | 6.020 | 10.555 | 10.625 | 10.570 |
| float_arith | 2.800 | 9.425 | 15.020 | 12.815 | 14.400 |
| map_set | 70.375 | 114.050 | 113.325 | 149.375 | 167.675 |
| map_delete | 130.700 | 152.375 | 156.400 | 157.950 | 168.450 |
| weak_map_set | 40.420 | 57.800 | 63.050 | 60.780 | 112.550 |
| weak_map_delete | 79.900 | 141.400 | 142.625 | 137.625 | 199.500 |
| array_for | 4.240 | 6.840 | 11.170 | 11.075 | 10.450 |
| array_for_in | 12.115 | 16.180 | 44.665 | 39.210 | 46.050 |
| array_for_of | 2.640 | 8.080 | 11.405 | 17.940 | 20.250 |
| math_min | 7.370 | 12.930 | 35.200 | 28.845 | 38.265 |
| object_null | 29.855 | 24.300 | 33.925 | 42.800 | 39.400 |
| regexp_ascii | 78.175 | 133.800 | 110.425 | 140.300 | 175.500 |
| regexp_utf16 | 88.475 | 132.850 | 110.650 | 148.350 | 189.150 |
| string_build1 | 13.850 | 16.550 | 28.400 | 24.950 | 60.030 |
| string_build2 | 17.575 | 29.950 | 57.770 | 53.250 | 59.390 |
| string_concat0 | 17.415 | 35.700 | 52.375 | 50.000 | 52.645 |
| string_concat1 | 30.845 | 52.270 | 58.740 | 63.890 | 62.820 |
| string_concat2 | 189.950 | 191.175 | 241.700 | 427.100 | 267.350 |
| string_concat3 | 1565.000 | 1416.500 | 1808.000 | 3312.000 | 1837.250 |
| string_slice1 | 14.920 | 32.810 | 37.165 | 41.590 | 46.420 |
| string_slice2 | 27.070 | 57.000 | 93.090 | 90.730 | 95.970 |
| string_slice3 | 26.405 | 39.290 | 43.620 | 1307.250 | 44.920 |
| int_to_string | 17.225 | 20.300 | 21.490 | 25.575 | 31.155 |
| int_toString | 24.210 | 31.855 | 34.620 | 36.200 | 40.760 |
| float_to_string | 66.670 | 57.465 | 61.150 | 166.085 | 169.500 |
| float_toString | 64.330 | 63.500 | 65.700 | 173.000 | 177.665 |
| float_toFixed | 76.565 | 69.065 | 85.950 | 79.850 | 84.050 |
| float_toPrecision | 79.800 | 70.650 | 96.270 | 90.035 | 95.135 |
| float_toExponential | 78.000 | 70.650 | 99.350 | 93.450 | 97.635 |
| string_to_int | 20.020 | 27.370 | 23.550 | 68.025 | 66.025 |
| string_to_float | 30.600 | 32.250 | 35.020 | 100.375 | 94.975 |
| bigint64_arith | 4.410 | 11.735 | 37.070 | 26.475 | 40.350 |
| bigint256_arith | 38.965 | 36.155 | 63.065 | 69.125 | 81.580 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 23.876 | 27.468 | 29.691 | 35.694 | 39.782 |
| Babylon | 30.426 | 38.347 | 48.891 | 48.887 | 55.552 |
| FlightPlanner | 10.343 | 19.348 | 21.518 | 30.333 | 37.405 |
| acorn-wtb | 667.711 | 1029.579 | 1194.874 | 1756.942 | 1872.286 |
| async-fs | 58.083 | 75.617 | 75.178 | 218.956 | 161.058 |
| bigint-noble-ed25519 | 72.161 | 108.742 | 98.234 | 131.918 | 193.976 |
| cdjs | 128.037 | 209.700 | 299.136 | 298.048 | 339.174 |
| crypto | 20.061 | 64.109 | 97.995 | 89.014 | 100.000 |
| delta-blue | 58.437 | 71.901 | 111.396 | 112.989 | 126.113 |
| js-tokens | 41.880 | 66.758 | 64.361 | 98.327 | 112.414 |
| json-parse-inspector | 15.181 | 30.017 | 54.123 | 57.607 | 52.189 |
| json-stringify-inspector | 11.706 | 15.137 | 14.738 | 64.187 | 80.063 |
| lazy-collections | 24.789 | 53.655 | 46.203 | 51.997 | 53.499 |
| pdfjs | 60.507 | 124.481 | 197.929 | 198.995 | 217.719 |
| prettier-wtb | 272.362 | 428.496 | 434.444 | 460.353 | 486.780 |
| richards | 67.741 | 104.101 | 151.292 | 154.073 | 168.942 |
| typescript-octane | 1090.252 | 1405.850 | 1562.509 | 1440.078 | 1551.923 |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 16.3 | 17.7 | 14.9 | 15.5 |
| 0b. closure_leaf (captured k) | 27.4 | 27.0 | 16.3 | 16.5 |
| 0c. js_loop_closure_leaf (JS->JS) | 10.4 | 18.3 | 25.2 | 31.1 |
| 1. reactive_thunk (2x C+concat) | 119.8 | 132.7 | 122.3 | 182.4 |
| 2. prop_getter_thunk (get+C) | 166.9 | 192.1 | 178.6 | 214.1 |
| 3. mount_component (5x fclosure) | 209.4 | 372.2 | 343.8 | 631.4 |
| **All-6 geomean (ns)** | 51.86 | 66.04 | 59.85 | 76.22 |
| **Reactive 1–3 geomean (ns)** | 161.17 | 211.70 | 195.83 | 291.06 |
| Peak RSS (MiB) | 6.0 | 3.0 | 2.5 | 2.2 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 43e3948860e98a9f4d990bdbe110fcef4ff5630f | 70cfe8b9e0bf51ed615f439d10db636d853d1d5fead289e132276dbb77c5a010 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 43e3948860e98a9f4d990bdbe110fcef4ff5630f | 70cfe8b9e0bf51ed615f439d10db636d853d1d5fead289e132276dbb77c5a010 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 43e3948860e98a9f4d990bdbe110fcef4ff5630f | 56fb12449bb6693b84c0b998a47624c27e208cc8ffbfd8da8e9d9d927d5dd2bc |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 4b9ebc0da875d7523fc37de8432091522299885155a7b43deea0d1187df4222b |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | f671a2bc6e77468803b170fb30c8bee1a26f076f3b062a4d6c8d1adfb3908066 |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) (`nsh_jscall`) | 43e3948860e98a9f4d990bdbe110fcef4ff5630f | e43c5e32b6848cf7b45784f4ac269bf4c4d7709880461c5dafeb52775c77cae4 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) (`nsh_jscall`) | 43e3948860e98a9f4d990bdbe110fcef4ff5630f | e43c5e32b6848cf7b45784f4ac269bf4c4d7709880461c5dafeb52775c77cae4 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) (`nsh_jscall`) | 43e3948860e98a9f4d990bdbe110fcef4ff5630f | aa2543b122be8f21e3653a9e32d4c3efe19708c2f3d18bb41aec438cddb72002 |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 57ea9cfa0b4dca95e9ddee385b324c0cd13b8d4f6266525b8db53715b675ecb5 |

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
