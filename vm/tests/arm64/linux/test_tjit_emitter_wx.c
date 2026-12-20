/* Whitebox & live-execution unit test suite for QuickJS-Turbo ARM64 (AArch64 / AAPCS64) TJIT Phase-1:
 *  1. Fixed-width 32-bit CFG linking (B/BL imm26, B.cond/CBZ/CBNZ/ADR imm19, TBZ/TBNZ imm14),
 *     loop & diamond CFG, jump-table ADR+LDRSW dispatch, and Int32 overflow (ADDS/SUBS/SMULL + B.VS/NE).
 *  2. Optimal 1..4 word 64-bit immediate materializer (MOVZ/MOVN/MOVK) & bitfield/shift/extension ops.
 *  3. IEEE-754 Float64 scalar execution (SCVTF, FADD, FSUB, FMUL, FDIV, FSQRT, FMOV D<->X, FCMP +0/-0 & NaN B.VS).
 *  4. Full AAPCS64 prologue/epilogue preservation (X19..X28, FP/LR, D8..D15) & 16-byte hardware SP alignment check.
 *  5. End-to-end QuickJS-Turbo JSRuntime / JSContext / 16-byte JSValue struct-by-value C <-> JIT interop:
 *     single-instruction LDP/STP JSValue slot access, inline JS_DupValue refcount via CMN+B.LO,
 *     calling real QuickJS C API helpers (JS_GetPropertyStr / JS_NewInt32) from JIT machine code,
 *     and zero-leak JS_FreeContext / JS_FreeRuntime teardown.
 *  6. Dual-ended Tier-1/Tier-2 W^X arena (PROT_READ|PROT_WRITE -> PROT_READ|PROT_EXEC),
 *     __builtin___clear_cache split I-cache/D-cache coherence, out-of-range (>128 MiB) BL26 rejection
 *     + 64-bit MOVZ/MOVK+BLR far-call fallback, BRK #0 padding, and /proc/self/maps zero-RWX audit.
 */

#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/sysctl.h>
#else
#include <sys/auxv.h>
#endif
#include <unistd.h>

#if !defined(__APPLE__)
#ifndef AT_HWCAP
#define AT_HWCAP 16
#endif
#ifndef HWCAP_JSCVT
#define HWCAP_JSCVT (1UL << 12)
#endif
#endif

static int a64_has_jscvt(void)
{
#if defined(__APPLE__)
    int val = 0;
    size_t sz = sizeof(val);
    if (sysctlbyname("hw.optional.arm.FEAT_JSCVT", &val, &sz, NULL, 0) == 0)
        return val != 0;
    return 1; /* All Apple Silicon (M1+) implement ARMv8.3-A FJCVTZS */
#else
    return (getauxval(AT_HWCAP) & HWCAP_JSCVT) != 0;
#endif
}

#include "quickjs.h"
#include "src/common/jit/tjit_arena.h"
#include "src/arm64/common/jit/tjit_emit_arch.h"

#if !defined(__aarch64__) || !defined(__LP64__)
#error This whitebox test must be compiled for LP64 AArch64
#endif

_Static_assert(sizeof(JSValue) == 16, "AArch64 LP64 JSValue must be 16 bytes");
_Static_assert(offsetof(JSValue, u) == 0, "JSValue.u must be at offset 0");
_Static_assert(offsetof(JSValue, tag) == 8, "JSValue.tag must be at offset 8");

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static uint8_t *publish_aarch64_buf(TJitRuntime *jrt, TJitBuf *b, int is_temp_t1)
{
    if (!tb_link(b))
        return NULL;
    size_t len = b->len;
    size_t aligned_len = (len + 15u) & ~(size_t)15u;
    TJitChunk *ch = is_temp_t1 ? jrt->tier1_chunks : jrt->chunks;
    if (!ch || ch->used + aligned_len > ch->size) {
        ch = tjit_arena_new_chunk_ex(jrt, aligned_len, is_temp_t1);
        if (!ch)
            return NULL;
    }
#ifdef TJIT_DARWIN_MAP_JIT
    pthread_jit_write_protect_np(0);
#else
    if (ch->is_exec) {
        if (mprotect(ch->base, ch->size, PROT_READ | PROT_WRITE) != 0)
            return NULL;
        ch->is_exec = 0;
    }
#endif
    uint8_t *dst = ch->base + ch->used;
    memcpy(dst, b->buf, len);
    for (uint32_t i = 0; i < b->patch_cnt; i++) {
        const TJitPatch *p = &b->patches[i];
        if (p->kind == TJIT_PATCH_EXT_REL32) {
            if (!tjit_arch_patch_ext_rel32(dst, p->disp_off, p->target_addr)) {
#ifdef TJIT_DARWIN_MAP_JIT
                pthread_jit_write_protect_np(1);
#else
                mprotect(ch->base, ch->size, PROT_READ | PROT_EXEC);
#endif
                ch->is_exec = 1;
                return NULL;
            }
        }
    }
    if (aligned_len > len)
        tjit_arch_fill_trap(dst + len, aligned_len - len);
    ch->used += aligned_len;
#ifdef TJIT_DARWIN_MAP_JIT
    pthread_jit_write_protect_np(1);
#else
    if (mprotect(ch->base, ch->size, PROT_READ | PROT_EXEC) != 0)
        return NULL;
#endif
    ch->rx_end = ch->size;
    ch->is_exec = 1;
    tjit_arch_flush_icache(dst, aligned_len);
    return dst;
}

static int inspect_proc_maps(uintptr_t range_lo, uintptr_t range_hi, int *out_rwx_all,
                             int *out_rw_in_range, int *out_rx_in_range)
{
#if defined(__APPLE__)
    int rwx_all = 0, rw_in = 0, rx_in = 0;
    mach_vm_address_t addr = 0;
    mach_vm_size_t size = 0;
    while (1) {
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t obj = MACH_PORT_NULL;
        kern_return_t kr = mach_vm_region(mach_task_self(), &addr, &size, VM_REGION_BASIC_INFO_64,
                                          (vm_region_info_t)&info, &count, &obj);
        if (obj != MACH_PORT_NULL)
            mach_port_deallocate(mach_task_self(), obj);
        if (kr != KERN_SUCCESS)
            break;
        uintptr_t lo = (uintptr_t)addr;
        uintptr_t hi = lo + (uintptr_t)size;
        vm_prot_t rwx = VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE;
        int in_range = (range_hi > range_lo && lo < range_hi && hi > range_lo);
        if ((info.protection & rwx) == rwx) {
#ifdef TJIT_DARWIN_MAP_JIT
            /* On Apple Silicon, MAP_JIT enforces per-thread hardware APRR W^X; count only
             * unexpected RWX mappings outside the audited MAP_JIT arena range. */
            if (!in_range)
                rwx_all++;
#else
            rwx_all++;
#endif
        }
        if (in_range) {
#ifdef TJIT_DARWIN_MAP_JIT
            if ((info.protection & (VM_PROT_READ | VM_PROT_EXECUTE)) ==
                (VM_PROT_READ | VM_PROT_EXECUTE))
                rx_in++;
            else if ((info.protection & VM_PROT_WRITE) != 0)
                rw_in++;
#else
            if ((info.protection & VM_PROT_WRITE) != 0)
                rw_in++;
            if ((info.protection & rwx) == (VM_PROT_READ | VM_PROT_EXECUTE))
                rx_in++;
#endif
        }
        if (size == 0 || addr > UINT64_MAX - size)
            break;
        addr += size;
    }
    if (out_rwx_all)
        *out_rwx_all = rwx_all;
    if (out_rw_in_range)
        *out_rw_in_range = rw_in;
    if (out_rx_in_range)
        *out_rx_in_range = rx_in;
    return 0;
#else
    /* Use raw open/read on a stack buffer so libc stdio (e.g. musl fopen)
     * never calls mmap() into a freshly unmapped JIT reservation range. */
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd < 0)
        return -1;
    int rwx_all = 0, rw_in = 0, rx_in = 0;
    char buf[4096];
    char line[512];
    size_t line_len = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            char ch = buf[i];
            if (ch == '\n') {
                line[line_len] = '\0';
                unsigned long lo = 0, hi = 0;
                char perms[8] = {0};
                if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) == 3) {
                    if (perms[0] == 'r' && perms[1] == 'w' && perms[2] == 'x')
                        rwx_all++;
                    if (range_hi > range_lo && lo < range_hi && hi > range_lo) {
                        if (perms[1] == 'w')
                            rw_in++;
                        if (perms[0] == 'r' && perms[2] == 'x' && perms[1] == '-')
                            rx_in++;
                    }
                }
                line_len = 0;
            } else if (line_len + 1 < sizeof(line)) {
                line[line_len++] = ch;
            }
        }
    }
    if (line_len > 0) {
        line[line_len] = '\0';
        unsigned long lo = 0, hi = 0;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) == 3) {
            if (perms[0] == 'r' && perms[1] == 'w' && perms[2] == 'x')
                rwx_all++;
            if (range_hi > range_lo && lo < range_hi && hi > range_lo) {
                if (perms[1] == 'w')
                    rw_in++;
                if (perms[0] == 'r' && perms[2] == 'x' && perms[1] == '-')
                    rx_in++;
            }
        }
    }
    close(fd);
    if (out_rwx_all)
        *out_rwx_all = rwx_all;
    if (out_rw_in_range)
        *out_rw_in_range = rw_in;
    if (out_rx_in_range)
        *out_rx_in_range = rx_in;
    return 0;
#endif
}

/* Suite 1: CFG, TBZ/TBNZ, ADR jump table, and Int32 overflow (ADDS/SMULL) */
static int test_cfg_and_int32_overflow(TJitRuntime *jrt)
{
    /* 1A: Sum 1..N with even/odd TBZ parity weighting + overflow guard:
     * int64_t fn(int32_t n, int32_t add_a, int32_t add_b, int32_t *ovf_flag) */
    TJitBuf b;
    tb_init(&b);
    int32_t lbl_loop = tb_new_label(&b);
    int32_t lbl_odd = tb_new_label(&b);
    int32_t lbl_step = tb_new_label(&b);
    int32_t lbl_done = tb_new_label(&b);
    int32_t lbl_ovf = tb_new_label(&b);
    int32_t lbl_after_ovf = tb_new_label(&b);

    /* X9 = acc = 0, W10 = i = 1 */
    a64_movz(&b, 1, A64_X9, 0, 0);
    a64_movz(&b, 0, A64_X10, 1, 0);

    tb_bind_label(&b, lbl_loop);
    a64_cmp_rr(&b, 0, A64_X10, A64_X0);
    a64_b_cond_lbl(&b, A64_CC_GT, lbl_done);

    /* Test bit 0 of i without clobbering flags: TBNZ W10, #0 -> odd */
    a64_tbnz_lbl(&b, A64_X10, 0, lbl_odd);
    /* Even: acc += i * 2 */
    a64_sxtw(&b, A64_X11, A64_X10);
    a64_lsl_ri(&b, 1, A64_X11, A64_X11, 1);
    a64_add_rr(&b, 1, A64_X9, A64_X9, A64_X11);
    a64_b_lbl(&b, lbl_step);

    tb_bind_label(&b, lbl_odd);
    /* Odd: acc += i */
    a64_sxtw(&b, A64_X11, A64_X10);
    a64_add_rr(&b, 1, A64_X9, A64_X9, A64_X11);

    tb_bind_label(&b, lbl_step);
    a64_add_ri(&b, 0, A64_X10, A64_X10, 1);
    a64_b_lbl(&b, lbl_loop);

    tb_bind_label(&b, lbl_done);
    /* Test 32-bit signed ADDS overflow: W12 = add_a (W1) + add_b (W2) */
    a64_adds_rr32(&b, A64_X12, A64_X1, A64_X2);
    a64_b_cond_lbl(&b, A64_CC_VS, lbl_ovf);
    a64_movz(&b, 0, A64_X13, 0, 0);
    a64_str32(&b, A64_X13, A64_X3, 0);
    a64_sxtw(&b, A64_X12, A64_X12);
    a64_add_rr(&b, 1, A64_X0, A64_X9, A64_X12);
    a64_b_lbl(&b, lbl_after_ovf);

    tb_bind_label(&b, lbl_ovf);
    a64_movz(&b, 0, A64_X13, 1, 0);
    a64_str32(&b, A64_X13, A64_X3, 0);
    /* Widen to 64-bit exact sum on overflow */
    a64_sxtw(&b, A64_X11, A64_X1);
    a64_sxtw(&b, A64_X12, A64_X2);
    a64_add_rr(&b, 1, A64_X11, A64_X11, A64_X12);
    a64_add_rr(&b, 1, A64_X0, A64_X9, A64_X11);

    tb_bind_label(&b, lbl_after_ovf);
    a64_ret(&b);

    typedef int64_t (*cfg_fn_t)(int32_t, int32_t, int32_t, int32_t *);
    cfg_fn_t fn = (cfg_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 0);
    tb_free(&b);
    CHECK(fn != NULL, "publish_aarch64_buf CFG failed");

    /* For N=6: 1 + 2*2 + 3 + 4*2 + 5 + 6*2 = 1 + 4 + 3 + 8 + 5 + 12 = 33 */
    int32_t ovf = -1;
    int64_t r1 = fn(6, 100, 200, &ovf);
    CHECK(r1 == 333 && ovf == 0, "CFG loop + non-overflow ADDS mismatch");

    int64_t r2 = fn(6, INT32_MAX, 10, &ovf);
    CHECK(r2 == 33LL + (int64_t)INT32_MAX + 10LL && ovf == 1,
          "CFG INT32_MAX ADDS B.VS deopt mismatch");

    /* 1B: SMULL + CMP SXTW exact Int32 multiplication overflow check + ADR PC-relative load */
    tb_init(&b);
    int32_t lbl_mul_ovf = tb_new_label(&b);
    int32_t lbl_const = tb_new_label(&b);
    a64_smull_rr(&b, A64_X9, A64_X0, A64_X1);
    a64_cmp_sxtw(&b, A64_X9, A64_X9);
    a64_b_cond_lbl(&b, A64_CC_NE, lbl_mul_ovf);
    a64_sxtw(&b, A64_X0, A64_X9);
    a64_ret(&b);
    tb_bind_label(&b, lbl_mul_ovf);
    a64_adr_lbl(&b, A64_X10, lbl_const);
    a64_ldr64(&b, A64_X0, A64_X10, 0);
    a64_ret(&b);
    tb_bind_label(&b, lbl_const);
    tb_u64(&b, 0x7EADBEEFCAFE0001ULL);

    typedef int64_t (*mul_fn_t)(int32_t, int32_t);
    mul_fn_t mfn = (mul_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 0);
    tb_free(&b);
    CHECK(mfn != NULL, "publish_aarch64_buf SMULL+ADR failed");
    CHECK(mfn(-7000, 8000) == -56000000LL, "SMULL in-range Int32 mismatch");
    CHECK((uint64_t)mfn(100000, 100000) == 0x7EADBEEFCAFE0001ULL,
          "SMULL overflow + ADR pool load mismatch");
    return 0;
}

/* Suite 2: Optimal 64-bit immediate materializer (MOVZ/MOVN/MOVK) */
static int test_mov_ri64_patterns(TJitRuntime *jrt)
{
    static const uint64_t kPatterns[] = {0ULL,
                                         1ULL,
                                         0xFFFFFFFFFFFFFFFFULL,
                                         0xFFFFFFFFFFFFFF00ULL,
                                         0x0000123400000000ULL,
                                         0xFFFFDEADFFFFBEEFULL,
                                         0x8000000000000000ULL,
                                         0x0123456789ABCDEFULL,
                                         0x00007FFF12345678ULL};
    for (size_t i = 0; i < sizeof(kPatterns) / sizeof(kPatterns[0]); i++) {
        TJitBuf b;
        tb_init(&b);
        a64_mov_ri64(&b, A64_X0, kPatterns[i]);
        uint32_t words = b.len / 4u;
        a64_ret(&b);
        typedef uint64_t (*imm_fn_t)(void);
        imm_fn_t fn = (imm_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 1);
        tb_free(&b);
        CHECK(fn != NULL, "publish mov_ri64 failed");
        CHECK(words >= 1u && words <= 4u, "mov_ri64 emitted >4 words");
        if (kPatterns[i] == 0ULL || kPatterns[i] == 0xFFFFFFFFFFFFFFFFULL ||
            kPatterns[i] == 0x0000123400000000ULL || kPatterns[i] == 0xFFFFFFFFFFFFFF00ULL) {
            CHECK(words == 1u, "single-word MOVZ/MOVN pattern took >1 instruction");
        }
        CHECK(fn() == kPatterns[i], "mov_ri64 runtime value mismatch");
    }
    return 0;
}

