# Linux x86-64 Release Qualification

Current release: [`v0.18.0-turbo.6`](../../../releases/v0.18.0-turbo.6.md) ([turbo.6 benchmark report](../../../benchmarks/turbo.6/BENCHMARK-turbo.6.md)).

Historical interpreter baseline: **v0.18.0-turbo.4 on Linux x86-64** · `faa017e4` · [suite results](../../../benchmarks/turbo.4/linux-x86_64.md) and [C→JS timings](../../../benchmarks/turbo.4/nsh-jscall-linux-x86_64.md) compared with turbo.3.

## `v0.18.0-turbo.4` · Native Linux x86-64

The [Linux SDKs](../../common/PRODUCT-BASELINE.md) support `manylinux_2_28` glibc, Alpine `musl` and `-fPIC`. The [measurement checks](../../../benchmarks/turbo.4/AUDIT-SUMMARY-turbo.4.md) identify the binaries used for the comparisons above. Earlier results cover [turbo.3](../../../benchmarks/turbo.3/linux-x86_64.md), [turbo.3 C→JS](../../../benchmarks/turbo.3/nsh-jscall-linux-x86_64.md) and [turbo.10](../../../benchmarks/turbo.10/AUDIT-SUMMARY-turbo.10.md).

## Historical Verification

### `v0.17.0-turbo.6` (`3eb7997a`)

The native SDK, Linux ASan+UBSan, and Linux x86-64 Test262 jobs passed. The build and Test262 run links are in [PRODUCT-BASELINE.md](../../common/PRODUCT-BASELINE.md). `BENCHMARK-turbo.6.md` contains the same-host measurements and SHA-256 hashes of the measured executables.

### Archived Qualification for `v0.17.0-turbo.4` (2026-11-28)

- **Qualified image**: `v0.17.0-turbo.4` (engine commit `6ed860a`; Linux binary SHA-256 `d039a99a9b8d801d29b9c6dd51780d7ca06a969082c660a19545c6bd43f13015`).
- **Pinned upstream**: QuickJS-NG `0.17.0` (`7b5f588e0f9b643e2996f291bfc861abeaceddc2`; all 19 source pins verified intact).

#### Build & Toolchain Scope

- Qualified toolchain: GCC 13.3 (`glibc` & `musl` target triple support), GNU binutils 2.42 (`readelf`, `objdump`, `as`), CMake 3.20+, Ninja, Python 3.9+ (`3.10+` for native ELF codegen).
- Backend selection: `QJS_FRAME_BACKEND=LINUX_X86_64` or `AUTO` (with default-ON `QJS_BASELINE_JIT=AUTO` three-tier `TJIT+RJIT`; pass `-DQJS_BASELINE_JIT=OFF` or `QJS_BASELINE_JIT=0` for strict zero-JIT); automatically falls back to `PORTABLE` on shared libraries, Debug builds without `-DNDEBUG`, unqualified Sanitizers (`ASan`/`UBSan`), or `FORCE_GC_AT_MALLOC`.
- Build & install wrapper:

```sh
bash vm/tools/x86/linux/build/product-linux.sh build/linux-native out/sdk-linux-native
```

#### Verification Matrix (`v0.17.0-turbo.4`, 2026-11-28)

- **Linux x86-64 Release (`LINUX_X86_64`)**: `963/963` CTests; CET-IBT audit confirms `139/139` distinct CVM indirect jump-table targets emit `endbr64` (`missing=0`) in both `qjs` and `qjsc`; Tier-5 VA constructor exact-byte-limit OOM fault injection (`47` OOM hits, `0` leaks / `0` double-frees); `$262.IsHTMLDDA` `typeof` parity (`0/4` errors).
- **Linux `ASan+UBSan`** (`PORTABLE` auto-fallback, `RelWithDebInfo`, `UBSAN_OPTIONS=halt_on_error=1`): `218/218` CTests + 50-case BigInt shift boundary matrix including `(1n << 64n) >> -2147483648n`.
- **Cold-heap zero-bloat gate** (`cold_heap_probe_t4` on `6ed860a` `libqjs.a`): exact match (`empty_malloc = 98,600 B` = `96.29 KiB` exact binary KiB; 500-fn props Default `450.13 KiB` → purged `333.07 KiB` → Density `333.05 KiB`).
- **Full Test262** (`5ef1e5723be9`, `82,220` cases): `40/82,220` inherited failures (`4,802` excluded, `5,736` skipped, `0` new, `0` changed, 100% matching stock `0.17.0`).
- **`txiki.js v26.11.0` (`5133e8a`) host integration** (verified on `0.17.0` `BC_VERSION 29` baseline):
  - `AUTO` (`LINUX_X86_64`): `467/468` `tests/` (`1` failure `test-lookup.js` due to WSL2 external DNS `EAI_AGAIN`; all FFI tests pass), `4/4` `tests/advanced/`, `tjsc -m` `BC_VERSION 29` RegExp compile + `tjs.engine` `deserialize`/`evalBytecode` round-trip.
  - `BUILD_WITH_GC_STRESS=ON` (`PORTABLE`, `TJS_GC_STRESS=1`, `TJS_TEST_TIMEOUT=120000`): `466/468` batch + standalone `test-tls-gc-pending-write.js` pass (`467/468` functional; only WSL2 DNS `test-lookup.js` `EAI_AGAIN`).
- **Cross-platform parity** (`4,718/4,718` CTests): Windows `WIN_X86_64` MSVC `/MT` (`222/222` CTest, `KERNEL32.dll`-only PE imports) and MinGW (`222/222` CTest); Linux ARM64 (`1,267/1,267` Release, `1,826/1,826` Instrumented, native AWS Neoverse-N1 Test262 `81,924` cases with `0` engine regressions, `161` native opcodes + zero-spill AArch64 CVM); `contracts.py` (`511` receipts, `0` stale, `CRLF_MISMATCH_COUNT=0`), `test_format_contract.py` (`12/12`), `test_arch_boundaries.py`, `validate_layout.py --require-native`, `test_macho_x86.py`, and `release_version.py --tag v0.17.0-turbo.4` pass.

## Related Documents

- Historical `turbo.4` performance scores and hotspot tables: [LINUX-FINAL-REVIEW.md](LINUX-FINAL-REVIEW.md)
- ABI contracts & strict-W^X Baseline JIT architecture: [ABI-AND-BASELINE-JIT.md](../../common/ABI-AND-BASELINE-JIT.md)
- Per-worker bring-up notes: `workers/LINUX-*.md`
