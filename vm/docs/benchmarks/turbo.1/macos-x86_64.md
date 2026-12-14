# v0.18.0-turbo.1 · macOS x86-64 (`MACOS_X86_64`)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-14` · Engine commit: `fedd99a0` · Affinity: `darwin-thread-affinity-tag-1`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,108.4 | 44.57 | 145.65 | 186.1 |
| Node v26.4.0 --jitless | 2,196.3 | 43.14 | 121.10 | 358.9 |
| Bellard QuickJS 2026-06-04 | 1,203.9 | 72.79 | 232.47 | 164.2 |
| QuickJS-NG 0.18.0 | 1,021.5 | 78.31 | 256.01 | 169.1 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,107.0 | 44.55 | 145.88 | 186.5 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,108.5 | 44.53 | 145.90 | 184.3 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 0.810 | 41.540 | 150.328 | 12.611 | 166.27 |
| Node v26.4.0 --jitless | 1.050 | 40.417 | 135.266 | 73.154 | 265.84 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.645 | 236.415 | 13.119 | 130.86 |
| QuickJS-NG 0.18.0 | 2.930 | 73.924 | 259.734 | 10.904 | 132.19 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 0.810 | 41.530 | 149.369 | 12.879 | 154.64 |
| QuickJS-Turbo (0.17.0-turbo.13) | 0.800 | 41.496 | 149.272 | 10.699 | 165.46 |

> **Same-session `v0.18.0-turbo.1` vs `v0.17.0-turbo.13`**: V8-v7 `-0.01%` (`2,108.4` vs `2,108.5`, `5/8` subtests; `96.0%` of Node `--jitless`, `2.06×` stock NG, `1.75×` Bellard), micro56 `+0.09%` (`44.57` vs `44.53 ns/op`, `32/56` cases), and JetStream-17 body time `-0.18%` (`145.65` vs `145.90 ms`, `7/17` vs `Turbo .13`, `17/17` vs stock NG `1.76×`, `17/17` vs Bellard `1.60×`) at `12.61 MiB` median JetStream peak RSS (`5.80×` lower than Node).

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,019.2, 2,114.1, 2,116.1, 2,102.6 | 44.53–44.65 |
| Node v26.4.0 --jitless | 2,196.8, 2,195.8, 2,202.5, 2,194.9 | 43.12–43.35 |
| Bellard QuickJS 2026-06-04 | 1,204.1, 1,214.7, 1,203.7, 1,193.6 | 72.76–72.91 |
| QuickJS-NG 0.18.0 | 1,024.5, 1,022.5, 1,018.8, 1,020.5 | 78.02–79.80 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,107.9, 2,098.7, 2,107.4, 2,106.7 | 44.47–44.60 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,108.8, 2,082.3, 2,108.3, 2,116.9 | 44.50–44.60 |

## V8-v7 scores ↑

| Workload | Turbo .1 | Node --jitless | Bellard | NG | Density | Turbo .13 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1233.209 | 1223.825 | 808.874 | 733.424 | 1234.922 | 1232.790 |
| DeltaBlue | 1131.963 | 1341.884 | 754.612 | 689.611 | 1125.553 | 1127.318 |
| Crypto | 1678.740 | 1086.350 | 948.186 | 759.536 | 1666.509 | 1680.623 |
| RayTrace | 2742.405 | 3142.857 | 1525.504 | 1230.821 | 2762.716 | 2773.912 |
| EarleyBoyer | 2700.127 | 4966.832 | 1991.605 | 1767.104 | 2711.680 | 2690.177 |
| RegExp | 1834.243 | 2584.128 | 370.102 | 297.672 | 1821.890 | 1834.169 |
| Splay | 4215.283 | 5330.228 | 3286.408 | 2757.329 | 4199.244 | 4221.654 |
| NavierStokes | 2942.060 | 1425.794 | 2078.414 | 1756.720 | 2941.925 | 2933.095 |

## micro56 latency (ns/op) ↓

