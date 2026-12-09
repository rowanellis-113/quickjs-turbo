# v0.17.0-turbo.11 · Windows x64 MSVC `/MT` (`WIN_X86_64`)

Host: `Ryzen 3 3300X · MSVC /MT · CPU 2` · Date: `2026-12-09` · Engine commit: `6508eeea`

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 2,253.0 | 38.29 | 132.83 | 204.6 |
| Node v24.13.0 --jitless | 2,401.0 | 38.49 | 111.60 | 450.3 |
| Bellard QuickJS 2026-06-04 | 1,234.1 | 71.48 | 218.30 | 178.9 |
| QuickJS-NG 0.17.0 | 865.8 | 95.57 | — | 189.9 |
| QuickJS-Turbo (turbo.11 density) | 2,247.3 | 38.26 | 132.95 | 203.8 |
| QuickJS-Turbo (turbo.10) | 2,209.0 | 39.11 | 137.76 | 205.3 |

## Block stability

| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |
| --- | --- | ---: |
| QuickJS-Turbo (turbo.11) | 2,252.9, 2,252.3, 2,253.1, 2,256.7 | 38.26–38.40 |
| Node v24.13.0 --jitless | 2,396.8, 2,399.9, 2,402.0, 2,403.4 | 38.45–38.52 |
| Bellard QuickJS 2026-06-04 | 1,234.5, 1,229.0, 1,233.7, 1,236.2 | 71.43–72.07 |
| QuickJS-NG 0.17.0 | 863.3, 866.9, 864.8, 868.7 | 95.54–95.64 |
| QuickJS-Turbo (turbo.11 density) | 2,243.6, 2,239.2, 2,251.1, 2,257.7 | 38.25–38.30 |
| QuickJS-Turbo (turbo.10) | 2,214.7, 2,207.2, 2,202.3, 2,210.8 | 39.08–39.18 |

## V8-v7 scores ↑

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Richards | 1,433.5 | 1,404.0 | 767.5 | 578.0 | 1,433.5 | 1,471.5 |
| DeltaBlue | 1,289.0 | 1,520.5 | 748.5 | 649.0 | 1,278.0 | 1,299.5 |
| Crypto | 1,829.0 | 1,166.0 | 963.5 | 571.5 | 1,824.5 | 1,825.0 |
| RayTrace | 2,533.5 | 3,536.0 | 1,530.5 | 1,165.5 | 2,527.0 | 2,478.0 |
| EarleyBoyer | 2,860.0 | 5,865.5 | 2,019.5 | 1,536.5 | 2,869.5 | 2,816.5 |
| RegExp | 1,788.5 | 3,013.0 | 464.0 | 302.5 | 1,789.0 | 1,742.0 |
| Splay | 4,336.0 | 4,058.5 | 3,340.5 | 2,521.5 | 4,330.0 | 4,245.5 |
| NavierStokes | 3,502.5 | 1,751.0 | 2,027.0 | 1,091.5 | 3,506.0 | 3,145.5 |

## JetStream-17 body ms ↓

| Benchmark | Turbo | Node --jitless | Bellard | Stock NG | Density | Previous |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Air` | 42.62 | 25.06 | 57.89 | 78.63 | 42.37 | 61.30 |
| `delta-blue` | 101.12 | 87.89 | 178.80 | 202.98 | 101.71 | 100.71 |
| `Babylon` | 61.01 | 44.90 | 89.69 | 111.57 | 61.10 | 61.51 |
| `cdjs` | 277.93 | 269.40 | 479.65 | 604.94 | 278.50 | 289.72 |
| `FlightPlanner` | 34.46 | 19.96 | 52.55 | 66.60 | 35.26 | 36.10 |
| `pdfjs` | 176.00 | 124.08 | 300.87 | 414.98 | 176.22 | 178.70 |
| `typescript-octane` | 2020.70 | 1421.85 | 2498.54 | 2995.83 | 2009.67 | 2019.68 |
| `crypto` | 66.57 | 104.46 | 125.64 | 212.20 | 66.28 | 65.88 |
| `richards` | 120.67 | 125.56 | 228.34 | 292.98 | 120.57 | 119.34 |
| `json-parse-inspector` | 50.22 | 36.69 | 81.30 | 95.83 | 51.18 | 50.55 |
| `json-stringify-inspector` | 18.07 | 21.62 | 93.34 | 142.38 | 17.99 | 18.01 |
| `acorn-wtb` | 1463.18 | 1165.99 | 2613.97 | 3342.86 | 1464.02 | 1496.56 |
| `prettier-wtb` | 687.97 | 389.48 | 776.32 | — | 686.15 | 736.04 |
| `async-fs` | 131.82 | 72.38 | 315.37 | 286.17 | 131.39 | 132.34 |
| `lazy-collections` | 77.96 | 96.94 | 75.73 | 112.62 | 77.64 | 78.04 |
| `js-tokens` | 114.82 | 106.38 | 154.05 | 213.33 | 114.51 | 116.28 |
| `bigint-noble-ed25519` | 160.82 | 195.25 | 203.11 | 310.77 | 160.22 | 170.75 |

## Executable SHA-256

| Role | Label | SHA-256 |
| --- | --- | --- |
| `turbo` | QuickJS-Turbo (turbo.11) | `49c2987c351bf63d122ac7608518da6ea127a809cdbbad9eaf85bf1d77709b8e` |
| `node` | Node v24.13.0 --jitless | `d14ba95cdce1ef7dc9ad3ac74949ca5db38b27378ee30f30a23cf26f9e875a11` |
| `bellard` | Bellard QuickJS 2026-06-04 | `f21745d6f4f1006f2150a89b40908fac9ee58c4836d721025dfec44d746dbff9` |
| `ng` | QuickJS-NG 0.17.0 | `a4a2e1a185853d2892a8156abc3297a00cd32b9d94408b28fa0d8a12283e73a7` |
| `density` | QuickJS-Turbo (turbo.11 density) | `49c2987c351bf63d122ac7608518da6ea127a809cdbbad9eaf85bf1d77709b8e` |
| `previous` | QuickJS-Turbo (turbo.10) | `86785bf4647ac52f1a3430c92a0d11b2f8afd0e6d85eba8a3c3c3dc8faa427cf` |
