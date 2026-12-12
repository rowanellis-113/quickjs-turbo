# v0.17.0-turbo.13 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Date: `2026-12-12` · Engine commit: `4f390cbd94a483e6e1a9761aa7a7ddbe05625980` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 3,468.0 | 21.40 | 78.46 | 163.3 |
| Node v20.10.0 --jitless | 3,173.1 | 30.31 | 79.23 | 323.1 |
| Bellard QuickJS 2026-06-04 | 2,086.2 | 37.11 | 119.56 | 152.4 |
| QuickJS-NG 0.17.0 | 1,841.3 | 38.12 | 130.34 | 160.8 |
| QuickJS-Turbo (turbo.13 density) | 3,456.2 | 21.42 | 78.67 | 163.2 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 0.360 | 19.916 | 80.099 | 10.195 | 136.36 |
| Node v20.10.0 --jitless | 0.660 | 28.339 | 84.607 | 73.484 | 252.78 |
| Bellard QuickJS 2026-06-04 | 1.620 | 35.130 | 120.253 | 9.914 | 139.92 |
| QuickJS-NG 0.17.0 | 1.585 | 36.051 | 131.177 | 10.438 | 129.70 |
| QuickJS-Turbo (turbo.13 density) | 0.365 | 19.940 | 80.398 | 9.984 | 158.44 |

