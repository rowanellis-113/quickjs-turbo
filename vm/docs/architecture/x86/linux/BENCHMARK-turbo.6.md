# v0.17.0-turbo.6 on Linux x86-64

On V8-v7, turbo.6 reached **97.6% of Node v24.13.0 --jitless** and **1.69× Bellard QuickJS 2026-06-04**. Turbo completed **6/17** JetStream workloads faster than Node and **16/17** faster than Bellard. Median JetStream peak RSS was **10.1 MiB** for Turbo and **80.0 MiB** for Node.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.6) | 2,342.2 | 39.51 | 132.09 | 156.7 |
| `Node v24.13.0 --jitless` | 2,400.5 | 37.90 | 115.74 | 462.5 |
| Bellard QuickJS 2026-06-04 | 1,384.0 | 60.03 | 196.59 | 146.0 |
| QuickJS-NG 0.17.0 | 1,169.7 | 62.59 | 219.20 | 154.5 |
| QuickJS-Turbo (turbo.6 density) | 2,384.7 | 39.42 | 131.06 | 156.5 |
| QuickJS-Turbo (turbo.5) | 2,365.0 | 39.67 | 129.80 | 156.7 |

## Workload and memory details

Density uses the turbo.6 executable. The turbo.5 column shows the previous release remeasured on the same host in this session.

| Engine | sort_bench (sum_us) ↓ | Legacy micro57 index ↓ | JetStream-17 cold ms ↓ | JetStream-17 median peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.6) | 0.710 | 36.820 | 131.31 | 10.11 |
| `Node v24.13.0 --jitless` | 0.710 | 35.346 | 124.31 | 79.98 |
| Bellard QuickJS 2026-06-04 | 1.820 | 56.455 | 200.34 | 9.17 |
| QuickJS-NG 0.17.0 | 1.730 | 58.768 | 224.10 | 9.28 |
| QuickJS-Turbo (turbo.6 density) | 0.710 | 36.735 | 131.79 | 9.88 |
| QuickJS-Turbo (turbo.5) | 0.710 | 36.963 | 132.02 | 10.24 |

## Run-to-run variation

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.6) | 2,294.0, 2,371.4, 2,313.0, 2,391.9 | 39.40–39.57 |
| `Node v24.13.0 --jitless` | 2,392.5, 2,401.3, 2,404.3, 2,399.7 | 37.84–37.91 |
| Bellard QuickJS 2026-06-04 | 1,386.1, 1,340.4, 1,386.4, 1,382.0 | 59.82–60.14 |
| QuickJS-NG 0.17.0 | 1,169.6, 1,165.2, 1,169.8, 1,186.9 | 62.36–62.79 |
| QuickJS-Turbo (turbo.6 density) | 2,422.2, 2,389.8, 2,379.7, 2,372.9 | 38.87–39.64 |
| QuickJS-Turbo (turbo.5) | 2,366.9, 2,366.5, 2,342.4, 2,363.5 | 39.53–39.75 |

Against the previous release in this session, turbo.6 changed by -0.96% in V8-v7 score, -0.39% in micro56 latency and +1.76% in JetStream-17 body time.

## V8-v7 subtests

| Score ↑ | Turbo .6 | Node --jitless | Bellard | NG | Turbo density | Turbo .5 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,442.9 | 1,329.2 | 980.1 | 733.1 | 1,430.9 | 1,389.8 |
| DeltaBlue | 1,402.0 | 1,522.1 | 952.9 | 807.7 | 1,390.8 | 1,382.1 |
| Crypto | 1,684.2 | 1,183.2 | 953.6 | 902.5 | 1,673.6 | 1,700.4 |
| RayTrace | 3,201.5 | 3,465.1 | 1,681.2 | 1,400.2 | 3,185.8 | 3,226.9 |
| EarleyBoyer | 3,119.4 | 5,638.5 | 2,325.0 | 1,982.5 | 3,152.9 | 3,125.2 |
| RegExp | 2,193.4 | 3,456.5 | 438.3 | 376.2 | 2,181.6 | 2,179.5 |
| Splay | 4,259.9 | 3,810.9 | 3,760.3 | 3,262.5 | 4,549.1 | 4,418.2 |
| NavierStokes | 3,235.5 | 1,776.6 | 2,229.7 | 2,035.6 | 3,345.7 | 3,262.1 |

