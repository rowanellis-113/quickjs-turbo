# Apple M1 benchmarks for PR #56

On December 19, 2026, [`803b431`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c2cbcdfe07cf125e3e3b65827fa5fba29) scored 0.76% below the published turbo.3 build on V8-v7. The other three suites were within 0.3% of turbo.3. All three engines passed the 17 JetStream checks and matched Node.js on all 100 npm workloads.

This comparison covers all changes between the measured revision and the turbo.3 tag. It cannot isolate the effect of [PR #56](https://github.com/rowanellis-113/quickjs-turbo/pull/56). The [published release results](../turbo.3/BENCHMARK-turbo.3.md) cover a larger set of engines and platforms.

[All 181 cases](macos-arm64-pr56.csv) · [971 process samples, checks and input hashes](macos-arm64-pr56.json)

[NSH root `JS_Call` results](nsh-jscall-macos-arm64-pr56.md) cover six additional cases in a separate run.

## Same-host results

| Suite | Blocks | 803b431 | turbo.3 | NG 0.18.0 | Throughput vs turbo.3 | Throughput vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| V8-v7 (score ↑) | 4 | 3,496.8 | 3,523.5 | 1,835.5 | -0.76% | 1.905× |
| JetStream-17 (ms ↓) | 2 | 77.912 | 78.135 | 131.214 | +0.29% | 1.684× |
| micro56 (ns/op ↓) | 2 | 21.475 | 21.449 | 38.218 | -0.12% | 1.780× |
| npm 100 (ms ↓) | 2 | 19.080 | 19.091 | 24.611 | +0.06% | 1.290× |

Throughput uses the candidate score divided by the baseline score for V8 and the baseline time divided by the candidate time for the other suites. Each baseline ran again on the same host. Small differences may reflect scheduling or run-to-run variation.

V8 trailed turbo.3 in three of four blocks. RayTrace trailed in all four, with a 1.27% lower median score. On JetStream, `async-fs` took 59.340 ms versus 67.052 ms for turbo.3, a 13.00% throughput gain. Only five of the 17 JetStream workloads were faster overall.

## Variation by block

| Suite | Block | 803b431 | turbo.3 | NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| V8-v7 | 1 | 3,488.616 | 3,485.740 | 1,826.453 |
| V8-v7 | 2 | 3,475.706 | 3,522.219 | 1,826.002 |
| V8-v7 | 3 | 3,505.051 | 3,529.097 | 1,848.450 |
| V8-v7 | 4 | 3,506.690 | 3,524.805 | 1,844.478 |
| JetStream-17 | 1 | 77.905 | 78.185 | 131.201 |
| JetStream-17 | 2 | 77.918 | 78.083 | 131.225 |
| micro56 | 1 | 21.490 | 21.449 | 38.252 |
| micro56 | 2 | 21.460 | 21.450 | 38.183 |
| npm 100 | 1 | 19.067 | 19.071 | 24.623 |
| npm 100 | 2 | 19.092 | 19.110 | 24.598 |

## Memory and elapsed time

| Suite | 803b431 MiB | turbo.3 MiB | NG MiB | 803b431 s | turbo.3 s | NG s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| V8-v7 | 163.32 | 163.35 | 160.98 | 23.78 | 23.75 | 32.36 |
| JetStream-17 | 10.08 | 9.78 | 10.53 | 17.88 | 17.87 | 26.00 |
| micro56 | 8.57 | 8.55 | 7.41 | 33.69 | 33.65 | 34.93 |
| npm 100 | 4.75 | 4.78 | 3.71 | 5.70 | 5.69 | 6.97 |

Memory is the median peak RSS reported by Darwin `wait4`, taking the median across blocks for each case first. Elapsed time is the mean per block of the sum of process durations. It includes startup, warmup and in-process checks. Separate validation runs are excluded.

## npm body time by category

| Category | Packages | 803b431 ms | turbo.3 ms | NG ms |
| --- | ---: | ---: | ---: | ---: |
| Parsers & AST | 10 | 49.718 | 49.675 | 62.069 |
| Schema & Validation | 9 | 6.736 | 6.774 | 8.358 |
| Markdown & Templates | 7 | 18.235 | 18.152 | 25.999 |
| Data Formats | 10 | 34.811 | 34.773 | 41.967 |
| Date & Time | 6 | 8.605 | 8.606 | 10.783 |
| Crypto & IDs | 9 | 22.059 | 22.025 | 28.921 |
| Binary & Compression | 7 | 24.993 | 24.986 | 27.851 |
| State & Reactivity | 9 | 11.678 | 11.781 | 13.469 |
| Web & Routing | 8 | 12.829 | 12.909 | 18.179 |
| Strings, Glob & Search | 9 | 28.895 | 28.866 | 52.685 |
| Math & Geometry | 8 | 16.756 | 16.708 | 19.348 |
| Utilities & Algorithms | 8 | 20.510 | 20.453 | 25.564 |

## Measurement details

The host ran macOS 26.5.2 on Apple M1 with Apple Clang 14.0.3. All three builds used CMake Release. The candidate and turbo.3 used `MACOS_ARM64`. Both baseline binary hashes match the [turbo.3 macOS record](../turbo.3/macos-arm64.json). The candidate still reports the turbo.3 version string.

| JSON key | Engine | Source revision |
| --- | ---: | ---: |
| `turbo` | PR #56 | `803b431c2cbcdfe07cf125e3e3b65827fa5fba29` |
| `previous` | v0.18.0-turbo.3 | `30851965c19aa2cb007acc0e5f25b08565919235` |
| `ng` | QuickJS-NG 0.18.0 | `d7215b0ad3fc2c562e8317fd9bca058fd4863804` |

Each process ran separately with normal ASLR, `TZ=UTC` and `caffeinate -ims taskpolicy -a -t 0 -l 0`. macOS did not pin processes to a specific CPU. Odd blocks ran the candidate, turbo.3 and NG in order. Even blocks reversed the order. The last two V8 blocks followed the other suites to check the variation seen in the first pair. All four blocks are included.

A local driver used the [macOS benchmark adapters](../../../tools/x86/macos/bench_macos.py) and the [npm workloads](../../../tools/common/bench/realworld-npm100/manifest.json). The JSON records each launch in order, with the process ID, timing, peak RSS, input hash and parsed results. The Node.js reference runs and the candidate prechecks are separate from the timed npm blocks.

- **V8-v7** uses V8 3.14.5.10 and the median of four full-suite scores.
- **micro56** uses the shared high-resolution clock and the geometric mean of 56 case medians. The JSON retains adaptive iteration counts and the separate `sort_bench` result.
- **JetStream-17** uses the repository subset at `06785cf861ac44855f168cbbe829278c2802e6de`. Each case ran once for compatibility. Each measured block used one cold iteration, one warmup and two timed iterations. The table gives the geometric mean of per-case medians of the block means. These body times cannot be compared with official browser scores.
- **npm 100** uses the manifest versions bundled with esbuild 0.25.12. Each bundle warms up at quarter scale. The table gives the geometric mean of per-package median body times rounded to 0.001 ms before aggregation. All 600 timed digests matched Node.js v24.22.1.
