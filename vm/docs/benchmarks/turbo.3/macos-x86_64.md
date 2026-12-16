# v0.18.0-turbo.3 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-16` · Engine commit: `0a7deeb4` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,104.0 | 44.48 | 145.77 | 184.0 |
| Node v26.4.0 --jitless | 2,201.0 | 43.17 | 120.81 | 376.6 |
| Bellard QuickJS 2026-06-04 | 1,205.3 | 72.84 | 233.79 | 155.8 |
| QuickJS-NG 0.18.0 | 1,018.6 | 78.01 | 256.40 | 171.8 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,113.7 | 44.49 | 145.64 | 188.8 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,109.0 | 44.37 | 145.84 | 191.8 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 0.820 | 41.470 | 149.814 | 12.146 | 165.61 |
| Node v26.4.0 --jitless | 1.050 | 40.445 | 134.927 | 73.158 | 267.37 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.689 | 237.273 | 11.109 | 133.82 |
| QuickJS-NG 0.18.0 | 2.935 | 73.647 | 260.434 | 13.188 | 138.05 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 0.820 | 41.483 | 148.470 | 11.867 | 162.52 |
| QuickJS-Turbo (0.18.0-turbo.2) | 0.810 | 41.359 | 149.664 | 11.957 | 168.13 |

> **Same-session `v0.18.0-turbo.3` vs `v0.18.0-turbo.2`**: V8-v7 `-0.24%` (`2,104.0` vs `2,109.0`, `2/8` subtests; `95.6%` of Node `--jitless`, `2.07×` stock NG, `1.75×` Bellard), micro56 `+0.25%` (`44.48` vs `44.37 ns/op`, `29/56` cases), and JetStream-17 body time `-0.05%` (`145.77` vs `145.84 ms`, `7/17` vs `Turbo .2`, `17/17` vs stock NG `1.76×`, `17/17` vs Bellard `1.60×`) at `12.15 MiB` median JetStream peak RSS (`6.02×` lower than Node).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 1,993.2, 2,102.9, 2,105.0, 2,110.6 | 44.46–44.61 |
| Node v26.4.0 --jitless | 2,191.4, 2,201.5, 2,201.9, 2,200.6 | 43.10–43.38 |
| Bellard QuickJS 2026-06-04 | 1,210.3, 1,209.0, 1,201.6, 1,185.9 | 72.84–72.99 |
| QuickJS-NG 0.18.0 | 1,016.9, 1,003.0, 1,020.4, 1,023.3 | 77.96–78.45 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,097.5, 2,111.5, 2,116.0, 2,123.3 | 44.45–44.56 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,110.5, 2,089.2, 2,107.6, 2,124.8 | 44.33–44.49 |

## V8-v7 scores ↑

