/* Whitebox unit test suite for the x86-64 native emitter & bounded W^X arena.
 * Verifies:
 *  1. Forward/backward label linking, short/near Jcc, diamond/loop CFG, int32 overflow (JO).
 *  2. SSE2 scalar FP encoding (cvtsi2sd, addsd, mulsd, ucomisd NaN parity, XMM4..XMM15 REX).
 *  3. SysV ABI callee-saved register preservation (RBX, RBP, R12..R15) & 16B stack alignment.
 *  4. Out-of-range (>2 GiB) TJIT_PATCH_EXT_REL32 rejection & W^X RX restoration on error.
 *  5. Dual-ended Tier-1/Tier-2 sub-sliced reservation, max_bytes cap graceful NULL fallback,
 *     /proc/self/maps strict W^X verification (zero RWX, zero writable code chunks), and munmap cleanup.
 */

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif
#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif

#include "src/common/jit/tjit_arena.h"
#include "src/x86/common/jit/tjit_emit_x86_64.h"

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

/* Copy-paste of tjit.inc's publish_buf helper for standalone whitebox testing of patch relocations. */
static uint8_t *publish_buf_ex(TJitRuntime *jrt, const TJitBuf *b, int is_temp_t1)
{
    size_t len = b->len;
    size_t aligned_len = (len + 15u) & ~(size_t)15u;
    TJitChunk *ch = is_temp_t1 ? jrt->tier1_chunks : jrt->chunks;
    if (!ch || ch->used + aligned_len > ch->size) {
        ch = tjit_arena_new_chunk_ex(jrt, aligned_len, is_temp_t1);
        if (!ch)
            return NULL;
    }
    size_t pmask = tjit_os_page_size() - 1u;
    size_t dst_off = ch->used;
    size_t page_lo = dst_off & ~pmask;
    size_t page_hi = (dst_off + aligned_len + pmask) & ~pmask;
    if (tjit_wx_begin_write(ch, page_lo, page_hi) != 0)
        return NULL;
    uint8_t *dst = ch->base + dst_off;
    memcpy(dst, b->buf, len);
    for (uint32_t i = 0; i < b->patch_cnt; i++) {
        const TJitPatch *p = &b->patches[i];
        if (p->kind == TJIT_PATCH_EXT_REL32) {
            int64_t rel64 = (int64_t)p->target_addr - (int64_t)((uintptr_t)dst + p->disp_off + 4u);
            if (rel64 < INT32_MIN || rel64 > INT32_MAX) {
                tjit_wx_rollback(ch, page_lo, page_hi);
                return NULL;
            }
            int32_t rel32 = (int32_t)rel64;
            memcpy(dst + p->disp_off, &rel32, 4);
        }
    }
    size_t fill_end = (page_hi > ch->rx_end) ? (page_hi - dst_off) : aligned_len;
    if (fill_end > len)
        memset(dst + len, 0xCC, fill_end - len);
    if (tjit_wx_end_write_rx(jrt, ch, page_lo, page_hi) != 0)
        return NULL;
    ch->used += aligned_len;
    if (page_hi > ch->rx_end)
        ch->rx_end = page_hi;
    tjit_arch_flush_icache(dst, fill_end);
    ch->is_exec = 1;
    return dst;
}

static uint8_t *publish_sysv_fn(TJitRuntime *jrt, const TJitBuf *b, int is_fp_3rd)
{
    uint8_t *target = publish_buf_ex(jrt, b, 0);
#if defined(_WIN32)
    if (!target)
        return NULL;
    TJitBuf w;
    tb_init(&w);
    x_endbr64(&w);
    x_push(&w, X_RBP);
    x_mov_rr(&w, X_RBP, X_RSP);
    x_push(&w, X_RDI);
    x_push(&w, X_RSI);
    x_sub64_ri(&w, X_RSP, 160);
    for (int xr = 6; xr <= 15; xr++)
        x_movdqu_mr(&w, X_RSP, (xr - 6) * 16, xr);
    if (is_fp_3rd) {
        x_mov_rr(&w, X_RDI, X_R8);
    } else {
        x_mov_rr(&w, X_RDI, X_RCX);
        x_mov_rr(&w, X_RSI, X_RDX);
        x_mov_rr(&w, X_RDX, X_R8);
        x_mov_rr(&w, X_RCX, X_R9);
    }
    x_mov_ri64(&w, X_RAX, (uint64_t)(uintptr_t)target);
    x_call_reg(&w, X_RAX);
    for (int xr = 6; xr <= 15; xr++)
        x_movdqu_rm(&w, xr, X_RSP, (xr - 6) * 16);
    x_add64_ri(&w, X_RSP, 160);
    x_pop(&w, X_RSI);
    x_pop(&w, X_RDI);
    x_pop(&w, X_RBP);
    x_ret(&w);
    uint8_t *wrapped = (tb_link(&w) && !w.oom) ? publish_buf_ex(jrt, &w, 0) : NULL;
    tb_free(&w);
    return wrapped;
#else
    (void)is_fp_3rd;
    return target;
#endif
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
        if ((info.protection & rwx) == rwx)
            rwx_all++;
        if (range_hi > range_lo && lo < range_hi && hi > range_lo) {
            if ((info.protection & VM_PROT_WRITE) != 0)
                rw_in++;
            if ((info.protection & rwx) == (VM_PROT_READ | VM_PROT_EXECUTE))
                rx_in++;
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
#elif defined(_WIN32)
    int rwx_all = 0, rw_in = 0, rx_in = 0;
    uintptr_t cur = range_lo;
    while (cur < range_hi) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi)) == 0 || mbi.RegionSize == 0)
            break;
        if (mbi.State == MEM_COMMIT) {
            DWORD prot = mbi.Protect & 0xFFu;
            if (prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY)
                rwx_all++;
            if (prot == PAGE_READWRITE || prot == PAGE_WRITECOPY ||
                prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY)
                rw_in++;
            if (prot == PAGE_EXECUTE_READ)
                rx_in++;
        }
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= cur)
            break;
        cur = next;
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

/* T1: Loop + diamond + int32 signed overflow (JO) whitebox emitter test */
static int test_cfg_and_overflow(TJitRuntime *jrt)
{
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t loop_lbl = tb_new_label(c);
    int32_t done_lbl = tb_new_label(c);
    int32_t ovf_lbl = tb_new_label(c);

    /* int64_t fn(int32_t n, int32_t base): returns base + sum(1..n), or -999999 on int32 overflow */
    x_endbr64(c);
    x_mov32_rr(c, X_RAX, X_RSI); /* acc = base */
    x_mov_ri32(c, X_RCX, 1);     /* i = 1 */

    tb_bind(c, loop_lbl);
    x_cmp32_rr(c, X_RCX, X_RDI);
    x_jcc(c, X_CC_G, done_lbl);
    x_add32_rr(c, X_RAX, X_RCX);
    x_jcc(c, X_CC_O, ovf_lbl);
    x_add32_ri(c, X_RCX, 1);
    x_jmp(c, loop_lbl);

    tb_bind(c, ovf_lbl);
    x_mov_ri64(c, X_RAX, (uint64_t)(int64_t)-999999);
    x_ret(c);

    tb_bind(c, done_lbl);
    x_movsxd(c, X_RAX, X_RAX);
    x_ret(c);

    CHECK(tb_link(c) == 1, "tb_link CFG");
    typedef int64_t (*SumFn)(int32_t, int32_t);
    SumFn fn = (SumFn)(uintptr_t)publish_sysv_fn(jrt, c, 0);
    tb_free(c);
    CHECK(fn != NULL, "publish SumFn");

    CHECK(fn(100, 0) == 5050, "sum(1..100) == 5050");
    CHECK(fn(0, 42) == 42, "sum(1..0) + 42 == 42");
    CHECK(fn(5, 0x7ffffffa) == -999999, "int32 overflow triggers JO");
    CHECK(fn(2, 0x7ffffffa) == (int64_t)0x7ffffffd, "just below int32 max succeeds");
    return 0;
}

/* T2: SSE2 scalar FP + high XMM4..XMM15 REX encoding + NaN parity check */
static int test_sse2_and_high_xmm(TJitRuntime *jrt)
{
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t nan_lbl = tb_new_label(c);

    /* double fn(double a [xmm0], double b [xmm1], int32_t k [rdi]):
     * returns -1234.5 if a or b is NaN, else (a * b) + (double)k using XMM11 & XMM14! */
    x_endbr64(c);
    x_ucomisd(c, 0, 1);
    x_jcc(c, X_CC_P, nan_lbl);

    x_movapd_xx(c, 11, 0);
    x_mulsd(c, 11, 1);
    x_cvtsi2sd(c, 14, X_RDI);
    x_addsd(c, 11, 14);
    x_movapd_xx(c, 0, 11);
    x_ret(c);

    tb_bind(c, nan_lbl);
    union {
        double d;
        uint64_t u;
    } cnst;
    cnst.d = -1234.5;
    x_mov_ri64(c, X_RAX, cnst.u);
    x_movq_xr(c, 0, X_RAX);
    x_ret(c);

    CHECK(tb_link(c) == 1, "tb_link SSE2");
    typedef double (*FpFn)(double, double, int32_t);
    FpFn fn = (FpFn)(uintptr_t)publish_sysv_fn(jrt, c, 1);
    tb_free(c);
    CHECK(fn != NULL, "publish FpFn");

    CHECK(fabs(fn(2.5, 4.0, 7) - 17.0) < 1e-12, "(2.5 * 4.0) + 7 == 17.0");
    CHECK(fn(NAN, 3.0, 1) == -1234.5, "NaN LHS detected via X_CC_P");
    CHECK(fn(3.0, NAN, 1) == -1234.5, "NaN RHS detected via X_CC_P");
    return 0;
}

