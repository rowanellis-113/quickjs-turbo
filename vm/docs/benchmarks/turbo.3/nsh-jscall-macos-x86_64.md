# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (macos-x86_64)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-16` · Commit: `0a7deeb4` · Affinity: `darwin-thread-affinity-tag-1` · 6 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.3) | `NO_SL_FILTER` | `NO_MIN_FRAME` | QuickJS-Turbo (0.18.0-turbo.2) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs `NO_SL` | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 22.10 | 22.25 | 29.95 | 22.90 | 29.00 | 28.30 | -0.7% | **1.28×** |
| `closure_leaf` | 37.15 | 36.85 | 29.80 | 37.85 | 29.20 | 28.65 | +0.8% | **0.77×** |
| `js_loop_closure_leaf` | 27.05 | 27.10 | 44.90 | 27.20 | 44.30 | 54.00 | -0.2% | **2.00×** |
| `reactive_thunk` | 205.40 | 257.75 | 205.35 | 205.65 | 207.40 | 323.35 | -20.3% | **1.57×** |
| `prop_getter_thunk` | 300.80 | 342.40 | 294.40 | 303.55 | 302.50 | 381.00 | -12.1% | **1.27×** |
| `mount_component` | 649.75 | 693.05 | 651.00 | 635.65 | 637.55 | 1121.85 | -6.2% | **1.73×** |
| **Geomean (all 6)** | **98.01** | 105.65 | 108.45 | 98.87 | 107.36 | 135.33 | -7.2% | **1.38×** |
| **Reactive 1–3 geomean** | **342.41** | 394.00 | 340.15 | 341.08 | 341.99 | 517.02 | -13.1% | **1.51×** |

[Raw `nsh_jscall` runs & hashes](nsh-jscall-macos-x86_64.json)
