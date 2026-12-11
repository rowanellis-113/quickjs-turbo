# Intel macOS x86-64 Paired Benchmark Report — PR #21 (`MACOS_X86_64`)

Paired alternating bare-metal benchmark on Intel macOS (`MACOS_X86_64`) evaluating PR #21 (per-runtime prototype `length` getter cache, plain non-exotic `JS_CLASS_OBJECT` integer indexed `OP_get_array_el` / `OP_get_array_el2`, and `js_try_fast_borrowed_leaf` callback alignment) against `main@0d86ced` (`v0.17.0-turbo.11`), Stock QuickJS-NG `0.17.0`, and Bellard QuickJS `2026-06-04`.

- **Host**: `MacBookPro14,1` — Intel Core i5-7360U @ 2.30 GHz (2C/4T), Darwin 22.6.0 (`x86_64`)
- **Compiler**: Apple Clang `15.0.0.15000100` (`-DCMAKE_BUILD_TYPE=Release -DQJS_DEBUGGER=OFF -DQJS_FRAME_BUILD_TESTS=OFF`)
- **Power & Scheduling**: `caffeinate -ims`, `CPU_Speed_Limit = 100` (`pmset -g therm`), serial alternating forward/reverse blocks, Darwin `THREAD_AFFINITY_POLICY` scheduling hint (tag 1)
- **Runner**: [`vm/tools/x86/macos/bench_macos.py`](../../../../tools/x86/macos/bench_macos.py)
- **Raw Receipts**:
  - [`pr21-length-cache-indexed-get.json`](pr21-length-cache-indexed-get.json) (Targeted 4 blocks, V8-v7 3 blocks, `micro56` 4 blocks, `JetStream-17` 2 blocks)
  - [`pr21-realworld-npm100.json`](pr21-realworld-npm100.json) (100 real-world npm libraries: Node.js differential digest check + 2 alternating blocks)

## Reproduction

```sh
caffeinate -ims python3 -B vm/tools/x86/macos/bench_macos.py \
  --candidate build/macos-pr21-bench/vm/qjs \
  --candidate-label "Turbo PR #21 aligned (MACOS_X86_64)" \
  --baseline build/macos-main-0d86ced/vm/qjs \
  --baseline-label "Turbo main (0d86ced / turbo.11)" \
  --ng build/stock-ng-017/qjs \
  --bellard build/macos-bench-corpora/bellard/qjs \
  --node "$(which node)" \
  --corpora-dir build/macos-bench-corpora \
  --out-json vm/docs/architecture/x86/macos/benchmarks/pr21-length-cache-indexed-get.json \
  --npm100-work-dir build/realworld-npm100 \
  --npm100-out-json vm/docs/architecture/x86/macos/benchmarks/pr21-realworld-npm100.json
```

## Executables

| Role | Label | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| `pr21` | Turbo PR #21 aligned (`MACOS_X86_64`) | 2,414,736 | `15b42727f316b8559d081653ce9d1346bede8791990024445daeb7c9add85563` |
| `main` | Turbo `main` (`0d86ced` / `v0.17.0-turbo.11`) | 2,414,680 | `a2251bc3dbd44c77590f3fcfaca4f2707b4a916653d51310032c27aa4e868186` |
| `ng` | Stock QuickJS-NG `0.17.0` (`7b5f588e0f9b`) | 1,269,120 | `d738fc7f2f185bb712f76dff88f590a7786ae668d404bebe52bfe49ddb20cfc0` |
| `bellard` | Bellard QuickJS `2026-06-04` (`-O3 -DNDEBUG`) | 1,222,472 | `9390b50233697db31baa00a2b7024cd2d31fc38bfcea3da1b1a3d54c9663a916` |

## 1. Targeted PR #21 Microbenchmarks (4 Alternating Blocks, ns/op — lower is better)

| Workload | PR #21 | `main@0d86ced` | Stock NG `0.17.0` | Bellard `2026-06-04` | vs `main` | vs Stock NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Geomean (5 cases)** | **48.34** | 149.49 | 156.85 | 138.74 | **3.09x** | **3.24x** |
| `proto_field_length` (`get length() { return this._len; }`) | **15.32** | 72.36 | 95.82 | 84.28 | **4.72x** | **6.25x** |
| `proto_const_length` (`get length() { return 32; }`) | **14.60** | 82.44 | 70.26 | 62.25 | **5.65x** | **4.81x** |
| `plain_obj_indexed_get` (`o[i]`, `OP_get_array_el`) | **16.13** | 55.46 | 56.43 | 43.95 | **3.44x** | **3.50x** |
| `plain_obj_indexed_call` (`o[i]()`, `OP_get_array_el2`) | **42.63** | 83.78 | 107.43 | 91.18 | **1.97x** | **2.52x** |
| `leaf_cb_length_and_idx` (`Array.prototype.reduce` leaf callbacks) | **1,717.68** | 2,693.39 | 2,326.32 | 2,445.75 | **1.57x** | **1.35x** |

