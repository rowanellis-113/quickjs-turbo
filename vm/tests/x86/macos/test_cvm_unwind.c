/* Verify Darwin libunwind actually recovers caller IP/SP and saved registers
 * from interior PCs spanning the independent Mach-O __TEXT,__qjs_cvm bounds
 * of JS_CVMRunFastSegment (CFA = RSP + 72). */
#include <dlfcn.h>
#include <execinfo.h>
#include <libunwind.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef QJS_BASELINE_JIT
#include "quickjs.h"
#endif

extern void JS_CVMRunFastSegment(void *state) __attribute__((visibility("hidden")));

/* Exact prologue (8 pushes, 12B) and epilogue (8 pops + ret, 13B) bytes. */
static const uint8_t CVM_ENDBR64[] = {0xf3, 0x0f, 0x1e, 0xfa};
static const uint8_t CVM_PROLOGUE_BYTES[12] = {
    0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
};
static const uint8_t CVM_EPILOGUE_BYTES[13] = {
    0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5f, 0x5e, 0x5d, 0x5b, 0xc3,
};

static __attribute__((noinline)) void cvm_unwind_dummy_caller(void)
{
    __asm__ volatile("" ::: "memory");
}

static void check_body_pc(unw_word_t body_pc, unw_word_t expected_start, unw_word_t expected_end,
                          unw_word_t caller_rip)
{
    /* Layout after JS_CVMRunFastSegment prologue (8 pushes above return addr):
     *   [rsp +  0] = r15  (CFA - 72)
     *   [rsp +  8] = r14  (CFA - 64)
     *   [rsp + 16] = r13  (CFA - 56)
     *   [rsp + 24] = r12  (CFA - 48)
     *   [rsp + 32] = rdi  (CFA - 40)
     *   [rsp + 40] = rsi  (CFA - 32)
     *   [rsp + 48] = rbp  (CFA - 24)
     *   [rsp + 56] = rbx  (CFA - 16)
     *   [rsp + 64] = rip  (CFA -  8)
     *   [rsp + 72] = caller rsp (CFA)
     */
    uint64_t frame[10];
    const uint64_t s_r15 = UINT64_C(0x1111222233334415);
    const uint64_t s_r14 = UINT64_C(0x1111222233334414);
    const uint64_t s_r13 = UINT64_C(0x1111222233334413);
    const uint64_t s_r12 = UINT64_C(0x1111222233334412);
    const uint64_t s_rdi = UINT64_C(0x1111222233334407);
    const uint64_t s_rsi = UINT64_C(0x1111222233334406);
    const uint64_t s_rbp = UINT64_C(0x1111222233334405);
    const uint64_t s_rbx = UINT64_C(0x1111222233334403);
    const uint64_t poison = UINT64_C(0xdeadbeefcafebabe);

    frame[0] = s_r15;
    frame[1] = s_r14;
    frame[2] = s_r13;
    frame[3] = s_r12;
    frame[4] = s_rdi;
    frame[5] = s_rsi;
    frame[6] = s_rbp;
    frame[7] = s_rbx;
    frame[8] = (uint64_t)caller_rip;
    frame[9] = 0;

    unw_context_t ctx;
    unw_cursor_t cur;
    unw_proc_info_t pi;
    unw_word_t reg = 0;

    if (unw_getcontext(&ctx) != 0 || unw_init_local(&cur, &ctx) != 0) {
        fprintf(stderr, "libunwind init failed\n");
        exit(1);
    }
    if (unw_set_reg(&cur, UNW_REG_IP, body_pc) != 0 ||
        unw_set_reg(&cur, UNW_REG_SP, (unw_word_t)(uintptr_t)&frame[0]) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_RBX, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_RBP, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_RSI, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_RDI, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_R12, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_R13, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_R14, poison) != 0 ||
        unw_set_reg(&cur, UNW_X86_64_R15, poison) != 0) {
        fprintf(stderr, "libunwind set_reg failed\n");
        exit(1);
    }
    if (unw_get_proc_info(&cur, &pi) != 0) {
        fprintf(stderr, "unw_get_proc_info failed at pc=0x%llx\n", (unsigned long long)body_pc);
        exit(1);
    }
    if (pi.start_ip != expected_start || pi.end_ip != expected_end || body_pc < pi.start_ip ||
        body_pc >= pi.end_ip) {
        fprintf(stderr,
                "unexpected proc span [0x%llx..0x%llx), expected [0x%llx..0x%llx) pc=0x%llx\n",
                (unsigned long long)pi.start_ip, (unsigned long long)pi.end_ip,
                (unsigned long long)expected_start, (unsigned long long)expected_end,
                (unsigned long long)body_pc);
        exit(1);
    }
    int step_rc = unw_step(&cur);
    if (step_rc <= 0) {
        fprintf(stderr, "unw_step failed (%d) at pc=0x%llx\n", step_rc,
                (unsigned long long)body_pc);
        exit(1);
    }

    struct {
        int regnum;
        const char *name;
        uint64_t expected;
    } checks[] = {
        {UNW_REG_IP, "RIP", (uint64_t)caller_rip},
        {UNW_REG_SP, "RSP", (uint64_t)(uintptr_t)&frame[9]},
        {UNW_X86_64_RBX, "RBX", s_rbx},
        {UNW_X86_64_RBP, "RBP", s_rbp},
        {UNW_X86_64_RSI, "RSI", s_rsi},
        {UNW_X86_64_RDI, "RDI", s_rdi},
        {UNW_X86_64_R12, "R12", s_r12},
        {UNW_X86_64_R13, "R13", s_r13},
        {UNW_X86_64_R14, "R14", s_r14},
        {UNW_X86_64_R15, "R15", s_r15},
    };
    for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        if (unw_get_reg(&cur, checks[i].regnum, &reg) != 0 || (uint64_t)reg != checks[i].expected) {
            fprintf(stderr, "unwind mismatch for %s at pc=0x%llx: got 0x%llx, expected 0x%llx\n",
                    checks[i].name, (unsigned long long)body_pc, (unsigned long long)reg,
                    (unsigned long long)checks[i].expected);
            exit(1);
        }
    }
}