static uint64_t g_observed_rsp_mod16 = 99;
static uint64_t c_alignment_helper(uint64_t x)
{
    uintptr_t approx_sp = (uintptr_t)&x;
    g_observed_rsp_mod16 = (uint64_t)(approx_sp & 0u); /* compiler barrier */
    return x ^ UINT64_C(0x55aa55aa55aa55aa);
}

/* T3: Callee-saved GPR preservation (RBX, RBP, R12..R15) across C call */
static int test_callee_saved_abi(TJitRuntime *jrt)
{
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    /* uint64_t fn(uint64_t seed): clobbers RBX, R12..R15 inside frame, calls C helper, restores all */
    x_endbr64(c);
    x_push(c, X_RBP);
    x_mov_rr(c, X_RBP, X_RSP);
    x_push(c, X_RBX);
    x_push(c, X_R12);
    x_push(c, X_R13);
    x_push(c, X_R14);
    x_push(c, X_R15);
    x_sub64_ri(c, X_RSP, 24); /* 6 pushes (48B) + 8B ret + 24B = 80B (16B aligned!) */

    /* Check 16B RSP alignment before C call: test rsp, 15 == 0 */
    int32_t aligned_ok = tb_new_label(c);
    x_mov_rr(c, X_RAX, X_RSP);
    x_and32_ri(c, X_RAX, 15);
    x_jcc(c, X_CC_E, aligned_ok);
    tb_u8(c, 0x0F);
    tb_u8(c, 0x0B);
    tb_bind(c, aligned_ok);

    x_mov_ri64(c, X_RBX, UINT64_C(0x1111222233334444));
    x_mov_ri64(c, X_R12, UINT64_C(0x2222333344445555));
    x_mov_ri64(c, X_R13, UINT64_C(0x3333444455556666));
    x_mov_ri64(c, X_R14, UINT64_C(0x4444555566667777));
    x_mov_ri64(c, X_R15, UINT64_C(0x5555666677778888));

    x_add64_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)c_alignment_helper);
    x_call_c_reg(c, X_RAX);
    x_xor64_rr(c, X_RAX, X_R15);

    x_add64_ri(c, X_RSP, 24);
    x_pop(c, X_R15);
    x_pop(c, X_R14);
    x_pop(c, X_R13);
    x_pop(c, X_R12);
    x_pop(c, X_RBX);
    x_pop(c, X_RBP);
    x_ret(c);

    CHECK(tb_link(c) == 1, "tb_link ABI");
    typedef uint64_t (*AbiFn)(uint64_t);
    AbiFn fn = (AbiFn)(uintptr_t)publish_sysv_fn(jrt, c, 0);
    tb_free(c);
    CHECK(fn != NULL, "publish AbiFn");

    uint64_t got = fn(UINT64_C(0x10));
    uint64_t exp =
        ((UINT64_C(0x10) + UINT64_C(0x1111222233334444)) ^ UINT64_C(0x55aa55aa55aa55aa)) ^
        UINT64_C(0x5555666677778888);
    CHECK(got == exp, "ABI callee-saved + 16B alignment exact result");
    CHECK(g_observed_rsp_mod16 == 0, "helper invoked");
    return 0;
}

/* T4 & T5: Out-of-range rel32 rejection + Dual-ended Tier-1/Tier-2 exhaustion + /proc/self/maps W^X proof */
static int test_arena_wx_and_exhaustion(void)
{
    TJitRuntime small_jrt;
    memset(&small_jrt, 0, sizeof(small_jrt));
    small_jrt.max_bytes = 2u * TJIT_CHUNK_SIZE; /* 128 KiB: exactly 2 chunks total */

    /* 1. Publish a valid Tier-2 chunk (bottom-up) */
    TJitBuf b1;
    tb_init(&b1);
    x_endbr64(&b1);
    x_mov_ri32(&b1, X_RAX, 77);
    x_ret(&b1);
    CHECK(tb_link(&b1) == 1, "b1 link");
    uint8_t *p1 = publish_buf_ex(&small_jrt, &b1, 0);
    tb_free(&b1);
    CHECK(p1 != NULL, "Tier-2 chunk #1 published");
    CHECK(small_jrt.arena_res_base != NULL && small_jrt.arena_res_size == 2u * TJIT_CHUNK_SIZE,
          "PROT_NONE reservation created");

    /* 2. Inject out-of-range (>2 GiB) TJIT_PATCH_EXT_REL32 and verify NULL + RX restoration! */
    TJitBuf bad;
    tb_init(&bad);
    x_endbr64(&bad);
    tb_u8(&bad, 0xE8); /* CALL rel32 */
    uint32_t disp_off = bad.len;
    tb_u32(&bad, 0);
    x_ret(&bad);
    tb_add_patch_ex(&bad, disp_off, -1, (uint64_t)((uintptr_t)p1 ^ UINT64_C(0x400000000)),
                    TJIT_PATCH_EXT_REL32, 0);
    CHECK(publish_buf_ex(&small_jrt, &bad, 0) == NULL, "out-of-range rel32 rejected cleanly");
    CHECK(small_jrt.chunks->is_exec == 1, "chunk restored to RX after rel32 failure");
    tb_free(&bad);

    /* Verify p1 is still executable after failed publish! */
    typedef int (*RetFn)(void);
    CHECK(((RetFn)(uintptr_t)p1)() == 77, "p1 still executes cleanly after rejected patch");

    /* 3. Publish a Tier-1 temporary chunk (top-down) */
    TJitBuf b2;
    tb_init(&b2);
    x_endbr64(&b2);
    x_mov_ri32(&b2, X_RAX, 88);
    x_ret(&b2);
    CHECK(tb_link(&b2) == 1, "b2 link");
    uint8_t *p2 = publish_buf_ex(&small_jrt, &b2, 1);
    tb_free(&b2);
    CHECK(p2 != NULL, "Tier-1 chunk #2 published top-down");
    CHECK(p2 > p1, "top-down Tier-1 chunk sits above bottom-up Tier-2 chunk");
    CHECK(((RetFn)(uintptr_t)p2)() == 88, "p2 executes cleanly");

    /* 4. Audit /proc/self/maps while both chunks are live */
    uintptr_t res_lo = (uintptr_t)small_jrt.arena_res_base;
    uintptr_t res_hi = res_lo + small_jrt.arena_res_size;
    int rwx_all = -1, rw_in = -1, rx_in = -1;
    CHECK(inspect_proc_maps(res_lo, res_hi, &rwx_all, &rw_in, &rx_in) == 0, "read /proc/self/maps");
    CHECK(rwx_all == 0, "ZERO RWX pages in process");
    CHECK(rw_in == 0, "ZERO writable pages inside published JIT reservation");
    CHECK(rx_in >= 1, "published JIT reservation mapped r-xp");

    /* 5. Request >64 KiB buffer when 2/2 chunks are already allocated -> graceful NULL! */
    uint8_t *big_nop = (uint8_t *)malloc(TJIT_CHUNK_SIZE);
    CHECK(big_nop != NULL, "alloc big_nop");
    memset(big_nop, 0x90, TJIT_CHUNK_SIZE);
    big_nop[TJIT_CHUNK_SIZE - 1] = 0xC3;
    CHECK(tjit_arena_publish(&small_jrt, big_nop, TJIT_CHUNK_SIZE) == NULL,
          "max_bytes cap returns NULL cleanly without crashing");
    free(big_nop);

    /* 6. Tear down arena and verify complete munmap */
    tjit_arena_free_all(&small_jrt);
    CHECK(small_jrt.total_bytes == 0 && small_jrt.chunks == NULL && small_jrt.tier1_chunks == NULL,
          "arena counters reset to zero");
    CHECK(inspect_proc_maps(res_lo, res_hi, &rwx_all, &rw_in, &rx_in) == 0,
          "re-read /proc/self/maps");
    CHECK(rwx_all == 0 && rw_in == 0 && rx_in == 0, "reservation completely unmapped");

    /* 7. Audit tjit_arena_publish() directly: zero rw- tail pages across entire reservation */
    TJitRuntime pub_jrt;
    memset(&pub_jrt, 0, sizeof(pub_jrt));
    pub_jrt.max_bytes = 2u * TJIT_CHUNK_SIZE;
    TJitBuf pb;
    tb_init(&pb);
    x_endbr64(&pb);
    x_mov_ri32(&pb, X_RAX, 123);
    x_ret(&pb);
    CHECK(tb_link(&pb) == 1, "pb link");
    uint8_t *pp = tjit_arena_publish(&pub_jrt, pb.buf, pb.len);
    tb_free(&pb);
    CHECK(pp != NULL, "tjit_arena_publish succeeded");
    CHECK(((RetFn)(uintptr_t)pp)() == 123, "tjit_arena_publish code executes cleanly");
    uintptr_t pub_lo = (uintptr_t)pub_jrt.arena_res_base;
    uintptr_t pub_hi = pub_lo + pub_jrt.arena_res_size;
    CHECK(inspect_proc_maps(pub_lo, pub_hi, &rwx_all, &rw_in, &rx_in) == 0,
          "read maps after tjit_arena_publish");
    CHECK(rwx_all == 0, "ZERO RWX pages after tjit_arena_publish");
    CHECK(rw_in == 0, "ZERO rw- tail pages inside reservation after tjit_arena_publish");
    CHECK(rx_in >= 1, "published page mapped r-x after tjit_arena_publish");
    tjit_arena_free_all(&pub_jrt);
    CHECK(inspect_proc_maps(pub_lo, pub_hi, &rwx_all, &rw_in, &rx_in) == 0,
          "re-read maps after pub_jrt free");
    CHECK(rwx_all == 0 && rw_in == 0 && rx_in == 0, "pub_jrt reservation completely unmapped");
    return 0;
}