## JetStream-17 workloads

| Body (ms) ↓ | Turbo .6 | Node --jitless | Bellard | NG | Turbo density | Turbo .5 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Air | 42.76 | 25.82 | 50.29 | 58.16 | 43.01 | 41.48 |
| Babylon | 65.41 | 49.29 | 80.64 | 93.64 | 66.96 | 67.59 |
| FlightPlanner | 34.87 | 21.76 | 51.89 | 60.84 | 34.87 | 34.46 |
| acorn-wtb | 1697.34 | 1230.04 | 2537.64 | 2678.00 | 1673.48 | 1700.96 |
| async-fs | 109.03 | 72.11 | 294.61 | 220.59 | 108.80 | 108.64 |
| bigint-noble-ed25519 | 159.88 | 189.22 | 185.13 | 248.01 | 161.19 | 162.30 |
| cdjs | 248.93 | 228.53 | 402.24 | 483.73 | 247.08 | 245.75 |
| crypto | 69.22 | 102.75 | 133.01 | 133.73 | 70.74 | 69.59 |
| delta-blue | 98.16 | 93.08 | 137.60 | 163.01 | 105.37 | 94.03 |
| js-tokens | 122.49 | 100.18 | 144.88 | 165.18 | 120.64 | 118.76 |
| json-parse-inspector | 38.53 | 42.62 | 76.71 | 73.70 | 38.55 | 37.79 |
| json-stringify-inspector | 23.64 | 24.66 | 86.85 | 109.43 | 18.74 | 18.79 |
| lazy-collections | 64.45 | 101.54 | 66.01 | 69.32 | 64.06 | 64.37 |
| pdfjs | 169.53 | 128.04 | 260.30 | 284.79 | 163.59 | 169.68 |
| prettier-wtb | 763.05 | 408.01 | 709.58 | 786.70 | 762.88 | 764.22 |
| richards | 121.99 | 137.51 | 170.14 | 232.93 | 122.45 | 123.09 |
| typescript-octane | 2048.44 | 1537.86 | 2279.43 | 2523.71 | 2143.63 | 2088.68 |

<details>
<summary>All 56 microbenchmarks and the separate sorting result</summary>

