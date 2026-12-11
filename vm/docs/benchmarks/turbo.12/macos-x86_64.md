# v0.17.0-turbo.12 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-11` · Engine commit: `fac9250c14874cd33670b9d9c681eac4f0efcf5f` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,093.3 | 44.28 | 148.54 | 188.8 |
| Node v26.4.0 --jitless | 2,198.3 | 43.13 | 121.76 | 393.7 |
| Bellard QuickJS 2026-06-04 | 1,198.4 | 72.89 | 235.54 | 170.9 |
| QuickJS-NG 0.17.0 | 1,026.7 | 78.03 | 260.13 | 168.7 |
| QuickJS-Turbo (turbo.12 density) | 2,104.3 | 44.29 | 149.35 | 184.5 |
| QuickJS-Turbo (turbo.11) | 2,082.8 | 44.57 | 149.68 | 184.8 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 0.790 | 41.261 | 154.221 | 10.719 | 150.31 |
| Node v26.4.0 --jitless | 1.050 | 40.407 | 135.950 | 73.242 | 264.05 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.733 | 240.362 | 11.391 | 145.55 |
| QuickJS-NG 0.17.0 | 2.930 | 73.662 | 263.358 | 11.570 | 139.71 |
| QuickJS-Turbo (turbo.12 density) | 0.790 | 41.266 | 153.725 | 12.127 | 139.01 |
| QuickJS-Turbo (turbo.11) | 0.820 | 41.555 | 157.111 | 11.854 | 158.36 |

> **Same-session `v0.17.0-turbo.12` vs `v0.17.0-turbo.11`**: V8-v7 `+0.51%` (`2,093.3` vs `2,082.8`, `6/8` subtests; `95.2%` of Node `--jitless`, `2.04×` stock NG, `1.75×` Bellard), micro56 `-0.65%` (`44.28` vs `44.57 ns/op`, `29/56` cases), and JetStream-17 body time `-0.76%` (`148.54` vs `149.68 ms`, `10/17` vs `Turbo .11`, `17/17` vs stock NG `1.75×`, `17/17` vs Bellard `1.59×`) at `10.72 MiB` median JetStream peak RSS (`6.83×` lower than Node).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,047.3, 2,095.2, 2,104.1, 2,091.4 | 44.25–44.32 |
| Node v26.4.0 --jitless | 2,194.1, 2,197.8, 2,198.9, 2,204.6 | 43.08–43.25 |
| Bellard QuickJS 2026-06-04 | 1,187.5, 1,209.3, 1,158.5, 1,215.5 | 72.87–72.97 |
| QuickJS-NG 0.17.0 | 1,025.3, 1,028.1, 1,023.8, 1,029.0 | 77.97–78.24 |
| QuickJS-Turbo (turbo.12 density) | 2,105.7, 2,099.8, 2,103.2, 2,105.5 | 44.25–44.34 |
| QuickJS-Turbo (turbo.11) | 2,091.9, 2,085.2, 2,077.8, 2,080.4 | 44.53–44.64 |

## V8-v7 scores ↑

