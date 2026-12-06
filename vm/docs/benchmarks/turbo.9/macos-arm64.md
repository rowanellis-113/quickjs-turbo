# v0.17.0-turbo.9 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Date: `2026-12-06` · Engine commit: `e7b6746d`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.9) | 3,402.0 | 21.55 | 80.28 | 178.9 |
| Node v20.10.0 --jitless | 3,172.5 | 30.30 | 79.62 | 320.7 |
| Bellard QuickJS 2026-06-04 | 2,083.3 | 37.04 | 119.72 | 152.4 |
| QuickJS-NG 0.17.0 | 1,834.6 | 38.25 | 131.20 | 160.9 |
| QuickJS-Turbo (turbo.9 density) | 3,403.8 | 21.55 | 80.10 | 178.8 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.9) | 0.360 | 20.060 | 80.457 | 11.297 | 222.77 |
| Node v20.10.0 --jitless | 0.660 | 28.337 | 85.193 | 73.648 | 255.65 |
| Bellard QuickJS 2026-06-04 | 1.620 | 35.064 | 120.506 | 9.898 | 126.73 |
| QuickJS-NG 0.17.0 | 1.560 | 36.159 | 132.057 | 10.305 | 130.13 |
| QuickJS-Turbo (turbo.9 density) | 0.370 | 20.071 | 80.337 | 11.242 | 215.16 |

> **Note on `typescript-octane` peak RSS (`222.8 MiB` Turbo vs `130.1 MiB` Stock NG)**:
> Same-host ablation shows this peak is **not** specific to `MACOS_ARM64` (portable C mode on macOS hits `212.8 MiB`, within ~10 MiB). It comes from the shared non-Windows low-yield full-GC backoff in [`vm/src/common/memory/hybrid-gc.inc`](../../../src/common/memory/hybrid-gc.inc) (`#ifndef _WIN32`: `malloc_gc_threshold = 2.0 * after` and `hybrid_gc_full_malloc = 1.5 * after` for heaps ≥ 8 MiB, yielding `full_cap = 2.625 * after`). Because `typescript-octane` grows an ~85–95 MiB cyclic AST per iteration and drops it between iterations, minor partial-cycle collections cannot reclaim old-generation cycles until the heap reaches ~220 MiB. Disabling partial-cycle GC (`QJS_DISABLE_PARTIAL_CYCLE=1`) immediately drops `typescript-octane` peak RSS to `147.0 MiB` (Darwin physical `peak memory footprint` `125.2 MiB` vs Stock `118.3 MiB`, while keeping warm execution time within ~1%).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.9) | 3,439.0, 3,390.3, 3,402.6, 3,401.4 | 21.54–21.57 |
| Node v20.10.0 --jitless | 3,169.5, 3,175.5, 3,161.0, 3,190.3 | 30.28–30.36 |
| Bellard QuickJS 2026-06-04 | 2,089.5, 2,075.7, 2,084.4, 2,082.1 | 36.87–37.17 |
| QuickJS-NG 0.17.0 | 1,852.0, 1,836.3, 1,829.9, 1,833.0 | 38.23–38.27 |
| QuickJS-Turbo (turbo.9 density) | 3,442.5, 3,397.3, 3,403.9, 3,403.7 | 21.54–21.58 |

## V8-v7 scores ↑