> **vs `v0.17.0-turbo.12` (`fac9250c`) & `turbo.13` highlights (PRs #25–#29)**: On the same Apple M1 host under identical `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core locking, `v0.17.0-turbo.13` (`4f390cbd`) lifts **V8-v7 +0.39%** (`3,454.5 → 3,468.0`, including `RegExp` **+1.63%** from PR #25, **109.3%** of Node `--jitless`), holds **micro56** at **`21.40 ns/op`** (**1.42×** Node), and cuts **JetStream-17 -1.22%** (`79.43 → 78.46 ms`, **14/17** workloads faster including `typescript-octane` **-5.26%** overtaking Bellard for **16/17** wins, and **100.99%** of Node `--jitless` `79.23 ms` [8/17 wins, **1.06×** faster cold] at **10.20 MiB** median RSS — **7.2× lower** than Node's `73.48 MiB`).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 3,468.8, 3,470.3, 3,466.2, 3,467.2 | 21.38–21.42 |
| Node v20.10.0 --jitless | 3,172.5, 3,182.7, 3,173.6, 3,172.7 | 30.28–30.33 |
| Bellard QuickJS 2026-06-04 | 2,087.8, 2,084.6, 2,082.6, 2,088.0 | 37.06–37.43 |
| QuickJS-NG 0.17.0 | 1,840.6, 1,842.7, 1,842.1, 1,839.2 | 38.12–38.19 |
| QuickJS-Turbo (turbo.13 density) | 3,455.7, 3,461.8, 3,456.6, 3,455.6 | 21.41–21.48 |

## V8-v7 scores ↑

| Workload | Turbo .13 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 1897.392 | 1495.937 | 1314.007 | 1204.447 | 1866.187 |
| DeltaBlue | 2213.734 | 1466.154 | 1329.066 | 1178.984 | 2197.209 |
| Crypto | 1993.833 | 1541.962 | 1582.074 | 1460.924 | 1991.193 |
| RayTrace | 5458.360 | 4975.514 | 3049.958 | 2465.217 | 5438.559 |
| EarleyBoyer | 4776.788 | 7462.736 | 3888.464 | 3300.543 | 4782.691 |
| RegExp | 3623.369 | 4905.507 | 535.885 | 462.439 | 3616.374 |
| Splay | 7364.881 | 7759.172 | 6685.190 | 5838.418 | 7411.990 |
| NavierStokes | 3589.861 | 2153.894 | 3058.759 | 2889.734 | 3581.927 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .13 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.300 | 8.070 | 9.780 | 9.600 | 3.300 |
| date_now | 27.200 | 42.190 | 34.350 | 46.100 | 27.300 |
| prop_read | 4.610 | 8.810 | 7.880 | 7.720 | 4.610 |
| prop_write | 2.655 | 7.080 | 5.745 | 5.720 | 2.660 |
| prop_create | 16.500 | 11.770 | 37.225 | 44.050 | 16.450 |
| prop_delete | 53.300 | 55.935 | 59.360 | 65.050 | 53.200 |
| array_read | 3.420 | 10.845 | 6.200 | 5.900 | 3.420 |
| array_write | 3.390 | 9.395 | 4.390 | 4.520 | 3.390 |
| array_prop_create | 9.015 | 17.470 | 12.400 | 11.200 | 8.890 |
| array_length_decr | 8.020 | 38.765 | 13.250 | 14.140 | 8.020 |
| array_hole_length_decr | 12.610 | 38.695 | 21.060 | 21.905 | 12.610 |
| array_push | 20.700 | 27.070 | 31.280 | 33.280 | 20.100 |
| array_pop | 27.800 | 49.365 | 49.600 | 53.200 | 27.570 |
| typed_array_read | 3.590 | 11.555 | 7.640 | 8.440 | 3.590 |
| typed_array_write | 3.560 | 9.195 | 7.720 | 8.400 | 3.560 |
| global_read | 3.250 | 6.710 | 6.720 | 6.720 | 3.230 |
| global_write | 2.940 | 6.410 | 5.150 | 6.530 | 2.940 |
| global_write_strict | 2.940 | 6.380 | 5.150 | 6.525 | 2.940 |
| local_destruct | 15.750 | 20.520 | 23.670 | 22.960 | 15.750 |
| global_destruct | 20.060 | 32.275 | 32.750 | 34.440 | 20.050 |
| global_destruct_strict | 20.060 | 32.165 | 32.750 | 34.430 | 20.050 |
| func_call | 9.660 | 25.915 | 19.335 | 17.150 | 9.650 |
| closure_var | 10.280 | 21.310 | 20.640 | 20.265 | 10.250 |
| int_arith | 6.100 | 14.455 | 10.500 | 10.540 | 5.900 |
| float_arith | 9.100 | 21.565 | 12.100 | 13.780 | 9.060 |
| map_set | 114.500 | 91.800 | 147.500 | 166.925 | 114.750 |
| map_delete | 151.500 | 91.265 | 155.500 | 165.500 | 152.000 |
| weak_map_set | 62.120 | 58.080 | 55.010 | 111.750 | 61.720 |
| weak_map_delete | 137.000 | 121.130 | 135.000 | 198.450 | 136.500 |
| array_for | 6.380 | 17.265 | 9.590 | 10.005 | 6.450 |
| array_for_in | 16.355 | 32.455 | 38.965 | 45.340 | 16.670 |
| array_for_of | 7.680 | 32.345 | 17.250 | 19.240 | 7.910 |
| math_min | 12.750 | 25.530 | 29.165 | 37.865 | 14.050 |
| object_null | 21.300 | 32.215 | 41.900 | 39.700 | 21.300 |
| regexp_ascii | 122.400 | 53.150 | 150.975 | 174.725 | 122.700 |
| regexp_utf16 | 122.100 | 54.300 | 146.600 | 187.700 | 122.100 |
| string_build1 | 18.355 | 15.185 | 23.700 | 59.570 | 18.395 |
| string_build2 | 32.300 | 15.130 | 53.200 | 59.290 | 32.300 |
| string_concat0 | 34.875 | 37.415 | 48.360 | 52.060 | 34.880 |
| string_concat1 | 51.140 | 43.720 | 58.710 | 62.220 | 51.180 |
| string_concat2 | 189.950 | 225.050 | 422.800 | 266.900 | 190.000 |
| string_concat3 | 1415.000 | 1371.115 | 3297.500 | 1835.000 | 1415.250 |
| string_slice1 | 32.170 | 26.620 | 36.945 | 44.640 | 32.300 |
| string_slice2 | 90.020 | 27.750 | 91.590 | 91.930 | 89.940 |
| string_slice3 | 37.355 | 26.960 | 1385.000 | 44.380 | 37.510 |
| int_to_string | 19.635 | 12.120 | 23.870 | 28.130 | 19.600 |
| int_toString | 30.870 | 20.695 | 34.000 | 38.500 | 30.870 |
| float_to_string | 56.935 | 66.785 | 164.670 | 169.250 | 56.150 |
| float_toString | 63.170 | 74.295 | 172.170 | 177.085 | 63.170 |
| float_toFixed | 71.000 | 127.045 | 79.715 | 84.185 | 71.000 |
| float_toPrecision | 74.315 | 114.355 | 89.035 | 94.800 | 74.085 |
| float_toExponential | 73.250 | 116.785 | 92.165 | 97.635 | 73.735 |
| string_to_int | 25.700 | 16.615 | 67.000 | 66.185 | 25.700 |
| string_to_float | 31.980 | 50.510 | 99.875 | 94.800 | 31.980 |
| bigint64_arith | 11.700 | 29.870 | 25.800 | 39.800 | 11.700 |
| bigint256_arith | 35.700 | 55.985 | 65.300 | 80.600 | 35.800 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .13 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 24.762 | 19.648 | 30.102 | 33.713 | 24.603 |
| Babylon | 32.565 | 29.482 | 42.947 | 45.946 | 32.535 |
| FlightPlanner | 16.075 | 11.882 | 26.200 | 30.488 | 16.050 |
| acorn-wtb | 916.697 | 778.407 | 1563.297 | 1635.031 | 922.547 |
| async-fs | 58.514 | 56.216 | 177.825 | 133.588 | 58.378 |
| bigint-noble-ed25519 | 94.407 | 127.065 | 115.748 | 174.024 | 93.922 |
| cdjs | 178.908 | 179.835 | 252.228 | 285.701 | 178.713 |
| crypto | 60.841 | 78.612 | 77.254 | 83.049 | 60.919 |
| delta-blue | 59.696 | 90.353 | 98.799 | 111.362 | 60.397 |
| js-tokens | 54.388 | 60.009 | 81.470 | 97.283 | 54.428 |
| json-parse-inspector | 24.541 | 21.635 | 49.788 | 43.855 | 25.090 |
| json-stringify-inspector | 13.730 | 15.392 | 52.103 | 67.969 | 13.633 |
| lazy-collections | 44.963 | 79.843 | 43.512 | 43.781 | 44.815 |
| pdfjs | 107.104 | 89.308 | 162.883 | 182.724 | 108.087 |
| prettier-wtb | 384.683 | 249.010 | 388.092 | 419.602 | 384.185 |
| richards | 93.538 | 117.301 | 135.657 | 145.749 | 94.440 |
| typescript-octane | 1194.754 | 939.670 | 1260.025 | 1343.678 | 1211.160 |

## C→JS Root Call Microbenchmark (`nsh_jscall`, ns/call ↓)

Six alternating forward/reverse blocks of [`vm/tools/common/bench/nsh_root_jscall_microbench.c`](../../../tools/common/bench/nsh_root_jscall_microbench.c) under identical `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core locking (median of 6 blocks):

| Workload | Turbo .13 (`MACOS_ARM64`) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | Stock NG 0.17 | Turbo vs `NO_SL` | Turbo vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0a. `leaf_floor` (C→JS root, non-closure) | **14.4** | 14.3 | 14.4 | 13.9 | 13.7 | +0.7% | 0.95× |
| 0b. `closure_leaf` (C→JS root, captured `k`) | **21.6** | 21.6 | 14.7 | 14.1 | 14.5 | -0.2% | 0.67× |
| 0c. `js_loop_closure_leaf` (JS→JS loop, after 0b) | **15.6** | 15.8 | 21.2 | 21.0 | 26.9 | -0.9% | 1.72× |
| 1. `reactive_thunk` (C→JS root, 2× C + concat) | **108.0** | 182.9 | 107.7 | 104.0 | 151.6 | -41.0% | 1.40× |
| 2. `prop_getter_thunk` (C→JS root, getter + C) | **156.1** | 242.8 | 154.4 | 148.5 | 184.3 | -35.7% | 1.18× |
| 3. `mount_component` (C→JS root, 5× `fclosure`) | **307.4** | 431.6 | 307.6 | 299.2 | 532.1 | -28.8% | 1.73× |
| **Geomean (all 6)** | **54.1** | 67.4 | 53.3 | 51.7 | 65.6 | -19.7% | **1.21×** |

Raw `nsh_jscall` runs & hashes: [nsh-jscall-macos-arm64.json](nsh-jscall-macos-arm64.json)

## Methods

- Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` (`macOS-26.5.2-arm64-arm-64bit`), bare metal under `caffeinate -ims`, every measured child process locked to Apple Silicon Performance cores (`perflevel0`) via `taskpolicy -a -t 0 -l 0`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- `nsh_jscall`: six alternating forward/reverse blocks of `nsh_root_jscall_microbench.c` linked against each peer's `-O3 -DNDEBUG` static `libqjs.a`, comparing default `MACOS_ARM64`, `QJS_DISABLE_STRAIGHTLINE_FILTER=1`, `QJS_DISABLE_MIN_CALL_FRAME=1`, `PORTABLE`, and Stock QuickJS-NG `0.17.0`.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v20.10.0` ran with `--jitless`.

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 4f390cbd94a483e6e1a9761aa7a7ddbe05625980 | 4c945e4452493f3c3721c7d853399b249242f5cbe8c44236579bb3aa2a620e17 |
| Node v20.10.0 --jitless | v20.10.0 | affdf29e452a127d8c7a511a4fc74c6ae835f60332cb4466d027693d9b201a33 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 (-O3 -DNDEBUG) | aa40ab3bfec4a4c3184fea79901942700b1e4927f2543446c4da8f0722d5f01b |
| QuickJS-NG 0.17.0 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | 7f70d20494542b7a2c97ca1553e04091732419a9bc33e2220e1aa78799f5044d |
| QuickJS-Turbo (turbo.13 density) | 4f390cbd94a483e6e1a9761aa7a7ddbe05625980 | 4c945e4452493f3c3721c7d853399b249242f5cbe8c44236579bb3aa2a620e17 |

[Raw runs, inputs and validation fingerprints](macos-arm64.json) · [nsh_jscall raw measurements](nsh-jscall-macos-arm64.json)
