# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (macos-x86_64)

Host: `MacBookPro14,1 · Intel Core i5-7360U · Darwin 22.6.0 · Apple Clang 15.0` · Date: `2026-12-14` · Commit: `fedd99a0` · Affinity: `darwin-thread-affinity-tag-1` · 6 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.1) | `NO_SL_FILTER` | `NO_MIN_FRAME` | QuickJS-Turbo (0.17.0-turbo.13) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs `NO_SL` | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 22.20 | 22.20 | 29.70 | 22.10 | 28.90 | 27.95 | +0.0% | **1.26×** |
| `closure_leaf` | 37.00 | 36.75 | 30.10 | 36.50 | 28.95 | 28.70 | +0.7% | **0.78×** |
| `js_loop_closure_leaf` | 27.55 | 27.20 | 44.00 | 27.05 | 43.30 | 54.80 | +1.3% | **1.99×** |
| `reactive_thunk` | 204.90 | 252.10 | 204.90 | 209.15 | 203.40 | 324.15 | -18.7% | **1.58×** |
| `prop_getter_thunk` | 306.40 | 345.55 | 302.50 | 302.35 | 297.50 | 381.70 | -11.3% | **1.25×** |
| `mount_component` | 649.25 | 767.55 | 646.35 | 643.10 | 634.65 | 1128.05 | -15.4% | **1.74×** |
| **Geomean (all 6)** | **99.06** | 106.88 | 108.12 | 98.19 | 105.69 | 135.77 | -7.3% | **1.37×** |
| **Reactive 1–3 geomean** | **344.15** | 405.88 | 342.17 | 343.89 | 337.38 | 518.72 | -15.2% | **1.51×** |

[Raw `nsh_jscall` runs & hashes](nsh-jscall-macos-x86_64.json)
