# v0.18.0-turbo.1 · Windows x64 MSVC `/MT` (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-14` · Engine commit: `fedd99a0`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,215.6 | 38.33 | 135.15 | 204.6 |
| Node v24.13.0 --jitless | 2,386.3 | 38.50 | 111.56 | 453.4 |
| Bellard QuickJS 2026-06-04 | 1,214.0 | 71.84 | 220.31 | 178.7 |
| QuickJS-NG 0.18.0 | 880.1 | 95.14 | — | 190.5 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,213.9 | 38.31 | 134.92 | 205.3 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,260.4 | 38.13 | 132.60 | 205.5 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,211.9, 2,217.5, 2,218.0, 2,213.8 | 38.26–38.50 |
| Node v24.13.0 --jitless | 2,388.6, 2,384.0, 2,368.3, 2,391.2 | 38.47–38.57 |
| Bellard QuickJS 2026-06-04 | 1,209.4, 1,214.8, 1,213.2, 1,217.6 | 71.79–72.42 |
| QuickJS-NG 0.18.0 | 879.6, 880.5, 872.8, 881.7 | 95.06–95.44 |
| QuickJS-Turbo (0.18.0-turbo.1 density) | 2,214.4, 2,214.6, 2,213.4, 2,211.0 | 38.29–38.38 |
| QuickJS-Turbo (0.17.0-turbo.13) | 2,252.5, 2,265.9, 2,267.7, 2,254.9 | 38.09–38.14 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,468.5 | 1,405.5 | 760.5 | 580.5 | 1,475.0 | 1,505.5 |
| DeltaBlue | 1,287.5 | 1,523.0 | 745.0 | 655.0 | 1,288.5 | 1,303.0 |
| Crypto | 1,720.5 | 1,165.0 | 958.0 | 576.5 | 1,710.5 | 1,806.0 |
| RayTrace | 2,435.0 | 3,528.0 | 1,500.5 | 1,180.0 | 2,450.5 | 2,525.5 |
| EarleyBoyer | 2,810.5 | 5,836.5 | 2,002.5 | 1,568.5 | 2,808.5 | 2,850.5 |
| RegExp | 1,790.5 | 3,006.5 | 431.0 | 305.0 | 1,789.5 | 1,805.0 |
| Splay | 4,226.5 | 3,876.5 | 3,285.5 | 2,559.0 | 4,208.0 | 4,215.0 |
| NavierStokes | 3,434.0 | 1,751.5 | 2,045.5 | 1,146.0 | 3,444.5 | 3,530.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 43.77 | 25.12 | 57.31 | 78.82 | 43.54 | 42.36 |
| `delta-blue` | 100.53 | 87.17 | 177.85 | 200.04 | 101.24 | 99.47 |
| `Babylon` | 61.57 | 45.00 | 91.15 | 111.33 | 62.38 | 60.12 |
| `cdjs` | 289.30 | 267.74 | 484.88 | 601.33 | 289.27 | 282.91 |
| `FlightPlanner` | 35.17 | 20.31 | 52.44 | 66.31 | 35.17 | 35.14 |
| `pdfjs` | 181.91 | 123.05 | 302.11 | 411.92 | 182.10 | 178.10 |
| `typescript-octane` | 2000.26 | 1436.64 | 2538.77 | 3005.70 | 1987.85 | 1962.89 |
| `crypto` | 69.85 | 104.97 | 126.77 | 209.32 | 69.55 | 66.61 |
| `richards` | 120.15 | 125.92 | 230.47 | 291.51 | 119.02 | 116.62 |
| `json-parse-inspector` | 50.21 | 36.99 | 81.98 | 95.22 | 50.73 | 50.23 |
| `json-stringify-inspector` | 18.43 | 21.19 | 94.79 | 145.28 | 18.16 | 17.88 |
| `acorn-wtb` | 1555.89 | 1164.81 | 2705.26 | 3319.27 | 1517.47 | 1479.04 |
| `prettier-wtb` | 703.19 | 389.34 | 786.03 | — | 700.73 | 685.63 |
| `async-fs` | 132.00 | 71.87 | 312.90 | 286.98 | 131.72 | 131.69 |
| `lazy-collections` | 81.38 | 96.44 | 76.40 | 107.98 | 81.86 | 82.34 |
| `js-tokens` | 111.30 | 106.31 | 157.93 | 211.58 | 111.73 | 111.78 |
| `bigint-noble-ed25519` | 164.34 | 195.64 | 205.39 | 306.50 | 164.42 | 160.49 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.1) | `1135080e19adf53264f287e7d186dd24c01674c68c91a8cf51d3de12e47f227e` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `39c917483236f37ca6f3b7030071a6b0eec690bc8026841bd2c8d7e761502ab0` |
| `density` | QuickJS-Turbo (0.18.0-turbo.1 density) | `1135080e19adf53264f287e7d186dd24c01674c68c91a8cf51d3de12e47f227e` |
| `previous` | QuickJS-Turbo (0.17.0-turbo.13) | `f36a6504bc8d158ddf798bdb3d826b6ffd77fd257db3b29d40dc0ee1c8363957` |
