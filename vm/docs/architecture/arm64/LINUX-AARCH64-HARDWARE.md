# Linux AArch64 Hardware Benchmarks (`v0.17.0-turbo.4`, 2026-11-28)

> For the latest `v0.17.0-turbo.10` Graviton2 session, see [linux-aarch64.md](../../benchmarks/turbo.10/linux-aarch64.md) (and [turbo.8/linux-aarch64.md](../../benchmarks/turbo.8/linux-aarch64.md) for the December 3 session). The measurements below belong to the historical November 28, 2026 `turbo.4` hardware cohort.

- **Host**: AWS Graviton2 Neoverse-N1 (Ubuntu, GCC 13.4, CPU 1 serial, normal ASLR, FramePool 256)
- **Release**: `v0.17.0-turbo.4` (commit `6ed860a`, 2026-11-28)
- **Measured ARM64 binary SHA-256**: `91c2ed014d0fcbc854ea3edd8e886cb8b52c66b61618f20b248e80fe6670416f` (reproduced byte-for-byte from a clean `git archive 6ed860a` checkout)

## Cohort Scope

- **Cohort A** (4-engine equal-path ABBA on CPU 1): Stock QuickJS-NG `0.17.0` (`7b5f588e0f`), Bellard QuickJS `2026-06-04` (`-O2`), `v0.17.0-turbo.3` (`turbo3_arm`), and `v0.17.0-turbo.4` (`turbo4_arm`: Waves A1–A3 zero-spill native AArch64 CVM executor, widened modern-JS admission + zero-exit try/catch ASM, Tier-5 VA constructor compiler, inline compound-leaf hot paths, zero-JIT RegExp scanner, and 256-bit/Curve25519 BigInt).
- **Cohort B** (paired same-host ABBA on CPU 1): `v0.17.0-turbo.4` (`turbo4_arm`) vs official `Node.js v24.13.0 --jitless` (Linux `aarch64`).

## 1. Official V8-v7 (4 Balanced ABBA Rounds on CPU 1, Monotonic Clock) ↑

### Cohort A (4-Engine)

| Case | Stock 0.17.0 | Bellard 26.06 | Turbo t.3 | Turbo t.4 | T4/Stock | T4/Bel | T4/T3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 461.43 | 586.16 | 733.07 | 751.49 | 1.63× | 1.28× | 1.03× |
| DeltaBlue | 480.40 | 585.31 | 796.79 | 803.94 | 1.67× | 1.37× | 1.01× |
| Crypto | 509.36 | 586.92 | 795.13 | 793.66 | 1.56× | 1.35× | 1.00× |
| RayTrace | 1,008.53 | 1,181.35 | 1,990.67 | 2,316.34 | 2.30× | 1.96× | 1.16× |
| EarleyBoyer | 1,205.72 | 1,432.03 | 1,690.60 | 1,747.98 | 1.45× | 1.22× | 1.03× |
| RegExp | 214.46 | 258.05 | 1,057.28 | 1,266.80 | 5.91× | 4.91× | 1.20× |
| Splay | 2,055.54 | 2,329.07 | 2,785.72 | 2,735.03 | 1.33× | 1.17× | 0.98× |
| NavierStokes | 1,077.58 | 1,200.31 | 1,404.05 | 1,383.35 | 1.28× | 1.15× | 0.99× |
| **Overall** | **709.60** | **838.70** | **1,263.30** | **1,320.47** | **1.86×** | **1.57×** | **1.05×** |
| Peak RSS KiB | 158,892 | 150,358 | 160,964 | 161,150 | — | — | — |

*(8/8 sweep vs Stock & Bellard.)*

### Cohort B (Paired vs Node `v24.13.0 --jitless`, 4 ABBA Rounds on CPU 1)

- **Overall**: `1,313.85` (`157.4 MiB` RSS) vs `1,375.09` (`262.7 MiB` RSS) — **95.5%** of V8 `--jitless` at **1.67× lower RSS**.
- Beats Node `--jitless` on 4/8 subtests: `NavierStokes` `1,385.2` vs `938.3` (`1.48×`), `Crypto` `796.0` vs `625.1` (`1.27×`), `Splay` `2,690.3` vs `2,261.9` (`1.19×`), `RayTrace` `2,289.3` vs `2,199.8` (`1.04×`); `Richards` `91.3%`, `DeltaBlue` `91.3%`, `RegExp` `68.3%`, `EarleyBoyer` `52.7%`.

## 2. Unified `micro56` + `sort_bench` + `micro57` Index (4 ABBA Rounds on CPU 1) ↓

### Cohort A (4-Engine)

- **Stock NG 0.17.0**: `98.926 ns/op` (`sort 2.950 sum_us` · `micro57 idx 93.017`)
- **Bellard 2026**: `95.924 ns/op` (`sort 3.090 sum_us` · `micro57 idx 90.310`)
- **`turbo.3` ARM64**: `66.936 ns/op` (`sort 0.975 sum_us` · `micro57 idx 62.150`)
- **`turbo.4` ARM64**: **`66.157 ns/op`** (`sort 0.980 sum_us` · `micro57 idx 61.449`) — `1.50×` vs Stock (`45/57` wins) · `1.45×` vs Bellard (`42/57` wins) · `1.01×` vs `turbo.3`
- Top wins vs Stock NG `0.17.0`: `bigint64_arith 3.89×` (`117.34 → 30.16 ns`), `empty_loop 3.29×` (`24.05 → 7.32 ns`), `sort_bench 3.01×` (`2.95 → 0.98 sum_us`), `string_to_float 2.92×` (`255.09 → 87.30 ns`), `prop_write 2.89×` (`19.97 → 6.92 ns`), `string_to_int 2.74×` (`195.34 → 71.37 ns`), `string_build1 2.68×` (`141.19 → 52.64 ns`), `array_for_of 2.20×` (`48.30 → 21.95 ns`), `float_to_string 2.19×` (`350.66 → 160.08 ns`), `bigint256_arith 2.10×` (`214.86 → 102.16 ns`, `1.61×` faster than `turbo.3` `164.54 ns`).

