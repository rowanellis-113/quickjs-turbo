/* Runtime Darwin libunwind verification for macOS ARM64 JS_FrameInterp and JS_CVMRunFastSegment. */
#include <libunwind.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "quickjs.h"

extern const void *JS_FrameInterp;
extern const void *JS_CVMRunFastSegment;

static void check_unwind_at(const char *label, uintptr_t pc)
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
    if (pc < info.start_ip || pc >= info.end_ip) {
        fprintf(stderr, "unwind span mismatch for %s: pc=0x%lx not in [0x%lx..0x%lx)\n", label,
                (unsigned long)pc, (unsigned long)info.start_ip, (unsigned long)info.end_ip);
        exit(1);
    }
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
    check_unwind_at("cvm_start", cvm_lo + 4);
    check_unwind_at("cvm_mid", cvm_lo + (cvm_size / 2) - ((cvm_size / 2) % 4));
    check_unwind_at("cvm_end", cvm_lo + cvm_size - 4);

    unsigned long vm_size = 0;
    const uint8_t *vm_data = getsectiondata(hdr, "__TEXT", "__qjs_vm", &vm_size);
    if (!vm_data || vm_size < 256) {
        fprintf(stderr, "Missing or empty __TEXT,__qjs_vm section\n");
        return 1;
    }
    uintptr_t vm_lo = (uintptr_t)vm_data;
    check_unwind_at("vm_entry", vm_lo + 16);
    check_unwind_at("vm_body", vm_lo + 256);

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    const char *src = "async function f(n){let s=0;for(let i=0;i<n;i++)s+=i;return s;} f(100);";
    JSValue v = JS_Eval(ctx, src, sizeof(src) - 1, "<unwind>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("MACOS_ARM64_UNWIND_OK cvm_size=%lu vm_size=%lu\n", cvm_size, vm_size);
    return 0;
}
