# v0.17.0-turbo.8 Audit & Verification Summary

Date: 2026-12-03
Engine snapshot: `16cf76ea8470ece153967ef894000725edce8b96+turbo.8` (strictly under `vm/`; all 19 upstream QuickJS-NG `0.17.0` root files untouched)

## 1. Completed Independent Audit Rounds

All three engineering waves targeting `v0.17.0-turbo.8` underwent independent cross-platform re-verification and final sign-off before benchmarking:

1. **Multi-platform Interpreter & Bytecode Dispatch Optimization**
   - Unified fast-path improvements across `LINUX_X86_64`, `LINUX_AARCH64`, `WIN_X86_64` (MSVC / MinGW), and `MACOS_X86_64` (`adapt_macho.py`).
   - Verified `micro56` latency reductions across all four benchmarked platforms (`-8.52%` Linux x86-64, `-16.90%` Linux ARM64, `-9.62%` Windows MSVC, `-10.59%` Windows MinGW) and V8-v7 score gains across all four platforms (`+0.23%` to `+1.73%`).
2. **MinGW Arena Empty-Page Retention & Custom-Allocator Quota Hardening**
   - Root cause verified via per-bucket counters on `js-tokens`: the hot class is the **96 B bucket (index 10)** (`sizeof(JSString) == 24 B` in MinGW Release), reducing refills from `346,350` to `1` in the steady-state window and closing the MinGW `js-tokens` regression.
   - **Host quota compatibility fix**: Both slab release paths retain immediate empty-page return when `JS_NewRuntime2` uses a custom embedder allocator, preserving tight host byte budgets (verified on MinGW static and shared builds) while keeping the empty-page cache for the default CLI allocator.
3. **Compiler-Memory & Shared-Source Optimization (3 External Audit Rounds — Signed Off)**
   - **Whole-bundle post-compile heap reduction** (Linux x86-64, 4 alternating blocks, [raw data](compiler-memory-bundles.json)):
     - `acorn.bundle.js` (252.5 KiB): `1,579,224 B → 766,104 B` (**-51.5%** vs `turbo.7`, **-45.8%** vs stock NG), `RssAnon` **-37.5%**, compile time **-6.0%**.
     - `prettier.bundle.js` (597.3 KiB): `5,911,296 B → 2,567,864 B` (**-56.6%** vs `turbo.7`, **-49.2%** vs stock NG), `RssAnon` **-46.6%**, compile time **-3.8%**.
     - `typescript-compiler.js` (1,228.6 KiB): `6,594,520 B → 2,726,088 B` (**-58.7%** vs `turbo.7`, **-54.0%** vs stock NG), `RssAnon` **-52.0%**, compile time **-5.4%**.
   - **Audit-hardened runtime & metadata invariants**:
     - Escaping small leaf closures no longer pin parent source slabs (`1 MiB` parent with 31 B escaping leaf shrinks to `432 B` retained after GC across Linux x86-64, ARM64/QEMU, MSVC, and MinGW).
     - Multi-block shared-source shrink runs in a **single pass** $O(G \log M)$ over `gc_obj_list` with per-block atomic commit/rollback (`2,048 × 2` callbacks batch GC: `104.210 ms → 0.688 ms`, **151× faster**; tight-quota OOM rollback verified on all 4 platforms with zero leaked partial copies).
     - Shared-source lookup uses an intrusive AVL tree (`4,000` independent parents: `JS_ComputeMemoryUsage` `42.69 ms → 0.38 ms`, release `43.93 ms → 1.47 ms`).
     - `HeapProfiler` tracks shared source slabs with a 5-state ownership table so DevTools heap snapshots account for shared source bytes accurately.
     - Debug `ENABLE_DUMPS` respects `source_len` boundaries and never prints past child function ends.
     - glibc `malloc_trim(0)` is gated by a 64 KiB peak-to-live delta (`0` trims on trivial 64 KiB compiles).
     - `OWN_BYTECODE_TAIL` reserves exact `6 + code_len` bytes on both `LINUX_X86_64` and `LINUX_AARCH64`, with consistent top-level and nested `creator_inventory.reservation` receipt metadata.

## 2. Permanent Regression Test Coverage Added

