# v0.18.0-turbo.3 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (macos-arm64)

Host: `iMac21,2 · Apple M1 · Darwin 25.5.0 · Apple Clang 14.0.3` · Core lock: `perflevel0 (taskpolicy -a -t 0 -l 0)` · Date: `2026-12-17` · Commit: `b4f21ad4` · 6 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.3) | QuickJS-Turbo (0.18.0-turbo.2) | `NO_SL_FILTER` | `NO_MIN_FRAME` | `PORTABLE` | QuickJS-NG 0.18.0 | t.3 vs t.2 | Turbo vs `NO_SL` | Turbo vs NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 14.00 | 14.10 | 14.00 | 14.35 | 13.80 | 13.75 | -0.7% | +0.0% | **0.98×** |
| `closure_leaf` | 22.00 | 21.50 | 21.80 | 14.70 | 13.90 | 14.50 | +2.3% | +0.9% | **0.66×** |
| `js_loop_closure_leaf` | 16.15 | 15.80 | 15.80 | 21.60 | 21.10 | 27.30 | +2.2% | +2.2% | **1.69×** |
| `reactive_thunk` | 107.60 | 107.05 | 180.30 | 106.50 | 104.75 | 151.10 | +0.5% | -40.3% | **1.40×** |
| `prop_getter_thunk` | 155.90 | 155.55 | 243.30 | 153.80 | 150.20 | 184.05 | +0.2% | -35.9% | **1.18×** |
| `mount_component` | 308.35 | 306.15 | 424.45 | 306.25 | 300.65 | 531.80 | +0.7% | -27.4% | **1.72×** |
| **Geomean (all 6)** | **54.33** | 53.86 | 66.92 | 53.27 | 51.72 | 65.71 | **+0.9%** | **-18.8%** | **1.21×** |
| **Reactive 1–3 geomean** | **172.94** | 172.11 | 265.05 | 171.18 | 167.87 | 245.46 | **+0.5%** | **-34.8%** | **1.42×** |

[Raw `nsh_jscall` runs & hashes](nsh-jscall-macos-arm64.json)