/* Test 2c: 8-bit 16B/cycle SSE2 PSUBB+PSUBUSB range & SSSE3 PSHUFB 8-bucket nibble bitmask scan */
static int test_ssse3_pshufb_nibble8_and_psubusb_scan(TJitRuntime *jrt)
{
#if !defined(__SSSE3__)
    if (!tjit_arch_has_ssse3())
        return 0;
#endif
    /* 8 simultaneous disjoint ASCII + Latin-1 buckets:
     *   b0: 0x09 ('\t'), b1: 0x20 (' '), b2: 0x28 ('('), b3: 0x7B ('{'),
     *   b4: 0x47 ('G'),   b5: 0xA0 (NBSP), b6: 0xC9 ('E-acute'), b7: 0xF1 ('n-tilde')
     * Note b1 (0x20) & b2 (0x28) share high nibble 2 -> merge into 1 row if desired, so pick 8 distinct high nibbles:
     *   0x09 (h=0,l=9), 0x20 (h=2,l=0), 0x3B (h=3,l=11 ';'), 0x47 (h=4,l=7 'G'),
     *   0x7B (h=7,l=11 '{'), 0xA0 (h=10,l=0), 0xC9 (h=12,l=9), 0xF1 (h=15,l=1)! */
    const uint8_t targets[8] = {0x09u, 0x20u, 0x3Bu, 0x47u, 0x7Bu, 0xA0u, 0xC9u, 0xF1u};
    /* Nibble-collision decoys sharing high or low nibbles with targets (e.g. 0x00, 0x29, 0x37, 0x4B, 0x71, 0xA9, 0xC0, 0xFB) */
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
    int32_t hit_lbl = tb_new_label(&jb);
    int32_t found_lbl = tb_new_label(&jb);
    int32_t miss_lbl = tb_new_label(&jb);

    x_endbr64(&jb);
    x_mov_rr(&jb, X_R10, X_RDI);
    x_mov_rr(&jb, X_R9, X_RDI);
    x_add64_rr(&jb, X_R9, X_RSI);

    x_movdqu_rm(&jb, 8, X_RDX, 0);
    x_movdqu_rm(&jb, 9, X_RDX, 16);
    x_mov_ri32(&jb, X_RAX, 0x0F0F0F0F);
    x_movd_xr(&jb, 10, X_RAX);
    x_pshufd(&jb, 10, 10, 0);
    x_pxor(&jb, 11, 11);

    x_lea(&jb, X_RAX, X_RDI, 16);
    x_cmp64_rr(&jb, X_RAX, X_R9);
    x_jcc(&jb, X_CC_A, tail_lbl);

    tb_bind(&jb, loop_lbl);
    x_movdqu_rm(&jb, 12, X_RDI, 0);
    x_movdqa_rr(&jb, 13, 12);
    x_psrlw_ri(&jb, 13, 4);
    x_pand(&jb, 12, 10);
    x_pand(&jb, 13, 10);
    x_movdqa_rr(&jb, 14, 8);
    x_pshufb(&jb, 14, 12);
    x_movdqa_rr(&jb, 12, 9);
    x_pshufb(&jb, 12, 13);
    x_pand(&jb, 14, 12);
    x_pcmpeqb(&jb, 14, 11);
    x_pmovmskb(&jb, X_RAX, 14);
    x_cmp32_ri(&jb, X_RAX, 0xFFFF);
    x_jcc(&jb, X_CC_NE, hit_lbl);
    x_add64_ri(&jb, X_RDI, 16);
    x_lea(&jb, X_RAX, X_RDI, 16);
    x_cmp64_rr(&jb, X_RAX, X_R9);
    x_jcc(&jb, X_CC_BE, loop_lbl);

    tb_bind(&jb, tail_lbl);
    x_cmp64_rr(&jb, X_RDI, X_R9);
    x_jcc(&jb, X_CC_AE, miss_lbl);
    x_movzx8_rm(&jb, X_RAX, X_RDI, 0);
    x_mov32_rr(&jb, X_RCX, X_RAX);
    x_and32_ri(&jb, X_RCX, 15);
    x_movzx8_rm_idx(&jb, X_R8, X_RDX, X_RCX, 0, 0);
    x_shr32_ri(&jb, X_RAX, 4);
    x_movzx8_rm_idx(&jb, X_RAX, X_RDX, X_RAX, 0, 16);
    x_test32_rr(&jb, X_R8, X_RAX);
    x_jcc(&jb, X_CC_NE, found_lbl);
    x_add64_ri(&jb, X_RDI, 1);
    x_jmp(&jb, tail_lbl);

    tb_bind(&jb, hit_lbl);
    x_xor32_ri(&jb, X_RAX, 0xFFFF);
    x_bsf32_rr(&jb, X_RAX, X_RAX);
    x_add64_rr(&jb, X_RDI, X_RAX);

    tb_bind(&jb, found_lbl);
    x_mov_rr(&jb, X_RAX, X_RDI);
    x_sub64_rr(&jb, X_RAX, X_R10);
    x_ret(&jb);

    tb_bind(&jb, miss_lbl);
    x_mov_ri64(&jb, X_RAX, (uint64_t)-1LL);
    x_ret(&jb);

    CHECK(tb_link(&jb) == 1, "ssse3 pshufb nibble8 link");
    typedef int64_t (*ScanNib8Fn)(const uint8_t *, size_t, const uint8_t *);
    ScanNib8Fn fn8 = (ScanNib8Fn)(uintptr_t)publish_sysv_fn(jrt, &jb, 0);
    tb_free(&jb);
    CHECK(fn8 != NULL, "ssse3 pshufb nibble8 publish");

    uint8_t buf[96];
    for (int t = 0; t < 8; t++) {
        for (int pos = 0; pos < 60; pos++) {
            for (int i = 0; i < 72; i++)
                buf[i] = decoys[(i + t) & 7];
            buf[pos] = targets[t];
            int64_t got = fn8(buf + 3, 51, lut);
            int64_t exp = (pos >= 3 && pos < 54) ? (int64_t)(pos - 3) : -1;
            CHECK(got == exp, "SSSE3 PSHUFB 8-bucket 8-bit nibble exact byte offset");
        }
    }

    /* Also test SSE2 PSUBB + PSUBUSB high-XMM unsigned byte range kernel ([0xC0..0xF6] Latin-1 range) */
    TJitBuf rb;
    tb_init(&rb);
    int32_t r_loop = tb_new_label(&rb), r_hit = tb_new_label(&rb), r_miss = tb_new_label(&rb);
    x_endbr64(&rb);
    x_mov_rr(&rb, X_R10, X_RDI);
    x_mov_rr(&rb, X_R9, X_RDI);
    x_add64_rr(&rb, X_R9, X_RSI);
    x_mov_ri32(&rb, X_RAX, (int32_t)0xC0C0C0C0u);
    x_movd_xr(&rb, 9, X_RAX);
    x_pshufd(&rb, 9, 9, 0);
    x_mov_ri32(&rb, X_RAX, (int32_t)0x36363636u); /* 0xF6 - 0xC0 = 0x36 */
    x_movd_xr(&rb, 10, X_RAX);
    x_pshufd(&rb, 10, 10, 0);
    x_pxor(&rb, 11, 11);
    tb_bind(&rb, r_loop);
    x_cmp64_rr(&rb, X_RDI, X_R9);
    x_jcc(&rb, X_CC_AE, r_miss);
    x_movdqu_rm(&rb, 12, X_RDI, 0);
    x_psubb(&rb, 12, 9);
    x_psubusb(&rb, 12, 10);
    x_pcmpeqb(&rb, 12, 11);
    x_pmovmskb(&rb, X_RAX, 12);
    x_test32_rr(&rb, X_RAX, X_RAX);
    x_jcc(&rb, X_CC_NE, r_hit);
    x_add64_ri(&rb, X_RDI, 16);
    x_jmp(&rb, r_loop);
    tb_bind(&rb, r_hit);
    x_bsf32_rr(&rb, X_RAX, X_RAX);
    x_add64_rr(&rb, X_RDI, X_RAX);
    x_mov_rr(&rb, X_RAX, X_RDI);
    x_sub64_rr(&rb, X_RAX, X_R10);
    x_ret(&rb);
    tb_bind(&rb, r_miss);
    x_mov_ri64(&rb, X_RAX, (uint64_t)-1LL);
    x_ret(&rb);
    CHECK(tb_link(&rb) == 1, "sse2 psubb/psubusb link");
    typedef int64_t (*ScanRng8Fn)(const uint8_t *, size_t);
    ScanRng8Fn rfn = (ScanRng8Fn)(uintptr_t)publish_sysv_fn(jrt, &rb, 0);
    tb_free(&rb);
    CHECK(rfn != NULL, "sse2 psubb/psubusb publish");
    for (int pos = 0; pos < 48; pos++) {
        for (int i = 0; i < 64; i++)
            buf[i] = (i & 1) ? 0xBFu : 0xF7u; /* exact boundary decoys lo-1 and hi+1! */
        buf[pos] = (pos & 1) ? 0xC0u : 0xF6u;
        CHECK(rfn(buf, 48) == pos, "SSE2 PSUBB+PSUBUSB exact unsigned byte range boundary");
    }
    return 0;
}

