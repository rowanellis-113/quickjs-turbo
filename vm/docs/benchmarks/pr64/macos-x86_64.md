# v0.18.0-turbo.pr64 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-29` · Engine commit: `ff5ddf55c03cabd69969ba11d9069a3068faa800` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 3,311.3 | 26.14 | 92.65 | 205.5 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 2,076.8 | 42.24 | 149.84 | 179.2 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 1,409.0 | 63.84 | 193.67 | 159.1 |
| Bellard QuickJS 2026-06-04 | 1,199.9 | 72.91 | 232.62 | 164.1 |
| QuickJS-NG 0.18.0 | 1,023.4 | 78.02 | 258.05 | 168.0 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 0.700 | 24.532 | 112.859 | 16.607 | 201.00 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 0.720 | 39.331 | 151.926 | 9.334 | 139.38 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 2.980 | 60.501 | 192.196 | 8.617 | 126.37 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.753 | 236.038 | 13.221 | 134.81 |
| QuickJS-NG 0.18.0 | 2.940 | 73.660 | 259.777 | 13.658 | 145.45 |

> **Same-session 5-way comparison (`v0.18.0-turbo.pr64`)**: Turbo TJIT V8-v7 `3,311.3` (`1.59×` Turbo TVM, `2.35×` Turbo PORTABLE, `3.24×` QuickJS-NG, `2.76×` Bellard), micro56 `26.14 ns/op` (`2.98×` NG, `2.79×` Bellard), and JetStream-17 `92.65 ms` (`1.62×` TVM, `2.09×` PORTABLE, `17/17` vs NG `2.79×`, `17/17` vs Bellard `2.51×`) at `16.61 MiB` median JetStream peak RSS.

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | 3,221.3, 3,309.5, 3,327.1, 3,313.2 | 26.13–26.32 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | 2,079.1, 2,079.5, 2,074.6, 2,074.0 | 42.22–42.35 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | 1,409.6, 1,408.3, 1,408.2, 1,411.4 | 63.83–64.01 |
| Bellard QuickJS 2026-06-04 | 1,192.3, 1,200.9, 1,201.0, 1,198.9 | 72.86–73.09 |
| QuickJS-NG 0.18.0 | 1,023.0, 1,024.6, 1,023.8, 1,017.9 | 77.89–78.68 |

## V8-v7 scores ↑

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 2118.333 | 1231.174 | 775.332 | 807.598 | 737.246 |
| DeltaBlue | 1928.499 | 1116.515 | 746.965 | 749.572 | 686.581 |
| Crypto | 2770.090 | 1665.904 | 786.416 | 946.582 | 761.947 |
| RayTrace | 4018.326 | 2781.184 | 1437.621 | 1519.077 | 1224.473 |
| EarleyBoyer | 3203.077 | 2460.254 | 1911.888 | 1973.130 | 1772.246 |
| RegExp | 3375.524 | 1858.852 | 1935.629 | 370.056 | 296.015 |
| Splay | 6509.420 | 4054.311 | 3650.826 | 3267.622 | 2766.013 |
| NavierStokes | 4484.198 | 2963.770 | 1767.111 | 2082.269 | 1753.310 |

