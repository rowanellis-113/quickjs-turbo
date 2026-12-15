# v0.18.0-turbo.2 · Windows x64 MinGW (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MinGW GCC 13.1 · CPU 2` · Date: `2026-12-15` · Engine commit: `4581f664`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,375.9 | 36.45 | 125.48 | 205.2 |
| Node v24.13.0 --jitless | 2,387.4 | 38.50 | 112.55 | 447.1 |
| Bellard QuickJS 2026-06-04 | 1,215.1 | 71.76 | 221.78 | 178.9 |
| QuickJS-NG 0.18.0 | 1,065.4 | 74.32 | 249.71 | 190.7 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,380.1 | 36.54 | 125.69 | 205.4 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,390.7 | 35.68 | 124.58 | 205.3 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (0.18.0-turbo.2) | 2,389.8, 2,375.8, 2,376.0, 2,374.3 | 36.37–36.61 |
| Node v24.13.0 --jitless | 2,392.0, 2,384.7, 2,390.2, 2,371.9 | 38.47–38.54 |
| Bellard QuickJS 2026-06-04 | 1,215.2, 1,216.2, 1,215.1, 1,213.7 | 71.73–71.95 |
| QuickJS-NG 0.18.0 | 1,066.0, 1,065.8, 1,065.1, 1,063.2 | 74.21–74.60 |
| QuickJS-Turbo (0.18.0-turbo.2 density) | 2,371.9, 2,386.1, 2,378.8, 2,381.4 | 36.44–36.70 |
| QuickJS-Turbo (0.18.0-turbo.1) | 2,388.8, 2,396.9, 2,392.7, 2,376.4 | 35.62–35.74 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,476.5 | 1,405.5 | 761.0 | 650.0 | 1,472.5 | 1,498.0 |
| DeltaBlue | 1,316.0 | 1,517.5 | 745.5 | 637.0 | 1,316.0 | 1,327.0 |
| Crypto | 1,785.5 | 1,165.5 | 957.0 | 869.5 | 1,789.5 | 1,794.0 |
| RayTrace | 2,712.5 | 3,527.0 | 1,499.0 | 1,354.5 | 2,700.0 | 2,735.0 |
| EarleyBoyer | 3,048.5 | 5,846.5 | 2,006.0 | 1,750.0 | 3,055.5 | 3,004.0 |
| RegExp | 2,117.0 | 3,006.0 | 432.5 | 348.0 | 2,140.5 | 2,119.5 |
| Splay | 4,712.5 | 3,910.0 | 3,282.5 | 2,889.0 | 4,720.5 | 4,736.0 |
| NavierStokes | 3,585.5 | 1,748.5 | 2,051.5 | 1,929.0 | 3,596.5 | 3,630.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 40.47 | 25.41 | 57.50 | 67.08 | 41.32 | 40.55 |
| `delta-blue` | 98.21 | 87.34 | 178.30 | 206.48 | 98.45 | 99.22 |
| `Babylon` | 59.50 | 45.53 | 91.08 | 100.33 | 60.10 | 59.74 |
| `cdjs` | 269.23 | 269.24 | 484.83 | 532.17 | 269.56 | 271.15 |
| `FlightPlanner` | 32.41 | 20.18 | 53.94 | 63.63 | 32.55 | 32.11 |
| `pdfjs` | 165.26 | 123.74 | 305.20 | 350.28 | 165.27 | 167.65 |
| `typescript-octane` | 1970.30 | 1440.95 | 2560.38 | 2776.75 | 1957.21 | 1958.81 |
| `crypto` | 67.72 | 104.93 | 127.39 | 140.83 | 66.86 | 67.35 |
| `richards` | 118.55 | 126.71 | 230.41 | 268.90 | 118.63 | 117.05 |
| `json-parse-inspector` | 44.69 | 36.96 | 82.98 | 110.68 | 45.23 | 44.00 |
| `json-stringify-inspector` | 19.85 | 22.15 | 94.74 | 118.48 | 20.14 | 19.48 |
| `acorn-wtb` | 1487.18 | 1176.99 | 2725.84 | 2909.04 | 1473.77 | 1454.73 |
| `prettier-wtb` | 652.45 | 394.14 | 791.53 | 877.35 | 655.89 | 650.92 |
| `async-fs` | 106.70 | 72.88 | 322.29 | 250.66 | 106.02 | 105.80 |
| `lazy-collections` | 68.74 | 97.87 | 77.16 | 77.47 | 68.79 | 66.09 |
| `js-tokens` | 92.83 | 107.55 | 155.16 | 197.16 | 92.55 | 91.60 |
| `bigint-noble-ed25519` | 149.80 | 196.97 | 207.33 | 256.97 | 149.17 | 148.87 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (0.18.0-turbo.2) | `59d6534da9656cc852edfdfd29b12d0ca4cfef88440ae2480ad21ca963ddb283` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `12200e92a8cc76c11594591c41b351ea2c3f8c9e27a26c30034057808446b9c5` |
| `ng` | QuickJS-NG 0.18.0 | `5e89fed90014db20eca45065c082a5fc70ec04361bc2f2fcb12dafa5bb16dd5a` |
| `density` | QuickJS-Turbo (0.18.0-turbo.2 density) | `59d6534da9656cc852edfdfd29b12d0ca4cfef88440ae2480ad21ca963ddb283` |
| `previous` | QuickJS-Turbo (0.18.0-turbo.1) | `fecf2f852fe884e79f5738cf9c31c0c256da232ec271a19c7d2817cd0503620c` |