/* Test 2d: 8-bit & 16-bit 16B/cycle SIMD greedy quantifier stop-offset kernels (\w+ positive & [^\r\n\u2028\u2029]+ negated) */
static int test_simd_greedy_quant_stop_offsets(TJitRuntime *jrt)
{
    /* 1. 8-bit \w+ ([0-9], [a-z]|0x20, '_') polarity==1: advances until first non-word byte */
    TJitBuf qb8;
    tb_init(&qb8);
    int32_t vloop8 = tb_new_label(&qb8), qtail8 = tb_new_label(&qb8);
    int32_t vstop8 = tb_new_label(&qb8), qdone8 = tb_new_label(&qb8);

    x_endbr64(&qb8);
    x_mov_rr(&qb8, X_R10, X_RDI);
    x_mov_rr(&qb8, X_R9, X_RDI);
    x_add64_rr(&qb8, X_R9, X_RSI);

    x_lea(&qb8, X_RAX, X_RDI, 16);
    x_cmp64_rr(&qb8, X_RAX, X_R9);
    x_jcc(&qb8, X_CC_A, qtail8);

    x_mov_ri32(&qb8, X_RAX, 0x30303030);
    x_movd_xr(&qb8, 0, X_RAX);
    x_pshufd(&qb8, 0, 0, 0);
    x_mov_ri32(&qb8, X_RAX, 0x09090909);
    x_movd_xr(&qb8, 1, X_RAX);
    x_pshufd(&qb8, 1, 1, 0);
    x_mov_ri32(&qb8, X_RAX, 0x5F5F5F5F);
    x_movd_xr(&qb8, 2, X_RAX);
    x_pshufd(&qb8, 2, 2, 0);
    x_mov_ri32(&qb8, X_RAX, 0x61616161);
    x_movd_xr(&qb8, 4, X_RAX);
    x_pshufd(&qb8, 4, 4, 0);
    x_mov_ri32(&qb8, X_RAX, 0x19191919);
    x_movd_xr(&qb8, 5, X_RAX);
    x_pshufd(&qb8, 5, 5, 0);
    x_mov_ri32(&qb8, X_RAX, 0x20202020);
    x_movd_xr(&qb8, 8, X_RAX);
    x_pshufd(&qb8, 8, 8, 0);
    x_pxor(&qb8, 9, 9);

    tb_bind(&qb8, vloop8);
    x_movdqu_rm(&qb8, 10, X_RDI, 0);
    x_movdqa_rr(&qb8, 11, 10);
    x_psubb(&qb8, 11, 0);
    x_psubusb(&qb8, 11, 1);
    x_pcmpeqb(&qb8, 11, 9);
    x_movdqa_rr(&qb8, 12, 10);
    x_pcmpeqb(&qb8, 12, 2);
    x_por(&qb8, 11, 12);
    x_movdqa_rr(&qb8, 12, 10);
    x_por(&qb8, 12, 8);
    x_psubb(&qb8, 12, 4);
    x_psubusb(&qb8, 12, 5);
    x_pcmpeqb(&qb8, 12, 9);
    x_por(&qb8, 11, 12);
    x_pmovmskb(&qb8, X_RAX, 11);
    x_cmp32_ri(&qb8, X_RAX, 0xFFFF);
    x_jcc(&qb8, X_CC_NE, vstop8);
    x_add64_ri(&qb8, X_RDI, 16);
    x_lea(&qb8, X_RAX, X_RDI, 16);
    x_cmp64_rr(&qb8, X_RAX, X_R9);
    x_jcc(&qb8, X_CC_BE, vloop8);

    tb_bind(&qb8, qtail8);
    x_cmp64_rr(&qb8, X_RDI, X_R9);
    x_jcc(&qb8, X_CC_AE, qdone8);
    x_movzx8_rm(&qb8, X_RAX, X_RDI, 0);
    x_cmp32_ri(&qb8, X_RAX, '_');
    int32_t adv8 = tb_new_label(&qb8);
    x_jcc(&qb8, X_CC_E, adv8);
    x_mov32_rr(&qb8, X_RDX, X_RAX);
    x_sub32_ri(&qb8, X_RDX, '0');
    x_cmp32_ri(&qb8, X_RDX, 9);
    x_jcc(&qb8, X_CC_BE, adv8);
    x_or32_ri(&qb8, X_RAX, 0x20);
    x_sub32_ri(&qb8, X_RAX, 'a');
    x_cmp32_ri(&qb8, X_RAX, 25);
    x_jcc(&qb8, X_CC_A, qdone8);
    tb_bind(&qb8, adv8);
    x_add64_ri(&qb8, X_RDI, 1);
    x_jmp(&qb8, qtail8);

    tb_bind(&qb8, vstop8);
    x_xor32_ri(&qb8, X_RAX, 0xFFFF);
    x_bsf32_rr(&qb8, X_RAX, X_RAX);
    x_add64_rr(&qb8, X_RDI, X_RAX);

    tb_bind(&qb8, qdone8);
    x_mov_rr(&qb8, X_RAX, X_RDI);
    x_sub64_rr(&qb8, X_RAX, X_R10);
    x_ret(&qb8);

    CHECK(tb_link(&qb8) == 1, "simd greedy quant8 link");
    typedef int64_t (*Quant8Fn)(const uint8_t *, size_t);
    Quant8Fn qfn8 = (Quant8Fn)(uintptr_t)publish_sysv_fn(jrt, &qb8, 0);
    tb_free(&qb8);
    CHECK(qfn8 != NULL, "simd greedy quant8 publish");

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
            CHECK(got == run, "SIMD 8-bit \\w+ greedy quantifier exact stop length");
        }
    }

    /* 2. 16-bit REOP_dot (/.+/) polarity==0: stops at first {\n, \r, 0x2028, 0x2029} with 2*k byte offset */
    TJitBuf qb16;
    tb_init(&qb16);
    int32_t vloop16 = tb_new_label(&qb16), qtail16 = tb_new_label(&qb16);
    int32_t vstop16 = tb_new_label(&qb16), qdone16 = tb_new_label(&qb16);

    x_endbr64(&qb16);
    x_mov_rr(&qb16, X_R10, X_RDI);
    x_mov_rr(&qb16, X_R9, X_RDI);
    x_add64_rr(&qb16, X_R9, X_RSI);

    x_lea(&qb16, X_RAX, X_RDI, 16);
    x_cmp64_rr(&qb16, X_RAX, X_R9);
    x_jcc(&qb16, X_CC_A, qtail16);

    x_mov_ri32(&qb16, X_RAX, 0x000A000A);
    x_movd_xr(&qb16, 0, X_RAX);
    x_pshufd(&qb16, 0, 0, 0);
    x_mov_ri32(&qb16, X_RAX, 0x000D000D);
    x_movd_xr(&qb16, 2, X_RAX);
    x_pshufd(&qb16, 2, 2, 0);
    x_mov_ri32(&qb16, X_RAX, 0x20282028);
    x_movd_xr(&qb16, 4, X_RAX);
    x_pshufd(&qb16, 4, 4, 0);
    x_mov_ri32(&qb16, X_RAX, 0x00010001);
    x_movd_xr(&qb16, 5, X_RAX);
    x_pshufd(&qb16, 5, 5, 0);
    x_pxor(&qb16, 9, 9);

    tb_bind(&qb16, vloop16);
    x_movdqu_rm(&qb16, 10, X_RDI, 0);
    x_movdqa_rr(&qb16, 11, 10);
    x_pcmpeqw(&qb16, 11, 0);
    x_movdqa_rr(&qb16, 12, 10);
    x_pcmpeqw(&qb16, 12, 2);
    x_por(&qb16, 11, 12);
    x_movdqa_rr(&qb16, 12, 10);
    x_psubw(&qb16, 12, 4);
    x_psubusw(&qb16, 12, 5);
    x_pcmpeqw(&qb16, 12, 9);
    x_por(&qb16, 11, 12);
    x_pmovmskb(&qb16, X_RAX, 11);
    x_test32_rr(&qb16, X_RAX, X_RAX);
    x_jcc(&qb16, X_CC_NE, vstop16);
    x_add64_ri(&qb16, X_RDI, 16);
    x_lea(&qb16, X_RAX, X_RDI, 16);
    x_cmp64_rr(&qb16, X_RAX, X_R9);
    x_jcc(&qb16, X_CC_BE, vloop16);

    tb_bind(&qb16, qtail16);
    x_cmp64_rr(&qb16, X_RDI, X_R9);
    x_jcc(&qb16, X_CC_AE, qdone16);
    x_movzx16_rm(&qb16, X_RAX, X_RDI, 0);
    x_cmp32_ri(&qb16, X_RAX, 0x000A);
    x_jcc(&qb16, X_CC_E, qdone16);
    x_cmp32_ri(&qb16, X_RAX, 0x000D);
    x_jcc(&qb16, X_CC_E, qdone16);
    x_sub32_ri(&qb16, X_RAX, 0x2028);
    x_cmp32_ri(&qb16, X_RAX, 1);
    x_jcc(&qb16, X_CC_BE, qdone16);
    x_add64_ri(&qb16, X_RDI, 2);
    x_jmp(&qb16, qtail16);

    tb_bind(&qb16, vstop16);
    x_bsf32_rr(&qb16, X_RAX, X_RAX);
    x_add64_rr(&qb16, X_RDI, X_RAX);

    tb_bind(&qb16, qdone16);
    x_mov_rr(&qb16, X_RAX, X_RDI);
    x_sub64_rr(&qb16, X_RAX, X_R10);
    x_ret(&qb16);

    CHECK(tb_link(&qb16) == 1, "simd greedy quant16 link");
    typedef int64_t (*Quant16Fn)(const uint16_t *, size_t);
    Quant16Fn qfn16 = (Quant16Fn)(uintptr_t)publish_sysv_fn(jrt, &qb16, 0);
    tb_free(&qb16);
    CHECK(qfn16 != NULL, "simd greedy quant16 publish");

    static const uint16_t terms16[4] = {0x000Au, 0x000Du, 0x2028u, 0x2029u};
    static const uint16_t body16[4] = {0x4E2Du, 0x2027u, 0x202Au, 0xD83Du};
    uint16_t b16[64];
    for (int t = 0; t < 4; t++) {
        for (int run = 0; run <= 40; run++) {
            for (int i = 0; i < 48; i++)
                b16[i] = body16[(i + t) & 3];
            if (run < 40)
                b16[1 + run] = terms16[t];
            int64_t got = qfn16(b16 + 1, 40 * 2);
            CHECK(got == (int64_t)(run * 2),
                  "SIMD 16-bit REOP_dot greedy quantifier exact 2*k stop offset");
        }
    }
    return 0;
}