## micro56 latency (ns/op) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.620 | 8.640 | 21.000 | 19.490 | 19.370 |
| date_now | 52.600 | 65.400 | 85.300 | 78.175 | 87.480 |
| prop_read | 3.760 | 8.055 | 15.540 | 15.465 | 14.765 |
| prop_write | 4.180 | 7.590 | 12.390 | 19.695 | 21.180 |
| prop_create | 27.425 | 32.630 | 59.450 | 78.000 | 96.125 |
| prop_delete | 81.100 | 102.300 | 136.750 | 118.000 | 131.500 |
| array_read | 4.300 | 7.210 | 14.150 | 11.700 | 14.355 |
| array_write | 3.190 | 7.250 | 9.055 | 9.830 | 9.070 |
| array_prop_create | 11.500 | 17.020 | 19.075 | 18.740 | 19.350 |
| array_length_decr | 4.530 | 19.770 | 36.650 | 34.390 | 36.770 |
| array_hole_length_decr | 6.140 | 21.920 | 51.170 | 47.110 | 51.620 |
| array_push | 11.615 | 41.700 | 54.880 | 49.250 | 53.750 |
| array_pop | 22.200 | 58.150 | 113.200 | 94.500 | 108.550 |
| typed_array_read | 5.590 | 6.635 | 15.280 | 14.980 | 16.240 |
| typed_array_write | 4.240 | 8.050 | 17.180 | 13.500 | 15.100 |
| global_read | 6.680 | 7.250 | 13.795 | 10.730 | 13.985 |
| global_write | 3.830 | 7.260 | 17.175 | 11.550 | 16.170 |
| global_write_strict | 3.830 | 7.170 | 17.840 | 11.550 | 16.600 |
| local_destruct | 10.420 | 37.000 | 36.125 | 40.500 | 48.895 |
| global_destruct | 18.595 | 50.440 | 53.215 | 55.250 | 69.095 |
| global_destruct_strict | 18.500 | 50.500 | 53.025 | 55.315 | 69.125 |
| func_call | 10.215 | 19.140 | 38.025 | 35.380 | 36.230 |
| closure_var | 21.100 | 26.925 | 41.990 | 39.250 | 39.915 |
| int_arith | 3.640 | 13.075 | 19.060 | 19.270 | 19.850 |
| float_arith | 6.700 | 16.040 | 31.800 | 23.700 | 32.970 |
| map_set | 136.000 | 188.000 | 203.000 | 280.000 | 325.400 |
| map_delete | 248.000 | 251.000 | 334.000 | 289.000 | 323.950 |
| weak_map_set | 67.990 | 88.970 | 148.650 | 108.350 | 202.600 |
| weak_map_delete | 151.500 | 273.000 | 350.900 | 251.000 | 357.000 |
| array_for | 9.260 | 12.570 | 23.910 | 20.480 | 24.550 |
| array_for_in | 22.160 | 27.230 | 87.580 | 73.980 | 93.945 |
| array_for_of | 4.300 | 21.440 | 18.880 | 32.840 | 37.940 |
| math_min | 15.960 | 34.875 | 46.800 | 42.200 | 51.200 |
| object_null | 55.750 | 46.900 | 63.000 | 79.275 | 65.200 |
| regexp_ascii | 167.600 | 296.350 | 253.000 | 258.650 | 363.100 |
| regexp_utf16 | 207.250 | 291.700 | 250.600 | 266.350 | 377.750 |
| string_build1 | 23.400 | 32.000 | 45.600 | 40.600 | 129.925 |
| string_build2 | 31.700 | 51.800 | 125.500 | 116.000 | 132.275 |
| string_concat0 | 35.100 | 76.005 | 94.400 | 96.690 | 95.100 |
| string_concat1 | 63.660 | 85.050 | 118.200 | 125.550 | 126.875 |
| string_concat2 | 276.500 | 243.900 | 410.800 | 844.100 | 489.100 |
| string_concat3 | 1621.000 | 1402.250 | 2486.000 | 6255.000 | 3056.000 |
| string_slice1 | 26.645 | 56.680 | 68.380 | 75.650 | 92.450 |
| string_slice2 | 47.250 | 83.230 | 179.550 | 168.825 | 187.775 |
| string_slice3 | 44.160 | 62.710 | 77.960 | 2580.000 | 80.760 |
| int_to_string | 33.100 | 35.830 | 43.000 | 48.435 | 60.000 |
| int_toString | 47.500 | 51.670 | 67.000 | 73.000 | 83.335 |
| float_to_string | 95.615 | 89.000 | 99.000 | 372.085 | 378.585 |
| float_toString | 112.115 | 106.670 | 122.130 | 395.915 | 401.330 |
| float_toFixed | 118.000 | 129.415 | 182.880 | 171.835 | 184.000 |
| float_toPrecision | 121.015 | 130.800 | 205.665 | 195.665 | 210.335 |
| float_toExponential | 121.670 | 132.330 | 206.670 | 196.000 | 211.330 |
| string_to_int | 35.080 | 50.800 | 52.725 | 127.200 | 128.500 |
| string_to_float | 57.500 | 58.080 | 69.300 | 185.500 | 183.400 |
| bigint64_arith | 47.140 | 48.050 | 70.900 | 51.000 | 79.300 |
| bigint256_arith | 65.200 | 69.250 | 122.000 | 126.500 | 157.000 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 34.844 | 40.578 | 49.660 | 62.008 | 69.912 |
| Babylon | 54.818 | 77.446 | 96.271 | 91.228 | 98.416 |
| FlightPlanner | 26.299 | 42.674 | 47.204 | 59.520 | 79.240 |
| acorn-wtb | 1071.145 | 1897.739 | 2223.238 | 2901.515 | 3061.218 |
| async-fs | 75.178 | 126.662 | 139.641 | 342.049 | 254.382 |
| bigint-noble-ed25519 | 105.278 | 172.017 | 177.681 | 214.313 | 278.446 |
| cdjs | 178.911 | 292.809 | 493.899 | 486.977 | 543.800 |
| crypto | 47.014 | 72.226 | 154.321 | 127.742 | 159.335 |
| delta-blue | 72.730 | 117.618 | 176.345 | 174.934 | 191.105 |
| js-tokens | 60.715 | 111.285 | 110.519 | 162.113 | 194.166 |
| json-parse-inspector | 38.312 | 66.067 | 116.114 | 101.724 | 93.731 |
| json-stringify-inspector | 16.382 | 25.592 | 28.036 | 113.847 | 161.180 |
| lazy-collections | 38.608 | 79.515 | 73.208 | 79.805 | 83.914 |
| pdfjs | 93.131 | 172.962 | 325.636 | 304.368 | 357.505 |
| prettier-wtb | 483.260 | 783.533 | 812.616 | 831.471 | 880.848 |
| richards | 87.619 | 140.926 | 229.160 | 219.673 | 236.906 |
| typescript-octane | 1805.746 | 2454.913 | 2838.619 | 2633.988 | 2774.578 |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 23.4 | 25.3 | 28.9 | 27.8 |
| 0b. closure_leaf (captured k) | 37.5 | 39.2 | 29.3 | 28.8 |
| 0c. js_loop_closure_leaf (JS->JS) | 23.2 | 29.8 | 43.5 | 54.0 |
| 1. reactive_thunk (2x C+concat) | 221.9 | 220.8 | 206.5 | 322.7 |
| 2. prop_getter_thunk (get+C) | 305.1 | 327.8 | 299.5 | 378.6 |
| 3. mount_component (5x fclosure) | 362.2 | 672.1 | 610.6 | 1113.6 |
| **All-6 geomean (ns)** | 89.07 | 106.24 | 105.65 | 134.36 |
| **Reactive 1–3 geomean (ns)** | 290.52 | 365.05 | 335.50 | 514.32 |
| Peak RSS (MiB) | 4.0 | 1.6 | 1.4 | 1.2 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) | ff5ddf55c03cabd69969ba11d9069a3068faa800 | cdb6e12cd8d407c4d709e1201cead56ad7f71cfa206f66c879a362ab9d80e48a |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) | ff5ddf55c03cabd69969ba11d9069a3068faa800 | cdb6e12cd8d407c4d709e1201cead56ad7f71cfa206f66c879a362ab9d80e48a |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) | ff5ddf55c03cabd69969ba11d9069a3068faa800 | 41eab807e1bd93422afde6de0d34e4b9cdde0d9e1bc0ee09295f8175f9f4fe51 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 1432105029f8d775099d434ad3da2835fbd77cd3907bab37c36163e889f25802 |
| QuickJS-Turbo TJIT (0.18.0-turbo.pr64) (`nsh_jscall`) | ff5ddf55c03cabd69969ba11d9069a3068faa800 | f9e1f8d10821d0190047007833b9220566d9c7b0091ea5552277cdd050756cb5 |
| QuickJS-Turbo TVM (0.18.0-turbo.pr64) (`nsh_jscall`) | ff5ddf55c03cabd69969ba11d9069a3068faa800 | f9e1f8d10821d0190047007833b9220566d9c7b0091ea5552277cdd050756cb5 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.pr64) (`nsh_jscall`) | ff5ddf55c03cabd69969ba11d9069a3068faa800 | cc8e3ede1c1f2dc5b2a4fe9ca1630c07b4c5ad15deabcc9f71f50ef4262f9548 |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 4df82e73cacd6cc485cefd289fb65594a13fb57133a513bd7b3049f9c03d2fb0 |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json)
