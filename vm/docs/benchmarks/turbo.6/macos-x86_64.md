# v0.18.0-turbo.6 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2027-01-02` · Engine commit: `f74ea02a0301e764e0e3998b09ede3cf0a86de79` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | 3,260.1 | 26.83 | 94.61 | 205.1 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | 2,075.9 | 42.36 | 148.97 | 179.3 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | 1,413.2 | 63.41 | 183.77 | 159.0 |
| Bellard QuickJS 2026-06-04 | 1,201.5 | 72.89 | 236.48 | 159.3 |
| QuickJS-NG 0.18.0 | 1,017.8 | 78.10 | 258.04 | 170.7 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | 0.700 | 25.163 | 113.194 | 16.893 | 200.40 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | 0.720 | 39.435 | 150.581 | 9.234 | 140.10 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | 3.030 | 60.116 | 182.457 | 8.271 | 126.64 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.734 | 237.577 | 13.104 | 137.11 |
| QuickJS-NG 0.18.0 | 2.940 | 73.732 | 259.931 | 13.449 | 126.78 |

> **Same-session 5-way comparison (`v0.18.0-turbo.6`)**: Turbo TJIT V8-v7 `3,260.1` (`1.57×` Turbo TVM, `2.31×` Turbo PORTABLE, `3.20×` QuickJS-NG, `2.71×` Bellard), micro56 `26.83 ns/op` (`2.91×` NG, `2.72×` Bellard), and JetStream-17 `94.61 ms` (`1.57×` TVM, `1.94×` PORTABLE, `17/17` vs NG `2.73×`, `17/17` vs Bellard `2.50×`) at `16.89 MiB` median JetStream peak RSS.

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | 3,182.0, 3,267.5, 3,275.7, 3,252.7 | 26.80–26.93 |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | 2,072.3, 2,080.9, 2,079.5, 2,052.4 | 42.34–42.38 |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | 1,424.8, 1,417.6, 1,387.4, 1,408.8 | 63.34–63.69 |
| Bellard QuickJS 2026-06-04 | 1,196.4, 1,204.3, 1,198.6, 1,208.5 | 72.84–73.25 |
| QuickJS-NG 0.18.0 | 997.3, 1,020.8, 1,014.7, 1,032.3 | 78.06–78.26 |

## V8-v7 scores ↑

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 2161.544 | 1222.171 | 784.202 | 799.353 | 735.153 |
| DeltaBlue | 2020.554 | 1098.036 | 751.527 | 753.222 | 686.640 |
| Crypto | 2722.516 | 1666.074 | 791.773 | 947.598 | 759.104 |
| RayTrace | 3735.114 | 2808.438 | 1431.487 | 1509.480 | 1260.763 |
| EarleyBoyer | 2906.754 | 2454.063 | 1932.914 | 1980.846 | 1737.931 |
| RegExp | 3437.710 | 1865.814 | 1943.437 | 369.128 | 297.274 |
| Splay | 6452.687 | 4041.051 | 3673.061 | 3340.711 | 2737.154 |
| NavierStokes | 4476.983 | 2969.926 | 1759.870 | 2080.410 | 1752.659 |

