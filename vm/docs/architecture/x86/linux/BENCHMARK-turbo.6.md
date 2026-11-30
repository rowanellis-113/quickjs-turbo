# v0.17.0-turbo.6 Linux x86-64 release benchmark

On Linux x86-64, turbo.6 scored **2,415.0 on V8-v7** (2.06× stock QuickJS-NG 0.17.0) and averaged **35.96 ns/op on micro56** (1.59× stock). Against turbo.5 in the same session, the V8-v7 score changed by **-0.74%** and micro56 latency by **+0.39%**.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | sort_bench sum_us ↓ | V8-v7 peak RSS |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.6) | 2,415.0 | 35.96 | 0.500 | 156.6 MiB |
| QuickJS-Turbo (turbo.5) | 2,433.0 | 35.82 | 0.500 | 156.6 MiB |
| QuickJS-NG 0.17.0 | 1,171.5 | 57.14 | 1.660 | 154.6 MiB |

## Measurement

Measured on November 30, 2026 on an AMD Ryzen 3 3300X, Ubuntu 24.04 under WSL2, pinned to logical CPU 2 with normal ASLR. All images used GCC 13.3.0, CMake Release flags `-O3 -DNDEBUG` and one build job. Both Turbo builds used the Linux native product configuration with the debugger disabled. Stock used the unmodified pinned QuickJS-NG tree.

Each block launched turbo.6, turbo.5 and stock in fresh processes. The following block reversed that order. Suites ran serially. The V8-v7 score and peak RSS are medians across four launches per image. Peak RSS was read by GNU time. Micro56 is the geometric mean of the 56 per-case medians across six launches per image. The separately reported sort_bench uses the upstream sum_us unit.

V8-v7 used the eight version-7 programs from the V8 3.14.5 source tree and the original calibration, validation and score formatting. The QuickJS host mapped the two timer reads in base.js to the monotonic millisecond clock performance.now(). The microbench run used the unmodified tests/microbench.js and its own clock and calibration. [V8 corpus](https://github.com/v8/v8/tree/89e18f5599cb4cd462cb1ed324addd7388fb4d60/benchmarks)

## Run-to-run variation

| Engine | Four V8-v7 scores in launch order |
| --- | --- |
| QuickJS-Turbo (turbo.6) | 2,419.0, 2,418.0, 2,412.0, 2,302.0 |
| QuickJS-Turbo (turbo.5) | 2,438.0, 2,245.0, 2,440.0, 2,428.0 |
| QuickJS-NG 0.17.0 | 1,176.0, 1,137.0, 1,167.0, 1,176.0 |

| Engine | Per-launch micro56 range (ns/op) |
| --- | ---: |
| QuickJS-Turbo (turbo.6) | 33.54 to 36.31 |
| QuickJS-Turbo (turbo.5) | 35.40 to 36.29 |
| QuickJS-NG 0.17.0 | 52.71 to 57.52 |

## Binary provenance

| Engine | Source commit | qjs SHA-256 |
| --- | --- | --- |
| QuickJS-Turbo (turbo.6) | `681502ebdae3374768bb4a040a37c395fc41adc8` | `45729e1bd2020b56941cf99844bd89fccce2d76f1da956e8528027654929c6d0` |
| QuickJS-Turbo (turbo.5) | `f48185a0f7a7f0d59c643ba177a278c4d92794d2` | `bf449d14e928e372744e7a8cb78e87767f9918163098e54a6671d1cf2ce6edaf` |
| QuickJS-NG 0.17.0 | `7b5f588e0f9b643e2996f291bfc861abeaceddc2` | `097820648e86d0ccb2c8ec28c5f69012e1db5dcbb14957c992d7ffb485a156a2` |

[Raw runs, compiler settings, workload hashes and all per-case results](benchmarks/v0.17.0-turbo.6.json)

JetStream-17 and the Node and Bellard comparisons remain available in the separately dated [hardware cohorts](../../common/PRODUCT-BASELINE.txt).
