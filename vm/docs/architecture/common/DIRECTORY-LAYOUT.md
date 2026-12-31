# Product Directory Layout (`vm/`)

Upstream QuickJS-NG `0.18.0` (`d7215b0ad3fc2c562e8317fd9bca058fd4863804`) remains byte-for-byte unmodified at the repository root (`../`); all product work lives under `vm/`.

**Architecture hierarchy rule inside `vm/`**: `common/ | arm64/ | x86/ | wasm/` across `src/`, `asm/`, `tools/`, `cmake/`, `tests/`, and `docs/architecture/`.

## Owned Sources (`vm/src/` & `vm/asm/`)

| Scope | Paths & Contents |
| --- | --- |
| **Common C overlays** | `src/common/{abi,array,bytecode,call,cdp,debug,function,internal,io,jit,json,kernel,linux,macho,memory,promise,property,regexp,string,value,wire}/` — includes `jit/{rjit.inc,tjit_*.{h,inc}}` (x86-64/shared TJIT + RJIT), `property/inline-*.{h,inc}`, `property/fast-*.inc`, `value/{instanceof-fast,bigint-divrem-fast}.inc`, `call/{compound-leaf,fast-for-of-next}.inc`, `kernel/{fast-construct,fast-array-from,fast-slow-ops,literal-field-scan}.*`, `internal/{fast-tls.h,framework-fastpaths.inc,fast-{json,promise,uri-num,string,array,object}.inc}`, `linux/virtual-arguments-fast.inc`, and `memory/{hybrid-gc.{h,inc},shared-source.inc}` |
| **ARM64** | `src/arm64/{common,common/jit,linux/abi}/` and `asm/arm64/{common,linux}/` |
| **x86-64** | `src/x86/{android,common,common/jit,linux/abi,macos,win64/{abi,common,internal,mingw64}}/` and `asm/x86/{linux,win64/{common,mingw64}}/` |
| **WebAssembly (`wasm32`)** | `src/wasm/{wasm32-hot-ops.inc,wasm32-runtime.inc,wjit-*,wasi-*}` |

## Tools & Build Orchestration (`vm/tools/`)

| Scope | Paths |
| --- | --- |
| **Common** | `tools/common/{abi,backports/{...,wire_overlay.py,fast_pools_overlay.py,cdp_libc_overlay.py,c_source_match.py},bench,c_extract,elf,format,macho,paths.py,modules.json,export-pregen.py}` |
| **ARM64** | `tools/arm64/{android,build,macos,verify,vm,workers,paths_arm64.py}` |
| **x86-64** | `tools/x86/{android,common/{abi,codegen,coff_probe.py,build_tools.py,measure_layout_common.py,paths_x86.py},linux/{build,...},macos/{build,...},win64/{codegen,measure_layout_win64.py,prepare_win64_native.py,win64_workers.py,win64_asm_inject.py}}` |
| **WebAssembly** | `tools/wasm/{prepare_wasm32.py,bench_wasm32.py,build_wasi_peers.py}` |

## CMake, Tests, Docs & CI (`vm/`)

- **CMake**: `cmake/{common/{...,NdebugProbe.cmake},arm64/{...,android,macos},x86/{android,linux,macos,win64},wasm/{...,PortableWjit.cmake}}/` & `cmake/QuickJSUpstreamPin.cmake`
- **Tests**: `tests/{common,arm64,x86/{common,linux,macos},wasm}/` (upstream tests stay untouched at `../tests/`)
- **Docs**: `docs/architecture/{common,common/subsystems,arm64,arm64/workers,x86/{linux,linux/workers,macos,win64},wasm}/` and `docs/benchmarks/`
- **Metadata & CI helpers**: `VERSION`, `quickjs-turbo.h`, `quickjs-turbo-debug.h`, `src/sources.json`, `ci/{build_android_ndk.py,check_debugger.py,check_macos_merge_gate.py,check_release_peers.py,check_sdk_probes.py,docker_image_tags.py,docker_runtime_smoke.sh,generate_readme_charts.py,guard_vm_integration.py,install_win64_mingw.py,optimization_coverage.py,release_version.py,test_ci_helpers.py,turbo_history.py,verify_elf_sdk.py,verify_pe_imports.py,verify_sdk_receipt.py,verify_test262.py,verify_wasi_ubsan_subset.py}` (GitHub Actions workflows live at `../.github/workflows/`).

> [!NOTE]
> Build artifacts belong under `../build/` and `../out/`, never inside tracked source. `../test262/` is an optional pinned submodule. Normal builds use committed `../gen/` snapshots and require neither Node.js nor a prior `qjs` binary.
