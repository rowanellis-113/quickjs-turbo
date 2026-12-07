# Linux x86-64 6-Engine Benchmark Review (`v0.17.0-turbo.4`, 2026-11-28)

> For the latest `v0.17.0-turbo.10` same-host peer comparison, see [linux-x86_64.md](../../../benchmarks/turbo.10/linux-x86_64.md).

Simultaneous 6-engine comparison on the Reference Linux x86-64 Host (AMD Ryzen 3 3300X, Ubuntu 24.04 / WSL2, GCC 13.3, CPU 2 serial, normal ASLR) comparing Stock QuickJS-NG `0.17.0` (`7b5f588e0f`), Bellard QuickJS `2026-06-04` (`-O2`), `v0.17.0-turbo.3` (`turbo3_def`), `v0.17.0-turbo.4` (Default & Density `tail=OFF, w=16`), and Node.js `v24.13.0 --jitless`.

- **Measured `v0.17.0-turbo.4` (`6ed860a`) Linux binary SHA-256**: `d039a99a9b8d801d29b9c6dd51780d7ca06a969082c660a19545c6bd43f13015`

## 1. Official V8-v7 (4 Balanced ABBA Rounds, Monotonic Clock) ↑

Recomputed from `performance.now()` on identical iterations to eliminate WSL2 periodic wall-clock backward jumps:

| Case | Stock NG 0.17 | Bellard 26.06 | Turbo t.3 | Turbo t.4 | Node `--jitless` | T4/NG | T4/Bel | T4/T3 | T4/V8 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 705.06 | 959.98 | 1,316.02 | 1,280.30 | 1,231.48 | 1.82× | 1.33× | 0.97× | 104.0% |
| DeltaBlue | 762.05 | 902.83 | 1,239.97 | 1,252.21 | 1,399.52 | 1.64× | 1.39× | 1.01× | 89.5% |
| Crypto | 863.65 | 1,069.71 | 1,401.82 | 1,582.71 | 1,110.05 | 1.83× | 1.48× | 1.13× | 142.6% |
| RayTrace | 1,372.07 | 1,621.25 | 1,852.98 | 2,830.64 | 3,241.18 | 2.06× | 1.75× | 1.53× | 87.3% |
| EarleyBoyer | 1,862.81 | 2,281.89 | 2,659.91 | 2,833.64 | 5,305.60 | 1.52× | 1.24× | 1.07× | 53.4% |
| RegExp | 363.36 | 414.02 | 1,665.91 | 2,059.61 | 3,080.26 | 5.67× | 4.97× | 1.24× | 66.9% |
| Splay | 2,967.81 | 3,190.12 | 3,551.73 | 3,812.04 | 3,102.76 | 1.28× | 1.19× | 1.07× | 122.9% |
| NavierStokes | 1,962.36 | 2,415.63 | 2,694.91 | 2,967.05 | 1,619.55 | 1.51× | 1.23× | 1.10× | 183.2% |
| **Overall (Def)** | **1,109.03** | **1,348.01** | **1,913.11** | **2,159.80** | **2,177.85** | **1.95×** | **1.60×** | **1.13×** | **99.2%** |
| Overall (Dens) | — | — | — | **2,180.93** | — | 1.97× | 1.62× | 1.14× | 100.1% |
| Peak RSS KiB | 159,154 | 150,358 | 161,120 | 161,222 | 473,904 | — | — | — | 2.94× lower |

*(Raw monotonic rounds: `turbo4_def` `[2167.03, 2192.57, 2107.26, 2152.57]`; `turbo4_dens` `[2191.99, 2199.56, 2169.88, 2127.13]`; `node_jitless` `[2198.05, 2157.66, 2246.96, 2120.55]`.)*

## 2. `micro56` + `sort_bench` + `micro57` Index (6 Balanced ABBA Rounds on CPU 2) ↓

