/*
 * QuickJS-Turbo Three-Tier Light-JIT Umbrella Manifest
 *
 * Included as a single unity compilation unit into generated quickjs.c so all
 * cross-module static inline helpers retain full compiler visibility while
 * keeping each subsystem cleanly isolated by responsibility and contract:
 *   0. tjit_internal.h             - Shared ABI frames, cache structs & cross-module contracts
 *   1. tjit_runtime_arena.inc      - Runtime lifecycle, W^X publishing & free-list pools
 *   2. tjit_ic_stubs.inc           - Shared property/element IC stubs & BigInt/ALU helpers
 *   3. tjit_cfunc_tier2_bridge.inc - CFunc fast shared bridge, Tier-2 upgrade & value/ALU stubs
 *   4. tjit_call_stubs.inc         - Multi-lane direct/proto call RX stubs & spread matcher
 *   5. tjit_call_runtime.inc       - Direct JS/CFunc/coro dispatch, global cells & objlit stub
 *   6. tjit_ctor_stubs.inc         - Constructor boilerplate analysis & direct_ctor_stub
 *   7. tjit_ops_iter_slow.inc      - Misc opcode slow helpers & sync/async iterator lanes
 *   8. tjit_dfg_lbbv.inc           - VStack, DFG-Lite v2 dataflow & loop register pinning
 *   9. tjit_inliner_sro.inc        - Watchpoints, C2a ctor inlining, small-callee inliner & SRO
 *  10. tjit_compiler_cold_tail.inc - Known-shape helpers & Pass-2 out-of-line cold tail
 *  11. tjit_compiler_pass0.inc     - TJitCompileCtx session state & Pass-0 pre-scans/LBBV plan
 *  12. tjit_compiler_peepholes.inc - Pass-1 switch jump tables & multi-opcode super-peepholes
 *  13. tjit_compiler_op_core.inc   - Pass-1 stack, slots, numeric/bitwise ALU & branch emitters
 *  14. tjit_compiler_op_ic_calls.inc - Pass-1 DataIC, calls/ctors, closures, coroutines & iterators
 *  15. tjit_compiler_tiered.inc    - Top-level Tier-1/Tier-2 pipeline orchestrator & admission
 *  16. tjit_osr_bridge.inc         - Direct-call entry, loop-backedge OSR & coroutine pools
 */

#if defined(QJS_TJIT_ARCH_OK)
#if !defined(QJS_INTERP_FRAME_LINUX) && !(defined(__aarch64__) && defined(QJS_INTERP_FRAME)) &&    \
    !(defined(_WIN32) && defined(QJS_ENABLE_INTERP_FRAME))
#error "TJIT requires a native TVM interpreter backend"
#endif

#if defined(_M_X64) && !defined(__x86_64__)
#define __x86_64__ 1
#define QJS_TJIT_UNDEF_X86_64 1
#endif

#pragma push_macro("malloc")
#pragma push_macro("calloc")
#pragma push_macro("realloc")
#pragma push_macro("free")
#undef malloc
#undef calloc
#undef realloc
#undef free

#include "src/common/jit/tjit_internal.h"
#include "src/common/jit/tjit_runtime_arena.inc"
#include "src/common/jit/tjit_ic_stubs.inc"
#ifdef QJS_TEST_CTOR_CACHE_PROBES
TJIT_EXPORT int qjs_tjit_debug_wx_arena_mode(void)
{
    return tjit_arena_wx_mode();
}
#endif
#include "src/common/jit/tjit_cfunc_tier2_bridge.inc"
#include "src/common/jit/tjit_call_stubs.inc"
#include "src/common/jit/tjit_call_runtime.inc"
#include "src/common/jit/tjit_ctor_stubs.inc"
#include "src/common/jit/tjit_ops_iter_slow.inc"
#if defined(__x86_64__)
#include "src/common/jit/tjit_dfg_lbbv.inc"
#include "src/common/jit/tjit_inliner_sro.inc"
#include "src/common/jit/tjit_compiler_cold_tail.inc"
#include "src/common/jit/tjit_compiler_pass0.inc"
#include "src/common/jit/tjit_compiler_peepholes.inc"
#include "src/common/jit/tjit_compiler_op_core.inc"
#include "src/common/jit/tjit_compiler_op_ic_calls.inc"
#include "src/common/jit/tjit_compiler_tiered.inc"
#elif defined(__aarch64__)
#include "jit/tjit_aarch64_tier1.inc"
#endif
#include "src/common/jit/tjit_osr_bridge.inc"

#ifdef QJS_TJIT_UNDEF_X86_64
#undef __x86_64__
#undef QJS_TJIT_UNDEF_X86_64
#endif

#pragma pop_macro("free")
#pragma pop_macro("realloc")
#pragma pop_macro("calloc")
#pragma pop_macro("malloc")
#else
#ifdef QJS_TEST_CTOR_CACHE_PROBES
TJIT_EXPORT int qjs_tjit_debug_wx_arena_mode(void)
{
    return 0;
}
#endif

JS_EXTERN JSValue qjs_tjit_new_promise_capability_fast(JSContext *ctx, JSValue *resolving_funcs)
{
    return JS_NewPromiseCapability(ctx, resolving_funcs);
}
#endif /* QJS_TJIT_ARCH_OK */
