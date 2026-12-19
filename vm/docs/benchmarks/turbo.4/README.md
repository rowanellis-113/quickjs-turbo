# QuickJS-Turbo 0.18.0-turbo.4 candidate benchmarks

[Eight-platform results](BENCHMARK-turbo.4.md) · [Verification and source files](AUDIT-SUMMARY-turbo.4.md) · [Apple M1](macos-arm64-pr56.md) · [Intel Mac](macos-x86_64-pr56.md)

## Non-macOS data

[Non-macOS report](BENCHMARK-turbo.4-non-macOS.md) · [Version comparison](comparison.csv) · [Case repeats](repeats-by-case.csv) · [npm100](realworld-npm100.md)

On December 19, 2026, we measured [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4d304f9d0a30d61d7fa20142540407cec) and reran the [turbo.3 binaries](../turbo.3/BENCHMARK-turbo.3.md) built from `60cf9195`. This snapshot covers six non-macOS targets. The same WASI module ran under two hosts.

### Change from turbo.3

An arrow between values shows **first run → full repeat**. Higher V8 scores are better. Lower times are better. A dash means the test did not run.

| Target | V8-v7 ↑ | Micro 56 ↓ | JetStream ↓ | C→JS ↓ (20 pairs) | C→JS ↓ (32 pairs) |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64 (WSL2)](linux-x86_64.md) | +0.39% | -0.24% | -0.23% | +2.87% | +3.54% |
| [Linux ARM64](linux-aarch64.md) | -0.76% | +3.05% → -0.44% | -0.92% | -0.49% | — |
| [Android ARM64](android-arm64.md) | -2.75% → -0.43% | +2.43% → -0.96% | -1.07% | -0.97% | — |
| [Windows MSVC](win64-msvc.md) | -0.47% | +0.66% | -0.44% | +0.66% | +0.61% |
| [Windows MinGW](win64-mingw.md) | -0.56% | +0.46% | -0.93% | +0.07% | +0.31% |
| [WASI · Wasmtime](wasm32-wasi.md) | -3.31% → -1.29% | -0.46% | -1.74% | -1.22% | -0.65% |
| [WASI · Node.js](wasm32-wasi.md) | +0.94% | +0.20% | -2.72% | — | — |

The Linux x86-64 five-call average took longer in 27 of 32 pairs. On MSVC, `mount_component` took 3.96% longer in the same comparison. See the [per-call results](calls.csv) for the five-block runs and both paired comparisons.

Android used static Bionic binaries on a Graviton2 Linux host. JetStream covers 17 cases on native targets and Android, and 11 under WASI. Micro 56 excludes `sort_bench` everywhere. The [WASI report](wasm32-wasi.md) also preserves the original 57-case values.

### Find the data

| File | Contents |
| --- | --- |
| [comparison.csv](comparison.csv) | Candidate and baseline results by target, metric, unit, run count and source. Each repeat has its own row. |
| [repeats-by-case.csv](repeats-by-case.csv) | First and repeat results side by side. `worse_pairs` counts lower V8 scores or longer times for the candidate. |
| [comparison-by-case.csv](comparison-by-case.csv) | All 591 primary case comparisons, including cases without a repeat. |
| [calls.csv](calls.csv) | Five C→JS calls, the JS loop control, and both aggregates. `five_calls` excludes the control. `all_six` includes it. |
| [summary.csv](summary.csv) · [summary.json](summary.json) | Primary results for all engines, plus repeat details and compatibility exceptions in JSON. |
| [raw/](raw/) · [SHA256SUMS](SHA256SUMS) | Samples, repeat records and checksums. The individual platform reports link from the table above. |

Each percentage uses `100 × (candidate / baseline − 1)`. In the comparison tables, `runs` counts blocks per engine on native targets and Android, or runs per case for WASI. Native JetStream blocks include two body timings. Each paired C→JS block runs both versions, reversing their order in the next block.

In the repeat table, `full` covers a complete suite, `selected` covers a subset and `paired` identifies the two-version call runs. The `array_for` selector also matched `array_for_in` and `array_for_of`. Those rows carry the label `prefix`. The labels `wasmtime` and `node` distinguish WASI hosts. The call files use `wasm32-wasi` for Wasmtime.

### Coverage notes

All three Turbo builds matched the Node.js reference for [100 of 100 packages](realworld-npm100.md). Bellard QuickJS completed 99 on each host. The native build reported a missing `DOMException` for `p-queue`. The WASI runs returned no result marker. Stock QuickJS-NG reached its stack limit on [MSVC](win64-msvc.md) in `prettier-wtb`, so its JetStream aggregate is blank.

The [custom allocator experiment](custom-allocator.md) predates this run. The checksum manifest covers the non-macOS files, including this index.
