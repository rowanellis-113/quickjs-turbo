# v0.18.0-turbo.2 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-15` · Engine commit: `4581f664` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,091.7 | 44.47 | 148.43 | 182.4 |
| Node v26.4.0 --jitless | 2,188.4 | 43.22 | 122.91 | 370.5 |
| Bellard QuickJS 2026-06-04 | 1,194.6 | 72.86 | 235.87 | 154.0 |
| QuickJS-NG 0.18.0 | 1,007.7 | 78.10 | 260.26 | 164.3 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,098.4 | 44.48 | 147.67 | 183.1 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,089.5 | 44.65 | 147.80 | 182.5 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 0.810 | 41.450 | 153.053 | 10.441 | 162.25 |
| Node v26.4.0 --jitless | 1.050 | 40.490 | 137.803 | 71.686 | 265.79 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.708 | 238.662 | 10.395 | 144.08 |
| QuickJS-NG 0.18.0 | 2.940 | 73.735 | 263.562 | 11.916 | 141.67 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 0.810 | 41.457 | 151.938 | 10.998 | 168.14 |
| QuickJS-Turbo (0.18.0-turbo.1) | 0.800 | 41.605 | 152.575 | 11.016 | 158.27 |

> **Same-session `v0.18.0-turbo.2` vs `v0.18.0-turbo.1`**: V8-v7 `+0.10%` (`2,091.7` vs `2,089.5`, `5/8` subtests; `95.6%` of Node `--jitless`, `2.08×` stock NG, `1.75×` Bellard), micro56 `-0.40%` (`44.47` vs `44.65 ns/op`, `41/56` cases), and JetStream-17 body time `+0.43%` (`148.43` vs `147.80 ms`, `7/17` vs `Turbo .1`, `17/17` vs stock NG `1.75×`, `17/17` vs Bellard `1.59×`) at `10.44 MiB` median JetStream peak RSS (`6.87×` lower than Node).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,052.0, 2,102.9, 2,101.7, 2,081.6 | 44.38–44.54 |
| Node v26.4.0 --jitless | 2,192.9, 2,191.3, 2,176.7, 2,185.4 | 43.14–43.37 |
| Bellard QuickJS 2026-06-04 | 1,194.3, 1,136.6, 1,194.9, 1,200.5 | 72.80–72.96 |
| QuickJS-NG 0.18.0 | 989.5, 999.1, 1,021.8, 1,016.3 | 78.07–78.35 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,125.8, 2,092.6, 2,099.7, 2,097.1 | 44.44–44.59 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,112.0, 2,082.1, 2,097.0, 2,068.6 | 44.53–44.76 |

## V8-v7 scores ↑

