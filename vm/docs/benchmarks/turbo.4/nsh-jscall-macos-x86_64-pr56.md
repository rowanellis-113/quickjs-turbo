# Intel Mac NSH root `JS_Call` benchmarks for PR #56

On the Intel Core i5-7360U, the three reactive cases took **337.00 ns/call** on [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c2cbcdfe07cf125e3e3b65827fa5fba29), **339.26 ns/call** on turbo.3 and **510.92 ns/call** on stock QuickJS-NG. The candidate delivered 1.52× the reactive throughput of stock NG.

[30 launches extracted from the full run](nsh-jscall-macos-x86_64-pr56.json) · [Summary CSV](nsh-jscall-macos-x86_64-pr56.csv) · [Full Intel Mac comparison](macos-x86_64-pr56.md)

## Results

Each configuration ran once per block for six alternating blocks on December 19, 2026. The table reports median nanoseconds per call, except for the JS loop, which measures nanoseconds per iteration. The last two rows show geometric means of the case medians. Lower times are better.

| Case | 803b431c | turbo.3 | NG 0.18.0 | Density | Portable | Time vs turbo.3 | Throughput vs NG |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 21.25 | 22.15 | 27.85 | 21.15 | 28.35 | -4.06% | 1.31× |
| `closure_leaf` | 35.50 | 36.40 | 28.50 | 35.45 | 28.80 | -2.47% | 0.80× |
| `js_loop_closure_leaf` | 26.80 | 26.80 | 53.50 | 26.80 | 43.15 | +0.00% | 2.00× |
| `reactive_thunk` | 203.95 | 203.75 | 317.50 | 203.45 | 200.95 | +0.10% | 1.56× |
| `prop_getter_thunk` | 301.95 | 296.95 | 378.50 | 301.40 | 287.55 | +1.68% | 1.25× |
| `mount_component` | 621.50 | 645.40 | 1109.80 | 621.25 | 600.95 | -3.70% | 1.79× |
| All six | 95.82 | 97.21 | 133.51 | 95.64 | 103.42 | -1.43% | 1.39× |
| Reactive cases | 337.00 | 339.26 | 510.92 | 336.48 | 326.25 | -0.67% | 1.52× |

The largest reactive improvement over turbo.3 was in `mount_component`. The getter became slower and `reactive_thunk` was nearly unchanged. The reactive mean covers these three cases. The all-six index also includes two leaf calls and the JS loop.

The [benchmark source](../../../tools/common/bench/nsh_root_jscall_microbench.c) exercises both C-to-JS and JS-to-JS calls. Density used the native candidate with `QJS_DISABLE_OWN_BYTECODE_TAIL=1` and `QJS_PROPERTY_IC_WARMUP=16`. Portable used a separate `PORTABLE` build of the same commit. The [Apple M1 run](nsh-jscall-macos-arm64-pr56.md) used different controls and block counts.
