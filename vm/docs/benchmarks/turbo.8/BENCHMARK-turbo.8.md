# v0.17.0-turbo.8 release benchmarks

Measured December 3, 2026 on the audited release engine (`16cf76ea8470ece153967ef894000725edce8b96+turbo.8`). All four native cohorts and the whole-bundle compiler-memory benchmark ran on clean hosts with zero cross-platform CPU contention. The hashes in the receipts identify the measured executables. See [Audit & verification summary](AUDIT-SUMMARY-turbo.8.md) for the 5,203/5,203 eight-configuration test matrix and independent audit closures.

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,400.8 | 35.70 | 129.88 | 156.3 |
| Linux ARM64 | 1,368.6 | 57.62 | 210.49 | 157.5 |
| Windows x64 MSVC | 2,208.0 | 39.53 | 142.97 | 185.7 |
| Windows x64 MinGW | 2,335.5 | 37.26 | 133.28 | 185.9 |
| macOS x86-64 | 2,092.9 | 43.56 | 152.85 | 173.3 |

## Same-host peers on Linux x86-64

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.8) | 2,400.8 | 35.70 | 129.88 | 156.3 |
| Node v24.13.0 --jitless | 2,355.9 | 38.44 | 115.77 | 463.0 |
| Bellard QuickJS 2026-06-04 | 1,455.3 | 55.78 | 188.54 | 146.0 |
| QuickJS-NG 0.17.0 | 1,160.8 | 62.66 | 220.13 | 154.6 |
| QuickJS-Turbo (turbo.8 density) | 2,397.2 | 35.84 | 130.06 | 156.3 |
| QuickJS-Turbo (turbo.7) | 2,379.9 | 39.02 | 130.59 | 156.7 |

On Linux x86-64, turbo.8 scored **2,400.8** on V8-v7 (**+1.90% above Node v24.13.0 --jitless**, **1.65× Bellard QuickJS 2026-06-04**), and led Node `--jitless` on micro56 (**35.70** vs **38.44 ns/op**, **1.077×**). Node led on JetStream-17 body time (115.77 vs 129.88 ms).

## Change since v0.17.0-turbo.7

Same-session comparisons against `v0.17.0-turbo.7` (`ad10d70b`). Positive V8-v7 changes and negative latency/time/memory changes indicate improvements. Every platform improved across V8-v7, micro56, and JetStream-17:

| Platform | V8-v7 score ↑ | micro56 time ↓ | JetStream-17 body time ↓ | JetStream median peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | +0.88% | -8.52% | -0.55% | -6.39% |
| Linux ARM64 | +1.73% | -16.90% | -1.93% | +0.37% |
| Windows x64 MSVC | +0.23% | -9.62% | -1.03% | -7.63% |
| Windows x64 MinGW | +0.37% | -10.59% | -0.76% | -5.33% |

Key drivers of the turbo.8 release:
- **Multi-platform interpreter & bytecode dispatch optimization**: improved `micro56` across all four cohorts (`-8.52%` Linux x86-64, `-16.90%` Linux ARM64, `-9.62%` Windows MSVC, `-10.59%` Windows MinGW), putting Turbo ahead of `Node v24.13.0 --jitless` on `micro56` on Linux x86-64 (`1.077×`), Linux ARM64 (`1.104×`), and Windows MinGW (`1.033×`), and breaking `2,400` V8-v7 on Linux x86-64 (`2,400.8`, `+1.90%` above Node `--jitless`).
- **MinGW 96 B arena bucket empty-page retention**: eliminated steady-state page thrashing on `js-tokens` (default allocator retains one reusable empty page while custom embedder allocators retain immediate page release to preserve strict host quotas).
- **Compiler-memory & shared-source optimizations**: exact `6 + code_len` `OWN_BYTECODE_TAIL` reservation, shared immutable source slabs with single-pass $O(G \log M)$ atomic GC shrink for escaping leaf closures, AVL-indexed shared-block lookup, full `HeapProfiler` accounting, bounded Debug bytecode dumps, and a 64 KiB delta gate for glibc `malloc_trim(0)`.

