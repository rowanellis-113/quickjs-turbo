# v0.18.0-turbo.2 (`4581f664`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-15` · Primary cohort commit: `4581f664` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,355.7 | 50.23 | 226.02 | 173.3 | 36.42 | 136.79 |
| Android arm64-v8a (PORTABLE) | 1,041.7 | 71.17 | 255.99 | 155.9 | 36.42 | 143.50 |
| Linux ARM64 (LINUX_AARCH64) | 1,387.9 | 56.45 | 209.88 | 171.8 | 36.42 | 133.28 |
| QuickJS-NG 0.18.0 | 711.2 | 103.93 | 351.03 | 154.3 | 36.42 | 137.22 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Linux `LINUX_AARCH64` | Stock NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `Air` | 70.90 | 70.09 | 68.19 | 97.32 |
| `delta-blue` | 170.06 | 226.55 | 191.83 | 296.89 |
| `Babylon` | 99.63 | 122.45 | 106.88 | 125.68 |
| `cdjs` | 513.53 | 712.09 | 486.38 | 812.36 |
| `FlightPlanner` | 57.99 | 57.01 | 48.47 | 98.38 |
| `pdfjs` | 302.90 | 471.86 | 290.26 | 485.21 |
| `typescript-octane` | 3574.01 | 3744.81 | 3233.85 | 3613.68 |
| `crypto` | 162.99 | 221.89 | 141.02 | 242.84 |
| `richards` | 231.54 | 307.14 | 226.89 | 402.28 |
| `json-parse-inspector` | 85.62 | 141.58 | 70.87 | 119.14 |
| `json-stringify-inspector` | 43.64 | 44.85 | 27.70 | 196.11 |
| `acorn-wtb` | 2463.40 | 2590.89 | 2281.62 | 3858.87 |
| `prettier-wtb` | 1112.47 | 1001.97 | 1039.86 | 1103.83 |
| `async-fs` | 171.64 | 174.70 | 167.44 | 353.58 |
| `lazy-collections` | 115.94 | 100.20 | 113.25 | 119.10 |
| `js-tokens` | 135.03 | 135.65 | 137.65 | 245.53 |
| `bigint-noble-ed25519` | 260.75 | 233.92 | 247.13 | 364.70 |