| Workload | Turbo .1 | Node --jitless | Bellard | NG | Density | Turbo .13 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 8.640 | 11.765 | 19.485 | 19.360 | 8.640 | 8.640 |
| date_now | 65.500 | 77.570 | 77.740 | 87.450 | 67.200 | 65.350 |
| prop_read | 7.955 | 11.725 | 15.510 | 14.880 | 8.000 | 7.995 |
| prop_write | 7.590 | 9.595 | 19.700 | 21.170 | 7.590 | 7.590 |
| prop_create | 31.525 | 16.550 | 77.875 | 95.565 | 31.250 | 31.630 |
| prop_delete | 100.600 | 80.470 | 118.000 | 131.500 | 100.400 | 98.500 |
| array_read | 7.150 | 16.520 | 11.550 | 14.350 | 7.095 | 7.150 |
| array_write | 7.275 | 13.455 | 9.830 | 9.060 | 7.270 | 7.270 |
| array_prop_create | 16.605 | 24.445 | 18.785 | 19.355 | 16.640 | 16.915 |
| array_length_decr | 20.000 | 57.305 | 34.400 | 36.780 | 20.000 | 20.015 |
| array_hole_length_decr | 22.265 | 57.445 | 47.130 | 51.620 | 22.265 | 22.255 |
| array_push | 43.100 | 33.620 | 48.800 | 53.750 | 42.540 | 43.450 |
| array_pop | 58.230 | 61.005 | 94.400 | 108.450 | 57.360 | 58.800 |
| typed_array_read | 6.585 | 18.035 | 14.960 | 16.240 | 6.560 | 6.560 |
| typed_array_write | 8.050 | 15.110 | 13.500 | 15.100 | 8.050 | 8.050 |
| global_read | 7.255 | 9.005 | 10.665 | 14.000 | 7.280 | 7.270 |
| global_write | 7.160 | 7.120 | 11.550 | 16.155 | 7.150 | 7.170 |
| global_write_strict | 7.175 | 7.400 | 11.550 | 16.240 | 7.165 | 7.170 |
| local_destruct | 35.375 | 28.325 | 40.830 | 49.125 | 35.375 | 35.585 |
| global_destruct | 48.440 | 43.325 | 55.440 | 69.080 | 48.750 | 48.830 |
| global_destruct_strict | 48.465 | 43.615 | 55.440 | 68.990 | 48.615 | 48.800 |
| func_call | 17.650 | 29.035 | 35.100 | 36.380 | 17.675 | 17.625 |
| closure_var | 28.105 | 28.270 | 39.630 | 40.250 | 28.480 | 28.045 |
| int_arith | 13.400 | 19.010 | 19.275 | 19.850 | 13.400 | 13.400 |
| float_arith | 16.450 | 31.300 | 23.700 | 32.900 | 16.450 | 16.450 |
| map_set | 194.375 | 136.415 | 279.700 | 325.750 | 194.500 | 195.000 |
| map_delete | 259.000 | 144.970 | 288.000 | 325.000 | 260.000 | 257.500 |
| weak_map_set | 98.405 | 88.585 | 107.700 | 202.100 | 95.730 | 95.440 |
| weak_map_delete | 239.000 | 174.715 | 251.000 | 358.000 | 237.500 | 238.050 |
| array_for | 12.570 | 24.360 | 20.480 | 24.525 | 12.570 | 12.570 |
| array_for_in | 30.185 | 46.890 | 73.950 | 93.940 | 30.175 | 29.775 |
| array_for_of | 22.065 | 38.925 | 32.820 | 37.955 | 22.025 | 22.015 |
| math_min | 34.900 | 36.685 | 42.050 | 50.400 | 35.150 | 34.890 |
| object_null | 42.990 | 40.630 | 79.600 | 65.775 | 43.050 | 43.600 |
| regexp_ascii | 268.700 | 92.820 | 258.650 | 363.700 | 268.700 | 269.700 |
| regexp_utf16 | 266.100 | 95.255 | 265.550 | 378.100 | 266.100 | 267.900 |
| string_build1 | 41.350 | 21.175 | 40.700 | 129.775 | 41.200 | 38.695 |
| string_build2 | 65.800 | 21.120 | 115.800 | 131.850 | 65.800 | 64.600 |
| string_concat0 | 76.650 | 49.350 | 96.610 | 96.005 | 76.400 | 77.920 |
| string_concat1 | 91.150 | 56.655 | 125.775 | 130.525 | 90.475 | 91.690 |
| string_concat2 | 382.250 | 370.660 | 844.000 | 493.100 | 385.450 | 374.800 |
| string_concat3 | 2472.500 | 2168.035 | 6245.000 | 3091.500 | 2476.500 | 2413.000 |
| string_slice1 | 57.770 | 37.025 | 72.590 | 96.980 | 57.820 | 57.050 |
| string_slice2 | 168.150 | 39.355 | 168.875 | 203.100 | 168.650 | 169.150 |
| string_slice3 | 63.740 | 38.510 | 2581.000 | 83.800 | 63.930 | 63.450 |
| int_to_string | 33.365 | 19.540 | 48.465 | 60.150 | 33.365 | 33.415 |
| int_toString | 51.830 | 33.710 | 70.670 | 83.000 | 51.830 | 52.085 |
| float_to_string | 85.470 | 80.715 | 372.085 | 378.670 | 85.500 | 84.950 |
| float_toString | 104.000 | 85.930 | 396.330 | 400.915 | 104.000 | 105.000 |
| float_toFixed | 174.500 | 204.970 | 173.165 | 184.000 | 174.670 | 173.000 |
| float_toPrecision | 192.000 | 156.050 | 196.000 | 210.335 | 192.000 | 190.670 |
| float_toExponential | 195.330 | 151.465 | 196.000 | 211.665 | 194.670 | 194.335 |
| string_to_int | 50.100 | 25.075 | 127.225 | 128.450 | 49.920 | 51.100 |
| string_to_float | 59.600 | 75.920 | 185.800 | 183.200 | 59.625 | 61.700 |
| bigint64_arith | 47.475 | 50.030 | 51.050 | 79.600 | 47.550 | 47.700 |
| bigint256_arith | 69.800 | 98.840 | 126.450 | 157.000 | 70.000 | 70.700 |

