/* Runtime Darwin libunwind + immediate single-step unw_step register verification for ARM64 VM/CVM. */
#include <dlfcn.h>
#include <execinfo.h>
#include <libunwind.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

extern const char JS_FrameInterp[];
extern const char qjs_aarch64_vm_end[];
extern const char JS_CVMRunFastSegment[];

typedef int (*tramp_callee_t)(JSContext *ctx, const JSValue *fn);

extern int qjs_unwind_sentinel_trampoline(tramp_callee_t callee, JSContext *ctx, const JSValue *fn,
                                          const uint64_t sentinels[10],
                                          uint64_t observed_after[10]);
extern const char qjs_unwind_sentinel_trampoline_end[];

__asm__(".text\n"
        ".p2align 2\n"
        ".private_extern _qjs_unwind_sentinel_trampoline\n"
        "_qjs_unwind_sentinel_trampoline:\n"
        ".cfi_startproc\n"
        "    sub sp, sp, #112\n"
        ".cfi_def_cfa_offset 112\n"
        "    stp x29, x30, [sp, #0]\n"
        ".cfi_offset 29, -112\n"
        ".cfi_offset 30, -104\n"
        "    mov x29, sp\n"
        ".cfi_def_cfa_register 29\n"
        "    stp x19, x20, [sp, #16]\n"
        ".cfi_offset 19, -96\n"
        ".cfi_offset 20, -88\n"
        "    stp x21, x22, [sp, #32]\n"
        ".cfi_offset 21, -80\n"
        ".cfi_offset 22, -72\n"
        "    stp x23, x24, [sp, #48]\n"
        ".cfi_offset 23, -64\n"
        ".cfi_offset 24, -56\n"
        "    stp x25, x26, [sp, #64]\n"
        ".cfi_offset 25, -48\n"
        ".cfi_offset 26, -40\n"
        "    stp x27, x28, [sp, #80]\n"
        ".cfi_offset 27, -32\n"
        ".cfi_offset 28, -24\n"
        "    str x4, [sp, #96]\n"
        "    mov x9, x0\n"
        "    mov x0, x1\n"
        "    mov x1, x2\n"
        "    ldp x19, x20, [x3, #0]\n"
        "    ldp x21, x22, [x3, #16]\n"
        "    ldp x23, x24, [x3, #32]\n"
        "    ldp x25, x26, [x3, #48]\n"
        "    ldp x27, x28, [x3, #64]\n"
        "    blr x9\n"
        "    ldr x4, [sp, #96]\n"
        "    stp x19, x20, [x4, #0]\n"
        "    stp x21, x22, [x4, #16]\n"
        "    stp x23, x24, [x4, #32]\n"
        "    stp x25, x26, [x4, #48]\n"
        "    stp x27, x28, [x4, #64]\n"
        "    ldp x27, x28, [sp, #80]\n"
        "    ldp x25, x26, [sp, #64]\n"
        "    ldp x23, x24, [sp, #48]\n"
        "    ldp x21, x22, [sp, #32]\n"
        "    ldp x19, x20, [sp, #16]\n"
        "    ldp x29, x30, [sp, #0]\n"
        "    add sp, sp, #112\n"
        ".cfi_def_cfa sp, 0\n"
        "    ret\n"
        ".cfi_endproc\n"
        ".private_extern _qjs_unwind_sentinel_trampoline_end\n"
        ".alt_entry _qjs_unwind_sentinel_trampoline_end\n"
        "_qjs_unwind_sentinel_trampoline_end:\n");

static const uint64_t kCalleeSavedSentinels[10] = {
    0x19190123456789abULL, 0x2020fedcba987654ULL, 0x212113579bdf0246ULL, 0x22222468ace01357ULL,
    0x2323a5a55a5af00dULL, 0x2424deadbeefcafeULL, 0x2525010203040506ULL, 0x2626998877665544ULL,
    0x2727c0ffee123456ULL, 0x282876543210fedcULL,
};

enum {
    kArm64VmSaveBytes = 128,
};

static uintptr_t g_vm_lo;
static uintptr_t g_vm_hi;
static int g_probe_calls;

