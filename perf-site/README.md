# QuickJS-Turbo Performance & Landing Site (`perf-site`)

Static, zero-build site for **QuickJS-Turbo** eight-platform release benchmarks, Linux x86-64 score history and engine architecture.

## Local Preview

```sh
python3 -m http.server 8080 --directory perf-site
# Open http://localhost:8080
```

## Updating measurements

1. In [benchmarks.json](data/benchmarks.json), keep `latestVersion` aligned with `vm/VERSION` and the published SDKs. Set `benchmarkCohort` to the version under test. Mark an unreleased build as a candidate and record the exact commit for each platform.
2. Update the platform panels, C→JS timings, Linux hero cards and README tables from the matching reports. Use `null` for an incomplete suite. List any alternate stack limit separately. Keep the previous and current Linux results from the same session at the end of `versionHistory`.
3. Update [realworld-npm100.json](data/realworld-npm100.json) from the package medians. Keep the original version labels on any archived results. Run `python3 -B vm/ci/generate_readme_charts.py` and `python3 -B vm/ci/check_release_peers.py` from the repository root.
4. Keep the `#abi-jit` section in [`index.html`](index.html) synchronized with [`vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md`](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md), clearly distinguishing the shipping register-frame ABI from the proposed Baseline JIT roadmap.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