/* Suite 3: IEEE-754 Float64 arithmetic, bitcasts, +0.0 == -0.0, and NaN B.VS */
static int test_float64_and_nan(TJitRuntime *jrt)
{
    /* double fp_fn(double a [D0], double b [D1], int32_t k [W0], int32_t *cmp_out [X1])
     * Computes: sqrt(a * a + b * b) + (double)k, and sets *cmp_out = (a == b ? 1 : (unordered ? -1 : 0)) */
    TJitBuf b;
    tb_init(&b);
    int32_t lbl_nan = tb_new_label(&b);
    int32_t lbl_eq = tb_new_label(&b);
    int32_t lbl_calc = tb_new_label(&b);

    a64_fcmp_dd(&b, A64_D0, A64_D1);
    a64_b_cond_lbl(&b, A64_CC_VS, lbl_nan);
    a64_b_cond_lbl(&b, A64_CC_EQ, lbl_eq);
    a64_movz(&b, 0, A64_X9, 0, 0);
    a64_str32(&b, A64_X9, A64_X1, 0);
    a64_b_lbl(&b, lbl_calc);

    tb_bind_label(&b, lbl_nan);
    a64_mov_ri32(&b, A64_X9, -1);
    a64_str32(&b, A64_X9, A64_X1, 0);
    a64_b_lbl(&b, lbl_calc);

    tb_bind_label(&b, lbl_eq);
    a64_movz(&b, 0, A64_X9, 1, 0);
    a64_str32(&b, A64_X9, A64_X1, 0);

    tb_bind_label(&b, lbl_calc);
    a64_fmul_d(&b, A64_D2, A64_D0, A64_D0);
    a64_fmul_d(&b, A64_D3, A64_D1, A64_D1);
    a64_fadd_d(&b, A64_D4, A64_D2, A64_D3);
    a64_fsqrt_d(&b, A64_D5, A64_D4);
    a64_scvtf_dx32(&b, A64_D6, A64_X0);
    /* Bitcast D6 -> X10 -> D7 to exercise FMOV X<->D */
    a64_fmov_xd(&b, A64_X10, A64_D6);
    a64_fmov_dx(&b, A64_D7, A64_X10);
    a64_fadd_d(&b, A64_D0, A64_D5, A64_D7);
    a64_ret(&b);

    typedef double (*fp_fn_t)(double, double, int32_t, int32_t *);
    fp_fn_t fn = (fp_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 0);
    tb_free(&b);
    CHECK(fn != NULL, "publish Float64 failed");

    int32_t cmp = -99;
    double d1 = fn(3.0, 4.0, 10, &cmp);
    CHECK(fabs(d1 - 15.0) < 1e-12 && cmp == 0, "3-4-5 hypot + SCVTF mismatch");

    double d2 = fn(0.0, -0.0, 5, &cmp);
    CHECK(fabs(d2 - 5.0) < 1e-12 && cmp == 1, "IEEE +0.0 == -0.0 mismatch");

    double d3 = fn(NAN, 1.0, 0, &cmp);
    CHECK(isnan(d3) && cmp == -1, "IEEE NaN FCMP B.VS unordered detection mismatch");

    /* When running on ARMv8.3+ (Apple M-series / Neoverse / QEMU -cpu max), verify hardware FJCVTZS! */
    if (a64_has_jscvt()) {
        TJitBuf jb;
        tb_init(&jb);
        /* int32_t jcvt_fn(double d [D0], int32_t *z_flag_out [X0]) */
        a64_mov_rr(&jb, 1, A64_X9, A64_X0);
        a64_fjcvtzs(&jb, A64_X0, A64_D0);
        a64_cset(&jb, 0, A64_X10, A64_CC_EQ);
        a64_str32(&jb, A64_X10, A64_X9, 0);
        a64_ret(&jb);
        typedef int32_t (*jcvt_fn_t)(double, int32_t *);
        jcvt_fn_t jfn = (jcvt_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &jb, 1);
        tb_free(&jb);
        CHECK(jfn != NULL, "publish FJCVTZS failed");
        int32_t zf = -1;
        CHECK(jfn(42.0, &zf) == 42 && zf == 1, "FJCVTZS exact int32 mismatch");
        /* JS ToInt32(4294967297.75) == 1 (modulo 2^32), Z=0 (inexact) */
        CHECK(jfn(4294967297.75, &zf) == 1 && zf == 0, "FJCVTZS modulo-2^32 JS semantics mismatch");
    }
    return 0;
}

/* File-scope AAPCS64 callee-save audit harness:
 * uint64_t a64_invoke_audit(abi_fn_t fn [x0], int *sp_ptr [x1],
 *                           const uint64_t gpr_in[10] [x2], uint64_t gpr_out[10] [x3],
 *                           const double fp_in[8] [x4], double fp_out[8] [x5]) */
typedef uint64_t (*a64_abi_fn_t)(uint64_t, uint64_t, int *);
extern uint64_t a64_invoke_audit(a64_abi_fn_t fn, int *sp_ptr, const uint64_t *gpr_in,
                                 uint64_t *gpr_out, const double *fp_in, double *fp_out);
#if defined(__APPLE__)
#define A64_ASM_SYM(name) "_" #name
#define A64_ASM_FUNC_HEADER(name) ".globl " A64_ASM_SYM(name) "\n" A64_ASM_SYM(name) ":\n"
#define A64_ASM_FUNC_FOOTER(name) ""
#else
#define A64_ASM_SYM(name) #name
#define A64_ASM_FUNC_HEADER(name) ".type " #name ", %function\n" #name ":\n"
#define A64_ASM_FUNC_FOOTER(name) ".size " #name ", .-" #name "\n"
#endif

__asm__(".text\n"
        ".p2align 4\n" A64_ASM_FUNC_HEADER(a64_invoke_audit) "    stp x29, x30, [sp, #-192]!\n"
                                                             "    mov x29, sp\n"
                                                             "    stp x19, x20, [sp, #16]\n"
                                                             "    stp x21, x22, [sp, #32]\n"
                                                             "    stp x23, x24, [sp, #48]\n"
                                                             "    stp x25, x26, [sp, #64]\n"
                                                             "    stp x27, x28, [sp, #80]\n"
                                                             "    stp d8,  d9,  [sp, #96]\n"
                                                             "    stp d10, d11, [sp, #112]\n"
                                                             "    stp d12, d13, [sp, #128]\n"
                                                             "    stp d14, d15, [sp, #144]\n"
                                                             "    stp x3,  x5,  [sp, #160]\n"
                                                             "    mov x9,  x0\n"
                                                             "    mov x10, x1\n"
                                                             "    ldp x19, x20, [x2, #0]\n"
                                                             "    ldp x21, x22, [x2, #16]\n"
                                                             "    ldp x23, x24, [x2, #32]\n"
                                                             "    ldp x25, x26, [x2, #48]\n"
                                                             "    ldp x27, x28, [x2, #64]\n"
                                                             "    ldp d8,  d9,  [x4, #0]\n"
                                                             "    ldp d10, d11, [x4, #16]\n"
                                                             "    ldp d12, d13, [x4, #32]\n"
                                                             "    ldp d14, d15, [x4, #48]\n"
                                                             "    mov x0, #100\n"
                                                             "    mov x1, #200\n"
                                                             "    mov x2, x10\n"
                                                             "    blr x9\n"
                                                             "    ldp x3, x5, [sp, #160]\n"
                                                             "    stp x19, x20, [x3, #0]\n"
                                                             "    stp x21, x22, [x3, #16]\n"
                                                             "    stp x23, x24, [x3, #32]\n"
                                                             "    stp x25, x26, [x3, #48]\n"
                                                             "    stp x27, x28, [x3, #64]\n"
                                                             "    stp d8,  d9,  [x5, #0]\n"
                                                             "    stp d10, d11, [x5, #16]\n"
                                                             "    stp d12, d13, [x5, #32]\n"
                                                             "    stp d14, d15, [x5, #48]\n"
                                                             "    ldp d14, d15, [sp, #144]\n"
                                                             "    ldp d12, d13, [sp, #128]\n"
                                                             "    ldp d10, d11, [sp, #112]\n"
                                                             "    ldp d8,  d9,  [sp, #96]\n"
                                                             "    ldp x27, x28, [sp, #80]\n"
                                                             "    ldp x25, x26, [sp, #64]\n"
                                                             "    ldp x23, x24, [sp, #48]\n"
                                                             "    ldp x21, x22, [sp, #32]\n"
                                                             "    ldp x19, x20, [sp, #16]\n"
                                                             "    ldp x29, x30, [sp], #192\n"
                                                             "    ret\n" A64_ASM_FUNC_FOOTER(
                                                                 a64_invoke_audit));

/* Helper C callback verifying 16-byte hardware SP alignment inside JIT activation */
static uint64_t c_check_sp_alignment_and_add(uint64_t a, uint64_t b, int *sp_aligned_out)
{
    uintptr_t sp_now = 0;
    __asm__ volatile("mov %0, sp" : "=r"(sp_now));
    *sp_aligned_out = ((sp_now & 15u) == 0u) ? 1 : 0;
    return a + b + 42u;
}

/* Suite 4: Full AAPCS64 callee-saved GPR (X19..X28) & FP (D8..D15) preservation + SP alignment */
static int test_aapcs64_callee_saved_and_sp(TJitRuntime *jrt)
{
    TJitBuf b;
    tb_init(&b);
    uint32_t frame_sz = a64_emit_tjit_prologue(&b, 32u);

    /* Save args X0 (a), X1 (b), X2 (sp_aligned_out) into pinned X19..X21,
     * and clobber ALL remaining callee-saved GPRs X22..X28 and FP D8..D15! */
    a64_mov_rr(&b, 1, A64_X19, A64_X0);
    a64_mov_rr(&b, 1, A64_X20, A64_X1);
    a64_mov_rr(&b, 1, A64_X21, A64_X2);
    for (int r = A64_X22; r <= A64_X28; r++)
        a64_mov_ri64(&b, r, 0xA5A5000000000000ULL | (uint64_t)r);
    for (int d = A64_D8; d <= A64_D15; d++) {
        a64_mov_ri64(&b, A64_X9, 0x4000000000000000ULL | ((uint64_t)d << 40));
        a64_fmov_dx(&b, d, A64_X9);
    }

    /* Call C helper via 64-bit absolute veneer (exercises survival of X19..X28 & D8..D15 across C call) */
    a64_mov_rr(&b, 1, A64_X0, A64_X19);
    a64_mov_rr(&b, 1, A64_X1, A64_X20);
    a64_mov_rr(&b, 1, A64_X2, A64_X21);
    a64_call_abs(&b, (uint64_t)(uintptr_t)&c_check_sp_alignment_and_add);

    /* Verify our pinned X19 survived the C call! Return result + X19 */
    a64_add_rr(&b, 1, A64_X0, A64_X0, A64_X19);
    a64_emit_tjit_epilogue(&b, frame_sz);

    typedef uint64_t (*abi_fn_t)(uint64_t, uint64_t, int *);
    abi_fn_t fn = (abi_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 0);
    tb_free(&b);
    CHECK(fn != NULL, "publish AAPCS64 prologue/epilogue failed");

    /* Snapshot caller X19..X28 and D8..D15 around the JIT call via inline assembly */
    uint64_t gpr_before[10], gpr_after[10];
    double fp_before[8], fp_after[8];
    for (int i = 0; i < 10; i++)
        gpr_before[i] = 0x1111222233334400ULL + (uint64_t)i;
    for (int i = 0; i < 8; i++)
        fp_before[i] = 100.25 + (double)i;

    int sp_ok = 0;
    uint64_t ret_val = a64_invoke_audit(fn, &sp_ok, gpr_before, gpr_after, fp_before, fp_after);

    CHECK(sp_ok == 1, "SP was not 16-byte aligned inside C call from JIT frame");
    CHECK(ret_val == (100u + 200u + 42u + 100u), "AAPCS64 JIT return value mismatch");
    CHECK(memcmp(gpr_before, gpr_after, sizeof(gpr_before)) == 0,
          "Callee-saved X19..X28 corrupted!");
    CHECK(memcmp(fp_before, fp_after, sizeof(fp_before)) == 0, "Callee-saved D8..D15 corrupted!");
    return 0;
}

/* C helper called directly from JIT machine code using AAPCS64 16B JSValue return in (X0, X1) */
static JSValue c_jit_prop_add_helper(JSContext *ctx, JSValueConst obj, int32_t delta)
{
    JSValue xv = JS_GetPropertyStr(ctx, obj, "x");
    if (JS_IsException(xv))
        return xv;
    int32_t x = 0;
    JS_ToInt32(ctx, &x, xv);
    JS_FreeValue(ctx, xv);
    return JS_MKVAL(JS_TAG_INT, x + delta);
}

/* Suite 5: Live QuickJS-Turbo JSRuntime / JSContext / 16B JSValue C <-> JIT Interop */
static int test_quickjs_jsvalue_interop(TJitRuntime *jrt)
{
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "JS_NewRuntime failed");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "JS_NewContext failed");

    const char *src = "({ x: 37, label: 'arm64-tjit-ready' })";
    JSValue obj = JS_Eval(ctx, src, strlen(src), "<arm64-phase1>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(obj) && JS_IsObject(obj), "JS_Eval object failed");

    /* Simulated frame buffers:
     * var_buf[0] = obj, var_buf[1] = undefined (will receive dup'd label string),
     * arg_buf[0] = JS_MKVAL(JS_TAG_INT, 5) */
    JSValue var_buf[4];
    JSValue arg_buf[2];
    var_buf[0] = obj;
    var_buf[1] = JS_GetPropertyStr(ctx, obj, "label");
    var_buf[2] = JS_UNDEFINED;
    var_buf[3] = JS_UNDEFINED;
    arg_buf[0] = JS_MKVAL(JS_TAG_INT, 5);
    arg_buf[1] = JS_MKVAL(JS_TAG_INT, 999);

    /* Emit JIT function:
     * JSValue jit_entry(JSContext *ctx [X0], JSValue *var_buf [X1], JSValue *arg_buf [X2], JSValue *out_sp [X3])
     *  1. Pins X20=ctx, X21=out_sp, X22=var_buf, X23=arg_buf
     *  2. Loads var_buf[1] ('arm64-tjit-ready' JSString) via 1-insn LDP, inline-dups its refcount,
     *     and stores it into out_sp[0] via 1-insn STP!
     *  3. Loads var_buf[0] (obj) into (X2, X3) [AAPCS64 arg1 16B JSValue pair!] and arg_buf[0].u.int32 into W4,
     *     calls c_jit_prop_add_helper(ctx [X0], obj [X2,X3], delta [W4])!
     *     Wait — verify exact AAPCS64 composite register assignment:
     *     arg0: JSContext *ctx -> X0 (NGRN becomes 1)
     *     arg1: JSValueConst obj (16B composite, 8-byte aligned, NOT 16-byte aligned!) ->
     *           In AAPCS64, an 8-byte-aligned 16-byte composite takes the NEXT TWO consecutive GPRs
     *           (X1, X2)! (Only 16-byte-aligned __int128 rounds NGRN up to an even register!)
     *     arg2: int32_t delta -> W3!
     *  4. Returns the 16-byte JSValue returned by c_jit_prop_add_helper in (X0, X1)! */
    TJitBuf b;
    tb_init(&b);
    uint32_t fsz = a64_emit_tjit_prologue(&b, 0);

    a64_mov_rr(&b, 1, A64_TJIT_CTX, A64_X0);
    a64_mov_rr(&b, 1, A64_TJIT_VARS, A64_X1);
    a64_mov_rr(&b, 1, A64_TJIT_ARGS, A64_X2);
    a64_mov_rr(&b, 1, A64_TJIT_SP, A64_X3);

    /* Step A: LDP var_buf[1] (offset +16), inline JS_DupValue, STP to out_sp[0] */
    a64_ldp_jsval(&b, A64_X9, A64_X10, A64_TJIT_VARS, 16);
    a64_emit_jsval_dup_inline(&b, A64_X9, A64_X10, A64_X11);
    a64_stp_jsval(&b, A64_X9, A64_X10, A64_TJIT_SP, 0);

    /* Step B: Also test large-offset (>504B) LDP/STP fallback using stack-allocated scratch slot if needed,
     * and call c_jit_prop_add_helper(ctx [X0], var_buf[0] [X1, X2], arg_buf[0].int32 [W3]) */
    a64_mov_rr(&b, 1, A64_X0, A64_TJIT_CTX);
    a64_ldp_jsval(&b, A64_X1, A64_X2, A64_TJIT_VARS, 0);
    a64_ldr32(&b, A64_X3, A64_TJIT_ARGS, 0);
    a64_call_abs(&b, (uint64_t)(uintptr_t)&c_jit_prop_add_helper);

    /* (X0, X1) now holds the returned 16-byte JSValue! */
    a64_emit_tjit_epilogue(&b, fsz);

    typedef JSValue (*qjs_jit_fn_t)(JSContext *, JSValue *, JSValue *, JSValue *);
    qjs_jit_fn_t jfn = (qjs_jit_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 0);
    tb_free(&b);
    CHECK(jfn != NULL, "publish QuickJS JSValue interop JIT function failed");

    JSValue out_sp[2] = {JS_UNDEFINED, JS_UNDEFINED};
    JSValue res = jfn(ctx, var_buf, arg_buf, out_sp);

    CHECK(JS_VALUE_GET_TAG(res) == JS_TAG_INT, "JIT returned JSValue tag != JS_TAG_INT");
    CHECK(JS_VALUE_GET_INT(res) == 42, "JIT returned JSValue payload != 42 (37 + 5)");
    CHECK(JS_IsString(out_sp[0]), "JIT STP out_sp[0] is not a JSString");
    const char *s = JS_ToCString(ctx, out_sp[0]);
    CHECK(s != NULL && strcmp(s, "arm64-tjit-ready") == 0, "JIT dup'd string content mismatch");
    JS_FreeCString(ctx, s);

    /* Free both out_sp[0] (dup'd inline by JIT!) and var_buf[1] + var_buf[0]:
     * QuickJS's JS_FreeRuntime asserts zero refcount leaks / zero double-frees! */
    JS_FreeValue(ctx, out_sp[0]);
    JS_FreeValue(ctx, var_buf[1]);
    JS_FreeValue(ctx, var_buf[0]);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

/* Suite 6: W^X Arena, Out-of-Range (>128 MiB) BL26 Rejection, I-Cache Flush & /proc/self/maps Audit */
static int test_wx_arena_and_reloc_bounds(void)
{
    TJitRuntime arena;
    memset(&arena, 0, sizeof(arena));
    arena.max_bytes = 128u * 1024u; /* exactly 2 x 64 KiB chunks */

    /* Emit both Tier-2 (bottom-up) and Tier-1 (top-down) AArch64 functions */
    TJitBuf b;
    tb_init(&b);
    a64_add_rr(&b, 0, A64_X0, A64_X0, A64_X1);
    a64_ret(&b);
    typedef int (*add_fn_t)(int, int);
    add_fn_t f_t2 = (add_fn_t)(uintptr_t)publish_aarch64_buf(&arena, &b, 0);
    add_fn_t f_t1 = (add_fn_t)(uintptr_t)publish_aarch64_buf(&arena, &b, 1);
    tb_free(&b);
    CHECK(f_t2 && f_t1, "dual-ended Tier-1/Tier-2 publish failed");
    CHECK(arena.arena_res_base != NULL && arena.arena_res_size == 128u * 1024u,
          "128 KiB reservation failed");
    CHECK((uint8_t *)(uintptr_t)f_t1 > (uint8_t *)(uintptr_t)f_t2,
          "top-down Tier-1 sits above bottom-up Tier-2");
    CHECK(f_t2(19, 23) == 42 && f_t1(100, -58) == 42, "dual-ended AArch64 execution failed");

    /* Verify BRK #0 (0xD4200000) trap fill in alignment tail */
    uint32_t tail_insn = 0;
    memcpy(&tail_insn, (const uint8_t *)f_t2 + 8, 4u);
    CHECK(tail_insn == A64_INSN_BRK0, "alignment padding is not AArch64 BRK #0 (0xD4200000)");

    /* Out-of-range (> +/- 128 MiB) external BL26 patch MUST fail gracefully & restore RX! */
    tb_init(&b);
    uint64_t far_target =
        (uint64_t)(uintptr_t)arena.arena_res_base + (1ULL << 30); /* +1 GiB > 128 MiB */
    a64_bl_ext(&b, far_target);
    a64_ret(&b);
    uint8_t *bad = publish_aarch64_buf(&arena, &b, 0);
    tb_free(&b);
    CHECK(bad == NULL, "Out-of-range (>128 MiB) BL26 relocation was not rejected!");
    CHECK(arena.chunks->is_exec == 1, "Chunk was not restored to PROT_EXEC after BL26 failure");

    /* Audit /proc/self/maps for strict W^X (zero RWX mappings anywhere, zero RW inside active chunks) */
    uintptr_t lo = (uintptr_t)arena.arena_res_base;
    uintptr_t hi = lo + arena.arena_res_size;
    int rwx_all = -1, rw_in = -1, rx_in = -1;
    CHECK(inspect_proc_maps(lo, hi, &rwx_all, &rw_in, &rx_in) == 0, "/proc/self/maps open failed");
    CHECK(rwx_all == 0, "Found RWX mapping in /proc/self/maps (W^X violation!)");
    CHECK(rw_in == 0 && rx_in >= 1, "Expected strictly RX chunks and zero RW mappings in arena");

    /* Verify max_bytes cap returns NULL cleanly when 2/2 64 KiB chunks are exhausted */
    uint8_t *big_brk = (uint8_t *)malloc(TJIT_CHUNK_SIZE);
    CHECK(big_brk != NULL, "alloc big_brk");
    tjit_arch_fill_trap(big_brk, TJIT_CHUNK_SIZE);
    CHECK(tjit_arena_publish(&arena, big_brk, TJIT_CHUNK_SIZE) == NULL,
          "max_bytes cap NULL fallback");
    free(big_brk);

    tjit_arena_free_all(&arena);
    CHECK(arena.total_bytes == 0 && arena.chunks == NULL && arena.tier1_chunks == NULL,
          "arena reset");
    CHECK(inspect_proc_maps(lo, hi, &rwx_all, &rw_in, &rx_in) == 0, "re-read /proc/self/maps");
    CHECK(rwx_all == 0 && rw_in == 0 && rx_in == 0, "reservation completely unmapped");
    return 0;
}

/* Suite 7: Phase-3 Native AArch64 Call/Constructor/Polymorphic/Megamorphic IC Trampolines */
static int test_phase3_native_ic_trampolines(TJitRuntime *jrt)
{
    /* 7A: Verify a64_add_ext64 safe fallback when shift > 4 on GPRs */
    TJitBuf b;
    tb_init(&b);
    a64_add_ext64(&b, A64_X0, A64_X0, A64_X1, 5);
    a64_ret(&b);
    typedef uint64_t (*idx32_fn_t)(uint64_t, uint64_t);
    idx32_fn_t idx_fn = (idx32_fn_t)(uintptr_t)publish_aarch64_buf(jrt, &b, 1);
    tb_free(&b);
    CHECK(idx_fn != NULL, "publish idx32_fn failed");
    CHECK(idx_fn(1000ULL, 7ULL) == 1000ULL + (7ULL << 5), "a64_add_ext64 lsl=5 fallback mismatch");

    /* 7B: Live QuickJS-Turbo AArch64 Tier-1 + Phase-3 RX trampolines at threshold=1 */
    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "JS_NewRuntime Phase-3 test failed");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "JS_NewContext Phase-3 test failed");

    const char *script =
        "function leaf0(a, b) { return (a + b) | 0; }\n"
        "function underApp(a, b, c, d) { return (a + (b || 10) + (c || 20) + (d || 30)) | 0; }\n"
        "function makeAdder(k) { return function(x) { return (x + k) | 0; }; }\n"
        "function Vec2(x, y) { this.x = x; this.y = y; }\n"
        "function PooledBox(v) { this.v = v; if (v < 0) this.neg = 1; }\n"
        "PooledBox.prototype.get = function() { return this.v; };\n"
        "class BaseC { constructor(a) { this.a = a; } }\n"
        "class SubC extends BaseC { constructor(a, b) { super(a); this.b = b; } }\n"
        "class OverrideC { constructor(v) { return { custom: v + 1 }; } }\n"
        "function polyRead(o) { return o.x + o.m(); }\n"
        "function polyWrite(o, v) { o.x = v; o.extra = v + 1; }\n"
        "function runPhase3() {\n"
        "  const add7 = makeAdder(7);\n"
        "  const boundLeaf = leaf0.bind(null, 15);\n"
        "  const shapes = [\n"
        "    { x: 1, m() { return 10; } },\n"
        "    { a: 0, x: 2, m() { return 20; } },\n"
        "    { a: 0, b: 0, x: 3, m() { return 30; } },\n"
        "    { a: 0, b: 0, c: 0, x: 4, m() { return 40; } }\n"
        "  ];\n"
        "  const mega = [\n"
        "    { k0: 0, x: 1 }, { k1: 0, x: 2 }, { k2: 0, x: 3 }, { k3: 0, x: 4 },\n"
        "    { k4: 0, x: 5 }, { k5: 0, x: 6 }, { k6: 0, x: 7 }, { k7: 0, x: 8 }\n"
        "  ];\n"
        "  function megaStep(o, i) { o.x = (o.x + i) | 0; o.tag = i; return o.x; }\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    acc += leaf0(i, 3);\n"
        "    acc += underApp(i);\n"
        "    acc += add7(i);\n"
        "    acc += boundLeaf(i);\n"
        "    acc += Math.imul(i, 2);\n"
        "    const s = shapes[i & 3];\n"
        "    polyWrite(s, i);\n"
        "    acc += polyRead(s) + s.extra;\n"
        "    acc += megaStep(mega[i & 7], 1);\n"
        "    const v = new Vec2(i, i + 1);\n"
        "    const pb = new PooledBox(i);\n"
        "    const sb = new SubC(i, 5);\n"
        "    const ov = new OverrideC(i);\n"
        "    const arr = new Array(2); arr[0] = v.x; arr[1] = pb.get();\n"
        "    acc += arr[0] + arr[1] + v.y + sb.a + sb.b + ov.custom;\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runPhase3();\n";

    JSValue val = JS_Eval(ctx, script, strlen(script), "<phase3_ic_test>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(val), "Phase-3 JS_Eval threw an exception");
    int32_t res_jit = 0;
    CHECK(JS_ToInt32(ctx, &res_jit, val) == 0, "Phase-3 JS_ToInt32 failed");
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    /* Cross-check exact result against Tier-0 interpreter */
    setenv("QJS_BASELINE_JIT", "0", 1);
    JSRuntime *rt0 = JS_NewRuntime();
    JSContext *ctx0 = JS_NewContext(rt0);
    JSValue val0 = JS_Eval(ctx0, script, strlen(script), "<phase3_ic_ref>", JS_EVAL_TYPE_GLOBAL);
    int32_t res_interp = -1;
    CHECK(!JS_IsException(val0) && JS_ToInt32(ctx0, &res_interp, val0) == 0,
          "Tier-0 ref eval failed");
    JS_FreeValue(ctx0, val0);
    JS_FreeContext(ctx0);
    JS_FreeRuntime(rt0);
    CHECK(res_jit == res_interp, "Phase-3 AArch64 JIT result diverged from Tier-0 interpreter!");
    return 0;
}

