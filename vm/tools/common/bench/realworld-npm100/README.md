# Real-World npm 100-Library Correctness & Performance Suite

Exercises QuickJS-Turbo against **100 high-download Pure JS/TS npm packages** across 12 categories (parsers/AST, schema validation, Markdown/templates, data formats, date/time, crypto/IDs, binary/compression, state/reactivity, web/routing, strings/glob/search, math/geometry, and utilities/algorithms) plus real upstream unit tests on Tier-1 zero-dep libraries.

- **Zero repo bloat**: npm installs, esbuild bundles, and upstream test clones default to `<repo>/build/realworld-npm100/` (gitignored).
- **Differential correctness**: Node.js runs every workload first as the golden oracle; Native `QuickJS-Turbo` and `WASM32_TURBO` (Wasmtime + Node `node:wasi`) must match all 100 deterministic output digests bit-for-bit (`TZ=UTC` is applied automatically whenever WASI engines are enabled so `dayjs` matches deterministically).
- **Native 5-way & WebAssembly 4-way comparison**: alternating forward/reverse blocks pinned to a single CPU core comparing Native `Turbo TJIT`, `Turbo TVM`, `Turbo PORTABLE`, `Bellard QuickJS` latest, and `QuickJS-NG` latest — and WebAssembly WASI `WASM Turbo TVM+WJIT`, `WASM PORTABLE+WJIT`, `WASI Bellard`, and `WASI QuickJS-NG` (Node.js is used strictly as the differential correctness oracle and optional `node:wasi` host; Node `--jitless` is excluded).

## Usage

```sh
# 1. Install pinned 100 packages + esbuild into build/realworld-npm100 and bundle all 100 ESM workloads
node vm/tools/common/bench/realworld-npm100/build_bundles.mjs --install

# 2. Run 100/100 differential correctness gate (Native Turbo + WASM32_TURBO vs Node oracle)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --turbo-tjit build/release/vm/qjs \
  --wasm-turbo-tjit build/wasi/vm/qjs \
  --wasmtime "$WASMTIME" \
  --node "$(which node)" \
  --verify-only

# 3. Run Native 5-engine same-host benchmark (Turbo TJIT, Turbo TVM, PORTABLE, Bellard, NG; CPU 2, 2 alternating blocks)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --turbo-tjit /path/to/qjs-turbo-tjit \
  --turbo-tvm /path/to/qjs-turbo-tvm \
  --portable /path/to/qjs-portable \
  --bellard /path/to/qjs-bellard \
  --ng /path/to/qjs-ng \
  --node /path/to/node \
  --cpu 2 --blocks 2 \
  --out-json build/realworld-npm100/native.json \
  --out-md build/realworld-npm100/NATIVE-REPORT.md

# 4. Build matched WASI 4-way peer binaries (WASM Turbo TVM+WJIT, PORTABLE+WJIT, NG latest, Bellard latest)
python3 -B vm/tools/wasm/build_wasi_peers.py \
  --wasi-sdk "$WASI_SDK" --ng-src /path/to/quickjs-ng-v0.19.0 \
  --bellard-src /path/to/quickjs-2026-06-04 \
  --out-dir build/wasi-peers/bin

# 5. Run WebAssembly WASI 4-engine benchmark (TVM+WJIT, PORTABLE+WJIT, Bellard, NG on Wasmtime + Node v24 WASI)
python3 vm/tools/common/bench/realworld-npm100/run_realworld_bench.py \
  --wasm-turbo-tjit build/wasi-peers/bin/qjs-wasm-turbo-tjit.wasm \
  --wasm-portable build/wasi-peers/bin/qjs-wasm-portable.wasm \
  --wasm-bellard build/wasi-peers/bin/qjs-wasm-bellard.wasm \
  --wasm-ng build/wasi-peers/bin/qjs-wasm-ng.wasm \
  --wasmtime "$WASMTIME" \
  --node /path/to/node \
  --wasm-runtimes wasmtime,node \
  --cpu 2 --blocks 2 \
  --out-json build/realworld-npm100/wasm.json \
  --out-md build/realworld-npm100/WASM-REPORT.md

# 6. Or invoke through the unified benchmark entrypoint (vm/tools/common/bench/run_bench.py)
python3 -B vm/tools/common/bench/run_bench.py --target realworld-npm100 \
  --node /path/to/node \
  --engine turbo-tjit=/path/to/qjs-turbo-tjit --engine turbo-tvm=/path/to/qjs-turbo-tvm \
  --engine portable=/path/to/qjs-portable \
  --engine bellard=/path/to/qjs-bellard --engine ng=/path/to/qjs-ng \
  --cpu 2 --blocks 2 --out build/realworld-npm100/native.json

# 7. Run real upstream unit tests for curated Tier-1 pure-JS libraries
python3 vm/tools/common/bench/realworld-npm100/run_upstream_tests.py \
  --turbo /path/to/qjs-turbo --node /path/to/node
```
