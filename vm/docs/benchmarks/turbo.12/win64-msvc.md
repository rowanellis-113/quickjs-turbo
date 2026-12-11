# v0.17.0-turbo.12 · Windows x64 MSVC `/MT` (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-11` · Engine commit: `fac9250c`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,245.0 | 38.26 | 133.34 | 204.7 |
| Node v24.13.0 --jitless | 2,390.5 | 38.50 | 111.74 | 449.6 |
| Bellard QuickJS 2026-06-04 | 1,212.7 | 71.69 | 219.17 | 178.7 |
| QuickJS-NG 0.17.0 | 880.2 | 95.07 | — | 190.3 |
| QuickJS-Turbo (turbo.12 density) | 2,242.8 | 38.26 | 132.99 | 203.9 |
| QuickJS-Turbo (turbo.11) | 2,250.3 | 38.47 | 133.15 | 204.9 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.12) | 2,246.4, 2,242.1, 2,249.8, 2,243.6 | 38.23–38.30 |
| Node v24.13.0 --jitless | 2,389.7, 2,401.5, 2,391.3, 2,382.4 | 38.46–38.57 |
| Bellard QuickJS 2026-06-04 | 1,217.1, 1,213.9, 1,209.9, 1,211.5 | 71.64–71.82 |
| QuickJS-NG 0.17.0 | 880.9, 873.8, 882.5, 879.5 | 95.05–95.32 |
| QuickJS-Turbo (turbo.12 density) | 2,239.1, 2,246.5, 2,247.7, 2,230.2 | 38.26–38.39 |
| QuickJS-Turbo (turbo.11) | 2,250.3, 2,250.6, 2,250.3, 2,248.5 | 38.44–38.54 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,456.5 | 1,399.0 | 757.5 | 581.0 | 1,444.5 | 1,430.5 |
| DeltaBlue | 1,285.5 | 1,519.0 | 741.0 | 657.5 | 1,284.5 | 1,286.0 |
| Crypto | 1,806.0 | 1,165.5 | 958.0 | 576.5 | 1,810.0 | 1,824.5 |
| RayTrace | 2,515.0 | 3,515.0 | 1,505.5 | 1,181.5 | 2,510.0 | 2,534.0 |
| EarleyBoyer | 2,815.0 | 5,860.0 | 2,008.0 | 1,569.0 | 2,811.0 | 2,849.5 |
| RegExp | 1,792.0 | 3,010.5 | 431.0 | 304.5 | 1,793.0 | 1,826.5 |
| Splay | 4,214.0 | 3,989.5 | 3,273.0 | 2,559.0 | 4,226.5 | 4,249.0 |
| NavierStokes | 3,586.5 | 1,748.5 | 2,048.0 | 1,145.5 | 3,587.5 | 3,486.0 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 42.85 | 24.83 | 57.19 | 78.59 | 43.17 | 42.27 |
| `delta-blue` | 101.77 | 86.93 | 177.04 | 199.33 | 101.69 | 101.80 |
| `Babylon` | 59.90 | 45.14 | 90.56 | 110.58 | 60.33 | 59.69 |
| `cdjs` | 277.44 | 268.36 | 482.31 | 599.13 | 278.94 | 276.01 |
| `FlightPlanner` | 35.82 | 20.30 | 52.03 | 66.56 | 35.13 | 34.73 |
| `pdfjs` | 177.59 | 123.05 | 301.75 | 412.06 | 178.23 | 175.00 |
| `typescript-octane` | 2040.27 | 1433.08 | 2527.32 | 2999.76 | 2020.23 | 2024.80 |
| `crypto` | 66.68 | 105.70 | 126.23 | 209.79 | 66.69 | 65.90 |
| `richards` | 119.08 | 126.43 | 229.79 | 290.91 | 118.46 | 121.36 |
| `json-parse-inspector` | 49.84 | 37.28 | 81.36 | 95.46 | 49.54 | 51.38 |
| `json-stringify-inspector` | 17.82 | 21.51 | 94.18 | 143.65 | 17.68 | 18.36 |
| `acorn-wtb` | 1457.15 | 1164.22 | 2691.62 | 3336.50 | 1452.53 | 1459.35 |
| `prettier-wtb` | 694.93 | 390.36 | 784.06 | — | 694.54 | 689.82 |
| `async-fs` | 132.67 | 71.95 | 313.71 | 286.07 | 132.55 | 132.43 |
| `lazy-collections` | 79.77 | 96.59 | 76.45 | 108.18 | 79.69 | 82.31 |
| `js-tokens` | 114.94 | 106.31 | 154.35 | 217.53 | 113.84 | 112.50 |
| `bigint-noble-ed25519` | 162.95 | 195.89 | 203.97 | 306.49 | 162.44 | 160.01 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.12) | `1cfc7b2e355249bfc2f9496434de57bbbda21eed5a0ea2e654fee62d8afcf46d` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.17.0 | `3a957797bf02039d7800997e273a096457daec47b576e80d9223e11eadbf8d8d` |
| `density` | QuickJS-Turbo (turbo.12 density) | `1cfc7b2e355249bfc2f9496434de57bbbda21eed5a0ea2e654fee62d8afcf46d` |
| `previous` | QuickJS-Turbo (turbo.11) | `f68e58d64cebbf3a575613d6df86fe6e00f93d877b77d0e6f8a0f035d1b89ca6` |
