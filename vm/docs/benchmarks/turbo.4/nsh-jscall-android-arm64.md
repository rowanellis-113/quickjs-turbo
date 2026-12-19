# v0.18.0-turbo.4 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (android-arm64)

`AWS Graviton2 (CPU 1, static Bionic NDK r27c API 29, 16 KiB PT_LOAD)` · `2026-12-19` · Build `faa017e4` · 5 alternating blocks

| Case (ns ↓) | Android arm64-v8a (ANDROID_ARM64) | Android arm64-v8a (PORTABLE) | Android arm64-v8a (0.18.0-turbo.3) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `leaf_floor` | 34.90 | 33.00 | 34.80 | 33.90 | **0.97×** |
| `closure_leaf` | 47.30 | 36.20 | 47.80 | 38.00 | **0.80×** |
| `js_loop_closure_leaf` | 43.90 | 51.50 | 44.00 | 73.40 | **1.67×** |
| `reactive_thunk` | 262.10 | 243.50 | 262.70 | 383.30 | **1.46×** |
| `prop_getter_thunk` | 379.10 | 371.10 | 381.60 | 499.80 | **1.32×** |
| `mount_component` | 745.60 | 747.70 | 767.50 | 1491.50 | **2.00×** |
| **All six** | **132.34** | **126.91** | **133.37** | **173.31** | **1.31×** |

`js_loop_closure_leaf` measures one iteration inside JavaScript. The other five cases measure a call from C. The six-case row is the median of the per-block geometric means.
