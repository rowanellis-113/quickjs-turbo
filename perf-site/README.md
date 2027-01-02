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
| 10-target overview & `#benchmarks` | `releaseSuite` from [eight configurations](../vm/docs/benchmarks/turbo.6/multiplatform-summary.json), [Apple M1](../vm/docs/benchmarks/turbo.6/macos-arm64.json) and [Intel Mac](../vm/docs/benchmarks/turbo.6/macos-x86_64.json) | Four native V8-v7 blocks and three WASI blocks. WASI plots Micro 56 instead of RSS. Package counts reflect digest matches per engine. |
| Separate Linux & Wasmtime receipt | `releaseComparison` and [turbo.6 report](../vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) | Same binary, fresh processes, four alternating blocks per target. `blocks` stores per-launch scores; `calls` stores 32-block Linux medians in default, off, NG order. Divide peak KiB by 1,024 for MiB. |
| Workloads & package search | [release-workloads.json](data/release-workloads.json) | V8-v7 and JetStream cases on all ten targets, native Micro 56, nine five-call suites, and eight package runs ([source](../vm/docs/benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md#workload-data)). |
| Release history | `versionHistory` | Default switched to JIT at turbo.5. Show JIT off for turbo.5 and turbo.6; Node.js comparisons apply only to earlier interpreter runs. |
| Unified `#archive` drawer | `benchmarkCohort`, `heroMetrics`, `platforms`, [realworld-npm100.json](data/realworld-npm100.json), `compilerMemory` | Archived turbo.4 eight-target interpreter/WASI/npm100 cohort and turbo.9 compiler heap. |

Keep release scores and peak RSS together by engine ID, and never fill missing release measurements with archived values. For WASI, name the host and whether a Layer 2 callback was bound. Store incomplete suites as `null` and note alternate stack limits.

Keep `#abi-jit` in [index.html](index.html) aligned with [ABI-AND-BASELINE-JIT.md](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) and [WASM32-TURBO.md](../vm/docs/architecture/wasm/WASM32-TURBO.md).

From the repository root:
- `python3 -B vm/ci/generate_release_suite.py` rebuilds `releaseSuite`, JIT `versionHistory` entries, and `release-workloads.json`.
- `python3 -B vm/ci/generate_readme_charts.py --check` checks the 12 README dark/light SVGs (current overview, architecture, and archived charts).
- `python3 -B vm/ci/check_release_peers.py` verifies all documents, ten target views, both execution-mode panels, and the rendered DOM.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