/* Suite 8: Phase-4 AArch64 Tier-2 Optimizing Compiler (GPR/FPR RegAlloc, VStack, LICM-1..4, SpecDeopt & OSR) */
static int count_perf_map_substr(const char *path, const char *needle)
{
    FILE *fp = fopen(path, "r");
    if (!fp)
        return -1;
    char line[512];
    int cnt = 0;
    while (fgets(line, (int)sizeof(line), fp)) {
        if (strstr(line, needle) != NULL)
            cnt++;
    }
    fclose(fp);
    return cnt;
}

static int make_temp_perf_map(char *out, size_t cap, const char *tag)
{
    const char *env_tmp = getenv("TMPDIR");
    const char *dirs[4];
    int nd = 0;
    if (env_tmp && env_tmp[0])
        dirs[nd++] = env_tmp;
#ifdef __ANDROID__
    dirs[nd++] = "/data/local/tmp";
#endif
    dirs[nd++] = "/tmp";
    dirs[nd++] = ".";
    for (int i = 0; i < nd; i++) {
        int n = snprintf(out, cap, "%s/qjs_a64_%s_%d_XXXXXX", dirs[i], tag, (int)getpid());
        if (n > 0 && (size_t)n < cap) {
            int fd = mkstemp(out);
            if (fd >= 0) {
                close(fd);
                return 0;
            }
        }
    }
    return -1;
}

static int test_phase4_tier2_optimizer(void)
{
    char map_path[256];
    CHECK(make_temp_perf_map(map_path, sizeof(map_path), "p4") == 0, "mkstemp perf map failed");

    unsetenv("QJS_DISABLE_TIER2");
    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);
    setenv("QJS_JIT_PERF_MAP_PATH", map_path, 1);

    const char *script =
        "function scalarGprLoop(n, seed) {\n"
        "  let a = seed | 0, b = 0x1337, c = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    a = ((a + i) | 0) ^ ((b << 1) | 0);\n"
        "    b = ((b - i) | 0) + (a & 0x7fff);\n"
        "    if (a > b) c = (c + 3) | 0;\n"
        "    else       c = (c + 1) | 0;\n"
        "  }\n"
        "  return ((a ^ b) + c) | 0;\n"
        "}\n"
        "function float64Licm2Loop(n, x0) {\n"
        "  let x = x0 + 0.125;\n"
        "  let y = 1.5;\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    x = x * 0.99921875 + 0.3141592653589793;\n"
        "    y = (y + x) * 0.5001220703125;\n"
        "    if (!(x < y)) acc += x - y;\n"
        "    else          acc += y * 0.25;\n"
        "  }\n"
        "  const nanChk = (NaN < x) || (NaN <= x) || (NaN > x) || (NaN >= x) || (NaN === x) ? 1000 : 0;\n"
        "  return Math.round((acc + nanChk) * 1000);\n"
        "}\n"
        "function objShapeLicm3Loop(pt, n) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    pt.x = (pt.x + 2) | 0;\n"
        "    pt.y = (pt.y + pt.x) | 0;\n"
        "    s = (s + pt.y) | 0;\n"
        "  }\n"
        "  return s;\n"
        "}\n"
        "function fastArrLicm4Loop(arr, out) {\n"
        "  let sum = 0;\n"
        "  let cur = 0;\n"
        "  for (let i = 0; i < arr.length; i++) {\n"
        "    sum += arr[i];\n"
        "  }\n"
        "  for (let i = 0; i < out.length - 1; i++) {\n"
        "    out[cur] = (out[cur] + out[++cur] + sum) | 0;\n"
        "  }\n"
        "  return (sum + out[0] + out[out.length - 2]) | 0;\n"
        "}\n"
        "function overflowDeoptLoop(start, steps) {\n"
        "  let v = start;\n"
        "  for (let i = 0; i < steps; i++) {\n"
        "    v = v + 100000000;\n"
        "  }\n"
        "  return v;\n"
        "}\n"
        "function negZeroDeopt(a, b) {\n"
        "  return Object.is(a * b, -0) && Object.is(-a, -0) ? 77 : 0;\n"
        "}\n"
        "function singleCallOsrLoop(n) {\n"
        "  let acc = 0;\n"
        "  for (let i = 1; i <= n; i++) {\n"
        "    acc = (acc + ((i * 3) ^ (i >> 1))) | 0;\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "function runPhase4Suite() {\n"
        "  let r1 = 0, r2 = 0, r3 = 0, r4 = 0, r5 = 0, r6 = 0;\n"
        "  const dense = [3, 7, 11, 15, 19, 23, 27, 31];\n"
        "  for (let k = 0; k < 16; k++) {\n"
        "    r1 = (r1 + scalarGprLoop(64, k)) | 0;\n"
        "    r2 += float64Licm2Loop(48, k * 0.5);\n"
        "    const pt = (k < 12) ? { x: 1, y: 2 } : { z: 9, x: 1, y: 2 };\n"
        "    r3 = (r3 + objShapeLicm3Loop(pt, 20)) | 0;\n"
        "    const out = [1, 2, 3, 4, 5, 6];\n"
        "    r4 = (r4 + fastArrLicm4Loop(dense, out)) | 0;\n"
        "    r5 += overflowDeoptLoop(k < 8 ? 1000 : 2000000000, 5);\n"
        "    r6 += negZeroDeopt(0, k < 8 ? 5 : -5);\n"
        "  }\n"
        "  const osrRes = singleCallOsrLoop(120000);\n"
        "  return [r1, r2, r3, r4, r5, r6, osrRes].join(',');\n"
        "}\n"
        "runPhase4Suite();\n";

    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "JS_NewRuntime Phase-4 test failed");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "JS_NewContext Phase-4 test failed");
    JSValue val = JS_Eval(ctx, script, strlen(script), "<phase4_t2_test>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(val), "Phase-4 Tier-2 JS_Eval threw an exception");
    const char *s_jit = JS_ToCString(ctx, val);
    CHECK(s_jit != NULL, "Phase-4 JS_ToCString failed");
    char jit_buf[256];
    snprintf(jit_buf, sizeof(jit_buf), "%s", s_jit);
    JS_FreeCString(ctx, s_jit);
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    unsetenv("QJS_JIT_PERF_MAP_PATH");

    /* Verify Tier-2 compilation symbols in perf map (including single-call OSR & overflow NO_SPEC deopt!) */
    CHECK(count_perf_map_substr(map_path, "tjit_T2:scalarGprLoop@") >= 1,
          "scalarGprLoop did not promote to Tier-2");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:float64Licm2Loop@") >= 1,
          "float64Licm2Loop did not promote to Tier-2");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:objShapeLicm3Loop@") >= 2,
          "objShapeLicm3Loop Tier-2 + shape deopt missing");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:fastArrLicm4Loop@") >= 1,
          "fastArrLicm4Loop did not promote to Tier-2");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:overflowDeoptLoop@") >= 2,
          "overflowDeoptLoop Tier-2 + NO_SPEC deopt missing");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:singleCallOsrLoop@") >= 1,
          "singleCallOsrLoop in-loop Tier-1->Tier-2 OSR missing");
    unlink(map_path);

    /* Cross-check exact output string against Tier-0 interpreter */
    setenv("QJS_BASELINE_JIT", "0", 1);
    JSRuntime *rt0 = JS_NewRuntime();
    JSContext *ctx0 = JS_NewContext(rt0);
    JSValue val0 = JS_Eval(ctx0, script, strlen(script), "<phase4_t2_ref>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(val0), "Phase-4 Tier-0 ref threw exception");
    const char *s_ref = JS_ToCString(ctx0, val0);
    CHECK(s_ref != NULL, "Phase-4 Tier-0 JS_ToCString failed");
    int eq = (strcmp(jit_buf, s_ref) == 0);
    if (!eq)
        fprintf(stderr, "Phase-4 mismatch: jit='%s' vs ref='%s'\n", jit_buf, s_ref);
    JS_FreeCString(ctx0, s_ref);
    JS_FreeValue(ctx0, val0);
    JS_FreeContext(ctx0);
    JS_FreeRuntime(rt0);
    CHECK(eq, "Phase-4 Tier-2 output diverged from Tier-0 interpreter!");
    return 0;
}

/* --------------------------------------------------------------------------
 * Suite 9: Phase-5 Native 8-bit RegExp JIT, Tier-2 Inliner (Leaf / Proto
 * Watchpoint / Blueprint Ctor), TypedArray LICM-4, O(1) Switch Jump Table,
 * Object-Literal Pool Stub & Sync Generator for-of Resume Stub
 * -------------------------------------------------------------------------- */
