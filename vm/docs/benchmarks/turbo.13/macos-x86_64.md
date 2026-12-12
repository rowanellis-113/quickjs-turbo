# v0.17.0-turbo.13 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-12` · Engine commit: `d5c5e44fc4e493db6fc9f002ac9f3e1d48fc8a01` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 2,106.5 | 44.44 | 146.72 | 185.6 |
| Node v26.4.0 --jitless | 2,197.5 | 43.17 | 121.40 | 386.5 |
| Bellard QuickJS 2026-06-04 | 1,206.4 | 72.88 | 236.76 | 159.7 |
| QuickJS-NG 0.17.0 | 1,028.6 | 78.17 | 257.77 | 170.8 |
| QuickJS-Turbo (turbo.13 density) | 2,093.5 | 44.60 | 146.51 | 184.2 |
| QuickJS-Turbo (turbo.12) | 2,102.7 | 44.30 | 148.22 | 186.1 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 0.800 | 41.414 | 151.273 | 12.008 | 165.53 |
| Node v26.4.0 --jitless | 1.055 | 40.444 | 136.304 | 73.219 | 265.85 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.724 | 237.742 | 12.355 | 135.96 |
| QuickJS-NG 0.17.0 | 2.940 | 73.795 | 261.756 | 12.736 | 131.45 |
| QuickJS-Turbo (turbo.13 density) | 0.800 | 41.565 | 150.180 | 12.211 | 166.38 |
| QuickJS-Turbo (turbo.12) | 0.790 | 41.277 | 151.660 | 12.564 | 148.48 |

> **Same-session `v0.17.0-turbo.13` vs `v0.17.0-turbo.12`**: V8-v7 `+0.18%` (`2,106.5` vs `2,102.7`, `3/8` subtests; `95.9%` of Node `--jitless`, `2.05×` stock NG, `1.75×` Bellard), micro56 `+0.31%` (`44.44` vs `44.30 ns/op`, `24/56` cases), and JetStream-17 body time `-1.01%` (`146.72` vs `148.22 ms`, `11/17` vs `Turbo .12`, `17/17` vs stock NG `1.76×`, `17/17` vs Bellard `1.61×`) at `12.01 MiB` median JetStream peak RSS (`6.10×` lower than Node).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 2,014.8, 2,111.7, 2,108.5, 2,104.5 | 44.40–44.57 |
| Node v26.4.0 --jitless | 2,198.0, 2,197.0, 2,192.6, 2,199.4 | 43.11–43.32 |
| Bellard QuickJS 2026-06-04 | 1,203.3, 1,209.3, 1,215.5, 1,203.4 | 72.86–72.97 |
| QuickJS-NG 0.17.0 | 1,021.7, 1,037.0, 1,024.6, 1,032.6 | 78.05–78.66 |
| QuickJS-Turbo (turbo.13 density) | 2,073.9, 2,078.6, 2,108.3, 2,121.5 | 44.54–44.64 |
| QuickJS-Turbo (turbo.12) | 2,099.5, 2,105.0, 2,100.6, 2,104.7 | 44.27–44.45 |

## V8-v7 scores ↑

