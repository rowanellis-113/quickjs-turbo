# QuickJS-Turbo benchmarks (`perf-site`)

The site reads static JSON files. Preview it from the repository root without a build step.

## Local Preview

```sh
python3 -m http.server 8080 --directory perf-site
# Open http://localhost:8080
```

## Updating measurements

Keep `latestVersion` in [benchmarks.json](data/benchmarks.json) aligned with `vm/VERSION`. The following sets have different sources.

| View | Source | Scope |
| --- | --- | --- |
| Default vs. JIT off | `releaseSuite` from [eight configurations](../vm/docs/benchmarks/turbo.6/multiplatform-summary.json), [Apple M1](../vm/docs/benchmarks/turbo.6/macos-arm64.json) and [Intel Mac](../vm/docs/benchmarks/turbo.6/macos-x86_64.json) | Four native V8-v7 blocks and three WASI blocks. WASI shows Micro 56 because the suite has no RSS. Package counts reflect matches per engine. |
| Separate Linux and Wasmtime test | `releaseComparison` and [the turbo.6 report](../vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) | Same binary, fresh processes, four alternating blocks per target. Record the revision and NG version. Use `blocks` for per-launch scores and `calls` for the 32-block Linux medians. Both list default, off and NG in that order. Divide median peak KiB by 1,024 for MiB. |
| Workloads and package search | [release-workloads.json](data/release-workloads.json) | V8-v7 and JetStream cases on all ten configurations, native Micro 56, nine five-call comparisons and eight package runs. [Source and aggregation](../vm/docs/benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md#workload-data). |
| Release history | `versionHistory` | The default changed at turbo.5. Show JIT off for turbo.5 and turbo.6. Node.js comparisons apply only to the earlier interpreter runs. |
| Interpreter archive | `benchmarkCohort`, `executionMode`, `heroMetrics`, `platforms` | Eight-target turbo.4 archive. Keep the paired turbo.3 and turbo.4 results in the same session. |
| 100 npm packages archive | [realworld-npm100.json](data/realworld-npm100.json) | Package medians and digest checks from turbo.4. |
| Startup and compiler heap | `#memory` and `compilerMemory` | Separate turbo.3 and v0.17.0-turbo.9 experiments. |

Keep release scores and peak RSS together by engine ID. Never fill missing release measurements with an archived value. For WASI, name the host and record whether a compiler callback was bound. Record incomplete suites as `null` and label alternate stack limits.

Check `#abi-jit` in [index.html](index.html) against the [native JIT](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) and [Wasm32](../vm/docs/architecture/wasm/WASM32-TURBO.md) guides.

From the repository root, run `python3 -B vm/ci/generate_release_suite.py` after updating the measurements. It rebuilds `releaseSuite`, the JIT entries in `versionHistory` and `release-workloads.json`. Keep the six-case call harness separate from the Linux five-call result in `releaseComparison`.

Run `python3 -B vm/ci/check_release_peers.py` to verify the documents, all ten target views and both execution-mode panels. Use `python3 -B vm/ci/generate_readme_charts.py --check` for the archived SVGs.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