static int test_phase5_rjit_and_inliner(void)
{
    char map_path[256];
    CHECK(make_temp_perf_map(map_path, sizeof(map_path), "p5") == 0, "mkstemp p5 perf map failed");
    unlink(map_path);

    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_JIT_THRESHOLD", "2", 1);
    setenv("QJS_TIER2_THRESHOLD", "6", 1);
    setenv("QJS_JIT_PERF_MAP_PATH", map_path, 1);

    const char *script =
        "function rjitSuite() {\n"
        "  let acc = [];\n"
        "  const reLit = /alpha_[0-9]{2,4}_beta/;\n"
        "  for (let pad = 0; pad < 36; pad++) {\n"
        "    const s = 'x'.repeat(pad) + 'zz_alpha_4096_beta_end';\n"
        "    const m = reLit.exec(s);\n"
        "    if (!m || m.index !== pad + 3 || m[0] !== 'alpha_4096_beta') throw new Error('neon_' + pad);\n"
        "  }\n"
        "  acc.push('neon36');\n"
        "  const reCap = /([a-z]+)-(\\d+)===\\1(?=!)/i;\n"
        "  for (let i = 0; i < 20; i++) {\n"
        "    const m1 = reCap.exec('..FooBar-789===foobar!ok');\n"
        "    const m2 = reCap.exec('..FooBar-789===foobar?no');\n"
        "    if (!m1 || m1[1] !== 'FooBar' || m1[2] !== '789' || m2 !== null) throw new Error('cap');\n"
        "  }\n"
        "  const reNeg = /item(?!_bad)_[a-z]{3}/;\n"
        "  acc.push(reNeg.exec('item_bad_xyz item_okx')[0]);\n"
        "  const reSticky = /tok\\d+/y;\n"
        "  reSticky.lastIndex = 4;\n"
        "  const ms = reSticky.exec('____tok42_tok99');\n"
        "  acc.push(ms ? ms[0] + '@' + reSticky.lastIndex : 'miss');\n"
        "  let dynHits = 0;\n"
        "  for (let i = 0; i < 24; i++) {\n"
        "    const rd = new RegExp('k_[0-9a-f]{3}_v');\n"
        "    if (rd.test('prefix_k_a9f_v_tail')) dynHits++;\n"
        "  }\n"
        "  acc.push(String(dynHits));\n"
        "  return acc.join('|');\n"
        "}\n"
        "function leafAddMul(a, b) { return ((a + b) * 3 - (a ^ b)) | 0; }\n"
        "function leafNegZero(x, y) { return x * y; }\n"
        "function Vec2(x, y) { this.x = x; this.y = y; }\n"
        "Vec2.prototype.dot = function(ox, oy) { return this.x * ox + this.y * oy; };\n"
        "function inlineCallerLoop(v, n, flipVal) {\n"
        "  let s = 0;\n"
        "  for (let i = 1; i <= n; i++) {\n"
        "    s = (s + leafAddMul(i, flipVal)) | 0;\n"
        "    s = (s + v.dot(i, 2)) | 0;\n"
        "  }\n"
        "  const nz = Object.is(leafNegZero(0, -1), -0) ? 10 : 0;\n"
        "  return s + nz;\n"
        "}\n"
        "function bpAndObjLitLoop(n) {\n"
        "  let sum = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    const p = new Vec2(i, i + 3);\n"
        "    const o = { a: p.x, b: p.y, c: i & 7 };\n"
        "    sum = (sum + o.a + o.b + o.c) | 0;\n"
        "  }\n"
        "  return sum;\n"
        "}\n"
        "function typedArrayKernel(u8, u8c, i32, f64) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < i32.length; i++) {\n"
        "    u8[i] = (i * 73 + 19) & 511;\n"
        "    u8c[i] = (i % 5 === 0) ? -17 : ((i % 5 === 1) ? 310 : ((i % 5 === 2) ? 2.5 : ((i % 5 === 3) ? 1.5 : i * 11.25)));\n"
        "    i32[i] = ((u8[i] << 3) - u8c[i] + i) | 0;\n"
        "    f64[i] = i32[i] * 0.5 + 0.125;\n"
        "    s += f64[i] + u8[i] + u8c[i];\n"
        "  }\n"
        "  u8c[0] = NaN;\n"
        "  return Math.round(s * 8) + ':' + u8c[0] + ',' + u8c[1] + ',' + u8c[2] + ',' + u8c[3];\n"
        "}\n"
        "function switchJumpTable(arr) {\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < arr.length; i++) {\n"
        "    const tag = arr[i];\n"
        "    let w = 0;\n"
        "    switch (tag) {\n"
        "      case -1: w = 11; break;\n"
        "      case 0:  w = 13; break;\n"
        "      case 1:  w = 17; break;\n"
        "      case 2:  w = 19; break;\n"
        "      case 3:  w = 23; break;\n"
        "      case 4:  w = 29; break;\n"
        "      case 5:  w = 31; break;\n"
        "      case 6:  w = 37; break;\n"
        "      case 7:  w = 41; break;\n"
        "      default: w = -5; break;\n"
        "    }\n"
        "    acc = (acc * 3 + w) | 0;\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "function* multiYieldGen(limit) {\n"
        "  for (let i = 1; i <= limit; i++) {\n"
        "    yield i * 2;\n"
        "    yield i * 2 + 1;\n"
        "  }\n"
        "}\n"
        "function genForOfLoop(rounds) {\n"
        "  let total = 0;\n"
        "  for (let r = 0; r < rounds; r++) {\n"
        "    for (const v of multiYieldGen(12)) {\n"
        "      total = (total + v) | 0;\n"
        "      if (r % 4 === 3 && v > 15) break;\n"
        "    }\n"
        "  }\n"
        "  return total;\n"
        "}\n"
        "function runPhase5Suite() {\n"
        "  const rj = rjitSuite();\n"
        "  const v = new Vec2(4, 7);\n"
        "  let inl = 0;\n"
        "  for (let k = 0; k < 14; k++) {\n"
        "    inl += inlineCallerLoop(v, 24, k < 11 ? 5 : 2.5);\n"
        "  }\n"
        "  Vec2.prototype.dot = function(ox, oy) { return this.x * ox - this.y * oy; };\n"
        "  for (let k = 0; k < 4; k++) {\n"
        "    inl += Math.round(inlineCallerLoop(v, 10, 3));\n"
        "  }\n"
        "  let bp = 0;\n"
        "  for (let k = 0; k < 14; k++) bp = (bp + bpAndObjLitLoop(32)) | 0;\n"
        "  const u8 = new Uint8Array(32), u8c = new Uint8ClampedArray(32);\n"
        "  const i32 = new Int32Array(32), f64 = new Float64Array(32);\n"
        "  let ta = '';\n"
        "  for (let k = 0; k < 14; k++) ta = typedArrayKernel(u8, u8c, i32, f64);\n"
        "  const swIn = [-1, 0, 1, 2, 3, 4, 5, 6, 7, 99, -0.0, 3.0, 2.5, NaN, '2'];\n"
        "  let sw = 0;\n"
        "  for (let k = 0; k < 14; k++) sw = (sw + switchJumpTable(swIn)) | 0;\n"
        "  const gf = genForOfLoop(16);\n"
        "  class BaseC { constructor(v) { this.v = v; } }\n"
        "  class DerUndef extends BaseC { constructor(v) { super(v); return undefined; } }\n"
        "  class DerObj extends BaseC { constructor(v) { return { v: v + 100 }; } }\n"
        "  class DerNoSuper extends BaseC { constructor() { return undefined; } }\n"
        "  class DerBadPrim extends BaseC { constructor(v) { super(v); return 42; } }\n"
        "  let dc = 0;\n"
        "  for (let k = 0; k < 20; k++) {\n"
        "    dc += new DerUndef(k).v + new DerObj(k).v;\n"
        "    try { new DerNoSuper(); } catch (e) { if (e instanceof ReferenceError) dc += 3; }\n"
        "    try { new DerBadPrim(k); } catch (e) { if (e instanceof TypeError) dc += 7; }\n"
        "  }\n"
        "  return [rj, Math.round(inl * 10), bp, ta, sw, gf, dc].join(' || ');\n"
        "}\n"
        "runPhase5Suite();\n";

    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "JS_NewRuntime Phase-5 test failed");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "JS_NewContext Phase-5 test failed");
    JSValue val = JS_Eval(ctx, script, strlen(script), "<phase5_test>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "Phase-5 exception: %s\n", es ? es : "(null)");
        JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
    }
    CHECK(!JS_IsException(val), "Phase-5 JS_Eval threw an exception");
    const char *s_jit = JS_ToCString(ctx, val);
    CHECK(s_jit != NULL, "Phase-5 JS_ToCString failed");
    char jit_buf[512];
    snprintf(jit_buf, sizeof(jit_buf), "%s", s_jit);
    JS_FreeCString(ctx, s_jit);
    JS_FreeValue(ctx, val);

    /* Cross-realm derived constructor caller_ctx error prototype check */
    JSContext *ctx2 = JS_NewContext(rt);
    CHECK(ctx2 != NULL, "JS_NewContext second realm failed");
    const char *realm2_code =
        "globalThis.BadRet = class extends Object { constructor() { return null; } };\n"
        "globalThis.UninitThis = class extends Object { constructor() {} };\n";
    JSValue r2v = JS_Eval(ctx2, realm2_code, strlen(realm2_code), "<realm2>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(r2v), "realm2 eval failed");
    JS_FreeValue(ctx2, r2v);
    JSValue g2 = JS_GetGlobalObject(ctx2);
    JSValue g1 = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g1, "BadRet2", JS_GetPropertyStr(ctx2, g2, "BadRet"));
    JS_SetPropertyStr(ctx, g1, "UninitThis2", JS_GetPropertyStr(ctx2, g2, "UninitThis"));
    JS_FreeValue(ctx, g1);
    JS_FreeValue(ctx2, g2);
    const char *xrealm_chk =
        "(function() {\n"
        "  let ok = 0;\n"
        "  for (let i = 0; i < 12; i++) {\n"
        "    try { new BadRet2(); } catch (e) { if (e instanceof TypeError) ok++; }\n"
        "    try { new UninitThis2(); } catch (e) { if (e instanceof ReferenceError) ok++; }\n"
        "  }\n"
        "  return ok;\n"
        "})();\n";
    JSValue xrv = JS_Eval(ctx, xrealm_chk, strlen(xrealm_chk), "<xrealm_chk>", JS_EVAL_TYPE_GLOBAL);
    int32_t xr_cnt = 0;
    CHECK(!JS_IsException(xrv) && JS_ToInt32(ctx, &xr_cnt, xrv) == 0 && xr_cnt == 24,
          "Cross-realm derived constructor caller_ctx error realm check failed");
    JS_FreeValue(ctx, xrv);
    JS_FreeContext(ctx2);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    unsetenv("QJS_JIT_PERF_MAP_PATH");

    CHECK(count_perf_map_substr(map_path, "tjit_T2:inlineCallerLoop@") >= 1,
          "inlineCallerLoop Tier-2 promotion missing");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:bpAndObjLitLoop@") >= 1,
          "bpAndObjLitLoop Tier-2 promotion missing");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:typedArrayKernel@") >= 1,
          "typedArrayKernel Tier-2 promotion missing");
    CHECK(count_perf_map_substr(map_path, "tjit_T2:switchJumpTable@") >= 1,
          "switchJumpTable Tier-2 promotion missing");
    unlink(map_path);

    /* Cross-check exact output against Tier-0 interpreter */
    setenv("QJS_BASELINE_JIT", "0", 1);
    JSRuntime *rt0 = JS_NewRuntime();
    JSContext *ctx0 = JS_NewContext(rt0);
    JSValue val0 = JS_Eval(ctx0, script, strlen(script), "<phase5_ref>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(val0), "Phase-5 Tier-0 ref threw exception");
    const char *s_ref = JS_ToCString(ctx0, val0);
    CHECK(s_ref != NULL, "Phase-5 Tier-0 JS_ToCString failed");
    int eq = (strcmp(jit_buf, s_ref) == 0);
    if (!eq)
        fprintf(stderr, "Phase-5 mismatch:\n  jit='%s'\n  ref='%s'\n", jit_buf, s_ref);
    JS_FreeCString(ctx0, s_ref);
    JS_FreeValue(ctx0, val0);
    JS_FreeContext(ctx0);
    JS_FreeRuntime(rt0);
    CHECK(eq, "Phase-5 output diverged from Tier-0 interpreter!");
    return 0;
}

/* Instruction-level NEON TBL.16B 4-Bucket 16-bit UTF-16 Nibble Bitmask Whitebox Test */
static int test_neon_tbl_nibble16_scan(TJitRuntime *jrt)
{
    uint8_t lut[32];
    memset(lut, 0, sizeof(lut));
    const uint16_t m3[4] = {1u << 3, 1u << 3, 1u << 0, 1u << 13};
    const uint16_t m2[4] = {1u << 0, 1u << 0, 1u << 1, 1u << 8};
    const uint16_t m1[4] = {1u << 0, 1u << 1, 1u << 7, 1u << 3};
    const uint16_t m0[4] = {1u << 0, (1u << 0) | (1u << 1), 1u << 15, (1u << 12) | (1u << 13)};
    for (int b = 0; b < 4; b++) {
        for (int n = 0; n < 16; n++) {
            if ((m0[b] >> n) & 1u)
                lut[n] |= (uint8_t)(1u << b);
            if ((m2[b] >> n) & 1u)
                lut[n] |= (uint8_t)(1u << (b + 4));
            if ((m1[b] >> n) & 1u)
                lut[16 + n] |= (uint8_t)(1u << b);
            if ((m3[b] >> n) & 1u)
                lut[16 + n] |= (uint8_t)(1u << (b + 4));
        }
    }

    /* Signature: int64_t scan_nib16(const uint16_t *buf [X0], size_t byte_len [X1], const uint8_t *lut32 [X2]) */
    TJitBuf c;
    tb_init(&c);
    int32_t loop_lbl = tb_new_label(&c);
    int32_t tail_lbl = tb_new_label(&c);
    int32_t tloop_lbl = tb_new_label(&c);
    int32_t hit_lbl = tb_new_label(&c);
    int32_t found_lbl = tb_new_label(&c);
    int32_t miss_lbl = tb_new_label(&c);

    a64_bti_c(&c);
    a64_mov_rr(&c, 1, A64_X14, A64_X0);         /* X14 = start */
    a64_add_rr(&c, 1, A64_X15, A64_X0, A64_X1); /* X15 = end */
    a64_mov_rr(&c, 1, A64_X12, A64_X2);         /* X12 = lut_lo */

    a64_add_ri(&c, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&c, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&c, A64_CC_HI, tail_lbl);

    tb_u32(&c, 0x3DC00000u | (12u << 5) | 0u); /* LDR Q0, [X12] */
    tb_u32(&c, 0x3DC00400u | (12u << 5) | 1u); /* LDR Q1, [X12, #16] */
    a64_mov_ri32(&c, A64_X9, 0x0F);
    tb_u32(&c, 0x4E010C00u | (9u << 5) | 3u); /* DUP V3.16B, W9 */

    tb_bind_label(&c, loop_lbl);
    tb_u32(&c, 0x3DC00000u | (0u << 5) | 2u);              /* LDR Q2, [X0] */
    tb_u32(&c, 0x4E201C00u | (3u << 16) | (2u << 5) | 4u); /* AND V4.16B, V2.16B, V3.16B */
    tb_u32(&c, 0x6F0C0400u | (2u << 5) | 5u);              /* USHR V5.16B, V2.16B, #4 */
    tb_u32(&c, 0x4E000000u | (4u << 16) | (0u << 5) | 6u); /* TBL V6.16B, {V0.16B}, V4.16B */
    tb_u32(&c, 0x4E000000u | (5u << 16) | (1u << 5) | 7u); /* TBL V7.16B, {V1.16B}, V5.16B */
    tb_u32(&c, 0x4E201C00u | (7u << 16) | (6u << 5) | 6u); /* AND V6.16B, V6.16B, V7.16B */
    tb_u32(&c, 0x6F140400u | (6u << 5) | 7u);              /* USHR V7.8H, V6.8H, #12 */
    tb_u32(&c, 0x4E201C00u | (7u << 16) | (6u << 5) | 6u); /* AND V6.16B, V6.16B, V7.16B */
    tb_u32(&c, 0x4E608C00u | (6u << 16) | (6u << 5) | 6u); /* CMTST V6.8H, V6.8H, V6.8H */
    tb_u32(&c, 0x0F0C8400u | (6u << 5) | 6u);              /* SHRN V6.8B, V6.8H, #4 */
    a64_fmov_xd(&c, A64_X9, A64_D6);
    a64_cbnz_lbl(&c, 1, A64_X9, hit_lbl);
    a64_add_ri(&c, 1, A64_X0, A64_X0, 16);
    a64_add_ri(&c, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&c, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&c, A64_CC_LS, loop_lbl);

    tb_bind_label(&c, tail_lbl);
    a64_add_ri(&c, 1, A64_X13, A64_X12, 16);
    tb_bind_label(&c, tloop_lbl);
    a64_cmp_rr(&c, 1, A64_X0, A64_X15);
    a64_b_cond_lbl(&c, A64_CC_HS, miss_lbl);
    a64_ldrh(&c, A64_X9, A64_X0, 0);
    tb_u32(&c, 0x53000D2Au); /* UBFX W10, W9, #0, #4 */
    tb_u32(&c, 0x386A698Au); /* LDRB W10, [X12, X10] */
    tb_u32(&c, 0x53041D2Bu); /* UBFX W11, W9, #4, #4 */
    tb_u32(&c, 0x386B69ABu); /* LDRB W11, [X13, X11] */
    a64_and_rr(&c, 0, A64_X10, A64_X10, A64_X11);
    tb_u32(&c, 0x53082D2Bu); /* UBFX W11, W9, #8, #4 */
    tb_u32(&c, 0x386B698Bu); /* LDRB W11, [X12, X11] */
    a64_lsr_ri(&c, 0, A64_X9, A64_X9, 12);
    tb_u32(&c, 0x386969A9u); /* LDRB W9, [X13, X9] */
    a64_and_rr(&c, 0, A64_X9, A64_X11, A64_X9);
    a64_lsr_ri(&c, 0, A64_X9, A64_X9, 4);
    a64_and_rr(&c, 0, A64_X10, A64_X10, A64_X9);
    a64_cbnz_lbl(&c, 0, A64_X10, found_lbl);
    a64_add_ri(&c, 1, A64_X0, A64_X0, 2);
    a64_b_lbl(&c, tloop_lbl);

    tb_bind_label(&c, hit_lbl);
    tb_u32(&c, 0xDAC00129u); /* RBIT X9, X9 */
    tb_u32(&c, 0xDAC01129u); /* CLZ  X9, X9 */
    a64_lsr_ri(&c, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&c, 1, A64_X0, A64_X0, A64_X9);

    tb_bind_label(&c, found_lbl);
    a64_sub_rr(&c, 1, A64_X0, A64_X0, A64_X14);
    a64_ret(&c);

    tb_bind_label(&c, miss_lbl);
    a64_mov_ri64(&c, A64_X0, (uint64_t)-1LL);
    a64_ret(&c);

    typedef int64_t (*ScanNib16Fn)(const uint16_t *, size_t, const uint8_t *);
    ScanNib16Fn fn = (ScanNib16Fn)(uintptr_t)publish_aarch64_buf(jrt, &c, 0);
    tb_free(&c);
    CHECK(fn != NULL, "NEON TBL.16B nibble16 publish");

    const uint16_t targets[4] = {0x3000u, 0x3011u, 0x017Fu, 0xD83Du};
    const uint16_t decoys[4] = {0x3002u, 0x3021u, 0x016Fu, 0xD82Du};
    uint16_t buf[64];
    for (int t = 0; t < 4; t++) {
        for (int pos = 0; pos < 42; pos++) {
            for (int i = 0; i < 56; i++)
                buf[i] = decoys[(i + t) & 3];
            buf[pos] = targets[t];
            int64_t got = fn(buf + 1, 46 * 2, lut);
            int64_t exp = (pos >= 1 && pos < 47) ? (int64_t)((pos - 1) * 2) : -1;
            CHECK(got == exp, "NEON TBL.16B 4-bucket 16-bit nibble exact UTF-16 byte offset");
        }
    }
    return 0;
}