| Case (ns/op) ↓ | Turbo .6 | Node --jitless | Bellard | NG | Turbo density | Turbo .5 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| empty_loop | 5.51 | 7.91 | 12.87 | 12.48 | 5.52 | 5.52 |
| date_now | 52.74 | 64.26 | 62.62 | 73.56 | 53.17 | 53.44 |
| prop_read | 5.66 | 8.39 | 12.80 | 18.41 | 5.66 | 5.65 |
| prop_write | 5.75 | 6.42 | 9.02 | 12.07 | 5.76 | 5.74 |
| prop_create | 40.94 | 12.68 | 62.34 | 77.16 | 41.02 | 41.09 |
| prop_delete | 127.78 | 79.39 | 84.87 | 101.68 | 126.78 | 128.66 |
| array_read | 5.50 | 13.33 | 8.70 | 12.11 | 5.51 | 5.51 |
| array_write | 4.47 | 10.73 | 8.00 | 7.95 | 4.48 | 4.50 |
| array_prop_create | 11.55 | 27.27 | 13.50 | 13.20 | 10.68 | 11.57 |
| array_length_decr | 19.65 | 48.51 | 23.12 | 25.16 | 19.77 | 19.88 |
| array_hole_length_decr | 21.07 | 48.56 | 31.09 | 38.22 | 20.94 | 21.12 |
| array_push | 32.33 | 32.61 | 56.45 | 44.14 | 31.75 | 32.58 |
| array_pop | 42.13 | 62.50 | 71.23 | 81.61 | 40.77 | 42.22 |
| typed_array_read | 5.36 | 13.66 | 10.81 | 15.12 | 5.37 | 5.37 |
| typed_array_write | 4.85 | 11.72 | 10.21 | 11.82 | 4.84 | 4.83 |
| global_read | 7.44 | 6.57 | 6.81 | 17.98 | 7.44 | 7.47 |
| global_write | 6.57 | 5.74 | 8.63 | 19.48 | 6.57 | 6.58 |
| global_write_strict | 6.57 | 5.75 | 8.62 | 19.49 | 6.58 | 6.58 |
| local_destruct | 36.47 | 28.12 | 34.26 | 43.01 | 36.78 | 37.59 |
| global_destruct | 55.95 | 40.48 | 50.64 | 65.55 | 56.19 | 57.95 |
| global_destruct_strict | 56.06 | 40.41 | 50.62 | 65.39 | 56.36 | 57.84 |
| func_call | 16.23 | 26.05 | 30.28 | 27.09 | 16.34 | 16.27 |
| closure_var | 20.84 | 29.73 | 26.09 | 28.48 | 20.92 | 20.84 |
| int_arith | 9.65 | 14.66 | 34.24 | 11.79 | 9.65 | 9.64 |
| float_arith | 13.64 | 26.66 | 32.60 | 26.46 | 13.70 | 13.64 |
| map_set | 183.56 | 128.38 | 238.10 | 265.70 | 183.25 | 182.24 |
| map_delete | 227.81 | 131.60 | 239.91 | 272.31 | 231.23 | 229.33 |
| weak_map_set | 75.66 | 70.05 | 79.83 | 148.84 | 75.86 | 75.84 |
| weak_map_delete | 201.87 | 151.95 | 213.33 | 277.06 | 202.26 | 202.60 |
| array_for | 8.51 | 20.55 | 12.83 | 14.98 | 8.52 | 8.54 |
| array_for_in | 107.03 | 38.53 | 65.67 | 76.77 | 105.59 | 107.00 |
| array_for_of | 19.19 | 36.52 | 25.74 | 25.36 | 19.21 | 19.31 |
| math_min | 34.95 | 35.78 | 34.27 | 53.21 | 35.59 | 34.84 |
| object_null | 73.32 | 35.09 | 64.09 | 52.64 | 71.95 | 73.31 |
| regexp_ascii | 230.74 | 76.15 | 262.47 | 300.32 | 232.18 | 228.15 |
| regexp_utf16 | 227.51 | 72.71 | 270.20 | 303.56 | 228.61 | 228.43 |
| string_build1 | 35.12 | 22.59 | 41.48 | 78.25 | 34.67 | 35.13 |
| string_build2 | 47.25 | 22.36 | 70.11 | 76.02 | 46.91 | 47.27 |
| string_concat0 | 51.67 | 43.95 | 71.11 | 80.34 | 51.66 | 51.59 |
| string_concat1 | 84.96 | 50.45 | 100.25 | 106.69 | 84.25 | 84.23 |
| string_concat2 | 291.15 | 267.43 | 662.15 | 366.11 | 293.70 | 292.18 |
| string_concat3 | 1844.74 | 1588.11 | 4489.70 | 2076.38 | 1843.17 | 1842.28 |
| string_slice1 | 62.40 | 36.30 | 76.38 | 72.22 | 62.80 | 62.06 |
| string_slice2 | 121.86 | 37.28 | 147.73 | 124.81 | 121.66 | 124.11 |
| string_slice3 | 56.12 | 35.58 | 1207.56 | 66.17 | 56.12 | 56.12 |
| int_to_string | 35.13 | 18.85 | 49.92 | 48.70 | 34.94 | 35.09 |
| int_toString | 49.09 | 35.66 | 63.27 | 62.62 | 48.73 | 49.17 |
| float_to_string | 76.48 | 103.50 | 339.06 | 322.90 | 76.78 | 77.07 |
| float_toString | 88.55 | 98.56 | 345.24 | 347.00 | 88.16 | 90.69 |
| float_toFixed | 134.91 | 141.31 | 154.29 | 143.57 | 134.71 | 135.01 |
| float_toPrecision | 150.53 | 126.79 | 166.37 | 162.64 | 152.11 | 152.47 |
| float_toExponential | 153.49 | 134.00 | 166.38 | 164.93 | 152.88 | 154.56 |
| string_to_int | 46.86 | 22.39 | 109.41 | 120.30 | 46.47 | 47.28 |
| string_to_float | 57.64 | 65.88 | 170.14 | 152.42 | 57.73 | 57.61 |
| bigint64_arith | 45.17 | 48.46 | 63.34 | 68.16 | 44.13 | 44.61 |
| bigint256_arith | 69.53 | 104.16 | 129.81 | 124.45 | 68.77 | 69.78 |
| sort_bench (sum_us) | 0.710 | 0.710 | 1.820 | 1.730 | 0.710 | 0.710 |

