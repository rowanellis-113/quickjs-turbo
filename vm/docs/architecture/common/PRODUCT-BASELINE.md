# QuickJS-Turbo performance baseline

## v0.18.0-turbo.6 · execution modes

[Release build `61fc72b1`](../../benchmarks/turbo.6/BENCHMARK-turbo.6.md) · January 2, 2027 · Ryzen 3 3300X · WSL2 · CPU 2

| V8-v7 ↑ | Turbo default | Turbo JIT off | NG 0.18.0 | Default / off | Default / NG |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | 3,784.5 | 2,318.5 | 1,146.5 | 1.63× | 3.30× |
| macOS ARM64 | 5,251.7 | 2,860.9 | 1,562.4 | 1.84× | 3.36× |
| macOS x86-64 | 3,260.1 | 2,075.9 | 1,017.8 | 1.57× | 3.20× |
| WASI · Wasmtime 48 | 1,027.0 | 1,041.0 | 747.0 | 0.99× | 1.37× |

The Linux CLI used 208.5 MiB peak RSS by default and 182.6 MiB with native JIT disabled. On macOS ARM64 (`f74ea02a`, Apple M1, [5-engine report](../../benchmarks/turbo.6/macos-arm64.md)), the CLI used 210.9 and 164.8 MiB peak RSS while reaching `13.45 ns/op` on `micro56`, `59.44 ms` on `JetStream-17`, and `66.30` vs `82.16` / `88.12 ns/call` on 5 five-case C → JS blocks. On macOS x86-64 (`f74ea02a`, Intel Core i5-7360U, [5-engine report](../../benchmarks/turbo.6/macos-x86_64.md)), the CLI used 205.1 and 179.3 MiB peak RSS while reaching `26.83 ns/op` on `micro56`, `94.61 ms` on `JetStream-17`, and `116.03` vs `137.91` / `160.96 ns/call` on 32 five-case C → JS blocks. Standalone Wasmtime 48 (default `QJS_WASM_JIT=AUTO` Tier-0 without an L2 host bridge) used 114.4 and 114.3 MiB respectively, including host memory. Read the [turbo.6 report](../../benchmarks/turbo.6/BENCHMARK-turbo.6.md) for the Node.js 24 WASI Layer-2 comparison and [C → JS case results](../../benchmarks/turbo.6/BENCHMARK-turbo.6.md#calls-from-c-into-javascript), and the [seven-platform full-suite report](../../benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md) for Linux x86-64/ARM64, Android x86-64/ARM64, Windows MSVC/MinGW, and WASI across V8-v7, Micro56, JetStream-17/11, C → JS, and npm100.

## Interpreter archive · v0.18.0-turbo.4

We measured **v0.18.0-turbo.4** on December 19, 2026. The two Macs ran [`803b431c`](https://github.com/rowanellis-113/quickjs-turbo/commit/803b431c). The other six targets ran [`faa017e4`](https://github.com/rowanellis-113/quickjs-turbo/commit/faa017e4). [Turbo.4 SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.4).

[Eight-platform turbo.4 report](../../benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Measurement checks](../../benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md)

## Eight-platform results

JetStream-17 body time fell by 0.23% to 1.07% across the seven native and Android targets. On Linux x86-64, latency across five C→JS cases rose 3.54% in 32 paired runs. On Linux ARM64 and Android, the initial Micro 56 slowdowns did not recur in 12-block repeats.

| Target | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ | JetStream vs turbo.3 | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](../../benchmarks/turbo.4/linux-x86_64.md) | 2,397.2 | 35.15 | 126.13 | -0.23% | 172.1 |
| [Linux ARM64](../../benchmarks/turbo.4/linux-aarch64.md) | 1,359.8 | 56.50 | 202.77 | -0.92% | 171.9 |
| [Android ARM64](../../benchmarks/turbo.4/android-arm64.md) | 1,286.2 | 51.19 | 219.26 | -1.07% | 173.1 |
| [Windows x64 MSVC](../../benchmarks/turbo.4/win64-msvc.md) | 2,173.0 | 38.73 | 138.16 | -0.44% | 205.0 |
| [Windows x64 MinGW](../../benchmarks/turbo.4/win64-mingw.md) | 2,328.1 | 36.27 | 125.75 | -0.93% | 205.1 |
| [macOS x86-64 (Intel)](../../benchmarks/turbo.4/macos-x86_64-pr56.md) | 2,087.1 | 44.43 | 143.27 | -0.90% | 184.5 |
| [macOS ARM64 (M1)](../../benchmarks/turbo.4/macos-arm64-pr56.md) | 3,496.8 | 21.48 | 77.91 | -0.28% | 163.3 |
| [WASI (Node.js)](../../benchmarks/turbo.4/wasm32-wasi.md) | 1,292.0 | 63.00 | 161.57 | -2.72% | — |
| [WASI (Wasmtime)](../../benchmarks/turbo.4/wasm32-wasi.md) | 1,021.0 | 72.07 | 181.05 | -1.74% | — |

JetStream uses 17 workloads on native targets and Android, and 11 on WASI. The percentage compares body time with turbo.3 on the same host. Micro 56 excludes `sort_bench`. Android ran static Bionic executables on Graviton2 under Linux. The two WASI rows use one module. Its linear memory and host RSS are reported separately.

## Linux x86-64 controls

| Engine | V8-v7 ↑ | Micro 56 ns/op ↓ | JetStream-17 ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (0.18.0-turbo.4) | 2,397.2 | 35.15 | 126.13 | 172.1 |
| QuickJS-Turbo (0.18.0-turbo.3) | 2,387.9 | 35.24 | 126.42 | 172.1 |
| Node v24.13.0 --jitless | 2,285.6 | 38.59 | 120.19 | 463.3 |
| Bellard QuickJS 2026-06-04 | 1,419.7 | 56.70 | 194.11 | 146.1 |
| QuickJS-NG 0.18.0 | 1,151.6 | 62.42 | 227.14 | 154.7 |
| QuickJS-Turbo (0.18.0-turbo.4 density) | 2,391.8 | 35.21 | 126.70 | 172.2 |

## C→JS calls

Each block contributes the geometric mean of five C→JS cases. The table shows the median in ns/call across the main blocks. It excludes `js_loop_closure_leaf`, which measures a loop inside JavaScript. The linked reports also show other aggregates. The three reactive cases in the Mac reports are a subset of those five cases.

| Target | Blocks | Turbo.3 | Turbo.4 | Time change | NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Linux x86-64](../../benchmarks/turbo.4/nsh-jscall-linux-x86_64.md) | 5 | 94.29 | 99.11 | +5.11% | 125.56 |
| [Linux ARM64](../../benchmarks/turbo.4/nsh-jscall-linux-aarch64.md) | 5 | 168.33 | 167.98 | -0.21% | 205.63 |
| [Android ARM64](../../benchmarks/turbo.4/nsh-jscall-android-arm64.md) | 5 | 166.41 | 165.03 | -0.83% | 205.76 |
| [Windows x64 MSVC](../../benchmarks/turbo.4/nsh-jscall-win64-msvc.md) | 5 | 165.84 | 167.36 | +0.91% | 184.54 |
| [Windows x64 MinGW](../../benchmarks/turbo.4/nsh-jscall-win64-mingw.md) | 5 | 115.77 | 115.97 | +0.18% | 153.34 |
| [macOS x86-64 (Intel)](../../benchmarks/turbo.4/nsh-jscall-macos-x86_64-pr56.md) | 6 | 126.04 | 123.80 | -1.78% | 160.58 |
| [macOS ARM64 (M1)](../../benchmarks/turbo.4/nsh-jscall-macos-arm64-pr56.md) | 30 | 95.41 | 94.92 | -0.51% | 110.34 |
| [WASI (Wasmtime)](../../benchmarks/turbo.4/nsh-jscall-wasm32-wasi.md) | 5 | 189.87 | 187.94 | -1.02% | 194.99 |