| Workload | Turbo .2 | Node --jitless | Bellard | NG | Density | Turbo .1 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1215.971 | 1218.722 | 807.592 | 723.849 | 1234.507 | 1216.484 |
| DeltaBlue | 1112.418 | 1342.662 | 751.542 | 673.341 | 1115.514 | 1108.781 |
| Crypto | 1653.966 | 1083.159 | 946.182 | 749.294 | 1669.994 | 1664.967 |
| RayTrace | 2769.794 | 3111.996 | 1500.448 | 1232.150 | 2743.803 | 2733.392 |
| EarleyBoyer | 2712.236 | 4921.176 | 1961.876 | 1730.463 | 2716.506 | 2673.371 |
| RegExp | 1827.164 | 2561.942 | 362.469 | 294.874 | 1827.398 | 1823.055 |
| Splay | 4202.496 | 5264.492 | 3259.705 | 2850.592 | 4195.373 | 4162.977 |
| NavierStokes | 2923.654 | 1418.861 | 2067.748 | 1744.499 | 2915.475 | 2941.952 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .2 | Node --jitless | Bellard | NG | Density | Turbo .1 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 8.640 | 11.705 | 19.490 | 19.400 | 8.640 | 8.640 |
| date_now | 65.500 | 77.695 | 77.800 | 87.575 | 67.300 | 65.425 |
| prop_read | 7.975 | 11.715 | 15.490 | 14.875 | 7.970 | 7.980 |
| prop_write | 7.590 | 9.610 | 19.700 | 21.180 | 7.590 | 7.590 |
| prop_create | 31.155 | 16.560 | 78.000 | 95.500 | 30.750 | 31.590 |
| prop_delete | 99.000 | 80.810 | 118.250 | 131.500 | 98.800 | 100.500 |
| array_read | 7.150 | 16.520 | 11.560 | 14.350 | 7.060 | 7.160 |
| array_write | 7.280 | 13.450 | 9.830 | 9.060 | 7.275 | 7.280 |
| array_prop_create | 16.665 | 24.570 | 18.780 | 19.320 | 16.715 | 16.670 |
| array_length_decr | 20.010 | 57.715 | 34.410 | 36.945 | 20.005 | 20.020 |
| array_hole_length_decr | 22.240 | 57.590 | 47.130 | 51.660 | 22.290 | 22.280 |
| array_push | 42.730 | 33.520 | 48.800 | 53.740 | 42.400 | 43.050 |
| array_pop | 58.150 | 61.130 | 94.400 | 108.600 | 57.840 | 58.350 |
| typed_array_read | 6.590 | 17.960 | 14.990 | 16.240 | 6.570 | 6.580 |
| typed_array_write | 8.050 | 15.125 | 13.500 | 15.100 | 8.050 | 8.050 |
| global_read | 7.250 | 9.000 | 10.790 | 14.030 | 7.260 | 7.255 |
| global_write | 7.155 | 7.115 | 11.550 | 16.365 | 7.160 | 7.180 |
| global_write_strict | 7.165 | 7.650 | 11.550 | 16.450 | 7.155 | 7.165 |
| local_destruct | 35.250 | 28.330 | 41.170 | 48.705 | 35.415 | 35.335 |
| global_destruct | 48.560 | 43.340 | 55.380 | 68.440 | 48.690 | 48.390 |
| global_destruct_strict | 48.500 | 43.620 | 55.375 | 68.440 | 48.690 | 48.555 |
| func_call | 17.700 | 28.945 | 35.100 | 36.540 | 17.625 | 17.750 |
| closure_var | 27.655 | 28.360 | 39.615 | 40.190 | 28.365 | 28.115 |
| int_arith | 13.400 | 19.010 | 19.280 | 19.850 | 13.375 | 13.400 |
| float_arith | 16.450 | 31.335 | 23.700 | 32.900 | 16.450 | 16.450 |
| map_set | 194.000 | 136.520 | 282.500 | 325.000 | 194.000 | 194.450 |
| map_delete | 259.000 | 145.240 | 291.500 | 324.750 | 259.000 | 259.000 |
| weak_map_set | 100.450 | 88.580 | 108.075 | 201.500 | 95.920 | 100.025 |
| weak_map_delete | 239.000 | 175.050 | 251.000 | 359.000 | 237.750 | 238.250 |
| array_for | 12.580 | 24.360 | 20.490 | 24.545 | 12.580 | 12.580 |
| array_for_in | 29.565 | 46.905 | 74.000 | 93.980 | 29.555 | 30.080 |
| array_for_of | 22.085 | 38.990 | 32.840 | 37.900 | 22.065 | 22.965 |
| math_min | 34.925 | 36.655 | 42.100 | 50.400 | 35.050 | 34.910 |
| object_null | 42.550 | 40.520 | 79.550 | 66.400 | 43.200 | 42.970 |
| regexp_ascii | 269.050 | 92.825 | 258.600 | 361.550 | 269.250 | 268.900 |
| regexp_utf16 | 269.050 | 95.325 | 265.400 | 376.750 | 269.150 | 266.200 |
| string_build1 | 38.550 | 21.175 | 40.600 | 129.875 | 38.520 | 41.360 |
| string_build2 | 64.080 | 21.070 | 116.125 | 131.825 | 64.030 | 65.800 |
| string_concat0 | 75.950 | 49.530 | 96.825 | 96.225 | 76.075 | 76.700 |
| string_concat1 | 91.675 | 56.665 | 125.825 | 127.950 | 92.350 | 91.725 |
| string_concat2 | 382.800 | 371.510 | 845.100 | 490.300 | 384.250 | 383.750 |
| string_concat3 | 2483.000 | 2160.430 | 6249.000 | 3091.000 | 2480.500 | 2476.500 |
| string_slice1 | 56.970 | 36.990 | 72.650 | 92.720 | 57.400 | 57.630 |
| string_slice2 | 168.025 | 39.400 | 169.275 | 188.800 | 168.500 | 168.100 |
| string_slice3 | 63.550 | 38.360 | 2577.500 | 82.590 | 63.180 | 64.640 |
| int_to_string | 33.330 | 19.450 | 48.500 | 60.000 | 33.415 | 33.330 |
| int_toString | 52.170 | 33.700 | 70.670 | 83.000 | 52.170 | 51.830 |
| float_to_string | 83.585 | 82.805 | 372.250 | 378.670 | 83.515 | 85.485 |
| float_toString | 106.165 | 86.310 | 396.330 | 401.000 | 106.185 | 104.065 |
| float_toFixed | 173.670 | 209.045 | 173.165 | 183.915 | 173.670 | 174.330 |
| float_toPrecision | 191.330 | 155.735 | 196.000 | 210.000 | 191.330 | 192.000 |
| float_toExponential | 193.665 | 152.925 | 196.000 | 211.330 | 194.670 | 195.330 |
| string_to_int | 50.500 | 25.150 | 126.750 | 128.475 | 50.600 | 50.100 |
| string_to_float | 60.100 | 75.810 | 185.500 | 183.000 | 60.100 | 59.700 |
| bigint64_arith | 48.050 | 50.045 | 51.000 | 79.650 | 48.200 | 47.600 |
| bigint256_arith | 71.000 | 99.110 | 126.450 | 157.500 | 70.900 | 70.100 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .2 | Node --jitless | Bellard | NG | Density | Turbo .1 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 44.358 | 30.404 | 62.642 | 70.637 | 43.963 | 43.771 |
| Babylon | 72.238 | 48.501 | 92.938 | 100.318 | 71.832 | 71.130 |
| FlightPlanner | 40.829 | 24.755 | 61.315 | 72.518 | 39.706 | 40.138 |
| acorn-wtb | 1833.668 | 1272.684 | 2937.896 | 3104.932 | 1839.373 | 1831.865 |
| async-fs | 119.189 | 82.585 | 347.586 | 261.836 | 117.423 | 116.775 |
| bigint-noble-ed25519 | 173.502 | 243.226 | 217.371 | 282.139 | 173.740 | 174.062 |
| cdjs | 297.730 | 252.755 | 499.733 | 555.733 | 294.556 | 297.112 |
| crypto | 72.372 | 113.246 | 129.609 | 165.650 | 72.559 | 72.628 |
| delta-blue | 118.551 | 99.754 | 175.700 | 192.648 | 119.205 | 118.786 |
| js-tokens | 105.375 | 120.327 | 166.946 | 198.265 | 104.970 | 107.494 |
| json-parse-inspector | 52.827 | 37.643 | 100.377 | 91.842 | 51.544 | 50.920 |
| json-stringify-inspector | 28.424 | 18.970 | 115.213 | 161.804 | 28.402 | 29.003 |
| lazy-collections | 78.457 | 104.104 | 81.418 | 84.691 | 78.874 | 78.396 |
| pdfjs | 186.461 | 138.704 | 308.659 | 359.881 | 189.021 | 187.259 |
| prettier-wtb | 820.963 | 436.804 | 837.421 | 894.366 | 807.586 | 809.867 |
| richards | 143.817 | 146.295 | 221.274 | 242.262 | 144.473 | 143.948 |
| typescript-octane | 2379.717 | 1579.152 | 2669.740 | 2835.370 | 2355.792 | 2365.845 |