static void check_vm_direct_step(const char *label, uintptr_t vm_pc, uintptr_t vm_lo,
                                 uintptr_t vm_hi, size_t extra_sp_bytes)
{
    /* Build an aligned stack frame matching JS_FrameInterp's prologue save layout
     * ([cfa - 128 .. cfa - 40] = fp, lr, x19..x28) plus any active sub-sp delta,
     * and verify the FIRST unw_step out of JS_FrameInterp restores every caller
     * register (SP, IP/LR, FP, x19..x28) without any intermediate C frame. */
    _Alignas(16) uint64_t fake_stack[64];
    memset(fake_stack, 0x55, sizeof(fake_stack));
    size_t sp_words = extra_sp_bytes / sizeof(uint64_t);
    uint64_t fake_fp = 0x000000016fde1230ULL;
    uint64_t fake_lr = (uint64_t)(uintptr_t)&qjs_unwind_sentinel_trampoline + 16;
    fake_stack[sp_words + 0] = fake_fp;
    fake_stack[sp_words + 1] = fake_lr;
    for (int i = 0; i < 10; i++)
        fake_stack[sp_words + 2 + i] = kCalleeSavedSentinels[i];

    uintptr_t fake_sp = (uintptr_t)&fake_stack[0];
    uintptr_t expected_caller_sp = fake_sp + extra_sp_bytes + kArm64VmSaveBytes;

    unw_context_t ctx;
    unw_cursor_t cur;
    unw_proc_info_t info;
    if (unw_getcontext(&ctx) != 0 || unw_init_local(&cur, &ctx) != 0) {
        fprintf(stderr, "libunwind init failed for %s\n", label);
        exit(1);
    }
    if (unw_set_reg(&cur, UNW_REG_IP, (unw_word_t)vm_pc) != 0 ||
        unw_set_reg(&cur, UNW_REG_SP, (unw_word_t)fake_sp) != 0 ||
        unw_set_reg(&cur, UNW_ARM64_FP, (unw_word_t)(uintptr_t)&fake_stack[sp_words]) != 0) {
        fprintf(stderr, "unw_set_reg failed for %s\n", label);
        exit(1);
    }
    /* Poison current-frame x19..x28 so recovery must come from the VM FDE save slots. */
    for (int i = 0; i < 10; i++) {
        if (unw_set_reg(&cur, UNW_ARM64_X19 + i, 0xbad0000000000000ULL | (uint64_t)i) != 0) {
            fprintf(stderr, "unw_set_reg poison x%d failed for %s\n", 19 + i, label);
            exit(1);
        }
    }
    if (unw_get_proc_info(&cur, &info) != 0 || vm_pc < info.start_ip || vm_pc >= info.end_ip ||
        info.start_ip != vm_lo || info.end_ip < vm_hi) {
        fprintf(stderr, "VM proc info mismatch for %s: [0x%lx..0x%lx) vs [0x%lx..0x%lx)\n", label,
                (unsigned long)info.start_ip, (unsigned long)info.end_ip, (unsigned long)vm_lo,
                (unsigned long)vm_hi);
        exit(1);
    }
    int rc = unw_step(&cur);
    if (rc <= 0) {
        fprintf(stderr, "direct unw_step failed from %s at 0x%lx (rc=%d)\n", label,
                (unsigned long)vm_pc, rc);
        exit(1);
    }
    unw_word_t next_ip = 0, next_sp = 0, next_fp = 0;
    if (unw_get_reg(&cur, UNW_REG_IP, &next_ip) != 0 ||
        unw_get_reg(&cur, UNW_REG_SP, &next_sp) != 0 ||
        unw_get_reg(&cur, UNW_ARM64_FP, &next_fp) != 0) {
        fprintf(stderr, "unw_get_reg(IP/SP/FP) failed after direct step %s\n", label);
        exit(1);
    }
    if (next_sp != expected_caller_sp || next_ip != fake_lr || next_fp != fake_fp) {
        fprintf(stderr,
                "direct VM step caller frame mismatch for %s: sp=0x%lx (exp 0x%lx) ip=0x%lx (exp "
                "0x%lx) fp=0x%lx (exp 0x%lx)\n",
                label, (unsigned long)next_sp, (unsigned long)expected_caller_sp,
                (unsigned long)next_ip, (unsigned long)fake_lr, (unsigned long)next_fp,
                (unsigned long)fake_fp);
        exit(1);
    }
    for (int i = 0; i < 10; i++) {
        unw_word_t reg_val = 0;
        if (unw_get_reg(&cur, UNW_ARM64_X19 + i, &reg_val) != 0 ||
            reg_val != kCalleeSavedSentinels[i]) {
            fprintf(stderr, "direct VM step x%d mismatch for %s: got 0x%016lx expected 0x%016lx\n",
                    19 + i, label, (unsigned long)reg_val, (unsigned long)kCalleeSavedSentinels[i]);
            exit(1);
        }
    }
}

