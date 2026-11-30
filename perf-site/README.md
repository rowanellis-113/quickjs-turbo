# QuickJS-Turbo Performance & Landing Site (`perf-site`)

Static, zero-build landing page, ABI/JIT architecture overview, and historical benchmark archive for **QuickJS-Turbo**.

## Local Preview

```sh
python3 -m http.server 8080 --directory perf-site
# Open http://localhost:8080
```

## Updating Benchmark History for a New Release

All architectural milestone snapshots and cross-platform benchmark cohorts live in [`data/benchmarks.json`](data/benchmarks.json):

1. Update `"updatedAt"`, `"latestVersion"`, and `"upstream"`.
   For the Linux release comparison, run Turbo, Node with `--jitless`, Bellard QuickJS `2026-06-04`, and stock QuickJS-NG on the same CPU and in the same session. Include the previous Turbo release and the density configuration as controls in the receipt. Publish V8-v7, micro56, JetStream-17, and peak RSS, with `sort_bench` reported separately. Run `python3 vm/tools/x86/linux/check-release-peers.py` from the repository root to check the charts against the raw measurements.
2. End `"versionHistory"` with the measured Linux release and its previous-release control. Use each build's V8-v7 medians, peak RSS and peers from that session. The date is the measurement date. Keep earlier milestones and their original comparisons in the history.
3. Update the release panel and root README from the same receipt. The archive lists the earlier platform measurements by target and measured release. Keep their original scores and reports when a platform has no new run.
4. Keep the `#abi-jit` section in [`index.html`](index.html) synchronized with [`vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt`](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt), clearly distinguishing the shipping register-frame ABI from the proposed Baseline JIT roadmap.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