| Workload | Turbo .13 | Node --jitless | Bellard | NG | Density | Turbo .12 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1230.440 | 1224.402 | 809.017 | 743.224 | 1239.422 | 1216.001 |
| DeltaBlue | 1120.281 | 1339.135 | 757.138 | 690.350 | 1123.384 | 1123.542 |
| Crypto | 1677.868 | 1087.086 | 948.665 | 761.769 | 1663.285 | 1689.313 |
| RayTrace | 2743.996 | 3133.367 | 1516.344 | 1244.601 | 2763.827 | 2721.925 |
| EarleyBoyer | 2691.891 | 4961.702 | 1988.553 | 1768.265 | 2695.343 | 2699.403 |
| RegExp | 1816.050 | 2585.780 | 369.879 | 295.544 | 1843.405 | 1821.813 |
| Splay | 4227.042 | 5297.034 | 3380.941 | 2831.373 | 4262.268 | 4220.101 |
| NavierStokes | 2952.255 | 1427.369 | 2081.161 | 1757.586 | 2908.742 | 2954.251 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .13 | Node --jitless | Bellard | NG | Density | Turbo .12 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 8.640 | 11.660 | 19.485 | 19.375 | 8.640 | 8.640 |
| date_now | 65.550 | 78.190 | 77.800 | 87.925 | 68.400 | 65.600 |
| prop_read | 7.945 | 11.735 | 15.495 | 14.700 | 7.940 | 8.080 |
| prop_write | 7.590 | 9.595 | 19.745 | 21.165 | 7.590 | 7.590 |
| prop_create | 31.630 | 16.500 | 78.125 | 95.375 | 31.475 | 30.575 |
| prop_delete | 99.600 | 80.670 | 118.750 | 131.000 | 101.100 | 101.300 |
| array_read | 7.095 | 16.515 | 11.560 | 14.350 | 7.080 | 7.110 |
| array_write | 7.270 | 13.455 | 9.830 | 9.080 | 7.270 | 7.270 |
| array_prop_create | 16.925 | 24.475 | 18.820 | 19.355 | 16.895 | 16.595 |
| array_length_decr | 20.025 | 57.580 | 34.405 | 36.790 | 20.010 | 20.105 |
| array_hole_length_decr | 22.285 | 57.740 | 47.130 | 51.620 | 22.260 | 22.280 |
| array_push | 43.000 | 33.735 | 50.610 | 54.000 | 43.410 | 42.900 |
| array_pop | 58.200 | 61.165 | 94.500 | 108.400 | 57.520 | 59.000 |
| typed_array_read | 6.600 | 18.040 | 15.000 | 16.240 | 6.600 | 6.590 |
| typed_array_write | 8.050 | 15.080 | 13.490 | 15.100 | 8.050 | 8.050 |
| global_read | 7.260 | 9.020 | 10.725 | 14.000 | 7.250 | 7.235 |
| global_write | 7.150 | 7.125 | 11.550 | 16.250 | 7.160 | 7.155 |
| global_write_strict | 7.170 | 7.080 | 11.550 | 16.000 | 7.170 | 7.140 |
| local_destruct | 35.500 | 28.300 | 40.670 | 48.830 | 35.500 | 35.585 |
| global_destruct | 49.115 | 43.505 | 55.250 | 69.000 | 48.880 | 48.910 |
| global_destruct_strict | 49.130 | 43.495 | 55.250 | 69.065 | 48.880 | 48.890 |
| func_call | 17.675 | 28.995 | 35.050 | 36.125 | 17.600 | 17.750 |
| closure_var | 27.645 | 28.250 | 39.000 | 39.880 | 27.685 | 27.615 |
| int_arith | 13.400 | 19.005 | 19.275 | 19.850 | 13.400 | 13.400 |
| float_arith | 16.450 | 31.330 | 23.700 | 32.900 | 16.450 | 16.450 |
| map_set | 193.500 | 138.740 | 280.250 | 324.200 | 193.500 | 190.400 |
| map_delete | 257.500 | 145.780 | 289.250 | 323.000 | 257.500 | 252.000 |
| weak_map_set | 94.730 | 88.265 | 108.775 | 204.300 | 94.720 | 94.600 |
| weak_map_delete | 239.200 | 175.475 | 251.750 | 358.600 | 238.000 | 237.400 |
| array_for | 12.570 | 24.360 | 20.480 | 24.490 | 12.570 | 12.570 |
| array_for_in | 29.645 | 46.885 | 73.920 | 93.930 | 29.645 | 29.100 |
| array_for_of | 21.090 | 38.980 | 32.860 | 37.940 | 22.665 | 21.080 |
| math_min | 34.875 | 36.700 | 42.150 | 50.800 | 35.050 | 34.635 |
| object_null | 43.925 | 40.640 | 79.300 | 65.600 | 44.900 | 43.575 |
| regexp_ascii | 271.200 | 92.960 | 258.850 | 362.550 | 271.150 | 270.800 |
| regexp_utf16 | 268.450 | 95.355 | 265.600 | 377.900 | 268.400 | 265.950 |
| string_build1 | 38.910 | 21.265 | 40.700 | 129.700 | 38.740 | 41.750 |
| string_build2 | 64.000 | 21.075 | 116.050 | 132.350 | 64.200 | 65.400 |
| string_concat0 | 77.525 | 48.930 | 96.620 | 95.840 | 76.730 | 75.760 |
| string_concat1 | 91.475 | 56.705 | 127.625 | 127.350 | 100.375 | 91.140 |
| string_concat2 | 374.950 | 370.655 | 843.600 | 498.600 | 374.400 | 364.500 |
| string_concat3 | 2412.500 | 2168.685 | 6229.000 | 3057.500 | 2413.000 | 2330.000 |
| string_slice1 | 57.480 | 36.940 | 72.430 | 92.430 | 56.960 | 56.180 |
| string_slice2 | 168.600 | 39.370 | 171.375 | 200.700 | 168.525 | 166.325 |
| string_slice3 | 62.640 | 38.270 | 2592.000 | 83.980 | 63.200 | 62.420 |
| int_to_string | 33.500 | 19.475 | 48.435 | 60.170 | 33.670 | 33.500 |
| int_toString | 52.000 | 33.690 | 70.670 | 83.670 | 52.000 | 51.170 |
| float_to_string | 84.150 | 82.850 | 371.915 | 378.585 | 84.000 | 85.315 |
| float_toString | 103.330 | 86.385 | 396.000 | 401.000 | 103.585 | 103.000 |
| float_toFixed | 172.000 | 206.335 | 172.330 | 184.065 | 171.915 | 173.915 |
| float_toPrecision | 190.670 | 156.615 | 195.330 | 210.335 | 190.670 | 191.330 |
| float_toExponential | 194.670 | 152.795 | 195.665 | 211.330 | 194.335 | 194.670 |
| string_to_int | 51.000 | 25.075 | 127.050 | 128.550 | 50.950 | 49.830 |
| string_to_float | 61.600 | 75.980 | 185.800 | 183.000 | 61.610 | 59.900 |
| bigint64_arith | 47.725 | 50.100 | 51.000 | 79.900 | 47.725 | 48.600 |
| bigint256_arith | 70.600 | 98.740 | 126.200 | 157.500 | 70.700 | 70.000 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .13 | Node --jitless | Bellard | NG | Density | Turbo .12 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 43.073 | 29.880 | 64.174 | 70.866 | 43.248 | 44.908 |
| Babylon | 70.640 | 47.734 | 92.320 | 98.694 | 71.093 | 72.096 |
| FlightPlanner | 39.883 | 25.148 | 62.300 | 73.586 | 39.781 | 39.973 |
| acorn-wtb | 1820.326 | 1257.263 | 2916.915 | 3084.176 | 1822.564 | 1824.595 |
| async-fs | 114.968 | 82.884 | 339.297 | 259.465 | 115.161 | 115.029 |
| bigint-noble-ed25519 | 171.824 | 242.537 | 216.430 | 277.791 | 171.088 | 170.296 |
| cdjs | 291.796 | 252.188 | 502.373 | 546.174 | 290.401 | 290.641 |
| crypto | 71.448 | 111.761 | 127.548 | 158.727 | 71.501 | 71.094 |
| delta-blue | 118.877 | 98.523 | 174.387 | 191.174 | 117.900 | 116.927 |
| js-tokens | 105.715 | 118.456 | 162.138 | 194.579 | 104.333 | 103.482 |
| json-parse-inspector | 52.633 | 37.100 | 102.434 | 92.596 | 53.539 | 53.747 |
| json-stringify-inspector | 28.539 | 18.580 | 113.719 | 160.762 | 28.609 | 28.125 |
| lazy-collections | 77.226 | 99.502 | 79.731 | 83.405 | 77.032 | 78.573 |
| pdfjs | 189.696 | 138.070 | 363.061 | 366.196 | 187.926 | 203.508 |
| prettier-wtb | 809.712 | 430.466 | 824.868 | 879.727 | 799.125 | 819.947 |
| richards | 142.500 | 143.073 | 219.339 | 237.935 | 141.764 | 144.390 |
| typescript-octane | 2331.876 | 1553.255 | 2641.674 | 2788.540 | 2342.041 | 2430.281 |