static void check_cvm_frameless_step(const char *label, uintptr_t cvm_pc, uintptr_t cvm_lo,
                                     uintptr_t cvm_hi)
{
    unw_context_t ctx;
    unw_cursor_t cur;
    unw_proc_info_t info;
    unw_word_t fake_sp = 0x000000016fdff000ULL;
    unw_word_t fake_lr = (unw_word_t)(uintptr_t)&qjs_unwind_sentinel_trampoline + 16;
    if (unw_getcontext(&ctx) != 0 || unw_init_local(&cur, &ctx) != 0) {
        fprintf(stderr, "libunwind init failed for %s\n", label);
        exit(1);
    }
    if (unw_set_reg(&cur, UNW_REG_IP, (unw_word_t)cvm_pc) != 0 ||
        unw_set_reg(&cur, UNW_REG_SP, fake_sp) != 0 ||
        unw_set_reg(&cur, UNW_ARM64_LR, fake_lr) != 0) {
        fprintf(stderr, "unw_set_reg failed for %s\n", label);
        exit(1);
    }
    for (int i = 0; i < 10; i++) {
        if (unw_set_reg(&cur, UNW_ARM64_X19 + i, kCalleeSavedSentinels[i]) != 0) {
            fprintf(stderr, "unw_set_reg x%d failed for %s\n", 19 + i, label);
            exit(1);
        }
    }
    if (unw_get_proc_info(&cur, &info) != 0 || info.start_ip > cvm_lo || info.end_ip < cvm_hi) {
        fprintf(stderr, "CVM proc info mismatch for %s: [0x%lx..0x%lx) vs [0x%lx..0x%lx)\n", label,
                (unsigned long)info.start_ip, (unsigned long)info.end_ip, (unsigned long)cvm_lo,
                (unsigned long)cvm_hi);
        exit(1);
    }
    int rc = unw_step(&cur);
    if (rc <= 0) {
        fprintf(stderr, "unw_step failed from %s (rc=%d)\n", label, rc);
        exit(1);
    }
    unw_word_t next_ip = 0, next_sp = 0;
    if (unw_get_reg(&cur, UNW_REG_IP, &next_ip) != 0 ||
        unw_get_reg(&cur, UNW_REG_SP, &next_sp) != 0) {
        fprintf(stderr, "unw_get_reg failed after stepping %s\n", label);
        exit(1);
    }
    if (next_ip != fake_lr || next_sp != fake_sp) {
        fprintf(stderr,
                "CVM step caller mismatch for %s: ip=0x%lx (exp 0x%lx) sp=0x%lx (exp 0x%lx)\n",
                label, (unsigned long)next_ip, (unsigned long)fake_lr, (unsigned long)next_sp,
                (unsigned long)fake_sp);
        exit(1);
    }
    for (int i = 0; i < 10; i++) {
        unw_word_t reg_val = 0;
        if (unw_get_reg(&cur, UNW_ARM64_X19 + i, &reg_val) != 0 ||
            reg_val != kCalleeSavedSentinels[i]) {
            fprintf(stderr, "CVM step x%d mismatch for %s: got 0x%lx expected 0x%lx\n", 19 + i,
                    label, (unsigned long)reg_val, (unsigned long)kCalleeSavedSentinels[i]);
            exit(1);
        }
    }
}