| Workload | Turbo .3 | Node --jitless | Bellard | NG | Density | Turbo .2 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1215.727 | 1218.156 | 806.822 | 740.974 | 1245.909 | 1234.401 |
| DeltaBlue | 1107.333 | 1338.906 | 753.632 | 684.033 | 1124.583 | 1108.777 |
| Crypto | 1666.481 | 1084.362 | 947.115 | 762.115 | 1666.739 | 1678.927 |
| RayTrace | 2758.127 | 3151.487 | 1514.244 | 1243.442 | 2760.510 | 2757.799 |
| EarleyBoyer | 2773.851 | 4964.490 | 1989.983 | 1767.977 | 2771.988 | 2741.356 |
| RegExp | 1797.242 | 2586.326 | 370.675 | 292.652 | 1806.273 | 1838.874 |
| Splay | 4210.176 | 5366.422 | 3369.350 | 2756.417 | 4190.540 | 4248.908 |
| NavierStokes | 2919.264 | 1426.854 | 2080.202 | 1754.456 | 2958.627 | 2951.127 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .3 | Node --jitless | Bellard | NG | Density | Turbo .2 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 8.640 | 11.805 | 19.490 | 19.400 | 8.640 | 8.640 |
| date_now | 65.075 | 79.635 | 77.600 | 87.630 | 67.350 | 65.290 |
| prop_read | 7.970 | 11.725 | 15.490 | 14.785 | 7.995 | 8.000 |
| prop_write | 7.590 | 9.600 | 19.700 | 21.150 | 7.590 | 7.590 |
| prop_create | 31.600 | 16.540 | 78.250 | 95.875 | 31.500 | 30.815 |
| prop_delete | 99.000 | 80.445 | 118.500 | 131.250 | 98.700 | 99.200 |
| array_read | 7.050 | 16.520 | 11.560 | 14.355 | 7.235 | 7.120 |
| array_write | 7.270 | 13.450 | 9.830 | 9.065 | 7.270 | 7.270 |
| array_prop_create | 16.930 | 24.465 | 18.770 | 19.355 | 16.900 | 16.645 |
| array_length_decr | 19.745 | 57.330 | 34.365 | 36.855 | 19.700 | 20.005 |
| array_hole_length_decr | 21.625 | 57.445 | 47.100 | 51.600 | 21.625 | 22.290 |
| array_push | 44.400 | 33.650 | 48.930 | 53.840 | 44.200 | 43.000 |
| array_pop | 59.400 | 61.405 | 95.000 | 108.850 | 57.800 | 58.000 |
| typed_array_read | 6.595 | 18.040 | 14.975 | 16.240 | 6.620 | 6.640 |
| typed_array_write | 8.050 | 15.080 | 13.500 | 15.100 | 8.050 | 8.050 |
| global_read | 7.240 | 9.005 | 10.650 | 14.010 | 7.240 | 7.270 |
| global_write | 7.180 | 7.115 | 11.550 | 16.310 | 7.180 | 7.155 |
| global_write_strict | 7.170 | 7.125 | 11.550 | 16.525 | 7.175 | 7.150 |
| local_destruct | 35.830 | 28.340 | 40.670 | 48.705 | 35.750 | 35.170 |
| global_destruct | 49.160 | 43.710 | 55.250 | 69.360 | 49.095 | 48.500 |
| global_destruct_strict | 49.160 | 43.925 | 55.250 | 69.125 | 49.095 | 48.470 |
| func_call | 17.625 | 29.025 | 35.380 | 36.130 | 17.575 | 17.940 |
| closure_var | 27.910 | 28.220 | 39.380 | 39.880 | 27.880 | 28.000 |
| int_arith | 13.400 | 19.010 | 19.270 | 19.850 | 13.400 | 13.400 |
| float_arith | 16.450 | 31.330 | 23.700 | 32.900 | 16.450 | 16.450 |
| map_set | 194.500 | 136.165 | 282.400 | 324.500 | 195.700 | 193.300 |
| map_delete | 260.000 | 148.410 | 290.500 | 323.000 | 260.000 | 259.000 |
| weak_map_set | 95.700 | 87.935 | 107.625 | 203.400 | 95.820 | 95.740 |
| weak_map_delete | 239.000 | 175.430 | 252.000 | 357.500 | 238.500 | 237.250 |
| array_for | 12.565 | 24.360 | 20.480 | 24.535 | 12.560 | 12.570 |
| array_for_in | 27.455 | 46.920 | 74.090 | 93.970 | 27.625 | 29.550 |
| array_for_of | 21.480 | 38.875 | 32.835 | 37.940 | 21.470 | 21.070 |
| math_min | 35.155 | 36.650 | 42.175 | 50.550 | 35.175 | 34.880 |
| object_null | 44.650 | 40.635 | 79.450 | 65.100 | 43.690 | 42.450 |
| regexp_ascii | 270.800 | 93.030 | 259.200 | 363.200 | 271.950 | 269.300 |
| regexp_utf16 | 267.350 | 95.260 | 265.700 | 378.000 | 268.400 | 269.100 |
| string_build1 | 37.800 | 21.300 | 40.700 | 129.675 | 37.730 | 38.460 |
| string_build2 | 65.200 | 21.150 | 115.775 | 131.675 | 64.900 | 64.300 |
| string_concat0 | 76.325 | 49.085 | 96.540 | 94.920 | 77.220 | 74.980 |
| string_concat1 | 90.300 | 56.565 | 125.750 | 126.900 | 90.650 | 90.870 |
| string_concat2 | 373.400 | 370.220 | 843.800 | 488.700 | 373.550 | 381.550 |
| string_concat3 | 2409.000 | 2153.650 | 6241.000 | 3055.000 | 2413.500 | 2479.000 |
| string_slice1 | 56.490 | 36.970 | 72.590 | 90.640 | 55.970 | 56.800 |
| string_slice2 | 165.000 | 39.320 | 168.425 | 190.550 | 164.550 | 168.650 |
| string_slice3 | 62.140 | 38.305 | 2591.500 | 81.570 | 62.970 | 62.950 |
| int_to_string | 33.915 | 19.525 | 48.585 | 60.170 | 33.830 | 33.330 |
| int_toString | 52.415 | 34.025 | 70.670 | 83.000 | 52.330 | 52.085 |
| float_to_string | 87.085 | 80.105 | 372.000 | 378.670 | 87.000 | 83.415 |
| float_toString | 108.085 | 86.150 | 396.170 | 401.250 | 108.100 | 106.130 |
| float_toFixed | 174.415 | 207.385 | 172.500 | 183.965 | 174.330 | 173.670 |
| float_toPrecision | 191.000 | 155.960 | 196.000 | 210.000 | 191.330 | 191.330 |
| float_toExponential | 194.670 | 152.040 | 196.000 | 211.330 | 194.000 | 194.335 |
| string_to_int | 50.280 | 25.110 | 127.200 | 128.550 | 50.260 | 50.400 |
| string_to_float | 61.900 | 76.060 | 185.500 | 183.350 | 61.840 | 60.000 |
| bigint64_arith | 49.400 | 50.090 | 51.100 | 79.850 | 49.400 | 48.225 |
| bigint256_arith | 71.300 | 98.805 | 127.500 | 157.250 | 71.300 | 71.000 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .3 | Node --jitless | Bellard | NG | Density | Turbo .2 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 39.555 | 29.872 | 62.207 | 69.462 | 39.087 | 42.470 |
| Babylon | 72.739 | 47.538 | 91.485 | 98.640 | 72.833 | 70.918 |
| FlightPlanner | 39.685 | 23.721 | 59.861 | 70.504 | 39.769 | 39.611 |
| acorn-wtb | 1833.358 | 1247.596 | 2918.552 | 3059.177 | 1837.221 | 1904.129 |
| async-fs | 124.296 | 82.843 | 343.428 | 256.471 | 124.859 | 116.405 |
| bigint-noble-ed25519 | 171.257 | 242.011 | 213.583 | 278.488 | 171.525 | 171.311 |
| cdjs | 289.191 | 249.971 | 488.061 | 543.218 | 288.188 | 286.055 |
| crypto | 75.180 | 114.200 | 127.720 | 159.118 | 72.017 | 71.756 |
| delta-blue | 115.992 | 98.361 | 175.638 | 190.822 | 117.840 | 117.592 |
| js-tokens | 104.874 | 118.825 | 162.241 | 194.834 | 103.704 | 103.769 |
| json-parse-inspector | 53.947 | 37.106 | 102.269 | 93.884 | 53.000 | 51.401 |
| json-stringify-inspector | 27.941 | 18.052 | 113.703 | 159.929 | 28.048 | 27.938 |
| lazy-collections | 74.563 | 98.997 | 84.725 | 83.566 | 76.221 | 77.801 |
| pdfjs | 179.566 | 138.931 | 305.063 | 358.223 | 180.433 | 182.954 |
| prettier-wtb | 769.279 | 428.640 | 823.423 | 886.420 | 770.219 | 798.643 |
| richards | 141.936 | 144.074 | 220.274 | 237.380 | 142.372 | 141.548 |
| typescript-octane | 2331.636 | 1554.172 | 2636.789 | 2787.971 | 2355.801 | 2330.120 |