## C→JS Root Call Microbenchmark (`nsh_jscall`, ns/call ↓)

Six alternating forward/reverse blocks of [`vm/tools/common/bench/nsh_root_jscall_microbench.c`](../../../tools/common/bench/nsh_root_jscall_microbench.c) under Darwin `THREAD_AFFINITY_POLICY` tag 1 (median of 6 blocks):

| Workload | Turbo .13 (`MACOS_X86_64`) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | Turbo .12 | Stock NG 0.17 | Turbo vs `NO_SL` | Turbo vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0a. `leaf_floor` (C→JS root, non-closure) | **21.8** | 21.8 | 29.2 | 28.5 | 23.0 | 28.2 | +0.0% | 1.29× |
| 0b. `closure_leaf` (C→JS root, captured `k`) | **36.8** | 36.4 | 29.9 | 29.1 | 54.8 | 28.8 | +1.1% | 0.78× |
| 0c. `js_loop_closure_leaf` (JS→JS loop, after 0b) | **26.9** | 27.1 | 44.1 | 43.0 | 26.8 | 54.2 | -0.6% | 2.01× |
| 1. `reactive_thunk` (C→JS root, 2× C + concat) | **206.7** | 260.5 | 204.4 | 197.0 | 245.5 | 321.6 | -20.7% | 1.56× |
| 2. `prop_getter_thunk` (C→JS root, getter + C) | **303.2** | 351.4 | 297.1 | 296.5 | 347.1 | 381.0 | -13.7% | 1.26× |
| 3. `mount_component` (C→JS root, 5× `fclosure`) | **641.3** | 768.9 | 644.8 | 629.8 | 770.0 | 1128.8 | -16.6% | 1.76× |
| **Geomean (all 6)** | **97.7** | 107.1 | 107.1 | 104.6 | 114.2 | 135.1 | -8.8% | **1.38×** |
| **Reactive 1–3 geomean** | **342.5** | 412.9 | 340.1 | 332.6 | 403.4 | 517.2 | -17.0% | **1.51×** |

