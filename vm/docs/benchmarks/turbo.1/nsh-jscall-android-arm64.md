# v0.18.0-turbo.1 · `nsh_jscall` C→JS Root `JS_Call` Microbenchmark (android-arm64)

Host: `AWS Graviton2 (CPU 1, static Bionic NDK r27c API 29, 16 KiB PT_LOAD)` · Date: `2026-12-14` · Commit: `fedd99a0` · 5 alternating blocks

| Case (ns/call ↓) | Android arm64-v8a (ANDROID_ARM64) | Android arm64-v8a (PORTABLE) | QuickJS-NG 0.18.0 | Turbo vs QuickJS-NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: |
| `leaf_floor` | 34.80 | 32.30 | 34.00 | **0.98×** |
| `closure_leaf` | 47.10 | 35.50 | 37.90 | **0.80×** |
| `js_loop_closure_leaf` | 43.50 | 51.40 | 73.50 | **1.69×** |
| `reactive_thunk` | 261.70 | 240.60 | 384.30 | **1.47×** |
| `prop_getter_thunk` | 378.70 | 367.10 | 498.20 | **1.32×** |
| `mount_component` | 754.80 | 752.70 | 1494.60 | **1.98×** |
| **Geomean** | **132.32** | **125.63** | **173.53** | **1.31×** |
