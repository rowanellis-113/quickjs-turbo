# v0.17.0-turbo.12 (`fac9250c`) · Android `arm64-v8a` (`ANDROID_ARM64`)

Host: `AWS Graviton2 · Android NDK r27c Clang 18.0.3 (API 29 static Bionic, 16 KiB PT_LOAD) · CPU 1` · Date: `2026-12-11` · Primary cohort commit: `fac9250c` · Cohort excludes `Node --jitless`.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ | JS-17 median MiB ↓ | JS-17 batch max MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Android arm64-v8a (ANDROID_ARM64) | 1,327.4 | 49.92 | 221.07 | 173.3 | 36.40 | 136.93 |
| Android arm64-v8a (PORTABLE) | 1,034.3 | 69.90 | 252.22 | 155.8 | 36.40 | 144.67 |
| Linux ARM64 (LINUX_AARCH64) | 1,350.4 | 55.57 | 209.20 | 171.7 | 36.40 | 133.15 |
| QuickJS-NG 0.17.0 | 705.4 | 103.11 | 344.93 | 154.3 | 36.40 | 127.22 |

## JetStream-17 body ms ↓

| Benchmark | Android `ANDROID_ARM64` | Android `PORTABLE` | Linux `LINUX_AARCH64` | Stock NG 0.17.0 |
| --- | ---: | ---: | ---: | ---: |
| `Air` | 73.32 | 74.11 | 71.25 | 97.30 |
| `delta-blue` | 168.34 | 225.47 | 191.08 | 284.11 |
| `Babylon` | 97.49 | 110.09 | 86.47 | 123.11 |
| `cdjs` | 499.00 | 693.40 | 484.49 | 815.62 |
| `FlightPlanner` | 55.10 | 57.35 | 49.51 | 84.62 |
| `pdfjs` | 297.86 | 441.70 | 290.09 | 485.95 |
| `typescript-octane` | 3676.94 | 3812.97 | 3461.35 | 3668.62 |
| `crypto` | 139.89 | 222.60 | 141.52 | 242.49 |
| `richards` | 225.57 | 301.53 | 240.40 | 382.28 |
| `json-parse-inspector` | 79.95 | 132.62 | 62.56 | 117.56 |
| `json-stringify-inspector` | 43.03 | 43.51 | 26.42 | 185.06 |
| `acorn-wtb` | 2440.37 | 2564.75 | 2331.56 | 3876.55 |
| `prettier-wtb` | 1141.97 | 1029.40 | 1087.49 | 1102.13 |
| `async-fs` | 165.22 | 170.46 | 171.08 | 353.55 |
| `lazy-collections` | 118.80 | 99.45 | 114.71 | 120.47 |
| `js-tokens` | 132.03 | 137.62 | 141.96 | 240.92 |
| `bigint-noble-ed25519` | 253.34 | 230.10 | 250.02 | 374.06 |
