# QuickJS-Turbo Performance & Landing Site (`perf-site`)

Static, zero-build site for **QuickJS-Turbo** four-platform release benchmarks, Linux x86-64 score history and engine architecture.

## Local Preview

```sh
python3 -m http.server 8080 --directory perf-site
# Open http://localhost:8080
```

## Updating Benchmark History for a New Release

Release measurements and version history live in [`data/benchmarks.json`](data/benchmarks.json).

1. Record the new version in vm/VERSION. Keep one receipt per measured platform with the engine commit, SHA-256 digests, build options, workload hashes and raw runs. Run Turbo default, density, the previous release, stock NG, Bellard QuickJS and Node with --jitless in the same session on each platform.
2. Update the four platform panels, Linux hero cards, README tables and release report from the matching receipts. Include the pre-PR control when measured. Use null for an incomplete suite, and publish any alternate stack limit as a separate comparison.
3. End versionHistory with the previous release and current Linux x86-64 release, both measured in the new session with their same-host peers. Preserve earlier dated measurements. Run python3 vm/tools/x86/linux/check-release-peers.py from the repository root before deploying.
4. Keep the `#abi-jit` section in [`index.html`](index.html) synchronized with [`vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt`](../vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt), clearly distinguishing the shipping register-frame ABI from the proposed Baseline JIT roadmap.

## Deployment

Pushing changes under `perf-site/**` to `main` automatically deploys to GitHub Pages via [`.github/workflows/pages.yml`](../.github/workflows/pages.yml).