## C→JS Root Call Microbenchmark (`nsh_jscall`, ns/call ↓)

Six alternating forward/reverse blocks of [`vm/tools/common/bench/nsh_root_jscall_microbench.c`](../../../tools/common/bench/nsh_root_jscall_microbench.c) under Darwin `THREAD_AFFINITY_POLICY` tag 1 (median of 6 blocks):

| Workload | Turbo .3 (`MACOS_X86_64`) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | Turbo .2 | Stock NG 0.18 | Turbo vs `NO_SL` | Turbo vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0a. `leaf_floor` (C→JS root, non-closure) | **22.10** | 22.25 | 29.95 | 29.00 | 22.90 | 28.30 | -0.7% | 1.28× |
| 0b. `closure_leaf` (C→JS root, captured `k`) | **37.15** | 36.85 | 29.80 | 29.20 | 37.85 | 28.65 | +0.8% | 0.77× |
| 0c. `js_loop_closure_leaf` (JS→JS loop, after 0b) | **27.05** | 27.10 | 44.90 | 44.30 | 27.20 | 54.00 | -0.2% | 2.00× |
| 1. `reactive_thunk` (C→JS root, 2× C + concat) | **205.40** | 257.75 | 205.35 | 207.40 | 205.65 | 323.35 | -20.3% | 1.57× |
| 2. `prop_getter_thunk` (C→JS root, getter + C) | **300.80** | 342.40 | 294.40 | 302.50 | 303.55 | 381.00 | -12.1% | 1.27× |
| 3. `mount_component` (C→JS root, 5× `fclosure`) | **649.75** | 693.05 | 651.00 | 637.55 | 635.65 | 1121.85 | -6.2% | 1.73× |
| **Geomean (all 6)** | **98.01** | 105.65 | 108.45 | 107.36 | 98.87 | 135.33 | -7.2% | **1.38×** |
| **Reactive 1–3 geomean** | **342.41** | 394.00 | 340.15 | 341.99 | 341.08 | 517.02 | -13.1% | **1.51×** |

