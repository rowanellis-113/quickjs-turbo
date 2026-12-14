# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (macos-arm64)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)` · Date: `2026-12-14` · Commit: `f2187e99` · 6 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.1) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | QuickJS-NG 0.18.0 | Turbo vs `NO_SL` | Turbo vs NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 14.30 | 14.30 | 14.30 | 13.70 | 13.70 | +0.0% | **0.96×** |
| `closure_leaf` | 21.50 | 21.50 | 14.65 | 14.00 | 14.50 | +0.0% | **0.67×** |
| `js_loop_closure_leaf` | 15.80 | 15.90 | 21.60 | 21.40 | 27.10 | -0.6% | **1.72×** |
| `reactive_thunk` | 107.15 | 182.40 | 106.45 | 104.20 | 152.55 | -41.3% | **1.42×** |
| `prop_getter_thunk` | 155.10 | 242.30 | 152.80 | 149.05 | 184.55 | -36.0% | **1.19×** |
| `mount_component` | 306.55 | 431.55 | 306.00 | 298.45 | 533.30 | -29.0% | **1.74×** |
| **Geomean** | **54.03** | 67.42 | 53.14 | 51.68 | 65.70 | **-19.9%** | **1.22×** |