static __attribute__((noinline)) JSValue js_unwind_probe(JSContext *ctx, JSValueConst this_val,
                                                         int argc, JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    unw_context_t uc;
    unw_cursor_t cur;
    if (unw_getcontext(&uc) != 0 || unw_init_local(&cur, &uc) != 0) {
        fprintf(stderr, "live unw_init_local failed\n");
        exit(1);
    }

    uintptr_t tramp_lo = (uintptr_t)&qjs_unwind_sentinel_trampoline;
    uintptr_t tramp_hi = (uintptr_t)&qjs_unwind_sentinel_trampoline_end;
    int saw_vm = 0;
    int saw_tramp = 0;
    int verified_vm_immediate_caller = 0;
    int vm_depth = -1;
    int tramp_depth = -1;
    int depth = 0;

    while (depth < 64) {
        int rc = unw_step(&cur);
        if (rc < 0) {
            fprintf(stderr, "live unw_step returned error %d at depth %d\n", rc, depth);
            exit(1);
        }
        if (rc == 0)
            break;
        depth++;

        unw_word_t ip = 0;
        if (unw_get_reg(&cur, UNW_REG_IP, &ip) != 0) {
            fprintf(stderr, "live unw_get_reg(IP) failed at depth %d\n", depth);
            exit(1);
        }
        if (ip >= g_vm_lo && ip < g_vm_hi) {
            unw_proc_info_t info;
            if (unw_get_proc_info(&cur, &info) != 0) {
                fprintf(stderr, "live unw_get_proc_info failed in JS_FrameInterp at 0x%lx\n",
                        (unsigned long)ip);
                exit(1);
            }
            if (info.start_ip != g_vm_lo || info.end_ip < g_vm_hi) {
                fprintf(stderr,
                        "live JS_FrameInterp FDE mismatch: [0x%lx..0x%lx) vs [0x%lx..0x%lx)\n",
                        (unsigned long)info.start_ip, (unsigned long)info.end_ip,
                        (unsigned long)g_vm_lo, (unsigned long)g_vm_hi);
                exit(1);
            }
            saw_vm = 1;
            if (vm_depth < 0)
                vm_depth = depth;

            /* Read JS_FrameInterp's own prologue-saved caller frame at x29 before stepping out,
             * then verify the VERY FIRST unw_step out of JS_FrameInterp restores exact caller
             * SP, IP (LR), FP, and x19..x28 before any outer C frame can mask a mismatch. */
            unw_word_t vm_fp = 0;
            if (unw_get_reg(&cur, UNW_ARM64_FP, &vm_fp) != 0 || vm_fp == 0 || (vm_fp & 15) != 0) {
                fprintf(stderr, "invalid JS_FrameInterp FP=0x%lx\n", (unsigned long)vm_fp);
                exit(1);
            }
            uint64_t saved_slots[12];
            memcpy(saved_slots, (const void *)(uintptr_t)vm_fp, sizeof(saved_slots));
            uintptr_t expected_caller_sp = (uintptr_t)vm_fp + kArm64VmSaveBytes;

            unw_cursor_t vm_step_cur = cur;
            int step_rc = unw_step(&vm_step_cur);
            if (step_rc <= 0) {
                fprintf(stderr, "immediate unw_step out of JS_FrameInterp failed (rc=%d)\n",
                        step_rc);
                exit(1);
            }
            unw_word_t caller_sp = 0, caller_ip = 0, caller_fp = 0;
            if (unw_get_reg(&vm_step_cur, UNW_REG_SP, &caller_sp) != 0 ||
                unw_get_reg(&vm_step_cur, UNW_REG_IP, &caller_ip) != 0 ||
                unw_get_reg(&vm_step_cur, UNW_ARM64_FP, &caller_fp) != 0) {
                fprintf(stderr, "failed reading immediate caller SP/IP/FP after JS_FrameInterp\n");
                exit(1);
            }
            if (caller_sp != expected_caller_sp || caller_fp != saved_slots[0] ||
                caller_ip != saved_slots[1]) {
                fprintf(stderr,
                        "immediate JS_FrameInterp caller mismatch: sp=0x%lx (exp 0x%lx) "
                        "fp=0x%lx (exp 0x%lx) ip=0x%lx (exp 0x%lx)\n",
                        (unsigned long)caller_sp, (unsigned long)expected_caller_sp,
                        (unsigned long)caller_fp, (unsigned long)saved_slots[0],
                        (unsigned long)caller_ip, (unsigned long)saved_slots[1]);
                exit(1);
            }
            for (int i = 0; i < 10; i++) {
                unw_word_t reg_val = 0;
                if (unw_get_reg(&vm_step_cur, UNW_ARM64_X19 + i, &reg_val) != 0 ||
                    reg_val != saved_slots[2 + i]) {
                    fprintf(stderr,
                            "immediate JS_FrameInterp caller x%d mismatch: got 0x%016lx "
                            "expected 0x%016lx\n",
                            19 + i, (unsigned long)reg_val, (unsigned long)saved_slots[2 + i]);
                    exit(1);
                }
            }
            verified_vm_immediate_caller = 1;
        }
        if (ip >= tramp_lo && ip < tramp_hi) {
            for (int i = 0; i < 10; i++) {
                unw_word_t reg_val = 0;
                if (unw_get_reg(&cur, UNW_ARM64_X19 + i, &reg_val) != 0) {
                    fprintf(stderr, "live unw_get_reg(x%d) failed at trampoline\n", 19 + i);
                    exit(1);
                }
                if (reg_val != kCalleeSavedSentinels[i]) {
                    fprintf(stderr,
                            "live unw_step caller register x%d mismatch: got 0x%016lx expected "
                            "0x%016lx\n",
                            19 + i, (unsigned long)reg_val,
                            (unsigned long)kCalleeSavedSentinels[i]);
                    exit(1);
                }
            }
            saw_tramp = 1;
            tramp_depth = depth;
            break;
        }
    }

    if (!saw_vm || !verified_vm_immediate_caller || !saw_tramp || vm_depth >= tramp_depth) {
        fprintf(
            stderr,
            "live unw_step chain incomplete: saw_vm=%d(depth=%d) imm=%d saw_tramp=%d(depth=%d)\n",
            saw_vm, vm_depth, verified_vm_immediate_caller, saw_tramp, tramp_depth);
        exit(1);
    }
    g_probe_calls++;
    return JS_NewInt32(ctx, 42);
}