## Earlier measurements

The following measurements come from [the turbo.9 archive](../../benchmarks/turbo.9/). We did not rerun them for turbo.4.

### Real-World Web Frameworks & JSON Date (6 Balanced CPU-2 Blocks)

| Platform | Orders Geomean QPS vs t.8 ↑ | Orders vs Stock NG ↑ | Direct Orders µs ↓ | Hono µs ↓ | JSON `lastDate` µs ↓ (vs t.8 / Node) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | **+35.39%** | **1.73×** | 28.60 | 65.60 | **1.84** (10.75× t.8 / 3.42× Node) |
| Windows x64 MSVC `/MT` | **+61.33%** | **2.62×** | 23.70 | 57.70 | **1.62** (15.11× t.8 / 4.32× Node) |
| Windows x64 MinGW | **+52.48%** | **2.32×** | 22.30 | 54.30 | **1.76** (12.94× t.8 / 3.98× Node) |

### Whole-Bundle Compiler Memory (Linux x86-64, 4 Alternating Blocks)

| Bundle | Source | turbo.9 Heap ↓ | QuickJS-NG 0.17.0 Heap | Bellard 2026-06-04 Heap | RssAnon (t.9 / NG / Bellard) | Compile ms (t.9 / NG / Bellard) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | 766,840 B (-45.8% NG / -50.4% Bellard) | 1,414,400 B | 1,545,920 B | 1,500 / 2,256 / 2,178 KiB | 18.82 / 19.76 / 22.22 |
| `prettier.bundle.js` | 597.3 KiB | 2,568,544 B (-49.2% NG / -53.6% Bellard) | 5,052,696 B | 5,537,056 B | 4,220 / 7,768 / 8,280 KiB | 77.99 / 76.46 / 84.78 |
| `typescript-compiler.js` | 1,228.6 KiB | 2,726,872 B (-54.0% NG / -56.4% Bellard) | 5,932,392 B | 6,259,424 B | 3,992 / 8,160 / 9,228 KiB | 54.17 / 59.32 / 67.53 |

## Release SDKs and verification

### `v0.18.0-turbo.6`

