# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (linux-x86_64)

Host: `Ryzen 3 3300X · WSL2 · GCC 13 · CPU 2` · Date: `2026-12-14` · Commit: `fedd99a0` · 5 alternating blocks

| Case (ns/call ↓) | QuickJS-Turbo (0.18.0-turbo.1) | QuickJS-Turbo (0.17.0-turbo.13) | QuickJS-Turbo (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 12.10 | 12.00 | 17.60 | 17.90 | **1.48×** |
| `closure_leaf` | 24.10 | 24.80 | 19.80 | 19.20 | **0.80×** |
| `js_loop_closure_leaf` | 20.00 | 19.90 | 27.80 | 43.10 | **2.16×** |
| `reactive_thunk` | 166.20 | 166.10 | 165.70 | 237.10 | **1.43×** |
| `prop_getter_thunk` | 258.70 | 258.10 | 245.70 | 299.20 | **1.16×** |
| `mount_component` | 654.10 | 571.90 | 755.80 | 1212.00 | **1.85×** |
| **Geomean** | **73.94** | **72.34** | **81.99** | **104.58** | **1.41×** |
