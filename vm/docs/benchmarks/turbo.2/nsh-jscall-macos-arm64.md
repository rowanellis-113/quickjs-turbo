# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (macos-arm64)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)` · Date: `2026-12-15` · Commit: `4581f664` · 6 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (0.18.0-turbo.1) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | QuickJS-NG 0.18.0 | t.2 vs t.1 | Turbo vs `NO_SL` | Turbo vs NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 14.10 | 14.40 | 14.10 | 14.40 | 13.95 | 13.75 | -2.1% | +0.0% | **0.98×** |
| `closure_leaf` | 21.60 | 21.70 | 21.60 | 14.40 | 14.15 | 14.60 | -0.5% | +0.0% | **0.68×** |
| `js_loop_closure_leaf` | 15.60 | 15.75 | 15.80 | 21.60 | 21.20 | 26.75 | -1.0% | -1.3% | **1.71×** |
| `reactive_thunk` | 107.00 | 107.30 | 182.25 | 106.80 | 104.90 | 154.75 | -0.3% | -41.3% | **1.45×** |
| `prop_getter_thunk` | 155.70 | 155.30 | 243.35 | 153.65 | 150.35 | 184.50 | +0.3% | -36.0% | **1.18×** |
| `mount_component` | 306.50 | 307.35 | 432.45 | 307.10 | 300.45 | 533.30 | -0.3% | -29.1% | **1.74×** |
| **Geomean** | **53.80** | 54.15 | 67.22 | 53.16 | 52.03 | 65.88 | **-0.6%** | **-20.0%** | **1.22×** |