</details>

## Method

All six configurations ran serially on logical CPU 2 of an AMD Ryzen 3 3300X under Ubuntu 24.04 / WSL2 with normal ASLR. Every launch used a fresh process. Each suite alternated its full forward list with its exact reverse. Density reused the default executable with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`. Node received `--jitless` on every launch. Both Turbo builds used the Linux native interpreter with the debugger disabled. Turbo and stock NG used GCC 13.3 Release (`-O3 -DNDEBUG`). Bellard used its upstream Makefile (`-O2`). Node used its official Linux x64 binary.

- **V8-v7** used four runs per configuration. The original eight programs kept their warmup, wall-clock calibration loop and minimum iteration count. In each measurement window the host recorded monotonic elapsed milliseconds with `performance.now()` and used that duration for the same executed iterations. Scores retained full precision before taking medians. Overall score and subtest medians were calculated independently. RSS is median process peak RSS from GNU time. [Pinned V8 benchmark sources](https://github.com/v8/v8/tree/89e18f5599cb4cd462cb1ed324addd7388fb4d60/benchmarks)
- **micro56** used six runs per configuration. All shells ran the same classic-script adaptation of NG `tests/microbench.js`. The host supplied script arguments, removed the two shell-specific module imports, and selected `performance.now() * 1000` for monotonic microseconds. The 57 test bodies and their adaptive calibration were preserved. Micro56 is the geometric mean of the 56 per-case medians in ns/op. Sorting has its own upstream sum_us unit. The legacy micro57 index is reported separately. [Pinned microbench source](https://github.com/quickjs-ng/quickjs/blob/7b5f588e0f9b643e2996f291bfc861abeaceddc2/tests/microbench.js)
- **JetStream-17** used the nine selected workloads in `jetstream10.json` (excluding OfflineAssembler) plus all eight in `jetstream-extra8.json`. The 103 input files matched their manifest digests. All 102 engine/workload combinations completed a compatibility pass. Each of two reversed measurement blocks used a cold iteration, a warmup iteration and two timed body iterations. Per-workload body time is the median of the two block means. The suite reports their geometric mean. Peak RSS came from the engine process at its measurement barrier, before validation. The memory column reports the median of the 17 workload medians. Timing excludes checks, which matched across engines in each phase. These numbers describe the selected subset. [Pinned JetStream sources](https://github.com/WebKit/JetStream/tree/06785cf861ac44855f168cbbe829278c2802e6de)

## Images and raw measurements

| Engine | Source revision or distribution | Executable SHA-256 |
| --- | ---: | ---: |
| QuickJS-Turbo (turbo.6) | 3eb7997a72d84986ae38f706ed804a560c5b2cbd | `45729e1bd2020b56941cf99844bd89fccce2d76f1da956e8528027654929c6d0` |
| `Node v24.13.0 --jitless` | v24.13.0 | `53fb205ae78805130177e24bcb459a69a1518c8d98f8965f31d85aae7ea840fc` |
| Bellard QuickJS 2026-06-04 | 2026-06-04 | `e38b3b1a20bc7179ed3326216644870a741e7d4a0cc0ae41d68b34dbd26a57c0` |
| QuickJS-NG 0.17.0 | 7b5f588e0f9b643e2996f291bfc861abeaceddc2 | `097820648e86d0ccb2c8ec28c5f69012e1db5dcbb14957c992d7ffb485a156a2` |
| QuickJS-Turbo (turbo.5) | f48185a0f7a7f0d59c643ba177a278c4d92794d2 | `bf449d14e928e372744e7a8cb78e87767f9918163098e54a6671d1cf2ce6edaf` |

[Raw V8-v7 scores, microbench measurements, JetStream body samples, validation fingerprints and workload hashes](benchmarks/v0.17.0-turbo.6-peers.json). The earlier [three-image release check](benchmarks/v0.17.0-turbo.6.json) used a different microbench clock and is archived separately.
