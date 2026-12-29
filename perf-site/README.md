# QuickJS-Turbo benchmarks (`perf-site`)

The site reads static JSON files. Preview it from the repository root without a build step.

## Local Preview

```sh
python3 -m http.server 8080 --directory perf-site
# Open http://localhost:8080
```

## Updating measurements

1. Keep `latestVersion` in [benchmarks.json](data/benchmarks.json) aligned with `vm/VERSION` and the published SDK. Set `benchmarkCohort` and `executionMode` to the build and execution mode under test. Label candidates and record each target’s commit.
2. Use each report for its platform panel, C→JS timings, Linux charts and README tables. Record incomplete suites as `null`. Report alternate stack limits separately. End `versionHistory` with the two Linux builds from the same session.
3. Use package medians for [realworld-npm100.json](data/realworld-npm100.json). Preserve version labels on archived tests.
4. Check `#abi-jit` in [`index.html`](index.html) against [`vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md`](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) so the shipped strict-W^X Baseline JIT defaults and opt-out controls stay accurate.

The overview pairs V8-v7 scores and peak process RSS by engine ID in `heroMetrics`. Keep both metrics from the same runs. The QBC cold-start example and compiler heap archive each have their own version labels.

Regenerate the charts with `python3 -B vm/ci/generate_readme_charts.py`. Run `python3 -B vm/ci/check_release_peers.py` to verify the tables and rendered panels.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