## JetStream-17 body time (ms) ↓

| Workload | Turbo .1 | Node --jitless | Bellard | NG | Density | Turbo .13 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 43.224 | 29.947 | 61.535 | 69.235 | 42.982 | 43.167 |
| Babylon | 70.724 | 47.055 | 91.194 | 97.388 | 71.438 | 71.952 |
| FlightPlanner | 38.389 | 23.925 | 58.337 | 69.557 | 37.663 | 38.388 |
| acorn-wtb | 1821.713 | 1257.008 | 2907.987 | 3075.820 | 1826.379 | 1819.697 |
| async-fs | 115.516 | 82.446 | 340.444 | 257.223 | 115.594 | 115.332 |
| bigint-noble-ed25519 | 170.995 | 241.847 | 216.452 | 278.092 | 171.592 | 171.138 |
| cdjs | 287.578 | 250.651 | 487.574 | 544.529 | 291.697 | 288.076 |
| crypto | 71.484 | 111.684 | 127.925 | 158.850 | 71.544 | 71.569 |
| delta-blue | 118.736 | 99.990 | 174.454 | 190.388 | 116.480 | 117.123 |
| js-tokens | 104.539 | 118.624 | 161.170 | 194.231 | 104.049 | 104.401 |
| json-parse-inspector | 51.516 | 37.949 | 101.664 | 95.097 | 53.382 | 53.225 |
| json-stringify-inspector | 28.551 | 18.262 | 114.346 | 160.147 | 28.835 | 28.611 |
| lazy-collections | 77.178 | 99.794 | 81.173 | 83.664 | 77.483 | 77.136 |
| pdfjs | 183.673 | 139.091 | 306.652 | 357.036 | 183.599 | 184.738 |
| prettier-wtb | 801.606 | 429.624 | 826.310 | 880.096 | 795.129 | 800.527 |
| richards | 141.975 | 143.190 | 218.252 | 236.950 | 142.783 | 141.292 |
| typescript-octane | 2335.968 | 1560.438 | 2633.563 | 2784.636 | 2329.845 | 2322.433 |

## C→JS Root Call Microbenchmark (`nsh_jscall`, ns/call ↓)

Six alternating forward/reverse blocks of [`vm/tools/common/bench/nsh_root_jscall_microbench.c`](../../../tools/common/bench/nsh_root_jscall_microbench.c) under Darwin `THREAD_AFFINITY_POLICY` tag 1 (median of 6 blocks):

