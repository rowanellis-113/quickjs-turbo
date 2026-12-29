# Hybrid Reference Counting and Generational Partial Cycle GC

QuickJS-Turbo retains QuickJS's deterministic immediate reference counting while replacing whole-heap cycle scanning and recursive destruction hotspots with an integrated four-pillar memory reclamation pipeline. Upstream public headers and struct field offsets remain unchanged.

## Architecture Overview

1. **Generational boundary-node partial trial-deletion**:
   A single sentinel node (`JSRuntime.hybrid_gc_boundary`) is inserted at the tail of `JSRuntime.gc_obj_list` after every collection. Young objects allocated since the last collection sit after this boundary with a 1-bit `hybrid_young` flag inside `JSGCObjectHeader` (zero struct growth).
   Minor collections traverse only `O(|Young| + |OutEdges(Young)|)` without write barriers and fall back to full trial-deletion every 12 minor collections, when heap growth exceeds `1.75×` post-full baseline, when a minor collection leaves the heap `>= 1.375×` post-full baseline while reclaiming `< 12.5%` (preventing old-gen cyclic turnover from overshooting the `1.5×` RSS envelope), or near `malloc_limit`.

2. **Specialized inline GC graph walker**:
   `JS_HYBRID_DEFINE_WALKER` specializes decref/scan1/scan2 walks inline for ordinary objects and dense arrays while keeping Property IC weak prototype-shape edges sound (`js_hybrid_ic_minor_propagate`, `js_hybrid_ic_minor_restore`, `js_property_ic_gc_prune`).

3. **Iterative `O(1)`-C-stack synchronous RC destruction**:
   `js_hybrid_free_object_root` releases acyclic trees iteratively via an intrusive LIFO stack over `JSGCObjectHeader.link.next`, checking inline properties (`!qjs_inline_property_current(obj)`) and FramePool header sizes.

4. **Native VM borrowed-copy & fast string/rope leaf drop**:
   - **Linux, macOS & Android x86-64** (`LINUX_X86_64`, `MACOS_X86_64`, `ANDROID_X86_64`): `JS_LinuxHybridDropString1` and borrowed dense-array indexed loads (`drc_ok == 1`) keep mod-64 opcode phase alignment.
   - **Linux, macOS & Android ARM64** (`LINUX_AARCH64`, `MACOS_ARM64`, `ANDROID_ARM64`): direct `js_hybrid_drop_string1` leaf drop in the native AArch64 VM.
   - **Windows x86-64** (`WIN_X86_64`): enabled natively via `win64-native-supplements.inc`.

## Runtime & Build Controls

- **CMake option**: `-DQJS_HYBRID_GC=ON` (enabled across all native backends, `WASM32_TURBO`, and `PORTABLE`; also configurable via `quickjs-turbo.h`).

| Environment Variable | Effect |
| --- | --- |
| `QJS_DISABLE_HYBRID_GC=1` | Disable all Hybrid GC & Fast RC paths |
| `QJS_DISABLE_PARTIAL_CYCLE=1` | Disable minor cycle collection & inline walker |
| `QJS_DISABLE_FAST_RC=1` | Disable iterative tree free, pool-size fast path, and VM leaf drops |
| `QJS_HYBRID_GC_REPORT=1` | Print JSON GC statistics to `stderr` at teardown |

> [!NOTE]
> Like all diagnostic `QJS_DISABLE_*` controls, these variables use **presence semantics** (`getenv(name) != NULL`, including `=0`); unset the variable to re-enable, or use `QJS_SetTurboDefaults()` / `JS_SetRuntimeTurboOptions()` in `quickjs-turbo.h` for explicit typed `ON`/`OFF` configuration.

## Opt-In GUI Frame-Budget GC Scheduler (`quickjs-turbo.h`)

For 60/120 FPS interactive hosts (e.g., UI frameworks, browsers) where P99 single-frame pause matters, QuickJS-Turbo provides an opt-in, default-OFF scheduling layer over Hybrid GC with zero overhead when disabled (`sync_free_budget == 0`). All three APIs require `-DQJS_HYBRID_GC=ON` with Hybrid GC active on the runtime:

- `QJS_GCSchedulerConfigInit(&cfg)` / `QJS_SetGCScheduler(rt, &cfg)`: Caps synchronous cascading object teardown per `JS_FreeValue` root (e.g., `sync_free_budget = 256`–`512`), queueing excess pure-JS containers (`Object`, `Array`, plain `BytecodeFunction` without `home_object`, `WeakRef`, or prototype bits) onto `hybrid_deferred_free_stack` up to `max_deferred_objs` while preserving immediate finalization for `ArrayBuffer`s, custom C classes, `WeakRef` targets, and prototypes. Lowering `max_deferred_objs` drains excess queued nodes synchronously down to the new cap. Returns `< 0` if `sync_free_budget > 0` while Hybrid GC / Fast RC is disabled; disabling `hybrid_gc` via `JS_SetRuntimeTurboOptions(..., QJS_TURBO_OFF)` drains pending deferred nodes and symmetrically resets `sync_free_budget`, `max_deferred_objs`, and `in_frame`.
- `QJS_SetGCFrameMode(rt, 1 / 0)`: Suppresses automatic Full GC escalation during a latency-critical render frame (running Minor GC only while preserving a `malloc_limit`-aware emergency Full GC safety valve; no-op when Hybrid GC is disabled).
- `QJS_RunGCIdle(rt, budget_us)`: Drives bounded deferred teardown + Minor/Full GC within a monotonic microsecond VSync budget (`budget_us > 0`, using a cold-start + EMA Full-GC duration estimate) or runs an unbounded quiescent sweep (`budget_us == 0`; returns `QJS_GC_IDLE_DONE` when Hybrid GC is disabled).

## Measured Impact (Reference Linux x86-64 Host)

- Full-heap trial-deletion scans on V8-v7 reduced **85.8%** (`600 → 85`).
- `hybrid_bench.js`: `resident_cycle_churn` **−33.56%** (`1.50×`), `deep_tree_free` **−7.37%**, `local_slot_loop` **−6.50%**, `resident_acyclic_dto` **−4.19%**, string slices **9.6%–11.0%** faster.
