# v0.17.0-turbo.7 release benchmarks

Measured December 1, 2026 on the release engine at ad10d70b9d20572bf7d7c6706b94834f48ff22b5. The hashes in the receipts identify the measured executables. SDK archive checksums are published with the release.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,375.2 | 39.06 | 131.37 | 156.7 |
| Linux ARM64 | 1,336.4 | 69.40 | 219.46 | 157.5 |
| Windows x64 · MSVC /MT | 2,166.2 | 43.64 | 146.11 | 185.6 |
| Windows x64 · MinGW | 2,320.2 | 41.54 | 135.58 | 185.9 |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.7) | 2,375.2 | 39.06 | 131.37 | 156.7 |
| Node v24.13.0 --jitless | 2,360.3 | 38.25 | 115.78 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,448.8 | 55.64 | 190.25 | 146.1 |
| QuickJS-NG 0.17.0 | 1,143.8 | 63.12 | 223.19 | 154.6 |
| QuickJS-Turbo (turbo.7 density) | 2,384.1 | 39.14 | 131.54 | 156.5 |
| QuickJS-Turbo (turbo.6) | 2,372.7 | 39.49 | 131.25 | 156.8 |
| Pre-PR #8 (e79a8ab6) | 2,337.2 | 39.03 | 131.78 | 156.7 |

On Linux x86-64, turbo.7 scored **2,375.2** on V8-v7, **0.63% above Node v24.13.0 --jitless** and **1.64× Bellard QuickJS 2026-06-04**. Node led on JetStream-17 body time (115.78 vs 131.37 ms).

## Change since PR #8

The baseline for this comparison is e79a8ab6. Positive score changes and negative time changes indicate higher performance.

| Platform | V8-v7 score | RegExp score | micro56 time | JetStream-17 body time |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | +1.63% | +11.11% | +0.08% | -0.32% |
| Linux ARM64 | +1.06% | +6.65% | -0.07% | +0.58% |
| Windows x64 · MSVC /MT | +0.43% | +11.95% | -0.28% | +0.55% |
| Windows x64 · MinGW | +2.68% | +8.21% | -0.35% | -1.26% |

## Workloads, configurations and hashes

- [Linux x86-64](linux-x86_64.md) · [raw measurements](linux-x86_64.json)
- [Linux ARM64](linux-aarch64.md) · [raw measurements](linux-aarch64.json)
- [Windows x64 MSVC](win64-msvc.md) · [raw measurements](win64-msvc.json)
- [Windows x64 MinGW](win64-mingw.md) · [raw measurements](win64-mingw.json)

Each configuration ran in a fresh process on the indicated logical CPU with normal ASLR. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs. Sorting uses a separate sum_us unit. JetStream-17 uses the same 103 pinned inputs on all platforms. Each of two measured blocks ran one cold iteration, one warmup and two timed body iterations per case. The suite is the geometric mean of the 17 per-case medians of block means. Memory is the median peak resident set on Linux or peak working set on Windows, read at the measurement barrier. All timings exclude result validation.

Turbo ran in native Release mode with the inspector off. Density reuses the default executable with QJS_DISABLE_OWN_BYTECODE_TAIL=1 and QJS_PROPERTY_IC_WARMUP=16. Windows MSVC and MinGW each used a matching stock NG build. All Node launches used the official v24.13.0 binary with --jitless. macOS SDKs are part of the release. This timing session covered the four environments above.

MSVC stock QuickJS-NG raised a stack-limit error in prettier-wtb on both default-stack attempts. Its other 16 workloads passed. With the same 2 MiB stack limit on both engines, all 17 passed at 145.67 ms for Turbo and 287.12 ms for stock NG. [Matched-stack measurements](win64-msvc-stack2m.json)

On ARM64, TypeScript body time increased 5.57% against e79a8ab6 in the two formal blocks. Four additional alternating pairs gave a median paired time change of −0.12%. The official aggregate retains the original samples. [Additional pairs](linux-aarch64-typescript-check.json)
