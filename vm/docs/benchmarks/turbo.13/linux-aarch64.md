# v0.17.0-turbo.13 · Linux ARM64 (`LINUX_AARCH64`)

Host: `AWS Graviton2 · GCC 13 · CPU 1` · Date: `2026-12-12` · Engine commit: `4f390cbd`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 1,371.9 | 56.09 | 202.77 | 171.7 |
| Node v24.13.0 --jitless | 1,375.8 | 63.70 | 183.20 | 267.7 |
| Bellard QuickJS 2026-06-04 | 834.4 | 96.30 | 298.16 | 145.9 |
| QuickJS-NG 0.17.0 | 711.1 | 102.90 | 346.18 | 154.4 |
| QuickJS-Turbo (turbo.13 density) | 1,371.8 | 55.37 | 202.80 | 171.8 |
| QuickJS-Turbo (turbo.12) | 1,358.1 | 56.09 | 207.84 | 171.7 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.13) | 1,375.9, 1,372.1, 1,367.2, 1,371.8 | 48.18–54.35 |
| Node v24.13.0 --jitless | 1,371.9, 1,369.9, 1,381.5, 1,379.7 | 63.60–63.85 |
| Bellard QuickJS 2026-06-04 | 833.3, 834.7, 837.1, 834.1 | 95.61–97.01 |
| QuickJS-NG 0.17.0 | 711.4, 707.2, 710.9, 712.9 | 94.76–101.40 |
| QuickJS-Turbo (turbo.13 density) | 1,375.3, 1,363.5, 1,373.5, 1,370.1 | 49.35–54.58 |
| QuickJS-Turbo (turbo.12) | 1,362.6, 1,358.2, 1,353.2, 1,358.0 | 52.51–54.33 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 781.0 | 820.5 | 592.0 | 460.5 | 781.0 | 777.5 |
| DeltaBlue | 809.5 | 884.0 | 581.0 | 480.0 | 804.5 | 817.0 |
| Crypto | 848.5 | 628.0 | 593.0 | 500.5 | 849.5 | 850.0 |
| RayTrace | 2,456.5 | 2,175.5 | 1,195.5 | 1,012.5 | 2,446.0 | 2,323.5 |
| EarleyBoyer | 1,847.0 | 3,305.0 | 1,404.5 | 1,194.0 | 1,845.0 | 1,842.0 |
| RegExp | 1,390.5 | 1,853.5 | 258.0 | 220.0 | 1,389.5 | 1,356.5 |
| Splay | 2,595.0 | 2,251.5 | 2,323.5 | 2,106.0 | 2,601.5 | 2,642.0 |
| NavierStokes | 1,431.0 | 938.0 | 1,165.5 | 1,063.0 | 1,433.0 | 1,424.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 67.97 | 49.44 | 84.25 | 98.77 | 68.45 | 70.72 |
| `delta-blue` | 162.31 | 149.54 | 222.90 | 274.42 | 162.00 | 164.92 |
| `Babylon` | 84.76 | 64.69 | 103.91 | 133.64 | 86.16 | 86.76 |
| `cdjs` | 475.97 | 423.94 | 675.54 | 804.95 | 477.75 | 481.83 |
| `FlightPlanner` | 48.82 | 35.90 | 70.48 | 85.37 | 47.92 | 48.09 |
| `pdfjs` | 290.46 | 213.36 | 430.40 | 485.64 | 291.79 | 289.87 |
| `typescript-octane` | 3255.06 | 2154.47 | 3161.13 | 3651.19 | 3243.71 | 3424.50 |
| `crypto` | 141.38 | 194.21 | 202.54 | 248.48 | 141.83 | 141.07 |
| `richards` | 225.96 | 214.53 | 299.77 | 398.46 | 224.57 | 272.41 |
| `json-parse-inspector` | 63.44 | 61.03 | 115.81 | 117.21 | 64.11 | 62.56 |
| `json-stringify-inspector` | 26.40 | 32.23 | 142.47 | 182.39 | 26.46 | 26.53 |
| `acorn-wtb` | 2287.76 | 1702.12 | 3449.09 | 3853.05 | 2293.35 | 2274.11 |
| `prettier-wtb` | 1076.53 | 592.87 | 971.28 | 1102.54 | 1040.83 | 1075.26 |
| `async-fs` | 164.46 | 129.98 | 469.93 | 354.36 | 165.21 | 170.27 |
| `lazy-collections` | 112.52 | 175.58 | 105.66 | 120.27 | 112.13 | 116.60 |
| `js-tokens` | 134.86 | 164.58 | 195.37 | 239.65 | 136.04 | 140.99 |
| `bigint-noble-ed25519` | 245.04 | 283.76 | 282.71 | 363.28 | 246.79 | 247.98 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.13) | `ab324580d2670a4e1f4c2537cbd4051750cddd24b1fde24fb3349c6eaedc6e86` |
| `node` | Node v24.13.0 --jitless | `a2085465bf4a45b1599902cafe2db010a47cd3f17e6335c04d8dede3ceae3806` |
| `bellard` | Bellard QuickJS 2026-06-04 | `6028bc87ced18a5b3dfbed66ef66d6c96e0d84eb54a8c7fabbc3c154bcbe4f94` |
| `ng` | QuickJS-NG 0.17.0 | `e47fd37aab5c0f51084ce2396e563233e19eaa01843839f40108e2a6759e0a93` |
| `density` | QuickJS-Turbo (turbo.13 density) | `ab324580d2670a4e1f4c2537cbd4051750cddd24b1fde24fb3349c6eaedc6e86` |
| `previous` | QuickJS-Turbo (turbo.12) | `66c1de72add4a1a3447ac0f4094583e66b89687459e835d7a0813c034ea7624a` |