static __attribute__((noinline)) int invoke_js_fn(JSContext *ctx, const JSValue *fn)
{
    JSValue res = JS_Call(ctx, *fn, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(res))
        return -1;
    int32_t out = 0;
    int rc = JS_ToInt32(ctx, &out, res);
    JS_FreeValue(ctx, res);
    return rc == 0 ? (int)out : -2;
}

#ifdef QJS_BASELINE_JIT
typedef struct TJitBtStats {
    int calls;
    int bt_ok;
    int unw_hit_jit;
    int fp_reached_host;
    int max_bt_depth;
} TJitBtStats;

static TJitBtStats g_tjit_bt_stats;

static __attribute__((noinline)) JSValue js_probe_darwin_backtrace(JSContext *ctx,
                                                                   JSValueConst this_val, int argc,
                                                                   JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    void *frames[64];
    int n = backtrace(frames, 64);
    g_tjit_bt_stats.calls++;
    if (n > g_tjit_bt_stats.max_bt_depth)
        g_tjit_bt_stats.max_bt_depth = n;
    if (n >= 3) {
        Dl_info top_info;
        if (dladdr(frames[0], &top_info) != 0 && top_info.dli_fname != NULL)
            g_tjit_bt_stats.bt_ok++;
    }

    /* Walk through Mach-O C frames via Darwin libunwind until reaching a live AArch64 TJIT PC
     * (no static Mach-O image -> dladdr == 0), then verify TJIT's x29/x30 FP chain reaches back
     * into the host Mach-O binary. */
    unw_context_t uctx;
    unw_cursor_t cur;
    if (unw_getcontext(&uctx) == 0 && unw_init_local(&cur, &uctx) == 0) {
        for (int step = 0; step < 16; step++) {
            int rc = unw_step(&cur);
            unw_word_t nip = 0, nsp = 0, nfp = 0;
            if (unw_get_reg(&cur, UNW_REG_IP, &nip) != 0 ||
                unw_get_reg(&cur, UNW_REG_SP, &nsp) != 0 ||
                unw_get_reg(&cur, UNW_ARM64_FP, &nfp) != 0)
                break;
            Dl_info info;
            int known =
                nip != 0 && dladdr((void *)(uintptr_t)nip, &info) != 0 && info.dli_fname != NULL;
            if (nip != 0 && !known) {
                g_tjit_bt_stats.unw_hit_jit++;
                if (nfp != 0 && nfp >= nsp && (nfp - nsp) < (1u << 20) && (nfp & 15u) == 0) {
                    void **fp = (void **)(uintptr_t)nfp;
                    for (int depth = 0; depth < 32 && fp != NULL; depth++) {
                        void *ret = fp[1];
                        void **next = (void **)fp[0];
                        Dl_info fi;
                        if (ret != NULL && dladdr(ret, &fi) != 0 && fi.dli_fname != NULL) {
                            g_tjit_bt_stats.fp_reached_host++;
                            break;
                        }
                        if (next == NULL || next <= fp ||
                            ((uintptr_t)next - (uintptr_t)fp) > (1u << 20) ||
                            (((uintptr_t)next) & 15u) != 0)
                            break;
                        fp = next;
                    }
                }
                break;
            }
            if (rc <= 0)
                break;
        }
    }
    return JS_NewInt32(ctx, n);
}

