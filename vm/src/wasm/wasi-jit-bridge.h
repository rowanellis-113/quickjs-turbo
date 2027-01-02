/* Flat WebAssembly/WASI host bridge for QuickJS-Turbo Adaptive Dual-Layer WASM-JIT.
 *
 * Layer 1 (Pure WASI / Standalone Wasm, 0 extra imports):
 *   Compiles hot QuickJS functions to a 64-bit fixed-width 3-address Register-IR
 *   with Borrowed-Local RC Elision and executes them inside a zero-call,
 *   zero-shadow-stack leaf Wasm nano-loop (`qjs_wjit_exec_l1`).
 *
 * Layer 2 (JS/Host-Bridged Dynamic .wasm JIT, 0 extra imports):
 *   When a host (Node.js, Browser, Deno, Bun, Worker, or custom WASI host)
 *   calls `QJS_WasmJitBindHost(compile_cb_idx)` with a `funcref` table index in
 *   `__indirect_function_table`, QuickJS-Turbo's in-engine `.wasm` binary
 *   emitter (`wjit-wasm-emit.inc`) compiles hot Register-IR functions directly
 *   into standalone WebAssembly 1.0 `.wasm` modules sharing linear `memory` and
 *   `__indirect_function_table`, executing JS loops as native V8 TurboFan /
 *   SpiderMonkey Ion / JSC OMG / Cranelift machine code.
 */
#ifndef QUICKJS_TURBO_WASI_JIT_BRIDGE_H
#define QUICKJS_TURBO_WASI_JIT_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__wasm__) && (defined(__GNUC__) || defined(__clang__))
#define QJS_WJIT_EXTERN __attribute__((visibility("default")))
#else
#define QJS_WJIT_EXTERN
#endif

#define QJS_WASM_JIT_ABI_MAGIC UINT32_C(0x54494a57) /* "WJIT" */
#define QJS_WASM_JIT_ABI_VERSION UINT32_C(1)

/* Host compiler callback signature placed in `__indirect_function_table`:
 *   - When `wasm_len > 0`: synchronously compile & instantiate
 *     `memory[wasm_ptr .. wasm_ptr + wasm_len)` with imports
 *     `{ e: { m: instance.exports.memory, t: instance.exports.__indirect_function_table } }`,
 *     insert exported function `"f"` into `__indirect_function_table`, and return
 *     its positive table index (`> 0`), or `<= 0` to decline (falls back to Layer 1).
 *   - When `wasm_len == 0` and `slot_or_uid > 0`: function bytecode was freed;
 *     host may clear `table.set(slot_or_uid, null)` and recycle `slot_or_uid`.
 */
typedef int32_t (*QJSWasmJitHostCompileFn)(const uint8_t *wasm_ptr, uint32_t wasm_len,
                                           uint32_t slot_or_uid);

typedef struct QJSWasmJitAbiTable {
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t helper_count;
    const uintptr_t *helpers;
} QJSWasmJitAbiTable;

/* Stats layout written by QJS_WasmJitGetStats(uint32_t out_stats[8]):
 *   [0] = active_max_layer (0 = disabled, 1 = Layer 1 Register-IR, 2 = Layer 2 Dynamic .wasm)
 *   [1] = l1_compiled
 *   [2] = l2_compiled
 *   [3] = declined
 *   [4] = l1_entries
 *   [5] = l2_entries
 *   [6] = osr_entries
 *   [7] = deopts
 */
enum {
    QJS_WJIT_STAT_ACTIVE_LAYER = 0,
    QJS_WJIT_STAT_L1_COMPILED = 1,
    QJS_WJIT_STAT_L2_COMPILED = 2,
    QJS_WJIT_STAT_DECLINED = 3,
    QJS_WJIT_STAT_L1_ENTRIES = 4,
    QJS_WJIT_STAT_L2_ENTRIES = 5,
    QJS_WJIT_STAT_OSR_ENTRIES = 6,
    QJS_WJIT_STAT_DEOPTS = 7,
    QJS_WJIT_STAT_COUNT = 8,
};

/* Bind (`compile_cb_idx > 0`) or unbind (`compile_cb_idx <= 0`) the host `.wasm`
 * compiler callback slot in `__indirect_function_table`.
 * Returns the resulting active max layer: 2 when bound (or 1 under QJS_WASM_JIT_LAYER=1),
 * 0 when unbound under standalone WASM32_TURBO default AUTO (stays on Tier-0) or disabled,
 * or 1 when unbound under PORTABLE+WJIT or explicit QJS_WASM_JIT=1 / QJS_TURBO_OPT_JIT_ON. */
QJS_WJIT_EXTERN int32_t QJS_WasmJitBindHost(int32_t compile_cb_idx);

/* Return a pointer to the static read-only WASM-JIT ABI descriptor in linear memory. */
QJS_WJIT_EXTERN const QJSWasmJitAbiTable *QJS_WasmJitGetAbiTable(void);

/* Query runtime WASM-JIT statistics (`out_stats8` may be NULL) and return active max layer.
 * Safe to invoke before `wasi.start()` / first JS execution (does not call `getenv()` before
 * WASI environ init; reflects host binding and `QJS_SetTurboDefaults()` immediately). */
QJS_WJIT_EXTERN uint32_t QJS_WasmJitGetStats(uint32_t *out_stats8);

#ifdef __cplusplus
}
#endif

#endif /* QUICKJS_TURBO_WASI_JIT_BRIDGE_H */
