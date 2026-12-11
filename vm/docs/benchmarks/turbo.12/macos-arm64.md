# v0.17.0-turbo.12 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Date: `2026-12-11` · Engine commit: `fac9250c14874cd33670b9d9c681eac4f0efcf5f` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 3,454.5 | 21.38 | 79.43 | 163.3 |
| Node v20.10.0 --jitless | 3,169.2 | 30.41 | 79.47 | 319.0 |
| Bellard QuickJS 2026-06-04 | 2,072.8 | 36.76 | 119.68 | 152.4 |
| QuickJS-NG 0.17.0 | 1,853.3 | 38.11 | 131.35 | 161.0 |
| QuickJS-Turbo (turbo.12 density) | 3,457.7 | 21.42 | 79.63 | 163.2 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 0.360 | 19.899 | 81.637 | 10.234 | 137.20 |
| Node v20.10.0 --jitless | 0.660 | 28.435 | 84.743 | 73.422 | 256.04 |
| Bellard QuickJS 2026-06-04 | 1.620 | 34.803 | 120.592 | 9.922 | 140.02 |
| QuickJS-NG 0.17.0 | 1.560 | 36.036 | 131.905 | 10.328 | 129.92 |
| QuickJS-Turbo (turbo.12 density) | 0.360 | 19.935 | 81.863 | 9.883 | 156.26 |

> **vs `v0.17.0-turbo.11` (`dd01b293`) & PR #21 ARM64 alignment highlights**: On the same Apple M1 host under identical `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core locking, `v0.17.0-turbo.12` (`fac9250c`, including PR #21 ARM64 per-runtime prototype `length` getter cache and plain-object `OP_get_array_el2`, plus PR #23 CDP hardening) lifts **V8-v7 +1.45%** (`3,405.2 → 3,454.5`, 8/8 subtests improved, **109.0%** of Node `--jitless`), trims **micro56** to **`21.38 ns/op`** (**1.42×** Node), and cuts **JetStream-17 −1.48%** (`80.63 → 79.43 ms`, 15/17 workloads faster including `typescript-octane` **−8.72%**, edging out Node `--jitless` `79.47 ms` at **10.23 MiB** median RSS — **7.2× lower** than Node's `73.42 MiB`).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 3,505.3, 3,452.7, 3,456.3, 3,450.4 | 21.29–21.41 |
| Node v20.10.0 --jitless | 3,187.9, 3,171.0, 3,167.4, 3,161.3 | 30.35–30.46 |
| Bellard QuickJS 2026-06-04 | 2,094.6, 2,071.9, 2,073.8, 2,069.4 | 36.69–36.81 |
| QuickJS-NG 0.17.0 | 1,860.7, 1,854.3, 1,852.2, 1,847.7 | 38.02–38.15 |
| QuickJS-Turbo (turbo.12 density) | 3,499.5, 3,459.1, 3,456.3, 3,450.3 | 21.40–21.47 |

## V8-v7 scores ↑