static __attribute__((noinline)) void check_tjit_darwin_backtrace(void)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    const char *prev_thr = getenv("QJS_BASELINE_JIT_THRESHOLD");
    char saved_jit[32] = {0};
    char saved_thr[32] = {0};
    int had_jit = (prev_jit != NULL);
    int had_thr = (prev_thr != NULL);
    if (had_jit)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (had_thr)
        snprintf(saved_thr, sizeof(saved_thr), "%s", prev_thr);

    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (had_jit)
        setenv("QJS_BASELINE_JIT", saved_jit, 1);
    else
        unsetenv("QJS_BASELINE_JIT");
    if (had_thr)
        setenv("QJS_BASELINE_JIT_THRESHOLD", saved_thr, 1);
    else
        unsetenv("QJS_BASELINE_JIT_THRESHOLD");

    if (!rt) {
        fprintf(stderr, "TJIT backtrace test: JS_NewRuntime failed\n");
        exit(1);
    }
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        fprintf(stderr, "TJIT backtrace test: JS_NewContext failed\n");
        JS_FreeRuntime(rt);
        exit(1);
    }
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "probeBacktrace",
                      JS_NewCFunction(ctx, js_probe_darwin_backtrace, "probeBacktrace", 0));
    JS_FreeValue(ctx, global);

    memset(&g_tjit_bt_stats, 0, sizeof(g_tjit_bt_stats));
    static const char js_src[] =
        "function inlHelper(x) { return (x + 1) | 0; }\n"
        "function leafProbe(k) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < 4; i++) s += probeBacktrace() + inlHelper(k & 3);\n"
        "  return s;\n"
        "}\n"
        "function outerProbe(n) {\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < n; i++) acc += leafProbe(i);\n"
        "  return acc;\n"
        "}\n"
        "function recProbe(n) {\n"
        "  return n <= 0 ? probeBacktrace() : (recProbe(n - 1) + 1) | 0;\n"
        "}\n"
        "let total = outerProbe(40);\n"
        "for (let r = 0; r < 24; r++) total += recProbe(12);\n"
        "total;\n";
    JSValue rv = JS_Eval(ctx, js_src, strlen(js_src), "<tjit_bt>", JS_EVAL_TYPE_GLOBAL);
    int32_t out = 0;
    if (JS_IsException(rv) || JS_ToInt32(ctx, &out, rv) != 0 || out <= 0) {
        fprintf(stderr, "TJIT backtrace test: JS_Eval failed (out=%d)\n", out);
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        exit(1);
    }
    JS_FreeValue(ctx, rv);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    if (g_tjit_bt_stats.calls != 184 || g_tjit_bt_stats.bt_ok != 184 ||
        g_tjit_bt_stats.unw_hit_jit != 184 || g_tjit_bt_stats.fp_reached_host != 184 ||
        g_tjit_bt_stats.max_bt_depth < 3) {
        fprintf(stderr,
                "TJIT Darwin backtrace/unwind failed: calls=%d bt_ok=%d unw_hit_jit=%d "
                "fp_reached_host=%d max_bt_depth=%d\n",
                g_tjit_bt_stats.calls, g_tjit_bt_stats.bt_ok, g_tjit_bt_stats.unw_hit_jit,
                g_tjit_bt_stats.fp_reached_host, g_tjit_bt_stats.max_bt_depth);
        exit(1);
    }
    printf("MACOS_ARM64_TJIT_BACKTRACE_OK calls=%d bt_ok=%d unw_hit_jit=%d fp_reached_host=%d "
           "max_bt_depth=%d\n",
           g_tjit_bt_stats.calls, g_tjit_bt_stats.bt_ok, g_tjit_bt_stats.unw_hit_jit,
           g_tjit_bt_stats.fp_reached_host, g_tjit_bt_stats.max_bt_depth);
}
#endif

