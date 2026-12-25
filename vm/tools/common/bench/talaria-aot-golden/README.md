# Talaria AOT Golden Benchmark Suite

Orthogonal **15-workload, 5-quadrant real-world production JavaScript benchmark suite** for driving general Talaria TBC v1 AOT compiler and runtime optimizations without microbenchmark overfitting.

## Design Principles

1. **Five Orthogonal Workload Quadrants (3 Production Workloads Each)**:
   - **Q1 (`parsers_state`)**: `htmlparser2`, `markdown-it`, `papaparse` — character scanning, string slicing, and `CallJS` state-machine dispatch loops.
   - **Q2 (`oop_trees`)**: `parse5-dom`, `css-tree`, `acorn-ast` — deep prototype chains, polymorphic subclass Shape ICs, prototype getters, and AST/DOM walkers.
   - **Q3 (`tooling_compiler`)**: `talaria-self` (self-hosted Talaria AOT compiler), `yaml`, `valibot-diff` — large-bundle whole-program analysis, `Map`/`Set` dataflow, static schema pipes, and Myers diff.
   - **Q4 (`serverless_etl`)**: `dom-hierarchy-etl` (6-hop DOM + `Symbol` links + `SubArray` `NodeList`), `mustache-ssr` (static Mustache SSR renderer), `cbor-x` (binary CBOR codec).
   - **Q5 (`compute_codec`)**: `fflate` (DEFLATE LZ77/Huffman), `noble-hashes` (SHA-256 + BLAKE3), `earcut-rbush` (polygon triangulation + R-tree custom comparators).
2. **Zero Dynamic Code Generation**: Excludes `new Function` / `eval` codegen libraries so 100% of measured compute runs through ahead-of-time compiled `.qbc` bytecode and TBC workers.
3. **Dual Module Formats (`-C` & `-m`) × Three Lifecycles (`cold`, `warm`, `steady`)**: Every workload is bundled and evaluated as both a classic script (`-C`) and an ES module (`-m`) across `TVM OFF`, `TVM Tier-A`, `TVM Tier-B`, `TJIT OFF`, and `TJIT + TBC`.
4. **Cross-Suite General Gap Rule & No-Harm Gates**:
   - Aggregates `--aot-stats` loop-weighted bailouts across all 15 workloads; only bailout buckets affecting **`>= 3` distinct workloads** qualify as general compiler gaps.
   - Enforces bit-exact output digests across all 5 execution modes, `body_deopts == 0` in steady state, and single-case regression guardrails.

## Usage

```sh
# 1. Bundle all 15 workloads (reusing existing npm cache or passing --install)
node vm/tools/common/bench/talaria-aot-golden/build_golden.mjs --install

# 2. Run full 15-workload x (CJS + ESM) steady-state matrix pinned to CPU 1
python3 vm/tools/common/bench/talaria-aot-golden/run_aot_golden.py \
  --qjs build/vm/qjs \
  --qjsc build/vm/qjsc \
  --cpu 1 --blocks 3 \
  --out-json build/talaria-aot-golden/steady.json \
  --out-md build/talaria-aot-golden/STEADY-REPORT.md

# 3. Run zero-dependency hermetic smoke check (CI / offline mode)
python3 vm/tools/common/bench/talaria-aot-golden/run_aot_golden.py \
  --qjs build/vm/qjs \
  --qjsc build/vm/qjsc \
  --hermetic-only --verify-only --enforce-gates
```