- [SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.6) · [Release notes](../../releases/v0.18.0-turbo.6.md) · [Build and ABI checks](BUILDING.md)
- Runtime JIT opt-out via `qjs --no-jit` and `QJS_TURBO_OPT_JIT_OFF` / `QJS_TURBO_OPT_JIT_ON` (#80), Valgrind folded-frame `stack_buf` / `TJitState.pc` hardening and standalone `WASM32_TURBO` `AUTO` Tier-0 + WASI bridge installation (#82 & `61fc72b1`), plus the 5-PR refactoring and low-ROI retirement series (#74–#78: 4-backend `tjit_bc_analysis.inc`, 4-layer JSON unification, `-172.0 KB` `LINUX_X86_64` `.text`, `-12 KiB/thread` ARM64 TLS, `-37.6k` net LOC).
- [Release measurements](../../benchmarks/turbo.6/BENCHMARK-turbo.6.md) · [Seven-platform full-suite report](../../benchmarks/turbo.6/MULTIPLATFORM-turbo.6.md) · [Summary JSON](../../benchmarks/turbo.6/multiplatform-summary.json) · [macOS ARM64](../../benchmarks/turbo.6/macos-arm64.md) · [macOS x86-64](../../benchmarks/turbo.6/macos-x86_64.md)

### `v0.18.0-turbo.5`

- [SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.5) · [Release notes](../../releases/v0.18.0-turbo.5.md) · [Build and ABI checks](BUILDING.md)
- Default-on strict-W^X Baseline JIT (`QJS_BASELINE_JIT=AUTO`, `TJIT+RJIT`) across all seven 64-bit native targets, native `ANDROID_X86_64` TVM backend, adaptive Wasm32 `WJIT`, unified QBC v2 for scripts and ES modules (`qjsc` default), and elided read-only mapped `arguments` + `Function.prototype.call` peeling (#61, #62, #64, #65, #72, #73).
- [Release measurements](../../benchmarks/turbo.5/BENCHMARK-turbo.5.md) · [Earlier PR #64 builds](../../benchmarks/turbo.5/BENCHMARK-turbo.5.md#development-builds-from-pr-64)

### `v0.18.0-turbo.4`

- [SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.4) · [Release notes](../../releases/v0.18.0-turbo.4.md) · [Build and ABI checks](BUILDING.md)
- [Eight-platform report](../../benchmarks/turbo.4/BENCHMARK-turbo.4.md) · [Source revisions and measurement checks](../../benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) · [npm100](../../benchmarks/turbo.4/realworld-npm100.md)
- Linux x86-64 SDKs include CET profiles 0 and 3. The macOS manifests distinguish the installed library from the build archive.

### `v0.18.0-turbo.3` (`c05060af`, Unified QBC v2 Lazy Bytecode, Multi-Entry Closures, Capsid v0.6.1 Density Absorption & 2026-12-16 Audit Closures)

- **Merged Feature & Hardening PRs on `main` (`31/31` active checks passing across all 8 platforms)**:
  - **PR #43 (`0ed9fec3`)**: 2026-12-16 audit closures (`QJT-1216-01..04`, bounded deferred-free drain, strict `QJS_SetGCScheduler` gating, conditional ARM64 BTI/PAC in `call-abi.S` & `callee-saved.S`).
  - **PR #41 (`a9755f2e`)**: Unified bidirectional `QBC\0` v2 lazy bytecode container, `QJS_BeginStartupGCWindow` / `QJS_EndStartupGCWindow`, and 8-backend alignment of React / React Native hot paths.
  - **PR #44 (`af242224`)**: Capsid `v0.6.1` memory-density & embedder-safety absorption (`QJS_SetImmutableSource`, `JS_WRITE_OBJ_SOURCE_OFFSETS`, `JS_WRITE_OBJ_INLINE_PC2LINE`, inline `JSArrayIteratorData`, `QJS_SetAllowDynamicCode`, `QJS_GetErrorSourceLocation`).
  - **PR #45 (`c05060af`)**: Bounded 8,192-atom prealloc cap, 1,024-atom paged `atom_pages`, zero-copy `pc2line` + inline owned-copy fallback, `col_num` stack parity, multi-entry APIs (`QJS_WriteLazyBytecodeEntries`, `QJS_RetainLazyImage`, `QJS_ReleaseLazyImage`, `QJS_NewLazyClosure`), and Apple Clang `always_inline` inline-property teardown helpers.
- **Full 8-Platform, Real-World 100 npm & 8-Platform `nsh_jscall` Cohort Receipts** (`60cf9195` / Intel macOS `0a7deeb4` / Apple M1 `b4f21ad4`, pinned CPUs across all 8 platforms): [BENCHMARK-turbo.3.md](../../benchmarks/turbo.3/BENCHMARK-turbo.3.md) · [realworld-npm100.md](../../benchmarks/turbo.3/realworld-npm100.md) · [AUDIT-SUMMARY-turbo.3.md](../../benchmarks/turbo.3/AUDIT-SUMMARY-turbo.3.md).
- **Apple M1 6-Role Peer & `nsh_jscall` Receipt** (`b4f21ad4`, P-core locked): [macos-arm64.md](../../benchmarks/turbo.3/macos-arm64.md) · [nsh-jscall-macos-arm64.md](../../benchmarks/turbo.3/nsh-jscall-macos-arm64.md) (V8-v7 `3,537.5` [`+2.08%` vs `t.2`, `density 3,530.6`, `111.5%` of Node `--jitless`, `1.91×` NG `0.18.0`], micro56 `21.40 ns/op` [`-0.67%` vs `t.2`, `1.42×` Node], JetStream-17 `77.98 ms` [`-0.95%` vs `t.2`, `12/17` wins vs `t.2`, `crypto` `-9.75%`, `Air` `-4.68%`, `pdfjs` `-3.29%`, `101.89%` of Node `--jitless`, `8/17` wins], `nsh_jscall` `54.33 ns/call` [**1.21×** NG], reactive/getter/mount **−27.4% to −40.3%** vs `NO_SL_FILTER`).
- **Intel macOS x86-64 6-Role Peer & `nsh_jscall` Receipt** (`0a7deeb4`, MacBookPro14,1 Core i5-7360U): [macos-x86_64.md](../../benchmarks/turbo.3/macos-x86_64.md) · [nsh-jscall-macos-x86_64.md](../../benchmarks/turbo.3/nsh-jscall-macos-x86_64.md) (V8-v7 `2,104.0` [`density 2,113.7`, `95.6%` of Node `--jitless`, `2.07×` NG `0.18.0`], micro56 `44.48 ns/op`, JetStream-17 `145.77 ms` [`-0.05%` vs `t.2`, `Air` `-6.86%`, `lazy-collections` `-4.16%`, `acorn-wtb` `-3.72%`, `prettier-wtb` `-3.68%`, `5/17` faster than Node], `nsh_jscall` `98.01 ns/call` [`-0.87%` vs `t.2`, **1.38×** NG], reactive 1–3 **−13.1%** vs `NO_SL_FILTER`, **1.51×** NG).

### `v0.18.0-turbo.2` (`4581f664`, Hybrid GC Wave G1, Opt-In GUI Frame-Budget GC Scheduler Wave G1.5, Sanitizer CI Coverage & 2026-12-15 Audit Closures)

- **Full 8-Platform, Real-World 100 npm & 8-Platform `nsh_jscall` Cohort Receipts** (`4581f664`, pinned CPUs across all 8 platforms): [BENCHMARK-turbo.2.md](../../benchmarks/turbo.2/BENCHMARK-turbo.2.md) · [realworld-npm100.md](../../benchmarks/turbo.2/realworld-npm100.md) · [AUDIT-SUMMARY-turbo.2.md](../../benchmarks/turbo.2/AUDIT-SUMMARY-turbo.2.md).
- **Apple M1 6-Role Peer & `nsh_jscall` Receipt** (`4581f664`, P-core locked): [macos-arm64.md](../../benchmarks/turbo.2/macos-arm64.md) · [nsh-jscall-macos-arm64.md](../../benchmarks/turbo.2/nsh-jscall-macos-arm64.md) (V8-v7 `3,462.1` [`109.0%` of Node `--jitless`, `1.88×` NG `0.18.0`], micro56 `21.57 ns/op`, JetStream-17 `78.74 ms` [`100.84%` of Node `--jitless`, `8/17` wins], `nsh_jscall` `53.80 ns/call` [**1.22×** NG], reactive/getter/mount **−29.1% to −41.3%** vs `NO_SL_FILTER`).
- **Intel macOS x86-64 6-Role Peer & `nsh_jscall` Receipt** (`4581f664`, MacBookPro14,1 Core i5-7360U): [macos-x86_64.md](../../benchmarks/turbo.2/macos-x86_64.md) · [nsh-jscall-macos-x86_64.md](../../benchmarks/turbo.2/nsh-jscall-macos-x86_64.md) (V8-v7 `2,091.7` [`95.6%` of Node `--jitless`, `2.08×` NG `0.18.0`], micro56 `44.47 ns/op`, JetStream-17 `148.43 ms` [`5/17` faster than Node], `nsh_jscall` `98.58 ns/call` [**1.38×** NG], reactive 1–3 **−15.8%** vs `NO_SL_FILTER`, **1.52×** NG).
- **Pre-release PR #40 CI (`4581f664`, 31/31 active checks passing across all 8 platforms + Stability 14/14 PASS)**: See [AUDIT-SUMMARY-turbo.2.md](../../benchmarks/turbo.2/AUDIT-SUMMARY-turbo.2.md).

### `v0.18.0-turbo.1` (`fedd99a0` / `f2187e99`, Official QuickJS-NG `v0.18.0` Alignment, `JS_PurgePropertyIC` Slot Reclamation & 2026-12-13/14 CDP/Audit Closures)

- **Full 8-Platform, Real-World 100 npm & 8-Platform `nsh_jscall` Cohort Receipts** (`fedd99a0` / Apple M1 `f2187e99`, pinned CPUs across all 8 platforms): [BENCHMARK-turbo.1.md](../../benchmarks/turbo.1/BENCHMARK-turbo.1.md) · [realworld-npm100.md](../../benchmarks/turbo.1/realworld-npm100.md) · [AUDIT-SUMMARY-turbo.1.md](../../benchmarks/turbo.1/AUDIT-SUMMARY-turbo.1.md).
- **Apple M1 5-Role Peer & `nsh_jscall` Receipt** (`f2187e99`, P-core locked): [macos-arm64.md](../../benchmarks/turbo.1/macos-arm64.md) · [nsh-jscall-macos-arm64.md](../../benchmarks/turbo.1/nsh-jscall-macos-arm64.md) (V8-v7 `3,479.1` [`109.5%` of Node `--jitless`, `1.89×` NG `0.18.0`], micro56 `21.38 ns/op`, JetStream-17 `78.38 ms` [`101.15%` of Node `--jitless`, `8/17` wins], `nsh_jscall` `54.03 ns/call` [**1.22×** NG], reactive/getter/mount **−29.0% to −41.3%** vs `NO_SL_FILTER`).
- **Intel macOS x86-64 6-Role Peer & `nsh_jscall` Receipt** (`fedd99a0`, MacBookPro14,1 Core i5-7360U): [macos-x86_64.md](../../benchmarks/turbo.1/macos-x86_64.md) · [nsh-jscall-macos-x86_64.md](../../benchmarks/turbo.1/nsh-jscall-macos-x86_64.md) (V8-v7 `2,108.4` [`96.0%` of Node `--jitless`, `2.06×` NG `0.18.0`], micro56 `44.57 ns/op`, JetStream-17 `145.65 ms` [−0.18% vs `t.13`, `5/17` faster than Node], `nsh_jscall` `99.06 ns/call` [**1.37×** NG], reactive 1–3 **−15.2%** vs `NO_SL_FILTER`, **1.51×** NG).
- **Pre-release PR #36 CI (`f2187e99`, 31/31 active checks passing across all 8 platforms)**: [CI Run 49270569624](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/49270569624) (15/15) · [Debugger Run 49270569666](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/49270569666) (9/9) · [Test262 Run 49270569685](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/49270569685) (7/7).

### `v0.17.0-turbo.13` (`0304aeb9` / `4f390cbd`, RegExp/Property Fusion, O(1) IC & Hybrid GC Scaling, Cold-Root Straightline Bypass, 2026-12-12 Audit Closures & Linux `manylinux_2_28`/`-fPIC`/`musl` SDKs)

- **Full 8-Platform, Real-World 100 npm & 8-Platform `nsh_jscall` Cohort Receipts** (`0304aeb9` / Apple M1 `4f390cbd` / Intel macOS `d5c5e44f`, pinned CPUs): [BENCHMARK-turbo.13.md](../../benchmarks/turbo.13/BENCHMARK-turbo.13.md) · [realworld-npm100.md](../../benchmarks/turbo.13/realworld-npm100.md) · [AUDIT-SUMMARY-turbo.13.md](../../benchmarks/turbo.13/AUDIT-SUMMARY-turbo.13.md).
- **Apple M1 5-Role Peer & `nsh_jscall` Receipt** (`4f390cbd`, P-core locked): [macos-arm64.md](../../benchmarks/turbo.13/macos-arm64.md) · [nsh-jscall-macos-arm64.json](../../benchmarks/turbo.13/nsh-jscall-macos-arm64.json) (V8-v7 `3,468.0` [+0.39% vs `t.12`], micro56 `21.40 ns/op`, JetStream-17 `78.46 ms` [−1.22%, `100.99%` of Node `--jitless`], `nsh_jscall` reactive/getter/mount **−28.8% to −41.0%** vs `NO_SL_FILTER`).
- **Intel macOS x86-64 6-Role Peer & `nsh_jscall` Receipt** (`d5c5e44f`, MacBookPro14,1 Core i5-7360U): [macos-x86_64.md](../../benchmarks/turbo.13/macos-x86_64.md) · [nsh-jscall-macos-x86_64.json](../../benchmarks/turbo.13/nsh-jscall-macos-x86_64.json) (V8-v7 `2,106.5` [+0.18% vs `t.12`, `95.9%` of Node `--jitless`], micro56 `44.44 ns/op`, JetStream-17 `146.72 ms` [−1.01%, `5/17` faster than Node, `pdfjs` −6.8%, `typescript-octane` −4.0%], `nsh_jscall` reactive/getter/mount **−13.7% to −20.7%** vs `NO_SL_FILTER`, **−15.1%** vs `t.12`, **1.51×** NG).
- **Pre-release `main` CI (`0304aeb9` · PR #31, 31/31 passing including `manylinux_2_28` glibc<=2.28, `-fPIC` `.so` `dlopen()` & Alpine 3.21 `musl` SDKs)**: [CI Run 48958277926](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48958277926) (15/15) · [Debugger Run 48958277893](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48958277893) (9/9) · [Test262 Run 48958277906](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48958277906) (7/7).

### `v0.17.0-turbo.12` (`fac9250c`, Cross-Platform Length Cache, Plain Indexed Get & CDP Audit Hardening)

- **PR #21 CI** (11/11 jobs across all 8 platforms, Format/Receipts/DAG, rendered perf-site DOM & SDK consumers): [Run 48612876345](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48612876345)
- **PR #21 Debugger & CDP Inspector** (9/9 jobs across Linux x64/ARM64, Windows, macOS x64/ARM64, WASI serverless CDP, Debug/ASan/TSan): [Run 48612876327](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48612876327)
- **PR #21 Test262** (7/7 executed platforms passing): [Run 48612876366](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48612876366)
- **Apple M1 5-Role Peer Receipt** (`fac9250c`, P-core locked): [macos-arm64.md](../../benchmarks/turbo.12/macos-arm64.md) (V8-v7 `3,454.5`, micro56 `21.38 ns/op`, JetStream-17 `79.43 ms`)
- **Intel macOS x86-64 6-Role Peer Receipt** (`fac9250c`, Darwin affinity tag 1): [macos-x86_64.md](../../benchmarks/turbo.12/macos-x86_64.md) (V8-v7 `2,093.3`, micro56 `44.28 ns/op`, JetStream-17 `148.54 ms`)
- **Full 8-Platform & 100-npm Cohort Receipts** (`fac9250c`, pinned CPUs): [BENCHMARK-turbo.12.md](../../benchmarks/turbo.12/BENCHMARK-turbo.12.md) · [realworld-npm100.md](../../benchmarks/turbo.12/realworld-npm100.md) · [AUDIT-SUMMARY-turbo.12.md](../../benchmarks/turbo.12/AUDIT-SUMMARY-turbo.12.md)

### `v0.17.0-turbo.11` (`b9097c31` / `b9a0f49d`, Native VM Sanitizers, Wave 1–8B, 100 npm Suite & Multi-Arch GHCR Docker)

- **CI** (11/11 jobs across all 8 platforms, Format/Receipts/DAG, rendered perf-site DOM & SDK consumers): [Run 48261394573](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48261394573) / [Run 48270402058](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48270402058)
- **Debugger & CDP Inspector** (9/9 jobs across Linux x64/ARM64, Windows, macOS x64/ARM64, WASI serverless CDP, Debug/ASan/TSan): [Run 48273252875](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48273252875)
- **Test262** (7/7 executed platforms passing): [Run 48273252710](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48273252710)
- **Runtime Docker Image (GHCR)** (`linux/amd64` + `linux/arm64`, loopback WebSocket CDP smoke & multi-arch manifest): [Run 48276104852](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48276104852)
- **Deploy Perf Site to GitHub Pages** (2/2 jobs + rendered DOM verification): [Run 48276104871](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/48276104871)

### `v0.17.0-turbo.10` (`1f0c3e7a` / `924d2343`, 8-Platform Stability & Perf-Site Audit)

- **CI** (11/11 jobs across all 8 platforms, Format/Receipts/DAG, rendered perf-site DOM & SDK consumers): [Run 47732763823](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47732763823)
- **Stability & Memory Torture** (11/11 jobs across all 8 platforms in `mode=full`, Portable Debug Zero-Leak, Sanitizers, Differential Fuzz): [Run 47732765054](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47732765054)
- **Debugger & CDP Inspector** (8/8 jobs across Linux x64/ARM64, Windows, macOS x64/ARM64, Debug/ASan/TSan): [Run 47732763807](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47732763807)
- **Test262** (7/7 executed jobs passing): [Run 47732763758](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47732763758)
- **Deploy Perf Site to GitHub Pages** (2/2 jobs + live Node.js rendered DOM verification): [Run 47737487043](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47737487043)

### `v0.17.0-turbo.9` (`ff322850`)

- **CI** (9/9 jobs across Linux x86-64, Linux ARM64, Windows MSVC/MinGW, macOS x86-64/ARM64, Sanitizers, Format & Receipts): [Run 47512931480](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47512931480)
- **Debugger & CDP Inspector** (7/7 jobs across Linux, Windows, macOS, Debug/ASan/TSan): [Run 47512931477](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47512931477)
- **Test262** (5/5 jobs across Linux x86-64, Linux ARM64, Windows MSVC, Windows MinGW, and `PORTABLE`): [Run 47512931513](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47512931513)

### `v0.17.0-turbo.8` (`f9cda551`)

- **CI** (9/9 jobs): [Run 47091672908](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47091672908)
- **Debugger & CDP Inspector** (6/6 jobs): [Run 47091673202](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47091673202)
- **Test262** (5/5 jobs): [Run 47091673053](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47091673053)

### Historical Verification (`v0.17.0-turbo.6`, `3eb7997a`)

- Build, SDK and platform tests: [Run 46385073878](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/46385073878)
- Test262 on Linux x86-64, Linux ARM64, Windows MSVC, Windows MinGW and `PORTABLE`: [Run 46385659089](https://github.com/rowanellis-113/quickjs-turbo/actions/runs/46385659089)

## Historical Measurements and Qualification (2026-11-28)

The Linux x86-64, Windows and ARM64 results in this section used `turbo.4`. The macOS results used `turbo.5`.

- Pinned upstream: QuickJS-NG `0.17.0` (`7b5f588e0f9b643e2996f291bfc861abeaceddc2`; all 19 source pins verified).
- Host runtime alignment: verified drop-in on unmodified `txiki.js v26.11.0` (`5133e8a`, `BC_VERSION 29`).
- ABI & strict-W^X Baseline JIT architecture: see [ABI-AND-BASELINE-JIT.md](ABI-AND-BASELINE-JIT.md).

### Key `v0.17.0-turbo.4` / `turbo.5` Capabilities & Audit Hardening

- `v0.17.0-turbo.5` (`MACOS_X86_64` optimization, CVM DWARF unwind hardening & pregen):
  1. Apple Clang 15 `indirectbr` spill mitigation (probed `-mllvm -tail-dup-indirect-size=4 -mllvm -tail-dup-placement-threshold=8` on `qjs_macos_core`, cutting `_JS_LegacyCallInternal` stack-addressing ops `16.1x` [`21,742 -> 1,352`] and `_JS_CVMResumeInternal` `6.87x` [`10,310 -> 1,501`]), `Release`/`MinSizeRel` `-fomit-frame-pointer` (preserving frame pointers in `Debug`/`RelWithDebInfo`), and anchor-verified hot static helper inlining (`adapt_macho.py`).
  2. `cvm_fast_native.py`: added `.cfi_offset rsi, -32` / `.cfi_offset rdi, -40` and all 8 epilogue `.cfi_restore` directives in `JS_CVMRunFastSegment` (eliminating Apple assembler's corrupt 8B `0x02011860` compact unwind in favor of an exact full-span `CFA=RSP+72` DWARF FDE), backed by exact machine-code push/pop boundary checks in `record-native.py` and Darwin `libunwind` recovery in `test_cvm_unwind.c`.
  3. Receipt-driven `MACOS_X86_64` pregen export (`export-pregen.py` + `adapt_macho.py` `macos-inc/` cleanup, deterministic `133` files across clean and incremental builds) and Python 3.9 compatibility in `export-pregen.py` and `release_version.py`.
- Major throughput & architecture waves over `v0.17.0-turbo.3` (Waves 1–18 + ARM64 Waves A1–A3):
  1. Zero-spill native CVM coroutine executors (`JS_CVMRunFastSegment`) with expanded multi-segment resume across `LINUX_X86_64`, `WIN_X86_64`, and `LINUX_AARCH64` (with `139/139` Linux CET-IBT `endbr64` indirect jump targets verified).
  2. Tier-5 straight-line VA constructor compiler (`fast-construct.inc`), inline compound-leaf hot paths, and zero-shift ARM64 ASM island layout.
  3. Fused x86-64/Win64 compare-branch, for-loop backedge, and pre-dec loops; zero-alloc ready `await`, iterator-result shape, DataView, and array splice copy-grow fast paths.
  4. Zero-JIT RegExp range, sticky-filter, and greedy-tail scanner (`5.67x–5.93x` V8-v7 RegExp vs Stock NG 0.17.0); owned RegExp replace/flags fast paths.
  5. 256-bit / Curve25519 BigInt kernels (`bigint-noble-ed25519` beats Node 24 `V8 --jitless` on both Linux x86-64 [`1.16x`] and ARM64 [`1.08x`]).
  6. Native PE TLS for Win64 MinGW hot caches (eliminating `emutls`), Linux-parity Win64 admission, large-heap Hybrid GC tuning, and widened ARM64 modern-JS extra-op admission + zero-exit try/catch ASM.
- External-audit correctness & hardening fixes (`6ed860a`):
  1. `fast-construct.inc`: fixed Tier-5 OOM ownership (removed `owned_mask` double-free loop on `JS_NewObjectFromShape` OOM; cleared `moved_mask` `argv[i]`), verified under exact byte-limit fault injection (`0` leaks / `0` double-frees on Linux x86-64 & ARM64 QEMU).
  2. `prepare_win64_native.py` & `cvm_fast_arm64.py`: added `is_HTMLDDA` guard before `class_id` in `typeof_is_function` (verified `0/4` errors across MSVC, MinGW, Linux x86-64, and ARM64 QEMU).
  3. `bigint-divrem-fast.inc`: fixed `sv == INT32_MIN` signed overflow UB (`sv > 0 && sv < 32`), verified under UBSan (`halt_on_error=1`, 50-case boundary matrix).
  4. `generate-vm.py` / `cvm_fast_native.py`: propagated `cet=bool(cet & 1)` to emit `endbr64` on all `139/139` Linux CVM jump-table targets in `qjs` and `qjsc`.
  5. Normalized ARM64 ABI receipts (`constructors.json`, `linear-return.json`, `number-dataflow.json`) to pure LF (`CRLF_MISMATCH_COUNT=0`) and updated `fast-vm.json` SHA-256s (clean-checkout Linux ARM64 build reproduces byte-for-byte identical `qjs`).

### 1. Linux x86-64 6-Engine Cohort (`v0.17.0-turbo.4`, Ryzen 3 3300X, GCC 13.3, CPU2, 2026-11-28)

Measured binary: `qjs` SHA-256 `d039a99a9b8d801d29b9c6dd51780d7ca06a969082c660a19545c6bd43f13015`.

Official V8-v7 (4 balanced ABBA rounds across all 6 engines, monotonic-clock recomputed from `performance.now()` on identical iterations to eliminate WSL2 wall-clock backward jumps; higher is better):
- Turbo v0.17.0-turbo.4 Density (noTail/w16): `2,180.93` (`100.1%` of Node `--jitless` · `1.97x` vs NG · `1.62x` vs Bellard; RSS `161,132 KiB` / `157.4 MiB`)
- Node v24.13.0 `--jitless`: `2,177.85` (RSS `473,904 KiB` / `462.8 MiB`)
- Turbo v0.17.0-turbo.4 Default: `2,159.80` (`1.95x` vs NG · `1.60x` vs Bellard · `+12.9%` vs `turbo.3` `1,913.11` · `99.2%` of Node; RSS `161,222 KiB` / `157.4 MiB`, `2.94x` lower RSS)
- Turbo v0.17.0-turbo.3 Default: `1,913.11` (RSS `161,120 KiB` / `157.3 MiB`)
- Bellard QuickJS 2026-06-04 (-O2): `1,348.01` (RSS `150,358 KiB` / `146.8 MiB`)
- Stock QuickJS-NG 0.17.0: `1,109.03` (RSS `159,154 KiB` / `155.4 MiB`)
  (Turbo Default beats Node `--jitless` on 4/8 subtests: `NavierStokes` `1.83x`, `Crypto` `1.43x`, `Splay` `1.23x`, and `Richards` `1.04x`; sweeps 8/8 vs Stock NG and Bellard.)

`micro56` (56 uniform ns/op cases) + `sort_bench` (`sum_us`) + dimensionless `micro57` index (6 balanced ABBA rounds across all 6 engines, CPU2, lower is better):
- Turbo Default: `40.037 ns/op` (`sort 0.770 sum_us` · `micro57` index `37.360`) — `1.545x` vs Stock NG `61.840 ns/op` [54/57 wins] · `1.458x` vs Bellard `58.382 ns/op` [49/57 wins] · `1.012x` vs `turbo.3` `40.525 ns/op` · `1.019x` vs Node `--jitless` `40.794 ns/op` [27/57 wins, `1.96x` lower RSS]
- Turbo Density: `40.325 ns/op` (`sort 0.730 sum_us` · `micro57` index `37.597`) — `1.534x` vs Stock NG · `1.012x` vs Node `--jitless`
- Top hotspots vs Stock NG 0.17.0: `float_to_string` `4.25x`, `float_toString` `3.92x`, `prop_read` `3.24x`, `typed_array_read` `2.82x`, `string_to_float` `2.73x`, `string_to_int` `2.70x`, `typed_array_write` `2.43x`, `sort_bench` `2.39x`, `string_build1` `2.29x`, `empty_loop` `2.26x`; `bigint256_arith` `1.86x` (`1.54x` vs `turbo.3`), `bigint64_arith` `1.53x` (`1.51x` vs `turbo.3`).

JetStream-17 (17 real-world JS workloads, 2 reversed blocks × 2 measured iters, geomean body / cold ms, lower is better):
- Node v24.13.0 `--jitless`: `125.66 ms` body / `136.11 ms` cold (median RSS `82,022 KiB` / `80.1 MiB`; TypeScript `265.15 MiB`)
- Turbo v0.17.0-turbo.4 Default: `142.61 ms` body / `144.21 ms` cold (`1.674x` vs NG [17/17 sweep] · `1.417x` vs Bellard [15/17] · `1.084x` / `-7.7%` vs `turbo.3` `154.53 ms` · `88.1%` body / `94.4%` cold of Node; median RSS `10,482 KiB` / `10.2 MiB` [`7.83x` lower]; TypeScript `170.16 MiB`)
- Turbo v0.17.0-turbo.4 Density: `143.44 ms` body / `145.24 ms` cold (`99.4%` parity vs Default; median RSS `10,200 KiB` / `10.0 MiB`; TypeScript `246.04 MiB`)
- Turbo v0.17.0-turbo.3 Default: `154.53 ms` body / `155.49 ms` cold (median RSS `10,332 KiB` / `10.1 MiB`; TypeScript `172.76 MiB`)
- Bellard QuickJS 2026-06-04 (-O2): `202.05 ms` body / `207.44 ms` cold (median RSS `9,450 KiB`; TypeScript `128.08 MiB`)
- Stock QuickJS-NG 0.17.0: `238.76 ms` body / `243.38 ms` cold (median RSS `9,572 KiB`; TypeScript `101.58 MiB`)
  (Turbo beats Node `--jitless` on 6/17 workloads: `lazy-collections` `1.56x`, `crypto` `1.40x`, `json-stringify-inspector` `1.31x`, `bigint-noble-ed25519` `1.16x`, `richards` `1.10x`, and `json-parse-inspector` `1.07x`.)

Cold-Worker Heap (`cold_heap_probe_t4` on `6ed860a` `libqjs.a`, exact binary KiB = bytes / 1,024; exact byte match vs `turbo.1`–`turbo.3`):
- Initial `JS_NewRuntime` + `JS_NewContext`: `96.29 KiB` (`98,600 B` — zero cold bloat)
- 500 once-called props fns (Default / purged): `450.13 KiB` (`460,936 B`; 500 IC slabs = `109.31 KiB` / `111,936 B`) → `333.07 KiB` (`341,064 B`)
- 500 once-called props fns (Density, tail=0/w16): `333.05 KiB` (`341,048 B`; `-26.0%`, 0 cold IC slabs)
- 500 once-called arith fns (Default / tail=0): `406.93 KiB` (`416,696 B`) → `321.01 KiB` (`328,712 B`; `-21.1%`)

### 2. Cross-Platform Real Hardware Benchmarks (Same-Host Cohorts)

- **Windows x86-64 `WIN_X86_64`** (`v0.17.0-turbo.4`, Ryzen 3 3300X, CPU2, 7-engine cohort, 2026-11-28):
  - Measured binaries (`6ed860a`): MinGW SHA-256 `38be95760794...`, MSVC `/MT` SHA-256 `b583f8fad0d2...` (`KERNEL32.dll`-only PE imports verified).
  - MinGW GCC 13.1: V8-v7 `2,298.86` (`2.219x` vs Stock `1,035.97` [8/8], `1.615x` vs Bellard `1,423.69` [8/8], `+15.3%` vs `turbo.3` `1,994.55`); `micro56` `39.759 ns/op` (`sort 0.580 sum_us`, `micro57 idx 36.917`, `1.776x` Stock `70.602` [53/57], `1.656x` Bellard `65.826` [51/57], `1.107x` `turbo.3`); `JetStream-17` `135.72 ms` body / `135.32 ms` cold (`1.818x` Stock `246.72` [17/17 sweep], `1.488x` Bellard `201.97` [17/17 sweep], `1.169x` `turbo.3` `158.63`; median WS `11.7 MiB`, TypeScript WS `185.93 MiB`).
  - MSVC 19.50 `/MT`: V8-v7 `2,178.04` (`2.503x` vs Stock `870.15` [8/8], `1.530x` vs Bellard `1,423.69` [8/8 sweep], `+10.1%` vs `turbo.3` `1,978.92`); `micro56` `41.792 ns/op` (`sort 0.480 sum_us` [`4.21x` vs Stock], `micro57 idx 38.642`, `2.178x` Stock `91.017` [56/57], `1.575x` Bellard `65.826` [49/57], `1.110x` `turbo.3`); `JetStream-17` `145.20 ms` body / `144.61 ms` cold (`1.955x` Stock `283.83` [17/17 sweep], `1.391x` Bellard `201.97` [14/17], `1.170x` `turbo.3` `169.91`; median WS `11.5 MiB`, TypeScript WS `186.25 MiB`).
- **Linux ARM64 `LINUX_AARCH64`** (AWS Graviton2 Neoverse-N1 hardware measured on `v0.17.0-turbo.4` / `6ed860a`, GCC 13.4, CPU1, 2026-11-28, SHA-256 `91c2ed014d0f...`):
  - 4-engine cohort (`turbo4_arm`, `turbo3_arm`, `bellard_2026`, `stock_017`):
    - V8-v7 (monotonic): `1,320.47` (`1.861x` vs Stock NG `0.17.0` `709.60` [`8/8`], `1.574x` vs Bellard `838.70` [`8/8`], `+4.53%` vs `turbo.3` `1,263.30`; `RegExp 5.91x`, `RayTrace 2.30x`).
    - `micro56`: `66.157 ns/op` (`sort 0.980 sum_us`, `micro57 idx 61.449`; `1.495x` vs Stock `98.926` [`45/57`], `1.450x` vs Bellard `95.924` [`42/57`]).
    - `JetStream-17`: `220.48 ms` body / `218.16 ms` cold (`1.567x` body vs Stock `345.39 ms` [`15/17`], `1.370x` vs Bellard `302.15 ms` [`14/17`], `-4.38%` vs `turbo.3` `230.58 ms`; median RSS `10.9 MiB`, TypeScript RSS `169.82 MiB` [`-24.1%` vs `turbo.3` `223.83 MiB`]).
  - Paired same-host ABBA vs Node `v24.13.0 --jitless` (CPU1):
    - V8-v7: `1,313.85` vs `1,375.09` (`95.5%` at `1.67x` lower RSS [`157.4` vs `262.7 MiB`]; beats `V8 --jitless` on 4/8 subtests: `NavierStokes 1.48x`, `Crypto 1.27x`, `Splay 1.19x`, `RayTrace 1.04x`).
    - `micro56`: `65.975` vs `63.946 ns/op` (`96.9%`, `26/57` wins, `sort_bench` `0.99` vs `1.33 sum_us` [`1.34x` faster], `1.26x` lower RSS).
    - `JetStream-17`: `218.67` vs `183.12 ms` body (`83.7%` body / `90.3%` cold at `8.10x` lower median RSS [`11.0` vs `88.8 MiB`]; beats `V8 --jitless` on 5/17 workloads: `lazy-collections 1.51x`, `crypto 1.29x`, `bigint-noble-ed25519 1.08x`, `json-stringify-inspector 1.07x`, `js-tokens 1.02x`).
- **macOS x86-64 `MACOS_X86_64`** (`v0.17.0-turbo.5`, MacBookPro14,1 Intel Core i5-7360U, Darwin 22.6.0, Apple Clang 15.0.0, same-host cohorts, 2026-11-28; benchmarked SHA-256 `c013c6bbdc37...`, CFI-unwind-hardened final binary `2da16defd795...` has identical executable code across all 21 instruction sections):
  - V8-v7 (5-engine 2-ABBA): `2,054.5` (`1.96x` vs Stock NG `0.17.0` `1,049.5` [`8/8`], `1.69x` vs Bellard `2026-06-04 -O3` `1,215.5` [`8/8`], `1.44x` vs `PORTABLE` `1,427.5` [`8/8`], `92.9%` of Node `v26.4.0 --jitless` `2,211.5` at `2.26x` lower RSS [`179.3` vs `405.1 MiB`]; `+18.0%` vs `v0.15.1` `1,741.5`; beats Node on `NavierStokes 1.93x` & `Crypto 1.50x`).
  - `micro56` (4-engine 2-ABBA): `45.49 ns/op` (`sort_bench 0.83 sum_us`, `1.66x` vs Stock NG `75.59` [`55/57`, `sort 3.52x`], `1.59x` vs Bellard `-O3` `72.48` [`49/57`], `1.34x` vs `PORTABLE` `60.90` [`46/57`]); separate paired 2-ABBA vs Node `v26.4 --jitless`: `45.53` vs `42.17 ns/op` (`92.6%`, `25/57` wins, `sort 1.28x`, RSS `6.17` vs `166.12 MiB` [`26.9x` lower]).
  - `JetStream-17` (5-engine same-session per-workload aggregate): `152.40 ms` body (`1.68x` vs Stock NG `256.50 ms` [`16/17`], `1.52x` vs Bellard `-O3` `232.17 ms` [`16/17`], `1.36x` vs `PORTABLE` `207.49 ms` [`13/17`], `80.3%` of Node `122.40 ms` [`5/17` wins vs Node] at `6.00x` lower median RSS [`12.45` vs `74.66 MiB`]).
  - Includes Apple Clang 15 `indirectbr` spill mitigation (probed `-mllvm -tail-dup-indirect-size=4 -mllvm -tail-dup-placement-threshold=8`, cutting `_JS_LegacyCallInternal` stack ops `16.1x` [`21,742 -> 1,352`] and `_JS_CVMResumeInternal` `6.87x` [`10,310 -> 1,501`]), `Release`/`MinSizeRel` `-fomit-frame-pointer` (preserving `Debug`/`RelWithDebInfo`), hot static helper `always_inline` with anchor assertions and complete `adapted_include_files` SHA-256 receipts, exact full-span `__TEXT,__qjs_cvm` DWARF FDE + 24-bit compact-unwind offset + exact push/pop machine-code boundary row checks (`CFA=RSP+72`, `0x04xxxxxx`) + runtime Darwin `libunwind` recovery test using independent Mach-O `getsectiondata` bounds, and Python 3.9 receipt-driven `133`-file pregen/release compatibility (`962/962` CTest + zero-Python pregen + dual-prefix SDK C/C++11 consumer verified).
- **macOS ARM64 `PORTABLE` (historical)**: cross-compiled on `macos-15-intel` CI prior to the native `MACOS_ARM64` backend landing in `v0.17.0-turbo.10` (see [MACOS-ARM64-RELEASE.md](../arm64/MACOS-ARM64-RELEASE.md)).

### 3. Verification & Contract Qualification (`v0.17.0-turbo.4` / `turbo.5`, 2026-11-28)

- **Full Test262**:
  - Linux x86-64 (`5ef1e5723be9`, `82,220` cases): `40/82,220` inherited failures (`4,802` excluded, `5,736` skipped, `0` new, `0` changed, 100% identity match with stock `0.17.0`).
  - Native AWS Neoverse-N1 Linux ARM64 (`81,924`-case corpus): `39/81,924` errors (`4,785` excluded, `5,708` skipped, `0` crashes, `0` engine regressions vs stock `0.17.0`).
- **Cross-Platform CTests (`5,680 / 5,680` passed)**:
  - Linux x86-64 Release (`6ed860a`): `963/963` (`139/139` CVM CET-IBT `endbr64` targets verified in `qjs` and `qjsc`).
  - macOS x86-64 Release (`v0.17.0-turbo.5`): `962/962` (exact push/pop CVM DWARF FDE + Darwin `libunwind` recovery, `133`-file receipt-driven pregen, dual-prefix C/C++11 SDK consumer).
  - Linux `ASan+UBSan` (`PORTABLE` `RelWithDebInfo`, `UBSAN_OPTIONS=halt_on_error=1`): `218/218` + 50-case BigInt shift boundary matrix (`INT32_MIN`).
  - Windows MSVC `/MT`: `222/222` (`KERNEL32.dll`-only PE imports on `qjs.exe` and `qjsc.exe`).
  - Windows MinGW: `222/222`.
  - Linux ARM64 QEMU Release `1,267/1,267` & Instrumented `1,826/1,826` (`check_vm.py`: `AARCH64_VM_ELF_OK native_opcodes=161 full-FDE PIE NX no-WX`).
- **Targeted audit proofs**: Tier-5 constructor OOM exact-byte-limit fault injection (`47` OOM hits, `0` leaks / `0` double-frees on Linux x86-64 & ARM64 QEMU), `$262.IsHTMLDDA` `typeof` parity (`0/4` errors across MSVC, MinGW, Linux x86-64, ARM64 QEMU), and clean `git archive 6ed860a` pure-LF ARM64 reproducible build verification (`CRLF_MISMATCH_COUNT=0`).
- **Contracts**: `contracts.py` (`511` receipts, `0` stale), `test_arch_boundaries.py`, `validate_layout.py --require-native`, `test_format_contract.py` (`12/12`), `test_macho_x86.py`, and `release_version.py --tag v0.17.0-turbo.5` all pass.

### 4. V8-v7 Measurement History (Linux x86-64 Reference Host)

| Version | Date | V8-v7 ↑ | vs Stock NG | Highlights |
| --- | --- | ---: | --- | --- |
| Stock NG 0.15.1 | Baseline | 993.7 | 1.00× (0.15.1) | Pinned 0.15.1 C interpreter baseline |
| `v0.15.1-turbo.1` | 2026-11-11 | 1,942.7 | 1.96× (0.15.1) | Native Linux SysV ASM VM, Property ICs, RegExp/JSON |
| `v0.15.1-turbo.2` | 2026-11-19 | 2,020.3 | 2.03× (0.15.1) | Expanded fast paths, FramePool 512, broke 2,000 V8-v7 |
| `v0.15.1-turbo.3` | 2026-11-20 | 2,031.2 | 2.04× (0.15.1) | Hybrid RC + Generational Partial Cycle GC (−85.8% scans) |
| `v0.15.1-turbo.4-.8` | 2026-11-23 | 2,101.4 | 2.09× (0.15.1) | Cross-platform fast paths, `quickjs-turbo.h`, `WIN_X86_64`, musl/GCC 14 |
| `v0.17.0-turbo.3` | 2026-11-26 | 1,865.9 | 1.73× (0.17.0) | Monotonic 0.17.0 rebase, `txiki.js v26.11.0`, fast slice, audit fixes |
| `v0.17.0-turbo.4` | 2026-11-28 | 2,159.8 | 1.95× (0.17.0) | Waves 1–18 + ARM64 A1–A3: native CVM, Tier-5 VA ctor, RegExp, BigInt, PE TLS, CET `endbr64` (99.2% Def / 100.1% Dens V8 `--jitless`) |
| `v0.17.0-turbo.5` | 2026-11-30 | 2,365.0 | 2.02× (0.17.0) | Default build, remeasured as previous-release control in the `turbo.6` session |
| `v0.17.0-turbo.6` | 2026-11-30 | 2,342.2 | 2.00× (0.17.0) | Default build in the November 30 `turbo.6` session |
| `v0.17.0-turbo.7` | 2026-12-01 | 2,375.2 | 2.08× (0.17.0) | Default build on Linux x86-64; `turbo.6` scored `2,372.7` in this session |
| `v0.17.0-turbo.8` | 2026-12-03 | 2,400.8 | 2.07× (0.17.0) | Default build on Linux x86-64 (`+1.90%` vs Node `--jitless`, micro56 `35.70 ns/op`, −51.5% to −58.7% compile heap); `turbo.7` scored `2,379.9` in this session |
| `v0.17.0-turbo.10` | 2026-12-09 | 2,395.4 | 2.01× (0.17.0) | Same-host reference control (`428dd30a`) on Linux x86-64 (`100.9%` vs Node `--jitless`, micro56 `34.95 ns/op`, JetStream-17 `127.18 ms`) |
| `v0.17.0-turbo.11` | 2026-12-09 | 2,425.6 | 2.03× (0.17.0) | Default build on Linux x86-64 (`6508eeea`, `+2.13%` vs Node `--jitless`, micro56 `35.25 ns/op`, JetStream-17 `124.74 ms` [`-1.92%` vs t.10]); Native npm100 `31.34 ms` (`1.40×` NG) |
| `v0.17.0-turbo.12` | 2026-12-11 | 2,388.2 | 2.05× (0.17.0) | Default build on Linux x86-64 (`fac9250c`, `101.1%` vs Node `--jitless`, micro56 `35.35 ns/op` [`-1.97%` vs t.11], JetStream-17 `126.41 ms` [`-0.54%` vs t.11]); Native npm100 `31.57 ms` (`1.41×` NG) |
| `v0.17.0-turbo.13` | 2026-12-12 | 2,430.4 | 2.08× (0.17.0) | Default build on Linux x86-64 (`4f390cbd`, `104.0%` vs Node `--jitless`, micro56 `35.30 ns/op`, JetStream-17 `125.45 ms` [`-2.53%` vs t.12], `nsh_jscall` `81.36 ns` [`-13.96%` vs t.12]); Native npm100 `31.67 ms` (`1.40×` NG); Linux `manylinux_2_28` + `-fPIC` + Alpine `musl` SDKs (#31) |
| `v0.18.0-turbo.1` | 2026-12-14 | 2,414.4 | 2.09× (0.18.0) | Official QuickJS-NG `0.18.0` (`d7215b0ad3`) base alignment on Linux x86-64 (`fedd99a0`, `103.8%` vs Node `--jitless`, micro56 `35.20 ns/op`, JetStream-17 `124.64 ms` [`-0.52%` vs t.13], `nsh_jscall` `73.94 ns`); Native npm100 `31.64 ms` (`1.41×` NG); `JS_PurgePropertyIC` & 2026-12-13/14 CDP/audit closures (#32, #33, #35) |
| `v0.18.0-turbo.2` | 2026-12-15 | 2,428.1 | 2.07× (0.18.0) | Hybrid GC Wave G1 (#37, `EarleyBoyer` +3.25% Linux / +2.75% MSVC), opt-in GUI Frame-Budget GC Scheduler Wave G1.5 (#38, 54k unmount 377× lower P50, real `nsh-engine` 0 drops), sanitizer CI (#39) & 2026-12-15 audit closures on Linux x86-64 (`4581f664`, `103.5%` vs Node `--jitless`, micro56 `35.35 ns/op`, JetStream-17 `123.63 ms` [`-1.23%` vs t.1], `nsh_jscall` `70.50 ns`, Native npm100 `31.47 ms` [`1.42×` NG]) |
| `v0.18.0-turbo.3` | 2026-12-16 | 2,433.0 | 2.09× (0.18.0) | Unified QBC v2 lazy mmap bytecode & multi-entry closures (#41, #45, `0.57 ms` / `-61.3%` boot heap), Capsid v0.6.1 density & embedder guards (#44), and 2026-12-16 audit closures (#43) on Linux x86-64 (`60cf9195`, `105.4%` vs Node `--jitless`, micro56 `35.54 ns/op`, JetStream-17 `124.08 ms` [`-0.60%` vs t.2], `nsh_jscall` `73.29 ns`, Native npm100 `31.75 ms` [`1.40×` NG]) |
| `v0.18.0-turbo.4` | 2026-12-19 | 2,397.2 | 2.08× (0.18.0) | [Linux x86-64](../../benchmarks/turbo.4/linux-x86_64.md) (`faa017e4`) reached 104.9% of Node `--jitless`. In the same session, turbo.3 scored 2,387.9. Turbo.4 took 35.15 ns/op on Micro 56 and 126.13 ms on JetStream-17. |
| `v0.18.0-turbo.5` | 2026-12-31 | 3,231.5 | 3.21× (0.18.0) | [Linux x86-64](../../benchmarks/turbo.5/BENCHMARK-turbo.5.md) (`519b40b5`) with TJIT and RJIT enabled. The same CLI scored 2,067.5 with `QJS_BASELINE_JIT=0`. |
| `v0.18.0-turbo.6` | 2027-01-02 | 3,784.5 | 3.30× (0.18.0) | [Linux x86-64](../../benchmarks/turbo.6/BENCHMARK-turbo.6.md) (`61fc72b1`) with TJIT and RJIT enabled after #74–#78, #80, and #82 (`-172.0 KB` `.text`). The same CLI scored 2,318.5 with `QJS_BASELINE_JIT=0`. |