int main(void)
{
    const struct mach_header_64 *hdr = (const struct mach_header_64 *)_dyld_get_image_header(0);
    unsigned long cvm_size = 0;
    const uint8_t *cvm_data = getsectiondata(hdr, "__TEXT", "__qjs_cvm", &cvm_size);
    if (!cvm_data || cvm_size < 64) {
        fprintf(stderr, "Missing or empty __TEXT,__qjs_cvm section\n");
        return 1;
    }
    uintptr_t cvm_lo = (uintptr_t)cvm_data;
    uintptr_t cvm_hi = cvm_lo + cvm_size;
    if (cvm_lo != (uintptr_t)JS_CVMRunFastSegment) {
        fprintf(stderr, "__TEXT,__qjs_cvm start mismatch\n");
        return 1;
    }
    check_cvm_frameless_step("cvm_start", cvm_lo + 4, cvm_lo, cvm_hi);
    check_cvm_frameless_step("cvm_mid", cvm_lo + (cvm_size / 2) - ((cvm_size / 2) % 4), cvm_lo,
                             cvm_hi);
    check_cvm_frameless_step("cvm_end", cvm_hi - 4, cvm_lo, cvm_hi);

    unsigned long vm_size = 0;
    const uint8_t *vm_data = getsectiondata(hdr, "__TEXT", "__qjs_vm", &vm_size);
    if (!vm_data || vm_size < 256) {
        fprintf(stderr, "Missing or empty __TEXT,__qjs_vm section\n");
        return 1;
    }
    g_vm_lo = (uintptr_t)JS_FrameInterp;
    g_vm_hi = (uintptr_t)qjs_aarch64_vm_end;
    if (g_vm_lo != (uintptr_t)vm_data || g_vm_hi != (uintptr_t)vm_data + vm_size) {
        fprintf(stderr, "__TEXT,__qjs_vm bounds [0x%lx..0x%lx) != [0x%lx..0x%lx)\n",
                (unsigned long)vm_data, (unsigned long)(vm_data + vm_size), (unsigned long)g_vm_lo,
                (unsigned long)g_vm_hi);
        return 1;
    }
    /* Direct single-step unw_step out of JS_FrameInterp with 12 distinct sentinels.
     * Pass g_vm_lo + 32 because libunwind queries pc - 1 for return-address frames. */
    check_vm_direct_step("vm_post_prologue", g_vm_lo + 32, g_vm_lo, g_vm_hi, 0);
    check_vm_direct_step("vm_body_mid", g_vm_lo + (vm_size / 2) - ((vm_size / 2) % 4), g_vm_lo,
                         g_vm_hi, 0);
    check_vm_direct_step("vm_tail", g_vm_hi - 4, g_vm_lo, g_vm_hi, 0);

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "unwindProbe",
                      JS_NewCFunction(ctx, js_unwind_probe, "unwindProbe", 0));
    JS_FreeValue(ctx, global);

    const char *src_fn =
        "(function outer(){ function inner(k){ let a=k+1, b=a*3; return unwindProbe() + b; } "
        "let acc=0; for(let i=0;i<3;i++) acc += inner(i); return acc; })";
    JSValue fn = JS_Eval(ctx, src_fn, strlen(src_fn), "<unwind-live>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(fn)) {
        fprintf(stderr, "Failed to compile unwind test JS function\n");
        return 1;
    }
    uint64_t observed_after[10] = {0};
    int js_res = qjs_unwind_sentinel_trampoline(invoke_js_fn, ctx, &fn, kCalleeSavedSentinels,
                                                observed_after);
    JS_FreeValue(ctx, fn);
    if (js_res != 144 || g_probe_calls != 3) {
        fprintf(stderr, "Unexpected live unwind result=%d probe_calls=%d\n", js_res, g_probe_calls);
        return 1;
    }
    for (int i = 0; i < 10; i++) {
        if (observed_after[i] != kCalleeSavedSentinels[i]) {
            fprintf(stderr, "Runtime callee-saved x%d clobbered: got 0x%016lx expected 0x%016lx\n",
                    19 + i, (unsigned long)observed_after[i],
                    (unsigned long)kCalleeSavedSentinels[i]);
            return 1;
        }
    }

    const char *src_async =
        "async function f(n){let s=0;for(let i=0;i<n;i++)s+=i;return s;} f(100);";
    JSValue v = JS_Eval(ctx, src_async, strlen(src_async), "<unwind>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        fprintf(stderr, "Async unwind test threw\n");
        return 1;
    }
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
#ifdef QJS_BASELINE_JIT
    check_tjit_darwin_backtrace();
#endif
    printf("MACOS_ARM64_UNWIND_OK cvm_size=%lu vm_size=%lu live_unw_step_probes=%d "
           "immediate_caller_verified=1 regs_verified=x19..x28\n",
           cvm_size, vm_size, g_probe_calls);
    return 0;
}
