# v0.17.0-turbo.10 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Date: `2026-12-06` · Engine commit: `098a4183` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.10) | 3,439.9 | 21.60 | 79.91 | 178.9 |
| Node v20.10.0 --jitless | 3,178.4 | 30.35 | 79.05 | 320.9 |
| Bellard QuickJS 2026-06-04 | 2,075.5 | 36.94 | 119.31 | 152.4 |
| QuickJS-NG 0.17.0 | 1,854.3 | 38.14 | 130.75 | 160.7 |
| QuickJS-Turbo (turbo.10 density) | 3,448.1 | 21.62 | 80.21 | 178.9 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.10) | 0.360 | 20.106 | 81.651 | 9.961 | 146.87 |
| Node v20.10.0 --jitless | 0.660 | 28.375 | 84.537 | 73.391 | 253.48 |
| Bellard QuickJS 2026-06-04 | 1.620 | 34.972 | 119.816 | 9.922 | 140.04 |
| QuickJS-NG 0.17.0 | 1.560 | 36.059 | 131.273 | 10.203 | 129.52 |
| QuickJS-Turbo (turbo.10 density) | 0.360 | 20.122 | 82.689 | 9.891 | 149.41 |

> **Memory highlights**: With the merged hybrid-GC backoff fix on `main` (`098a4183`), `typescript-octane` peak RSS is **`146.87 MiB`** (down from `222.77 MiB` during early bring-up, **106.6 MiB below Node `--jitless`** and within `6.8 MiB` of Bellard), and JetStream-17 median peak RSS is **`9.96 MiB`** (**7.4× lower than Node** and slightly below Stock NG's `10.20 MiB`).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.10) | 3,506.7, 3,448.7, 3,425.8, 3,431.1 | 21.59–21.62 |
| Node v20.10.0 --jitless | 3,174.0, 3,157.6, 3,191.2, 3,182.8 | 30.30–30.38 |
| Bellard QuickJS 2026-06-04 | 2,089.2, 2,075.4, 2,075.6, 2,070.9 | 36.66–37.10 |
| QuickJS-NG 0.17.0 | 1,869.4, 1,826.4, 1,855.7, 1,852.9 | 38.10–38.16 |
| QuickJS-Turbo (turbo.10 density) | 3,484.2, 3,446.0, 3,450.1, 3,444.8 | 21.61–21.65 |

## V8-v7 scores ↑

| Workload | Turbo .9 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 1885.143 | 1502.799 | 1307.345 | 1212.059 | 1887.526 |
| DeltaBlue | 2191.024 | 1445.501 | 1316.462 | 1192.624 | 2196.222 |
| Crypto | 2003.232 | 1546.567 | 1570.548 | 1462.945 | 2002.766 |
| RayTrace | 5463.327 | 4988.074 | 2976.469 | 2490.195 | 5429.070 |
| EarleyBoyer | 4793.411 | 7449.759 | 3873.941 | 3347.790 | 4806.265 |
| RegExp | 3393.949 | 4918.050 | 535.720 | 465.398 | 3439.091 |
| Splay | 7500.612 | 7754.774 | 6764.465 | 5903.274 | 7511.793 |
| NavierStokes | 3573.362 | 2196.902 | 3062.585 | 2888.482 | 3579.481 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .9 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.300 | 8.090 | 9.780 | 9.590 | 3.310 |
| date_now | 27.300 | 42.315 | 34.180 | 42.800 | 27.300 |
| prop_read | 5.000 | 8.620 | 7.915 | 7.780 | 5.000 |
| prop_write | 2.660 | 7.030 | 5.685 | 5.740 | 2.660 |
| prop_create | 16.300 | 11.905 | 36.690 | 43.750 | 16.250 |
| prop_delete | 53.600 | 56.030 | 59.090 | 65.000 | 53.400 |
| array_read | 3.420 | 10.855 | 6.195 | 5.940 | 3.420 |
| array_write | 3.390 | 9.440 | 4.380 | 4.600 | 3.390 |
| array_prop_create | 8.940 | 17.500 | 12.400 | 11.165 | 8.930 |
| array_length_decr | 8.020 | 38.955 | 13.220 | 14.190 | 8.020 |
| array_hole_length_decr | 12.630 | 39.045 | 21.060 | 21.920 | 12.605 |
| array_push | 20.600 | 26.655 | 31.400 | 33.000 | 20.330 |
| array_pop | 27.900 | 49.145 | 49.800 | 53.600 | 27.890 |
| typed_array_read | 3.370 | 11.780 | 7.640 | 8.330 | 3.370 |
| typed_array_write | 3.560 | 9.225 | 7.130 | 8.400 | 3.560 |
| global_read | 3.210 | 6.735 | 6.725 | 6.735 | 3.205 |
| global_write | 3.010 | 6.390 | 5.150 | 6.530 | 3.010 |
| global_write_strict | 3.010 | 6.480 | 5.150 | 6.530 | 3.010 |
| local_destruct | 15.790 | 20.265 | 20.170 | 22.990 | 15.765 |
| global_destruct | 20.030 | 32.430 | 27.380 | 34.380 | 20.000 |
| global_destruct_strict | 20.050 | 32.390 | 27.380 | 34.380 | 19.990 |
| func_call | 9.675 | 26.150 | 19.250 | 17.150 | 9.660 |
| closure_var | 10.300 | 21.600 | 19.810 | 19.780 | 10.250 |
| int_arith | 6.080 | 14.460 | 10.500 | 10.500 | 6.080 |
| float_arith | 9.240 | 21.820 | 12.100 | 13.680 | 9.240 |
| map_set | 116.600 | 91.335 | 147.075 | 166.700 | 117.000 |
| map_delete | 150.000 | 90.965 | 155.500 | 165.450 | 149.875 |
| weak_map_set | 61.720 | 57.535 | 55.120 | 112.350 | 61.210 |
| weak_map_delete | 149.000 | 119.650 | 135.350 | 199.350 | 148.500 |
| array_for | 6.400 | 17.440 | 9.770 | 10.030 | 6.410 |
| array_for_in | 16.500 | 32.535 | 38.895 | 45.450 | 16.545 |
| array_for_of | 7.730 | 32.360 | 17.250 | 19.240 | 7.860 |
| math_min | 12.750 | 25.425 | 28.800 | 41.000 | 13.400 |
| object_null | 21.100 | 32.355 | 42.190 | 41.000 | 21.150 |
| regexp_ascii | 121.600 | 53.025 | 148.675 | 174.825 | 121.600 |
| regexp_utf16 | 120.900 | 54.390 | 146.600 | 187.850 | 120.900 |
| string_build1 | 18.765 | 15.160 | 23.800 | 59.710 | 18.645 |
| string_build2 | 32.500 | 15.130 | 53.380 | 59.150 | 32.650 |
| string_concat0 | 34.875 | 37.485 | 48.260 | 52.100 | 34.730 |
| string_concat1 | 50.310 | 43.670 | 58.790 | 62.090 | 50.250 |
| string_concat2 | 188.425 | 225.105 | 423.500 | 267.100 | 188.800 |
| string_concat3 | 1420.500 | 1370.550 | 3317.500 | 1837.000 | 1422.250 |
| string_slice1 | 44.020 | 26.675 | 36.885 | 44.480 | 46.540 |
| string_slice2 | 87.950 | 27.805 | 90.760 | 91.520 | 87.700 |
| string_slice3 | 34.930 | 26.985 | 2084.000 | 44.620 | 35.095 |
| int_to_string | 21.100 | 12.125 | 23.800 | 28.130 | 21.070 |
| int_toString | 32.730 | 20.700 | 34.000 | 38.250 | 32.730 |
| float_to_string | 56.670 | 67.005 | 164.500 | 169.250 | 54.920 |
| float_toString | 62.915 | 74.315 | 172.085 | 177.085 | 62.830 |
| float_toFixed | 70.670 | 126.835 | 80.050 | 84.115 | 70.750 |
| float_toPrecision | 73.030 | 114.400 | 89.265 | 94.730 | 72.915 |
| float_toExponential | 72.830 | 117.925 | 92.170 | 98.030 | 72.465 |
| string_to_int | 26.400 | 16.775 | 67.000 | 66.400 | 26.400 |
| string_to_float | 32.100 | 50.065 | 100.000 | 94.800 | 32.100 |
| bigint64_arith | 12.040 | 30.060 | 25.800 | 39.880 | 12.040 |
| bigint256_arith | 36.400 | 56.075 | 65.350 | 80.400 | 36.450 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .9 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 26.455 | 19.563 | 29.955 | 33.870 | 26.537 |
| Babylon | 32.659 | 29.492 | 42.185 | 47.440 | 32.732 |
| FlightPlanner | 16.246 | 11.751 | 27.223 | 30.529 | 16.246 |
| acorn-wtb | 950.431 | 775.180 | 1565.477 | 1631.249 | 957.166 |
| async-fs | 59.567 | 56.034 | 174.324 | 132.661 | 60.137 |
| bigint-noble-ed25519 | 93.629 | 126.661 | 115.843 | 174.186 | 94.405 |
| cdjs | 179.057 | 179.222 | 253.465 | 280.026 | 179.438 |
| crypto | 60.655 | 78.138 | 77.086 | 82.941 | 60.449 |
| delta-blue | 60.781 | 90.587 | 99.239 | 110.833 | 61.041 |
| js-tokens | 54.732 | 59.973 | 80.891 | 97.458 | 54.826 |
| json-parse-inspector | 24.859 | 21.564 | 49.511 | 43.459 | 25.028 |
| json-stringify-inspector | 13.583 | 15.361 | 51.836 | 71.210 | 13.617 |
| lazy-collections | 45.840 | 80.383 | 43.700 | 43.887 | 46.221 |
| pdfjs | 110.130 | 88.661 | 163.276 | 182.160 | 109.353 |
| prettier-wtb | 405.422 | 248.717 | 388.959 | 421.233 | 409.777 |
| richards | 93.793 | 117.388 | 133.732 | 146.771 | 94.662 |
| typescript-octane | 1268.278 | 939.933 | 1238.619 | 1344.184 | 1265.929 |

## Methods

- Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` (`macOS-26.5.2-arm64-arm-64bit`), bare metal under `caffeinate -ims`, every measured child process locked to Apple Silicon Performance cores (`perflevel0`) via `taskpolicy -a -t 0 -l 0`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` (the 18th case in `jetstream10.json`) remains excluded from JetStream-17 by repository convention.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v20.10.0` ran with `--jitless`.

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