/* Test 2e: Clamped 8-bit & 16-bit 16B/cycle SIMD bounded greedy quantifier kernels (vec_loop + vec_clamped) */
static int test_simd_bounded_clamped_quant_stop_offsets(TJitRuntime *jrt)
{
    /* 1. 8-bit [0-9a-f]{0,cap} (RDI=buf, RSI=buf_len, RDX=cap_bytes): returns min(hex_run, buf_len, cap_bytes) */
    TJitBuf cb8;
    tb_init(&cb8);
    int32_t clamp_ok8 = tb_new_label(&cb8), vloop8 = tb_new_label(&cb8),
            vclamped8 = tb_new_label(&cb8);
    int32_t qtail8 = tb_new_label(&cb8), vstop8 = tb_new_label(&cb8), qdone8 = tb_new_label(&cb8),
            adv8 = tb_new_label(&cb8);

    x_endbr64(&cb8);
    x_mov_rr(&cb8, X_R10, X_RDI); /* start */
    x_mov_rr(&cb8, X_R9, X_RDI);
    x_add64_rr(&cb8, X_R9, X_RSI); /* cbuf_end */
    x_mov_rr(&cb8, X_RAX, X_RSI);
    x_cmp64_rr(&cb8, X_RAX, X_RDX);
    x_jcc(&cb8, X_CC_BE, clamp_ok8);
    x_mov_rr(&cb8, X_RAX, X_RDX);
    tb_bind(&cb8, clamp_ok8);
    x_mov_rr(&cb8, X_R11, X_RDI);
    x_add64_rr(&cb8, X_R11, X_RAX); /* scan_end */

    x_lea(&cb8, X_RAX, X_RDI, 16);
    x_cmp64_rr(&cb8, X_RAX, X_R9);
    x_jcc(&cb8, X_CC_A, qtail8);
    x_lea(&cb8, X_RAX, X_RDI, 4);
    x_cmp64_rr(&cb8, X_RAX, X_R11);
    x_jcc(&cb8, X_CC_A, qtail8);

    x_mov_ri32(&cb8, X_RAX, 0x30303030);
    x_movd_xr(&cb8, 0, X_RAX);
    x_pshufd(&cb8, 0, 0, 0);
    x_mov_ri32(&cb8, X_RAX, 0x09090909);
    x_movd_xr(&cb8, 1, X_RAX);
    x_pshufd(&cb8, 1, 1, 0);
    x_mov_ri32(&cb8, X_RAX, 0x61616161);
    x_movd_xr(&cb8, 2, X_RAX);
    x_pshufd(&cb8, 2, 2, 0);
    x_mov_ri32(&cb8, X_RAX, 0x05050505);
    x_movd_xr(&cb8, 3, X_RAX);
    x_pshufd(&cb8, 3, 3, 0);
    x_mov_ri32(&cb8, X_RAX, 0x20202020);
    x_movd_xr(&cb8, 8, X_RAX);
    x_pshufd(&cb8, 8, 8, 0);
    x_pxor(&cb8, 9, 9);

    x_lea(&cb8, X_RAX, X_RDI, 16);
    x_cmp64_rr(&cb8, X_RAX, X_R11);
    x_jcc(&cb8, X_CC_A, vclamped8);

    tb_bind(&cb8, vloop8);
    x_movdqu_rm(&cb8, 10, X_RDI, 0);
    x_movdqa_rr(&cb8, 11, 10);
    x_psubb(&cb8, 11, 0);
    x_psubusb(&cb8, 11, 1);
    x_pcmpeqb(&cb8, 11, 9);
    x_movdqa_rr(&cb8, 12, 10);
    x_por(&cb8, 12, 8);
    x_psubb(&cb8, 12, 2);
    x_psubusb(&cb8, 12, 3);
    x_pcmpeqb(&cb8, 12, 9);
    x_por(&cb8, 11, 12);
    x_pmovmskb(&cb8, X_RAX, 11);
    x_cmp32_ri(&cb8, X_RAX, 0xFFFF);
    x_jcc(&cb8, X_CC_NE, vstop8);
    x_add64_ri(&cb8, X_RDI, 16);
    x_lea(&cb8, X_RAX, X_RDI, 16);
    x_cmp64_rr(&cb8, X_RAX, X_R11);
    x_jcc(&cb8, X_CC_BE, vloop8);

    x_cmp64_rr(&cb8, X_RDI, X_R11);
    x_jcc(&cb8, X_CC_AE, qdone8);
    x_lea(&cb8, X_RAX, X_RDI, 16);
    x_cmp64_rr(&cb8, X_RAX, X_R9);
    x_jcc(&cb8, X_CC_A, qtail8);

    tb_bind(&cb8, vclamped8);
    x_movdqu_rm(&cb8, 10, X_RDI, 0);
    x_movdqa_rr(&cb8, 11, 10);
    x_psubb(&cb8, 11, 0);
    x_psubusb(&cb8, 11, 1);
    x_pcmpeqb(&cb8, 11, 9);
    x_movdqa_rr(&cb8, 12, 10);
    x_por(&cb8, 12, 8);
    x_psubb(&cb8, 12, 2);
    x_psubusb(&cb8, 12, 3);
    x_pcmpeqb(&cb8, 12, 9);
    x_por(&cb8, 11, 12);
    x_pmovmskb(&cb8, X_RAX, 11);
    x_cmp32_ri(&cb8, X_RAX, 0xFFFF);
    x_jcc(&cb8, X_CC_NE, vstop8);
    x_mov_rr(&cb8, X_RDI, X_R11);
    x_jmp(&cb8, qdone8);

    tb_bind(&cb8, qtail8);
    x_cmp64_rr(&cb8, X_RDI, X_R11);
    x_jcc(&cb8, X_CC_AE, qdone8);
    x_movzx8_rm(&cb8, X_RAX, X_RDI, 0);
    x_mov32_rr(&cb8, X_RCX, X_RAX);
    x_sub32_ri(&cb8, X_RCX, '0');
    x_cmp32_ri(&cb8, X_RCX, 9);
    x_jcc(&cb8, X_CC_BE, adv8);
    x_or32_ri(&cb8, X_RAX, 0x20);
    x_sub32_ri(&cb8, X_RAX, 'a');
    x_cmp32_ri(&cb8, X_RAX, 5);
    x_jcc(&cb8, X_CC_A, qdone8);
    tb_bind(&cb8, adv8);
    x_add64_ri(&cb8, X_RDI, 1);
    x_jmp(&cb8, qtail8);

    tb_bind(&cb8, vstop8);
    x_xor32_ri(&cb8, X_RAX, 0xFFFF);
    x_bsf32_rr(&cb8, X_RAX, X_RAX);
    x_add64_rr(&cb8, X_RDI, X_RAX);
    x_cmp64_rr(&cb8, X_RDI, X_R11);
    x_jcc(&cb8, X_CC_BE, qdone8);
    x_mov_rr(&cb8, X_RDI, X_R11);

    tb_bind(&cb8, qdone8);
    x_mov_rr(&cb8, X_RAX, X_RDI);
    x_sub64_rr(&cb8, X_RAX, X_R10);
    x_ret(&cb8);

    CHECK(tb_link(&cb8) == 1, "clamped simd quant8 link");
    typedef int64_t (*ClampedQuant8Fn)(const uint8_t *, size_t, size_t);
    ClampedQuant8Fn cfn8 = (ClampedQuant8Fn)(uintptr_t)publish_sysv_fn(jrt, &cb8, 0);
    tb_free(&cb8);
    CHECK(cfn8 != NULL, "clamped simd quant8 publish");

    static const size_t caps8[7] = {2, 6, 8, 12, 16, 23, 39};
    static const uint8_t hex_chars[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                          '8', '9', 'a', 'B', 'c', 'D', 'e', 'F'};
    uint8_t hb[80];
    for (int ci = 0; ci < 7; ci++) {
        size_t cap = caps8[ci];
        for (size_t blen = 10; blen <= 48; blen += 19) {
            for (size_t run = 0; run <= blen; run++) {
                for (int i = 0; i < 72; i++)
                    hb[i] = hex_chars[i & 15];
                if (run < blen)
                    hb[2 + run] = (run & 1) ? '-' : 'g';
                int64_t got = cfn8(hb + 2, blen, cap);
                int64_t exp = (int64_t)((run < cap) ? run : cap);
                CHECK(got == exp,
                      "Clamped SIMD 8-bit [0-9a-f]{0,cap} exact vec_clamped stop length");
            }
        }
    }
    return 0;
}

