# v0.17.0-turbo.11 · macOS ARM64 (`MACOS_ARM64`)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Date: `2026-12-10` · Engine commit: `dd01b293` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 3,405.2 | 21.46 | 80.63 | 162.3 |
| Node v20.10.0 --jitless | 3,155.8 | 30.40 | 81.49 | 320.7 |
| Bellard QuickJS 2026-06-04 | 2,057.2 | 36.79 | 121.43 | 152.2 |
| QuickJS-NG 0.17.0 | 1,839.1 | 38.20 | 134.71 | 161.0 |
| QuickJS-Turbo (turbo.11 density) | 3,403.7 | 21.49 | 80.71 | 162.5 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 0.370 | 19.984 | 83.763 | 10.062 | 136.65 |
| Node v20.10.0 --jitless | 0.665 | 28.424 | 87.343 | 73.742 | 249.46 |
| Bellard QuickJS 2026-06-04 | 1.620 | 34.828 | 122.306 | 9.914 | 140.02 |
| QuickJS-NG 0.17.0 | 1.570 | 36.119 | 134.086 | 10.312 | 129.56 |
| QuickJS-Turbo (turbo.11 density) | 0.365 | 20.007 | 82.869 | 9.750 | 155.56 |

> **PR #15 (`dd01b293`) same-session A/B vs `main@37473c5` & memory highlights**: In the same 6-role alternating session against `main@37473c5` (V8-v7 `3,411.4`, V8 peak RSS `178.5 MiB`, micro56 `21.46 ns/op`, JetStream-17 `79.84 ms`), on-demand flat string sizing on Apple ARM64 cut **V8-v7 peak RSS by `16.2 MiB`** (`178.5 → 162.3 MiB`, matching Stock NG's `161.0 MiB` and `2.0×` below Node `--jitless`'s `320.7 MiB`) with Splay **+0.47%** (`7,297.7` vs `7,263.7`) and micro56 flat (`21.46 ns/op`). `typescript-octane` peak RSS is **`136.65 MiB`** (below Bellard's `140.02 MiB`), and JetStream-17 median peak RSS is **`10.06 MiB`** (**7.3× lower than Node**, below Stock NG's `10.31 MiB`).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 3,454.5, 3,404.9, 3,322.7, 3,405.5 | 21.42–21.75 |
| Node v20.10.0 --jitless | 3,165.5, 3,157.9, 3,111.5, 3,153.7 | 30.31–32.92 |
| Bellard QuickJS 2026-06-04 | 2,052.2, 2,064.9, 1,928.5, 2,062.2 | 36.67–37.04 |
| QuickJS-NG 0.17.0 | 1,847.4, 1,841.2, 1,771.5, 1,837.1 | 38.19–38.36 |
| QuickJS-Turbo (turbo.11 density) | 3,449.4, 3,437.6, 3,260.7, 3,369.7 | 21.46–21.69 |

## V8-v7 scores ↑