## 2. Macro & Standard Suite Summary

| Suite | Metric | PR #21 | `main@0d86ced` | Stock NG `0.17.0` | Bellard `2026-06-04` | vs `main` | vs Stock NG |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **V8-v7** (3 blocks) | Score (higher=better) | **1,911.1** | 1,904.6 | 946.0 | 1,108.5 | **+0.34%** | **2.02x** |
| **micro56** (4 blocks) | Geomean ns/op (lower=better) | **44.43 ns** | 44.79 ns | 78.14 ns | 73.27 ns | **+0.83%** (4/4 wins) | **1.76x** |
| **JetStream-17** (2 blocks) | Geomean ms (lower=better, 17/17 checks) | **160.89 ms** | 160.80 ms | 280.80 ms | 255.62 ms | **-0.05%** (parity) | **1.75x** |
| **realworld-npm100** (2 blocks) | Geomean ms (lower=better, 100/100 digests) | **40.82 ms** | 41.53 ms | 56.89 ms | 51.19 ms | **1.017x** (+1.7%, 62/100 wins) | **1.39x** |

## 3. Real-World npm 100 Category & Top Package Breakdown

- **Differential Correctness**: **`100/100`** exact output digest match (`pr21 == node-v26.4.0`; `Bellard` `99/100` due to missing `DOMException` in `p-queue`).
- **Median Peak RSS**: `3.23 MiB` (`pr21`) vs `3.22 MiB` (`main@0d86ced`).

### Category Geomeans (ms, lower is better)

| Category | PR #21 | `main@0d86ced` | Speedup vs `main` | Stock NG `0.17.0` | Bellard `2026-06-04` |
| --- | ---: | ---: | ---: | ---: | ---: |
| Date & Time | **22.96** | 25.46 | **1.109x** | 30.54 | 27.18 |
| Crypto & IDs | **40.93** | 43.21 | **1.056x** | 65.98 | 56.50 |
| Schema & Validation | **14.59** | 15.22 | **1.043x** | 19.55 | 16.92 |
| Strings, Glob & Search | **60.80** | 62.16 | **1.022x** | 119.37 | 90.96 |
| Utilities & Algorithms | **37.66** | 38.49 | **1.022x** | 53.48 | 46.47 |
| State & Reactivity | **26.98** | 27.52 | **1.020x** | 32.27 | 36.78 |
| Math & Geometry | **33.89** | 34.44 | **1.016x** | 42.85 | 40.69 |
| Binary & Compression | **41.49** | 41.82 | **1.008x** | 57.97 | 52.19 |
| Data Formats | **78.51** | 78.34 | 0.998x | 103.24 | 89.72 |
| Parsers & AST | **118.41** | 117.83 | 0.995x | 147.21 | 135.62 |
| Markdown & Templates | **43.28** | 42.31 | 0.978x | 59.25 | 51.71 |
| Web & Routing | **28.94** | 27.99 | 0.967x | 40.70 | 36.98 |

### Top 12 Accelerated Packages (PR #21 vs `main@0d86ced`)

| Package | Category | PR #21 (ms) | `main@0d86ced` (ms) | Stock NG (ms) | Speedup vs `main` |
| --- | --- | ---: | ---: | ---: | ---: |
| `arktype` | Schema & Validation | **1.43** | 2.10 | 1.92 | **1.475x** (+47.5%) |
| `date-fns` | Date & Time | **9.66** | 11.48 | 19.02 | **1.189x** (+18.9%) |
| `hono` | Web & Routing | **9.62** | 11.15 | 11.43 | **1.159x** (+15.9%) |
| `dayjs` | Date & Time | **33.76** | 38.04 | 38.53 | **1.127x** (+12.7%) |
| `rrule` | Date & Time | **1.43** | 1.60 | 1.81 | **1.125x** (+12.5%) |
| `@noble/ciphers` | Crypto & IDs | **152.18** | 170.85 | 250.76 | **1.123x** (+12.3%) |
| `tweetnacl` | Crypto & IDs | **703.30** | 788.15 | 1,072.32 | **1.121x** (+12.1%) |
| `xstate` | State & Reactivity | **125.29** | 139.89 | 122.31 | **1.117x** (+11.7%) |
| `immer` | State & Reactivity | **14.13** | 15.62 | 13.31 | **1.106x** (+10.6%) |
| `ms` | Date & Time | **37.13** | 41.03 | 59.98 | **1.105x** (+10.5%) |
| `p-queue` | State & Reactivity | **7.39** | 8.15 | 8.50 | **1.103x** (+10.3%) |
| `nanoid` | Crypto & IDs | **4.17** | 4.60 | 8.82 | **1.101x** (+10.1%) |
