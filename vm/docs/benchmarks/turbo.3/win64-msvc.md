# v0.18.0-turbo.3 · Windows x64 MSVC `/MT` (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-16` · Engine commit: `60cf9195`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,244.1 | 38.05 | 134.63 | 205.0 |
| Node v24.13.0 --jitless | 2,384.7 | 38.52 | 112.30 | 469.6 |
| Bellard QuickJS 2026-06-04 | 1,213.8 | 71.68 | 220.92 | 178.7 |
| QuickJS-NG 0.18.0 | 876.0 | 95.25 | — | 190.6 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,249.7 | 38.02 | 134.61 | 205.8 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,264.4 | 38.12 | 133.32 | 205.6 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,233.3, 2,245.2, 2,243.0, 2,252.1 | 38.02–38.24 |
| Node v24.13.0 --jitless | 2,393.5, 2,383.0, 2,386.4, 2,368.2 | 38.49–38.54 |
| Bellard QuickJS 2026-06-04 | 1,214.6, 1,215.5, 1,210.5, 1,213.1 | 71.67–71.77 |
| QuickJS-NG 0.18.0 | 873.6, 880.5, 878.4, 872.0 | 95.18–95.37 |
| QuickJS-Turbo (0.18.0-turbo.3 density) | 2,250.9, 2,248.5, 2,247.9, 2,252.7 | 37.97–38.38 |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,273.1, 2,267.3, 2,255.0, 2,261.6 | 38.04–38.32 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,493.5 | 1,404.5 | 760.0 | 581.5 | 1,493.0 | 1,507.5 |
| DeltaBlue | 1,294.5 | 1,518.5 | 745.0 | 654.5 | 1,293.0 | 1,301.0 |
| Crypto | 1,779.0 | 1,165.0 | 957.0 | 575.5 | 1,779.5 | 1,832.5 |
| RayTrace | 2,472.0 | 3,533.5 | 1,498.0 | 1,180.0 | 2,484.0 | 2,488.5 |
| EarleyBoyer | 2,882.0 | 5,834.5 | 2,002.5 | 1,570.5 | 2,877.5 | 2,879.5 |
| RegExp | 1,815.5 | 3,006.0 | 432.5 | 293.0 | 1,822.0 | 1,832.0 |
| Splay | 4,149.0 | 3,883.0 | 3,290.0 | 2,557.0 | 4,173.5 | 4,231.0 |
| NavierStokes | 3,532.0 | 1,746.0 | 2,045.0 | 1,144.0 | 3,537.5 | 3,481.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 42.55 | 25.31 | 57.27 | 78.83 | 42.67 | 42.09 |
| `delta-blue` | 100.80 | 88.01 | 178.75 | 201.37 | 99.80 | 100.11 |
| `Babylon` | 62.39 | 45.51 | 90.95 | 112.46 | 61.72 | 60.82 |
| `cdjs` | 282.37 | 269.18 | 486.33 | 605.48 | 281.55 | 282.03 |
| `FlightPlanner` | 35.28 | 20.17 | 52.58 | 66.91 | 35.49 | 35.73 |
| `pdfjs` | 177.07 | 123.25 | 304.13 | 414.84 | 178.34 | 179.68 |
| `typescript-octane` | 1988.62 | 1438.46 | 2554.57 | 3028.23 | 1997.10 | 1969.19 |
| `crypto` | 67.63 | 104.93 | 127.42 | 210.86 | 67.60 | 66.16 |
| `richards` | 116.73 | 126.09 | 230.56 | 293.74 | 117.08 | 115.99 |
| `json-parse-inspector` | 51.28 | 37.49 | 82.40 | 97.22 | 50.79 | 50.56 |
| `json-stringify-inspector` | 17.95 | 21.77 | 95.28 | 143.63 | 17.83 | 17.83 |
| `acorn-wtb` | 1505.34 | 1177.30 | 2717.18 | 3355.01 | 1506.46 | 1489.25 |
| `prettier-wtb` | 691.66 | 392.81 | 788.70 | — | 693.21 | 687.42 |
| `async-fs` | 146.00 | 72.22 | 316.02 | 285.78 | 146.83 | 133.96 |
| `lazy-collections` | 81.72 | 97.02 | 76.90 | 108.40 | 82.16 | 84.93 |
| `js-tokens` | 113.70 | 107.00 | 155.74 | 213.03 | 112.84 | 111.37 |
| `bigint-noble-ed25519` | 162.80 | 196.81 | 205.59 | 310.13 | 164.22 | 162.00 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.3) | `badaacdfbc4412061a82f0452bfc252bd8ee5b6f84302f70a0f27fc80224f658` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `39c917483236f37ca6f3b7030071a6b0eec690bc8026841bd2c8d7e761502ab0` |
| `density` | QuickJS-Turbo (0.18.0-turbo.3 density) | `badaacdfbc4412061a82f0452bfc252bd8ee5b6f84302f70a0f27fc80224f658` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.2) | `0b3be3d1a2e2439af7f74e0ddd601c70057758030a08a36b1fb7d67586bdb665` |
