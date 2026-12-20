/* Zero-dependency WebAssembly 1.0 host binder for QuickJS-Turbo Layer 2 WASM-JIT.
 *
 * Works in Node.js (v16+), Browsers, WebWorkers, Deno, Bun, and edge runtimes
 * supporting dynamic WebAssembly.Module compilation, while preserving 0 non-WASI
 * imports on the shipped qjs / qjs.wasm binary.
 */

/* 41-byte WebAssembly 1.0 MVP trampoline module:
 *   (module
 *     (type (func (param i32 i32 i32) (result i32)))
 *     (import "e" "c" (func (type 0)))
 *     (export "f" (func 0)))
 * Wraps a JS host callback into a genuine Wasm `funcref` accepted by
 * `WebAssembly.Table.prototype.set` without requiring WebAssembly.Function. */
const TRAMPOLINE_WASM = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x08, 0x01, 0x60, 0x03, 0x7f, 0x7f, 0x7f, 0x01, 0x7f,
  0x02, 0x07, 0x01, 0x01, 0x65, 0x01, 0x63, 0x00, 0x00,
  0x07, 0x05, 0x01, 0x01, 0x66, 0x00, 0x00,
]);

let cachedTrampolineMod = null;

/**
 * Bind Layer 2 dynamic `.wasm` JIT compilation to an instantiated QuickJS-Turbo
 * WASI Command or Reactor `WebAssembly.Instance`.
 *
 * @param {WebAssembly.Instance} instance
 * @param {{ enabled?: boolean, onCompileError?: (err: unknown) => void }} [options]
 * @returns {{ bound: boolean, activeLayer: number, stats: () => number[], unbind: () => void }}
 */
export function bindQuickJSWasmJit(instance, options = {}) {
  const exports = instance?.exports;
  const bindFn = exports?.QJS_WasmJitBindHost;
  const statsFn = exports?.QJS_WasmJitGetStats;
  const memory = exports?.memory;
  const table = exports?.__indirect_function_table;

  const readStats = () => {
    if (typeof statsFn !== "function" || !memory) return [0, 0, 0, 0, 0, 0, 0, 0];
    const malloc = exports.malloc;
    const free = exports.free;
    if (typeof malloc === "function" && typeof free === "function") {
      const ptr = malloc(32);
      if (ptr) {
        statsFn(ptr);
        const out = Array.from(new Uint32Array(memory.buffer, ptr >>> 0, 8));
        free(ptr);
        return out;
      }
    }
    return [statsFn(0) >>> 0, 0, 0, 0, 0, 0, 0, 0];
  };

  if (
    options.enabled === false ||
    typeof bindFn !== "function" ||
    !(memory instanceof WebAssembly.Memory) ||
    !(table instanceof WebAssembly.Table)
  ) {
    const active = typeof statsFn === "function" ? statsFn(0) >>> 0 : 0;
    return { bound: false, activeLayer: active, stats: readStats, unbind: () => {} };
  }

  const freeSlots = [];
  const jitImports = { e: { m: memory, t: table } };

  const hostCompile = (wasmPtr, wasmLen, slotOrUid) => {
    const len = wasmLen >>> 0;
    if (len === 0) {
      const slot = slotOrUid >>> 0;
      if (slot > 0 && slot < table.length) {
        try {
          table.set(slot, null);
          freeSlots.push(slot);
        } catch (_) {
          /* Ignore non-nullable table implementations */
        }
      }
      return 0;
    }
    try {
      /* Re-read memory.buffer on every call because linear memory may have grown. */
      const bytes = new Uint8Array(memory.buffer, wasmPtr >>> 0, len);
      const jmod = new WebAssembly.Module(bytes);
      const jinst = new WebAssembly.Instance(jmod, jitImports);
      const fn = jinst.exports.f;
      if (typeof fn !== "function") return 0;
      const slot = freeSlots.length > 0 ? freeSlots.pop() : table.grow(1);
      table.set(slot, fn);
      return slot | 0;
    } catch (err) {
      if (typeof options.onCompileError === "function") {
        options.onCompileError(err);
      }
      return 0;
    }
  };

  try {
    if (!cachedTrampolineMod) {
      cachedTrampolineMod = new WebAssembly.Module(TRAMPOLINE_WASM);
    }
    const trampInst = new WebAssembly.Instance(cachedTrampolineMod, {
      e: { c: hostCompile },
    });
    const cbSlot = table.grow(1);
    table.set(cbSlot, trampInst.exports.f);
    const activeLayer = bindFn(cbSlot) | 0;
    return {
      bound: activeLayer === 2,
      activeLayer,
      stats: readStats,
      unbind: () => {
        bindFn(0);
        try {
          table.set(cbSlot, null);
        } catch (_) {}
      },
    };
  } catch (err) {
    if (typeof options.onCompileError === "function") {
      options.onCompileError(err);
    }
    const active = typeof statsFn === "function" ? statsFn(0) >>> 0 : 0;
    return { bound: false, activeLayer: active, stats: readStats, unbind: () => {} };
  }
}