/* Test 2f: Lookahead-terminator-guided 8-bit 16B/cycle SIMD lazy `.*?"` kernel (~S_cont = {'\n', '\r', '"'}) */
static int test_simd_lazy_terminator_quant_stop_offsets(TJitRuntime *jrt)
{
    TJitBuf lb;
    tb_init(&lb);
    int32_t vloop = tb_new_label(&lb), qtail = tb_new_label(&lb);
    int32_t vstop = tb_new_label(&lb), lstop = tb_new_label(&lb), lfail = tb_new_label(&lb);

    x_endbr64(&lb);
    x_mov_rr(&lb, X_R10, X_RDI);
    x_mov_rr(&lb, X_R9, X_RDI);
    x_add64_rr(&lb, X_R9, X_RSI);

    x_lea(&lb, X_RAX, X_RDI, 16);
    x_cmp64_rr(&lb, X_RAX, X_R9);
    x_jcc(&lb, X_CC_A, qtail);

    x_mov_ri32(&lb, X_RAX, 0x0A0A0A0A);
    x_movd_xr(&lb, 0, X_RAX);
    x_pshufd(&lb, 0, 0, 0);
    x_mov_ri32(&lb, X_RAX, 0x0D0D0D0D);
    x_movd_xr(&lb, 2, X_RAX);
    x_pshufd(&lb, 2, 2, 0);
    x_mov_ri32(&lb, X_RAX, 0x22222222);
    x_movd_xr(&lb, 4, X_RAX);
    x_pshufd(&lb, 4, 4, 0);

    tb_bind(&lb, vloop);
    x_movdqu_rm(&lb, 10, X_RDI, 0);
    x_movdqa_rr(&lb, 11, 10);
    x_pcmpeqb(&lb, 11, 0);
    x_movdqa_rr(&lb, 12, 10);
    x_pcmpeqb(&lb, 12, 2);
    x_por(&lb, 11, 12);
    x_movdqa_rr(&lb, 12, 10);
    x_pcmpeqb(&lb, 12, 4);
    x_por(&lb, 11, 12);
    x_pmovmskb(&lb, X_RAX, 11);
    x_test32_rr(&lb, X_RAX, X_RAX);
    x_jcc(&lb, X_CC_NE, vstop);
    x_add64_ri(&lb, X_RDI, 16);
    x_lea(&lb, X_RAX, X_RDI, 16);
    x_cmp64_rr(&lb, X_RAX, X_R9);
    x_jcc(&lb, X_CC_BE, vloop);

    tb_bind(&lb, qtail);
    x_cmp64_rr(&lb, X_RDI, X_R9);
    x_jcc(&lb, X_CC_AE, lfail);
    x_movzx8_rm(&lb, X_RAX, X_RDI, 0);
    x_cmp32_ri(&lb, X_RAX, '\n');
    x_jcc(&lb, X_CC_E, lfail);
    x_cmp32_ri(&lb, X_RAX, '\r');
    x_jcc(&lb, X_CC_E, lfail);
    x_cmp32_ri(&lb, X_RAX, '"');
    x_jcc(&lb, X_CC_E, lstop);
    x_add64_ri(&lb, X_RDI, 1);
    x_jmp(&lb, qtail);

    tb_bind(&lb, vstop);
    x_bsf32_rr(&lb, X_RAX, X_RAX);
    x_add64_rr(&lb, X_RDI, X_RAX);
    x_movzx8_rm(&lb, X_RAX, X_RDI, 0);
    x_cmp32_ri(&lb, X_RAX, '"');
    x_jcc(&lb, X_CC_NE, lfail);

    tb_bind(&lb, lstop);
    x_mov_rr(&lb, X_RAX, X_RDI);
    x_sub64_rr(&lb, X_RAX, X_R10);
    x_ret(&lb);

    tb_bind(&lb, lfail);
    x_mov_ri64(&lb, X_RAX, (uint64_t)-1LL);
    x_ret(&lb);

    CHECK(tb_link(&lb) == 1, "lazy simd quant8 link");
    typedef int64_t (*LazyQ8Fn)(const uint8_t *, size_t);
    LazyQ8Fn lfn = (LazyQ8Fn)(uintptr_t)publish_sysv_fn(jrt, &lb, 0);
    tb_free(&lb);
    CHECK(lfn != NULL, "lazy simd quant8 publish");

    uint8_t buf[80];
    static const uint8_t kinds[3] = {'"', '\n', '\r'};
    for (int k = 0; k < 3; k++) {
        for (int pos = 0; pos <= 50; pos++) {
            for (int i = 0; i < 68; i++)
                buf[i] = (uint8_t)('a' + (i % 23));
            if (pos < 50)
                buf[3 + pos] = kinds[k];
            int64_t got = lfn(buf + 3, 50);
            int64_t exp = (pos < 50 && kinds[k] == '"') ? (int64_t)pos : -1;
            CHECK(got == exp, "SIMD 8-bit lazy .*?\" terminator stop vs newline rejection");
        }
    }
    return 0;
}

/* Whitebox verification of 8-bit & 16-bit SSE2 First+Last Dual-Character SIMD Anchor Scanner
 * including multi-hit false-first+last in-chunk bit clearing (`ecx &= ecx - 1`). */