| Workload | Turbo .12 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 1878.250 | 1499.489 | 1302.108 | 1211.557 | 1885.325 |
| DeltaBlue | 2201.054 | 1458.566 | 1313.015 | 1197.374 | 2198.741 |
| Crypto | 1990.533 | 1539.845 | 1574.531 | 1459.742 | 1986.820 |
| RayTrace | 5420.868 | 4974.344 | 2971.944 | 2475.110 | 5420.890 |
| EarleyBoyer | 4789.256 | 7465.713 | 3873.682 | 3342.064 | 4805.249 |
| RegExp | 3565.357 | 4913.833 | 537.230 | 467.211 | 3566.031 |
| Splay | 7419.300 | 7705.549 | 6743.453 | 5882.680 | 7447.406 |
| NavierStokes | 3598.728 | 2157.349 | 3063.437 | 2873.858 | 3595.457 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .12 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.275 | 8.185 | 9.780 | 9.580 | 3.255 |
| date_now | 27.200 | 45.445 | 33.675 | 43.200 | 27.300 |
| prop_read | 4.930 | 8.640 | 7.820 | 7.750 | 4.930 |
| prop_write | 2.650 | 7.130 | 5.630 | 5.710 | 2.650 |
| prop_create | 16.350 | 11.840 | 36.690 | 43.500 | 16.350 |
| prop_delete | 53.400 | 56.015 | 59.300 | 65.100 | 53.300 |
| array_read | 3.420 | 10.755 | 6.200 | 5.850 | 3.420 |
| array_write | 3.360 | 9.445 | 4.380 | 4.555 | 3.365 |
| array_prop_create | 8.835 | 17.480 | 12.400 | 11.150 | 8.990 |
| array_length_decr | 8.000 | 38.790 | 13.250 | 14.150 | 8.030 |
| array_hole_length_decr | 12.345 | 38.990 | 21.085 | 21.990 | 12.485 |
| array_push | 20.700 | 26.860 | 31.700 | 33.240 | 20.080 |
| array_pop | 27.600 | 49.515 | 49.800 | 53.700 | 27.500 |
| typed_array_read | 3.590 | 11.575 | 7.640 | 8.470 | 3.590 |
| typed_array_write | 3.525 | 9.160 | 7.875 | 8.305 | 3.560 |
| global_read | 3.210 | 6.690 | 6.730 | 6.705 | 3.230 |
| global_write | 2.940 | 6.430 | 5.150 | 6.510 | 2.940 |
| global_write_strict | 2.940 | 6.550 | 5.150 | 6.510 | 2.940 |
| local_destruct | 15.790 | 20.395 | 20.170 | 22.920 | 15.810 |
| global_destruct | 20.130 | 32.450 | 27.500 | 34.440 | 20.130 |
| global_destruct_strict | 20.155 | 32.515 | 27.470 | 34.380 | 20.180 |
| func_call | 9.675 | 25.820 | 19.250 | 17.200 | 9.700 |
| closure_var | 10.250 | 21.360 | 19.990 | 19.850 | 10.250 |
| int_arith | 5.900 | 14.470 | 10.500 | 10.500 | 5.940 |
| float_arith | 9.060 | 21.380 | 12.100 | 13.650 | 9.070 |
| map_set | 115.000 | 91.050 | 146.750 | 167.350 | 115.025 |
| map_delete | 152.500 | 90.915 | 155.000 | 165.500 | 152.500 |
| weak_map_set | 61.560 | 57.795 | 54.660 | 111.600 | 61.670 |
| weak_map_delete | 136.000 | 120.125 | 134.500 | 198.500 | 137.000 |
| array_for | 6.390 | 17.290 | 9.580 | 9.890 | 6.390 |
| array_for_in | 16.220 | 32.310 | 38.980 | 45.400 | 16.100 |
| array_for_of | 7.720 | 33.165 | 17.265 | 19.260 | 7.910 |
| math_min | 12.750 | 25.420 | 29.100 | 40.800 | 13.400 |
| object_null | 21.200 | 32.620 | 41.900 | 41.000 | 21.500 |
| regexp_ascii | 122.525 | 53.480 | 147.850 | 175.700 | 122.950 |
| regexp_utf16 | 122.050 | 54.455 | 146.650 | 188.625 | 122.325 |
| string_build1 | 18.350 | 15.075 | 23.800 | 59.750 | 18.460 |
| string_build2 | 32.300 | 15.170 | 53.660 | 59.390 | 32.350 |
| string_concat0 | 35.385 | 37.390 | 48.550 | 52.440 | 35.400 |
| string_concat1 | 51.650 | 43.645 | 58.840 | 62.200 | 51.000 |
| string_concat2 | 190.400 | 225.280 | 424.400 | 267.000 | 188.675 |
| string_concat3 | 1395.000 | 1373.330 | 3330.500 | 1829.750 | 1398.000 |
| string_slice1 | 31.850 | 27.225 | 37.090 | 44.580 | 32.545 |
| string_slice2 | 87.810 | 28.165 | 100.450 | 92.010 | 87.900 |
| string_slice3 | 37.920 | 27.525 | 1307.750 | 44.730 | 37.265 |
| int_to_string | 19.930 | 12.120 | 23.815 | 28.130 | 19.900 |
| int_toString | 30.870 | 20.840 | 34.065 | 38.670 | 30.870 |
| float_to_string | 57.300 | 67.005 | 164.915 | 168.715 | 57.115 |
| float_toString | 63.330 | 74.495 | 172.500 | 176.985 | 63.330 |
| float_toFixed | 72.365 | 126.955 | 79.935 | 83.850 | 72.415 |
| float_toPrecision | 73.615 | 115.040 | 89.200 | 94.635 | 73.200 |
| float_toExponential | 71.985 | 117.385 | 92.070 | 97.565 | 72.085 |
| string_to_int | 26.050 | 16.630 | 67.000 | 66.400 | 26.025 |
| string_to_float | 32.000 | 50.040 | 100.000 | 93.500 | 32.000 |
| bigint64_arith | 11.700 | 29.835 | 25.800 | 39.900 | 11.700 |
| bigint256_arith | 35.685 | 56.055 | 65.400 | 80.400 | 35.700 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .12 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 25.241 | 19.615 | 30.044 | 34.028 | 25.585 |
| Babylon | 32.897 | 29.745 | 42.373 | 47.691 | 33.457 |
| FlightPlanner | 16.223 | 11.921 | 26.368 | 30.718 | 16.233 |
| acorn-wtb | 924.946 | 779.566 | 1569.677 | 1641.224 | 927.905 |
| async-fs | 59.854 | 55.979 | 175.480 | 133.008 | 60.814 |
| bigint-noble-ed25519 | 93.134 | 127.449 | 116.511 | 174.082 | 93.894 |
| cdjs | 180.596 | 180.443 | 253.792 | 280.354 | 180.889 |
| crypto | 61.253 | 78.563 | 77.350 | 83.219 | 61.295 |
| delta-blue | 60.697 | 90.819 | 99.957 | 111.789 | 60.498 |
| js-tokens | 54.604 | 60.288 | 81.712 | 98.413 | 54.525 |
| json-parse-inspector | 25.183 | 21.716 | 49.893 | 43.953 | 24.955 |
| json-stringify-inspector | 13.585 | 15.509 | 51.872 | 71.518 | 13.672 |
| lazy-collections | 45.714 | 80.712 | 44.558 | 43.891 | 45.554 |
| pdfjs | 108.344 | 88.893 | 163.550 | 182.800 | 108.478 |
| prettier-wtb | 381.501 | 249.564 | 390.539 | 423.170 | 385.592 |
| richards | 96.073 | 117.844 | 134.001 | 146.965 | 94.775 |
| typescript-octane | 1261.030 | 942.291 | 1243.051 | 1352.310 | 1253.379 |

## Methods

- Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` (`macOS-26.5.2-arm64-arm-64bit`), bare metal under `caffeinate -ims`, every measured child process locked to Apple Silicon Performance cores (`perflevel0`) via `taskpolicy -a -t 0 -l 0`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v20.10.0` ran with `--jitless`.

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.12) | fac9250c14874cd33670b9d9c681eac4f0efcf5f | b418277b276b719cea9c8f8e08a4d3c9a1fbe7f49365c9613bc84a1d62a822d1 |
| Node v20.10.0 --jitless | v20.10.0 | affdf29e452a127d8c7a511a4fc74c6ae835f60332cb4466d027693d9b201a33 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 (-O3 -DNDEBUG) | aa40ab3bfec4a4c3184fea79901942700b1e4927f2543446c4da8f0722d5f01b |
| QuickJS-NG 0.17.0 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | 7f70d20494542b7a2c97ca1553e04091732419a9bc33e2220e1aa78799f5044d |
| QuickJS-Turbo (turbo.12 density) | fac9250c14874cd33670b9d9c681eac4f0efcf5f | b418277b276b719cea9c8f8e08a4d3c9a1fbe7f49365c9613bc84a1d62a822d1 |

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
