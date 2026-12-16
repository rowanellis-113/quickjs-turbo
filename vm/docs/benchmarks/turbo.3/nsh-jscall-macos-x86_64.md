# v0.18.0-turbo.2 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (macos-x86_64)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-15` · Commit: `4581f664` · Affinity: `darwin-thread-affinity-tag-1` · 6 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.2) | `NO_SL_FILTER` | `NO_MIN_FRAME` | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs `NO_SL` | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 22.70 | 23.10 | 29.70 | 22.45 | 28.95 | 28.10 | -1.7% | **1.24×** |
| `closure_leaf` | 37.65 | 38.00 | 29.95 | 37.05 | 29.05 | 28.70 | -0.9% | **0.76×** |
| `js_loop_closure_leaf` | 26.90 | 27.10 | 44.15 | 27.10 | 43.25 | 54.75 | -0.7% | **2.04×** |
| `reactive_thunk` | 207.25 | 251.65 | 203.95 | 206.80 | 202.15 | 323.60 | -17.6% | **1.56×** |
| `prop_getter_thunk` | 302.80 | 345.25 | 301.05 | 306.30 | 299.35 | 382.05 | -12.3% | **1.26×** |
| `mount_component` | 636.65 | 769.95 | 637.60 | 647.40 | 650.45 | 1126.85 | -17.3% | **1.77×** |
| **Geomean (all 6)** | **98.58** | 108.25 | 107.50 | 98.73 | 106.31 | 136.22 | -8.9% | **1.38×** |
| **Reactive 1–3 geomean** | **341.86** | 405.94 | 339.55 | 344.84 | 340.16 | 518.40 | -15.8% | **1.52×** |

[Raw `nsh_jscall` runs & hashes](nsh-jscall-macos-x86_64.json)
