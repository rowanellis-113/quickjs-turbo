/* Runtime Darwin libunwind + unw_step register-restoration test for macOS ARM64 VM & CVM. */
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

static uintptr_t g_vm_lo;
static uintptr_t g_vm_hi;
static int g_probe_calls;

static void check_proc_info_at(const char *label, uintptr_t pc, uintptr_t expected_lo,
                               uintptr_t expected_min_hi)
{
    unw_context_t ctx;
    unw_cursor_t cur;
    unw_proc_info_t info;
    if (unw_getcontext(&ctx) != 0 || unw_init_local(&cur, &ctx) != 0) {
        fprintf(stderr, "libunwind init failed\n");
        exit(1);
    }
    if (unw_set_reg(&cur, UNW_REG_IP, (unw_word_t)pc) != 0) {
        fprintf(stderr, "unw_set_reg failed for %s at 0x%lx\n", label, (unsigned long)pc);
        exit(1);
    }
    if (unw_get_proc_info(&cur, &info) != 0) {
        fprintf(stderr, "unw_get_proc_info failed for %s at 0x%lx\n", label, (unsigned long)pc);
        exit(1);
    }
    if (pc < info.start_ip || pc >= info.end_ip || info.start_ip != expected_lo ||
        info.end_ip < expected_min_hi) {
        fprintf(
            stderr,
            "unwind span mismatch for %s: pc=0x%lx info=[0x%lx..0x%lx) expected=[0x%lx..0x%lx)\n",
            label, (unsigned long)pc, (unsigned long)info.start_ip, (unsigned long)info.end_ip,
            (unsigned long)expected_lo, (unsigned long)expected_min_hi);
        exit(1);
    }
}

static void check_cvm_frameless_step(const char *label, uintptr_t cvm_pc, uintptr_t cvm_lo,
                                     uintptr_t cvm_hi)
{
    unw_context_t ctx;
    unw_cursor_t cur;
    unw_proc_info_t info;
    unw_word_t fake_sp = 0x000000016fdff000ULL;
    unw_word_t fake_lr = (unw_word_t)(uintptr_t)&check_proc_info_at + 4;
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

    if (!saw_vm || !saw_tramp || vm_depth >= tramp_depth) {
        fprintf(stderr,
                "live unw_step chain incomplete: saw_vm=%d(depth=%d) saw_tramp=%d(depth=%d)\n",
                saw_vm, vm_depth, saw_tramp, tramp_depth);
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
    check_proc_info_at("vm_entry", g_vm_lo + 16, g_vm_lo, g_vm_hi);
    check_proc_info_at("vm_mid", g_vm_lo + (vm_size / 2) - ((vm_size / 2) % 4), g_vm_lo, g_vm_hi);
    check_proc_info_at("vm_tail", g_vm_hi - 4, g_vm_lo, g_vm_hi);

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
    printf(
        "MACOS_ARM64_UNWIND_OK cvm_size=%lu vm_size=%lu live_unw_step_probes=%d regs_verified=x19..x28\n",
        cvm_size, vm_size, g_probe_calls);
    return 0;
}