The following regressions have dedicated CTest or artifact checks. The measurements in section 1 used separate audit workloads.

- `vm/tests/common/native_compiler_memory.c` checks escaping leaves, release order for 2,000 parents, tight-quota rollback and GC batches of up to 1,024 blocks. It also checks the five native bytecode-tail boundaries, default MinGW arena page reuse and immediate page return for custom allocators.
- `vm/tests/common/native_p0_p2_host.c` measures lookup comparisons during accounting and release at 128 and 1,024 parents. Its separate GC probe bounds object-list visits for 256 shared-source blocks.
- `vm/tests/common/test_bytecode_dump_bounds.py`: Debug `ENABLE_DUMPS` slice-boundary enforcement.
- `vm/tests/common/test_compiler_memory_contracts.py` and `test_pregen_compiler_memory.py` verify the allocation formulas and require the receipt in native generated and pre-generated builds. The bundle test checks omitted files and altered formulas against the actual consumer.
- `vm/tests/common/test_debugger_core.c`: `HeapProfiler` shared-source snapshot accounting.
- `vm/tests/common/test_debugger_overlay_contract.py` (`interpreter-debugger-overlay-contract`): verifies zero-compile debugger isolation when `QJS_DEBUGGER=OFF` and guards debugger overlay invariants against interpreter edits.
- `vm/tests/arm64/property-hints.c`: updated exact `code_len`-derived tail OOM assertions (2 tests brought into full instrumented suite).

## 3. Eight-Configuration Verification Matrix (5,203 / 5,203 PASS)

These counts describe the compiler-memory sign-off before the subsequent regression tests were added.

| Configuration | Backend / Mode | Result |
| --- | --- | ---: |
| Windows x64 MSVC `/MT` Release | `WIN_X86_64` | **231 / 231 PASS** |
| Windows x64 MinGW Release | `WIN_X86_64` | **231 / 231 PASS** |
| Windows x64 MinGW Shared | `PORTABLE` | **211 / 211 PASS** |
| Linux x86-64 Release | `LINUX_X86_64` | **972 / 972 PASS** |
| Linux x86-64 Shared | `PORTABLE` | **212 / 212 PASS** |
| Linux x86-64 Release, debugger enabled | `PORTABLE` | **235 / 235 PASS** (separate Debug build **3 / 3**, including dump bounds) |
| Linux ARM64 QEMU Release | `LINUX_AARCH64` | **1,276 / 1,276 PASS** |
| Linux ARM64 QEMU Instrumented | `LINUX_AARCH64` | **1,835 / 1,835 PASS** |
| **Total CTest Matrix** | **8 configurations** | **5,203 / 5,203 PASS** |

Additional static & host gates verified clean:
- `vm/tools/common/format/contracts.py`: `513 checked; 0 stale`
- `vm/tests/common/test_arch_boundaries.py`: `ARCH_BOUNDARIES_OK`
- `vm/tests/x86/macos/test_macho_x86.py` reports `MACHO_X86_POLICY_OK`.
- The public host reports `P0_P2_HOST_PASS`. The installed SDK symbol check in `vm/ci/check_sdk_probes.py` reports `SDK_PROBE_SYMBOLS_PASS` and requires a positive control from the private probe build.
- `vm/ci/check_release_peers.py` & `vm/ci/release_version.py`: verified against all four `v0.17.0-turbo.8` platform receipts.

## 4. Final CI, Debugger & Test262 Sign-Off (`f9cda551`)

Following the benchmark freeze (`16cf76ea+turbo.8`), two x86-64 generator bug fixes (`ae5351d7` and `f9cda551` in `vm/tools/x86/linux/generate-vm.py`, covering `JS_LinuxGetArrayElStrKey` and `JS_LinuxPutArrayElObjInt` decline fallback) and the permanent `interpreter-debugger-overlay-contract` test were verified across all GitHub Actions workflows on `main@f9cda551`:
- **CI** (`9/9 PASS`, including `MACOS_X86_64 + SDK`): `https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47091672908`
- **Debugger** (`6/6 PASS`): `https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47091673202`
- **Test262** (`5/5 PASS`): `https://github.com/rowanellis-113/quickjs-turbo/actions/runs/47091673053`