- **Stock NG 0.17.0**: `61.840 ns/op` (`sort 1.840 sum_us` · `micro57 idx 58.145`)
- **Bellard 2026**: `58.382 ns/op` (`sort 1.915 sum_us` · `micro57 idx 54.979`)
- **Node `--jitless`**: `40.794 ns/op` (`sort 0.740 sum_us` · `micro57 idx 38.023` · RSS `278,212 KiB`)
- **`turbo.3` Def**: `40.525 ns/op` (`sort 0.750 sum_us` · `micro57 idx 37.777`)
- **Turbo t.4 Dens**: `40.325 ns/op` (`sort 0.730 sum_us` · `micro57 idx 37.597`) — `1.534×` vs NG · `1.012×` vs Node
- **Turbo t.4 Def**: **`40.037 ns/op`** (`sort 0.770 sum_us` · `micro57 idx 37.360` · RSS `141,644 KiB`) — `1.545×` vs NG (`54/57` wins) · `1.458×` vs Bellard (`49/57` wins) · `1.012×` vs `turbo.3` · `1.019×` vs Node (`27/57` wins, `1.96×` lower RSS)

### Selected Micro Hotspots (`ns/op` except `sort_bench` in `sum_us`) ↓

| Case | Stock NG 0.17 | Turbo t.4 | T4/NG | Notes |
| --- | ---: | ---: | ---: | --- |
| `float_to_string` | 349.80 | 82.37 | 4.25× | |
| `float_toString` | 379.75 | 96.80 | 3.92× | |
| `prop_read` | 19.96 | 6.16 | 3.24× | |
| `typed_array_read` | 16.44 | 5.83 | 2.82× | |
| `string_to_float` | 165.43 | 60.61 | 2.73× | |
| `string_to_int` | 135.82 | 50.31 | 2.70× | |
| `typed_array_write` | 12.85 | 5.28 | 2.43× | |
| `sort_bench` (`sum_us`) | 1.84 | 0.77 | 2.39× | |
| `string_build1` | 83.07 | 36.22 | 2.29× | |
| `empty_loop` | 13.61 | 6.01 | 2.26× | |
| `array_read` | 13.14 | 5.98 | 2.20× | |
| `prop_write` | 13.11 | 6.26 | 2.09× | |
| `array_pop` | 88.71 | 44.86 | 1.98× | |
| `weak_map_set` | 160.29 | 81.38 | 1.97× | |
| `bigint256_arith` | 138.37 | 74.25 | 1.86× | `1.54×` vs `turbo.3` (`114.18`) |
| `bigint64_arith` | 74.22 | 48.42 | 1.53× | `1.51×` vs `turbo.3` (`73.27`) |

Remaining slower cases vs Stock NG (3/57): `object_null` (`46.92 → 54.34`, `0.86×`), `prop_delete` (`108.15 → 139.67`, `0.77×`), `array_for_in` (`81.09 → 114.01`, `0.71×`).

## 3. JetStream-17 (2 Reversed Blocks × 2 Iters, Body ms) ↓