/* Suite 9c: NEON TBL.16B + CMTST.16B 8-Bucket 8-bit Nibble Bitmask & SUB.16B+CMHS.16B Byte-Range Whitebox */
static int test_neon_tbl_nibble8_and_cmhs_scan(TJitRuntime *jrt)
{
    const uint8_t targets[8] = {0x09u, 0x20u, 0x3Bu, 0x47u, 0x7Bu, 0xA0u, 0xC9u, 0xF1u};
    const uint8_t decoys[8] = {0x00u, 0x29u, 0x37u, 0x4Bu, 0x71u, 0xA9u, 0xC0u, 0xFBu};
    uint8_t lut[32];
    memset(lut, 0, sizeof(lut));
    for (int b = 0; b < 8; b++) {
        uint8_t bit = (uint8_t)(1u << b);
        lut[targets[b] & 15u] |= bit;
        lut[16u + (targets[b] >> 4)] |= bit;
    }

    TJitBuf jb;
    tb_init(&jb);
    int32_t loop_lbl = tb_new_label(&jb);
    int32_t tail_lbl = tb_new_label(&jb);
    int32_t tloop_lbl = tb_new_label(&jb);
    int32_t hit_lbl = tb_new_label(&jb);
    int32_t found_lbl = tb_new_label(&jb);
    int32_t miss_lbl = tb_new_label(&jb);

    a64_bti_c(&jb);
    a64_mov_rr(&jb, 1, A64_X14, A64_X0);         /* base */
    a64_add_rr(&jb, 1, A64_X15, A64_X0, A64_X1); /* end */
    a64_mov_rr(&jb, 1, A64_X12, A64_X2);         /* lut */

    a64_add_ri(&jb, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&jb, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&jb, A64_CC_HI, tail_lbl);

    tb_u32(&jb, 0x3DC00000u | (12u << 5) | 0u); /* LDR Q0, [X12] */
    tb_u32(&jb, 0x3DC00400u | (12u << 5) | 1u); /* LDR Q1, [X12, #16] */
    a64_mov_ri32(&jb, A64_X9, 0x0F);
    tb_u32(&jb, 0x4E010C00u | (9u << 5) | 3u); /* DUP V3.16B, W9 */

    tb_bind_label(&jb, loop_lbl);
    tb_u32(&jb, 0x3DC00000u | (0u << 5) | 2u);              /* LDR Q2, [X0] */
    tb_u32(&jb, 0x4E201C00u | (3u << 16) | (2u << 5) | 4u); /* AND V4.16B, V2.16B, V3.16B */
    tb_u32(&jb, 0x6F0C0400u | (2u << 5) | 5u);              /* USHR V5.16B, V2.16B, #4 */
    tb_u32(&jb, 0x4E000000u | (4u << 16) | (0u << 5) | 6u); /* TBL V6.16B, {V0.16B}, V4.16B */
    tb_u32(&jb, 0x4E000000u | (5u << 16) | (1u << 5) | 7u); /* TBL V7.16B, {V1.16B}, V5.16B */
    tb_u32(&jb, 0x4E201C00u | (7u << 16) | (6u << 5) | 6u); /* AND V6.16B, V6.16B, V7.16B */
    tb_u32(&jb, 0x4E208C00u | (6u << 16) | (6u << 5) | 6u); /* CMTST V6.16B, V6.16B, V6.16B */
    tb_u32(&jb, 0x0F0C8400u | (6u << 5) | 6u);              /* SHRN V6.8B, V6.8H, #4 */
    a64_fmov_xd(&jb, A64_X9, A64_D6);
    a64_cbnz_lbl(&jb, 1, A64_X9, hit_lbl);
    a64_add_ri(&jb, 1, A64_X0, A64_X0, 16);
    a64_add_ri(&jb, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&jb, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&jb, A64_CC_LS, loop_lbl);

    tb_bind_label(&jb, tail_lbl);
    a64_add_ri(&jb, 1, A64_X13, A64_X12, 16);
    tb_bind_label(&jb, tloop_lbl);
    a64_cmp_rr(&jb, 1, A64_X0, A64_X15);
    a64_b_cond_lbl(&jb, A64_CC_HS, miss_lbl);
    a64_ldrb(&jb, A64_X9, A64_X0, 0);
    tb_u32(&jb, 0x53000C00u | (9u << 5) | 10u);                /* UBFX W10, W9, #0, #4 */
    tb_u32(&jb, 0x38606800u | (10u << 16) | (12u << 5) | 10u); /* LDRB W10, [X12, X10] */
    a64_lsr_ri(&jb, 0, A64_X9, A64_X9, 4);
    tb_u32(&jb, 0x38606800u | (9u << 16) | (13u << 5) | 9u); /* LDRB W9, [X13, X9] */
    a64_and_rr(&jb, 0, A64_X10, A64_X10, A64_X9);
    a64_cbnz_lbl(&jb, 0, A64_X10, found_lbl);
    a64_add_ri(&jb, 1, A64_X0, A64_X0, 1);
    a64_b_lbl(&jb, tloop_lbl);

    tb_bind_label(&jb, hit_lbl);
    tb_u32(&jb, 0xDAC00000u | (9u << 5) | 9u); /* RBIT X9, X9 */
    tb_u32(&jb, 0xDAC01000u | (9u << 5) | 9u); /* CLZ X9, X9 */
    a64_lsr_ri(&jb, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&jb, 1, A64_X0, A64_X0, A64_X9);

    tb_bind_label(&jb, found_lbl);
    a64_sub_rr(&jb, 1, A64_X0, A64_X0, A64_X14);
    a64_ret(&jb);

    tb_bind_label(&jb, miss_lbl);
    a64_mov_ri64(&jb, A64_X0, (uint64_t)-1LL);
    a64_ret(&jb);

    typedef int64_t (*ScanNib8Fn)(const uint8_t *, size_t, const uint8_t *);
    ScanNib8Fn fn8 = (ScanNib8Fn)(uintptr_t)publish_aarch64_buf(jrt, &jb, 0);
    tb_free(&jb);
    CHECK(fn8 != NULL, "neon tbl nibble8 publish");

    uint8_t buf[96];
    for (int t = 0; t < 8; t++) {
        for (int pos = 0; pos < 60; pos++) {
            for (int i = 0; i < 72; i++)
                buf[i] = decoys[(i + t) & 7];
            buf[pos] = targets[t];
            int64_t got = fn8(buf + 3, 51, lut);
            int64_t exp = (pos >= 3 && pos < 54) ? (int64_t)(pos - 3) : -1;
            CHECK(got == exp, "NEON TBL.16B 8-bucket 8-bit nibble exact byte offset");
        }
    }

    /* Also test NEON SUB.16B (0x6E208400) + CMHS.16B (0x6E203C00) unsigned byte range ([0xC0..0xF6]) */
    TJitBuf rb;
    tb_init(&rb);
    int32_t r_loop = tb_new_label(&rb), r_hit = tb_new_label(&rb), r_miss = tb_new_label(&rb);
    a64_bti_c(&rb);
    a64_mov_rr(&rb, 1, A64_X14, A64_X0);
    a64_add_rr(&rb, 1, A64_X15, A64_X0, A64_X1);
    a64_mov_ri32(&rb, A64_X9, 0xC0);
    tb_u32(&rb, 0x4E010C00u | (9u << 5) | 0u); /* DUP V0.16B, W9 */
    a64_mov_ri32(&rb, A64_X9, 0x36);           /* 0xF6 - 0xC0 */
    tb_u32(&rb, 0x4E010C00u | (9u << 5) | 1u); /* DUP V1.16B, W9 */
    tb_bind_label(&rb, r_loop);
    a64_cmp_rr(&rb, 1, A64_X0, A64_X15);
    a64_b_cond_lbl(&rb, A64_CC_HS, r_miss);
    tb_u32(&rb, 0x3DC00000u | (0u << 5) | 4u);              /* LDR Q4, [X0] */
    tb_u32(&rb, 0x6E208400u | (0u << 16) | (4u << 5) | 5u); /* SUB V5.16B, V4.16B, V0.16B */
    tb_u32(&rb, 0x6E203C00u | (5u << 16) | (1u << 5) | 5u); /* CMHS V5.16B, V1.16B, V5.16B */
    tb_u32(&rb, 0x0F0C8400u | (5u << 5) | 5u);              /* SHRN V5.8B, V5.8H, #4 */
    a64_fmov_xd(&rb, A64_X9, A64_D5);
    a64_cbnz_lbl(&rb, 1, A64_X9, r_hit);
    a64_add_ri(&rb, 1, A64_X0, A64_X0, 16);
    a64_b_lbl(&rb, r_loop);
    tb_bind_label(&rb, r_hit);
    tb_u32(&rb, 0xDAC00000u | (9u << 5) | 9u);
    tb_u32(&rb, 0xDAC01000u | (9u << 5) | 9u);
    a64_lsr_ri(&rb, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&rb, 1, A64_X0, A64_X0, A64_X9);
    a64_sub_rr(&rb, 1, A64_X0, A64_X0, A64_X14);
    a64_ret(&rb);
    tb_bind_label(&rb, r_miss);
    a64_mov_ri64(&rb, A64_X0, (uint64_t)-1LL);
    a64_ret(&rb);
    typedef int64_t (*ScanRng8Fn)(const uint8_t *, size_t);
    ScanRng8Fn rfn = (ScanRng8Fn)(uintptr_t)publish_aarch64_buf(jrt, &rb, 0);
    tb_free(&rb);
    CHECK(rfn != NULL, "neon sub.16b/cmhs.16b publish");
    for (int pos = 0; pos < 48; pos++) {
        for (int i = 0; i < 64; i++)
            buf[i] = (i & 1) ? 0xBFu : 0xF7u;
        buf[pos] = (pos & 1) ? 0xC0u : 0xF6u;
        CHECK(rfn(buf, 48) == pos, "NEON SUB.16B+CMHS.16B exact unsigned byte range boundary");
    }
    return 0;
}

/* Suite 9c: AArch64 NEON 16B/cycle greedy quantifier stop-offset kernels (MVN.16B, CMEQ #0 & V16..V24 volatile safety) */
static int test_neon_greedy_quant_stop_offsets(TJitRuntime *jrt)
{
    /* 1. 8-bit \w+ ([0-9], '_', [a-z]|0x20) using V16..V24 + MVN V1.16B (0x6E205821) */
    TJitBuf qb8;
    tb_init(&qb8);
    int32_t vloop8 = tb_new_label(&qb8), qtail8 = tb_new_label(&qb8);
    int32_t vstop8 = tb_new_label(&qb8), qdone8 = tb_new_label(&qb8), adv8 = tb_new_label(&qb8);

    a64_bti_c(&qb8);
    a64_mov_rr(&qb8, 1, A64_X14, A64_X0);
    a64_add_rr(&qb8, 1, A64_X15, A64_X0, A64_X1);

    a64_add_ri(&qb8, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&qb8, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&qb8, A64_CC_HI, qtail8);

    a64_mov_ri32(&qb8, A64_X9, 0x30);
    tb_u32(&qb8, 0x4E010C00u | (9u << 5) | 16u);
    a64_mov_ri32(&qb8, A64_X9, 0x09);
    tb_u32(&qb8, 0x4E010C00u | (9u << 5) | 17u);
    a64_mov_ri32(&qb8, A64_X9, 0x5F);
    tb_u32(&qb8, 0x4E010C00u | (9u << 5) | 18u);
    a64_mov_ri32(&qb8, A64_X9, 0x61);
    tb_u32(&qb8, 0x4E010C00u | (9u << 5) | 20u);
    a64_mov_ri32(&qb8, A64_X9, 0x19);
    tb_u32(&qb8, 0x4E010C00u | (9u << 5) | 21u);
    a64_mov_ri32(&qb8, A64_X9, 0x20);
    tb_u32(&qb8, 0x4E010C00u | (9u << 5) | 24u);

    tb_bind_label(&qb8, vloop8);
    tb_u32(&qb8, 0x3DC00000u | (0u << 5) | 0u);               /* LDR Q0, [X0] */
    tb_u32(&qb8, 0x6E208400u | (16u << 16) | (0u << 5) | 1u); /* SUB V1.16B, V0.16B, V16.16B */
    tb_u32(&qb8, 0x6E203C00u | (1u << 16) | (17u << 5) | 1u); /* CMHS V1.16B, V17.16B, V1.16B */
    tb_u32(&qb8, 0x6E208C00u | (18u << 16) | (0u << 5) | 2u); /* CMEQ V2.16B, V0.16B, V18.16B */
    tb_u32(&qb8, 0x4EA01C00u | (2u << 16) | (1u << 5) | 1u);  /* ORR V1.16B, V1.16B, V2.16B */
    tb_u32(&qb8, 0x4EA01C00u | (24u << 16) | (0u << 5) | 2u); /* ORR V2.16B, V0.16B, V24.16B */
    tb_u32(&qb8, 0x6E208400u | (20u << 16) | (2u << 5) | 2u); /* SUB V2.16B, V2.16B, V20.16B */
    tb_u32(&qb8, 0x6E203C00u | (2u << 16) | (21u << 5) | 2u); /* CMHS V2.16B, V21.16B, V2.16B */
    tb_u32(&qb8, 0x4EA01C00u | (2u << 16) | (1u << 5) | 1u);  /* ORR V1.16B, V1.16B, V2.16B */
    tb_u32(&qb8, 0x6E205800u | (1u << 5) | 1u);               /* MVN V1.16B, V1.16B */
    tb_u32(&qb8, 0x0F0C8400u | (1u << 5) | 1u);               /* SHRN V1.8B, V1.8H, #4 */
    a64_fmov_xd(&qb8, A64_X9, A64_D1);
    a64_cbnz_lbl(&qb8, 1, A64_X9, vstop8);
    a64_add_ri(&qb8, 1, A64_X0, A64_X0, 16);
    a64_add_ri(&qb8, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&qb8, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&qb8, A64_CC_LS, vloop8);

    tb_bind_label(&qb8, qtail8);
    a64_cmp_rr(&qb8, 1, A64_X0, A64_X15);
    a64_b_cond_lbl(&qb8, A64_CC_HS, qdone8);
    a64_ldrb(&qb8, A64_X9, A64_X0, 0);
    a64_cmp_ri(&qb8, 0, A64_X9, '_');
    a64_b_cond_lbl(&qb8, A64_CC_EQ, adv8);
    a64_sub_ri(&qb8, 0, A64_X10, A64_X9, '0');
    a64_cmp_ri(&qb8, 0, A64_X10, 9);
    a64_b_cond_lbl(&qb8, A64_CC_LS, adv8);
    a64_mov_ri32(&qb8, A64_X10, 0x20);
    a64_orr_rr(&qb8, 0, A64_X10, A64_X9, A64_X10);
    a64_sub_ri(&qb8, 0, A64_X10, A64_X10, 'a');
    a64_cmp_ri(&qb8, 0, A64_X10, 25);
    a64_b_cond_lbl(&qb8, A64_CC_HI, qdone8);
    tb_bind_label(&qb8, adv8);
    a64_add_ri(&qb8, 1, A64_X0, A64_X0, 1);
    a64_b_lbl(&qb8, qtail8);

    tb_bind_label(&qb8, vstop8);
    tb_u32(&qb8, 0xDAC00000u | (9u << 5) | 9u);
    tb_u32(&qb8, 0xDAC01000u | (9u << 5) | 9u);
    a64_lsr_ri(&qb8, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&qb8, 1, A64_X0, A64_X0, A64_X9);

    tb_bind_label(&qb8, qdone8);
    a64_sub_rr(&qb8, 1, A64_X0, A64_X0, A64_X14);
    a64_ret(&qb8);

    typedef int64_t (*Quant8Fn)(const uint8_t *, size_t);
    Quant8Fn qfn8 = (Quant8Fn)(uintptr_t)publish_aarch64_buf(jrt, &qb8, 0);
    tb_free(&qb8);
    CHECK(qfn8 != NULL, "neon greedy quant8 publish");

    static const uint8_t word_chars[8] = {'a', 'Z', '0', '9', '_', 'm', 'Q', '5'};
    static const uint8_t stop_chars[6] = {' ', '-', '/', '@', '`', '{'};
    uint8_t b8[80];
    for (int s = 0; s < 6; s++) {
        for (int run = 0; run <= 52; run++) {
            for (int i = 0; i < 64; i++)
                b8[i] = word_chars[(i + s) & 7];
            if (run < 52)
                b8[3 + run] = stop_chars[s];
            int64_t got = qfn8(b8 + 3, 52);
            CHECK(got == run, "NEON 8-bit \\w+ MVN.16B greedy quantifier exact stop length");
        }
    }

    /* 2. 16-bit CMEQ Vd.8H, Vn.8H, #0 (0x4E609800) positive 4-bucket nibble stop-offset verification */
    uint8_t lut16[32];
    memset(lut16, 0, sizeof(lut16));
    /* Bucket 0: 0x3000 (Ideographic space), Bucket 1: 0x0020 (ASCII space) */
    lut16[0] |= 0x11u;
    lut16[16 + 0] |= 0x01u;
    lut16[16 + 3] |= 0x10u;
    lut16[0] |= 0x22u;
    lut16[16 + 2] |= 0x02u;
    lut16[16 + 0] |= 0x20u;

    TJitBuf qb16;
    tb_init(&qb16);
    int32_t vloop16 = tb_new_label(&qb16), qtail16 = tb_new_label(&qb16);
    int32_t vstop16 = tb_new_label(&qb16), qdone16 = tb_new_label(&qb16),
            adv16 = tb_new_label(&qb16);

    a64_bti_c(&qb16);
    a64_mov_rr(&qb16, 1, A64_X14, A64_X0);
    a64_add_rr(&qb16, 1, A64_X15, A64_X0, A64_X1);
    a64_mov_rr(&qb16, 1, A64_X12, A64_X2);

    a64_add_ri(&qb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&qb16, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&qb16, A64_CC_HI, qtail16);

    tb_u32(&qb16, 0x3DC00000u | (12u << 5) | 0u);
    tb_u32(&qb16, 0x3DC00400u | (12u << 5) | 1u);
    a64_mov_ri32(&qb16, A64_X9, 0x0F);
    tb_u32(&qb16, 0x4E010C00u | (9u << 5) | 3u);

    tb_bind_label(&qb16, vloop16);
    tb_u32(&qb16, 0x3DC00000u | (0u << 5) | 2u);
    tb_u32(&qb16, 0x4E201C00u | (3u << 16) | (2u << 5) | 4u);
    tb_u32(&qb16, 0x6F0C0400u | (2u << 5) | 5u);
    tb_u32(&qb16, 0x4E000000u | (4u << 16) | (0u << 5) | 6u);
    tb_u32(&qb16, 0x4E000000u | (5u << 16) | (1u << 5) | 7u);
    tb_u32(&qb16, 0x4E201C00u | (7u << 16) | (6u << 5) | 6u);
    tb_u32(&qb16, 0x6F140400u | (6u << 5) | 7u);
    tb_u32(&qb16, 0x4E201C00u | (7u << 16) | (6u << 5) | 6u);
    tb_u32(&qb16, 0x4E609800u | (6u << 5) | 6u); /* CMEQ V6.8H, V6.8H, #0 */
    tb_u32(&qb16, 0x0F0C8400u | (6u << 5) | 6u);
    a64_fmov_xd(&qb16, A64_X9, A64_D6);
    a64_cbnz_lbl(&qb16, 1, A64_X9, vstop16);
    a64_add_ri(&qb16, 1, A64_X0, A64_X0, 16);
    a64_add_ri(&qb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&qb16, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&qb16, A64_CC_LS, vloop16);

    tb_bind_label(&qb16, qtail16);
    a64_cmp_rr(&qb16, 1, A64_X0, A64_X15);
    a64_b_cond_lbl(&qb16, A64_CC_HS, qdone16);
    a64_ldrh(&qb16, A64_X9, A64_X0, 0);
    a64_cmp_ri(&qb16, 0, A64_X9, 0x0020);
    a64_b_cond_lbl(&qb16, A64_CC_EQ, adv16);
    a64_cmp_ri(&qb16, 0, A64_X9, 0x3000);
    a64_b_cond_lbl(&qb16, A64_CC_NE, qdone16);
    tb_bind_label(&qb16, adv16);
    a64_add_ri(&qb16, 1, A64_X0, A64_X0, 2);
    a64_b_lbl(&qb16, qtail16);

    tb_bind_label(&qb16, vstop16);
    tb_u32(&qb16, 0xDAC00000u | (9u << 5) | 9u);
    tb_u32(&qb16, 0xDAC01000u | (9u << 5) | 9u);
    a64_lsr_ri(&qb16, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&qb16, 1, A64_X0, A64_X0, A64_X9);

    tb_bind_label(&qb16, qdone16);
    a64_sub_rr(&qb16, 1, A64_X0, A64_X0, A64_X14);
    a64_ret(&qb16);

    typedef int64_t (*Quant16NibFn)(const uint16_t *, size_t, const uint8_t *);
    Quant16NibFn qfn16 = (Quant16NibFn)(uintptr_t)publish_aarch64_buf(jrt, &qb16, 0);
    tb_free(&qb16);
    CHECK(qfn16 != NULL, "neon greedy quant16 cmeq0 publish");

    uint16_t b16[64];
    const uint16_t stop16[4] = {0x3001u, 0x0021u, 0x3020u, 0x4E00u};
    for (int t = 0; t < 4; t++) {
        for (int run = 0; run <= 38; run++) {
            for (int i = 0; i < 48; i++)
                b16[i] = (i & 1) ? 0x3000u : 0x0020u;
            if (run < 38)
                b16[1 + run] = stop16[t];
            int64_t got = qfn16(b16 + 1, 38 * 2, lut16);
            CHECK(got == (int64_t)(run * 2),
                  "NEON 16-bit CMEQ.8H #0 greedy quantifier exact 2*k stop offset");
        }
    }
    return 0;
}