Full `nsh_jscall` report & raw hashes: [nsh-jscall-macos-x86_64.md](nsh-jscall-macos-x86_64.md) · [nsh-jscall-macos-x86_64.json](nsh-jscall-macos-x86_64.json)

## Methods

- Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` (`x86_64`), bare metal idle host under `caffeinate -ims`, every measured child process tagged with Darwin `THREAD_AFFINITY_POLICY` tag 1 (`affinity_cpu = "darwin-thread-affinity-tag-1"`).
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass (102/102 cross-engine fingerprints) followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- `nsh_jscall`: six alternating forward/reverse blocks of `nsh_root_jscall_microbench.c` linked against each peer's `-O3 -DNDEBUG` static `libqjs.a`, comparing default `MACOS_X86_64`, `QJS_DISABLE_STRAIGHTLINE_FILTER=1`, `QJS_DISABLE_MIN_CALL_FRAME=1`, `PORTABLE`, `v0.18.0-turbo.2` (`4581f664`), and Stock QuickJS-NG `0.18.0` (`d7215b0ad3`).
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v26.4.0` ran with `--jitless`.
## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 0a7deeb4 | 5c21dc3ab6e0ebd1b2c1fbae570890a98d40df46ebe82205035fe5e514eb7bf1 |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 1432105029f8d775099d434ad3da2835fbd77cd3907bab37c36163e889f25802 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 0a7deeb4 | 5c21dc3ab6e0ebd1b2c1fbae570890a98d40df46ebe82205035fe5e514eb7bf1 |
| QuickJS-Turbo (0.18.0-turbo.2) | 4581f664 | 7d9841c0bce33b83b03d4197b4bfa5edb3b69d7bebca9f890106bf9a53b26f77 |
| QuickJS-Turbo (0.18.0-turbo.3) (`nsh_jscall`) | 0a7deeb4 | 245c776886d6546b5117f8810cdf3b2e4be01495f67fc5e87296e8c1b0120e57 |
| QuickJS-Turbo (0.18.0-turbo.3 portable) (`nsh_jscall`) | 0a7deeb4 | 26986139a8a29ba55976a585d9c63f6eca0d74ea4880d58078ecf393f5c5f9af |
| QuickJS-Turbo (0.18.0-turbo.2) (`nsh_jscall`) | 4581f664 | 54003b6f752c92070e33d7bc8f46d7a93416a9d81a246ea74ed8dd840044fc29 |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 4df82e73cacd6cc485cefd289fb65594a13fb57133a513bd7b3049f9c03d2fb0 |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json) · [nsh_jscall report](nsh-jscall-macos-x86_64.md) · [nsh_jscall raw](nsh-jscall-macos-x86_64.json)
