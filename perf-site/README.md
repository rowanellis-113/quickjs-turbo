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
| V8-v7 with and without JIT | `releaseComparison` and [the turbo.6 report](../vm/docs/benchmarks/turbo.6/BENCHMARK-turbo.6.md) | Same binary, fresh processes, four alternating blocks per target. Record the revision and NG version. Use `blocks` for per-launch scores and `calls` for the 32-block Linux medians. Both list default, off and NG in that order. Divide median peak KiB by 1,024 for MiB. |
| Interpreter charts and history | `benchmarkCohort`, `executionMode`, `heroMetrics`, `platforms` and `versionHistory` | Eight-target turbo.4 archive. Keep the paired turbo.3 and turbo.4 results in the same session. |
| 100 npm packages | [realworld-npm100.json](data/realworld-npm100.json) | Package medians and digest checks from turbo.4. |
| Startup and compiler heap | `#memory` and `compilerMemory` | Separate turbo.3 and v0.17.0-turbo.9 experiments. |

Keep release scores and peak RSS together by engine ID. Never fill missing release measurements with an archived value. For WASI, name the host and record whether a compiler callback was bound. Record incomplete suites as `null` and label alternate stack limits.

Check `#abi-jit` in [index.html](index.html) against the [native JIT](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) and [Wasm32](../vm/docs/architecture/wasm/WASM32-TURBO.md) guides.

Run `python3 -B vm/ci/check_release_peers.py` to compare the documentation and both rendered target panels with raw samples. Use `python3 -B vm/ci/generate_readme_charts.py --check` to verify the archived SVGs.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