/* Suite 9d: AArch64 NEON 16B/cycle Clamped Bounded Greedy Quantifier (vec_loop + vec_clamped + CSEL HI) */
static int test_neon_bounded_clamped_quant_stop_offsets(TJitRuntime *jrt)
{
    /* 16-bit [一-鿿]{0,cap_units} (X0=buf, X1=buf_bytes, X2=cap_bytes): returns min(cjk_bytes, buf_bytes, cap_bytes) */
    TJitBuf cb16;
    tb_init(&cb16);
    int32_t vloop = tb_new_label(&cb16), vclamped = tb_new_label(&cb16);
    int32_t qtail = tb_new_label(&cb16), vstop = tb_new_label(&cb16), qdone = tb_new_label(&cb16);

    a64_bti_c(&cb16);
    a64_mov_rr(&cb16, 1, A64_X13, A64_X0);         /* start */
    a64_add_rr(&cb16, 1, A64_X15, A64_X0, A64_X1); /* cbuf_end */
    a64_cmp_rr(&cb16, 1, A64_X1, A64_X2);
    a64_csel(&cb16, 1, A64_X9, A64_X2, A64_X1, A64_CC_HI);
    a64_add_rr(&cb16, 1, A64_X14, A64_X0, A64_X9); /* scan_end */

    a64_add_ri(&cb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&cb16, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&cb16, A64_CC_HI, qtail);
    a64_add_ri(&cb16, 1, A64_X9, A64_X0, 8);
    a64_cmp_rr(&cb16, 1, A64_X9, A64_X14);
    a64_b_cond_lbl(&cb16, A64_CC_HI, qtail);

    a64_mov_ri32(&cb16, A64_X9, 0x4E00);
    tb_u32(&cb16, 0x4E020C00u | (9u << 5) | 16u);
    a64_mov_ri32(&cb16, A64_X9, 0x9FFF - 0x4E00);
    tb_u32(&cb16, 0x4E020C00u | (9u << 5) | 17u);

    a64_add_ri(&cb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&cb16, 1, A64_X9, A64_X14);
    a64_b_cond_lbl(&cb16, A64_CC_HI, vclamped);

    tb_bind_label(&cb16, vloop);
    tb_u32(&cb16, 0x3DC00000u | (0u << 5) | 0u);               /* LDR Q0, [X0] */
    tb_u32(&cb16, 0x6E608400u | (16u << 16) | (0u << 5) | 1u); /* SUB V1.8H, V0.8H, V16.8H */
    tb_u32(&cb16, 0x6E603C00u | (1u << 16) | (17u << 5) | 1u); /* CMHS V1.8H, V17.8H, V1.8H */
    tb_u32(&cb16, 0x6E205800u | (1u << 5) | 1u);               /* MVN V1.16B, V1.16B */
    tb_u32(&cb16, 0x0F0C8400u | (1u << 5) | 1u);               /* SHRN V1.8B, V1.8H, #4 */
    a64_fmov_xd(&cb16, A64_X9, A64_D1);
    a64_cbnz_lbl(&cb16, 1, A64_X9, vstop);
    a64_add_ri(&cb16, 1, A64_X0, A64_X0, 16);
    a64_add_ri(&cb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&cb16, 1, A64_X9, A64_X14);
    a64_b_cond_lbl(&cb16, A64_CC_LS, vloop);

    a64_cmp_rr(&cb16, 1, A64_X0, A64_X14);
    a64_b_cond_lbl(&cb16, A64_CC_HS, qdone);
    a64_add_ri(&cb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&cb16, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&cb16, A64_CC_HI, qtail);

    tb_bind_label(&cb16, vclamped);
    tb_u32(&cb16, 0x3DC00000u | (0u << 5) | 0u);
    tb_u32(&cb16, 0x6E608400u | (16u << 16) | (0u << 5) | 1u);
    tb_u32(&cb16, 0x6E603C00u | (1u << 16) | (17u << 5) | 1u);
    tb_u32(&cb16, 0x6E205800u | (1u << 5) | 1u);
    tb_u32(&cb16, 0x0F0C8400u | (1u << 5) | 1u);
    a64_fmov_xd(&cb16, A64_X9, A64_D1);
    a64_cbnz_lbl(&cb16, 1, A64_X9, vstop);
    a64_mov_rr(&cb16, 1, A64_X0, A64_X14);
    a64_b_lbl(&cb16, qdone);

    tb_bind_label(&cb16, qtail);
    a64_cmp_rr(&cb16, 1, A64_X0, A64_X14);
    a64_b_cond_lbl(&cb16, A64_CC_HS, qdone);
    a64_ldrh(&cb16, A64_X9, A64_X0, 0);
    a64_mov_ri32(&cb16, A64_X10, 0x4E00);
    a64_sub_rr(&cb16, 0, A64_X10, A64_X9, A64_X10);
    a64_mov_ri32(&cb16, A64_X11, 0x9FFF - 0x4E00);
    a64_cmp_rr(&cb16, 0, A64_X10, A64_X11);
    a64_b_cond_lbl(&cb16, A64_CC_HI, qdone);
    a64_add_ri(&cb16, 1, A64_X0, A64_X0, 2);
    a64_b_lbl(&cb16, qtail);

    tb_bind_label(&cb16, vstop);
    tb_u32(&cb16, 0xDAC00000u | (9u << 5) | 9u);
    tb_u32(&cb16, 0xDAC01000u | (9u << 5) | 9u);
    a64_lsr_ri(&cb16, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&cb16, 1, A64_X0, A64_X0, A64_X9);
    a64_cmp_rr(&cb16, 1, A64_X0, A64_X14);
    a64_csel(&cb16, 1, A64_X0, A64_X14, A64_X0, A64_CC_HI);

    tb_bind_label(&cb16, qdone);
    a64_sub_rr(&cb16, 1, A64_X0, A64_X0, A64_X13);
    a64_ret(&cb16);

    typedef int64_t (*ClampedQuant16Fn)(const uint16_t *, size_t, size_t);
    ClampedQuant16Fn cfn16 = (ClampedQuant16Fn)(uintptr_t)publish_aarch64_buf(jrt, &cb16, 0);
    tb_free(&cb16);
    CHECK(cfn16 != NULL, "neon clamped quant16 publish");

    static const size_t caps16[7] = {2, 5, 7, 8, 13, 16, 25};
    static const uint16_t cjk_u16[4] = {0x4E00u, 0x4E2Du, 0x6587u, 0x9FFFu};
    static const uint16_t stop_u16[4] = {0x4DFFu, 0xA000u, 0x003Au, 0xD83Du};
    uint16_t u16b[64];
    for (int ci = 0; ci < 7; ci++) {
        size_t cap_u = caps16[ci];
        for (size_t ulen = 6; ulen <= 34; ulen += 14) {
            for (size_t run = 0; run <= ulen; run++) {
                for (int i = 0; i < 48; i++)
                    u16b[i] = cjk_u16[i & 3];
                if (run < ulen)
                    u16b[1 + run] = stop_u16[run & 3];
                int64_t got = cfn16(u16b + 1, ulen * 2, cap_u * 2);
                int64_t exp = (int64_t)(((run < cap_u) ? run : cap_u) * 2);
                CHECK(
                    got == exp,
                    "NEON 16-bit clamped CJK greedy quantifier exact vec_clamped + CSEL stop offset");
            }
        }
    }
    return 0;
}

/* Suite 9e: AArch64 NEON 8H 16B/cycle Lookahead-Terminator Lazy `.*?】` (~S_cont = {\n, \r, 0x2028..0x2029, 0x3011}) */
static int test_neon_lazy_terminator_quant_stop_offsets(TJitRuntime *jrt)
{
    TJitBuf lb16;
    tb_init(&lb16);
    int32_t vloop = tb_new_label(&lb16), qtail = tb_new_label(&lb16);
    int32_t vstop = tb_new_label(&lb16), lhit = tb_new_label(&lb16), lfail = tb_new_label(&lb16);

    a64_bti_c(&lb16);
    a64_mov_rr(&lb16, 1, A64_X13, A64_X0);
    a64_add_rr(&lb16, 1, A64_X15, A64_X0, A64_X1);

    a64_add_ri(&lb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&lb16, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&lb16, A64_CC_HI, qtail);

    a64_mov_ri32(&lb16, A64_X9, 0x000A);
    tb_u32(&lb16, 0x4E020C00u | (9u << 5) | 16u);
    a64_mov_ri32(&lb16, A64_X9, 0x000D);
    tb_u32(&lb16, 0x4E020C00u | (9u << 5) | 18u);
    a64_mov_ri32(&lb16, A64_X9, 0x2028);
    tb_u32(&lb16, 0x4E020C00u | (9u << 5) | 20u);
    a64_mov_ri32(&lb16, A64_X9, 0x0001);
    tb_u32(&lb16, 0x4E020C00u | (9u << 5) | 21u);
    a64_mov_ri32(&lb16, A64_X9, 0x3011);
    tb_u32(&lb16, 0x4E020C00u | (9u << 5) | 22u);

    tb_bind_label(&lb16, vloop);
    tb_u32(&lb16, 0x3DC00000u | (0u << 5) | 0u);
    tb_u32(&lb16, 0x6E608C00u | (16u << 16) | (0u << 5) | 1u);
    tb_u32(&lb16, 0x6E608C00u | (18u << 16) | (0u << 5) | 2u);
    tb_u32(&lb16, 0x4EA01C00u | (2u << 16) | (1u << 5) | 1u);
    tb_u32(&lb16, 0x6E608400u | (20u << 16) | (0u << 5) | 2u);
    tb_u32(&lb16, 0x6E603C00u | (2u << 16) | (21u << 5) | 2u);
    tb_u32(&lb16, 0x4EA01C00u | (2u << 16) | (1u << 5) | 1u);
    tb_u32(&lb16, 0x6E608C00u | (22u << 16) | (0u << 5) | 2u);
    tb_u32(&lb16, 0x4EA01C00u | (2u << 16) | (1u << 5) | 1u);
    tb_u32(&lb16, 0x0F0C8400u | (1u << 5) | 1u);
    a64_fmov_xd(&lb16, A64_X9, A64_D1);
    a64_cbnz_lbl(&lb16, 1, A64_X9, vstop);
    a64_add_ri(&lb16, 1, A64_X0, A64_X0, 16);
    a64_add_ri(&lb16, 1, A64_X9, A64_X0, 16);
    a64_cmp_rr(&lb16, 1, A64_X9, A64_X15);
    a64_b_cond_lbl(&lb16, A64_CC_LS, vloop);

    tb_bind_label(&lb16, qtail);
    a64_cmp_rr(&lb16, 1, A64_X0, A64_X15);
    a64_b_cond_lbl(&lb16, A64_CC_HS, lfail);
    a64_ldrh(&lb16, A64_X9, A64_X0, 0);
    a64_mov_ri32(&lb16, A64_X10, 0x3011);
    a64_cmp_rr(&lb16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&lb16, A64_CC_EQ, lhit);
    a64_cmp_ri(&lb16, 0, A64_X9, 0x000A);
    a64_b_cond_lbl(&lb16, A64_CC_EQ, lfail);
    a64_cmp_ri(&lb16, 0, A64_X9, 0x000D);
    a64_b_cond_lbl(&lb16, A64_CC_EQ, lfail);
    a64_mov_ri32(&lb16, A64_X10, 0x2028);
    a64_sub_rr(&lb16, 0, A64_X10, A64_X9, A64_X10);
    a64_cmp_ri(&lb16, 0, A64_X10, 1);
    a64_b_cond_lbl(&lb16, A64_CC_LS, lfail);
    a64_add_ri(&lb16, 1, A64_X0, A64_X0, 2);
    a64_b_lbl(&lb16, qtail);

    tb_bind_label(&lb16, vstop);
    tb_u32(&lb16, 0xDAC00000u | (9u << 5) | 9u);
    tb_u32(&lb16, 0xDAC01000u | (9u << 5) | 9u);
    a64_lsr_ri(&lb16, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&lb16, 1, A64_X0, A64_X0, A64_X9);
    a64_ldrh(&lb16, A64_X9, A64_X0, 0);
    a64_mov_ri32(&lb16, A64_X10, 0x3011);
    a64_cmp_rr(&lb16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&lb16, A64_CC_NE, lfail);

    tb_bind_label(&lb16, lhit);
    a64_sub_rr(&lb16, 1, A64_X0, A64_X0, A64_X13);
    a64_ret(&lb16);

    tb_bind_label(&lb16, lfail);
    a64_mov_ri64(&lb16, A64_X0, (uint64_t)-1LL);
    a64_ret(&lb16);

    typedef int64_t (*LazyQ16Fn)(const uint16_t *, size_t);
    LazyQ16Fn lfn16 = (LazyQ16Fn)(uintptr_t)publish_aarch64_buf(jrt, &lb16, 0);
    tb_free(&lb16);
    CHECK(lfn16 != NULL, "neon lazy quant16 publish");

    static const uint16_t body[4] = {0x4E2Du, 0xD83Du, 0xDE80u, 0x6587u};
    static const uint16_t stops[5] = {0x3011u, 0x000Au, 0x000Du, 0x2028u, 0x2029u};
    uint16_t b16[64];
    for (int s = 0; s < 5; s++) {
        for (int pos = 0; pos <= 36; pos++) {
            for (int i = 0; i < 48; i++)
                b16[i] = body[i & 3];
            if (pos < 36)
                b16[1 + pos] = stops[s];
            int64_t got = lfn16(b16 + 1, 36 * 2);
            int64_t exp = (pos < 36 && stops[s] == 0x3011u) ? (int64_t)(pos * 2) : -1;
            CHECK(got == exp, "NEON 8H lazy .*?】 exact 2*k stop vs U+2028/U+2029 rejection");
        }
    }
    return 0;
}

/* Whitebox verification of NEON 16-bit First+Last Dual-Vector Anchor (`CMEQ.8H + AND.16B + SHRN.8B #4 + LDUR Q + BIC`)
 * across dense same-chunk false `first+last` decoys (`【XXXX】` vs true `【系统告警】`). */