## C→JS Root Call Microbenchmark (`nsh_jscall`, ns/call ↓)

Six alternating forward/reverse blocks of [`vm/tools/common/bench/nsh_root_jscall_microbench.c`](../../../tools/common/bench/nsh_root_jscall_microbench.c) under Darwin `THREAD_AFFINITY_POLICY` tag 1 (median of 6 blocks):

| Workload | Turbo .2 (`MACOS_X86_64`) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | Turbo .1 | Stock NG 0.18 | Turbo vs `NO_SL` | Turbo vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0a. `leaf_floor` (C→JS root, non-closure) | **22.70** | 23.10 | 29.70 | 28.95 | 22.45 | 28.10 | -1.7% | 1.24× |
| 0b. `closure_leaf` (C→JS root, captured `k`) | **37.65** | 38.00 | 29.95 | 29.05 | 37.05 | 28.70 | -0.9% | 0.76× |
| 0c. `js_loop_closure_leaf` (JS→JS loop, after 0b) | **26.90** | 27.10 | 44.15 | 43.25 | 27.10 | 54.75 | -0.7% | 2.04× |
| 1. `reactive_thunk` (C→JS root, 2× C + concat) | **207.25** | 251.65 | 203.95 | 202.15 | 206.80 | 323.60 | -17.6% | 1.56× |
| 2. `prop_getter_thunk` (C→JS root, getter + C) | **302.80** | 345.25 | 301.05 | 299.35 | 306.30 | 382.05 | -12.3% | 1.26× |
| 3. `mount_component` (C→JS root, 5× `fclosure`) | **636.65** | 769.95 | 637.60 | 650.45 | 647.40 | 1126.85 | -17.3% | 1.77× |
| **Geomean (all 6)** | **98.58** | 108.25 | 107.50 | 106.31 | 98.73 | 136.22 | -8.9% | **1.38×** |
| **Reactive 1–3 geomean** | **341.86** | 405.94 | 339.55 | 340.16 | 344.84 | 518.40 | -15.8% | **1.52×** |