## micro56 latency (ns/op) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.340 | 8.640 | 19.490 | 19.490 | 19.370 |
| date_now | 52.800 | 64.400 | 81.800 | 77.600 | 89.000 |
| prop_read | 4.185 | 7.990 | 15.260 | 15.480 | 14.690 |
| prop_write | 4.220 | 7.590 | 12.640 | 19.700 | 21.160 |
| prop_create | 30.750 | 32.715 | 59.500 | 77.750 | 96.000 |
| prop_delete | 80.850 | 101.200 | 137.250 | 118.500 | 131.250 |
| array_read | 4.065 | 7.210 | 14.250 | 11.660 | 14.350 |
| array_write | 3.200 | 7.240 | 9.560 | 9.830 | 9.060 |
| array_prop_create | 11.250 | 16.420 | 19.990 | 18.745 | 19.365 |
| array_length_decr | 5.060 | 19.670 | 36.730 | 34.585 | 36.735 |
| array_hole_length_decr | 7.190 | 21.935 | 51.150 | 47.140 | 51.610 |
| array_push | 26.200 | 41.700 | 55.550 | 48.800 | 54.100 |
| array_pop | 33.700 | 58.200 | 112.800 | 94.400 | 108.580 |
| typed_array_read | 5.590 | 6.655 | 15.300 | 14.980 | 16.240 |
| typed_array_write | 4.800 | 8.050 | 16.650 | 13.500 | 15.110 |
| global_read | 6.700 | 7.250 | 12.330 | 10.735 | 14.005 |
| global_write | 3.855 | 7.170 | 17.425 | 11.550 | 16.350 |
| global_write_strict | 3.875 | 7.180 | 17.440 | 11.550 | 16.150 |
| local_destruct | 11.650 | 37.045 | 36.375 | 40.670 | 49.170 |
| global_destruct | 18.560 | 50.740 | 54.065 | 55.500 | 69.500 |
| global_destruct_strict | 18.380 | 51.130 | 54.055 | 55.440 | 69.565 |
| func_call | 10.230 | 23.955 | 37.840 | 35.050 | 36.160 |
| closure_var | 21.230 | 27.500 | 41.500 | 39.000 | 40.000 |
| int_arith | 3.640 | 13.050 | 19.000 | 19.300 | 19.850 |
| float_arith | 6.740 | 16.030 | 31.800 | 23.700 | 32.950 |
| map_set | 135.000 | 186.550 | 202.500 | 280.000 | 324.000 |
| map_delete | 252.000 | 253.500 | 339.500 | 290.000 | 322.500 |
| weak_map_set | 65.510 | 86.690 | 149.200 | 107.725 | 202.100 |
| weak_map_delete | 152.450 | 279.500 | 353.300 | 251.500 | 358.600 |
| array_for | 9.260 | 12.570 | 23.940 | 20.485 | 24.490 |
| array_for_in | 22.100 | 27.770 | 84.660 | 73.945 | 93.930 |
| array_for_of | 4.260 | 21.490 | 18.820 | 32.860 | 37.910 |
| math_min | 16.850 | 35.965 | 46.000 | 42.050 | 51.190 |
| object_null | 55.000 | 48.925 | 63.780 | 80.050 | 65.000 |
| regexp_ascii | 155.550 | 304.300 | 251.750 | 258.950 | 361.300 |
| regexp_utf16 | 190.200 | 298.700 | 249.950 | 265.650 | 376.800 |
| string_build1 | 22.150 | 31.600 | 44.400 | 40.600 | 130.400 |
| string_build2 | 31.800 | 51.600 | 124.700 | 115.850 | 131.725 |
| string_concat0 | 36.615 | 77.245 | 92.610 | 96.690 | 96.070 |
| string_concat1 | 66.530 | 82.400 | 119.700 | 126.000 | 127.900 |
| string_concat2 | 279.750 | 240.200 | 402.600 | 843.700 | 490.000 |
| string_concat3 | 1622.000 | 1409.500 | 2425.000 | 6240.000 | 3057.000 |
| string_slice1 | 25.690 | 55.840 | 67.300 | 73.150 | 92.830 |
| string_slice2 | 43.310 | 82.300 | 181.850 | 170.625 | 190.075 |
| string_slice3 | 41.890 | 62.130 | 77.470 | 2580.000 | 82.550 |
| int_to_string | 32.200 | 34.085 | 42.750 | 48.500 | 60.000 |
| int_toString | 46.670 | 51.170 | 64.915 | 73.000 | 83.000 |
| float_to_string | 95.785 | 86.030 | 98.270 | 372.170 | 378.670 |
| float_toString | 111.365 | 105.900 | 121.530 | 396.000 | 401.330 |
| float_toFixed | 119.165 | 132.265 | 182.835 | 172.830 | 184.170 |
| float_toPrecision | 119.615 | 129.820 | 204.000 | 198.000 | 210.670 |
| float_toExponential | 120.835 | 133.000 | 206.000 | 196.670 | 211.330 |
| string_to_int | 33.690 | 50.500 | 50.400 | 126.525 | 128.450 |
| string_to_float | 55.460 | 56.575 | 68.450 | 185.500 | 183.200 |
| bigint64_arith | 47.700 | 48.600 | 69.200 | 51.080 | 79.450 |
| bigint256_arith | 66.400 | 69.500 | 122.000 | 126.400 | 157.500 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | Bellard | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 34.513 | 40.527 | 49.506 | 61.442 | 69.259 |
| Babylon | 69.171 | 78.964 | 95.934 | 91.724 | 95.985 |
| FlightPlanner | 29.233 | 47.149 | 53.047 | 63.410 | 73.821 |
| acorn-wtb | 1095.369 | 1918.218 | 2175.106 | 2898.916 | 3206.569 |
| async-fs | 74.083 | 124.394 | 131.619 | 342.004 | 256.505 |
| bigint-noble-ed25519 | 110.990 | 171.925 | 175.326 | 216.614 | 278.117 |
| cdjs | 194.307 | 318.106 | 490.643 | 569.709 | 544.446 |
| crypto | 48.222 | 72.482 | 153.208 | 127.523 | 159.370 |
| delta-blue | 71.174 | 117.897 | 174.646 | 175.665 | 191.151 |
| js-tokens | 59.292 | 111.074 | 109.653 | 161.001 | 200.524 |
| json-parse-inspector | 37.543 | 44.842 | 49.165 | 104.857 | 94.635 |
| json-stringify-inspector | 15.741 | 25.578 | 27.923 | 114.322 | 157.706 |
| lazy-collections | 38.972 | 80.188 | 73.688 | 79.621 | 83.512 |
| pdfjs | 97.178 | 185.864 | 333.504 | 317.956 | 368.785 |
| prettier-wtb | 470.339 | 777.471 | 791.582 | 821.416 | 885.329 |
| richards | 85.005 | 142.922 | 224.480 | 219.720 | 236.331 |
| typescript-octane | 1751.529 | 2469.259 | 2850.209 | 2619.301 | 2776.337 |

## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)

The five-call row excludes `js_loop_closure_leaf`, which stays in JavaScript. It reports the median of 32 block geometric means. The six-case result includes the loop.

| Workload | Turbo TJIT | Turbo TVM | Turbo PORTABLE | QuickJS-NG |
| --- | ---: | ---: | ---: | ---: |
| 0a. leaf_floor (non-closure) | 23.5 | 25.7 | 28.9 | 27.9 |
| 0b. closure_leaf (captured k) | 38.1 | 39.8 | 29.3 | 28.6 |
| 0c. js_loop_closure_leaf (JS->JS) | 23.9 | 27.9 | 44.2 | 54.1 |
| 1. reactive_thunk (2x C+concat) | 221.7 | 221.0 | 210.8 | 319.2 |
| 2. prop_getter_thunk (get+C) | 301.4 | 326.9 | 305.2 | 377.8 |
| 3. mount_component (5x fclosure) | 345.9 | 670.2 | 618.5 | 1115.1 |
| **Five C → JS cases (ns)** | 116.03 | 137.91 | 127.79 | 160.96 |
| **All-6 geomean (ns)** | 88.92 | 105.54 | 106.82 | 134.06 |
| **Reactive 1–3 geomean (ns)** | 284.82 | 364.47 | 341.42 | 512.30 |
| Peak RSS (MiB) | 3.9 | 1.7 | 1.4 | 1.2 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 73264e7c79249b8320227509a72844acbce55a701ee7c3745c1f7ba31ae752de |
| QuickJS-Turbo TVM (0.18.0-turbo.6) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 73264e7c79249b8320227509a72844acbce55a701ee7c3745c1f7ba31ae752de |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 2fadae7ae8fff8a4e662c12a44132ac3ee92b727bf977899126dd6cc04d0d2e5 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 1432105029f8d775099d434ad3da2835fbd77cd3907bab37c36163e889f25802 |
| QuickJS-Turbo TJIT (0.18.0-turbo.6) (`nsh_jscall`) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 1c675a385ad101e8525ed4e95bbbebdb37d7e03b84f39c6ae41875c40425d0ea |
| QuickJS-Turbo TVM (0.18.0-turbo.6) (`nsh_jscall`) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | 1c675a385ad101e8525ed4e95bbbebdb37d7e03b84f39c6ae41875c40425d0ea |
| QuickJS-Turbo PORTABLE (0.18.0-turbo.6) (`nsh_jscall`) | f74ea02a0301e764e0e3998b09ede3cf0a86de79 | fbc370e656ac7df3cd0152b3b8070553007aa2b3082c10e3f0103e7841aaca76 |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 3b2433139c53a1a75e25f9a054014172a861c64c7203e7485026b77bff602134 |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json)