Raw `nsh_jscall` runs & hashes: [nsh-jscall-macos-x86_64.json](nsh-jscall-macos-x86_64.json)

## Methods

- Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` (`x86_64`), bare metal idle host, every measured child process tagged with Darwin `THREAD_AFFINITY_POLICY` tag 1 (`affinity_cpu = "darwin-thread-affinity-tag-1"`).
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass (102/102 cross-engine fingerprints) followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- `nsh_jscall`: six alternating forward/reverse blocks of `nsh_root_jscall_microbench.c` linked against each peer's `-O3 -DNDEBUG` static `libqjs.a`, comparing default `MACOS_X86_64`, `QJS_DISABLE_STRAIGHTLINE_FILTER=1`, `QJS_DISABLE_MIN_CALL_FRAME=1`, `PORTABLE`, `v0.17.0-turbo.12`, and Stock QuickJS-NG `0.17.0`.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v26.4.0` ran with `--jitless`.

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.13) | d5c5e44fc4e493db6fc9f002ac9f3e1d48fc8a01 | 8d90f5fd07ea466d0e55fd8c164deff6cad48f95d12f268bbc4fe299eecc15c8 |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.17.0 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | d738fc7f2f185bb712f76dff88f590a7786ae668d404bebe52bfe49ddb20cfc0 |
| QuickJS-Turbo (turbo.13 density) | d5c5e44fc4e493db6fc9f002ac9f3e1d48fc8a01 | 8d90f5fd07ea466d0e55fd8c164deff6cad48f95d12f268bbc4fe299eecc15c8 |
| QuickJS-Turbo (turbo.12) | a32861a71375f2dfd7e009936366c55dc5c4cbfa | 5d7fe5618ff64e88009a2c8a3b58936d2d3fa1731ddb82a4d2c07697b6eea9fe |
| QuickJS-Turbo (turbo.13) (`nsh_jscall`) | d5c5e44fc4e493db6fc9f002ac9f3e1d48fc8a01 | a64be7153b5afd0e005d04eaae3259506eed0261a13140db11d5514363fcc3c4 |
| QuickJS-Turbo (turbo.13 portable) (`nsh_jscall`) | d5c5e44fc4e493db6fc9f002ac9f3e1d48fc8a01 | 686066f45be19ad7698634018a714cd03c4ce51a19e0b287749a34f7cde1307e |
| QuickJS-Turbo (turbo.12) (`nsh_jscall`) | a32861a71375f2dfd7e009936366c55dc5c4cbfa | afb8824b4eb00e9085dba2216cc41f8cee116cfb7b9c42b82f8753f5c742bcd8 |
| QuickJS-NG 0.17.0 (`nsh_jscall`) | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | 17da980415edce11ca2d9afb7e9a35be76210e8cc699358ac703ca9b632a5616 |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json) · [nsh_jscall raw measurements](nsh-jscall-macos-x86_64.json)
