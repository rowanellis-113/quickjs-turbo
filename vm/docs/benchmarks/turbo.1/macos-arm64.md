# v0.18.0-turbo.1 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Date: `2026-12-14` · Engine commit: `f2187e9983ddd54af2dc87557533eb72540c2ad0` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 3,479.1 | 21.38 | 78.38 | 163.4 |
| Node v20.10.0 --jitless | 3,176.4 | 30.32 | 79.29 | 323.1 |
| Bellard QuickJS 2026-06-04 | 2,087.1 | 37.25 | 119.30 | 152.4 |
| QuickJS-NG 0.18.0 | 1,839.2 | 38.10 | 130.06 | 161.0 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 3,467.9 | 21.40 | 78.66 | 163.2 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 0.360 | 19.903 | 80.103 | 10.266 | 136.22 |
| Node v20.10.0 --jitless | 0.660 | 28.353 | 84.560 | 73.555 | 255.90 |
| Bellard QuickJS 2026-06-04 | 1.620 | 35.257 | 120.179 | 9.914 | 139.92 |
| QuickJS-NG 0.18.0 | 1.560 | 36.026 | 130.905 | 10.312 | 129.81 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 0.360 | 19.921 | 80.156 | 9.922 | 158.64 |

> **vs `v0.17.0-turbo.13` (`4f390cbd`) & `v0.18.0-turbo.1` alignment**: On the same Apple M1 host under identical `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core locking, `v0.18.0-turbo.1` (`f2187e99`, pinned to official QuickJS-NG `0.18.0` @ `d7215b0ad3` with zero VM/ASM changes plus PRs #32/#33/#35) records **V8-v7 `3,479.1`** (+0.32% vs `turbo.13`, **109.5%** of Node `--jitless` [5/8]), **micro56 `21.38 ns/op`** (**1.42×** Node, **1.78×** Stock NG `0.18.0`), and **JetStream-17 `78.38 ms`** (-0.10% vs `turbo.13`, **101.15%** of Node `--jitless` `79.29 ms` [8/17 wins, **1.06×** faster cold] at **10.27 MiB** median RSS — **7.2× lower** than Node's `73.55 MiB`; **16/17** vs Bellard, **16/17** vs Stock NG).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 3,539.6, 3,477.6, 3,476.7, 3,480.6 | 21.37–21.40 |
| Node v20.10.0 --jitless | 3,194.3, 3,179.6, 3,116.2, 3,173.2 | 30.29–30.45 |
| Bellard QuickJS 2026-06-04 | 2,086.8, 2,087.3, 2,087.6, 2,083.1 | 36.99–37.42 |
| QuickJS-NG 0.18.0 | 1,853.9, 1,831.1, 1,840.3, 1,838.0 | 38.08–38.42 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 3,496.2, 3,459.4, 3,468.2, 3,467.6 | 21.39–21.43 |

## V8-v7 scores ↑

| Workload | Turbo 0.18-t.1 | Node --jitless | Bellard | NG 0.18.0 | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 1895.890 | 1505.046 | 1309.596 | 1212.830 | 1867.565 |
| DeltaBlue | 2210.512 | 1461.050 | 1330.049 | 1176.086 | 2200.793 |
| Crypto | 1993.950 | 1549.170 | 1581.473 | 1462.792 | 1993.492 |
| RayTrace | 5483.179 | 4977.012 | 3063.644 | 2516.383 | 5453.218 |
| EarleyBoyer | 4815.862 | 7458.192 | 3893.896 | 3309.432 | 4797.074 |
| RegExp | 3660.948 | 4912.527 | 535.256 | 448.385 | 3656.092 |
| Splay | 7412.959 | 7730.010 | 6659.016 | 5850.343 | 7448.304 |
| NavierStokes | 3596.930 | 2166.322 | 3061.270 | 2884.068 | 3583.257 |

## micro56 latency (ns/op) ↓

| Workload | Turbo 0.18-t.1 | Node --jitless | Bellard | NG 0.18.0 | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.300 | 8.030 | 9.780 | 9.600 | 3.330 |
| date_now | 27.200 | 42.875 | 34.200 | 46.100 | 27.300 |
| prop_read | 4.610 | 8.720 | 7.830 | 7.680 | 4.610 |
| prop_write | 2.655 | 7.040 | 5.655 | 5.715 | 2.655 |
| prop_create | 16.450 | 11.785 | 37.130 | 43.940 | 16.400 |
| prop_delete | 53.300 | 56.625 | 59.170 | 65.100 | 53.400 |
| array_read | 3.420 | 11.045 | 6.195 | 5.850 | 3.420 |
| array_write | 3.390 | 9.355 | 4.390 | 4.550 | 3.390 |
| array_prop_create | 9.000 | 17.490 | 12.400 | 11.250 | 8.900 |
| array_length_decr | 8.020 | 38.755 | 13.250 | 14.120 | 8.020 |
| array_hole_length_decr | 12.595 | 38.610 | 21.080 | 21.890 | 12.620 |
| array_push | 20.390 | 26.915 | 31.400 | 33.100 | 20.100 |
| array_pop | 27.800 | 49.520 | 49.600 | 53.400 | 27.600 |
| typed_array_read | 3.590 | 11.535 | 7.620 | 8.390 | 3.590 |
| typed_array_write | 3.560 | 9.245 | 7.200 | 8.275 | 3.560 |
| global_read | 3.240 | 6.740 | 6.730 | 6.710 | 3.215 |
| global_write | 2.940 | 6.410 | 5.150 | 6.530 | 2.940 |
| global_write_strict | 2.940 | 6.450 | 5.150 | 6.520 | 2.940 |
| local_destruct | 15.750 | 20.290 | 23.750 | 22.950 | 15.740 |
| global_destruct | 20.000 | 32.255 | 32.770 | 34.380 | 20.000 |
| global_destruct_strict | 19.970 | 32.270 | 32.735 | 34.380 | 20.000 |
| func_call | 9.700 | 25.770 | 19.375 | 17.190 | 9.680 |
| closure_var | 10.265 | 21.245 | 20.300 | 20.125 | 10.250 |
| int_arith | 6.100 | 14.420 | 10.500 | 10.540 | 5.900 |
| float_arith | 9.085 | 21.775 | 12.100 | 13.700 | 9.080 |
| map_set | 115.100 | 91.285 | 147.000 | 167.000 | 114.925 |
| map_delete | 150.600 | 91.290 | 155.450 | 166.000 | 151.100 |
| weak_map_set | 61.880 | 57.860 | 55.400 | 111.425 | 61.660 |
| weak_map_delete | 136.750 | 120.620 | 135.000 | 199.000 | 136.500 |
| array_for | 6.410 | 17.060 | 9.760 | 10.100 | 6.480 |
| array_for_in | 16.300 | 32.270 | 38.900 | 45.290 | 16.120 |
| array_for_of | 7.730 | 32.400 | 17.255 | 19.235 | 7.850 |
| math_min | 12.750 | 25.350 | 29.000 | 37.900 | 14.050 |
| object_null | 21.275 | 32.135 | 41.960 | 39.800 | 21.400 |
| regexp_ascii | 122.800 | 52.990 | 143.350 | 175.175 | 123.000 |
| regexp_utf16 | 122.400 | 54.445 | 146.550 | 188.125 | 122.400 |
| string_build1 | 18.385 | 15.080 | 23.700 | 59.780 | 18.385 |
| string_build2 | 32.375 | 15.205 | 53.230 | 59.170 | 32.350 |
| string_concat0 | 34.725 | 37.510 | 48.350 | 52.190 | 34.710 |
| string_concat1 | 50.960 | 43.895 | 58.660 | 62.080 | 51.200 |
| string_concat2 | 189.975 | 225.655 | 423.000 | 267.100 | 190.525 |
| string_concat3 | 1415.000 | 1370.815 | 3297.500 | 1835.500 | 1413.500 |
| string_slice1 | 32.120 | 26.655 | 37.190 | 44.380 | 31.950 |
| string_slice2 | 87.700 | 27.795 | 91.020 | 92.090 | 87.550 |
| string_slice3 | 37.195 | 27.065 | 1956.500 | 44.460 | 37.525 |
| int_to_string | 19.470 | 12.120 | 23.870 | 28.130 | 19.470 |
| int_toString | 31.070 | 20.940 | 34.170 | 38.500 | 31.070 |
| float_to_string | 56.900 | 66.805 | 164.330 | 169.330 | 55.915 |
| float_toString | 63.830 | 74.235 | 172.665 | 177.830 | 63.830 |
| float_toFixed | 72.265 | 127.050 | 79.770 | 84.130 | 72.270 |
| float_toPrecision | 74.250 | 114.690 | 89.035 | 94.565 | 74.130 |
| float_toExponential | 72.350 | 117.385 | 92.235 | 97.635 | 72.900 |
| string_to_int | 26.025 | 16.695 | 67.125 | 66.200 | 26.050 |
| string_to_float | 31.965 | 50.480 | 99.900 | 94.800 | 32.000 |
| bigint64_arith | 11.700 | 29.900 | 25.800 | 39.900 | 11.700 |
| bigint256_arith | 35.700 | 56.050 | 65.200 | 80.400 | 35.700 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo 0.18-t.1 | Node --jitless | Bellard | NG 0.18.0 | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 24.562 | 19.651 | 30.413 | 33.686 | 24.591 |
| Babylon | 32.403 | 29.527 | 42.540 | 45.668 | 32.506 |
| FlightPlanner | 16.021 | 12.008 | 25.957 | 30.527 | 16.177 |
| acorn-wtb | 915.311 | 780.240 | 1561.012 | 1631.484 | 918.032 |
| async-fs | 58.725 | 55.704 | 176.758 | 133.214 | 58.536 |
| bigint-noble-ed25519 | 93.182 | 127.035 | 115.871 | 174.347 | 93.692 |
| cdjs | 178.938 | 180.305 | 252.233 | 283.463 | 178.685 |
| crypto | 60.849 | 78.885 | 77.094 | 82.805 | 61.089 |
| delta-blue | 59.913 | 90.907 | 99.679 | 111.554 | 60.090 |
| js-tokens | 54.559 | 59.890 | 81.109 | 96.942 | 54.614 |
| json-parse-inspector | 24.620 | 21.685 | 49.703 | 43.677 | 25.107 |
| json-stringify-inspector | 13.595 | 15.332 | 51.734 | 68.126 | 13.670 |
| lazy-collections | 45.843 | 80.228 | 43.402 | 43.948 | 45.287 |
| pdfjs | 107.449 | 88.743 | 163.024 | 182.374 | 107.346 |
| prettier-wtb | 382.940 | 248.990 | 388.264 | 419.285 | 383.311 |
| richards | 92.998 | 117.339 | 135.434 | 144.629 | 94.004 |
| typescript-octane | 1192.902 | 939.184 | 1244.586 | 1334.880 | 1204.771 |

## C→JS Root Call Microbenchmark (`nsh_jscall`, ns/call ↓)

Six alternating forward/reverse blocks of [`vm/tools/common/bench/nsh_root_jscall_microbench.c`](../../../tools/common/bench/nsh_root_jscall_microbench.c) under identical `caffeinate -ims` + `taskpolicy -a -t 0 -l 0` P-core locking (median of 6 blocks):

| Workload | Turbo 0.18-t.1 (`MACOS_ARM64`) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | Stock NG 0.18.0 | Turbo vs `NO_SL` | Turbo vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0a. `leaf_floor` (C→JS root, non-closure) | **14.3** | 14.3 | 14.3 | 13.7 | 13.7 | +0.0% | 0.96× |
| 0b. `closure_leaf` (C→JS root, captured `k`) | **21.5** | 21.5 | 14.7 | 14.0 | 14.5 | +0.0% | 0.67× |
| 0c. `js_loop_closure_leaf` (JS→JS loop, after 0b) | **15.8** | 15.9 | 21.6 | 21.4 | 27.1 | -0.6% | 1.72× |
| 1. `reactive_thunk` (C→JS root, 2× C + concat) | **107.2** | 182.4 | 106.5 | 104.2 | 152.6 | -41.3% | 1.42× |
| 2. `prop_getter_thunk` (C→JS root, getter + C) | **155.1** | 242.3 | 152.8 | 149.1 | 184.6 | -36.0% | 1.19× |
| 3. `mount_component` (C→JS root, 5× `fclosure`) | **306.6** | 431.6 | 306.0 | 298.4 | 533.3 | -29.0% | 1.74× |
| **Geomean (all 6)** | **54.03** | 67.42 | 53.14 | 51.68 | 65.70 | -19.9% | **1.22×** |

Dedicated `nsh_jscall` summary & raw JSON: [nsh-jscall-macos-arm64.md](nsh-jscall-macos-arm64.md) · [nsh-jscall-macos-arm64.json](nsh-jscall-macos-arm64.json)

## Methods

- Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` (`macOS-26.5.2-arm64-arm-64bit`), bare metal under `caffeinate -ims`, every measured child process locked to Apple Silicon Performance cores (`perflevel0`) via `taskpolicy -a -t 0 -l 0`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- `nsh_jscall`: six alternating forward/reverse blocks of `nsh_root_jscall_microbench.c` linked against each peer's `-O3 -DNDEBUG` static `libqjs.a`, comparing default `MACOS_ARM64`, `QJS_DISABLE_STRAIGHTLINE_FILTER=1`, `QJS_DISABLE_MIN_CALL_FRAME=1`, `PORTABLE`, and Stock QuickJS-NG `0.18.0`.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v20.10.0` ran with `--jitless`.

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | f2187e9983ddd54af2dc87557533eb72540c2ad0 | ce65168edb3e0675988e512b4c5fbdf7c693522a624b1ca7713da2bade0fd658 |
| Node v20.10.0 --jitless | v20.10.0 | affdf29e452a127d8c7a511a4fc74c6ae835f60332cb4466d027693d9b201a33 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 (-O3 -DNDEBUG) | aa40ab3bfec4a4c3184fea79901942700b1e4927f2543446c4da8f0722d5f01b |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | f671a2bc6e77468803b170fb30c8bee1a26f076f3b062a4d6c8d1adfb3908066 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | f2187e9983ddd54af2dc87557533eb72540c2ad0 | ce65168edb3e0675988e512b4c5fbdf7c693522a624b1ca7713da2bade0fd658 |

[Raw runs, inputs and validation fingerprints](macos-arm64.json) · [nsh_jscall report](nsh-jscall-macos-arm64.md)