| Workload | Turbo .11 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Richards | 1871.396 | 1485.515 | 1291.220 | 1198.035 | 1871.173 |
| DeltaBlue | 2189.848 | 1456.898 | 1305.114 | 1175.463 | 2186.038 |
| Crypto | 1973.016 | 1541.965 | 1559.225 | 1451.595 | 1973.996 |
| RayTrace | 5359.105 | 4954.668 | 2969.906 | 2486.679 | 5384.380 |
| EarleyBoyer | 4737.865 | 7431.497 | 3839.509 | 3329.662 | 4720.119 |
| RegExp | 3538.367 | 4897.105 | 532.133 | 463.390 | 3455.927 |
| Splay | 7297.717 | 7722.372 | 6692.346 | 5815.251 | 7205.636 |
| NavierStokes | 3513.515 | 2140.103 | 3033.779 | 2863.684 | 3576.670 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .11 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 3.300 | 8.070 | 9.780 | 9.600 | 3.300 |
| date_now | 27.200 | 43.715 | 33.600 | 42.800 | 27.300 |
| prop_read | 4.930 | 8.430 | 7.855 | 7.880 | 4.930 |
| prop_write | 2.660 | 7.080 | 5.730 | 5.750 | 2.660 |
| prop_create | 16.400 | 11.900 | 36.630 | 43.665 | 16.350 |
| prop_delete | 53.400 | 56.710 | 59.440 | 65.150 | 53.100 |
| array_read | 3.420 | 10.850 | 6.185 | 5.860 | 3.420 |
| array_write | 3.390 | 9.485 | 4.360 | 4.550 | 3.390 |
| array_prop_create | 8.860 | 17.550 | 12.400 | 11.200 | 8.900 |
| array_length_decr | 8.030 | 38.740 | 13.270 | 14.155 | 8.030 |
| array_hole_length_decr | 12.415 | 39.075 | 21.105 | 22.095 | 12.345 |
| array_push | 20.400 | 26.790 | 31.430 | 33.300 | 20.190 |
| array_pop | 27.600 | 49.625 | 49.500 | 53.800 | 27.280 |
| typed_array_read | 3.590 | 11.660 | 7.640 | 8.445 | 3.590 |
| typed_array_write | 3.560 | 9.205 | 7.655 | 8.400 | 3.560 |
| global_read | 3.230 | 6.880 | 6.710 | 6.735 | 3.215 |
| global_write | 2.940 | 6.500 | 5.150 | 6.530 | 2.940 |
| global_write_strict | 2.940 | 6.490 | 5.150 | 6.530 | 2.940 |
| local_destruct | 15.730 | 20.330 | 20.170 | 23.000 | 15.730 |
| global_destruct | 19.990 | 32.300 | 27.380 | 34.500 | 19.940 |
| global_destruct_strict | 20.000 | 32.360 | 27.380 | 34.500 | 20.000 |
| func_call | 9.675 | 26.230 | 19.435 | 17.150 | 9.715 |
| closure_var | 10.250 | 21.285 | 20.095 | 19.945 | 10.250 |
| int_arith | 6.100 | 14.525 | 10.500 | 10.500 | 5.980 |
| float_arith | 9.080 | 21.510 | 12.100 | 14.100 | 9.080 |
| map_set | 114.800 | 91.395 | 147.500 | 166.850 | 115.150 |
| map_delete | 153.000 | 91.160 | 155.500 | 165.500 | 152.800 |
| weak_map_set | 61.700 | 57.465 | 55.310 | 113.350 | 61.980 |
| weak_map_delete | 137.000 | 120.830 | 135.000 | 198.750 | 136.000 |
| array_for | 6.610 | 17.290 | 9.775 | 9.870 | 6.680 |
| array_for_in | 16.160 | 32.555 | 38.900 | 45.325 | 16.155 |
| array_for_of | 7.900 | 32.420 | 17.280 | 19.260 | 7.860 |
| math_min | 12.750 | 25.365 | 29.200 | 40.600 | 13.400 |
| object_null | 21.200 | 32.675 | 42.000 | 41.000 | 21.400 |
| regexp_ascii | 122.500 | 52.840 | 149.450 | 175.450 | 122.700 |
| regexp_utf16 | 121.900 | 54.530 | 146.650 | 188.350 | 121.900 |
| string_build1 | 18.880 | 15.360 | 23.800 | 59.730 | 18.935 |
| string_build2 | 32.700 | 15.095 | 53.370 | 59.260 | 32.825 |
| string_concat0 | 34.775 | 37.635 | 48.450 | 52.210 | 34.940 |
| string_concat1 | 51.010 | 43.880 | 58.850 | 62.220 | 51.570 |
| string_concat2 | 190.800 | 225.665 | 424.300 | 267.500 | 190.475 |
| string_concat3 | 1420.000 | 1372.460 | 3328.000 | 1842.250 | 1420.500 |
| string_slice1 | 32.115 | 26.660 | 37.030 | 44.460 | 31.890 |
| string_slice2 | 88.790 | 27.740 | 101.425 | 92.300 | 90.090 |
| string_slice3 | 37.260 | 27.015 | 1308.000 | 44.730 | 37.575 |
| int_to_string | 20.000 | 12.140 | 23.835 | 28.130 | 20.000 |
| int_toString | 31.000 | 20.955 | 34.065 | 38.330 | 31.000 |
| float_to_string | 56.320 | 66.780 | 164.915 | 169.670 | 57.220 |
| float_toString | 63.330 | 74.285 | 172.415 | 177.830 | 63.500 |
| float_toFixed | 72.935 | 127.235 | 79.920 | 84.050 | 73.000 |
| float_toPrecision | 75.585 | 114.565 | 89.400 | 94.635 | 75.915 |
| float_toExponential | 73.350 | 117.290 | 92.330 | 97.765 | 73.785 |
| string_to_int | 26.400 | 16.635 | 67.070 | 66.400 | 26.400 |
| string_to_float | 31.925 | 50.580 | 100.000 | 94.850 | 31.900 |
| bigint64_arith | 11.700 | 30.005 | 25.800 | 39.900 | 11.700 |
| bigint256_arith | 36.100 | 56.130 | 65.300 | 80.600 | 36.100 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .11 | Node --jitless | Bellard | NG | Density |
| --- | ---: | ---: | ---: | ---: | ---: |
| Air | 25.928 | 20.243 | 31.660 | 34.541 | 26.106 |
| Babylon | 33.420 | 29.942 | 42.840 | 47.786 | 33.158 |
| FlightPlanner | 16.516 | 12.358 | 27.067 | 32.590 | 17.370 |
| acorn-wtb | 936.905 | 781.352 | 1597.679 | 1649.329 | 972.596 |
| async-fs | 61.459 | 57.291 | 178.473 | 134.779 | 60.606 |
| bigint-noble-ed25519 | 94.861 | 128.413 | 117.373 | 174.271 | 94.709 |
| cdjs | 183.227 | 186.608 | 258.743 | 288.163 | 185.562 |
| crypto | 61.313 | 80.606 | 78.444 | 103.484 | 61.283 |
| delta-blue | 61.123 | 91.538 | 100.855 | 114.051 | 61.207 |
| js-tokens | 54.679 | 61.043 | 82.653 | 98.887 | 54.736 |
| json-parse-inspector | 25.253 | 22.088 | 50.097 | 44.660 | 25.036 |
| json-stringify-inspector | 13.849 | 17.416 | 52.252 | 71.821 | 14.003 |
| lazy-collections | 46.158 | 81.846 | 43.944 | 44.369 | 45.826 |
| pdfjs | 108.308 | 90.738 | 165.835 | 187.317 | 108.774 |
| prettier-wtb | 382.999 | 252.972 | 395.130 | 424.669 | 387.536 |
| richards | 94.687 | 118.889 | 135.025 | 147.060 | 95.567 |
| typescript-octane | 1381.510 | 991.316 | 1281.744 | 1357.165 | 1264.854 |

## Methods

- Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` (`macOS-26.5.2-arm64-arm-64bit`), bare metal under `caffeinate -ims`, every measured child process locked to Apple Silicon Performance cores (`perflevel0`) via `taskpolicy -a -t 0 -l 0`.
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v20.10.0` ran with `--jitless`.

[Raw runs, inputs and validation fingerprints](macos-arm64.json)