| Workload | Turbo .1 (`MACOS_X86_64`) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | Turbo .13 | Stock NG 0.18 | Turbo vs `NO_SL` | Turbo vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0a. `leaf_floor` (C→JS root, non-closure) | **22.20** | 22.20 | 29.70 | 28.90 | 22.10 | 27.95 | +0.0% | 1.26× |
| 0b. `closure_leaf` (C→JS root, captured `k`) | **37.00** | 36.75 | 30.10 | 28.95 | 36.50 | 28.70 | +0.7% | 0.78× |
| 0c. `js_loop_closure_leaf` (JS→JS loop, after 0b) | **27.55** | 27.20 | 44.00 | 43.30 | 27.05 | 54.80 | +1.3% | 1.99× |
| 1. `reactive_thunk` (C→JS root, 2× C + concat) | **204.90** | 252.10 | 204.90 | 203.40 | 209.15 | 324.15 | -18.7% | 1.58× |
| 2. `prop_getter_thunk` (C→JS root, getter + C) | **306.40** | 345.55 | 302.50 | 297.50 | 302.35 | 381.70 | -11.3% | 1.25× |
| 3. `mount_component` (C→JS root, 5× `fclosure`) | **649.25** | 767.55 | 646.35 | 634.65 | 643.10 | 1128.05 | -15.4% | 1.74× |
| **Geomean (all 6)** | **99.06** | 106.88 | 108.12 | 105.69 | 98.19 | 135.77 | -7.3% | **1.37×** |
| **Reactive 1–3 geomean** | **344.15** | 405.88 | 342.17 | 337.38 | 343.89 | 518.72 | -15.2% | **1.51×** |

Full `nsh_jscall` report & raw hashes: [nsh-jscall-macos-x86_64.md](nsh-jscall-macos-x86_64.md) · [nsh-jscall-macos-x86_64.json](nsh-jscall-macos-x86_64.json)

## Methods

- Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` (`x86_64`), bare metal idle host under `caffeinate -ims`, every measured child process tagged with Darwin `THREAD_AFFINITY_POLICY` tag 1 (`affinity_cpu = "darwin-thread-affinity-tag-1"`).
- V8-v7: four alternating forward/reverse blocks of the pinned V8-v7 suite (`89e18f55`) with monotonic `performance.now()` timing and full-precision score medians.
- micro56 + `sort_bench`: six alternating forward/reverse blocks of the shared QuickJS-NG `tests/microbench.js` harness with unified monotonic microsecond clocks.
- JetStream-17: one full compatibility verification pass (102/102 cross-engine fingerprints) followed by two alternating forward/reverse bench blocks (`1 cold + 1 warmup + 2 timed body iterations`), verifying identical cross-engine fingerprints and native assertions on all 17 workloads. `OfflineAssembler` remains excluded from JetStream-17 by repository convention.
- `nsh_jscall`: six alternating forward/reverse blocks of `nsh_root_jscall_microbench.c` linked against each peer's `-O3 -DNDEBUG` static `libqjs.a`, comparing default `MACOS_X86_64`, `QJS_DISABLE_STRAIGHTLINE_FILTER=1`, `QJS_DISABLE_MIN_CALL_FRAME=1`, `PORTABLE`, `v0.17.0-turbo.13` (`a5fc8c6d`), and Stock QuickJS-NG `0.18.0` (`d7215b0ad3`).
- Memory: Darwin `/usr/bin/time -l` `maximum resident set size` (bytes / 1024 → KiB).
- Bellard QuickJS `2026-06-04` was built with `-O3 -DNDEBUG`; Node `v26.4.0` ran with `--jitless`.
## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | fedd99a0 | b15add920d7ff5a9bae2e448f5ae2bcbfc844091eb8257c9e3968a41d3d7c1c1 |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 1432105029f8d775099d434ad3da2835fbd77cd3907bab37c36163e889f25802 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | fedd99a0 | b15add920d7ff5a9bae2e448f5ae2bcbfc844091eb8257c9e3968a41d3d7c1c1 |
| QuickJS-Turbo (0.17.0-turbo.13) | a5fc8c6d | e7009be66f7caf991f9845395b705739db2ce62e6b72614610c1dcd693077cce |
| QuickJS-Turbo (0.18.0-turbo.1) (`nsh_jscall`) | fedd99a0 | 1d0be02582edf77bda91743bf46a7301f606f2146de6c4cc49c920f3cd51870f |
| QuickJS-Turbo (0.18.0-turbo.1 portable) (`nsh_jscall`) | fedd99a0 | a9ad935dcc7804389910a083373623cfd7d4758a67212ed3ea46a26f43c7c941 |
| QuickJS-Turbo (0.17.0-turbo.13) (`nsh_jscall`) | a5fc8c6d | 425e38f8a96c806ff4be42b2b2a7d3c1455f24412134da821a67ba7ef6bd4c9c |
| QuickJS-NG 0.18.0 (`nsh_jscall`) | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 4df82e73cacd6cc485cefd289fb65594a13fb57133a513bd7b3049f9c03d2fb0 |

[Raw runs, inputs and validation fingerprints](macos-x86_64.json) · [nsh_jscall report](nsh-jscall-macos-x86_64.md) · [nsh_jscall raw](nsh-jscall-macos-x86_64.json)
