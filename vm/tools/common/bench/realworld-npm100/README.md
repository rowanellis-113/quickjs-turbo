# Real-World npm 100-Library Correctness & Performance Suite

Exercises QuickJS-Turbo against **100 high-download Pure JS/TS npm packages** across 12 categories (parsers/AST, schema validation, Markdown/templates, data formats, date/time, crypto/IDs, binary/compression, state/reactivity, web/routing, strings/glob/search, math/geometry, and utilities/algorithms) plus real upstream unit tests on Tier-1 zero-dep libraries.

- **Zero repo bloat**: npm installs, esbuild bundles, and upstream test clones default to `<repo>/build/realworld-npm100/` (gitignored).
- **Differential correctness**: Node.js runs every workload first as the golden oracle; Native `QuickJS-Turbo` and `WASM32_TURBO` (Wasmtime + Node `node:wasi`) must match all 100 deterministic output digests bit-for-bit (`TZ=UTC` is applied automatically whenever WASI engines are enabled so `dayjs` matches deterministically).
- **Native & WebAssembly 4-engine comparison**: alternating forward/reverse blocks pinned to a single CPU core comparing `QuickJS-Turbo` / `WASM32_TURBO`, `PORTABLE`, `Bellard 260604`, and unmodified `QuickJS-NG 0.17.0` (plus optional `Node --jitless`).

## Usage

```sh
# 1. Install pinned 100 packages + esbuild into build/realworld-npm100 and bundle all 100 ESM workloads
node vm/tools/common/bench/realworld-npm100/build_bundles.mjs --install

# 2. Run 100/100 differential correctness gate (Native Turbo + WASM32_TURBO vs Node oracle)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --turbo build/release/vm/qjs \
  --wasm-turbo build/wasi/vm/qjs \
  --wasmtime "$WASMTIME" \
  --node "$(which node)" \
  --verify-only

# 3. Run Native 4-engine same-host benchmark (Turbo, PORTABLE, Bellard, NG; CPU 2, 2 alternating blocks)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --turbo /path/to/qjs-turbo \
  --portable /path/to/qjs-portable \
  --bellard /path/to/qjs-bellard \
  --ng /path/to/qjs-ng \
  --node /path/to/node --no-node-jitless \
  --cpu 2 --blocks 2 \
  --out-json build/realworld-npm100/native.json \
  --out-md build/realworld-npm100/NATIVE-REPORT.md

# 4. Build matched WASI peer binaries (WASM32_TURBO, PORTABLE, pinned stock NG 0.17, optional Bellard)
python3 -B vm/tools/wasm/build_wasi_peers.py \
  --wasi-sdk "$WASI_SDK" --bellard-src /path/to/quickjs-2026-06-04 \
  --out-dir build/wasi-peers/bin

# 5. Run WebAssembly WASI 4-engine benchmark (WASM32_TURBO, PORTABLE, Bellard, NG on Wasmtime + Node v24 WASI)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --wasm-turbo build/wasi-peers/bin/qjs-wasm-turbo.wasm \
  --wasm-portable build/wasi-peers/bin/qjs-wasm-portable.wasm \
  --wasm-bellard build/wasi-peers/bin/qjs-wasm-bellard.wasm \
  --wasm-ng build/wasi-peers/bin/qjs-wasm-ng.wasm \
  --wasmtime "$WASMTIME" \
  --node /path/to/node --no-node-jitless \
  --wasm-runtimes wasmtime,node \
  --cpu 2 --blocks 2 \
  --out-json build/realworld-npm100/wasm.json \
  --out-md build/realworld-npm100/WASM-REPORT.md

# 6. Or invoke through the unified benchmark entrypoint (vm/tools/common/bench/run_bench.py)
python3 -B vm/tools/common/bench/run_bench.py --target realworld-npm100 \
  --node /path/to/node --no-node-jitless \
  --engine turbo=/path/to/qjs-turbo --engine portable=/path/to/qjs-portable \
  --engine bellard=/path/to/qjs-bellard --engine ng=/path/to/qjs-ng \
  --cpu 2 --blocks 2 --out build/realworld-npm100/native.json

# 7. Run real upstream unit tests for curated Tier-1 pure-JS libraries
python3 vm/tools/common/bench/realworld-npm100/run_upstream_tests.py \
  --turbo /path/to/qjs-turbo --node /path/to/node
```
