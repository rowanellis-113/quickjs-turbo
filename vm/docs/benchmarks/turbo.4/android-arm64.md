# v0.18.0-turbo.4 (`faa017e4`) · Android `arm64-v8a` (`ANDROID_ARM64`)

`AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · `2026-12-19` · Build `faa017e4` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,286.2 | 51.19 | 219.26 | 173.1 | 48.85 | 149.88 |
| Android arm64-v8a (PORTABLE) | 1,043.3 | 69.99 | 253.09 | 155.9 | 48.85 | 133.81 |
| Android arm64-v8a (0.18.0-turbo.3) | 1,322.6 | 49.98 | 221.64 | 173.2 | 48.85 | 149.76 |
| Linux ARM64 (LINUX_AARCH64) | 1,371.4 | 56.62 | 203.92 | 171.8 | 48.85 | 154.05 |
| QuickJS-NG 0.18.0 | 709.1 | 103.05 | 347.63 | 154.3 | 48.85 | 138.38 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Android turbo.3 | Linux `LINUX_AARCH64` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `Air` | 64.51 | 69.49 | 64.85 | 62.07 | 96.28 |
| `delta-blue` | 168.50 | 223.95 | 169.53 | 163.18 | 278.64 |
| `Babylon` | 96.20 | 111.56 | 96.67 | 86.48 | 121.91 |
| `cdjs` | 520.72 | 701.11 | 525.83 | 514.08 | 920.24 |
| `FlightPlanner` | 52.50 | 57.68 | 55.05 | 48.56 | 87.05 |
| `pdfjs` | 303.22 | 448.54 | 298.31 | 314.84 | 495.12 |
| `typescript-octane` | 3661.60 | 3800.96 | 3708.45 | 3221.54 | 3655.66 |
| `crypto` | 143.32 | 220.33 | 140.17 | 142.67 | 242.81 |
| `richards` | 231.11 | 299.83 | 228.82 | 228.57 | 382.44 |
| `json-parse-inspector` | 79.85 | 131.46 | 80.29 | 65.04 | 117.03 |
| `json-stringify-inspector` | 42.92 | 43.14 | 43.16 | 26.17 | 185.52 |
| `acorn-wtb` | 2505.46 | 2720.20 | 2438.29 | 2270.24 | 3892.11 |
| `prettier-wtb` | 1072.61 | 1003.53 | 1097.90 | 1018.04 | 1112.32 |
| `async-fs` | 160.10 | 177.47 | 181.86 | 162.83 | 354.48 |
| `lazy-collections` | 115.70 | 103.09 | 118.38 | 112.18 | 120.20 |
| `js-tokens` | 135.28 | 137.34 | 135.47 | 142.94 | 246.19 |
| `bigint-noble-ed25519` | 257.84 | 233.13 | 254.61 | 245.50 | 364.16 |
