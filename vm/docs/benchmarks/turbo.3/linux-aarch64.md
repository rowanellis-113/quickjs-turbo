# v0.18.0-turbo.3 · Linux ARM64 (`LINUX_AARCH64`)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-16` · Engine commit: `60cf9195`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 1,368.3 | 55.65 | 203.86 | 171.8 |
| Node v24.13.0 --jitless | 1,373.2 | 63.86 | 184.77 | 266.1 |
| Bellard QuickJS 2026-06-04 | 834.4 | 96.26 | 299.41 | 145.9 |
| QuickJS-NG 0.18.0 | 711.5 | 103.52 | 346.73 | 154.4 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 1,367.8 | 56.33 | 204.65 | 171.8 |
| QuickJS-Turbo (0.18.0-turbo.2) | 1,385.6 | 56.05 | 205.02 | 171.8 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 1,373.6, 1,367.4, 1,362.0, 1,369.2 | 51.83–52.92 |
| Node v24.13.0 --jitless | 1,372.9, 1,373.5, 1,379.9, 1,370.3 | 63.68–64.02 |
| Bellard QuickJS 2026-06-04 | 834.2, 836.5, 834.6, 830.7 | 95.46–97.18 |
| QuickJS-NG 0.18.0 | 712.3, 708.1, 710.7, 716.6 | 95.89–103.51 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 1,371.3, 1,373.9, 1,363.8, 1,364.3 | 51.72–55.77 |
| QuickJS-Turbo (0.18.0-turbo.2) | 1,392.9, 1,384.7, 1,383.5, 1,386.6 | 50.30–54.44 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 773.0 | 820.0 | 591.0 | 462.0 | 770.0 | 786.0 |
| DeltaBlue | 811.0 | 883.5 | 580.5 | 479.5 | 808.5 | 807.5 |
| Crypto | 851.0 | 627.0 | 596.0 | 500.5 | 853.0 | 864.0 |
| RayTrace | 2,380.0 | 2,185.0 | 1,185.0 | 993.5 | 2,372.5 | 2,471.5 |
| EarleyBoyer | 1,859.5 | 3,301.5 | 1,388.0 | 1,189.5 | 1,869.0 | 1,872.5 |
| RegExp | 1,376.5 | 1,853.0 | 256.0 | 220.0 | 1,375.0 | 1,352.5 |
| Splay | 2,662.5 | 2,235.5 | 2,341.0 | 2,137.0 | 2,661.0 | 2,704.5 |
| NavierStokes | 1,425.5 | 935.5 | 1,165.5 | 1,067.0 | 1,427.0 | 1,461.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 61.75 | 51.97 | 86.47 | 110.98 | 61.61 | 67.25 |
| `delta-blue` | 161.68 | 149.97 | 225.32 | 277.17 | 161.74 | 162.67 |
| `Babylon` | 84.97 | 65.14 | 104.00 | 123.54 | 87.19 | 84.83 |
| `cdjs` | 490.09 | 391.46 | 675.59 | 812.12 | 484.36 | 487.81 |
| `FlightPlanner` | 49.10 | 37.91 | 70.57 | 85.14 | 49.95 | 49.63 |
| `pdfjs` | 286.58 | 213.98 | 431.18 | 485.90 | 288.39 | 290.22 |
| `typescript-octane` | 3283.49 | 2165.31 | 3135.42 | 3751.91 | 3278.41 | 3286.32 |
| `crypto` | 141.14 | 193.47 | 203.49 | 241.32 | 142.22 | 140.09 |
| `richards` | 228.44 | 215.41 | 300.03 | 382.98 | 230.51 | 224.26 |
| `json-parse-inspector` | 63.97 | 60.67 | 115.84 | 116.97 | 66.17 | 65.16 |
| `json-stringify-inspector` | 26.44 | 32.23 | 142.07 | 181.83 | 26.47 | 26.60 |
| `acorn-wtb` | 2283.60 | 1760.70 | 3488.73 | 3868.16 | 2259.31 | 2309.62 |
| `prettier-wtb` | 1019.84 | 616.18 | 972.53 | 1109.12 | 1000.96 | 1080.02 |
| `async-fs` | 185.13 | 130.16 | 473.34 | 354.67 | 188.49 | 168.05 |
| `lazy-collections` | 113.64 | 177.06 | 105.72 | 120.40 | 112.81 | 115.35 |
| `js-tokens` | 143.20 | 167.05 | 197.65 | 241.19 | 142.31 | 144.96 |
| `bigint-noble-ed25519` | 246.65 | 286.95 | 283.57 | 363.68 | 248.07 | 244.37 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.3) | `9832877fbce025cc7fd9782c9bce0f0426cd62cabe8895d1b6656263cbb38da3` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `6028bc87ced18a5b3dfbed66ef66d6c96e0d84eb54a8c7fabbc3c154bcbe4f94` |
| `ng` | QuickJS-NG 0.18.0 | `5b6b9e681a5178682d497c90231e272a289c16ebbaf0441793c8854c2285f55a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.3 density) | `9832877fbce025cc7fd9782c9bce0f0426cd62cabe8895d1b6656263cbb38da3` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.2) | `b6474c8209035b86d8363f8ef0f44710e53bb15a258eb75a5e4ba9922a086427` |
