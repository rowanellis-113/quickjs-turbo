# v0.17.0-turbo.13 · Windows x64 MinGW (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-12` · Engine commit: `4f390cbd`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.13) | 2,338.6 | 36.17 | 128.58 | 205.5 |
| Node v24.13.0 --jitless | 2,381.0 | 38.53 | 113.32 | 455.0 |
| Bellard QuickJS 2026-06-04 | 1,211.1 | 71.85 | 222.27 | 178.6 |
| QuickJS-NG 0.17.0 | 1,071.0 | 74.29 | 249.32 | 190.4 |
| QuickJS-Turbo (turbo.13 density) | 2,342.4 | 36.27 | 128.98 | 205.5 |
| QuickJS-Turbo (turbo.12) | 2,331.8 | 36.01 | 128.29 | 205.6 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.13) | 2,339.3, 2,339.7, 2,337.9, 2,315.4 | 36.13–36.22 |
| Node v24.13.0 --jitless | 2,386.5, 2,389.1, 2,353.8, 2,375.5 | 38.45–38.55 |
| Bellard QuickJS 2026-06-04 | 1,205.9, 1,214.5, 1,213.1, 1,209.1 | 71.67–72.03 |
| QuickJS-NG 0.17.0 | 1,073.8, 1,068.6, 1,073.5, 1,068.4 | 74.23–74.52 |
| QuickJS-Turbo (turbo.13 density) | 2,342.6, 2,345.0, 2,342.3, 2,332.2 | 36.21–36.29 |
| QuickJS-Turbo (turbo.12) | 2,336.5, 2,330.3, 2,333.4, 2,325.9 | 35.99–36.04 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,447.5 | 1,397.5 | 756.5 | 659.0 | 1,464.5 | 1,439.5 |
| DeltaBlue | 1,314.0 | 1,521.0 | 740.5 | 637.5 | 1,315.5 | 1,287.5 |
| Crypto | 1,704.0 | 1,161.5 | 954.5 | 871.5 | 1,700.5 | 1,703.5 |
| RayTrace | 2,677.0 | 3,514.5 | 1,502.0 | 1,366.0 | 2,668.0 | 2,626.5 |
| EarleyBoyer | 2,966.0 | 5,807.5 | 1,997.0 | 1,758.5 | 2,968.0 | 2,989.5 |
| RegExp | 2,124.0 | 3,000.0 | 433.0 | 351.5 | 2,143.0 | 2,124.0 |
| Splay | 4,664.0 | 3,938.5 | 3,285.0 | 2,910.0 | 4,690.0 | 4,748.0 |
| NavierStokes | 3,476.0 | 1,737.5 | 2,049.0 | 1,932.5 | 3,470.5 | 3,498.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 42.15 | 26.40 | 57.79 | 68.28 | 46.74 | 43.46 |
| `delta-blue` | 100.39 | 87.93 | 179.77 | 207.88 | 99.41 | 102.36 |
| `Babylon` | 61.16 | 46.55 | 92.10 | 101.01 | 61.10 | 63.06 |
| `cdjs` | 280.32 | 270.97 | 486.98 | 528.25 | 278.31 | 281.27 |
| `FlightPlanner` | 32.27 | 20.22 | 52.65 | 62.42 | 32.70 | 32.83 |
| `pdfjs` | 172.67 | 124.55 | 305.67 | 347.84 | 173.73 | 171.85 |
| `typescript-octane` | 1993.74 | 1445.39 | 2562.08 | 2773.45 | 1985.59 | 2085.93 |
| `crypto` | 70.47 | 105.15 | 128.67 | 140.85 | 69.65 | 70.54 |
| `richards` | 119.74 | 126.79 | 231.53 | 268.48 | 119.57 | 120.55 |
| `json-parse-inspector` | 45.78 | 37.84 | 82.70 | 110.51 | 45.09 | 44.96 |
| `json-stringify-inspector` | 19.26 | 21.52 | 95.09 | 118.41 | 19.07 | 19.18 |
| `acorn-wtb` | 1496.52 | 1178.94 | 2731.33 | 2886.11 | 1495.07 | 1504.02 |
| `prettier-wtb` | 661.20 | 392.88 | 792.64 | 870.94 | 663.17 | 678.71 |
| `async-fs` | 105.91 | 72.90 | 322.70 | 254.75 | 106.53 | 106.40 |
| `lazy-collections` | 79.05 | 98.12 | 77.52 | 75.98 | 79.00 | 66.10 |
| `js-tokens` | 93.84 | 109.74 | 156.61 | 197.12 | 92.89 | 92.69 |
| `bigint-noble-ed25519` | 153.94 | 199.06 | 206.70 | 256.87 | 153.01 | 152.55 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.13) | `35a5be5895655810bf3a8ba1e4600e4a4786b987a2ebd22876234b77c48b7bea` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.17.0 | `a9fd86db52c178f353317fd7482226d934d249186c8224407f01d1a662cddcf8` |
| `density` | QuickJS-Turbo (turbo.13 density) | `35a5be5895655810bf3a8ba1e4600e4a4786b987a2ebd22876234b77c48b7bea` |
| `previous` | QuickJS-Turbo (turbo.12) | `cd77a6c50eb8f49ba64a4794bc56d4ab3115c2654f6f8e205cb6e4aa28871ebc` |