| Case | Stock NG | Bellard | Turbo t.3 | Turbo t.4 | Node `--jitless` | T4/NG | T4/Bel | T4/V8 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `json-stringify-inspector` | 118.26 | 87.41 | 21.54 | 21.05 | 27.53 | 5.62× | 4.15× | 1.31× |
| `async-fs` | 241.68 | 322.01 | 154.09 | 117.62 | 79.89 | 2.05× | 2.74× | 0.68× |
| `richards` | 257.59 | 174.46 | 131.42 | 127.18 | 139.70 | 2.03× | 1.37× | 1.10× |
| `crypto` | 144.26 | 110.78 | 85.98 | 74.69 | 104.41 | 1.93× | 1.48× | 1.40× |
| `json-parse-inspector` | 79.55 | 81.73 | 40.59 | 43.76 | 46.98 | 1.82× | 1.87× | 1.07× |
| `pdfjs` | 308.15 | 247.89 | 184.26 | 172.12 | 139.98 | 1.79× | 1.44× | 0.81× |
| `cdjs` | 531.69 | 415.83 | 294.73 | 300.21 | 246.20 | 1.77× | 1.39× | 0.82× |
| `FlightPlanner` | 68.47 | 56.66 | 40.58 | 40.26 | 24.55 | 1.70× | 1.41× | 0.61× |
| `delta-blue` | 172.50 | 142.76 | 107.72 | 104.21 | 90.69 | 1.66× | 1.37× | 0.87× |
| `acorn-wtb` | 2,935.69 | 2,584.59 | 1,959.87 | 1,836.82 | 1,361.82 | 1.60× | 1.41× | 0.74× |
| `bigint-noble-ed25519` | 267.52 | 192.87 | 214.73 | 178.87 | 207.78 | 1.50× | 1.08× | 1.16× |
| `Air` | 69.29 | 55.74 | 50.82 | 48.01 | 30.82 | 1.44× | 1.16× | 0.64× |
| `js-tokens` | 180.83 | 148.70 | 150.94 | 127.48 | 112.95 | 1.42× | 1.17× | 0.89× |
| `Babylon` | 98.64 | 82.39 | 79.27 | 70.78 | 52.50 | 1.39× | 1.16× | 0.74× |
| `typescript-octane` | 2,631.98 | 2,310.25 | 2,443.64 | 2,248.49 | 1,618.58 | 1.17× | 1.03× | 0.72× |
| `lazy-collections` | 75.14 | 69.89 | 81.29 | 71.41 | 111.08 | 1.05× | 0.98× | 1.56× |
| `prettier-wtb` | 848.29 | 764.81 | 888.85 | 818.75 | 451.81 | 1.04× | 0.93× | 0.55× |
| **Geomean (body ms)** | **238.76** | **202.05** | **154.53** | **142.61** | **125.66** | **1.67×** | **1.42×** | **0.88×** |
| Geomean (cold ms) | 243.38 | 207.44 | 155.49 | 144.21 | 136.11 | 1.69× | 1.44× | 0.94× |
| Median RSS KiB | 9,572 | 9,450 | 10,332 | 10,482 | 82,022 | — | — | 7.83× lower |
| TypeScript Peak RSS MiB | 101.58 | 128.08 | 172.76 | 170.16 | 265.15 | — | — | — |

*(Turbo t.4 sweeps 17/17 vs Stock NG, wins 15/17 vs Bellard, and beats Node `--jitless` on 6/17 workloads; Turbo t.4 Density = `143.44 ms` body / `145.24 ms` cold, median RSS `10,200 KiB`.)*

## 4. Cold-Worker Heap (`cold_heap_probe_t4` on `6ed860a`, Exact KiB = B / 1,024)

- Initial `JS_NewRuntime` + `JS_NewContext`: `96.29 KiB` (`98,600 B` — zero cold bloat)
- 500 once-called props fns (Default / purged): `450.13 KiB` (`460,936 B`; 500 IC slabs = `109.31 KiB`) → `333.07 KiB` (`341,064 B`)
- 500 once-called props fns (Density, `tail=0/w16`): `333.05 KiB` (`341,048 B`; −26.0%, 0 cold IC slabs)
- 500 once-called arith fns (Default / `tail=0`): `406.93 KiB` (`416,696 B`) → `321.01 KiB` (`328,712 B`; −21.1%)

## 5. Historical `v0.15.1` Reference Notes

On the same Reference Host under the original `Date` harness with Stock QuickJS-NG `0.15.1` (`1,007.04`), `v0.15.1-turbo.8` scored `2,101.40` (monotonic recomputation ~`1,846`–`1,912`). Under monotonic timing, `v0.17.0-turbo.4` (`2,159.80` Default / `2,180.93` Density) surpasses all prior releases and reaches parity with Node 24 `V8 --jitless` (`2,177.85`). Prior bring-up worker notes live under `workers/LINUX-*.md`.