| Workload | Turbo .12 | Node --jitless | Bellard | NG | Density | Turbo .11 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1207.289 | 1219.122 | 805.364 | 733.678 | 1207.968 | 1204.573 |
| DeltaBlue | 1121.121 | 1343.447 | 750.138 | 690.422 | 1122.558 | 1125.969 |
| Crypto | 1691.458 | 1085.378 | 944.787 | 763.256 | 1688.771 | 1639.921 |
| RayTrace | 2707.128 | 3146.551 | 1520.611 | 1241.310 | 2713.912 | 2695.637 |
| EarleyBoyer | 2696.650 | 4992.913 | 1991.302 | 1766.361 | 2697.790 | 2712.181 |
| RegExp | 1829.754 | 2588.764 | 370.292 | 293.572 | 1830.895 | 1816.667 |
| Splay | 4246.916 | 5289.847 | 3362.256 | 2770.122 | 4256.367 | 4180.977 |
| NavierStokes | 2897.151 | 1424.637 | 2071.766 | 1755.872 | 2943.912 | 2888.466 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .12 | Node --jitless | Bellard | NG | Density | Turbo .11 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 8.640 | 11.795 | 19.495 | 19.375 | 8.640 | 8.640 |
| date_now | 67.400 | 78.865 | 77.875 | 87.590 | 67.900 | 64.000 |
| prop_read | 8.080 | 11.800 | 15.460 | 14.725 | 8.080 | 8.490 |
| prop_write | 7.590 | 9.610 | 19.700 | 21.155 | 7.590 | 7.590 |
| prop_create | 30.630 | 16.550 | 78.625 | 95.500 | 30.415 | 31.380 |
| prop_delete | 100.700 | 80.315 | 118.500 | 131.500 | 101.000 | 100.600 |
| array_read | 7.075 | 16.515 | 11.560 | 14.350 | 7.080 | 7.525 |
| array_write | 7.270 | 13.455 | 9.830 | 9.065 | 7.275 | 7.240 |
| array_prop_create | 16.575 | 24.580 | 18.995 | 19.345 | 16.600 | 16.310 |
| array_length_decr | 20.110 | 56.950 | 34.380 | 36.800 | 20.170 | 19.760 |
| array_hole_length_decr | 22.280 | 57.075 | 47.290 | 51.620 | 22.295 | 21.500 |
| array_push | 42.870 | 33.750 | 49.000 | 53.860 | 42.790 | 42.950 |
| array_pop | 58.900 | 61.105 | 94.900 | 109.000 | 57.400 | 58.200 |
| typed_array_read | 6.560 | 18.025 | 14.970 | 16.240 | 6.570 | 7.300 |
| typed_array_write | 8.050 | 15.085 | 13.500 | 15.100 | 8.050 | 7.490 |
| global_read | 7.225 | 8.995 | 10.760 | 14.025 | 7.240 | 7.725 |
| global_write | 7.160 | 7.130 | 11.550 | 16.365 | 7.150 | 7.010 |
| global_write_strict | 7.150 | 7.115 | 11.550 | 16.195 | 7.150 | 6.990 |
| local_destruct | 35.500 | 28.315 | 40.670 | 48.915 | 35.670 | 35.415 |
| global_destruct | 48.715 | 43.790 | 55.250 | 69.400 | 48.905 | 47.630 |
| global_destruct_strict | 48.630 | 43.770 | 55.380 | 69.470 | 49.190 | 47.660 |
| func_call | 17.700 | 28.975 | 35.750 | 36.130 | 17.800 | 18.225 |
| closure_var | 27.785 | 28.375 | 39.000 | 39.880 | 27.670 | 26.390 |
| int_arith | 13.400 | 19.010 | 19.270 | 19.850 | 13.400 | 13.155 |
| float_arith | 16.450 | 31.375 | 23.700 | 32.900 | 16.450 | 17.125 |
| map_set | 189.750 | 136.885 | 279.900 | 323.800 | 189.700 | 189.450 |
| map_delete | 251.500 | 144.345 | 290.000 | 322.900 | 251.000 | 257.000 |
| weak_map_set | 93.860 | 87.650 | 108.225 | 202.850 | 93.650 | 94.040 |
| weak_map_delete | 236.000 | 175.305 | 252.000 | 358.000 | 236.000 | 233.500 |
| array_for | 12.570 | 24.365 | 20.480 | 24.505 | 12.570 | 13.760 |
| array_for_in | 29.155 | 46.945 | 73.920 | 93.930 | 29.100 | 29.565 |
| array_for_of | 21.035 | 38.935 | 32.840 | 37.920 | 21.055 | 21.045 |
| math_min | 34.755 | 36.690 | 42.400 | 50.400 | 35.075 | 34.700 |
| object_null | 43.900 | 40.510 | 79.000 | 65.925 | 44.200 | 43.000 |
| regexp_ascii | 271.200 | 92.915 | 259.050 | 361.250 | 270.500 | 269.700 |
| regexp_utf16 | 265.550 | 95.175 | 265.900 | 376.100 | 265.600 | 267.700 |
| string_build1 | 41.990 | 21.185 | 40.600 | 129.825 | 41.980 | 41.120 |
| string_build2 | 65.400 | 20.975 | 115.825 | 131.825 | 65.400 | 64.000 |
| string_concat0 | 75.190 | 49.370 | 96.925 | 94.860 | 76.490 | 75.060 |
| string_concat1 | 91.165 | 56.655 | 125.825 | 126.750 | 90.615 | 90.400 |
| string_concat2 | 364.750 | 370.440 | 844.700 | 490.700 | 364.900 | 382.750 |
| string_concat3 | 2312.500 | 2154.140 | 6255.000 | 3054.500 | 2299.000 | 2490.500 |
| string_slice1 | 56.260 | 36.945 | 72.960 | 91.950 | 56.280 | 57.600 |
| string_slice2 | 165.875 | 39.365 | 168.925 | 194.425 | 165.950 | 169.475 |
| string_slice3 | 61.060 | 38.395 | 2574.500 | 81.150 | 61.550 | 62.810 |
| int_to_string | 33.500 | 19.465 | 48.565 | 60.065 | 33.415 | 33.330 |
| int_toString | 51.670 | 33.775 | 71.000 | 83.000 | 51.085 | 52.330 |
| float_to_string | 85.000 | 80.315 | 372.000 | 378.665 | 85.150 | 85.000 |
| float_toString | 104.000 | 86.455 | 396.000 | 400.830 | 103.335 | 106.165 |
| float_toFixed | 173.915 | 204.260 | 171.915 | 184.000 | 173.915 | 173.250 |
| float_toPrecision | 191.330 | 156.665 | 196.000 | 210.670 | 191.330 | 192.000 |
| float_toExponential | 194.670 | 152.360 | 196.000 | 211.330 | 195.330 | 195.330 |
| string_to_int | 49.890 | 25.000 | 127.000 | 128.500 | 49.800 | 52.690 |
| string_to_float | 59.920 | 76.410 | 185.800 | 183.400 | 59.785 | 60.600 |
| bigint64_arith | 48.500 | 50.040 | 51.000 | 79.800 | 48.400 | 47.800 |
| bigint256_arith | 70.000 | 99.200 | 127.750 | 157.250 | 70.000 | 72.400 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .12 | Node --jitless | Bellard | NG | Density | Turbo .11 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 45.723 | 29.892 | 62.463 | 70.228 | 45.305 | 50.100 |
| Babylon | 72.395 | 48.497 | 93.979 | 100.051 | 72.079 | 72.883 |
| FlightPlanner | 40.638 | 24.457 | 61.496 | 73.321 | 40.725 | 40.951 |
| acorn-wtb | 1840.200 | 1252.716 | 2930.189 | 3135.577 | 1833.224 | 1832.616 |
| async-fs | 116.126 | 83.346 | 342.585 | 258.258 | 116.055 | 115.124 |
| bigint-noble-ed25519 | 171.537 | 245.533 | 217.269 | 280.986 | 184.841 | 172.559 |
| cdjs | 301.015 | 251.446 | 496.099 | 585.068 | 310.136 | 297.175 |
| crypto | 72.270 | 112.656 | 128.368 | 161.441 | 71.851 | 73.769 |
| delta-blue | 117.785 | 100.220 | 177.280 | 194.070 | 117.548 | 116.829 |
| js-tokens | 104.452 | 121.145 | 168.614 | 195.590 | 105.599 | 105.811 |
| json-parse-inspector | 52.152 | 37.158 | 101.720 | 92.158 | 51.508 | 53.525 |
| json-stringify-inspector | 27.896 | 18.118 | 113.977 | 161.080 | 27.719 | 28.565 |
| lazy-collections | 79.345 | 99.554 | 80.636 | 85.411 | 79.105 | 76.693 |
| pdfjs | 187.254 | 136.903 | 308.113 | 359.547 | 186.029 | 185.166 |
| prettier-wtb | 823.080 | 436.678 | 836.858 | 889.235 | 831.990 | 821.279 |
| richards | 145.141 | 143.262 | 220.373 | 239.232 | 146.394 | 147.077 |
| typescript-octane | 2449.477 | 1584.143 | 2654.327 | 2804.793 | 2471.941 | 2454.911 |

## Methods

- Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` (`macOS-13.7.8-x86_64-i386-64bit`), bare metal under `caffeinate -ims`, every measured child process pinned via Darwin `THREAD_AFFINITY_POLICY` (tag 1) using `vm/tools/x86/macos/bench_macos.py`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass (`102/102` runs) followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v26.4.0` ran with `--jitless`.

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.12) | fac9250c14874cd33670b9d9c681eac4f0efcf5f | 5d7fe5618ff64e88009a2c8a3b58936d2d3fa1731ddb82a4d2c07697b6eea9fe |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.17.0 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | d738fc7f2f185bb712f76dff88f590a7786ae668d404bebe52bfe49ddb20cfc0 |
| QuickJS-Turbo (turbo.12 density) | fac9250c14874cd33670b9d9c681eac4f0efcf5f | 5d7fe5618ff64e88009a2c8a3b58936d2d3fa1731ddb82a4d2c07697b6eea9fe |
| QuickJS-Turbo (turbo.11) | 0d86ced6a4bf30bf6a12f3453cc0b1b4ae5d258c | 70dc37817ca1c8567a1c20d13d138918a8b24391b5f8a400cac101a6e23d307e |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json)