static int test_simd_first_last_anchor_offsets(TJitRuntime *jrt)
{
    /* 1. 8-bit case-insensitive 8-byte anchor "bearer: " (`first='b'|0x20`, `last=' '` at +7) */
    TJitBuf ab8;
    tb_init(&ab8);
    int32_t vloop = tb_new_label(&ab8), vhit = tb_new_label(&ab8), vnext = tb_new_label(&ab8);
    int32_t stail = tb_new_label(&ab8), snext = tb_new_label(&ab8), matched = tb_new_label(&ab8),
            fail = tb_new_label(&ab8);

    /* RDI = buf, RSI = byte_len -> return byte offset of match or -1 */
    x_mov_rr(&ab8, X_R10, X_RDI);
    x_mov_rr(&ab8, X_RDX, X_RSI);
    x_add64_rr(&ab8, X_RSI, X_RDI); /* RSI = end (caller-saved!) */
    x_cmp64_ri(&ab8, X_RDX, 8);
    x_jcc(&ab8, X_CC_B, fail);
    x_lea(&ab8, X_R11, X_RSI, -8); /* R11 = scalar_limit */
    x_cmp64_ri(&ab8, X_RDX, 7 + 16);
    x_jcc(&ab8, X_CC_B, stail);
    x_lea(&ab8, X_R9, X_RSI, -(7 + 16)); /* R9 = vec_limit */

    x_mov_ri32(&ab8, X_RAX, (int32_t)((uint32_t)'b' * 0x01010101u));
    x_movd_xr(&ab8, 0, X_RAX);
    x_pshufd(&ab8, 0, 0, 0);
    x_mov_ri32(&ab8, X_RAX, (int32_t)((uint32_t)' ' * 0x01010101u));
    x_movd_xr(&ab8, 1, X_RAX);
    x_pshufd(&ab8, 1, 1, 0);
    x_mov_ri32(&ab8, X_RAX, 0x20202020);
    x_movd_xr(&ab8, 2, X_RAX);
    x_pshufd(&ab8, 2, 2, 0);

    tb_bind(&ab8, vloop);
    x_movdqu_rm(&ab8, 3, X_R10, 0);
    x_movdqu_rm(&ab8, 4, X_R10, 7);
    x_por(&ab8, 3, 2);
    x_pcmpeqb(&ab8, 3, 0);
    x_pcmpeqb(&ab8, 4, 1);
    x_pand(&ab8, 3, 4);
    x_pmovmskb(&ab8, X_RCX, 3);
    x_test32_rr(&ab8, X_RCX, X_RCX);
    x_jcc(&ab8, X_CC_NE, vhit);
    x_add64_ri(&ab8, X_R10, 16);
    x_cmp64_rr(&ab8, X_R10, X_R9);
    x_jcc(&ab8, X_CC_BE, vloop);
    x_jmp(&ab8, stail);

    tb_bind(&ab8, vhit);
    x_bsf32_rr(&ab8, X_RAX, X_RCX);
    x_mov_rr(&ab8, X_R8, X_R10);
    x_add64_rr(&ab8, X_R8, X_RAX);
    /* Verify middle "earer:" ([1..6]): "eare" (4B |0x20) + "r:" (2B |0x0020) */
    x_mov32_rm(&ab8, X_RAX, X_R8, 1);
    x_or32_ri(&ab8, X_RAX, 0x20202020);
    x_cmp32_ri(&ab8, X_RAX, (int32_t)('e' | ('a' << 8) | ('r' << 16) | ('e' << 24)));
    x_jcc(&ab8, X_CC_NE, vnext);
    x_movzx16_rm(&ab8, X_RAX, X_R8, 5);
    x_or32_ri(&ab8, X_RAX, 0x0020);
    x_cmp32_ri(&ab8, X_RAX, (int32_t)('r' | (':' << 8)));
    x_jcc(&ab8, X_CC_NE, vnext);
    x_jmp(&ab8, matched);

    tb_bind(&ab8, vnext);
    x_lea(&ab8, X_RDX, X_RCX, -1);
    x_and32_rr(&ab8, X_RCX, X_RDX);
    x_jcc(&ab8, X_CC_NE, vhit);
    x_add64_ri(&ab8, X_R10, 16);
    x_cmp64_rr(&ab8, X_R10, X_R9);
    x_jcc(&ab8, X_CC_BE, vloop);

    tb_bind(&ab8, stail);
    x_cmp64_rr(&ab8, X_R10, X_R11);
    x_jcc(&ab8, X_CC_A, fail);
    x_movzx8_rm(&ab8, X_RAX, X_R10, 0);
    x_or32_ri(&ab8, X_RAX, 0x20);
    x_cmp32_ri(&ab8, X_RAX, 'b');
    x_jcc(&ab8, X_CC_NE, snext);
    x_movzx8_rm(&ab8, X_RAX, X_R10, 7);
    x_cmp32_ri(&ab8, X_RAX, ' ');
    x_jcc(&ab8, X_CC_NE, snext);
    x_mov32_rm(&ab8, X_RAX, X_R10, 1);
    x_or32_ri(&ab8, X_RAX, 0x20202020);
    x_cmp32_ri(&ab8, X_RAX, (int32_t)('e' | ('a' << 8) | ('r' << 16) | ('e' << 24)));
    x_jcc(&ab8, X_CC_NE, snext);
    x_movzx16_rm(&ab8, X_RAX, X_R10, 5);
    x_or32_ri(&ab8, X_RAX, 0x0020);
    x_cmp32_ri(&ab8, X_RAX, (int32_t)('r' | (':' << 8)));
    x_jcc(&ab8, X_CC_NE, snext);
    x_mov_rr(&ab8, X_R8, X_R10);
    x_jmp(&ab8, matched);

    tb_bind(&ab8, snext);
    x_add64_ri(&ab8, X_R10, 1);
    x_jmp(&ab8, stail);

    tb_bind(&ab8, matched);
    x_mov_rr(&ab8, X_RAX, X_R8);
    x_sub64_rr(&ab8, X_RAX, X_RDI);
    x_ret(&ab8);

    tb_bind(&ab8, fail);
    x_mov_ri64(&ab8, X_RAX, (uint64_t)-1LL);
    x_ret(&ab8);

    CHECK(tb_link(&ab8) == 1, "simd first+last anchor8 link");
    typedef int64_t (*Anchor8Fn)(const uint8_t *, size_t);
    Anchor8Fn fn8 = (Anchor8Fn)(uintptr_t)publish_sysv_fn(jrt, &ab8, 0);
    tb_free(&ab8);
    CHECK(fn8 != NULL, "simd first+last anchor8 publish");

    /* Fill haystack with dense false `Bxxxxxx ` decoys matching BOTH first ('B') and last (' ' at +7)! */
    uint8_t hay[96];
    for (int pos = 0; pos <= 56; pos++) {
        for (int i = 0; i < 80; i++)
            hay[i] = ((i & 7) == 0) ? 'B' : (((i & 7) == 7) ? ' ' : 'x');
        if (pos <= 55)
            memcpy(hay + 1 + pos, "BeArEr: ", 8);
        int64_t got = fn8(hay + 1, 64);
        int64_t exp = (pos <= 55) ? pos : -1;
        CHECK(got == exp, "SSE2 first+last anchor8 exact offset across same-chunk Bxxxxxx decoys");
    }
    return 0;
}

/* Whitebox verification of SSSE3 8-Bucket Teddy Dual-Position Nibble Fingerprint Multi-Pattern Scanner
 * on `{"GET", "POST", "PUT", "DELETE"}` (`pos0=0`, `pos1=2`), verifying ZERO cross-bucket false positives
 * on `"GXS"`, `"GXL"`, `"PXL"`, `"DXT"`, `"DXS"` decoys and exact offset across alignments 0..48. */
static int test_ssse3_teddy_dual_nibble_multi_pattern_scan(TJitRuntime *jrt)
{
#if !defined(__SSSE3__)
    if (!tjit_arch_has_ssse3())
        return 0;
#endif

    static const char *pats[4] = {"GET", "POST", "PUT", "DELETE"};
    static const uint8_t plen[4] = {3, 4, 3, 6};
    uint8_t lut0[32], lut1[32];
    memset(lut0, 0, 32);
    memset(lut1, 0, 32);
    for (int b = 0; b < 4; b++) {
        uint8_t c0 = (uint8_t)pats[b][0], c2 = (uint8_t)pats[b][2];
        lut0[c0 & 15u] |= (uint8_t)(1u << b);
        lut0[16u + (c0 >> 4)] |= (uint8_t)(1u << b);
        lut1[c2 & 15u] |= (uint8_t)(1u << b);
        lut1[16u + (c2 >> 4)] |= (uint8_t)(1u << b);
    }

    TJitBuf tb;
    tb_init(&tb);
    int32_t vloop = tb_new_label(&tb), vhit = tb_new_label(&tb), fail = tb_new_label(&tb);
    /* fn(RDI=buf, RSI=len, RDX=lut0, RCX=lut1) -> first Teddy (B0 & B1) lane byte offset or -1
     * Caller-saved only: RAX, RCX, RDX, RSI, RDI, R8, R9, R10, R11! */
    x_cmp64_ri(&tb, X_RSI, 18);
    x_jcc(&tb, X_CC_B, fail);
    x_mov_rr(&tb, X_R10, X_RDI);
    x_lea(&tb, X_R9, X_RDI, -18);
    x_add64_rr(&tb, X_R9, X_RSI); /* R9 = vec_limit = buf + len - 18 */

    x_movdqu_rm(&tb, 0, X_RDX, 0);
    x_movdqu_rm(&tb, 1, X_RDX, 16);
    x_movdqu_rm(&tb, 2, X_RCX, 0);
    x_movdqu_rm(&tb, 3, X_RCX, 16);
    x_mov_ri32(&tb, X_RAX, 0x0F0F0F0F);
    x_movd_xr(&tb, 4, X_RAX);
    x_pshufd(&tb, 4, 4, 0);
    x_pxor(&tb, 5, 5);

    tb_bind(&tb, vloop);
    x_movdqu_rm(&tb, 6, X_R10, 0);
    x_movdqa_rr(&tb, 7, 6);
    x_psrlw_ri(&tb, 7, 4);
    x_pand(&tb, 6, 4);
    x_pand(&tb, 7, 4);
    x_movdqa_rr(&tb, 8, 0);
    x_pshufb(&tb, 8, 6);
    x_movdqa_rr(&tb, 6, 1);
    x_pshufb(&tb, 6, 7);
    x_pand(&tb, 8, 6);

    x_movdqu_rm(&tb, 6, X_R10, 2);
    x_movdqa_rr(&tb, 7, 6);
    x_psrlw_ri(&tb, 7, 4);
    x_pand(&tb, 6, 4);
    x_pand(&tb, 7, 4);
    x_movdqa_rr(&tb, 9, 2);
    x_pshufb(&tb, 9, 6);
    x_movdqa_rr(&tb, 6, 3);
    x_pshufb(&tb, 6, 7);
    x_pand(&tb, 9, 6);

    x_pand(&tb, 8, 9);
    x_pcmpeqb(&tb, 8, 5);
    x_pmovmskb(&tb, X_RAX, 8);
    x_xor32_ri(&tb, X_RAX, 0xFFFF);
    x_jcc(&tb, X_CC_NE, vhit);
    x_add64_ri(&tb, X_R10, 16);
    x_cmp64_rr(&tb, X_R10, X_R9);
    x_jcc(&tb, X_CC_BE, vloop);

    tb_bind(&tb, fail);
    x_mov_ri64(&tb, X_RAX, (uint64_t)-1LL);
    x_ret(&tb);

    tb_bind(&tb, vhit);
    x_bsf32_rr(&tb, X_RAX, X_RAX);
    x_add64_rr(&tb, X_R10, X_RAX);
    x_mov_rr(&tb, X_RAX, X_R10);
    x_sub64_rr(&tb, X_RAX, X_RDI);
    x_ret(&tb);

    CHECK(tb_link(&tb) == 1, "ssse3 teddy8 link");
    typedef int64_t (*Teddy8Fn)(const uint8_t *, size_t, const uint8_t *, const uint8_t *);
    Teddy8Fn tfn = (Teddy8Fn)(uintptr_t)publish_sysv_fn(jrt, &tb, 0);
    tb_free(&tb);
    CHECK(tfn != NULL, "ssse3 teddy8 publish");

    /* Fill haystack with cross-bucket decoys "GXS PXL DXT DXS " (pos0 in one bucket, pos2 in ANOTHER bucket!) */
    static const char *decoys = "GXS PXL DXT DXS ";
    uint8_t hay[96];
    for (int pi = 0; pi < 4; pi++) {
        for (int pos = 0; pos <= 46; pos++) {
            for (int i = 0; i < 80; i++)
                hay[i] = (uint8_t)decoys[i & 15];
            /* Break any accidental boundary cross-pair right at overwrite edges */
            if (pos <= 45)
                memcpy(hay + 1 + pos, pats[pi], plen[pi]);
            int64_t got = tfn(hay + 1, 64, lut0, lut1);
            int64_t exp = (pos <= 45) ? pos : -1;
            CHECK(got == exp,
                  "SSSE3 Teddy 8-bucket dual-nibble zero cross-bucket FP & exact offset");
        }
    }
    return 0;
}

