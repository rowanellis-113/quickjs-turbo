# Intel Mac benchmarks for PR #56

On December 19, 2026, [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c2cbcdfe07cf125e3e3b65827fa5fba29) scored **1.63% lower on V8-v7** than turbo.3 on the same Mac. JetStream-17 body time fell 0.90% and micro56 latency fell 0.10%. Median peak RSS during V8-v7 fell from 195.1 to 184.5 MiB.

The comparison covers all engine changes since the [turbo.3 measurement](../turbo.3/macos-x86_64.md) at `0a7deeb4`. It cannot isolate the effect of [PR #56](https://github.com/rowanellis-113/quickjs-turbo/pull/56). The [Apple M1 study](macos-arm64-pr56.md) also covers npm 100, which this Intel run omitted.

[81 workloads](macos-x86_64-pr56.csv) · [All 396 launches and hashes](macos-x86_64-pr56.json) · [NSH root `JS_Call`](nsh-jscall-macos-x86_64-pr56.md)

## Same-host results

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (PR56-803b431c) | 2,087.1 | 44.43 | 143.27 | 184.5 |
| Node v26.4.0 --jitless | 2,200.3 | 43.20 | 121.33 | 386.0 |
| Bellard QuickJS 2026-06-04 | 1,205.2 | 72.91 | 231.74 | 164.3 |
| QuickJS-NG 0.18.0 | 1,027.3 | 78.29 | 255.54 | 171.0 |
| QuickJS-Turbo (PR56-803b431c density) | 2,110.7 | 44.49 | 143.88 | 186.5 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,121.6 | 44.47 | 144.58 | 195.1 |

## Sorting, cold starts and memory

| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | JetStream median peak MiB | typescript-octane peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (PR56-803b431c) | 0.800 | 41.403 | 146.514 | 11.049 | 160.23 |
| Node v26.4.0 --jitless | 1.060 | 40.476 | 131.715 | 73.182 | 267.54 |
| Bellard QuickJS 2026-06-04 | 2.570 | 68.752 | 235.090 | 13.412 | 130.80 |
| QuickJS-NG 0.18.0 | 2.930 | 73.909 | 258.487 | 13.523 | 134.91 |
| QuickJS-Turbo (PR56-803b431c density) | 0.800 | 41.458 | 147.778 | 12.533 | 166.89 |
| QuickJS-Turbo (0.18.0-turbo.3) | 0.820 | 41.462 | 147.810 | 12.750 | 167.02 |

## Interpreting the scores

The candidate won 1 of 8 V8-v7 cases, 12 of 17 JetStream cases and 32 of 56 microbenchmarks against turbo.3. Richards showed the largest V8-v7 drop, from 1,235.2 to 1,144.7. The first candidate run scored 1,995.9 overall. All four runs contribute to the median. Even the highest candidate score was below the lowest turbo.3 score in this session.

The candidate reached 94.9% of Node's `--jitless` V8-v7 score and 2.03× the score of stock QuickJS-NG. It completed all 17 JetStream bodies faster than both stock QuickJS-NG and Bellard QuickJS.

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (PR56-803b431c) | 1,995.9, 2,103.6, 2,083.1, 2,091.0 | 44.38–44.46 |
| Node v26.4.0 --jitless | 2,200.1, 2,200.5, 2,198.6, 2,200.6 | 43.14–43.46 |
| Bellard QuickJS 2026-06-04 | 1,195.9, 1,206.2, 1,204.1, 1,213.4 | 72.89–73.00 |
| QuickJS-NG 0.18.0 | 1,024.9, 1,027.5, 1,027.9, 1,027.1 | 78.13–78.71 |
| QuickJS-Turbo (PR56-803b431c density) | 2,092.5, 2,112.9, 2,116.6, 2,108.4 | 44.41–44.64 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,112.7, 2,124.1, 2,119.2, 2,124.1 | 44.44–44.53 |

## Measurement details

The host was a MacBookPro14,1 with an Intel Core i5-7360U, macOS 13.7.8 and Apple Clang 15.0. The [Intel macOS runner](../../../tools/x86/macos/bench_macos.py) ran one process at a time with Darwin thread affinity tag 1. The engine order reversed between blocks. Density used the same candidate binary with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`.

- V8-v7 used four blocks. The suite score and each workload score are medians of their respective observations.
- micro56 used six blocks and the geometric mean of the 56 case medians. The sort result has a different unit and appears separately.
- JetStream ran 102 compatibility checks and 204 timed launches. All matched the expected checks. Each launch timed two body iterations after warmup. The suite takes the geometric mean of the 17 case medians across two blocks.
- NSH used 30 launches across five configurations. The [separate report](nsh-jscall-macos-x86_64-pr56.md) describes the six cases.
- Darwin `/usr/bin/time -l` recorded peak resident memory. The table reports medians across blocks, then across workloads for JetStream. Cold times and steady-state body times remain separate.

We stopped an earlier run after the four unchanged V8-v7 controls scored 12.7–14.4% below their historical medians. We reran the full suite with application scheduling and remote video capture stopped. In this run the same four controls were within 0.9% of their historical scores. Only the completed run appears here.

## V8-v7 scores ↑

| Workload | PR56-803b431c | Node --jitless | Bellard | NG | Density | Turbo .3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1144.662 | 1222.016 | 809.469 | 740.414 | 1249.413 | 1235.215 |
| DeltaBlue | 1124.532 | 1345.496 | 755.087 | 691.102 | 1124.155 | 1131.530 |
| Crypto | 1646.829 | 1088.995 | 948.326 | 764.515 | 1673.890 | 1672.315 |
| RayTrace | 2764.528 | 3153.424 | 1509.771 | 1214.001 | 2725.889 | 2781.505 |
| EarleyBoyer | 2775.803 | 4961.336 | 1997.586 | 1767.815 | 2781.932 | 2770.514 |
| RegExp | 1791.286 | 2598.473 | 371.117 | 299.700 | 1794.006 | 1816.721 |
| Splay | 4204.689 | 5287.045 | 3276.246 | 2772.017 | 4194.696 | 4226.137 |
| NavierStokes | 2966.063 | 1429.368 | 2086.208 | 1762.863 | 2946.356 | 2970.320 |

## micro56 latency (ns/op) ↓

| Workload | PR56-803b431c | Node --jitless | Bellard | NG | Density | Turbo .3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 8.640 | 11.705 | 19.490 | 19.400 | 8.640 | 8.640 |
| date_now | 65.050 | 77.210 | 78.120 | 87.650 | 67.250 | 65.275 |
| prop_read | 7.950 | 11.730 | 15.495 | 14.690 | 7.945 | 7.950 |
| prop_write | 7.590 | 9.590 | 19.690 | 21.155 | 7.590 | 7.590 |
| prop_create | 31.200 | 16.555 | 77.750 | 94.500 | 30.630 | 31.915 |
| prop_delete | 102.000 | 81.650 | 118.500 | 132.000 | 102.100 | 100.200 |
| array_read | 7.090 | 16.520 | 11.560 | 14.350 | 7.080 | 7.070 |
| array_write | 7.270 | 13.450 | 9.830 | 9.060 | 7.270 | 7.270 |
| array_prop_create | 16.620 | 24.475 | 18.750 | 19.345 | 16.645 | 16.845 |
| array_length_decr | 19.745 | 57.015 | 34.400 | 38.470 | 19.740 | 19.740 |
| array_hole_length_decr | 21.600 | 57.145 | 47.130 | 51.640 | 21.605 | 21.625 |
| array_push | 44.220 | 33.715 | 49.130 | 56.640 | 42.870 | 44.640 |
| array_pop | 59.310 | 61.100 | 94.920 | 111.200 | 57.930 | 59.280 |
| typed_array_read | 6.600 | 18.050 | 14.970 | 16.250 | 6.610 | 6.570 |
| typed_array_write | 8.050 | 15.080 | 13.495 | 15.100 | 8.050 | 8.050 |
| global_read | 7.245 | 9.000 | 10.710 | 14.015 | 7.240 | 7.240 |
| global_write | 7.170 | 7.120 | 11.550 | 16.235 | 7.180 | 7.175 |
| global_write_strict | 7.180 | 7.115 | 11.550 | 16.315 | 7.175 | 7.170 |
| local_destruct | 36.375 | 28.355 | 40.585 | 49.000 | 36.330 | 35.750 |
| global_destruct | 49.940 | 43.885 | 55.250 | 69.190 | 50.000 | 49.130 |
| global_destruct_strict | 49.875 | 43.890 | 55.280 | 69.190 | 50.000 | 49.115 |
| func_call | 17.575 | 29.165 | 35.150 | 36.750 | 17.700 | 17.575 |
| closure_var | 27.755 | 29.065 | 39.000 | 39.915 | 27.730 | 27.775 |
| int_arith | 13.400 | 19.020 | 19.270 | 19.850 | 13.400 | 13.400 |
| float_arith | 16.450 | 31.350 | 23.700 | 32.900 | 16.450 | 16.450 |
| map_set | 194.500 | 137.115 | 286.900 | 325.250 | 194.450 | 194.500 |
| map_delete | 254.000 | 146.195 | 294.000 | 324.500 | 254.000 | 260.000 |
| weak_map_set | 100.175 | 89.230 | 108.800 | 203.150 | 98.275 | 95.550 |
| weak_map_delete | 239.000 | 175.740 | 252.000 | 357.250 | 238.500 | 240.000 |
| array_for | 12.560 | 24.350 | 20.480 | 24.530 | 12.560 | 12.560 |
| array_for_in | 27.770 | 47.290 | 73.930 | 94.755 | 27.710 | 27.425 |
| array_for_of | 21.540 | 38.920 | 32.820 | 37.975 | 21.775 | 21.470 |
| math_min | 35.160 | 36.695 | 42.400 | 50.800 | 35.225 | 35.100 |
| object_null | 44.080 | 40.360 | 79.450 | 65.450 | 43.985 | 43.880 |
| regexp_ascii | 274.050 | 92.880 | 259.100 | 361.850 | 273.700 | 271.300 |
| regexp_utf16 | 275.200 | 95.430 | 265.900 | 376.250 | 274.400 | 268.200 |
| string_build1 | 37.815 | 21.230 | 40.600 | 130.375 | 37.795 | 37.860 |
| string_build2 | 65.400 | 21.090 | 115.850 | 132.075 | 65.200 | 65.200 |
| string_concat0 | 75.495 | 49.225 | 97.380 | 94.790 | 75.730 | 76.070 |
| string_concat1 | 89.645 | 56.665 | 128.725 | 130.175 | 97.550 | 89.750 |
| string_concat2 | 355.450 | 370.305 | 844.100 | 488.900 | 357.400 | 373.450 |
| string_concat3 | 2272.000 | 2166.005 | 6240.000 | 3059.000 | 2272.500 | 2409.000 |
| string_slice1 | 58.250 | 36.985 | 72.850 | 90.860 | 56.770 | 56.750 |
| string_slice2 | 170.300 | 39.320 | 168.925 | 195.375 | 171.150 | 165.900 |
| string_slice3 | 62.440 | 38.405 | 2590.000 | 80.970 | 64.710 | 62.570 |
| int_to_string | 33.830 | 19.440 | 48.365 | 60.000 | 34.000 | 33.670 |
| int_toString | 52.500 | 34.470 | 71.000 | 85.330 | 52.670 | 52.170 |
| float_to_string | 84.000 | 80.670 | 372.170 | 378.750 | 84.270 | 87.070 |
| float_toString | 104.500 | 86.285 | 396.000 | 401.000 | 104.770 | 108.100 |
| float_toFixed | 175.265 | 205.385 | 171.750 | 184.670 | 175.250 | 174.415 |
| float_toPrecision | 191.330 | 156.845 | 196.000 | 211.000 | 191.330 | 191.330 |
| float_toExponential | 195.330 | 152.315 | 196.000 | 211.330 | 195.330 | 194.670 |
| string_to_int | 50.200 | 25.125 | 127.000 | 128.750 | 50.455 | 50.200 |
| string_to_float | 60.400 | 75.845 | 185.800 | 183.200 | 60.225 | 61.950 |
| bigint64_arith | 48.700 | 50.105 | 51.030 | 79.400 | 48.800 | 49.400 |
| bigint256_arith | 70.800 | 98.960 | 126.100 | 157.250 | 70.700 | 71.100 |

## JetStream-17 body time (ms) ↓

| Workload | PR56-803b431c | Node --jitless | Bellard | NG | Density | Turbo .3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 38.805 | 29.773 | 61.368 | 68.792 | 39.202 | 38.442 |
| Babylon | 71.014 | 47.777 | 91.438 | 98.378 | 73.379 | 72.150 |
| FlightPlanner | 38.982 | 24.111 | 59.117 | 70.209 | 39.010 | 39.323 |
| acorn-wtb | 1804.650 | 1248.879 | 2895.286 | 3048.155 | 1814.471 | 1813.852 |
| async-fs | 113.209 | 81.959 | 339.473 | 254.226 | 114.065 | 123.730 |
| bigint-noble-ed25519 | 170.285 | 243.540 | 212.270 | 277.438 | 171.436 | 171.715 |
| cdjs | 287.481 | 249.241 | 482.420 | 537.617 | 283.847 | 284.803 |
| crypto | 71.780 | 111.498 | 127.528 | 158.420 | 72.629 | 71.824 |
| delta-blue | 115.439 | 98.256 | 173.684 | 191.298 | 117.518 | 116.063 |
| js-tokens | 104.672 | 118.729 | 162.785 | 195.097 | 104.225 | 103.325 |
| json-parse-inspector | 52.951 | 37.193 | 103.052 | 93.199 | 52.329 | 55.066 |
| json-stringify-inspector | 27.338 | 18.679 | 113.539 | 161.463 | 27.171 | 28.027 |
| lazy-collections | 74.667 | 102.833 | 79.417 | 84.185 | 75.294 | 73.407 |
| pdfjs | 178.948 | 136.887 | 304.338 | 354.187 | 179.057 | 180.037 |
| prettier-wtb | 762.886 | 440.680 | 816.010 | 881.309 | 770.005 | 761.650 |
| richards | 141.700 | 144.534 | 219.843 | 237.058 | 140.598 | 141.789 |
| typescript-octane | 2318.320 | 1550.773 | 2624.319 | 2775.397 | 2326.994 | 2320.930 |

## Executables

| Configuration | Source or version | SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (PR56-803b431c) | 803b431c2cbcdfe07cf125e3e3b65827fa5fba29 | afaa73b657b18e91578b7e8fe390076fedce72d353dd0ace3e686e0c3a94d66e |
| Node v26.4.0 --jitless | v26.4.0 | 36f5b3398df70c748daeea902a28be4b8c5d163379c1979d050e8e802c37c225 |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | 9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916 |
| QuickJS-NG 0.18.0 | d7215b0ad3fc2c562e8317fd9bca058fd4863804 | 1432105029f8d775099d434ad3da2835fbd77cd3907bab37c36163e889f25802 |
| QuickJS-Turbo (PR56-803b431c density) | 803b431c2cbcdfe07cf125e3e3b65827fa5fba29 | afaa73b657b18e91578b7e8fe390076fedce72d353dd0ace3e686e0c3a94d66e |
| QuickJS-Turbo (0.18.0-turbo.3) | 0a7deeb4b489b8c24c43a8ec52fd084201b88847 | 5c21dc3ab6e0ebd1b2c1fbae570890a98d40df46ebe82205035fe5e514eb7bf1 |