| Workload | Turbo .9 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 1846.702 | 1501.560 | 1315.142 | 1203.229 | 1848.970 |
| DeltaBlue | 2185.784 | 1461.190 | 1321.423 | 1171.859 | 2189.733 |
| Crypto | 1985.650 | 1544.984 | 1576.398 | 1465.848 | 1986.569 |
| RayTrace | 5164.944 | 4978.192 | 3032.875 | 2462.867 | 5134.897 |
| EarleyBoyer | 4748.898 | 7455.254 | 3862.679 | 3257.190 | 4757.966 |
| RegExp | 3395.950 | 4898.668 | 534.836 | 464.458 | 3422.212 |
| Splay | 7451.081 | 7654.867 | 6711.304 | 5844.700 | 7471.539 |
| NavierStokes | 3595.418 | 2170.658 | 3059.824 | 2871.304 | 3600.967 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .9 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.300 | 8.150 | 9.780 | 9.580 | 3.300 |
| date_now | 27.200 | 40.585 | 34.200 | 42.800 | 27.200 |
| prop_read | 4.930 | 8.715 | 7.815 | 7.750 | 4.930 |
| prop_write | 2.650 | 7.120 | 5.680 | 5.730 | 2.650 |
| prop_create | 16.200 | 11.825 | 36.880 | 43.690 | 16.200 |
| prop_delete | 52.800 | 56.435 | 59.450 | 64.800 | 52.800 |
| array_read | 3.420 | 10.805 | 6.185 | 5.980 | 3.420 |
| array_write | 3.390 | 9.330 | 4.340 | 4.560 | 3.390 |
| array_prop_create | 9.080 | 17.450 | 12.400 | 11.170 | 9.120 |
| array_length_decr | 8.030 | 38.390 | 13.260 | 14.140 | 8.030 |
| array_hole_length_decr | 12.350 | 38.380 | 21.090 | 21.910 | 12.360 |
| array_push | 20.450 | 26.645 | 31.600 | 33.940 | 20.000 |
| array_pop | 27.850 | 49.270 | 49.600 | 53.200 | 27.400 |
| typed_array_read | 3.590 | 11.610 | 7.610 | 8.520 | 3.590 |
| typed_array_write | 3.560 | 9.230 | 8.040 | 8.360 | 3.560 |
| global_read | 3.210 | 6.915 | 6.720 | 6.690 | 3.210 |
| global_write | 2.940 | 6.390 | 5.150 | 6.510 | 2.940 |
| global_write_strict | 2.940 | 6.420 | 5.150 | 6.530 | 2.940 |
| local_destruct | 15.685 | 20.280 | 20.170 | 23.000 | 15.700 |
| global_destruct | 20.030 | 32.305 | 27.380 | 34.530 | 19.960 |
| global_destruct_strict | 20.040 | 32.270 | 27.380 | 34.500 | 19.940 |
| func_call | 9.650 | 25.680 | 19.350 | 17.250 | 9.680 |
| closure_var | 10.300 | 21.595 | 20.090 | 19.890 | 10.250 |
| int_arith | 5.900 | 14.440 | 10.500 | 10.500 | 5.900 |
| float_arith | 9.060 | 22.030 | 12.100 | 13.650 | 9.100 |
| map_set | 116.600 | 91.085 | 147.000 | 167.200 | 116.350 |
| map_delete | 149.000 | 90.800 | 155.000 | 165.500 | 149.000 |
| weak_map_set | 61.920 | 57.635 | 54.870 | 112.575 | 61.770 |
| weak_map_delete | 149.250 | 120.155 | 134.650 | 199.100 | 148.250 |
| array_for | 6.400 | 17.225 | 9.800 | 10.175 | 6.450 |
| array_for_in | 16.560 | 32.490 | 39.050 | 45.600 | 16.540 |
| array_for_of | 7.800 | 32.955 | 17.260 | 19.260 | 7.785 |
| math_min | 12.750 | 25.525 | 29.000 | 43.000 | 14.040 |
| object_null | 21.200 | 32.210 | 42.000 | 41.000 | 21.200 |
| regexp_ascii | 121.200 | 53.435 | 151.225 | 175.325 | 121.200 |
| regexp_utf16 | 121.000 | 55.025 | 146.825 | 188.050 | 120.850 |
| string_build1 | 18.540 | 15.010 | 23.900 | 59.950 | 18.465 |
| string_build2 | 32.375 | 14.885 | 53.500 | 59.580 | 32.400 |
| string_concat0 | 35.085 | 37.525 | 48.600 | 52.310 | 35.075 |
| string_concat1 | 50.430 | 43.805 | 58.800 | 62.520 | 50.575 |
| string_concat2 | 189.550 | 225.610 | 424.800 | 267.200 | 189.350 |
| string_concat3 | 1449.750 | 1372.460 | 3301.000 | 1840.000 | 1422.000 |
| string_slice1 | 44.680 | 26.720 | 37.405 | 45.120 | 43.710 |
| string_slice2 | 90.190 | 27.840 | 90.900 | 91.870 | 89.990 |
| string_slice3 | 34.980 | 27.050 | 2023.000 | 44.850 | 34.975 |
| int_to_string | 20.800 | 12.130 | 23.800 | 28.130 | 20.800 |
| int_toString | 32.470 | 20.800 | 34.000 | 38.330 | 32.470 |
| float_to_string | 55.500 | 67.240 | 165.500 | 169.250 | 55.280 |
| float_toString | 62.500 | 74.230 | 172.585 | 177.920 | 62.500 |
| float_toFixed | 70.330 | 126.685 | 79.900 | 84.200 | 70.165 |
| float_toPrecision | 73.635 | 114.695 | 89.200 | 94.765 | 73.715 |
| float_toExponential | 72.335 | 117.405 | 92.270 | 97.865 | 72.430 |
| string_to_int | 26.400 | 16.490 | 67.000 | 66.400 | 26.400 |
| string_to_float | 32.000 | 50.145 | 100.000 | 94.800 | 32.050 |
| bigint64_arith | 11.700 | 29.900 | 25.800 | 39.900 | 11.700 |
| bigint256_arith | 35.800 | 56.225 | 65.400 | 80.400 | 35.800 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .9 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 26.740 | 19.673 | 30.194 | 34.016 | 26.209 |
| Babylon | 33.070 | 29.636 | 42.346 | 47.718 | 32.942 |
| FlightPlanner | 16.357 | 11.941 | 26.188 | 30.660 | 16.291 |
| acorn-wtb | 935.512 | 783.983 | 1572.990 | 1653.569 | 938.541 |
| async-fs | 60.277 | 55.931 | 177.134 | 134.749 | 60.576 |
| bigint-noble-ed25519 | 94.605 | 127.707 | 117.467 | 174.411 | 94.585 |
| cdjs | 179.474 | 181.618 | 252.635 | 282.689 | 181.097 |
| crypto | 61.151 | 79.148 | 77.350 | 83.859 | 61.442 |
| delta-blue | 60.577 | 90.956 | 99.183 | 111.363 | 60.961 |
| js-tokens | 55.873 | 60.530 | 80.896 | 97.617 | 56.116 |
| json-parse-inspector | 25.705 | 21.614 | 49.494 | 43.384 | 25.125 |
| json-stringify-inspector | 13.509 | 15.459 | 51.809 | 68.328 | 13.462 |
| lazy-collections | 45.678 | 80.644 | 44.577 | 43.892 | 45.734 |
| pdfjs | 110.434 | 88.999 | 163.803 | 184.206 | 110.249 |
| prettier-wtb | 403.331 | 251.451 | 392.238 | 422.484 | 403.437 |
| richards | 95.489 | 118.059 | 134.691 | 147.444 | 95.535 |
| typescript-octane | 1235.970 | 944.958 | 1253.730 | 1359.412 | 1216.584 |

## Methods

- Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` (`macOS-26.5.2-arm64-arm-64bit`), bare metal under `caffeinate -ims`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified microsecond clocks.
- JetStream-17: one full compatibility verification pass followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` (the 18th case in `jetstream10.json`) remains excluded from JetStream-17 by repository convention; measured separately, Turbo runs it in `127.8 ms` vs `91.2 ms` Node `--jitless` and `~97,200 ms` on stock NG / Bellard (`760×` faster).
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v20.10.0` ran with `--jitless`.

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
