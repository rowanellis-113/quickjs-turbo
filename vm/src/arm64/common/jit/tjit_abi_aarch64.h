/* QuickJS-Turbo Baseline JIT (TJIT) — Linux AArch64 (AAPCS64 LP64) Register & Frame ABI Contract.
 *
 * Designed to pair seamlessly with vm/src/common/jit/ (three-tier TJIT + DFG-Lite LBBV)
 * and vm/asm/arm64/linux/interpreter.S:
 *
 *  - Argument / Return GPRs (caller-saved):
 *      X0..X7   : C / JIT call arguments. Under AAPCS64 LP64, QuickJS 16-byte JSValue
 *                 ({ JSValueUnion u; int64_t tag; }) is a 16-byte composite passed and
 *                 returned directly in an even/odd register pair:
 *                   ret / arg0 -> (X0 = u.uint64, X1 = tag)
 *                   arg1       -> (X2 = u.uint64, X3 = tag)
 *                   arg2       -> (X4 = u.uint64, X5 = tag)
 *                   arg3       -> (X6 = u.uint64, X7 = tag)
 *      X8       : Indirect result location register (XR, caller-saved scratch for TJIT).
 *      X9..X15  : Caller-saved general expression / IC scratch registers.
 *      X16 (IP0): Emitter primary scratch (64-bit imm materialization, far BLR veneer).
 *      X17 (IP1): Emitter secondary scratch (large memory displacement / slot addressing).
 *      X18      : Platform register — STRICTLY RESERVED (never read or modified by TJIT).
 *
 *  - Callee-saved Pinned VM State GPRs (10 registers vs 5 on SysV-64 SysV):
 *      X19      : TJitState *st       (pinned execution state; mirrors interpreter.S x19)
 *      X20      : JSContext *ctx      (pinned JSContext *, zero-load helper arg0)
 *      X21      : JSValue *sp         (pinned operand stack pointer; mirrors interpreter.S x21)
 *      X22      : JSValue *var_buf    (pinned local variables base, 16B/slot direct LDP/STP)
 *      X23      : JSValue *arg_buf    (pinned arguments base, 16B/slot direct LDP/STP)
 *      X24      : JSValue *cpool      (pinned constant pool base)
 *      X25      : JSVarRef **var_refs (pinned closure var_ref array base)
 *      X26..X28 : Tier-2 DFG-Lite / LBBV pinned loop-carried unboxed Int32 / pointer slots
 *      X29 (FP) : Frame pointer (16-byte aligned frame chain)
 *      X30 (LR) : Link register
 *
 *  - SIMD / IEEE-754 Float64 Scalar Registers:
 *      D0..D7   : Caller-saved FP argument/return & expression scratch
 *      D8..D15  : Callee-saved lower 64-bit IEEE-754 accumulators (LBBV loop-carried Float64
 *                 surviving C helper calls without stack spills!)
 *      D16..D31 : Caller-saved Tier-2 zero-spill Float64 local slot cache (16 slots)
 *
 *  - Hardware SP Alignment Invariant:
 *      SP must remain 16-byte aligned (SP % 16 == 0) at every memory access and call site.
 *      Standard TJIT frame allocates 160 bytes (10 x 16B pairs):
 *        [SP +   0] : X29 (FP), X30 (LR)
 *        [SP +  16] : X19, X20
 *        [SP +  32] : X21, X22
 *        [SP +  48] : X23, X24
 *        [SP +  64] : X25, X26
 *        [SP +  80] : X27, X28
 *        [SP +  96] : D8,  D9
 *        [SP + 112] : D10, D11
 *        [SP + 128] : D12, D13
 *        [SP + 144] : D14, D15
 */
#ifndef QJS_TJIT_ABI_AARCH64_H
#define QJS_TJIT_ABI_AARCH64_H

#include <stdint.h>