Full `nsh_jscall` report & raw hashes: [nsh-jscall-macos-x86_64.md](nsh-jscall-macos-x86_64.md) · [nsh-jscall-macos-x86_64.json](nsh-jscall-macos-x86_64.json)

## Methods

- Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` (`x86_64`), bare metal idle host under `caffeinate -ims`, every measured child process tagged with Darwin `THREAD_AFFINITY_POLICY` tag 1 (`affinity_cpu = "darwin-thread-affinity-tag-1"`).
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass (102/102 cross-engine fingerprints) followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- `nsh_jscall`: six alternating forward/reverse blocks of `nsh_root_jscall_microbench.c` linked against each peer's `-O3 -DNDEBUG` static `libqjs.a`, comparing default `MACOS_X86_64`, `QJS_DISABLE_STRAIGHTLINE_FILTER=1`, `QJS_DISABLE_MIN_CALL_FRAME=1`, `PORTABLE`, `v0.18.0-turbo.1` (`fedd99a0`), and Stock QuickJS-NG `0.18.0` (`d7215b0ad3`).
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v26.4.0` ran with `--jitless`.
## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 4581f664 | 7d9841c0bce33b83b03d4197b4bfa5edb3b69d7bebca9f890106bf9a53b26f77 |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 1432105029f8d775099d434ad3da2835fbd77cd3907bab37c36163e889f25802 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 4581f664 | 7d9841c0bce33b83b03d4197b4bfa5edb3b69d7bebca9f890106bf9a53b26f77 |
| QuickJS-Turbo (0.18.0-turbo.1) | fedd99a0 | b15add920d7ff5a9bae2e448f5ae2bcbfc844091eb8257c9e3968a41d3d7c1c1 |
| QuickJS-Turbo (0.18.0-turbo.2) (`nsh_jscall`) | 4581f664 | 54003b6f752c92070e33d7bc8f46d7a93416a9d81a246ea74ed8dd840044fc29 |
| QuickJS-Turbo (0.18.0-turbo.2 portable) (`nsh_jscall`) | 4581f664 | 14ffe60cb22cbe77e12644ec8e4b996542b80c42960c33781737964595129c36 |
| QuickJS-Turbo (0.18.0-turbo.1) (`nsh_jscall`) | fedd99a0 | 1d0be02582edf77bda91743bf46a7301f606f2146de6c4cc49c920f3cd51870f |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 4df82e73cacd6cc485cefd289fb65594a13fb57133a513bd7b3049f9c03d2fb0 |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json) · [nsh_jscall report](nsh-jscall-macos-x86_64.md) · [nsh_jscall raw](nsh-jscall-macos-x86_64.json)