### Cohort B (Paired vs Node `v24.13.0 --jitless`, 4 ABBA Rounds on CPU 1)

- `micro56`: `65.975` vs `63.946 ns/op` (`96.9%`, `26/57` wins, `1.26×` lower RSS [`131.1` vs `164.8 MiB`]).
- `sort_bench`: `0.990` vs `1.330 sum_us` (`1.34×` faster than V8 `--jitless`).

## 3. JetStream-17 (2 Reversed Blocks × 2 Iters on CPU 1, Body ms) ↓

### Cohort A (4-Engine)

| Case | Stock 0.17 | Bellard 26.06 | Turbo t.3 | Turbo t.4 | T4/Stock | T4/Bel |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `json-stringify-inspector` | 185.66 | 144.46 | 31.56 | 31.21 | 5.95× | 4.63× |
| `async-fs` | 354.30 | 477.36 | 225.04 | 182.36 | 1.94× | 2.62× |
| `json-parse-inspector` | 116.10 | 117.58 | 66.41 | 65.32 | 1.78× | 1.80× |
| `delta-blue` | 281.14 | 228.14 | 167.50 | 165.23 | 1.70× | 1.38× |
| `FlightPlanner` | 90.60 | 70.45 | 55.99 | 55.17 | 1.64× | 1.28× |
| `cdjs` | 797.36 | 671.86 | 491.02 | 488.73 | 1.63× | 1.37× |
| `acorn-wtb` | 3,903.11 | 3,494.08 | 2,372.98 | 2,399.87 | 1.63× | 1.46× |
| `richards` | 381.07 | 300.30 | 241.79 | 239.47 | 1.59× | 1.25× |
| `crypto` | 237.94 | 206.07 | 152.08 | 151.53 | 1.57× | 1.36× |
| `pdfjs` | 480.09 | 435.31 | 315.82 | 315.55 | 1.52× | 1.38× |
| `js-tokens` | 242.94 | 197.06 | 203.35 | 164.26 | 1.48× | 1.20× |
| `bigint-noble-ed25519` | 360.69 | 287.04 | 311.94 | 259.97 | 1.39× | 1.10× |
| `Babylon` | 126.15 | 106.07 | 89.67 | 92.91 | 1.36× | 1.14× |
| `Air` | 102.57 | 85.94 | 76.20 | 78.15 | 1.31× | 1.10× |
| `typescript-octane` | 3,657.40 | 3,192.32 | 3,440.11 | 3,376.14 | 1.08× | 0.95× |
| `lazy-collections` | 117.02 | 110.33 | 131.86 | 122.88 | 0.95× | 0.90× |
| `prettier-wtb` | 1,107.69 | 974.15 | 1,250.87 | 1,174.71 | 0.94× | 0.83× |
| **Geomean (body ms)** | **345.39** | **302.15** | **230.58** | **220.48** | **1.57×** | **1.37×** |
| Geomean (cold ms) | 349.36 | 305.41 | 227.28 | 218.16 | 1.60× | 1.40× |
| Median RSS KiB | 10,910 | 9,742 | 10,428 | 11,146 | — | — |
| TypeScript Peak RSS MiB | 129.95 | 116.88 | 223.83 | 169.82 | — | −24.1% vs t.3 |

*(15/17 wins vs Stock NG `0.17.0`, 14/17 wins vs Bellard 2026; −4.38% geomean vs `turbo.3`, led by `js-tokens` −19.2%, `async-fs` −19.0%, `bigint-noble-ed25519` −16.7%, `lazy-collections` −6.8%, `prettier-wtb` −6.1%.)*

### Cohort B (Paired vs Node `v24.13.0 --jitless`, 2×2 Reversed Blocks on CPU 1)

- **Body geomean**: `218.67` vs `183.12 ms` (`83.7%`); **cold geomean**: `218.23` vs `197.11 ms` (`90.3%`).
- **Median RSS**: `11.0 MiB` (`11,230 KiB`) vs `88.8 MiB` (`90,946 KiB`) — **8.10× lower median RSS**; TypeScript RSS `169.6` vs `202.3 MiB`.
- Beats Node `--jitless` on 5/17 workloads: `lazy-collections` (`117.9` vs `177.7 ms`, `1.51×`), `crypto` (`151.3` vs `194.5 ms`, `1.29×`), `bigint-noble-ed25519` (`261.1` vs `281.8 ms`, `1.08×`), `json-stringify-inspector` (`30.0` vs `32.2 ms`, `1.07×`), `js-tokens` (`165.0` vs `167.5 ms`, `1.02×`).

## 4. Historical Notes

Prior Graviton2 `v0.17.0-turbo.2` (Wave 6c) measured `1,258.52` V8-v7 and `228.95 ms` JetStream-17; `v0.15.1-turbo.4` measured `1,232.42` V8-v7. Per-worker ABI and codegen records are stored under `workers/LINUX-AARCH64-*.md`.
