# v0.17.0-turbo.11 (`6508eeea`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-09` · Primary cohort commit: `6508eeea` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,322.6 | 50.45 | 224.87 | 173.2 | 36.26 | 136.93 |
| Android arm64-v8a (PORTABLE) | 1,052.2 | 69.33 | 252.43 | 155.8 | 36.26 | 144.70 |
| Linux ARM64 (LINUX_AARCH64) | 1,359.6 | 56.06 | 209.08 | 171.7 | 36.26 | 133.24 |
| QuickJS-NG 0.17.0 | 708.2 | 102.38 | 343.66 | 154.3 | 36.26 | 116.82 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Linux `LINUX_AARCH64` | Stock NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `Air` | 74.37 | 72.80 | 70.00 | 96.45 |
| `delta-blue` | 167.58 | 225.20 | 165.58 | 277.37 |
| `Babylon` | 96.49 | 121.17 | 85.50 | 121.98 |
| `cdjs` | 501.23 | 694.22 | 477.42 | 804.91 |
| `FlightPlanner` | 53.17 | 57.00 | 47.67 | 84.57 |
| `pdfjs` | 301.06 | 432.89 | 287.28 | 484.07 |
| `typescript-octane` | 3682.71 | 3802.10 | 3487.97 | 3656.90 |
| `crypto` | 158.49 | 227.84 | 159.83 | 245.81 |
| `richards` | 264.66 | 299.44 | 238.86 | 381.49 |
| `json-parse-inspector` | 81.01 | 135.20 | 63.24 | 116.55 |
| `json-stringify-inspector` | 42.89 | 43.09 | 27.10 | 186.44 |
| `acorn-wtb` | 2456.65 | 2545.33 | 2293.39 | 3874.71 |
| `prettier-wtb` | 1142.05 | 1014.27 | 1069.76 | 1108.22 |
| `async-fs` | 162.78 | 171.70 | 181.42 | 353.48 |
| `lazy-collections` | 118.78 | 98.55 | 114.45 | 121.63 |
| `js-tokens` | 133.72 | 134.41 | 150.03 | 241.72 |
| `bigint-noble-ed25519` | 255.75 | 227.27 | 246.77 | 363.81 |
