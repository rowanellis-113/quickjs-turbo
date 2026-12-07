# Real-World npm 100-Library Correctness & Performance Suite

Exercises QuickJS-Turbo against **100 high-download Pure JS/TS npm packages** across 12 categories (parsers/AST, schema validation, Markdown/templates, data formats, date/time, crypto/IDs, binary/compression, state/reactivity, web/routing, strings/glob/search, math/geometry, and utilities/algorithms) plus real upstream unit tests on Tier-1 zero-dep libraries.

- **Zero repo bloat**: npm installs, esbuild bundles, and upstream test clones default to `<repo>/build/realworld-npm100/` (gitignored).
- **Differential correctness**: Node.js runs every workload first as the golden oracle; QuickJS-Turbo (and peer engines) must match all 100 deterministic output digests bit-for-bit.
- **4-engine same-host comparison**: alternating forward/reverse blocks pinned to a single CPU core comparing `QuickJS-Turbo`, unmodified `QuickJS-NG 0.17.0`, `Bellard QuickJS`, and `Node --jitless`.

## Usage

```sh
# 1. Install pinned 100 packages + esbuild into build/realworld-npm100 and bundle all 100 ESM workloads
node vm/tools/common/bench/realworld-npm100/build_bundles.mjs --install

# 2. Run 100/100 differential correctness gate (Turbo vs Node oracle)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --turbo build/release/vm/qjs --node "$(which node)" --verify-only

# 3. Run full 4-engine same-host benchmark (CPU 2, 2 alternating blocks)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --turbo /path/to/qjs-turbo \
  --ng /path/to/qjs-ng \
  --bellard /path/to/qjs-bellard \
  --node /path/to/node \
  --cpu 2 --blocks 2 \
  --out-json build/realworld-npm100/results.json \
  --out-md build/realworld-npm100/REPORT.md

# 4. Run real upstream unit tests for curated Tier-1 pure-JS libraries
python3 vm/tools/common/bench/realworld-npm100/run_upstream_tests.py \
  --turbo /path/to/qjs-turbo --node /path/to/node
```