/* Test 2i: Zero-Backtrack GPR-Direct Capture Staging (R15/RBP/R13) & Failed-Probe Null Preservation */
static int test_zero_bt_gpr_direct_capture_commit(TJitRuntime *jrt)
{
    /* Simulates zero-bt search for /([a-z]+)=([0-9]+)/:
     *   RDI = buf, RSI = len, RDX = capture[6]
     *   Stages saved_search_cptr & cap[0]/cap[2] in R15, cap[3] in RBP, cap[4] in [RSP+0], cap[1]/cap[5] in R13,
     *   NEVER touching capture[] on failed probes ("abc=XYZ"), and commits all 6 slots only at match! */
    TJitBuf zb;
    tb_init(&zb);
    int32_t scan_lbl = tb_new_label(&zb), k_loop = tb_new_label(&zb), k_done = tb_new_label(&zb);
    int32_t v_loop = tb_new_label(&zb), v_done = tb_new_label(&zb);
    int32_t no_match = tb_new_label(&zb), ret0 = tb_new_label(&zb), epilogue = tb_new_label(&zb);

    x_endbr64(&zb);
    x_push(&zb, X_RBP);
    x_push(&zb, X_R12);
    x_push(&zb, X_R13);
    x_push(&zb, X_R14);
    x_push(&zb, X_R15);
    x_sub64_ri(&zb, X_RSP, 16); /* 5*8 + 8 + 16 = 64B (16B aligned) */

    x_mov_rr(&zb, X_R13, X_RDI); /* cptr */
    x_mov_rr(&zb, X_R14, X_RDI);
    x_add64_rr(&zb, X_R14, X_RSI); /* cbuf_end */
    x_mov_rr(&zb, X_R12, X_RDX);   /* capture */

    tb_bind(&zb, scan_lbl);
    x_cmp64_rr(&zb, X_R13, X_R14);
    x_jcc(&zb, X_CC_AE, ret0);
    x_mov_rr(&zb, X_R15, X_R13); /* saved_search_cptr = cap[0] = cap[2] in GPR R15 */

    tb_bind(&zb, k_loop);
    x_cmp64_rr(&zb, X_R13, X_R14);
    x_jcc(&zb, X_CC_AE, k_done);
    x_movzx8_rm(&zb, X_RAX, X_R13, 0);
    x_sub32_ri(&zb, X_RAX, 'a');
    x_cmp32_ri(&zb, X_RAX, 25);
    x_jcc(&zb, X_CC_A, k_done);
    x_add64_ri(&zb, X_R13, 1);
    x_jmp(&zb, k_loop);

    tb_bind(&zb, k_done);
    x_cmp64_rr(&zb, X_R13, X_R15);
    x_jcc(&zb, X_CC_BE, no_match);
    x_mov_rr(&zb, X_RBP, X_R13); /* cap[3] staged in freed GPR RBP! */

    x_cmp64_rr(&zb, X_R13, X_R14);
    x_jcc(&zb, X_CC_AE, no_match);
    x_movzx8_rm(&zb, X_RAX, X_R13, 0);
    x_cmp32_ri(&zb, X_RAX, '=');
    x_jcc(&zb, X_CC_NE, no_match);
    x_add64_ri(&zb, X_R13, 1);
    x_mov_mr(&zb, X_RSP, 0, X_R13); /* cap[4] staged on L1 stack slot */

    tb_bind(&zb, v_loop);
    x_cmp64_rr(&zb, X_R13, X_R14);
    x_jcc(&zb, X_CC_AE, v_done);
    x_movzx8_rm(&zb, X_RAX, X_R13, 0);
    x_sub32_ri(&zb, X_RAX, '0');
    x_cmp32_ri(&zb, X_RAX, 9);
    x_jcc(&zb, X_CC_A, v_done);
    x_add64_ri(&zb, X_R13, 1);
    x_jmp(&zb, v_loop);

    tb_bind(&zb, v_done);
    x_cmp64_rm(&zb, X_R13, X_RSP, 0);
    x_jcc(&zb, X_CC_BE, no_match);

    /* REOP_match: burst commit all 6 capture pointers from R15, RBP, [RSP+0], R13 */
    x_mov_mr(&zb, X_R12, 0, X_R15);
    x_mov_mr(&zb, X_R12, 8, X_R13);
    x_mov_mr(&zb, X_R12, 16, X_R15);
    x_mov_mr(&zb, X_R12, 24, X_RBP);
    x_mov_rm(&zb, X_RAX, X_RSP, 0);
    x_mov_mr(&zb, X_R12, 32, X_RAX);
    x_mov_mr(&zb, X_R12, 40, X_R13);
    x_mov_ri32(&zb, X_RAX, 1);
    x_jmp(&zb, epilogue);

    tb_bind(&zb, no_match);
    x_mov_rr(&zb, X_R13, X_R15);
    x_add64_ri(&zb, X_R13, 1);
    x_jmp(&zb, scan_lbl);

    tb_bind(&zb, ret0);
    x_xor32_rr(&zb, X_RAX, X_RAX);
    tb_bind(&zb, epilogue);
    x_add64_ri(&zb, X_RSP, 16);
    x_pop(&zb, X_R15);
    x_pop(&zb, X_R14);
    x_pop(&zb, X_R13);
    x_pop(&zb, X_R12);
    x_pop(&zb, X_RBP);
    x_ret(&zb);

    CHECK(tb_link(&zb) == 1, "zero_bt gpr direct link");
    typedef int (*ZbtCapFn)(const uint8_t *, size_t, const uint8_t **);
    ZbtCapFn zfn = (ZbtCapFn)(uintptr_t)publish_sysv_fn(jrt, &zb, 0);
    tb_free(&zb);
    CHECK(zfn != NULL, "zero_bt gpr direct publish");

    const char *miss_in = "foo=BAR baz=QUX no_digits_here";
    const uint8_t *caps[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
    CHECK(zfn((const uint8_t *)miss_in, strlen(miss_in), caps) == 0, "zero_bt miss ret 0");
    for (int i = 0; i < 6; i++)
        CHECK(caps[i] == NULL, "zero_bt failed probes never dirty capture[]");

    const char *hit_in = "bad=XYZ key=4096!";
    const uint8_t *base = (const uint8_t *)hit_in;
    CHECK(zfn(base, strlen(hit_in), caps) == 1, "zero_bt hit after failed probe");
    CHECK(caps[0] == base + 8 && caps[1] == base + 16, "zero_bt cap[0..1] exact");
    CHECK(caps[2] == base + 8 && caps[3] == base + 11, "zero_bt cap[2..3] R15/RBP exact");
    CHECK(caps[4] == base + 12 && caps[5] == base + 16, "zero_bt cap[4..5] staged/R13 exact");
    return 0;
}

int main(void)
{
    TJitRuntime jrt;
    memset(&jrt, 0, sizeof(jrt));
    jrt.max_bytes = 4u * 1024u * 1024u;

    if (test_cfg_and_overflow(&jrt) != 0)
        return 1;
    if (test_sse2_and_high_xmm(&jrt) != 0)
        return 1;
    if (test_ssse3_pshufb_nibble8_and_psubusb_scan(&jrt) != 0)
        return 1;
    if (test_simd_greedy_quant_stop_offsets(&jrt) != 0)
        return 1;
    if (test_simd_bounded_clamped_quant_stop_offsets(&jrt) != 0)
        return 1;
    if (test_simd_lazy_terminator_quant_stop_offsets(&jrt) != 0)
        return 1;
    if (test_simd_first_last_anchor_offsets(&jrt) != 0)
        return 1;
    if (test_ssse3_teddy_dual_nibble_multi_pattern_scan(&jrt) != 0)
        return 1;
    if (test_zero_bt_gpr_direct_capture_commit(&jrt) != 0)
        return 1;
    if (test_callee_saved_abi(&jrt) != 0)
        return 1;
    tjit_arena_free_all(&jrt);

    if (test_arena_wx_and_exhaustion() != 0)
        return 1;

    printf("TJIT_X86_EMITTER_WX_PASS\n");
    return 0;
}
