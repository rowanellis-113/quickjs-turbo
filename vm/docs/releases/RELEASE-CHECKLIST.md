# QuickJS-Turbo Release Checklist (`v<X.Y.Z>-turbo.<N>`)

## 1. Version & Release Notes
- [ ] Bump `vm/VERSION` (never edit root upstream `VERSION`)
- [ ] Add `vm/docs/releases/v<X.Y.Z>-turbo.<N>.md` (highlights, perf/footprint, stability fixes, known limits, credits)
- [ ] Update `vm/docs/architecture/common/PRODUCTION.md` if bytecode version or public ABI changed
- [ ] Update release-notes assertions in `vm/ci/test_ci_helpers.py` for the new version

## 2. Benchmarks, Receipts & Charts (When Perf / Memory Changed)
- [ ] Re-measure affected platforms and archive receipts/reports under `vm/docs/benchmarks/turbo.<N>/` (optionally tag `bench-src-<sha>`)
- [ ] Update `perf-site/data/benchmarks.json` (latest version, platform/WASI/100-npm data, append `history` entry)
- [ ] Update paths in `vm/ci/generate_readme_charts.py` and regenerate all 10 README SVGs
- [ ] Re-record `vm/docs/architecture/common/assets/cdp-inspector.webp` if CDP / DevTools UX changed

## 3. Documentation & Cross-Links
- [ ] `README.md` (release badge, SDK links, benchmark table headers & report links, Documentation table)
- [ ] `docs/docs/quickjs-turbo.md` (title, What's new, SDK & benchmark links)
- [ ] `vm/README.md` and `vm/docs/architecture/common/PRODUCT-BASELINE.md`
- [ ] Affected platform docs (`WASM32-TURBO.md`, `BUILDING.md`, `ANDROID-NDK.md`, architecture release docs)
- [ ] Sync SHA-256 digests in `vm/tools/common/bench/bootstrap.py` and `vm/tools/common/bench/docker/Dockerfile` if any external toolchain version bumped

## 4. Pre-Merge Gates
- [ ] Local gates green: formatters (`native`/`python`/`cmake`), contracts & arch boundaries, charts & `perf-site` DOM, `test_ci_helpers.py`, `release_version.py --tag`, 0 CRLF, 0 edits to pinned upstream/frozen files
- [ ] Close external audit sign-off for major engine/WASI/CDP/security changes
- [ ] Open PR to `main` and confirm `ci.yml` (incl. `macos-arm64`), `debugger.yml`, `test262.yml`, and `bench-image.yml` pass
- [ ] Trigger `stability.yml` (8-platform L2 `mode=full`) and confirm green (plus smoke-run `fuzz-continuous.yml` if fuzzers changed)

## 5. Tag, Publish & Post-Release Smoke
- [ ] Merge PR to `main`; verify `pages.yml` and GHCR `quickjs-turbo-bench:latest` (Public) updated
- [ ] Create and push annotated tag `v<X.Y.Z>-turbo.<N>` on `main`; confirm `release.yml` passes
- [ ] Spot-check Release page: `SHA256SUMS.txt`, `gh attestation verify` (SLSA), relocated `pkg-config` from extracted SDK, anonymous `docker pull`, live `perf-site`
