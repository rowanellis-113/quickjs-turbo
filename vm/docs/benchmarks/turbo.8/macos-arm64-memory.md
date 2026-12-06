# macOS ARM64 memory measurements

The Apple M1 Pro source Release candidate (`9d514a5f`) used less heap after compiling all three source bundles than both the prior native build and Stock. Peak resident memory during execution varied by workload. The same-host controls were the same-source portable build, the prior native build (`dc8a3947`) and QuickJS-NG 0.17.0 Stock. All measurements used macOS 27.2.1. The [receipt](macos-arm64-memory.json) records the binary and workload hashes, run order, process IDs and observations.

## Peak resident memory during execution

Each value is the median of the child processes' lifetime peak RSS in MiB. The macOS runner read `ru_maxrss` in bytes via `wait4` and divided by 1,048,576. The four-engine performance run used 176 serial launches in alternating order. Each V8 and microbench launch ran the complete driver (including sort_bench for the microbench process). JetStream ran each of 17 cases in its own process in each of two blocks.

| Workload | Processes per engine | Candidate | Portable | Prior native | Stock |
|---|---:|---:|---:|---:|---:|
| V8-v7 | 4 | 164.77 | 162.98 | 164.67 | 162.61 |
| microbench | 6 | 8.82 | 8.55 | 10.34 | 8.48 |
| JetStream-17, median across processes | 34 | 10.27 | 9.33 | 12.25 | 10.89 |
| ↳ typescript-octane, highest-memory case | 2 | 223.09 | 213.73 | 251.11 | 130.62 |

On typescript-octane the candidate used 92.48 MiB more peak RSS than Stock (+70.8%) and 28.02 MiB less than the prior native build. An independent four-block run of the same case and binaries reproduced the difference, with medians of 223.10 MiB for the candidate and 130.80 MiB for Stock. Both sets of samples are recorded separately. The JetStream median describes a typical process across cases and cannot serve as the peak memory budget for the suite.

## Heap after compilation and garbage collection

Each process loaded one bundle as text, compiled it with `new Function`, retained the function on `globalThis`, released the local source reference and invoked `std.gc()`. The function body was never called. The table uses the median byte count from the `memory allocated` row of the CLI's `-d` report, which includes runtime overhead. The receipt also contains the separate `memory used` count. Each of the 12 bundle/engine combinations ran four times in fresh processes, reversing the launch order on alternate blocks. Every repeat within a combination had the same allocated byte count.

| Source bundle | Candidate bytes | Portable bytes | Prior native bytes | Stock bytes | Candidate vs Stock |
|---|---:|---:|---:|---:|---:|
| acorn.bundle.js | 753,344 | 690,168 | 1,596,784 | 1,416,832 | −46.8% |
| prettier.bundle.js | 2,576,960 | 2,289,560 | 6,090,248 | 5,153,216 | −50.0% |
| typescript-compiler.js | 2,716,376 | 2,470,240 | 6,892,496 | 6,169,960 | −56.0% |

Portable had the lowest post-GC allocation on all three bundles. These measurements cover retained allocations after compilation. The typescript-octane workload above also executes the compiler, and the lifetime RSS measurement includes its high-water mark. Neither measurement identifies which allocations account for that peak.

Use JetStream revision `06785cf861ac44855f168cbbe829278c2802e6de`. The acorn and prettier inputs are under `web-tooling-benchmark/dist/`, and the TypeScript input is `Octane/typescript-compiler.js`. To repeat the heap measurement, run the argument vector in the receipt from the bundle's directory, substituting its basename. Use a fresh process for each observation with normal ASLR, the default allocator and no QJS feature overrides. The three input hashes match the [Linux compiler-memory study](compiler-memory-bundles.json). The Apple Silicon comparisons use only the four macOS binaries listed here. The Node RSS comparison in the project README was measured on Linux x86-64.
