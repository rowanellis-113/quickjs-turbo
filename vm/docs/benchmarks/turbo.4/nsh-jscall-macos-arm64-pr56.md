# Apple M1 · NSH root `JS_Call` benchmarks for PR #56

The three reactive workloads took **238.95 ns/call** on [`803b431`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c2cbcdfe07cf125e3e3b65827fa5fba29), **238.27 ns/call** on turbo.3 and **349.52 ns/call** on QuickJS-NG 0.18.0. The candidate had 1.46× the reactive throughput of stock NG. Its 0.29% time difference from turbo.3 was small compared with variation between blocks.

[All 216 launches and build hashes](nsh-jscall-macos-arm64-pr56.json) · [Summary CSV](nsh-jscall-macos-arm64-pr56.csv) · [V8, JetStream, micro56 and npm 100](macos-arm64-pr56.md)

## Main comparison

Times are nanoseconds per call except for the JS loop, measured in nanoseconds per iteration. Lower times are better. Each case uses the median of 30 launches for each configuration. The last two rows use geometric means of the case medians.

| Case | 803b431 | turbo.3 | No filter | No min frame | Portable | NG 0.18.0 | Time vs turbo.3 | Throughput vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 19.20 | 18.60 | 18.70 | 19.25 | 18.85 | 18.45 | +3.23% | 0.96× |
| `closure_leaf` | 29.40 | 29.55 | 29.55 | 20.70 | 19.20 | 20.55 | -0.51% | 0.70× |
| `js_loop_closure_leaf` | 21.85 | 21.90 | 21.90 | 30.75 | 30.25 | 37.65 | -0.23% | 1.72× |
| `reactive_thunk` | 147.65 | 146.95 | 248.45 | 148.80 | 148.45 | 216.20 | +0.48% | 1.46× |
| `prop_getter_thunk` | 218.10 | 212.85 | 333.75 | 216.35 | 212.80 | 257.90 | +2.47% | 1.18× |
| `mount_component` | 423.70 | 432.50 | 572.80 | 429.00 | 426.85 | 765.80 | -2.03% | 1.81× |
| **All six** | 74.30 | 73.90 | 91.18 | 74.37 | 72.70 | 92.08 | +0.54% | 1.24× |
| **Reactive 1–3** | 238.95 | 238.27 | 362.15 | 239.92 | 238.02 | 349.52 | +0.29% | 1.46× |

The candidate took 2.03% less time to mount a component and 2.47% more time for the property getter than turbo.3. The closure called directly from C took 29.40 ns on the candidate versus 20.55 ns on NG. The JS loop calling that same closure took 21.85 ns/iteration versus 37.65 ns/iteration on NG.

## Variation and repeat measurements

The first six blocks followed the [turbo.3 protocol](../turbo.3/nsh-jscall-macos-arm64.md). Timings varied across all three default builds, so we added 24 blocks with the same executables and kept every sample. A separate six-block repeat used the same settings. It is excluded from the 30-block summary.

| Blocks | Geometric mean (ns) | 803b431 | turbo.3 | NG 0.18.0 | Time vs turbo.3 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Initial six (subset) | All six | 71.69 | 70.21 | 97.54 | +2.11% |
| Initial six (subset) | Reactive 1–3 | 229.77 | 224.62 | 357.30 | +2.29% |
| All 30 | All six | 74.30 | 73.90 | 92.08 | +0.54% |
| All 30 | Reactive 1–3 | 238.95 | 238.27 | 349.52 | +0.29% |
| Separate six | All six | 70.46 | 69.59 | 85.78 | +1.25% |
| Separate six | Reactive 1–3 | 227.88 | 225.02 | 326.60 | +1.27% |

In the 30-block comparison, reactive geometric means ranged from 216.22 to 271.67 ns/call for the candidate and 205.50 to 266.33 ns/call for turbo.3. The candidate was faster in 13 of 30 paired blocks. The historical turbo.3 result of 172.94 ns/call came from a different session. All ratios above use the same-session rerun. Background load varied and macOS did not pin the processes to one core.

## Method

On 2026-12-19 we used an Apple M1 running macOS 26.5.2, Apple Clang 14.0.3, CMake Release libraries and the [unchanged C benchmark](../../../tools/common/bench/nsh_root_jscall_microbench.c). The program simulates reactive signals and renderer callbacks. The timings cover the calls and exclude end-to-end rendering.

We compiled the same driver with `-std=c11 -O3 -DNDEBUG -Wall -Wextra`, the shared upstream header, each static `libqjs.a` and `-lm`. The native builds used `MACOS_ARM64` at `803b431` and `30851965`. The portable build used `803b431` and stock NG used `d7215b0a`. The two diagnostic columns run the candidate binary with only `QJS_DISABLE_STRAIGHTLINE_FILTER=1` or `QJS_DISABLE_MIN_CALL_FRAME=1`, respectively.

Each block ran six fresh processes serially in table order, reversing that order on alternate blocks. The driver ran under `caffeinate -ims taskpolicy -a -t 0 -l 0` with normal ASLR. Each case warmed up for 2,000 operations. The first three cases measured 500,000 operations each, the two thunks measured 200,000 each and component mount measured 100,000. Timing used `CLOCK_MONOTONIC`.