static int test_neon_first_last_anchor_offsets(TJitRuntime *jrt)
{
    TJitBuf ab16;
    tb_init(&ab16);
    int32_t vloop = tb_new_label(&ab16), vhit = tb_new_label(&ab16), vnext = tb_new_label(&ab16);
    int32_t stail = tb_new_label(&ab16), snext = tb_new_label(&ab16), matched = tb_new_label(&ab16),
            fail = tb_new_label(&ab16);

    /* X0 = uint16_t *buf, X1 = byte_len; target = 【系统告警】 (6 UTF-16 units = 12B, span_b = 10B) */
    a64_mov_rr(&ab16, 1, A64_X13, A64_X0);
    a64_add_rr(&ab16, 1, A64_X15, A64_X0, A64_X1); /* X15 = end */
    a64_cmp_ri(&ab16, 1, A64_X1, 12);
    a64_b_cond_lbl(&ab16, A64_CC_LO, fail);
    a64_sub_ri(&ab16, 1, A64_X14, A64_X15, 12); /* X14 = scalar_limit */
    a64_cmp_ri(&ab16, 1, A64_X1, 10 + 16);
    a64_b_cond_lbl(&ab16, A64_CC_LO, stail);
    a64_sub_ri(&ab16, 1, A64_X4, A64_X15, 10 + 16); /* X4 = vec_limit */

    /* DUP V0.8H, 0x3010 (【); DUP V1.8H, 0x3011 (】) */
    a64_mov_ri32(&ab16, A64_X9, 0x3010u);
    tb_u32(&ab16, 0x4E020C00u | (9u << 5) | 0u);
    a64_mov_ri32(&ab16, A64_X9, 0x3011u);
    tb_u32(&ab16, 0x4E020C00u | (9u << 5) | 1u);

    tb_bind_label(&ab16, vloop);
    tb_u32(&ab16, 0x3DC00000u | (13u << 5) | 3u);                          /* LDR Q3, [X13] */
    tb_u32(&ab16, 0x3CC00000u | ((10u & 0x1FFu) << 12) | (13u << 5) | 4u); /* LDUR Q4, [X13, #10] */
    tb_u32(&ab16, 0x6E608C00u | (0u << 16) | (3u << 5) | 3u); /* CMEQ V3.8H, V3.8H, V0.8H */
    tb_u32(&ab16, 0x6E608C00u | (1u << 16) | (4u << 5) | 4u); /* CMEQ V4.8H, V4.8H, V1.8H */
    tb_u32(&ab16, 0x4E201C00u | (4u << 16) | (3u << 5) | 3u); /* AND V3.16B, V3.16B, V4.16B */
    tb_u32(&ab16, 0x0F0C8400u | (3u << 5) | 3u);              /* SHRN V3.8B, V3.8H, #4 */
    a64_fmov_xd(&ab16, A64_X12, A64_D3);
    a64_cbnz_lbl(&ab16, 1, A64_X12, vhit);
    a64_add_ri(&ab16, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(&ab16, 1, A64_X13, A64_X4);
    a64_b_cond_lbl(&ab16, A64_CC_LS, vloop);
    a64_b_lbl(&ab16, stail);

    tb_bind_label(&ab16, vhit);
    tb_u32(&ab16, 0xDAC00000u | (12u << 5) | 9u); /* RBIT X9, X12 */
    tb_u32(&ab16, 0xDAC01000u | (9u << 5) | 9u);  /* CLZ X9, X9 */
    a64_lsr_ri(&ab16, 1, A64_X10, A64_X9, 2);     /* X10 = 2 * lane_k */
    a64_lsl_ri(&ab16, 1, A64_X3, A64_X10, 2);     /* X3 = 8 * lane_k */
    a64_add_rr(&ab16, 1, A64_X2, A64_X13, A64_X10);
    /* Verify middle 4 UTF-16 units: 系统 (0x7CFB, 0x7EDF) + 告警 (0x544A, 0x8B66) via two 32-bit LDURs */
    tb_u32(&ab16, 0xB8400000u | ((2u & 0x1FFu) << 12) | (2u << 5) | 9u);
    a64_mov_ri32(&ab16, A64_X10, 0x7CFB7EDFu ^ (0x7CFB7EDFu ^ (0x7CFBu | (0x7EDFu << 16))));
    a64_cmp_rr(&ab16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&ab16, A64_CC_NE, vnext);
    tb_u32(&ab16, 0xB8400000u | ((6u & 0x1FFu) << 12) | (2u << 5) | 9u);
    a64_mov_ri32(&ab16, A64_X10, (0x544Au | (0x8B66u << 16)));
    a64_cmp_rr(&ab16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&ab16, A64_CC_NE, vnext);
    a64_b_lbl(&ab16, matched);

    tb_bind_label(&ab16, vnext);
    a64_mov_ri32(&ab16, A64_X11, 0xFFu);
    a64_lslv_rr(&ab16, 1, A64_X11, A64_X11, A64_X3);
    tb_u32(&ab16, 0x8A200000u | (11u << 16) | (12u << 5) | 12u); /* BIC X12, X12, X11 */
    a64_cbnz_lbl(&ab16, 1, A64_X12, vhit);
    a64_add_ri(&ab16, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(&ab16, 1, A64_X13, A64_X4);
    a64_b_cond_lbl(&ab16, A64_CC_LS, vloop);

    tb_bind_label(&ab16, stail);
    a64_cmp_rr(&ab16, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(&ab16, A64_CC_HI, fail);
    a64_ldrh(&ab16, A64_X9, A64_X13, 0);
    a64_mov_ri32(&ab16, A64_X10, 0x3010u);
    a64_cmp_rr(&ab16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&ab16, A64_CC_NE, snext);
    a64_ldrh(&ab16, A64_X9, A64_X13, 10);
    a64_mov_ri32(&ab16, A64_X10, 0x3011u);
    a64_cmp_rr(&ab16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&ab16, A64_CC_NE, snext);
    tb_u32(&ab16, 0xB8400000u | ((2u & 0x1FFu) << 12) | (13u << 5) | 9u);
    a64_mov_ri32(&ab16, A64_X10, (0x7CFBu | (0x7EDFu << 16)));
    a64_cmp_rr(&ab16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&ab16, A64_CC_NE, snext);
    tb_u32(&ab16, 0xB8400000u | ((6u & 0x1FFu) << 12) | (13u << 5) | 9u);
    a64_mov_ri32(&ab16, A64_X10, (0x544Au | (0x8B66u << 16)));
    a64_cmp_rr(&ab16, 0, A64_X9, A64_X10);
    a64_b_cond_lbl(&ab16, A64_CC_NE, snext);
    a64_mov_rr(&ab16, 1, A64_X2, A64_X13);
    a64_b_lbl(&ab16, matched);

    tb_bind_label(&ab16, snext);
    a64_add_ri(&ab16, 1, A64_X13, A64_X13, 2);
    a64_b_lbl(&ab16, stail);

    tb_bind_label(&ab16, matched);
    a64_sub_rr(&ab16, 1, A64_X0, A64_X2, A64_X0);
    a64_ret(&ab16);

    tb_bind_label(&ab16, fail);
    a64_mov_ri64(&ab16, A64_X0, (uint64_t)-1LL);
    a64_ret(&ab16);

    typedef int64_t (*Anchor16Fn)(const uint16_t *, size_t);
    Anchor16Fn fn16 = (Anchor16Fn)(uintptr_t)publish_aarch64_buf(jrt, &ab16, 0);
    tb_free(&ab16);
    CHECK(fn16 != NULL, "neon first+last anchor16 publish");

    static const uint16_t target6[6] = {0x3010u, 0x7CFBu, 0x7EDFu, 0x544Au, 0x8B66u, 0x3011u};
    uint16_t wbuf[64];
    for (int pos = 0; pos <= 34; pos++) {
        /* Fill with dense 【XXXX】 decoys matching BOTH first (【) and last (】 at +10B)! */
        for (int i = 0; i < 48; i++) {
            int m = i % 6;
            wbuf[i] = (m == 0) ? 0x3010u : ((m == 5) ? 0x3011u : 0x4E2Du);
        }
        if (pos <= 30)
            memcpy(wbuf + 1 + pos, target6, sizeof(target6));
        int64_t got = fn16(wbuf + 1, 36 * 2);
        int64_t exp = (pos <= 30) ? (int64_t)(pos * 2) : -1;
        CHECK(got == exp,
              "NEON 8H first+last anchor16 exact 2*k offset across same-chunk 【XXXX】 decoys");
    }
    return 0;
}

/* Whitebox verification of NEON 4-Bucket Full-4-Nibble 16-bit UTF-16 Teddy Dual-Position Scanner
 * (`TBL.16B + W = M0 & M1 + R = W & (W >>_u16 12)`) on 4 CJK patterns (`pos0=0`, `pos1=3`),
 * verifying zero cross-bucket hits on `"系统日线"` / `"节点正警"` decoys! */
static int test_neon_teddy_dual_nibble_multi_pattern_scan(TJitRuntime *jrt)
{
    static const uint16_t pats16[4][4] = {
        {0x7CFBu, 0x7EDFu, 0x544Au, 0x8B66u}, /* 系统告警 */
        {0x8282u, 0x70B9u, 0x79BBu, 0x7EBFu}, /* 节点离线 */
        {0x94FEu, 0x8DEFu, 0x8D85u, 0x65F6u}, /* 链路超时 */
        {0x9274u, 0x6743u, 0x5931u, 0x8D25u}  /* 鉴权失败 */
    };
    uint8_t lut0[32], lut1[32];
    memset(lut0, 0, 32);
    memset(lut1, 0, 32);
    for (int b = 0; b < 4; b++) {
        uint16_t u0 = pats16[b][0], u3 = pats16[b][3];
        uint8_t lob = (uint8_t)(1u << b), hib = (uint8_t)(1u << (b + 4));
        lut0[u0 & 15u] |= lob;
        lut0[16u + ((u0 >> 4) & 15u)] |= lob;
        lut0[(u0 >> 8) & 15u] |= hib;
        lut0[16u + ((u0 >> 12) & 15u)] |= hib;
        lut1[u3 & 15u] |= lob;
        lut1[16u + ((u3 >> 4) & 15u)] |= lob;
        lut1[(u3 >> 8) & 15u] |= hib;
        lut1[16u + ((u3 >> 12) & 15u)] |= hib;
    }

    TJitBuf tb16;
    tb_init(&tb16);
    int32_t vloop = tb_new_label(&tb16), vmask = tb_new_label(&tb16), fail = tb_new_label(&tb16);
    /* fn(X0=uint16_t *buf, X1=byte_len, X2=lut0, X3=lut1) -> byte offset 2*k or -1 */
    a64_cmp_ri(&tb16, 1, A64_X1, 6 + 16);
    a64_b_cond_lbl(&tb16, A64_CC_LO, fail);
    a64_mov_rr(&tb16, 1, A64_X13, A64_X0);
    a64_add_rr(&tb16, 1, A64_X14, A64_X0, A64_X1);
    a64_sub_ri(&tb16, 1, A64_X14, A64_X14, 6 + 16);

    tb_u32(&tb16, 0x3DC00000u | (2u << 5) | 0u);              /* LDR Q0, [X2] */
    tb_u32(&tb16, 0x3DC00000u | (1u << 10) | (2u << 5) | 1u); /* LDR Q1, [X2, #16] */
    tb_u32(&tb16, 0x3DC00000u | (3u << 5) | 2u);              /* LDR Q2, [X3] */
    tb_u32(&tb16, 0x3DC00000u | (1u << 10) | (3u << 5) | 3u); /* LDR Q3, [X3, #16] */
    a64_mov_ri32(&tb16, A64_X9, 0x0F);
    tb_u32(&tb16, 0x4E010C00u | (9u << 5) | 4u); /* DUP V4.16B, W9 */

    tb_bind_label(&tb16, vloop);
    tb_u32(&tb16, 0x3DC00000u | (13u << 5) | 5u);             /* LDR Q5, [X13] */
    tb_u32(&tb16, 0x6F0C0400u | (5u << 5) | 6u);              /* USHR V6.16B, V5.16B, #4 */
    tb_u32(&tb16, 0x4E201C00u | (4u << 16) | (5u << 5) | 5u); /* AND V5.16B, V5.16B, V4.16B */
    tb_u32(&tb16, 0x4E000000u | (5u << 16) | (0u << 5) | 5u); /* TBL V5.16B, {V0.16B}, V5.16B */
    tb_u32(&tb16, 0x4E000000u | (6u << 16) | (1u << 5) | 6u); /* TBL V6.16B, {V1.16B}, V6.16B */
    tb_u32(&tb16, 0x4E201C00u | (6u << 16) | (5u << 5) | 5u); /* AND V5.16B, V5.16B, V6.16B */

    tb_u32(&tb16, 0x3CC00000u | ((6u & 0x1FFu) << 12) | (13u << 5) | 6u); /* LDUR Q6, [X13, #6] */
    tb_u32(&tb16, 0x6F0C0400u | (6u << 5) | 7u);              /* USHR V7.16B, V6.16B, #4 */
    tb_u32(&tb16, 0x4E201C00u | (4u << 16) | (6u << 5) | 6u); /* AND V6.16B, V6.16B, V4.16B */
    tb_u32(&tb16, 0x4E000000u | (6u << 16) | (2u << 5) | 6u); /* TBL V6.16B, {V2.16B}, V6.16B */
    tb_u32(&tb16, 0x4E000000u | (7u << 16) | (3u << 5) | 7u); /* TBL V7.16B, {V3.16B}, V7.16B */
    tb_u32(&tb16, 0x4E201C00u | (7u << 16) | (6u << 5) | 6u); /* AND V6.16B, V6.16B, V7.16B */

    tb_u32(&tb16, 0x4E201C00u | (6u << 16) | (5u << 5) | 5u); /* W = M0 & M1 */
    tb_u32(&tb16, 0x6F140400u | (5u << 5) | 6u);              /* USHR V6.8H, V5.8H, #12 */
    tb_u32(&tb16, 0x4E201C00u | (6u << 16) | (5u << 5) | 5u); /* R = W & (W >> 12) */
    a64_fmov_xd(&tb16, A64_X9, A64_D5);
    tb_u32(&tb16, 0x4E183C00u | (5u << 5) | 10u); /* UMOV X10, V5.D[1] */
    a64_orr_rr(&tb16, 1, A64_X9, A64_X9, A64_X10);
    a64_cbnz_lbl(&tb16, 1, A64_X9, vmask);
    a64_add_ri(&tb16, 1, A64_X13, A64_X13, 16);
    a64_cmp_rr(&tb16, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(&tb16, A64_CC_LS, vloop);

    tb_bind_label(&tb16, fail);
    a64_mov_ri64(&tb16, A64_X0, (uint64_t)-1LL);
    a64_ret(&tb16);

    tb_bind_label(&tb16, vmask);
    tb_u32(&tb16, 0x4E608C00u | (5u << 16) | (5u << 5) | 5u); /* CMTST V5.8H, V5.8H, V5.8H */
    tb_u32(&tb16, 0x0F0C8400u | (5u << 5) | 5u);              /* SHRN V5.8B, V5.8H, #4 */
    a64_fmov_xd(&tb16, A64_X9, A64_D5);
    tb_u32(&tb16, 0xDAC00000u | (9u << 5) | 9u);
    tb_u32(&tb16, 0xDAC01000u | (9u << 5) | 9u);
    a64_lsr_ri(&tb16, 1, A64_X9, A64_X9, 2);
    a64_add_rr(&tb16, 1, A64_X13, A64_X13, A64_X9);
    a64_sub_rr(&tb16, 1, A64_X0, A64_X13, A64_X0);
    a64_ret(&tb16);

    typedef int64_t (*Teddy16Fn)(const uint16_t *, size_t, const uint8_t *, const uint8_t *);
    Teddy16Fn tfn16 = (Teddy16Fn)(uintptr_t)publish_aarch64_buf(jrt, &tb16, 0);
    tb_free(&tb16);
    CHECK(tfn16 != NULL, "neon teddy16 publish");

    /* Cross-bucket decoys: 系统日线 (pos0=系[b0], pos3=线[b1]!) and 节点正警 (pos0=节[b1], pos3=警[b0]!) */
    static const uint16_t decoys16[8] = {0x7CFBu, 0x7EDFu, 0x65E5u, 0x7EBFu,
                                         0x8282u, 0x70B9u, 0x6B63u, 0x8B66u};
    uint16_t wbuf[64];
    for (int pi = 0; pi < 4; pi++) {
        for (int pos = 0; pos <= 26; pos++) {
            for (int i = 0; i < 48; i++)
                wbuf[i] = decoys16[i & 7];
            /* Guard overwrite edges from accidentally pairing pos-3 decoy with new pattern[3]! */
            for (int g = 0; g < 48; g++) {
                if (pos <= 25 && g >= 1 + pos - 3 && g < 1 + pos + 7)
                    wbuf[g] = 0x4E00u;
            }
            if (pos <= 25)
                memcpy(wbuf + 1 + pos, pats16[pi], 4 * sizeof(uint16_t));
            int64_t got = tfn16(wbuf + 1, 36 * 2, lut0, lut1);
            int64_t exp = (pos <= 25) ? (int64_t)(pos * 2) : -1;
            CHECK(got == exp,
                  "NEON Teddy16 4-bucket full-4-nibble zero cross-bucket FP & exact 2*k offset");
        }
    }

    /* 3. Verify 64B 4-register TBL Vd.16B, {V0..V3}, Vm.16B (0x4E006000) exact lookup & >=64 auto-zero */
    {
        uint8_t tbl64[64];
        for (int i = 0; i < 64; i++)
            tbl64[i] = (uint8_t)(0x80u | (uint8_t)i);
        TJitBuf tb64;
        tb_init(&tb64);
        /* fn64(X0=const uint8_t *in16, X1=uint8_t *out16, X2=const uint8_t *tbl64) */
        tb_u32(&tb64, 0x3DC00000u | (2u << 5) | 0u);              /* LDR Q0, [X2, #0] */
        tb_u32(&tb64, 0x3DC00000u | (1u << 10) | (2u << 5) | 1u); /* LDR Q1, [X2, #16] */
        tb_u32(&tb64, 0x3DC00000u | (2u << 10) | (2u << 5) | 2u); /* LDR Q2, [X2, #32] */
        tb_u32(&tb64, 0x3DC00000u | (3u << 10) | (2u << 5) | 3u); /* LDR Q3, [X2, #48] */
        tb_u32(&tb64, 0x3DC00000u | (0u << 5) | 4u);              /* LDR Q4, [X0, #0] */
        tb_u32(&tb64, 0x4E006000u | (4u << 16) | (0u << 5) | 5u); /* TBL V5.16B, {V0..V3}, V4.16B */
        tb_u32(&tb64, 0x3D800000u | (1u << 5) | 5u);              /* STR Q5, [X1, #0] */
        a64_ret(&tb64);

        typedef void (*Tbl64Fn)(const uint8_t *, uint8_t *, const uint8_t *);
        Tbl64Fn fn64 = (Tbl64Fn)(uintptr_t)publish_aarch64_buf(jrt, &tb64, 0);
        tb_free(&tb64);
        CHECK(fn64 != NULL, "neon tbl4_v16b publish");
        const uint8_t in16[16] = {0, 1, 15, 16, 31, 32, 47, 48, 62, 63, 64, 65, 127, 128, 254, 255};
        uint8_t out16[16];
        memset(out16, 0xAA, sizeof(out16));
        fn64(in16, out16, tbl64);
        for (int k = 0; k < 16; k++) {
            uint8_t exp = (in16[k] < 64u) ? (uint8_t)(0x80u | in16[k]) : 0u;
            CHECK(out16[k] == exp,
                  "NEON TBL4 64B exact lookup & >=64 out-of-range hardware zeroing");
        }
    }
    return 0;
}

static int test_zero_bt_gpr_stp_capture_commit(TJitRuntime *jrt)
{
    /* Simulates AArch64 zero-bt search for /([a-z]+)=([0-9]+)/ using freed GPRs X23..X25 & paired STP:
     *   X0 = buf, X1 = len, X2 = capture[6]
     *   Stages saved_search_cptr & cap[0]/cap[2] in X25, cap[3] in X23, cap[4] in X24, cap[1]/cap[5] in X21,
     *   and commits all 6 pointers via 3 paired STP instructions ONLY at match! */
    TJitBuf zb;
    tb_init(&zb);
    int32_t scan_lbl = tb_new_label(&zb), k_loop = tb_new_label(&zb), k_done = tb_new_label(&zb);
    int32_t v_loop = tb_new_label(&zb), v_done = tb_new_label(&zb);
    int32_t no_match = tb_new_label(&zb), ret0 = tb_new_label(&zb), epilogue = tb_new_label(&zb);

    a64_bti_c(&zb);
    a64_stp64_pre(&zb, A64_FP, A64_LR, A64_SP, -80);
    a64_mov_sp(&zb, A64_FP, A64_SP);
    a64_stp64(&zb, A64_X19, A64_X20, A64_SP, 16);
    a64_stp64(&zb, A64_X21, A64_X22, A64_SP, 32);
    a64_stp64(&zb, A64_X23, A64_X24, A64_SP, 48);
    a64_stp64(&zb, A64_X25, A64_X26, A64_SP, 64);

    a64_mov_rr(&zb, 1, A64_X21, A64_X0);         /* cptr */
    a64_add_rr(&zb, 1, A64_X22, A64_X0, A64_X1); /* cbuf_end */
    a64_mov_rr(&zb, 1, A64_X20, A64_X2);         /* capture */

    tb_bind_label(&zb, scan_lbl);
    a64_cmp_rr(&zb, 1, A64_X21, A64_X22);
    a64_b_cond_lbl(&zb, A64_CC_HS, ret0);
    a64_mov_rr(&zb, 1, A64_X25, A64_X21); /* saved_search_cptr = cap[0] = cap[2] in X25 */

    tb_bind_label(&zb, k_loop);
    a64_cmp_rr(&zb, 1, A64_X21, A64_X22);
    a64_b_cond_lbl(&zb, A64_CC_HS, k_done);
    a64_ldrb(&zb, A64_X9, A64_X21, 0);
    a64_sub_ri(&zb, 0, A64_X9, A64_X9, 'a');
    a64_cmp_ri(&zb, 0, A64_X9, 25);
    a64_b_cond_lbl(&zb, A64_CC_HI, k_done);
    a64_add_ri(&zb, 1, A64_X21, A64_X21, 1);
    a64_b_lbl(&zb, k_loop);

    tb_bind_label(&zb, k_done);
    a64_cmp_rr(&zb, 1, A64_X21, A64_X25);
    a64_b_cond_lbl(&zb, A64_CC_LS, no_match);
    a64_mov_rr(&zb, 1, A64_X23, A64_X21); /* cap[3] in GPR X23 */

    a64_cmp_rr(&zb, 1, A64_X21, A64_X22);
    a64_b_cond_lbl(&zb, A64_CC_HS, no_match);
    a64_ldrb(&zb, A64_X9, A64_X21, 0);
    a64_cmp_ri(&zb, 0, A64_X9, '=');
    a64_b_cond_lbl(&zb, A64_CC_NE, no_match);
    a64_add_ri(&zb, 1, A64_X21, A64_X21, 1);
    a64_mov_rr(&zb, 1, A64_X24, A64_X21); /* cap[4] in GPR X24 */

    tb_bind_label(&zb, v_loop);
    a64_cmp_rr(&zb, 1, A64_X21, A64_X22);
    a64_b_cond_lbl(&zb, A64_CC_HS, v_done);
    a64_ldrb(&zb, A64_X9, A64_X21, 0);
    a64_sub_ri(&zb, 0, A64_X9, A64_X9, '0');
    a64_cmp_ri(&zb, 0, A64_X9, 9);
    a64_b_cond_lbl(&zb, A64_CC_HI, v_done);
    a64_add_ri(&zb, 1, A64_X21, A64_X21, 1);
    a64_b_lbl(&zb, v_loop);

    tb_bind_label(&zb, v_done);
    a64_cmp_rr(&zb, 1, A64_X21, A64_X24);
    a64_b_cond_lbl(&zb, A64_CC_LS, no_match);

    /* REOP_match: 3 paired STP instructions commit all 6 capture pointers from X25/X23/X24/X21! */
    a64_stp64(&zb, A64_X25, A64_X21, A64_X20, 0);
    a64_stp64(&zb, A64_X25, A64_X23, A64_X20, 16);
    a64_stp64(&zb, A64_X24, A64_X21, A64_X20, 32);
    a64_mov_ri32(&zb, A64_X0, 1);
    a64_b_lbl(&zb, epilogue);

    tb_bind_label(&zb, no_match);
    a64_mov_rr(&zb, 1, A64_X21, A64_X25);
    a64_add_ri(&zb, 1, A64_X21, A64_X21, 1);
    a64_b_lbl(&zb, scan_lbl);

    tb_bind_label(&zb, ret0);
    a64_movz(&zb, 1, A64_X0, 0, 0);
    tb_bind_label(&zb, epilogue);
    a64_ldp64(&zb, A64_X25, A64_X26, A64_SP, 64);
    a64_ldp64(&zb, A64_X23, A64_X24, A64_SP, 48);
    a64_ldp64(&zb, A64_X21, A64_X22, A64_SP, 32);
    a64_ldp64(&zb, A64_X19, A64_X20, A64_SP, 16);
    a64_ldp64_post(&zb, A64_FP, A64_LR, A64_SP, 80);
    a64_ret(&zb);

    typedef int (*ZbtA64Fn)(const uint8_t *, size_t, const uint8_t **);
    ZbtA64Fn zfn = (ZbtA64Fn)(uintptr_t)publish_aarch64_buf(jrt, &zb, 0);
    tb_free(&zb);
    CHECK(zfn != NULL, "a64 zero_bt gpr stp publish");

    const char *miss_in = "foo=BAR baz=QUX no_digits_here";
    const uint8_t *caps[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
    CHECK(zfn((const uint8_t *)miss_in, strlen(miss_in), caps) == 0, "a64 zero_bt miss ret 0");
    for (int i = 0; i < 6; i++)
        CHECK(caps[i] == NULL, "a64 zero_bt failed probes never dirty capture[]");

    const char *hit_in = "bad=XYZ key=4096!";
    const uint8_t *base = (const uint8_t *)hit_in;
    CHECK(zfn(base, strlen(hit_in), caps) == 1, "a64 zero_bt hit after failed probe");
    CHECK(caps[0] == base + 8 && caps[1] == base + 16, "a64 zero_bt cap[0..1] STP exact");
    CHECK(caps[2] == base + 8 && caps[3] == base + 11, "a64 zero_bt cap[2..3] X25/X23 STP exact");
    CHECK(caps[4] == base + 12 && caps[5] == base + 16, "a64 zero_bt cap[4..5] X24/X21 STP exact");
    return 0;
}

/* Android ARM64 x18 ShadowCallStack hardware canary harness:
 * Sets x18 = canary_in, calls target(arg0, arg1), captures x18 -> *canary_out, and restores caller x18. */
typedef uint64_t (*a64_x18_target_fn)(uint64_t, uint64_t);
extern uint64_t a64_call_with_x18_canary(a64_x18_target_fn fn, uint64_t a0, uint64_t a1,
                                         uint64_t canary_in, uint64_t *canary_out);
#if defined(__APPLE__)
/* Darwin reserves x18 as the platform register; never overwrite live x18, instead observe it
 * before and after the call and report canary_in iff x18 remained bit-for-bit unchanged. */
__asm__(".text\n"
        ".p2align 4\n"
        ".globl _a64_call_with_x18_canary\n"
        "_a64_call_with_x18_canary:\n"
        "    stp x29, x30, [sp, #-48]!\n"
        "    mov x29, sp\n"
        "    stp x18, x3, [sp, #16]\n"
        "    str x4, [sp, #32]\n"
        "    mov x9, x0\n"
        "    mov x0, x1\n"
        "    mov x1, x2\n"
        "    blr x9\n"
        "    ldp x10, x12, [sp, #16]\n"
        "    ldr x11, [sp, #32]\n"
        "    cmp x18, x10\n"
        "    eor x13, x12, #1\n"
        "    csel x12, x12, x13, eq\n"
        "    str x12, [x11]\n"
        "    ldp x29, x30, [sp], #48\n"
        "    ret\n");
#else
__asm__(".text\n"
        ".p2align 4\n"
        ".type a64_call_with_x18_canary, %function\n"
        "a64_call_with_x18_canary:\n"
        "    stp x29, x30, [sp, #-32]!\n"
        "    mov x29, sp\n"
        "    stp x18, x4, [sp, #16]\n"
        "    mov x9, x0\n"
        "    mov x0, x1\n"
        "    mov x1, x2\n"
        "    mov x18, x3\n"
        "    blr x9\n"
        "    ldp x10, x11, [sp, #16]\n"
        "    str x18, [x11]\n"
        "    mov x18, x10\n"
        "    ldp x29, x30, [sp], #32\n"
        "    ret\n"
        ".size a64_call_with_x18_canary, .-a64_call_with_x18_canary\n");
#endif

#ifdef __ANDROID__
static uint64_t android_full_runtime_x18_workload(uint64_t a0, uint64_t a1)
{
    setenv("QJS_BASELINE_JIT", "1", 1);
    setenv("QJS_BASELINE_JIT_THRESHOLD", "1", 1);
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 0;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 0;
    }
    const char *code = "function Box(v) { this.v = v; }\n"
                       "Box.prototype.inc = function(d) { return (this.v + d) | 0; };\n"
                       "let s = 0; const re = /k_([0-9]{2,4})_v/;\n"
                       "for (let i = 0; i < 48; i++) {\n"
                       "  const b = new Box(i); s += b.inc(3);\n"
                       "  const m = re.exec('xx_k_1638_v_yy'); if (m) s += m[1].length;\n"
                       "}\n"
                       "s;\n";
    JSValue v = JS_Eval(ctx, code, strlen(code), "<android_x18>", JS_EVAL_TYPE_GLOBAL);
    int32_t res = 0;
    if (!JS_IsException(v))
        JS_ToInt32(ctx, &res, v);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return (uint64_t)(uint32_t)res + a0 + a1;
}
#endif

/* Suite 11: Android ARMv8 4KB/16KB/64KB Dynamic Page-Size Multi-Page W^X & x18 SCS Canary */
static int test_android_armv8_pagesize_wx_and_x18_canary(void)
{
    size_t psz = tjit_os_page_size();
    long sys_psz = sysconf(_SC_PAGESIZE);
    CHECK(psz >= 4096u && (psz & (psz - 1u)) == 0u,
          "tjit_os_page_size must be power-of-two >= 4096");
    if (sys_psz > 4096 && ((unsigned long)sys_psz & ((unsigned long)sys_psz - 1ul)) == 0ul)
        CHECK(psz == (size_t)sys_psz, "tjit_os_page_size must match kernel/QEMU _SC_PAGESIZE");

    /* Publish 96 functions (~30 KiB total) incrementally into a single 64 KiB chunk,
     * crossing 0x1000 (4 KiB), 0x2000, 0x3000, 0x4000 (16 KiB), and 0x7000 boundaries! */
    TJitRuntime arena;
    memset(&arena, 0, sizeof(arena));
    arena.enabled = 1;
    arena.max_bytes = 256u * 1024u;

    a64_x18_target_fn fns[96];
    for (uint32_t i = 0; i < 96u; i++) {
        TJitBuf b;
        tb_init(&b);
        uint32_t fsz = a64_emit_tjit_prologue(&b, 16u);
        /* Pad ~300 bytes of live register & NEON instructions per function */
        a64_mov_rr(&b, 1, A64_X19, A64_X0);
        a64_mov_rr(&b, 1, A64_X20, A64_X1);
        for (int r = 0; r < 48; r++)
            a64_add_ri(&b, 1, A64_X19, A64_X19, 1);
        a64_scvtf_dx32(&b, A64_D0, A64_X20);
        a64_fadd_d(&b, A64_D0, A64_D0, A64_D0);
        a64_fcvtzs_xd64(&b, A64_X9, A64_D0);
        a64_add_rr(&b, 1, A64_X0, A64_X19, A64_X9);
        a64_add_ri(&b, 1, A64_X0, A64_X0, i);
        a64_emit_tjit_epilogue(&b, fsz);
        CHECK(tb_link(&b) != 0, "Suite 11 tb_link failed");
        uint8_t *rx = tjit_arena_publish(&arena, b.buf, b.len);
        tb_free(&b);
        CHECK(rx != NULL, "Suite 11 incremental multi-page tjit_arena_publish failed");
        CHECK((arena.chunks->rx_end % psz) == 0u,
              "chunk rx_end must stay aligned to dynamic OS page size");
        fns[i] = (a64_x18_target_fn)(uintptr_t)rx;
    }
    CHECK(arena.chunks->used > 16384u, "Suite 11 must cross 16 KiB page boundary inside chunk");

    /* Execute every function (including those straddling 4 KiB and 16 KiB boundaries)
     * with an active x18 ShadowCallStack sentinel canary! */
    const uint64_t kCanaryBase = 0x5C50A640DEAD1800ULL;
    for (uint32_t i = 0; i < 96u; i++) {
        uint64_t expected_canary = kCanaryBase ^ (uint64_t)i;
        uint64_t observed_canary = 0;
        uint64_t got = a64_call_with_x18_canary(fns[i], 10u, 7u, expected_canary, &observed_canary);
        CHECK(got == 10u + 48u + 14u + i, "Suite 11 cross-page function execution mismatch");
        CHECK(observed_canary == expected_canary,
              "Android ARM64 x18 SCS platform register clobbered by JIT!");
    }

#ifdef __ANDROID__
    {
        uint64_t obs_rt = 0;
        uint64_t exp_rt = 0x5C50B1091CA64018ULL;
        uint64_t rt_res =
            a64_call_with_x18_canary(android_full_runtime_x18_workload, 1u, 2u, exp_rt, &obs_rt);
        CHECK(rt_res > 1000u && obs_rt == exp_rt,
              "Android Bionic full three-tier + RJIT clobbered x18!");
    }
#endif

#ifdef TJIT_DARWIN_MAP_JIT
    uintptr_t rx_lo = (uintptr_t)(arena.arena_res_base ? arena.arena_res_base : arena.chunks->base);
    uintptr_t rx_hi = rx_lo + (arena.arena_res_base ? arena.arena_res_size : arena.chunks->size);
#else
    uintptr_t rx_lo = (uintptr_t)arena.chunks->base;
    uintptr_t rx_hi = rx_lo + arena.chunks->rx_end;
#endif
    int rwx_all = -1, rw_in_rx = -1, rx_in_rx = -1;
    CHECK(inspect_proc_maps(rx_lo, rx_hi, &rwx_all, &rw_in_rx, &rx_in_rx) == 0,
          "Suite 11 /proc/self/maps failed");
    CHECK(rwx_all == 0, "Suite 11 found RWX mapping (Android SELinux W^X violation!)");
    CHECK(rw_in_rx == 0 && rx_in_rx >= 1,
          "Suite 11 published [0, rx_end) pages must be strictly r-xp (0 rw)");
    if (arena.chunks->rx_end < arena.chunks->size) {
#ifndef TJIT_DARWIN_MAP_JIT
        int rw_tail = -1, rx_tail = -1;
        CHECK(inspect_proc_maps(rx_hi, rx_lo + arena.chunks->size, NULL, &rw_tail, &rx_tail) == 0,
              "Suite 11 tail /proc/self/maps failed");
        CHECK(rx_tail == 0 && rw_tail >= 1,
              "Suite 11 unwritten tail pages [rx_end, size) must be non-exec rw-p");
#endif
    }
    tjit_arena_free_all(&arena);
#ifdef TJIT_DARWIN_MAP_JIT
    CHECK(inspect_proc_maps(rx_lo, rx_hi, &rwx_all, &rw_in_rx, &rx_in_rx) == 0,
          "Suite 11 teardown maps failed");
    CHECK(rwx_all == 0 && rw_in_rx == 0 && rx_in_rx == 0,
          "Suite 11 MAP_JIT reservation completely unmapped");
#endif
    return 0;
}

static int test_tier2_arr_push_64bit_tag_signext(void)
{
    setenv("QJS_BASELINE_JIT", "1", 1);
    unsetenv("QJS_DISABLE_TIER2");
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "JS_NewRuntime failed in Suite 12");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "JS_NewContext failed in Suite 12");

    const char *src = "function interpSink(x) { with ({}) { return x[0]; } }\n"
                      "function pushThree(tok) {\n"
                      "  let arr = [];\n"
                      "  arr.push(tok);\n"
                      "  arr.push('str_' + tok[0]);\n"
                      "  arr.push(123456789012345678901234567890n);\n"
                      "  return arr;\n"
                      "}\n"
                      "function popOne(arr) { return arr.pop(); }\n"
                      "globalThis.lastArr = null;\n"
                      "for (let i = 0; i < 160; i++) {\n"
                      "  let a = pushThree(['k' + (i & 7), i]);\n"
                      "  if (i < 159) { popOne(a); popOne(a); interpSink(popOne(a)); }\n"
                      "  else globalThis.lastArr = a;\n"
                      "}\n"
                      "1;\n";

    JSValue r0 = JS_Eval(ctx, src, strlen(src), "<suite12-arr-push-tag64>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(r0), "Suite 12 setup eval failed");
    JS_FreeValue(ctx, r0);

    JSValue v2 = JS_Eval(ctx, "popOne(globalThis.lastArr)", 26, "<s12-p2>", JS_EVAL_TYPE_GLOBAL);
    JSValue v1 = JS_Eval(ctx, "popOne(globalThis.lastArr)", 26, "<s12-p1>", JS_EVAL_TYPE_GLOBAL);
    JSValue v0 = JS_Eval(ctx, "popOne(globalThis.lastArr)", 26, "<s12-p0>", JS_EVAL_TYPE_GLOBAL);
#if !defined(JS_NAN_BOXING)
    CHECK(v0.tag == (int64_t)JS_TAG_OBJECT,
          "Suite 12 arr[0].tag must be canonical 64-bit sign-extended JS_TAG_OBJECT (-1LL)");
    CHECK(v1.tag == (int64_t)JS_TAG_STRING,
          "Suite 12 arr[1].tag must be canonical 64-bit sign-extended JS_TAG_STRING (-7LL)");
    CHECK(v2.tag == (int64_t)JS_TAG_BIG_INT,
          "Suite 12 arr[2].tag must be canonical 64-bit sign-extended JS_TAG_BIG_INT (-10LL)");
#endif
    JS_FreeValue(ctx, v2);
    JS_FreeValue(ctx, v1);
    JS_FreeValue(ctx, v0);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

int main(void)
{
    /* Run standalone W^X memory-map audit suites BEFORE jrt or the process-global
     * RJIT arena allocate any MAP_JIT reservation so Mach VM audits see zero
     * unrelated MAP_JIT regions outside the audited arena. */
    if (test_wx_arena_and_reloc_bounds() != 0)
        return 1;
    if (test_android_armv8_pagesize_wx_and_x18_canary() != 0)
        return 1;

    TJitRuntime jrt;
    memset(&jrt, 0, sizeof(jrt));
    jrt.max_bytes = 4u * 1024u * 1024u;

    if (test_cfg_and_int32_overflow(&jrt) != 0)
        return 1;
    if (test_mov_ri64_patterns(&jrt) != 0)
        return 1;
    if (test_float64_and_nan(&jrt) != 0)
        return 1;
    if (test_aapcs64_callee_saved_and_sp(&jrt) != 0)
        return 1;
    if (test_quickjs_jsvalue_interop(&jrt) != 0)
        return 1;
    if (test_phase3_native_ic_trampolines(&jrt) != 0)
        return 1;
    if (test_phase4_tier2_optimizer() != 0)
        return 1;
    if (test_phase5_rjit_and_inliner() != 0)
        return 1;
    if (test_neon_tbl_nibble16_scan(&jrt) != 0)
        return 1;
    if (test_neon_tbl_nibble8_and_cmhs_scan(&jrt) != 0)
        return 1;
    if (test_neon_greedy_quant_stop_offsets(&jrt) != 0)
        return 1;
    if (test_neon_bounded_clamped_quant_stop_offsets(&jrt) != 0)
        return 1;
    if (test_neon_lazy_terminator_quant_stop_offsets(&jrt) != 0)
        return 1;
    if (test_neon_first_last_anchor_offsets(&jrt) != 0)
        return 1;
    if (test_neon_teddy_dual_nibble_multi_pattern_scan(&jrt) != 0)
        return 1;
    if (test_zero_bt_gpr_stp_capture_commit(&jrt) != 0)
        return 1;
    if (test_tier2_arr_push_64bit_tag_signext() != 0)
        return 1;

    tjit_arena_free_all(&jrt);
    printf(
        "PASS: test_tjit_emitter_aarch64_wx (all 10 AArch64 AAPCS64 emitter + Phase-3 IC + Phase-4 Tier-2 + Phase-5 RJIT/Inliner + W^X suites OK)\n");
    return 0;
}