/* General-purpose 64-bit / 32-bit register encodings (0..30, 31 = SP or XZR depending on instruction) */
enum {
    A64_X0 = 0,
    A64_X1 = 1,
    A64_X2 = 2,
    A64_X3 = 3,
    A64_X4 = 4,
    A64_X5 = 5,
    A64_X6 = 6,
    A64_X7 = 7,
    A64_X8 = 8,
    A64_X9 = 9,
    A64_X10 = 10,
    A64_X11 = 11,
    A64_X12 = 12,
    A64_X13 = 13,
    A64_X14 = 14,
    A64_X15 = 15,
    A64_X16 = 16,
    A64_X17 = 17,
    A64_X18 = 18,
    A64_X19 = 19,
    A64_X20 = 20,
    A64_X21 = 21,
    A64_X22 = 22,
    A64_X23 = 23,
    A64_X24 = 24,
    A64_X25 = 25,
    A64_X26 = 26,
    A64_X27 = 27,
    A64_X28 = 28,
    A64_X29 = 29,
    A64_X30 = 30,
    A64_FP = 29,
    A64_LR = 30,
    A64_SP = 31,
    A64_XZR = 31,
    A64_IP0 = 16,
    A64_IP1 = 17
};

/* Scalar 64-bit FP (Dn) register encodings */
enum {
    A64_D0 = 0,
    A64_D1 = 1,
    A64_D2 = 2,
    A64_D3 = 3,
    A64_D4 = 4,
    A64_D5 = 5,
    A64_D6 = 6,
    A64_D7 = 7,
    A64_D8 = 8,
    A64_D9 = 9,
    A64_D10 = 10,
    A64_D11 = 11,
    A64_D12 = 12,
    A64_D13 = 13,
    A64_D14 = 14,
    A64_D15 = 15,
    A64_D16 = 16,
    A64_D17 = 17,
    A64_D18 = 18,
    A64_D19 = 19,
    A64_D20 = 20,
    A64_D21 = 21,
    A64_D22 = 22,
    A64_D23 = 23,
    A64_D24 = 24,
    A64_D25 = 25,
    A64_D26 = 26,
    A64_D27 = 27,
    A64_D28 = 28,
    A64_D29 = 29,
    A64_D30 = 30,
    A64_D31 = 31
};

/* Pinned TJIT VM role aliases */
enum {
    A64_TJIT_ST = A64_X19,
    A64_TJIT_CTX = A64_X20,
    A64_TJIT_SP = A64_X21,
    A64_TJIT_VARS = A64_X22,
    A64_TJIT_LOC = A64_X22,
    A64_TJIT_ARGS = A64_X23,
    A64_TJIT_ARG = A64_X23,
    A64_TJIT_CPOOL = A64_X24,
    A64_TJIT_VREFS = A64_X25,
    A64_TJIT_BC = A64_X25,
    A64_TJIT_PIN0 = A64_X26,
    A64_TJIT_PIN1 = A64_X27,
    A64_TJIT_PIN2 = A64_X28
};

/* Standard 160-byte callee-save frame size (16B-aligned) */
/* QuickJS-Turbo JSMallocBlockHeader places int32 ref_count at (u.ptr - 4), gc_obj_type/mark at (u.ptr - 5) */
#define A64_QJS_REF_COUNT_OFF (-4)
#define A64_QJS_GC_FLAGS_OFF (-5)
#define A64_TJIT_BASE_FRAME_BYTES 160u
#define A64_TJIT_ALIGN16(n) (((uint32_t)(n) + 15u) & ~15u)

/* Bitmask of forbidden GPRs (X18 platform register, X29 FP, X30 LR, X31 SP/XZR) */
#define A64_TJIT_FORBIDDEN_GPR_MASK ((1u << A64_X18) | (1u << A64_FP) | (1u << A64_LR) | (1u << 31))

#if defined(__aarch64__) && !defined(_WIN32)
#define TJIT_HAS_FAST_THREAD_ID 1
static inline uintptr_t tjit_arch_fast_thread_id(void)
{
    uintptr_t tp;
#if defined(__APPLE__)
    __asm__("mrs %0, tpidrro_el0" : "=r"(tp));
    return tp & ~(uintptr_t)7u;
#else
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    return tp;
#endif
}
#endif

#endif /* QJS_TJIT_ABI_AARCH64_H */