## Whole-bundle compiler memory (Linux x86-64)

Four alternating blocks (`turbo.8`, `turbo.7`, stock `QuickJS-NG 0.17.0`) compiling real-world bundles via `new Function(src)` followed by `std.gc()` on Ryzen 3 3300X CPU 2. Post-compile heap drops **51.5%–58.7%** vs `turbo.7` (and **45.8%–54.0%** below stock QuickJS-NG) while compile time improves **3.8%–6.0%**:

| Bundle | Source | turbo.7 Heap | turbo.8 Heap ↓ | RssAnon ↓ | VmHWM ↓ | Compile Time ↓ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | 1,579,224 B | 766,104 B (-51.5% vs t.7 / -45.8% vs NG) | 2,390 → 1,494 KiB (-37.5%) | 7,294 → 6,654 KiB (-8.8%) | 18.70 → 17.57 ms (-6.0%) |
| `prettier.bundle.js` | 597.3 KiB | 5,911,296 B | 2,567,864 B (-56.6% vs t.7 / -49.2% vs NG) | 7,936 → 4,236 KiB (-46.6%) | 12,760 → 10,076 KiB (-21.0%) | 76.34 → 73.42 ms (-3.8%) |
| `typescript-compiler.js` | 1228.6 KiB | 6,594,520 B | 2,726,088 B (-58.7% vs t.7 / -54.0% vs NG) | 8,316 → 3,988 KiB (-52.0%) | 14,416 → 11,092 KiB (-23.1%) | 54.00 → 51.06 ms (-5.4%) |

[Raw compiler-memory measurements](compiler-memory-bundles.json)

## Workloads, configurations and hashes

- [Linux x86-64](linux-x86_64.md) · [raw measurements](linux-x86_64.json)
- [Linux ARM64](linux-aarch64.md) · [raw measurements](linux-aarch64.json)
- [Windows x64 MSVC](win64-msvc.md) · [raw measurements](win64-msvc.json)
- [Windows x64 MinGW](win64-mingw.md) · [raw measurements](win64-mingw.json)
- [macOS x86-64](macos-x86_64.md) · [raw measurements](macos-x86_64.json)
- [Audit & verification summary](AUDIT-SUMMARY-turbo.8.md)

Each configuration ran in a fresh process on the indicated logical CPU with normal ASLR. Successive blocks reversed the entire launch order. V8-v7 is the median of four complete suite scores. micro56 is the geometric mean of the 56 per-case medians across six runs; sorting uses a separate `sum_us` unit. JetStream-17 uses the same 103 pinned inputs on all platforms. Each of two measured blocks ran one cold iteration, one warmup and two timed body iterations per case. The suite is the geometric mean of the 17 per-case medians of block means. Memory is the median peak resident set (`VmHWM`) on Linux or peak working set on Windows, read at the measurement barrier. All timings exclude result validation.

Turbo ran in native Release mode with the inspector off. Density reuses the default executable with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`. Windows MSVC and MinGW each used a matching stock NG build. Linux and Windows Node launches used the official v24.13.0 binary with `--jitless`; the macOS x86-64 cohort ran on real Intel MacBookPro14,1 hardware (Core i5-7360U, Apple Clang 15.0) on December 4, 2026 against Node v26.4.0 `--jitless`, Bellard QuickJS 2026-06-04 (`-O3 -DNDEBUG`), stock QuickJS-NG 0.17.0, and `v0.17.0-turbo.5`.

MSVC stock QuickJS-NG raised a stack-limit error in `prettier-wtb` on its default-stack compatibility run. Its other 16 workloads passed (matched 16-case geometric mean: Turbo 128.67 ms vs stock NG 262.71 ms). With the same 2 MiB stack limit (`--stack-size 2048`) on both engines, all 17 passed at 143.54 ms for Turbo and 285.00 ms for stock NG. [Matched-stack measurements](win64-msvc-stack2m.json)