#ifdef QJS_BASELINE_JIT
typedef struct TJitBtStats {
    int calls;
    int bt_ok;
    int unw_hit_jit;
    int rbp_reached_host;
    int max_bt_depth;
    int max_rbp_chain_depth;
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

    /* Walk through Mach-O C frames via Darwin libunwind until reaching the live TJIT frame PC
     * (no static Mach-O image -> dladdr == 0), then verify TJIT's recovered RBP frame pointer
     * chains cleanly back into the host Mach-O binary (e.g. tjit_direct_call_js_nt /
     * tjit_linux_try_call_direct / JS_CallInternal). */
    unw_context_t uctx;
    unw_cursor_t cur;
    if (unw_getcontext(&uctx) == 0 && unw_init_local(&cur, &uctx) == 0) {
        for (int step = 0; step < 12; step++) {
            int rc = unw_step(&cur);
            unw_word_t nip = 0, nsp = 0, nrbp = 0;
            if (unw_get_reg(&cur, UNW_REG_IP, &nip) != 0 ||
                unw_get_reg(&cur, UNW_REG_SP, &nsp) != 0 ||
                unw_get_reg(&cur, UNW_X86_64_RBP, &nrbp) != 0)
                break;
            Dl_info info;
            int known =
                nip != 0 && dladdr((void *)(uintptr_t)nip, &info) != 0 && info.dli_fname != NULL;
            if (nip != 0 && !known) {
                g_tjit_bt_stats.unw_hit_jit++;
                if (nrbp != 0 && nrbp >= nsp && (nrbp - nsp) < (1u << 20) && (nrbp & 7u) == 0) {
                    void **fp = (void **)(uintptr_t)nrbp;
                    for (int depth = 0; depth < 32 && fp != NULL; depth++) {
                        void *ret = fp[1];
                        void **next = (void **)fp[0];
                        Dl_info fi;
                        if (ret != NULL && dladdr(ret, &fi) != 0 && fi.dli_fname != NULL) {
                            int chain_len = depth + 1;
                            if (chain_len > g_tjit_bt_stats.max_rbp_chain_depth)
                                g_tjit_bt_stats.max_rbp_chain_depth = chain_len;
                            g_tjit_bt_stats.rbp_reached_host++;
                            break;
                        }
                        if (next == NULL || next <= fp ||
                            ((uintptr_t)next - (uintptr_t)fp) > (1u << 20) ||
                            (((uintptr_t)next) & 7u) != 0)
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
        g_tjit_bt_stats.unw_hit_jit != 184 || g_tjit_bt_stats.rbp_reached_host != 184 ||
        g_tjit_bt_stats.max_bt_depth < 3 || g_tjit_bt_stats.max_rbp_chain_depth < 13) {
        fprintf(stderr,
                "TJIT Darwin backtrace/unwind failed: calls=%d bt_ok=%d unw_hit_jit=%d "
                "rbp_reached_host=%d max_bt_depth=%d max_rbp_chain_depth=%d\n",
                g_tjit_bt_stats.calls, g_tjit_bt_stats.bt_ok, g_tjit_bt_stats.unw_hit_jit,
                g_tjit_bt_stats.rbp_reached_host, g_tjit_bt_stats.max_bt_depth,
                g_tjit_bt_stats.max_rbp_chain_depth);
        exit(1);
    }
    printf("MACOS_TJIT_BACKTRACE_OK calls=%d bt_ok=%d unw_hit_jit=%d rbp_reached_host=%d "
           "max_bt_depth=%d max_rbp_chain_depth=%d\n",
           g_tjit_bt_stats.calls, g_tjit_bt_stats.bt_ok, g_tjit_bt_stats.unw_hit_jit,
           g_tjit_bt_stats.rbp_reached_host, g_tjit_bt_stats.max_bt_depth,
           g_tjit_bt_stats.max_rbp_chain_depth);
}
#endif

int main(void)
{
    unw_context_t ctx;
    unw_cursor_t cur;
    unw_proc_info_t pi;
    unsigned long sec_size = 0;
    const uint8_t *sec_data = getsectiondata(&_mh_execute_header, "__TEXT", "__qjs_cvm", &sec_size);
    unw_word_t start_ip = (unw_word_t)(uintptr_t)&JS_CVMRunFastSegment;
    unw_word_t caller_rip = (unw_word_t)(uintptr_t)&cvm_unwind_dummy_caller;

    cvm_unwind_dummy_caller();
    if (!sec_data || sec_size < 128) {
        fprintf(stderr, "missing or invalid __TEXT,__qjs_cvm section (size=%lu)\n", sec_size);
        return 1;
    }
    unw_word_t sec_start = (unw_word_t)(uintptr_t)sec_data;
    unw_word_t sec_end = sec_start + (unw_word_t)sec_size;
    if (start_ip != sec_start) {
        fprintf(stderr, "JS_CVMRunFastSegment (0x%llx) != __TEXT,__qjs_cvm start (0x%llx)\n",
                (unsigned long long)start_ip, (unsigned long long)sec_start);
        return 1;
    }
    if (unw_getcontext(&ctx) != 0 || unw_init_local(&cur, &ctx) != 0 ||
        unw_set_reg(&cur, UNW_REG_IP, sec_start + 0x40) != 0 || unw_get_proc_info(&cur, &pi) != 0) {
        fprintf(stderr, "failed to locate JS_CVMRunFastSegment unwind info\n");
        return 1;
    }
    if (pi.start_ip != sec_start || pi.end_ip <= sec_start || pi.end_ip > sec_end) {
        fprintf(
            stderr,
            "invalid JS_CVMRunFastSegment proc info: [0x%llx..0x%llx) vs section [0x%llx..0x%llx)\n",
            (unsigned long long)pi.start_ip, (unsigned long long)pi.end_ip,
            (unsigned long long)sec_start, (unsigned long long)sec_end);
        return 1;
    }
    unw_word_t trailing = sec_end - pi.end_ip;
    if (trailing >= 16) {
        fprintf(stderr, "truncated JS_CVMRunFastSegment FDE: %llu of %lu bytes covered\n",
                (unsigned long long)(pi.end_ip - pi.start_ip), sec_size);
        return 1;
    }
    for (unw_word_t i = 0; i < trailing; i++) {
        uint8_t b = sec_data[(size_t)(pi.end_ip - sec_start + i)];
        if (b != 0x90 && b != 0x00) {
            fprintf(stderr, "non-padding byte 0x%02x after FDE end at +0x%llx\n", b,
                    (unsigned long long)i);
            return 1;
        }
    }

    unw_word_t fde_size = pi.end_ip - sec_start;
    size_t prefix_size =
        memcmp(sec_data, CVM_ENDBR64, sizeof(CVM_ENDBR64)) == 0 ? sizeof(CVM_ENDBR64) : 0;
    if (fde_size < prefix_size + sizeof(CVM_PROLOGUE_BYTES) + sizeof(CVM_EPILOGUE_BYTES) ||
        memcmp(sec_data + prefix_size, CVM_PROLOGUE_BYTES, sizeof(CVM_PROLOGUE_BYTES)) != 0 ||
        memcmp(sec_data + fde_size - sizeof(CVM_EPILOGUE_BYTES), CVM_EPILOGUE_BYTES,
               sizeof(CVM_EPILOGUE_BYTES)) != 0) {
        fprintf(stderr, "JS_CVMRunFastSegment machine-code prologue/epilogue mismatch\n");
        return 1;
    }

    /* CFA=RSP+72 applies after the eighth push until the first pop completes.
     * The non-signal cursor uses pc - 1, so probe the first and last covered bytes. */
    unw_word_t body_start = sec_start + prefix_size + sizeof(CVM_PROLOGUE_BYTES);
    unw_word_t body_end = pi.end_ip - sizeof(CVM_EPILOGUE_BYTES) + 2;
    unw_word_t pcs[3] = {
        body_start + 1,
        body_start + (body_end - body_start) / 2,
        body_end,
    };
    for (size_t i = 0; i < 3; i++)
        check_body_pc(pcs[i], sec_start, pi.end_ip, caller_rip);

#ifdef QJS_BASELINE_JIT
    check_tjit_darwin_backtrace();
#endif

    printf("MACOS_CVM_UNWIND_OK start=0x%llx section_size=%lu fde_size=%llu pcs=3\n",
           (unsigned long long)sec_start, sec_size, (unsigned long long)fde_size);
    return 0;
}
