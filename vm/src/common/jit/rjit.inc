/* QuickJS-Turbo RegExp JIT (RJIT) — Linux 64-bit 8-bit Native Compiler.
 * Strictly opt-in (-DQJS_BASELINE_JIT=ON) and runtime-gated (QJS_BASELINE_JIT=1).
 * Strict W^X: code arena chunks are never simultaneously PROT_WRITE | PROT_EXEC. */
#if defined(QJS_RJIT_ARCH_OK)

#if defined(_M_X64) && !defined(__x86_64__)
#define __x86_64__ 1
#define QJS_RJIT_UNDEF_X86_64 1
#endif

#if !defined(_WIN32)
#include <pthread.h>
#endif
#include "src/common/internal/interpreter-env.h"
#include "src/common/jit/tjit_arena.h"
#include "jit/tjit_emit_arch.h"

typedef intptr_t (*RJitEntryFn)(REExecContext *s, uint8_t **capture, const uint8_t *cptr,
                                const uint8_t *entry, const uint8_t *lookahead);
static TJIT_NO_SAN_FUNC inline int rjit_invoke_entry(RJitEntryFn fn, REExecContext *s,
                                                     uint8_t **capture, const uint8_t *cptr,
                                                     const uint8_t *entry, const uint8_t *lookahead)
{
    return (int)fn(s, capture, cptr, entry, lookahead);
}

#define RJIT_CACHE_SIZE 4096u
#define RJIT_CACHE_MASK (RJIT_CACHE_SIZE - 1u)
#define RJIT_SIG_CACHE_SIZE 1024u
#define RJIT_SIG_CACHE_MASK (RJIT_SIG_CACHE_SIZE - 1u)
#define RJIT_MAX_BITMAPS 512u

typedef struct RJitCacheEntry {
    const uint8_t *bc_buf;
    const uint8_t *entry;
    const uint8_t *lookahead;
    uint64_t sig0;
    uint64_t sig1;
    uint32_t body_len;
    uint16_t flags;
    uint8_t cap_count;
    uint8_t is_search;
    uint8_t cbuf_type;
    uint8_t state; /* 0=empty, 1=seen_once, 2=compiled, 3=failed */
    uint8_t has_sticky_filter;
    uint8_t zbt_flags; /* bit0 = is_zero_bt, bit1 = all_caps_mandatory */
    uint64_t start_bm[4];
    RJitEntryFn fn;
} RJitCacheEntry;

/* H1: Pointer-free full-bytecode content-signature cache entry.
 * Since rjit_compile_8bit never embeds bc_buf/entry/filter/lookahead addresses in
 * generated machine code (entry & lookahead are passed via RCX/R8 at invocation),
 * dynamic `new RegExp(...)` instances with identical bytecode reuse compiled RX code
 * on their very first execution with 0 recompilation and 0 SYS_mprotect calls. */
typedef struct RJitSigEntry {
    uint64_t full_hash0;
    uint64_t full_hash1;
    uint8_t *bc_copy;
    uint32_t total_bc_len;
    uint32_t body_len;
    uint32_t entry_off;
    int32_t lookahead_off;
    int32_t filter_off;
    uint16_t flags;
    uint8_t cap_count;
    uint8_t is_search;
    uint8_t cbuf_type;
    uint8_t state; /* 0=empty, 1=seen_once, 2=compiled, 3=failed */
    uint8_t has_sticky_filter;
    uint8_t zbt_flags; /* bit0 = is_zero_bt, bit1 = all_caps_mandatory */
    uint64_t start_bm[4];
    RJitEntryFn fn;
} RJitSigEntry;

typedef struct RJitGlobal {
    int inited;
    int enabled;
    volatile int lock;
    TJitRuntime arena;
    RJitCacheEntry cache[RJIT_CACHE_SIZE];
    RJitSigEntry sig_cache[RJIT_SIG_CACHE_SIZE];
} RJitGlobal;

typedef struct RJitTLSState {
    RJitGlobal *inst;
    uint64_t tls_inst_id;
    uint64_t seen_global_free_gen;
    int8_t state; /* 0=uninit, -1=disabled, 1=enabled */
    uint8_t busy;
    uint16_t pad16;
    uint32_t zbt_la_compile_cnt;
    uint64_t bc_free_gen;
    uint64_t bc_addr_gen[128];
    REExecContext ctx;
    uint32_t zbt_exec_shape_hits[2];
    uint32_t zbt_exec_shape_caps;
    uint32_t zbt_exec_shape_groups_hits;
    uint32_t zbt_exec_shape_indices_hits;
    uint32_t zbt_exec_shape_match_hits;
    uint32_t zbt_test_search_hits[2];
    uint32_t zbt_test_hits;
    uint32_t zbt_search_hits;
    uint32_t zbt_bool_fusion_hits;
} RJitTLSState;

/* 64-byte alignment satisfies Android 64-bit Bionic PT_TLS >= 64 and consolidates
 * all RJIT TLS accesses into a single PIC-safe TLSDESC / emutls base lookup. */
static TJIT_ALIGNAS(64) TJIT_THREAD_LOCAL RJitTLSState rjit_tls;

#if defined(_WIN32)
static DWORD rjit_fls_index = FLS_OUT_OF_INDEXES;
static INIT_ONCE rjit_fls_once = INIT_ONCE_STATIC_INIT;
static void rjit_tls_dtor(void *ptr);

static VOID WINAPI rjit_fls_dtor(PVOID ptr)
{
    rjit_tls_dtor(ptr);
}

static BOOL CALLBACK rjit_make_fls_key(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    rjit_fls_index = FlsAlloc(rjit_fls_dtor);
    return TRUE;
}
#else
static pthread_key_t rjit_pthread_key;
static pthread_once_t rjit_pthread_once = PTHREAD_ONCE_INIT;
static int rjit_pthread_key_ready = 0;
static void rjit_tls_dtor(void *ptr);

static void rjit_make_key(void)
{
    if (pthread_key_create(&rjit_pthread_key, rjit_tls_dtor) == 0)
        __atomic_store_n(&rjit_pthread_key_ready, 1, __ATOMIC_RELEASE);
}

static __attribute__((constructor)) void rjit_lib_init(void)
{
    (void)pthread_once(&rjit_pthread_once, rjit_make_key);
}
#endif

#if defined(TJIT_HAS_FAST_THREAD_ID)
#define RJIT_PIN_SLOTS 4u
/* Slot tp states: 0u = free, 1u = claiming/busy, 2u = reclaimed tombstone, >2u = active thread ID. */
static uintptr_t rjit_pinned_tp[RJIT_PIN_SLOTS];
static uintptr_t rjit_pinned_ptr[RJIT_PIN_SLOTS];

static __attribute__((noinline)) RJitTLSState *rjit_tls_ptr_slow(uintptr_t tp)
{
    RJitTLSState *tls = &rjit_tls;
    if (likely(tp > 2u)) {
        int dtor_armed = 0;
#if defined(_WIN32)
        (void)InitOnceExecuteOnce(&rjit_fls_once, rjit_make_fls_key, NULL, NULL);
        if (rjit_fls_index != FLS_OUT_OF_INDEXES) {
            if (FlsGetValue(rjit_fls_index) != NULL ||
                FlsSetValue(rjit_fls_index, (PVOID)(uintptr_t)1u))
                dtor_armed = 1;
        }
#else
        (void)pthread_once(&rjit_pthread_once, rjit_make_key);
        if (__atomic_load_n(&rjit_pthread_key_ready, __ATOMIC_ACQUIRE)) {
            if (pthread_getspecific(rjit_pthread_key) != NULL ||
                pthread_setspecific(rjit_pthread_key, (void *)(uintptr_t)1u) == 0)
                dtor_armed = 1;
        }
#endif
        if (dtor_armed) {
            int already_pinned = 0;
            for (uint32_t i = 0u; i < RJIT_PIN_SLOTS; i++) {
                if (__atomic_load_n(&rjit_pinned_tp[i], __ATOMIC_ACQUIRE) == tp) {
                    already_pinned = 1;
                    break;
                }
            }
            for (uint32_t i = 0u; !already_pinned && i < RJIT_PIN_SLOTS; i++) {
                uintptr_t cur = __atomic_load_n(&rjit_pinned_tp[i], __ATOMIC_ACQUIRE);
                if (cur == 0u || cur == 2u) {
                    uintptr_t expected = cur;
                    if (__atomic_compare_exchange_n(&rjit_pinned_tp[i], &expected, (uintptr_t)1u,
                                                    false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                        __atomic_store_n(&rjit_pinned_ptr[i], (uintptr_t)tls, __ATOMIC_RELAXED);
                        __atomic_store_n(&rjit_pinned_tp[i], tp, __ATOMIC_RELEASE);
                        break;
                    }
                }
            }
        }
    }
    return tls;
}

static inline __attribute__((always_inline)) RJitTLSState *rjit_tls_ptr(void)
{
    uintptr_t tp = tjit_arch_fast_thread_id();
    if (likely(tp > 2u)) {
        if (likely(__atomic_load_n(&rjit_pinned_tp[0], __ATOMIC_ACQUIRE) == tp))
            return (RJitTLSState *)__atomic_load_n(&rjit_pinned_ptr[0], __ATOMIC_RELAXED);
        for (uint32_t i = 1u; i < RJIT_PIN_SLOTS; i++) {
            if (__atomic_load_n(&rjit_pinned_tp[i], __ATOMIC_ACQUIRE) == tp)
                return (RJitTLSState *)__atomic_load_n(&rjit_pinned_ptr[i], __ATOMIC_RELAXED);
        }
    }
    return rjit_tls_ptr_slow(tp);
}
#else
static inline __attribute__((const)) RJitTLSState *rjit_tls_ptr(void)
{
    return &rjit_tls;
}
#endif

static uint64_t rjit_next_tls_id = 1;
static uint64_t rjit_global_free_gen = 1;

static void rjit_sync_global_invalidation(RJitTLSState *tls, RJitGlobal *rg)
{
    uint64_t ggen = __atomic_load_n(&rjit_global_free_gen, __ATOMIC_ACQUIRE);
    if (likely(tls->seen_global_free_gen == ggen))
        return;
    for (uint32_t i = 0; i < RJIT_CACHE_SIZE; i++) {
        RJitCacheEntry *e = &rg->cache[i];
        if (e->state != 0 || e->bc_buf != NULL) {
            e->has_sticky_filter = 0;
            e->state = 0;
            e->bc_buf = NULL;
            e->entry = NULL;
            e->fn = NULL;
        }
    }
    for (uint32_t k = 0; k < 128u; k++)
        tls->bc_addr_gen[k]++;
    tls->bc_free_gen++;
    tls->seen_global_free_gen = ggen;
}

static void rjit_tls_dtor(void *ptr)
{
#if defined(TJIT_HAS_FAST_THREAD_ID)
    uintptr_t tp = tjit_arch_fast_thread_id();
    if (tp > 2u) {
        for (uint32_t i = 0u; i < RJIT_PIN_SLOTS; i++) {
            if (__atomic_load_n(&rjit_pinned_tp[i], __ATOMIC_ACQUIRE) == tp) {
                __atomic_store_n(&rjit_pinned_tp[i], (uintptr_t)2u, __ATOMIC_RELEASE);
                break;
            }
        }
    }
#endif
    if (!ptr || ptr == (void *)(uintptr_t)1u)
        return;
    RJitGlobal *g = (RJitGlobal *)ptr;
#if defined(_WIN32) || !defined(__ANDROID__) || (defined(__ANDROID_API__) && __ANDROID_API__ >= 29)
    RJitTLSState *tls = &rjit_tls;
    if (tls->inst == g) {
        tls->inst = NULL;
        tls->tls_inst_id = 0ULL;
#if defined(_WIN32)
        /* FLS callbacks fire on fiber exit; keep OS-thread RJIT usable for peer fibers. */
        tls->state = 0;
#else
        tls->state = -1;
#endif
    }
#endif
    for (uint32_t i = 0; i < RJIT_SIG_CACHE_SIZE; i++)
        free(g->sig_cache[i].bc_copy);
    tjit_arena_free_all(&g->arena);
    free(g);
}

#if defined(_MSC_VER)
int lre_rjit_rt_allowed_default(void *opaque)
{
    (void)opaque;
    return 1;
}
extern int lre_rjit_rt_allowed(void *opaque);
#pragma comment(linker, "/alternatename:lre_rjit_rt_allowed=lre_rjit_rt_allowed_default")
#elif defined(_WIN32)
__attribute__((weak)) int lre_rjit_rt_allowed(void *opaque)
{
    (void)opaque;
    return 1;
}
#else
__attribute__((weak, visibility("hidden"))) int lre_rjit_rt_allowed(void *opaque)
{
    (void)opaque;
    return 1;
}
#endif

static inline RJitGlobal *rjit_get_tls(int create_if_enabled)
{
    RJitTLSState *tls = rjit_tls_ptr();
    if (unlikely(tls->state < 0))
        return NULL;
    if (likely(tls->inst != NULL)) {
        if (unlikely(!tls->inst->arena.enabled)) {
            tls->state = -1;
            return NULL;
        }
        rjit_sync_global_invalidation(tls, tls->inst);
        return tls->inst;
    }
    if (tls->state == 0) {
        const char *env = getenv("QJS_BASELINE_JIT");
        if ((env &&
             (env[0] == '0' || env[0] == 'n' || env[0] == 'N' || env[0] == 'f' || env[0] == 'F')) ||
            js_interp_env_is_set("QJS_DISABLE_INTERP_FRAME",
                                 "QJS_DISABLE_" QJS_INTERP_PREVIOUS_MARKER "_FRAME")) {
            tls->state = -1;
            return NULL;
        }
        tls->state = 1;
    }
    if (!create_if_enabled)
        return NULL;
    RJitGlobal *g = (RJitGlobal *)calloc(1, sizeof(RJitGlobal));
    if (!g)
        return NULL;
    g->inited = 1;
    g->enabled = 1;
    g->arena.enabled = 1;
    g->arena.max_bytes = 16u * 1024u * 1024u;
#if defined(_WIN32)
    (void)InitOnceExecuteOnce(&rjit_fls_once, rjit_make_fls_key, NULL, NULL);
    if (rjit_fls_index != FLS_OUT_OF_INDEXES)
        (void)FlsSetValue(rjit_fls_index, g);
#else
    (void)pthread_once(&rjit_pthread_once, rjit_make_key);
    if (__atomic_load_n(&rjit_pthread_key_ready, __ATOMIC_ACQUIRE))
        (void)pthread_setspecific(rjit_pthread_key, g);
#endif
    if (tls->tls_inst_id == 0ULL)
        tls->tls_inst_id = __atomic_fetch_add(&rjit_next_tls_id, 1ULL, __ATOMIC_RELAXED);
    tls->seen_global_free_gen = __atomic_load_n(&rjit_global_free_gen, __ATOMIC_ACQUIRE);
    tls->inst = g;
    return g;
}

static int rjit_opcode_len(const uint8_t *bc, uint32_t pos, uint32_t len)
{
    int op = bc[pos];
    if (op >= REOP_COUNT)
        return -1;
    switch (op) {
    case REOP_range:
    case REOP_range_i: {
        if (pos + 3 > len)
            return -1;
        uint32_t n = get_u16(bc + pos + 1);
        if (n == 0 || pos + 3 + 4 * n > len)
            return -1;
        return (int)(3 + 4 * n);
    }
    case REOP_range32:
    case REOP_range32_i: {
        if (pos + 3 > len)
            return -1;
        uint32_t n = get_u16(bc + pos + 1);
        if (n == 0 || pos + 3 + 8 * n > len)
            return -1;
        return (int)(3 + 8 * n);
    }
    case REOP_back_reference:
    case REOP_back_reference_i:
    case REOP_backward_back_reference:
    case REOP_backward_back_reference_i: {
        if (pos + 2 > len)
            return -1;
        uint32_t n = bc[pos + 1];
        if (pos + 2 + n > len)
            return -1;
        return (int)(2 + n);
    }
    case REOP_search_lookahead: {
        unsigned sl = re_search_lookahead_size(bc + pos, len - pos, false);
        return sl ? (int)sl : -1;
    }
    default: {
        int sz = reopcode_info[op].size;
        if (sz <= 0 || pos + (uint32_t)sz > len)
            return -1;
        return sz;
    }
    }
}

static int32_t rjit_branch_target(const uint8_t *bc, uint32_t pos, int op)
{
    switch (op) {
    case REOP_goto:
    case REOP_split_goto_first:
    case REOP_split_next_first:
    case REOP_split_guard_goto_first:
    case REOP_split_guard_next_first:
    case REOP_lookahead:
    case REOP_negative_lookahead:
        return (int32_t)(pos + 5) + (int32_t)get_u32(bc + pos + 1);
    case REOP_loop:
        return (int32_t)(pos + 6) + (int32_t)get_u32(bc + pos + 2);
    case REOP_loop_split_goto_first:
    case REOP_loop_split_next_first:
    case REOP_loop_check_adv_split_goto_first:
    case REOP_loop_check_adv_split_next_first:
        return (int32_t)(pos + 10) + (int32_t)get_u32(bc + pos + 6);
    default:
        return -1;
    }
}

/* C runtime helpers called only on rare stack growth / timeout / search_lookahead */
static intptr_t rjit_grow_stack(REExecContext *s, StackElem **psp, StackElem **pbp, size_t need)
{
    size_t sp_off = (size_t)(*psp - s->stack_buf);
    size_t bp_off = (size_t)(*pbp - s->stack_buf);
    if (stack_realloc(s, sp_off + need))
        return LRE_RET_MEMORY_ERROR;
    *psp = s->stack_buf + sp_off;
    *pbp = s->stack_buf + bp_off;
    return 0;
}

static intptr_t rjit_poll_timeout_helper(REExecContext *s)
{
    s->interrupt_counter = INTERRUPT_COUNTER_INIT;
    if (lre_check_timeout(s->opaque))
        return LRE_RET_TIMEOUT;
    return 0;
}

static intptr_t rjit_search_lookahead_helper(REExecContext *s, const uint8_t *meta,
                                             const uint8_t *cptr)
{
    return (intptr_t)re_test_search_lookahead(s, meta, cptr);
}

static const uint8_t *rjit_scan_lookahead_helper(REExecContext *s, const uint8_t *meta,
                                                 const uint8_t *cptr, int *pstatus)
{
    const uint8_t *pos = cptr;
    int r = re_scan_search_lookahead(s, meta, &pos, true);
    *pstatus = r;
    return (r == 1) ? pos : NULL;
}

/* YARR Y4: Lookahead & 8-bit Backreference helpers (bp_word = byte_off | ((uint64_t)type << 61)) */
#define RJIT_BP_TYPE_SHIFT 61u
#define RJIT_BP_OFF_MASK ((1ULL << RJIT_BP_TYPE_SHIFT) - 1ULL)

static void *rjit_lookahead_match_helper(REExecContext *s, StackElem **psp, StackElem **pbp,
                                         const uint8_t **pcptr)
{
    StackElem *sp = *psp;
    StackElem *bp = *pbp;
    StackElem *sp_top = sp;
    void *resume_ip = NULL;
    const uint8_t *cptr = *pcptr;
    for (;;) {
        StackElem *sp1 = sp;
        sp = bp;
        resume_ip = (void *)sp[-3].ptr;
        cptr = sp[-2].ptr;
        uint64_t bw = (uint64_t)sp[-1].val;
        uint64_t type = bw >> RJIT_BP_TYPE_SHIFT;
        bp = (StackElem *)((uint8_t *)s->stack_buf + (bw & RJIT_BP_OFF_MASK));
        sp[-1].ptr = (uint8_t *)sp1;
        sp -= 3;
        if (type == RE_EXEC_STATE_LOOKAHEAD)
            break;
    }
    if (sp != s->stack_buf) {
        StackElem *sp1 = sp;
        while (sp1 < sp_top) {
            StackElem *next_sp = (StackElem *)sp1[2].ptr;
            sp1 += 3;
            while (sp1 < next_sp)
                *sp++ = *sp1++;
        }
    }
    *psp = sp;
    *pbp = bp;
    *pcptr = cptr;
    return resume_ip;
}

static void rjit_neg_lookahead_match_helper(REExecContext *s, uint8_t **capture, StackElem **psp,
                                            StackElem **pbp)
{
    StackElem *sp = *psp;
    StackElem *bp = *pbp;
    for (;;) {
        while (sp > bp) {
            capture[sp[-2].val] = sp[-1].ptr;
            sp -= 2;
        }
        uint64_t bw = (uint64_t)sp[-1].val;
        uint64_t type = bw >> RJIT_BP_TYPE_SHIFT;
        bp = (StackElem *)((uint8_t *)s->stack_buf + (bw & RJIT_BP_OFF_MASK));
        sp -= 3;
        if (type == RE_EXEC_STATE_NEGATIVE_LOOKAHEAD)
            break;
    }
    *psp = sp;
    *pbp = bp;
}

static const uint8_t *rjit_backref8_helper(REExecContext *s, uint8_t **capture, const uint8_t *cptr,
                                           const uint8_t *pc, int is_icase)
{
    int n = pc[1];
    const uint8_t *cbuf_end = s->cbuf_end;
    for (int i = 0; i < n; i++) {
        uint32_t val = pc[2 + i];
        if (val >= (uint32_t)s->capture_count)
            return NULL;
        const uint8_t *start = capture[2 * val];
        const uint8_t *end = capture[2 * val + 1];
        if (start && end) {
            size_t len = (size_t)(end - start);
            if ((size_t)(cbuf_end - cptr) < len)
                return NULL;
            if (!is_icase) {
                if (len && memcmp(start, cptr, len) != 0)
                    return NULL;
                return cptr + len;
            } else {
                for (size_t k = 0; k < len; k++) {
                    if (lre_canonicalize(start[k], s->is_unicode) !=
                        lre_canonicalize(cptr[k], s->is_unicode))
                        return NULL;
                }
                return cptr + len;
            }
        }
    }
    return cptr;
}

static inline int rjit_simd_quant_enabled(void)
{
    static int cached = -1;
    if (unlikely(cached < 0)) {
        const char *e = getenv("QJS_RJIT_DISABLE_SIMD_QUANT");
        cached = (e && e[0] == '1') ? 0 : 1;
    }
    return cached;
}

static inline int rjit_bounded_simd_quant_enabled(void)
{
    static int cached = -1;
    if (unlikely(cached < 0)) {
        const char *e = getenv("QJS_RJIT_DISABLE_BOUNDED_SIMD_QUANT");
        cached = (e && e[0] == '1') ? 0 : 1;
    }
    return cached && rjit_simd_quant_enabled();
}

static inline int rjit_lazy_simd_quant_enabled(void)
{
    static int cached = -1;
    if (unlikely(cached < 0)) {
        const char *e = getenv("QJS_RJIT_DISABLE_LAZY_SIMD_QUANT");
        cached = (e && e[0] == '1') ? 0 : 1;
    }
    return cached && rjit_simd_quant_enabled();
}

static inline int rjit_simd_anchor_enabled(void)
{
    static int cached = -1;
    if (unlikely(cached < 0)) {
        const char *e = getenv("QJS_RJIT_DISABLE_SIMD_ANCHOR");
        cached = (e && e[0] == '1') ? 0 : 1;
    }
    return cached;
}

static inline int rjit_simd_teddy_enabled(void)
{
    static int cached = -1;
    if (unlikely(cached < 0)) {
        const char *e = getenv("QJS_RJIT_DISABLE_SIMD_TEDDY");
        cached = (e && e[0] == '1') ? 0 : 1;
    }
    return cached;
}

static inline int rjit_zero_bt_enabled(void)
{
    static int cached = -1;
    if (unlikely(cached < 0)) {
        const char *e = getenv("QJS_RJIT_DISABLE_ZERO_BT");
        cached = (e && e[0] == '1') ? 0 : 1;
    }
    return cached;
}

static inline int rjit_is_tail_match(const uint8_t *entry, uint32_t bc_len, uint32_t pc)
{
    while (pc + 2u <= bc_len && entry[pc] == REOP_save_end)
        pc += 2u;
    return (pc < bc_len && entry[pc] == REOP_match) ? 1 : 0;
}

static inline int rjit_is_zbt_end_match(const uint8_t *entry, uint32_t bc_len, uint32_t pc)
{
    while (pc + 2u <= bc_len && entry[pc] == REOP_save_end)
        pc += 2u;
    if (pc >= bc_len)
        return 0;
    int op = entry[pc];
    return (op == REOP_match || op == REOP_lookahead_match || op == REOP_negative_lookahead_match)
               ? 1
               : 0;
}

static inline int rjit_is_single_quant_atom_op(int lop)
{
    return (lop == REOP_any || lop == REOP_dot || lop == REOP_char || lop == REOP_char_i ||
            lop == REOP_char32 || lop == REOP_char32_i || lop == REOP_space ||
            lop == REOP_not_space || lop == REOP_range || lop == REOP_range_i ||
            lop == REOP_range32 || lop == REOP_range32_i);
}

static int rjit_has_external_target_in_span2(const uint8_t *entry, uint32_t bc_len, uint32_t skip1,
                                             uint32_t skip2, uint32_t span_lo, uint32_t span_hi)
{
    for (uint32_t p = 0; p < bc_len;) {
        int op_p = entry[p];
        int sz_p = rjit_opcode_len(entry, p, bc_len);
        if (sz_p <= 0)
            return 1;
        if (p != skip1 && p != skip2) {
            int32_t bt = rjit_branch_target(entry, p, op_p);
            if (bt >= 0 && (uint32_t)bt >= span_lo && (uint32_t)bt < span_hi)
                return 1;
        }
        p += (uint32_t)sz_p;
    }
    return 0;
}

/* Recognizes bounded greedy single-atom loops starting at REOP_set_i32:
 *   1) X{m}   : REOP_set_i32(reg, m) + <atom X> + REOP_loop(reg, atom_pc)
 *   2) X{m,n} : REOP_set_i32(reg, n) + <atom X> + REOP_loop_split_goto_first(reg, n - m, atom_pc)
 *   3) X{m,}  : REOP_set_i32(reg, INT32_MAX) + <atom X> + REOP_loop_split_goto_first(reg, INT32_MAX - m, atom_pc)
 * Because compute_register_count allocates `reg` on a strict lexical stack (pushed at set_i32, popped at loop*),
 * `capture[2*cap_count + reg]` is dead outside `[pos, exit_pc)`, eliminating all register writes & undo checks! */
static int rjit_match_bounded_set_bc(const uint8_t *entry, uint32_t bc_len, uint32_t pos,
                                     uint32_t *out_atom_pc, uint32_t *out_exit_pc,
                                     uint32_t *out_qmin, uint32_t *out_qmax)
{
    if (!rjit_bounded_simd_quant_enabled() || pos + 6u >= bc_len || entry[pos] != REOP_set_i32)
        return 0;
    uint32_t reg = entry[pos + 1];
    uint32_t val = get_u32(entry + pos + 2);
    if (val < 1u || val > (uint32_t)INT32_MAX)
        return 0;
    uint32_t atom_pc = pos + 6u;
    int lsz = rjit_opcode_len(entry, atom_pc, bc_len);
    if (lsz <= 0 || !rjit_is_single_quant_atom_op(entry[atom_pc]))
        return 0;
    uint32_t loop_pc = atom_pc + (uint32_t)lsz;
    if (loop_pc + 6u < bc_len && entry[loop_pc] == REOP_loop && entry[loop_pc + 1] == reg &&
        rjit_branch_target(entry, loop_pc, REOP_loop) == (int32_t)atom_pc &&
        !rjit_has_external_target_in_span2(entry, bc_len, loop_pc, UINT32_MAX, atom_pc,
                                           loop_pc + 6u)) {
        *out_atom_pc = atom_pc;
        *out_exit_pc = loop_pc + 6u;
        *out_qmin = val;
        *out_qmax = val;
        return 1;
    }
    if (loop_pc + 10u < bc_len && entry[loop_pc] == REOP_loop_split_goto_first &&
        entry[loop_pc + 1] == reg &&
        rjit_branch_target(entry, loop_pc, REOP_loop_split_goto_first) == (int32_t)atom_pc) {
        uint32_t limit = get_u32(entry + loop_pc + 2);
        if (limit < val && !rjit_has_external_target_in_span2(entry, bc_len, loop_pc, UINT32_MAX,
                                                              atom_pc, loop_pc + 10u)) {
            *out_atom_pc = atom_pc;
            *out_exit_pc = loop_pc + 10u;
            *out_qmin = val - limit;
            *out_qmax = val;
            return 1;
        }
    }
    return 0;
}

/* Recognizes greedy X+ (backward REOP_split_[guard_]goto_first after atom X),
 * greedy X* (forward REOP_split_[guard_]next_first -> atom X -> backward REOP_goto), and
 * greedy X{0,n} (forward REOP_split_[guard_]next_first -> REOP_set_i32(n) -> atom X -> REOP_loop_split_goto_first(n)). */
static int rjit_match_greedy_quant_bc(const uint8_t *entry, uint32_t bc_len, uint32_t pos, int op,
                                      int32_t tgt, uint32_t fall, uint32_t *out_atom_pc,
                                      uint32_t *out_exit_pc, uint32_t *out_qmin, uint32_t *out_qmax)
{
    const int is_goto_split = (op == REOP_split_goto_first || (op == REOP_split_guard_goto_first &&
                                                               rjit_bounded_simd_quant_enabled()));
    if (is_goto_split && tgt >= 0 && (uint32_t)tgt < pos && fall < bc_len) {
        int lsz = rjit_opcode_len(entry, (uint32_t)tgt, bc_len);
        if (lsz > 0 && (uint32_t)tgt + (uint32_t)lsz == pos &&
            rjit_is_single_quant_atom_op(entry[tgt])) {
            *out_atom_pc = (uint32_t)tgt;
            *out_exit_pc = fall;
            *out_qmin = 0u;
            *out_qmax = (uint32_t)INT32_MAX;
            return 1;
        }
        return 0;
    }
    const int is_next_split =
        ((op == REOP_split_next_first && rjit_simd_quant_enabled()) ||
         (op == REOP_split_guard_next_first && rjit_bounded_simd_quant_enabled()));
    if (is_next_split && tgt >= 0 && (uint32_t)tgt > fall && (uint32_t)tgt < bc_len) {
        uint32_t atom_pc = fall;
        int lsz = rjit_opcode_len(entry, atom_pc, bc_len);
        if (lsz > 0 && rjit_is_single_quant_atom_op(entry[atom_pc])) {
            uint32_t goto_pc = atom_pc + (uint32_t)lsz;
            if (goto_pc + 5u == (uint32_t)tgt && entry[goto_pc] == REOP_goto &&
                rjit_branch_target(entry, goto_pc, REOP_goto) == (int32_t)pos &&
                !rjit_has_external_target_in_span2(entry, bc_len, pos, goto_pc, atom_pc,
                                                   (uint32_t)tgt)) {
                *out_atom_pc = atom_pc;
                *out_exit_pc = (uint32_t)tgt;
                *out_qmin = 0u;
                *out_qmax = (uint32_t)INT32_MAX;
                return 1;
            }
        }
        if (rjit_bounded_simd_quant_enabled() && fall + 6u < (uint32_t)tgt &&
            entry[fall] == REOP_set_i32) {
            uint32_t reg = entry[fall + 1];
            uint32_t val = get_u32(entry + fall + 2);
            uint32_t b_atom_pc = fall + 6u;
            int blsz = rjit_opcode_len(entry, b_atom_pc, bc_len);
            if (val >= 1u && val <= (uint32_t)INT32_MAX && blsz > 0 &&
                rjit_is_single_quant_atom_op(entry[b_atom_pc])) {
                uint32_t loop_pc = b_atom_pc + (uint32_t)blsz;
                if (loop_pc + 10u == (uint32_t)tgt &&
                    entry[loop_pc] == REOP_loop_split_goto_first && entry[loop_pc + 1] == reg &&
                    get_u32(entry + loop_pc + 2) == val &&
                    rjit_branch_target(entry, loop_pc, REOP_loop_split_goto_first) ==
                        (int32_t)b_atom_pc &&
                    !rjit_has_external_target_in_span2(entry, bc_len, pos, loop_pc, fall,
                                                       (uint32_t)tgt)) {
                    *out_atom_pc = b_atom_pc;
                    *out_exit_pc = (uint32_t)tgt;
                    *out_qmin = 0u;
                    *out_qmax = val;
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* Recognizes bounded lazy single-atom loops starting at REOP_set_i32:
 *   X{m,n}? / X{m,}? : REOP_set_i32(reg, n) + <atom X> + REOP_loop_split_next_first(reg, n - m, atom_pc) */
static int rjit_match_lazy_set_bc(const uint8_t *entry, uint32_t bc_len, uint32_t pos,
                                  uint32_t *out_atom_pc, uint32_t *out_exit_pc, uint32_t *out_qmin,
                                  uint32_t *out_qmax)
{
    if (!rjit_lazy_simd_quant_enabled() || pos + 6u >= bc_len || entry[pos] != REOP_set_i32)
        return 0;
    uint32_t reg = entry[pos + 1];
    uint32_t val = get_u32(entry + pos + 2);
    if (val < 2u || val > (uint32_t)INT32_MAX)
        return 0;
    uint32_t atom_pc = pos + 6u;
    int lsz = rjit_opcode_len(entry, atom_pc, bc_len);
    if (lsz <= 0 || !rjit_is_single_quant_atom_op(entry[atom_pc]))
        return 0;
    uint32_t loop_pc = atom_pc + (uint32_t)lsz;
    if (loop_pc + 10u < bc_len && entry[loop_pc] == REOP_loop_split_next_first &&
        entry[loop_pc + 1] == reg &&
        rjit_branch_target(entry, loop_pc, REOP_loop_split_next_first) == (int32_t)atom_pc) {
        uint32_t limit = get_u32(entry + loop_pc + 2);
        if (limit > 0u && limit < val &&
            !rjit_has_external_target_in_span2(entry, bc_len, loop_pc, UINT32_MAX, atom_pc,
                                               loop_pc + 10u)) {
            *out_atom_pc = atom_pc;
            *out_exit_pc = loop_pc + 10u;
            *out_qmin = val - limit;
            *out_qmax = val;
            return 1;
        }
    }
    return 0;
}

/* Recognizes lazy X+? (backward REOP_split_[guard_]next_first after atom X),
 * lazy X*? (forward REOP_split_[guard_]goto_first -> atom X -> backward REOP_goto), and
 * lazy X{0,n}? (forward REOP_split_[guard_]goto_first -> REOP_set_i32(n) -> atom X -> REOP_loop_split_next_first(n)). */
static int rjit_match_lazy_quant_bc(const uint8_t *entry, uint32_t bc_len, uint32_t pos, int op,
                                    int32_t tgt, uint32_t fall, uint32_t *out_atom_pc,
                                    uint32_t *out_exit_pc, uint32_t *out_qmin, uint32_t *out_qmax)
{
    if (!rjit_lazy_simd_quant_enabled())
        return 0;
    if ((op == REOP_split_next_first || op == REOP_split_guard_next_first) && tgt >= 0 &&
        (uint32_t)tgt < pos && fall < bc_len) {
        int lsz = rjit_opcode_len(entry, (uint32_t)tgt, bc_len);
        if (lsz > 0 && (uint32_t)tgt + (uint32_t)lsz == pos &&
            rjit_is_single_quant_atom_op(entry[tgt])) {
            *out_atom_pc = (uint32_t)tgt;
            *out_exit_pc = fall;
            *out_qmin = 0u;
            *out_qmax = (uint32_t)INT32_MAX;
            return 1;
        }
        return 0;
    }
    if ((op == REOP_split_goto_first || op == REOP_split_guard_goto_first) && tgt >= 0 &&
        (uint32_t)tgt > fall && (uint32_t)tgt < bc_len) {
        uint32_t atom_pc = fall;
        int lsz = rjit_opcode_len(entry, atom_pc, bc_len);
        if (lsz > 0 && rjit_is_single_quant_atom_op(entry[atom_pc])) {
            uint32_t goto_pc = atom_pc + (uint32_t)lsz;
            if (goto_pc + 5u == (uint32_t)tgt && entry[goto_pc] == REOP_goto &&
                rjit_branch_target(entry, goto_pc, REOP_goto) == (int32_t)pos &&
                !rjit_has_external_target_in_span2(entry, bc_len, pos, goto_pc, atom_pc,
                                                   (uint32_t)tgt)) {
                *out_atom_pc = atom_pc;
                *out_exit_pc = (uint32_t)tgt;
                *out_qmin = 0u;
                *out_qmax = (uint32_t)INT32_MAX;
                return 1;
            }
        }
        if (fall + 6u < (uint32_t)tgt && entry[fall] == REOP_set_i32) {
            uint32_t reg = entry[fall + 1];
            uint32_t val = get_u32(entry + fall + 2);
            uint32_t b_atom_pc = fall + 6u;
            int blsz = rjit_opcode_len(entry, b_atom_pc, bc_len);
            if (val >= 2u && val <= (uint32_t)INT32_MAX && blsz > 0 &&
                rjit_is_single_quant_atom_op(entry[b_atom_pc])) {
                uint32_t loop_pc = b_atom_pc + (uint32_t)blsz;
                if (loop_pc + 10u == (uint32_t)tgt &&
                    entry[loop_pc] == REOP_loop_split_next_first && entry[loop_pc + 1] == reg &&
                    get_u32(entry + loop_pc + 2) == val &&
                    rjit_branch_target(entry, loop_pc, REOP_loop_split_next_first) ==
                        (int32_t)b_atom_pc &&
                    !rjit_has_external_target_in_span2(entry, bc_len, pos, loop_pc, fall,
                                                       (uint32_t)tgt)) {
                    *out_atom_pc = b_atom_pc;
                    *out_exit_pc = (uint32_t)tgt;
                    *out_qmin = 0u;
                    *out_qmax = val;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int rjit16_extract_raw_intervals32(uint32_t *raw_lo, uint32_t *raw_hi, uint32_t *out_rn,
                                          const uint8_t *entry, uint32_t bc_len, uint32_t atom_pos,
                                          int op, int cbuf_type)
{
    *out_rn = 0;
    if (op == REOP_any) {
        raw_lo[0] = 0u;
        raw_hi[0] = (cbuf_type == 2) ? 0x10FFFFu : 0xFFFFu;
        *out_rn = 1u;
        return 1;
    }
    if (op == REOP_dot) {
        raw_lo[0] = 0x0000u;
        raw_hi[0] = 0x0009u;
        raw_lo[1] = 0x000Bu;
        raw_hi[1] = 0x000Cu;
        raw_lo[2] = 0x000Eu;
        raw_hi[2] = 0x2027u;
        raw_lo[3] = 0x202Au;
        raw_hi[3] = (cbuf_type == 2) ? 0x10FFFFu : 0xFFFFu;
        *out_rn = 4u;
        return 1;
    }
    if (op == REOP_space) {
        static const uint16_t ws[10][2] = {
            {0x0009u, 0x000Du}, {0x0020u, 0x0020u}, {0x00A0u, 0x00A0u}, {0x1680u, 0x1680u},
            {0x2000u, 0x200Au}, {0x2028u, 0x2029u}, {0x202Fu, 0x202Fu}, {0x205Fu, 0x205Fu},
            {0x3000u, 0x3000u}, {0xFEFFu, 0xFEFFu}};
        for (uint32_t i = 0; i < 10u; i++) {
            raw_lo[i] = ws[i][0];
            raw_hi[i] = ws[i][1];
        }
        *out_rn = 10u;
        return 1;
    }
    if (op == REOP_not_space) {
        static const uint32_t nws[11][2] = {
            {0x0000u, 0x0008u}, {0x000Eu, 0x001Fu}, {0x0021u, 0x009Fu},  {0x00A1u, 0x167Fu},
            {0x1681u, 0x1FFFu}, {0x200Bu, 0x2027u}, {0x202Au, 0x202Eu},  {0x2030u, 0x205Eu},
            {0x2060u, 0x2FFFu}, {0x3001u, 0xFEFEu}, {0xFF00u, 0x10FFFFu}};
        for (uint32_t i = 0; i < 11u; i++) {
            raw_lo[i] = nws[i][0];
            raw_hi[i] = (i == 10u && cbuf_type == 1) ? 0xFFFFu : nws[i][1];
        }
        *out_rn = 11u;
        return 1;
    }
    if (op == REOP_char || op == REOP_char32) {
        uint32_t ch =
            (op == REOP_char) ? get_u16(entry + atom_pos + 1) : get_u32(entry + atom_pos + 1);
        if (cbuf_type == 1 && ch > 0xFFFFu)
            return 0;
        if (ch > 0x10FFFFu)
            return 0;
        raw_lo[0] = raw_hi[0] = ch;
        *out_rn = 1u;
        return 1;
    }
    if (op == REOP_char_i || op == REOP_char32_i) {
#ifdef QJS_FRAME_REGEXP_PRIVATE_UNICODE
        uint32_t val =
            (op == REOP_char_i) ? get_u16(entry + atom_pos + 1) : get_u32(entry + atom_pos + 1);
        int fn = 0;
        const uint32_t *members = qjs_frame_regexp_fold_char(val, cbuf_type == 2, &fn);
        if (fn > 0 && fn <= 8) {
            for (int k = 0; k < fn; k++) {
                raw_lo[k] = raw_hi[k] = members[k];
            }
            *out_rn = (uint32_t)fn;
            return 1;
        }
        if (fn == 0 && val <= 0x10FFFFu) {
            raw_lo[0] = raw_hi[0] = val;
            *out_rn = 1u;
            return 1;
        }
#endif
        return 0;
    }
    if (op == REOP_range || op == REOP_range32) {
        int is32 = (op == REOP_range32);
        if (atom_pos + 3u > bc_len)
            return 0;
        uint32_t rn = get_u16(entry + atom_pos + 1);
        uint32_t stride = is32 ? 8u : 4u;
        if (rn == 0 || rn > 64u || 3u + rn * stride > bc_len - atom_pos)
            return 0;
        const uint8_t *rp = entry + atom_pos + 3;
        for (uint32_t i = 0; i < rn; i++) {
            uint32_t lo = is32 ? get_u32(rp + i * 8u) : get_u16(rp + i * 4u);
            uint32_t hi = is32 ? get_u32(rp + i * 8u + 4u) : get_u16(rp + i * 4u + 2u);
            if (!is32 && i + 1u == rn && hi == 0xFFFFu)
                hi = (cbuf_type == 2) ? 0x10FFFFu : 0xFFFFu;
            raw_lo[i] = lo;
            raw_hi[i] = hi;
        }
        *out_rn = rn;
        return 1;
    }
    return 0;
}

/* Compute mandatory first-byte 256-bit bitmap for `entry` (skipping leading save_start/literal_hint).
 * Returns 1 if a mandatory first byte/set exists (and fills bm[4]), 0 if empty match possible. */
static void rjit_expand_search_map8(uint64_t bm[4], const uint8_t *map16)
{
    uint64_t lo = 0, hi = 0;
    memcpy(&lo, map16, 8);
    memcpy(&hi, map16 + 8, 8);
    /* Since re_search_map_contains masks `c & 127`, bytes 128..255 mirror 0..127! */
    bm[0] = lo;
    bm[1] = hi;
    bm[2] = lo;
    bm[3] = hi;
}

static void rjit_build_bitmap8(uint64_t bm[4], const uint8_t *bc, uint32_t pos, int op,
                               bool is_unicode);

/* Bounded acyclic multi-branch CFG first-byte collector for 8-bit ASCII/Latin-1 strings.
 * Walks zero-width assertions (^, $, \b, \B, negative/positive lookahead), save/set ops,
 * forward gotos, and alternation splits; unions exact 256-bit bitmaps across all branches. */
static int rjit_collect_cfg_start_bm8(uint64_t bm[4], const uint8_t *entry, uint32_t bc_len,
                                      bool is_unicode)
{
    uint32_t pending[64];
    uint32_t pend_cnt = 1;
    uint8_t visited_bm[512]; /* tracks pc in [0, 4096) */
    int budget = 192;

    bm[0] = bm[1] = bm[2] = bm[3] = 0;
    if (bc_len == 0)
        return 0;
    memset(visited_bm, 0, sizeof(visited_bm));
    pending[0] = 0;

    while (pend_cnt > 0) {
        uint32_t p = pending[--pend_cnt];
        for (;;) {
            if (--budget < 0 || p >= bc_len || p >= 4096u)
                return 0;
            if (visited_bm[p >> 3] & (uint8_t)(1u << (p & 7u)))
                break;
            visited_bm[p >> 3] |= (uint8_t)(1u << (p & 7u));

            int op = entry[p];
            int sz = rjit_opcode_len(entry, p, bc_len);
            if (sz <= 0)
                return 0;

            if (op == REOP_save_start || op == REOP_save_end || op == REOP_save_reset ||
                op == REOP_set_i32 || op == REOP_set_char_pos || op == REOP_literal_hint ||
                op == REOP_search_lookahead || op == REOP_line_start || op == REOP_line_start_m ||
                op == REOP_line_end || op == REOP_line_end_m || op == REOP_word_boundary ||
                op == REOP_word_boundary_i || op == REOP_not_word_boundary ||
                op == REOP_not_word_boundary_i) {
                p += (uint32_t)sz;
                continue;
            }
            if (op == REOP_lookahead) {
                p += 5u;
                continue;
            }
            if (op == REOP_negative_lookahead || op == REOP_goto) {
                int64_t tgt = (int64_t)p + 5 + (int32_t)get_u32(entry + p + 1);
                if (tgt <= (int64_t)p || tgt >= (int64_t)bc_len || tgt >= 4096)
                    return 0;
                p = (uint32_t)tgt;
                continue;
            }
            if (op == REOP_split_goto_first || op == REOP_split_next_first ||
                op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first) {
                if (pend_cnt >= 64u)
                    return 0;
                int64_t tgt = (int64_t)p + 5 + (int32_t)get_u32(entry + p + 1);
                if (tgt <= (int64_t)p || tgt >= (int64_t)bc_len || tgt >= 4096)
                    return 0;
                pending[pend_cnt++] = (uint32_t)tgt;
                p += 5u;
                continue;
            }
            if (op == REOP_char || op == REOP_char_i || op == REOP_char32 || op == REOP_char32_i ||
                op == REOP_dot || op == REOP_space || op == REOP_not_space || op == REOP_range ||
                op == REOP_range_i || op == REOP_range32 || op == REOP_range32_i) {
                uint64_t abm[4];
                rjit_build_bitmap8(abm, entry, p, op, is_unicode);
                bm[0] |= abm[0];
                bm[1] |= abm[1];
                bm[2] |= abm[2];
                bm[3] |= abm[3];
                break;
            }
            return 0;
        }
    }
    return 1;
}

static int rjit_extract_start_bm(uint64_t bm[4], const uint8_t *entry, uint32_t bc_len,
                                 const uint8_t *filter, bool is_unicode)
{
    uint64_t cfg_bm[4];
    int has_cfg = rjit_collect_cfg_start_bm8(cfg_bm, entry, bc_len, is_unicode);
    if (filter) {
        bm[0] = bm[1] = bm[2] = bm[3] = 0;
        for (uint32_t c = 0; c < 256u; c++) {
            if (re_start_filter_contains(filter, c))
                bm[c >> 6] |= (1ULL << (c & 63u));
        }
        if (has_cfg) {
            bm[0] &= cfg_bm[0];
            bm[1] &= cfg_bm[1];
            bm[2] &= cfg_bm[2];
            bm[3] &= cfg_bm[3];
        }
        return 1;
    }
    if (has_cfg) {
        memcpy(bm, cfg_bm, 32);
        return 1;
    }
    return 0;
}

/* ============================================================================
 * 8-bit (ASCII / Latin-1) Multi-Gear SIMD Outer Start-Set Analyzer &
 * 8-Bucket 32-Byte Nibble Bitmask LUT Synthesizer (16 chars / 16B per cycle):
 *   - Gear 0: cnt == 0 -> immediate return 0
 *   - Gear 1: cnt == 1 -> single-byte PCMPEQB / CMEQ.16B
 *   - Gear 2: cnt == 2 && (c0 ^ c1) == 0x20 -> POR 0x20 + PCMPEQB / ORR.16B + CMEQ.16B
 *   - Gear 3: 1..2 contiguous or |0x20 ASCII-case-folded byte intervals (\d, [a-z]/i, [0-9a-f]/i)
 *             -> SSE2 PSUBB + PSUBUSB + PCMPEQB / NEON SUB.16B + CMHS.16B
 *   - Gear 4: 8-Bucket 32B SIMD Nibble Bitmask (lut_lo[16] + lut_hi[16]):
 *             represents 100% of pure-ASCII (0x00..0x7F) sets and 8-bit \s (incl. 0xA0 NBSP)
 *             with ZERO false positives, plus minimal-FP greedy merging for 9..16-row Latin-1 sets!
 * ============================================================================ */
typedef struct RJitStartInfo8 {
    uint64_t bm[4];
    int mandatory;
    int cnt;
    int single_ch;
    int pair_ci_ch;
    int simd_range_cnt;
    uint8_t simd_lo[2];
    uint8_t simd_hi[2];
    uint8_t simd_fold20[2];
    int nibble_ok;
    int nibble_exact;
    uint8_t nibble_lut[32];
    int hull_ok;
    uint8_t hull_lo;
    uint8_t hull_span;
    uint8_t hull_and7f;
    uint8_t hull_or20;
} RJitStartInfo8;

typedef struct RJitNib8Block {
    uint16_t m1;  /* bitmask of high nibbles h in 0..15 */
    uint16_t m0;  /* bitmask of low nibbles l in 0..15 */
    uint32_t vol; /* exact valid byte count inside this block */
} RJitNib8Block;

static int rjit8_build_nibble_lut(RJitStartInfo8 *si)
{
    RJitNib8Block blks[16];
    uint32_t blk_cnt = 0;

    if (si->cnt < 2 || si->cnt > 192)
        return 0;

    /* 1. Extract 16 high-nibble rows and coalesce identical non-zero row bitmasks */
    for (uint32_t h = 0; h < 16u; h++) {
        uint16_t m0 = (uint16_t)((si->bm[h >> 2] >> ((h & 3u) * 16u)) & 0xFFFFu);
        if (!m0)
            continue;
        uint32_t row_pop = (uint32_t)__builtin_popcount((unsigned)m0);
        int merged = 0;
        for (uint32_t b = 0; b < blk_cnt; b++) {
            if (blks[b].m0 == m0) {
                blks[b].m1 |= (uint16_t)(1u << h);
                blks[b].vol += row_pop;
                merged = 1;
                break;
            }
        }
        if (!merged) {
            blks[blk_cnt].m1 = (uint16_t)(1u << h);
            blks[blk_cnt].m0 = m0;
            blks[blk_cnt].vol = row_pop;
            blk_cnt++;
        }
    }
    if (blk_cnt == 0)
        return 0;

    /* 2. If > 8 distinct non-zero rows exist (only possible with Latin-1 0x80..0xFF rows),
     *    greedily merge pairs minimizing newly introduced false positives (penalizing printable ASCII). */
    while (blk_cnt > 8u) {
        uint32_t best_i = 0, best_j = 1;
        uint32_t best_cost = UINT32_MAX;
        for (uint32_t i = 0; i < blk_cnt; i++) {
            for (uint32_t j = i + 1u; j < blk_cnt; j++) {
                uint16_t nm1 = (uint16_t)(blks[i].m1 | blks[j].m1);
                uint16_t nm0 = (uint16_t)(blks[i].m0 | blks[j].m0);
                uint32_t area = (uint32_t)__builtin_popcount((unsigned)nm1) *
                                (uint32_t)__builtin_popcount((unsigned)nm0);
                uint32_t vol = blks[i].vol + blks[j].vol;
                uint32_t fp = (area > vol) ? (area - vol) : 0u;
                uint16_t ascii_rows =
                    (uint16_t)(nm1 & 0x00FCu); /* printable ASCII rows 0x20..0x7F */
                uint32_t ascii_fp = 0;
                if (ascii_rows) {
                    for (uint32_t h = 2u; h < 8u; h++) {
                        if (ascii_rows & (uint16_t)(1u << h)) {
                            uint16_t orig =
                                (uint16_t)((si->bm[h >> 2] >> ((h & 3u) * 16u)) & 0xFFFFu);
                            ascii_fp +=
                                (uint32_t)__builtin_popcount((unsigned)(nm0 & (uint16_t)~orig));
                        }
                    }
                }
                uint32_t cost = fp + ascii_fp * 32u;
                if (cost < best_cost) {
                    best_cost = cost;
                    best_i = i;
                    best_j = j;
                }
            }
        }
        blks[best_i].m1 |= blks[best_j].m1;
        blks[best_i].m0 |= blks[best_j].m0;
        blks[best_i].vol += blks[best_j].vol;
        blks[best_j] = blks[blk_cnt - 1u];
        blk_cnt--;
    }

    /* 3. Materialize 32-byte dual nibble LUT: lut_lo[0..15] & lut_hi[0..15] */
    memset(si->nibble_lut, 0, 32);
    for (uint32_t b = 0; b < blk_cnt; b++) {
        uint8_t bit = (uint8_t)(1u << b);
        for (uint32_t l = 0; l < 16u; l++) {
            if (blks[b].m0 & (uint16_t)(1u << l))
                si->nibble_lut[l] |= bit;
        }
        for (uint32_t h = 0; h < 16u; h++) {
            if (blks[b].m1 & (uint16_t)(1u << h))
                si->nibble_lut[16u + h] |= bit;
        }
    }

    /* 4. Reconstruct exact 256-bit accepted set across 0..255 to verify superset & selectivity */
    uint64_t lut_bm[4] = {0, 0, 0, 0};
    int lut_cnt = 0;
    for (uint32_t c = 0; c < 256u; c++) {
        if ((si->nibble_lut[c & 15u] & si->nibble_lut[16u + (c >> 4)]) != 0) {
            lut_bm[c >> 6] |= (1ULL << (c & 63u));
            lut_cnt++;
        }
    }
    if (((si->bm[0] & ~lut_bm[0]) | (si->bm[1] & ~lut_bm[1]) | (si->bm[2] & ~lut_bm[2]) |
         (si->bm[3] & ~lut_bm[3])) != 0ULL ||
        lut_cnt > 192) {
        return 0;
    }
    si->nibble_ok = 1;
    si->nibble_exact = (memcmp(lut_bm, si->bm, 32) == 0) ? 1 : 0;

    /* 5. Synthesize optional modular Z/256Z unsigned byte-arc fast-skip filter:
     *    Finds the longest excluded contiguous gap on the 256-byte circle under {id, &0x7F, |0x20}
     *    so non-matching 16B chunks skip multi-cycle table lookups in 1 vector compare! */
    {
        static const uint8_t modes[3][2] = {{0xFFu, 0x00u}, {0x7Fu, 0x00u}, {0xFFu, 0x20u}};
        int best_score = 0;
        for (int m = 0; m < 3; m++) {
            uint8_t mand = modes[m][0], mor = modes[m][1];
            uint64_t fbm[4] = {0, 0, 0, 0};
            for (uint32_t c = 0; c < 256u; c++) {
                if (si->bm[c >> 6] & (1ULL << (c & 63u))) {
                    uint32_t fc = ((c & mand) | mor) & 0xFFu;
                    fbm[fc >> 6] |= (1ULL << (fc & 63u));
                }
            }
            /* Find longest zero-run on the circular 256-byte ring fbm */
            uint32_t best_gap_len = 0, best_gap_end = 0, cur_len = 0;
            for (uint32_t step = 0; step < 512u; step++) {
                uint32_t idx = step & 255u;
                if (!(fbm[idx >> 6] & (1ULL << (idx & 63u)))) {
                    cur_len++;
                    if (cur_len > 255u)
                        cur_len = 255u;
                    if (cur_len > best_gap_len) {
                        best_gap_len = cur_len;
                        best_gap_end = idx;
                    }
                } else {
                    cur_len = 0;
                }
            }
            if (best_gap_len < 64u || best_gap_len >= 256u)
                continue;
            uint8_t h_lo = (uint8_t)((best_gap_end + 1u) & 255u);
            uint8_t h_span = (uint8_t)(255u - best_gap_len);
            /* Verify 100% superset over si->bm and score rejected common text bytes */
            int valid = 1, score = 0;
            for (uint32_t c = 0; c < 256u; c++) {
                uint8_t fc = (uint8_t)(((c & mand) | mor) & 0xFFu);
                int hit = ((uint8_t)(fc - h_lo) <= h_span);
                if ((si->bm[c >> 6] & (1ULL << (c & 63u))) && !hit) {
                    valid = 0;
                    break;
                }
                if (!hit) {
                    if (c >= 'a' && c <= 'z')
                        score += 4;
                    else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                             c == ' ')
                        score += 2;
                    else if (c >= 0x20u && c <= 0x7Eu)
                        score += 1;
                }
            }
            if (valid && score > best_score) {
                best_score = score;
                si->hull_ok = 1;
                si->hull_lo = h_lo;
                si->hull_span = h_span;
                si->hull_and7f = (mand == 0x7Fu) ? 1u : 0u;
                si->hull_or20 = (mor == 0x20u) ? 1u : 0u;
            }
        }
        if (best_score < 96)
            si->hull_ok = 0;
    }
    return 1;
}

static void rjit_extract_start_info8(RJitStartInfo8 *si, const uint8_t *entry, uint32_t bc_len,
                                     const uint8_t *filter, bool is_unicode)
{
    memset(si, 0, sizeof(*si));
    si->single_ch = -1;
    si->pair_ci_ch = -1;
    si->mandatory = rjit_extract_start_bm(si->bm, entry, bc_len, filter, is_unicode);
    if (!si->mandatory)
        return;

    int first = -1, second = -1;
    uint8_t run_lo[128], run_hi[128];
    uint32_t run_cnt = 0;
    int in_run = 0;
    for (int i = 0; i < 256; i++) {
        if (si->bm[i >> 6] & (1ULL << (i & 63))) {
            if (first < 0)
                first = i;
            else if (si->cnt == 1)
                second = i;
            si->cnt++;
            if (!in_run) {
                run_lo[run_cnt] = (uint8_t)i;
                run_hi[run_cnt] = (uint8_t)i;
                in_run = 1;
            } else {
                run_hi[run_cnt] = (uint8_t)i;
            }
        } else if (in_run) {
            run_cnt++;
            in_run = 0;
        }
    }
    if (in_run)
        run_cnt++;

    if (si->cnt == 0)
        return;
    if (si->cnt == 1) {
        si->single_ch = first;
        return;
    }
    if (si->cnt == 2 && (first ^ second) == 0x20) {
        si->pair_ci_ch = first | 0x20;
        return;
    }
    if (si->cnt > 192)
        return; /* high-density set (e.g. `.` or `\S`): scalar 1st-byte hit avoids vector setup */

    /* Synthesize 1..2 exact contiguous or |0x20 ASCII-case-folded byte ranges when possible */
    if (run_cnt >= 1u && run_cnt <= 4u) {
        uint8_t consumed[4] = {0, 0, 0, 0};
        uint8_t r_lo[4], r_hi[4], r_f20[4];
        uint32_t rc_n = 0;
        for (uint32_t i = 0; i < run_cnt; i++) {
            if (consumed[i])
                continue;
            int paired = 0;
            if (((run_lo[i] | run_hi[i]) & 0x20u) == 0u) {
                for (uint32_t j = i + 1u; j < run_cnt; j++) {
                    if (!consumed[j] && run_lo[j] == (uint8_t)(run_lo[i] | 0x20u) &&
                        run_hi[j] == (uint8_t)(run_hi[i] | 0x20u)) {
                        consumed[j] = 1;
                        r_lo[rc_n] = run_lo[j];
                        r_hi[rc_n] = run_hi[j];
                        r_f20[rc_n] = 0x20u;
                        rc_n++;
                        paired = 1;
                        break;
                    }
                }
            }
            if (!paired) {
                r_lo[rc_n] = run_lo[i];
                r_hi[rc_n] = run_hi[i];
                r_f20[rc_n] = 0u;
                rc_n++;
            }
        }
        if (rc_n >= 1u && rc_n <= 2u) {
            uint64_t check_bm[4] = {0, 0, 0, 0};
            for (uint32_t c = 0; c < 256u; c++) {
                for (uint32_t k = 0; k < rc_n; k++) {
                    uint8_t folded = (uint8_t)(c | r_f20[k]);
                    if ((uint8_t)(folded - r_lo[k]) <= (uint8_t)(r_hi[k] - r_lo[k])) {
                        check_bm[c >> 6] |= (1ULL << (c & 63u));
                        break;
                    }
                }
            }
            if (memcmp(check_bm, si->bm, 32) == 0) {
                si->simd_range_cnt = (int)rc_n;
                for (uint32_t k = 0; k < rc_n; k++) {
                    si->simd_lo[k] = r_lo[k];
                    si->simd_hi[k] = r_hi[k];
                    si->simd_fold20[k] = r_f20[k];
                }
                return;
            }
        }
    }

    (void)rjit8_build_nibble_lut(si);
}

/* Build exact 256-bit membership bitmap for 8-bit characters (0..255) */
static void rjit_build_bitmap8(uint64_t bm[4], const uint8_t *bc, uint32_t pos, int op,
                               bool is_unicode)
{
    bm[0] = bm[1] = bm[2] = bm[3] = 0;
    if (op == REOP_space || op == REOP_not_space) {
        int want = (op == REOP_space);
        for (uint32_t c = 0; c < 256; c++) {
            if ((lre_is_space(c) != 0) == want)
                bm[c >> 6] |= (1ULL << (c & 63));
        }
        return;
    }
    if (op == REOP_dot) {
        for (uint32_t c = 0; c < 256; c++) {
            if (!is_line_terminator(c))
                bm[c >> 6] |= (1ULL << (c & 63));
        }
        return;
    }
    if (op == REOP_char || op == REOP_char_i || op == REOP_char32 || op == REOP_char32_i) {
        uint32_t val =
            (op == REOP_char || op == REOP_char_i) ? get_u16(bc + pos + 1) : get_u32(bc + pos + 1);
        int icase = (op == REOP_char_i || op == REOP_char32_i);
        for (uint32_t c = 0; c < 256; c++) {
            uint32_t cc = icase ? lre_canonicalize(c, is_unicode) : c;
            if (cc == val)
                bm[c >> 6] |= (1ULL << (c & 63));
        }
        return;
    }
    if (op == REOP_range || op == REOP_range_i || op == REOP_range32 || op == REOP_range32_i) {
        int is32 = (op == REOP_range32 || op == REOP_range32_i);
        int icase = (op == REOP_range_i || op == REOP_range32_i);
        uint32_t n = get_u16(bc + pos + 1);
        const uint8_t *ranges = bc + pos + 3;
        if (!icase) {
            for (uint32_t i = 0; i < n; i++) {
                uint32_t lo = is32 ? get_u32(ranges + i * 8) : get_u16(ranges + i * 4);
                if (lo >= 256)
                    break;
                uint32_t hi = is32 ? get_u32(ranges + i * 8 + 4) : get_u16(ranges + i * 4 + 2);
                if (hi > 255)
                    hi = 255;
                for (uint32_t c = lo; c <= hi; c++)
                    bm[c >> 6] |= (1ULL << (c & 63));
            }
        } else {
            for (uint32_t c = 0; c < 256; c++) {
                uint32_t cc = lre_canonicalize(c, is_unicode);
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t lo = is32 ? get_u32(ranges + i * 8) : get_u16(ranges + i * 4);
                    if (cc < lo)
                        break;
                    uint32_t hi = is32 ? get_u32(ranges + i * 8 + 4) : get_u16(ranges + i * 4 + 2);
                    if (!is32 && i == n - 1 && hi == 0xffff)
                        hi = UINT32_MAX;
                    if (cc <= hi) {
                        bm[c >> 6] |= (1ULL << (c & 63));
                        break;
                    }
                }
            }
        }
    }
}

enum {
    RJIT_Q8_SCALAR = 0,
    RJIT_Q8_NONE = 1,
    RJIT_Q8_ALL = 2,
    RJIT_Q8_RANGES = 3,
    RJIT_Q8_NIBBLE = 4
};

typedef struct RJitQuantInfo8 {
    uint64_t bm[4];
    int mode;
    int polarity;  /* 1: vector checks CONTINUE set (bm); 0: vector checks STOP set (~bm) */
    int vec_exact; /* 1: vector stop jumps straight to q_done; 0: jumps to scalar q_tail */
    int range_cnt; /* 1..4 byte intervals/singletons */
    uint8_t lo[4];
    uint8_t hi[4];
    uint8_t fold20[4];
    uint8_t nibble_lut[32];
} RJitQuantInfo8;

static void rjit_classify_quant_bm8(RJitQuantInfo8 *qi, int has_byte_shuffle)
{
    int pop = (int)__builtin_popcountll(qi->bm[0]) + (int)__builtin_popcountll(qi->bm[1]) +
              (int)__builtin_popcountll(qi->bm[2]) + (int)__builtin_popcountll(qi->bm[3]);
    if (pop == 0) {
        qi->mode = RJIT_Q8_NONE;
        qi->vec_exact = 1;
        return;
    }
    if (pop == 256) {
        qi->mode = RJIT_Q8_ALL;
        qi->polarity = 1;
        qi->vec_exact = 1;
        return;
    }

    qi->polarity = (pop <= 128) ? 1 : 0;
    uint64_t qbm[4];
    for (int w = 0; w < 4; w++)
        qbm[w] = qi->polarity ? qi->bm[w] : ~qi->bm[w];

    uint8_t run_lo[128], run_hi[128];
    uint32_t run_cnt = 0;
    int in_run = 0;
    for (int i = 0; i < 256; i++) {
        if (qbm[i >> 6] & (1ULL << (i & 63))) {
            if (!in_run) {
                run_lo[run_cnt] = (uint8_t)i;
                run_hi[run_cnt] = (uint8_t)i;
                in_run = 1;
            } else {
                run_hi[run_cnt] = (uint8_t)i;
            }
        } else if (in_run) {
            run_cnt++;
            in_run = 0;
        }
    }
    if (in_run)
        run_cnt++;

    if (run_cnt >= 1u && run_cnt <= 8u) {
        uint8_t consumed[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        uint8_t r_lo[8], r_hi[8], r_f20[8];
        uint32_t rc_n = 0;
        for (uint32_t i = 0; i < run_cnt; i++) {
            if (consumed[i])
                continue;
            int paired = 0;
            if (((run_lo[i] | run_hi[i]) & 0x20u) == 0u) {
                for (uint32_t j = i + 1u; j < run_cnt; j++) {
                    if (!consumed[j] && run_lo[j] == (uint8_t)(run_lo[i] | 0x20u) &&
                        run_hi[j] == (uint8_t)(run_hi[i] | 0x20u)) {
                        consumed[j] = 1;
                        r_lo[rc_n] = run_lo[j];
                        r_hi[rc_n] = run_hi[j];
                        r_f20[rc_n] = 0x20u;
                        rc_n++;
                        paired = 1;
                        break;
                    }
                }
            }
            if (!paired) {
                r_lo[rc_n] = run_lo[i];
                r_hi[rc_n] = run_hi[i];
                r_f20[rc_n] = 0u;
                rc_n++;
            }
        }
        if (rc_n >= 1u && rc_n <= 4u) {
            uint64_t check_bm[4] = {0, 0, 0, 0};
            for (uint32_t c = 0; c < 256u; c++) {
                for (uint32_t k = 0; k < rc_n; k++) {
                    uint8_t folded = (uint8_t)(c | r_f20[k]);
                    if ((uint8_t)(folded - r_lo[k]) <= (uint8_t)(r_hi[k] - r_lo[k])) {
                        check_bm[c >> 6] |= (1ULL << (c & 63u));
                        break;
                    }
                }
            }
            if (memcmp(check_bm, qbm, 32) == 0) {
                qi->mode = RJIT_Q8_RANGES;
                qi->vec_exact = 1;
                qi->range_cnt = (int)rc_n;
                for (uint32_t k = 0; k < rc_n; k++) {
                    qi->lo[k] = r_lo[k];
                    qi->hi[k] = r_hi[k];
                    qi->fold20[k] = r_f20[k];
                }
                return;
            }
        }
    }

    if (has_byte_shuffle) {
        RJitStartInfo8 si;
        memset(&si, 0, sizeof(si));
        memcpy(si.bm, qbm, 32);
        si.cnt = qi->polarity ? pop : (256 - pop);
        if (rjit8_build_nibble_lut(&si) && (qi->polarity == 0 || si.nibble_exact)) {
            qi->mode = RJIT_Q8_NIBBLE;
            qi->vec_exact = si.nibble_exact;
            memcpy(qi->nibble_lut, si.nibble_lut, 32);
            return;
        }
        if (qi->polarity == 1 && (256 - pop) <= 192) {
            memset(&si, 0, sizeof(si));
            for (int w = 0; w < 4; w++)
                si.bm[w] = ~qi->bm[w];
            si.cnt = 256 - pop;
            if (rjit8_build_nibble_lut(&si)) {
                qi->polarity = 0;
                qi->mode = RJIT_Q8_NIBBLE;
                qi->vec_exact = si.nibble_exact;
                memcpy(qi->nibble_lut, si.nibble_lut, 32);
                return;
            }
        }
    }
}

static void rjit_analyze_quant8(RJitQuantInfo8 *qi, const uint8_t *entry, uint32_t atom_pos,
                                int lop, bool is_unicode, int has_byte_shuffle)
{
    memset(qi, 0, sizeof(*qi));
    if (lop == REOP_any) {
        qi->bm[0] = qi->bm[1] = qi->bm[2] = qi->bm[3] = UINT64_MAX;
        if (rjit_simd_quant_enabled()) {
            qi->mode = RJIT_Q8_ALL;
            qi->polarity = 1;
            qi->vec_exact = 1;
        }
        return;
    }
    rjit_build_bitmap8(qi->bm, entry, atom_pos, lop, is_unicode);
    if (!rjit_simd_quant_enabled())
        return;
    rjit_classify_quant_bm8(qi, has_byte_shuffle);
}

typedef struct RJitLazyQuantInfo8 {
    int ok;
    uint64_t atom_bm[4];
    uint64_t term_bm[4];
    int disjoint_xt;
    int term_subset_x;
    RJitQuantInfo8 cont;
} RJitLazyQuantInfo8;

static int rjit_analyze_lazy_quant8(RJitLazyQuantInfo8 *li, const uint8_t *entry, uint32_t bc_len,
                                    uint32_t atom_pos, int lop, bool is_unicode, uint32_t exit_pc,
                                    int has_byte_shuffle)
{
    memset(li, 0, sizeof(*li));
    if (!rjit_lazy_simd_quant_enabled() || exit_pc >= bc_len)
        return 0;
    if (!rjit_collect_cfg_start_bm8(li->term_bm, entry + exit_pc, bc_len - exit_pc, is_unicode))
        return 0;
    int tpop =
        (int)__builtin_popcountll(li->term_bm[0]) + (int)__builtin_popcountll(li->term_bm[1]) +
        (int)__builtin_popcountll(li->term_bm[2]) + (int)__builtin_popcountll(li->term_bm[3]);
    if (tpop <= 0 || tpop >= 256)
        return 0;

    if (lop == REOP_any) {
        li->atom_bm[0] = li->atom_bm[1] = li->atom_bm[2] = li->atom_bm[3] = UINT64_MAX;
    } else {
        rjit_build_bitmap8(li->atom_bm, entry, atom_pos, lop, is_unicode);
    }

    uint64_t inter = 0ULL, diff_tx = 0ULL, cont_or = 0ULL;
    for (int w = 0; w < 4; w++) {
        inter |= (li->atom_bm[w] & li->term_bm[w]);
        diff_tx |= (li->term_bm[w] & ~li->atom_bm[w]);
        li->cont.bm[w] = li->atom_bm[w] & ~li->term_bm[w];
        cont_or |= li->cont.bm[w];
    }
    if (!cont_or)
        return 0;

    li->disjoint_xt = (inter == 0ULL) ? 1 : 0;
    li->term_subset_x = (diff_tx == 0ULL) ? 1 : 0;
    rjit_classify_quant_bm8(&li->cont, has_byte_shuffle);
    if (li->cont.mode != RJIT_Q8_RANGES && li->cont.mode != RJIT_Q8_NIBBLE)
        return 0;

    li->ok = 1;
    return 1;
}

static int rjit_atom_disjoint_bm8(const uint8_t *entry, uint32_t fpos, int fop, bool is_unicode,
                                  const uint64_t q_bm[4])
{
    if (fop == REOP_any)
        return ((q_bm[0] | q_bm[1] | q_bm[2] | q_bm[3]) == 0ULL) ? 1 : 0;
    uint64_t fbm[4];
    rjit_build_bitmap8(fbm, entry, fpos, fop, is_unicode);
    return (((q_bm[0] & fbm[0]) | (q_bm[1] & fbm[1]) | (q_bm[2] & fbm[2]) | (q_bm[3] & fbm[3])) ==
            0ULL)
               ? 1
               : 0;
}

/* Auto-possessive proof for 8-bit single-atom greedy quantifiers:
 * if S_X \cap S_Y == empty across zero-width capture saves and nullable disjoint Z* / Z? / Z{0,n},
 * no backtracked cursor in [min_cptr, cptr - 1] can match exit_pc -> 0 backtrack frames needed! */
static int rjit_is_auto_possessive8(const uint8_t *entry, uint32_t bc_len, const uint64_t q_bm[4],
                                    bool is_unicode, uint32_t exit_pc)
{
    uint32_t pc = exit_pc;
    for (int hop = 0; hop < 4; hop++) {
        while (pc + 2u <= bc_len && (entry[pc] == REOP_save_start || entry[pc] == REOP_save_end))
            pc += 2u;
        if (pc >= bc_len)
            return 0;
        int fop = entry[pc];
        if (rjit_is_single_quant_atom_op(fop))
            return rjit_atom_disjoint_bm8(entry, pc, fop, is_unicode, q_bm);
        uint32_t ya = 0, ye = 0, ymin = 0, ymax = 0;
        if (fop == REOP_set_i32 &&
            rjit_match_bounded_set_bc(entry, bc_len, pc, &ya, &ye, &ymin, &ymax) && ymin >= 1u)
            return rjit_atom_disjoint_bm8(entry, ya, entry[ya], is_unicode, q_bm);
        if (rjit_zero_bt_enabled()) {
            if (fop == REOP_match || fop == REOP_lookahead_match ||
                fop == REOP_negative_lookahead_match)
                return 1;
            if (fop == REOP_line_end && rjit_is_zbt_end_match(entry, bc_len, pc + 1u))
                return 1;
            if (fop == REOP_line_end_m && rjit_is_zbt_end_match(entry, bc_len, pc + 1u) &&
                (q_bm[0] & ((1ULL << 0x0A) | (1ULL << 0x0D))) == 0ULL)
                return 1;
        }
        if (fop == REOP_split_next_first || fop == REOP_split_guard_next_first) {
            int fsz = rjit_opcode_len(entry, pc, bc_len);
            int32_t ftgt = rjit_branch_target(entry, pc, fop);
            if (fsz > 0 &&
                rjit_match_greedy_quant_bc(entry, bc_len, pc, fop, ftgt, pc + (uint32_t)fsz, &ya,
                                           &ye, &ymin, &ymax) &&
                ymin == 0u && rjit_atom_disjoint_bm8(entry, ya, entry[ya], is_unicode, q_bm)) {
                pc = ye;
                continue;
            }
            if (fsz > 0 && ftgt >= 0 && (uint32_t)ftgt < bc_len) {
                uint32_t z_pc = pc + (uint32_t)fsz;
                int zsz = (z_pc < bc_len) ? rjit_opcode_len(entry, z_pc, bc_len) : 0;
                if (zsz > 0 && z_pc + (uint32_t)zsz == (uint32_t)ftgt &&
                    rjit_is_single_quant_atom_op(entry[z_pc]) &&
                    rjit_atom_disjoint_bm8(entry, z_pc, entry[z_pc], is_unicode, q_bm)) {
                    pc = (uint32_t)ftgt;
                    continue;
                }
            }
        }
        if (rjit_zero_bt_enabled()) {
            uint64_t fbm[4];
            if (rjit_collect_cfg_start_bm8(fbm, entry + pc, bc_len - pc, is_unicode) &&
                ((q_bm[0] & fbm[0]) | (q_bm[1] & fbm[1]) | (q_bm[2] & fbm[2]) |
                 (q_bm[3] & fbm[3])) == 0ULL)
                return 1;
        }
        return 0;
    }
    return 0;
}

#define RJIT_ZERO_BT_MAX_CAPS 16u
#define RJIT_ZERO_BT_MAX_SLOTS 32u
#define RJIT_DIAMOND_MAX_ARMS 16u
#define RJIT_DIAMOND_MAX_LEN 16u

typedef struct RJitLitArm8 {
    uint8_t len;
    uint8_t ch[RJIT_DIAMOND_MAX_LEN];
    uint8_t fold20[RJIT_DIAMOND_MAX_LEN];
} RJitLitArm8;

typedef struct RJitLitDiamond8 {
    int ok;
    uint32_t num_arms;
    uint32_t join_pc;
    RJitLitArm8 arms[RJIT_DIAMOND_MAX_ARMS];
} RJitLitDiamond8;

typedef struct RJitZeroBtInfo {
    int ok;
    uint32_t written_mask;
    uint32_t mandatory_mask;
    uint32_t opt_mask;
    uint32_t fuse_entry_mask;
    uint32_t fuse_tail_mask;
    uint32_t stack_stage_cnt;
    int8_t slot_reg[RJIT_ZERO_BT_MAX_SLOTS];
    int16_t slot_sp_off[RJIT_ZERO_BT_MAX_SLOTS];
    uint8_t uses_extra_reg0; /* RBP / X23_X24 */
    uint8_t uses_extra_reg1; /* R15 / X25_X26 */
    uint8_t rdi_free;        /* caller-saved GPR0 free across body */
    uint8_t rsi_free;        /* caller-saved GPR1 free across body */
    uint8_t has_lookahead;   /* contains stackless stateless inline (?=...) / (?!...) */
} RJitZeroBtInfo;

typedef struct RJitBitmapEntry {
    uint64_t bm[4];
    int32_t lbl;
} RJitBitmapEntry;

typedef struct RJitCompiler {
    TJitBuf code;
    int32_t *pc_labels;
    uint8_t *is_target;
    uint32_t bc_len;
    int cap_count;
    int32_t no_match_lbl;
    int32_t ret_lbl;
    int32_t ret_0_lbl;
    int32_t poll_timeout_lbl;
    int32_t grow_stack_lbl;
    int32_t save_cap_check_lbl;
    int32_t word_bm_lbl;
    int32_t get_char_u_lbl;
    int32_t peek_char_u_lbl;
    int32_t prev_char_u_lbl;
    int is_zero_bt;
    RJitZeroBtInfo zbt;
    RJitBitmapEntry bitmaps[RJIT_MAX_BITMAPS];
    uint32_t bitmap_cnt;
} RJitCompiler;

static int32_t rjit_intern_bitmap(RJitCompiler *rc, const uint64_t bm[4])
{
    for (uint32_t i = 0; i < rc->bitmap_cnt; i++) {
        if (memcmp(rc->bitmaps[i].bm, bm, 32) == 0)
            return rc->bitmaps[i].lbl;
    }
    if (rc->bitmap_cnt >= RJIT_MAX_BITMAPS)
        return -1;
    int32_t lbl = tb_new_label(&rc->code);
    memcpy(rc->bitmaps[rc->bitmap_cnt].bm, bm, 32);
    rc->bitmaps[rc->bitmap_cnt].lbl = lbl;
    rc->bitmap_cnt++;
    return lbl;
}

/* ============================================================================
 * Dual-Width (8-bit & 16-bit) Mandatory Literal Prefix & Fixed/Bounded-Offset
 * Anchor Substring Analyzer for First+Last Dual-Character SIMD Vector Scanning:
 *   Walks the mandatory post-dominating prefix spine of `entry[0..bc_len)`
 *   (including zero-width assertions/saves, fixed/bounded single-atom loops
 *   `{m}` / `{m,n}` / `{0,n}` / `?`, and reconverging multi-arm alternation
 *   diamonds `(?:A|B|C)`), extracts all provably mandatory literal substring
 *   islands `A[0..L-1]` (`L >= 2`, exact or 0x20-foldable `/i` pairs), and
 *   selects the highest-selectivity anchor island within `max_off <= 48`,
 *   `max_off - min_off <= 32`.
 * ============================================================================ */
#define RJIT_ANCHOR_MAX_LEN 32u
#define RJIT_ANCHOR_MAX_OFFSET 48u
#define RJIT_ANCHOR_MAX_WINDOW 32u

typedef struct RJitAnchorInfo8 {
    int ok;
    uint32_t len;
    uint32_t min_off;
    uint32_t max_off;
    uint8_t ch[RJIT_ANCHOR_MAX_LEN];
    uint8_t fold20[RJIT_ANCHOR_MAX_LEN];
} RJitAnchorInfo8;

static int rjit_anchor_is_zero_width_op(int op)
{
    return (op == REOP_save_start || op == REOP_save_end || op == REOP_save_reset ||
            op == REOP_set_char_pos || op == REOP_literal_hint || op == REOP_search_lookahead ||
            op == REOP_line_start || op == REOP_line_start_m || op == REOP_line_end ||
            op == REOP_line_end_m || op == REOP_word_boundary || op == REOP_word_boundary_i ||
            op == REOP_not_word_boundary || op == REOP_not_word_boundary_i);
}

static void rjit_anchor_build_back_targets(uint8_t back_bm[256], const uint8_t *entry,
                                           uint32_t bc_len)
{
    memset(back_bm, 0, 256);
    for (uint32_t p = 0; p < bc_len;) {
        int op = entry[p];
        int sz = rjit_opcode_len(entry, p, bc_len);
        if (sz <= 0)
            break;
        int32_t bt = rjit_branch_target(entry, p, op);
        if (bt >= 0 && (uint32_t)bt <= p && (uint32_t)bt < 2048u)
            back_bm[(uint32_t)bt >> 3] |= (uint8_t)(1u << ((uint32_t)bt & 7u));
        p += (uint32_t)sz;
    }
}

static inline int rjit_anchor_is_back_tgt(const uint8_t back_bm[256], uint32_t pc)
{
    return (pc >= 2048u) || ((back_bm[pc >> 3] & (uint8_t)(1u << (pc & 7u))) != 0);
}

static int rjit_anchor_atom_unit_bounds(const uint8_t *entry, uint32_t bc_len, uint32_t pos, int op,
                                        int is_16bit, int cbuf_type, bool is_unicode,
                                        uint32_t *out_min_u, uint32_t *out_max_u)
{
    if (!rjit_is_single_quant_atom_op(op))
        return 0;
    if (!is_16bit) {
        uint64_t abm[4];
        rjit_build_bitmap8(abm, entry, pos, op, is_unicode);
        if ((abm[0] | abm[1] | abm[2] | abm[3]) == 0ULL)
            return 0;
        *out_min_u = 1u;
        *out_max_u = 1u;
        return 1;
    }
    if (cbuf_type == 1) {
        if ((op == REOP_char32 || op == REOP_char32_i) && get_u32(entry + pos + 1) > 0xFFFFu)
            return 0;
        *out_min_u = 1u;
        *out_max_u = 1u;
        return 1;
    }
    /* cbuf_type == 2 (UTF-16 /u): query full 32-bit [0..0x10FFFF] intervals via rjit16_extract_raw_intervals32
     * so REOP_dot / REOP_not_space / open-ended REOP_range properly report max_u = 2 UTF-16 code units! */
    uint32_t raw_lo[64], raw_hi[64], rn = 0;
    if (rjit16_extract_raw_intervals32(raw_lo, raw_hi, &rn, entry, bc_len, pos, op, 2) && rn > 0) {
        int any_bmp = 0, any_astral = 0;
        for (uint32_t i = 0; i < rn; i++) {
            if (raw_lo[i] <= 0xFFFFu)
                any_bmp = 1;
            if (raw_hi[i] >= 0x10000u)
                any_astral = 1;
        }
        if (!any_bmp && !any_astral)
            return 0;
        *out_min_u = any_bmp ? 1u : 2u;
        *out_max_u = any_astral ? 2u : 1u;
        return 1;
    }
    *out_min_u = 1u;
    *out_max_u = 2u;
    return 1;
}

/* Recognizes bounded single-atom loops ({m}, {m,n}, {m,n}?, {0,n}, {0,n}?) independently of inner quant toggles */
static int rjit_anchor_match_bounded_quant(const uint8_t *entry, uint32_t bc_len, uint32_t pos,
                                           const uint8_t back_bm[256], uint32_t *out_atom_pc,
                                           uint32_t *out_exit_pc, uint32_t *out_qmin,
                                           uint32_t *out_qmax)
{
    int op = entry[pos];
    if (op == REOP_set_i32 && !rjit_anchor_is_back_tgt(back_bm, pos) && pos + 6u < bc_len) {
        uint32_t reg = entry[pos + 1];
        uint32_t val = get_u32(entry + pos + 2);
        if (val < 1u || val > RJIT_ANCHOR_MAX_OFFSET)
            return 0;
        uint32_t atom_pc = pos + 6u;
        int lsz = rjit_opcode_len(entry, atom_pc, bc_len);
        if (lsz <= 0 || !rjit_is_single_quant_atom_op(entry[atom_pc]))
            return 0;
        uint32_t loop_pc = atom_pc + (uint32_t)lsz;
        if (loop_pc + 6u < bc_len && entry[loop_pc] == REOP_loop && entry[loop_pc + 1] == reg &&
            rjit_branch_target(entry, loop_pc, REOP_loop) == (int32_t)atom_pc &&
            !rjit_has_external_target_in_span2(entry, bc_len, loop_pc, UINT32_MAX, pos + 1u,
                                               loop_pc + 6u)) {
            *out_atom_pc = atom_pc;
            *out_exit_pc = loop_pc + 6u;
            *out_qmin = val;
            *out_qmax = val;
            return 1;
        }
        if (loop_pc + 10u < bc_len &&
            (entry[loop_pc] == REOP_loop_split_goto_first ||
             entry[loop_pc] == REOP_loop_split_next_first) &&
            entry[loop_pc + 1] == reg &&
            rjit_branch_target(entry, loop_pc, entry[loop_pc]) == (int32_t)atom_pc) {
            uint32_t limit = get_u32(entry + loop_pc + 2);
            if (limit < val && !rjit_has_external_target_in_span2(
                                   entry, bc_len, loop_pc, UINT32_MAX, pos + 1u, loop_pc + 10u)) {
                *out_atom_pc = atom_pc;
                *out_exit_pc = loop_pc + 10u;
                *out_qmin = val - limit;
                *out_qmax = val;
                return 1;
            }
        }
        return 0;
    }
    if ((op == REOP_split_goto_first || op == REOP_split_next_first ||
         op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first) &&
        !rjit_anchor_is_back_tgt(back_bm, pos)) {
        int32_t tgt = rjit_branch_target(entry, pos, op);
        uint32_t fall = pos + 5u;
        if (tgt > (int32_t)(fall + 6u) && (uint32_t)tgt < bc_len && entry[fall] == REOP_set_i32) {
            uint32_t reg = entry[fall + 1];
            uint32_t val = get_u32(entry + fall + 2);
            uint32_t atom_pc = fall + 6u;
            int lsz = rjit_opcode_len(entry, atom_pc, bc_len);
            if (val >= 1u && val <= RJIT_ANCHOR_MAX_OFFSET && lsz > 0 &&
                rjit_is_single_quant_atom_op(entry[atom_pc])) {
                uint32_t loop_pc = atom_pc + (uint32_t)lsz;
                if (loop_pc + 10u == (uint32_t)tgt &&
                    (entry[loop_pc] == REOP_loop_split_goto_first ||
                     entry[loop_pc] == REOP_loop_split_next_first) &&
                    entry[loop_pc + 1] == reg && get_u32(entry + loop_pc + 2) == val &&
                    rjit_branch_target(entry, loop_pc, entry[loop_pc]) == (int32_t)atom_pc &&
                    !rjit_has_external_target_in_span2(entry, bc_len, pos, loop_pc, pos + 1u,
                                                       (uint32_t)tgt)) {
                    *out_atom_pc = atom_pc;
                    *out_exit_pc = (uint32_t)tgt;
                    *out_qmin = 0u;
                    *out_qmax = val;
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* Walks a straight-line basic block [start_pc, end_pc) with no splits or back-targets */
static int rjit_anchor_walk_linear_span(const uint8_t *entry, uint32_t bc_len, uint32_t start_pc,
                                        uint32_t end_pc, const uint8_t back_bm[256], int is_16bit,
                                        int cbuf_type, bool is_unicode, uint32_t *out_min_u,
                                        uint32_t *out_max_u)
{
    uint32_t p = start_pc, smin = 0u, smax = 0u;
    int budget = 32;
    while (p < end_pc) {
        if (--budget < 0 || rjit_anchor_is_back_tgt(back_bm, p))
            return 0;
        int op = entry[p];
        int sz = rjit_opcode_len(entry, p, bc_len);
        if (sz <= 0 || p + (uint32_t)sz > end_pc)
            return 0;
        if (rjit_anchor_is_zero_width_op(op)) {
            p += (uint32_t)sz;
            continue;
        }
        uint32_t q_atom = 0, q_exit = 0, qmin = 0, qmax = 0;
        if (rjit_anchor_match_bounded_quant(entry, bc_len, p, back_bm, &q_atom, &q_exit, &qmin,
                                            &qmax) &&
            q_exit <= end_pc) {
            uint32_t amin = 0, amax = 0;
            if (!rjit_anchor_atom_unit_bounds(entry, bc_len, q_atom, entry[q_atom], is_16bit,
                                              cbuf_type, is_unicode, &amin, &amax))
                return 0;
            smin += qmin * amin;
            smax += qmax * amax;
            if (smax > RJIT_ANCHOR_MAX_OFFSET)
                return 0;
            p = q_exit;
            continue;
        }
        uint32_t amin = 0, amax = 0;
        if (rjit_anchor_atom_unit_bounds(entry, bc_len, p, op, is_16bit, cbuf_type, is_unicode,
                                         &amin, &amax)) {
            uint32_t next_p = p + (uint32_t)sz;
            if (next_p < bc_len) {
                int nop = entry[next_p];
                int32_t nbt = rjit_branch_target(entry, next_p, nop);
                if (nbt >= 0 && (uint32_t)nbt <= p)
                    return 0;
            }
            smin += amin;
            smax += amax;
            if (smax > RJIT_ANCHOR_MAX_OFFSET)
                return 0;
            p = next_p;
            continue;
        }
        return 0;
    }
    if (p != end_pc)
        return 0;
    *out_min_u = smin;
    *out_max_u = smax;
    return 1;
}

/* Steps over either an optional subsequence `X?` or a multi-arm alternation diamond `(?:A|B|C)` */
static int rjit_anchor_step_split_diamond(const uint8_t *entry, uint32_t bc_len, uint32_t pos,
                                          const uint8_t back_bm[256], int is_16bit, int cbuf_type,
                                          bool is_unicode, uint32_t *out_join_pc,
                                          uint32_t *out_add_min, uint32_t *out_add_max)
{
    int op = entry[pos];
    if (!(op == REOP_split_goto_first || op == REOP_split_next_first ||
          op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first))
        return 0;
    if (rjit_anchor_is_back_tgt(back_bm, pos))
        return 0;
    int32_t tgt = rjit_branch_target(entry, pos, op);
    uint32_t fall = pos + 5u;
    if (tgt <= (int32_t)fall || (uint32_t)tgt >= bc_len || (uint32_t)tgt >= 2048u)
        return 0;

    /* 1. Optional sub-sequence `X?`: split targets `tgt`, and `[fall, tgt)` is straight-line */
    uint32_t opt_min = 0, opt_max = 0;
    if (rjit_anchor_walk_linear_span(entry, bc_len, fall, (uint32_t)tgt, back_bm, is_16bit,
                                     cbuf_type, is_unicode, &opt_min, &opt_max) &&
        !rjit_has_external_target_in_span2(entry, bc_len, pos, UINT32_MAX, pos + 1u,
                                           (uint32_t)tgt)) {
        *out_join_pc = (uint32_t)tgt;
        *out_add_min = 0u;
        *out_add_max = opt_max;
        return 1;
    }

    /* 2. Multi-arm alternation diamond `(?:B1|B2|...|Bk)` where all arms join at `join_pc` */
    uint32_t arm_pc = pos;
    uint32_t join_pc = 0;
    int have_join = 0;
    uint32_t min_u = UINT32_MAX, max_u = 0u;
    for (int arm = 0; arm < 8; arm++) {
        int aop = entry[arm_pc];
        if (aop == REOP_split_goto_first || aop == REOP_split_next_first ||
            aop == REOP_split_guard_goto_first || aop == REOP_split_guard_next_first) {
            if (rjit_anchor_is_back_tgt(back_bm, arm_pc))
                return 0;
            int32_t next_arm = rjit_branch_target(entry, arm_pc, aop);
            if (next_arm <= (int32_t)(arm_pc + 10u) || (uint32_t)next_arm >= bc_len ||
                (uint32_t)next_arm >= 2048u)
                return 0;
            uint32_t goto_pc = (uint32_t)next_arm - 5u;
            if (entry[goto_pc] != REOP_goto)
                return 0;
            int32_t j_tgt = rjit_branch_target(entry, goto_pc, REOP_goto);
            if (j_tgt <= next_arm || (uint32_t)j_tgt >= bc_len || (uint32_t)j_tgt >= 2048u)
                return 0;
            if (!have_join) {
                join_pc = (uint32_t)j_tgt;
                have_join = 1;
            } else if (join_pc != (uint32_t)j_tgt) {
                return 0;
            }
            uint32_t bmin = 0, bmax = 0;
            if (!rjit_anchor_walk_linear_span(entry, bc_len, arm_pc + 5u, goto_pc, back_bm,
                                              is_16bit, cbuf_type, is_unicode, &bmin, &bmax))
                return 0;
            if (bmin < min_u)
                min_u = bmin;
            if (bmax > max_u)
                max_u = bmax;
            arm_pc = (uint32_t)next_arm;
            continue;
        }
        /* Final arm [arm_pc, join_pc) */
        if (!have_join || arm_pc >= join_pc)
            return 0;
        uint32_t bmin = 0, bmax = 0;
        if (!rjit_anchor_walk_linear_span(entry, bc_len, arm_pc, join_pc, back_bm, is_16bit,
                                          cbuf_type, is_unicode, &bmin, &bmax))
            return 0;
        if (bmin < min_u)
            min_u = bmin;
        if (bmax > max_u)
            max_u = bmax;
        *out_join_pc = join_pc;
        *out_add_min = min_u;
        *out_add_max = max_u;
        return 1;
    }
    return 0;
}

static int rjit_anchor_char_rarity_bonus(uint32_t c, int fold20)
{
    int b = fold20 ? 0 : 5;
    if (c >= 0x80u)
        return b + 16;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ' '))
        return b + 12;
    return b + 4;
}

static int rjit_anchor_score_island8(const RJitAnchorInfo8 *cand)
{
    if (cand->len < 2u || cand->max_off > RJIT_ANCHOR_MAX_OFFSET ||
        (cand->max_off - cand->min_off) > RJIT_ANCHOR_MAX_WINDOW)
        return -1;
    uint32_t eff_len = (cand->len < 18u) ? cand->len : 18u;
    int score = (int)(eff_len * 14u);
    score += rjit_anchor_char_rarity_bonus(cand->ch[0], cand->fold20[0]);
    score += rjit_anchor_char_rarity_bonus(cand->ch[cand->len - 1u], cand->fold20[cand->len - 1u]);
    if (cand->ch[0] != cand->ch[cand->len - 1u])
        score += 8;
    score -= (int)((cand->max_off - cand->min_off) * 7u);
    if (cand->min_off > 0u)
        score -= 4;
    return (score > 0) ? score : 1;
}

/* Try to decode an 8-bit single-byte exact or 0x20-foldable literal atom at `pos` */
static int rjit_anchor_try_lit8(const uint8_t *entry, uint32_t pos, int op, bool is_unicode,
                                uint8_t *out_ch, uint8_t *out_fold20)
{
    if (!(op == REOP_char || op == REOP_char_i || op == REOP_char32 || op == REOP_char32_i ||
          op == REOP_range || op == REOP_range_i || op == REOP_range32 || op == REOP_range32_i))
        return 0;
    uint64_t abm[4];
    rjit_build_bitmap8(abm, entry, pos, op, is_unicode);
    int cnt = 0, c0 = -1, c1 = -1;
    for (int w = 0; w < 4; w++) {
        uint64_t bits = abm[w];
        while (bits) {
            int b = __builtin_ctzll(bits);
            int ch = (w << 6) + b;
            if (cnt == 0)
                c0 = ch;
            else if (cnt == 1)
                c1 = ch;
            cnt++;
            if (cnt > 2)
                return 0;
            bits &= bits - 1ULL;
        }
    }
    if (cnt == 1) {
        *out_ch = (uint8_t)c0;
        *out_fold20 = 0;
        return 1;
    }
    if (cnt == 2 && ((c0 ^ c1) == 0x20)) {
        *out_ch = (uint8_t)(c0 | 0x20);
        *out_fold20 = 1;
        return 1;
    }
    return 0;
}

static void rjit_extract_anchor8(RJitAnchorInfo8 *best, const uint8_t *entry, uint32_t bc_len,
                                 bool is_unicode)
{
    memset(best, 0, sizeof(*best));
    if (!rjit_simd_anchor_enabled() || bc_len == 0)
        return;

    uint8_t back_bm[256];
    rjit_anchor_build_back_targets(back_bm, entry, bc_len);

    RJitAnchorInfo8 cur;
    memset(&cur, 0, sizeof(cur));
    uint32_t cur_island_start_pc = 0;
    int best_score = -1;
    uint32_t cur_min = 0u, cur_max = 0u;
    uint32_t p = 0u;
    int budget = 160;

    while (p < bc_len && --budget >= 0) {
        int op = entry[p];
        int sz = rjit_opcode_len(entry, p, bc_len);
        if (sz <= 0)
            break;

        /* Zero-width non-branching ops preserve contiguous literal islands */
        if (rjit_anchor_is_zero_width_op(op)) {
            if (cur.len > 0 && rjit_anchor_is_back_tgt(back_bm, p)) {
                if (!rjit_has_external_target_in_span2(entry, bc_len, UINT32_MAX, UINT32_MAX,
                                                       cur_island_start_pc + 1u, p)) {
                    int sc = rjit_anchor_score_island8(&cur);
                    if (sc > best_score) {
                        *best = cur;
                        best->ok = 1;
                        best_score = sc;
                    }
                }
                cur.len = 0;
                break;
            }
            p += (uint32_t)sz;
            continue;
        }

        /* Check bounded loops BEFORE checking back_bm (note: pos itself is set_i32 or split, not loop target) */
        uint32_t q_atom = 0, q_exit = 0, qmin = 0, qmax = 0;
        if (rjit_anchor_match_bounded_quant(entry, bc_len, p, back_bm, &q_atom, &q_exit, &qmin,
                                            &qmax)) {
            if (cur.len > 0) {
                if (!rjit_has_external_target_in_span2(entry, bc_len, UINT32_MAX, UINT32_MAX,
                                                       cur_island_start_pc + 1u, p)) {
                    int sc = rjit_anchor_score_island8(&cur);
                    if (sc > best_score) {
                        *best = cur;
                        best->ok = 1;
                        best_score = sc;
                    }
                }
                cur.len = 0;
            }
            /* Check if the repeated atom is ITSELF an exact/fold20 literal with qmin >= 2! */
            uint8_t lch = 0, lf20 = 0;
            if (qmin >= 2u &&
                rjit_anchor_try_lit8(entry, q_atom, entry[q_atom], is_unicode, &lch, &lf20)) {
                RJitAnchorInfo8 rep;
                memset(&rep, 0, sizeof(rep));
                rep.min_off = cur_min;
                rep.max_off = cur_max;
                rep.len = (qmin < RJIT_ANCHOR_MAX_LEN) ? qmin : RJIT_ANCHOR_MAX_LEN;
                for (uint32_t k = 0; k < rep.len; k++) {
                    rep.ch[k] = lch;
                    rep.fold20[k] = lf20;
                }
                int sc = rjit_anchor_score_island8(&rep);
                if (sc > best_score) {
                    *best = rep;
                    best->ok = 1;
                    best_score = sc;
                }
            }
            uint32_t amin = 0, amax = 0;
            if (!rjit_anchor_atom_unit_bounds(entry, bc_len, q_atom, entry[q_atom], 0, 0,
                                              is_unicode, &amin, &amax))
                break;
            cur_min += qmin * amin;
            cur_max += qmax * amax;
            if (cur_max > RJIT_ANCHOR_MAX_OFFSET || (cur_max - cur_min) > RJIT_ANCHOR_MAX_WINDOW)
                break;
            p = q_exit;
            continue;
        }

        if (rjit_anchor_is_back_tgt(back_bm, p))
            break;

        /* Check if `p` is followed immediately by a backward split (`X+` / `X+?`) */
        uint32_t next_p = p + (uint32_t)sz;
        int has_trailing_back_split = 0;
        if (next_p < bc_len) {
            int nop = entry[next_p];
            if (nop == REOP_split_goto_first || nop == REOP_split_next_first ||
                nop == REOP_split_guard_goto_first || nop == REOP_split_guard_next_first) {
                int32_t nbt = rjit_branch_target(entry, next_p, nop);
                if (nbt >= 0 && (uint32_t)nbt <= p)
                    has_trailing_back_split = 1;
            }
        }

        uint8_t lch = 0, lf20 = 0;
        if (rjit_anchor_try_lit8(entry, p, op, is_unicode, &lch, &lf20)) {
            if (cur.len == 0) {
                cur.min_off = cur_min;
                cur.max_off = cur_max;
                cur_island_start_pc = p;
            }
            if (cur.len < RJIT_ANCHOR_MAX_LEN) {
                cur.ch[cur.len] = lch;
                cur.fold20[cur.len] = lf20;
                cur.len++;
            }
            cur_min += 1u;
            if (has_trailing_back_split) {
                /* `X+` consumes at least 1 `X` (included in `cur`!), then unbounded more -> flush & stop! */
                if (!rjit_has_external_target_in_span2(entry, bc_len, next_p, UINT32_MAX,
                                                       cur_island_start_pc + 1u, next_p)) {
                    int sc = rjit_anchor_score_island8(&cur);
                    if (sc > best_score) {
                        *best = cur;
                        best->ok = 1;
                        best_score = sc;
                    }
                }
                cur.len = 0;
                break;
            }
            cur_max += 1u;
            p = next_p;
            continue;
        }

        /* Non-literal op: flush any open literal island first */
        if (cur.len > 0) {
            if (!rjit_has_external_target_in_span2(entry, bc_len, UINT32_MAX, UINT32_MAX,
                                                   cur_island_start_pc + 1u, p)) {
                int sc = rjit_anchor_score_island8(&cur);
                if (sc > best_score) {
                    *best = cur;
                    best->ok = 1;
                    best_score = sc;
                }
            }
            cur.len = 0;
        }

        if (has_trailing_back_split)
            break;

        /* Zero-width positive / negative lookahead assertion or unconditional forward goto */
        if (op == REOP_lookahead || op == REOP_negative_lookahead || op == REOP_goto) {
            int32_t tgt = rjit_branch_target(entry, p, op);
            if (tgt <= (int32_t)p || (uint32_t)tgt >= bc_len)
                break;
            p = (uint32_t)tgt;
            continue;
        }

        /* Optional sub-sequence `X?` or reconverging alternation diamond `(?:A|B|C)` */
        uint32_t join_pc = 0, dmin = 0, dmax = 0;
        if (rjit_anchor_step_split_diamond(entry, bc_len, p, back_bm, 0, 0, is_unicode, &join_pc,
                                           &dmin, &dmax)) {
            cur_min += dmin;
            cur_max += dmax;
            if (cur_max > RJIT_ANCHOR_MAX_OFFSET || (cur_max - cur_min) > RJIT_ANCHOR_MAX_WINDOW)
                break;
            p = join_pc;
            continue;
        }

        /* Single non-literal atom (`\d`, `\w`, `.`, `[0-9a-f]`, etc.) */
        uint32_t amin = 0, amax = 0;
        if (rjit_anchor_atom_unit_bounds(entry, bc_len, p, op, 0, 0, is_unicode, &amin, &amax)) {
            cur_min += amin;
            cur_max += amax;
            if (cur_max > RJIT_ANCHOR_MAX_OFFSET || (cur_max - cur_min) > RJIT_ANCHOR_MAX_WINDOW)
                break;
            p = next_p;
            continue;
        }
        break;
    }

    if (cur.len > 0 && !rjit_has_external_target_in_span2(entry, bc_len, UINT32_MAX, UINT32_MAX,
                                                          cur_island_start_pc + 1u, p)) {
        int sc = rjit_anchor_score_island8(&cur);
        if (sc > best_score) {
            *best = cur;
            best->ok = 1;
        }
    }
}

/* ============================================================================
 * Dual-Width (8-bit & 16-bit) Teddy Dual-Position Nibble Fingerprint
 * Multi-Pattern Analyzer (`rjit_extract_teddy8` & `rjit_extract_teddy16`):
 *   Enumerates mandatory literal branch prefixes `P_0 .. P_{K-1}` (`2 <= K <= 24`,
 *   each `L_m >= 2` up to 16 units) at fixed leading offset `D` (`0 <= D <= 32`),
 *   packs branches into 8 bit-plane buckets (8-bit) or 4 full-4-nibble bit-plane
 *   buckets (16-bit UTF-16, including 3-way `/iu` folds `U+017F` / `U+212A`),
 *   and selects the minimum-collision fingerprint pair `(pos0, pos1)` across
 *   `0 <= pos0 < pos1 < min(L_min, 8)`.
 * ============================================================================ */
#define RJIT_TEDDY_MAX_PATS 24u
#define RJIT_TEDDY_MAX_PAT_LEN 16u
#define RJIT_TEDDY_MAX_FIXED_OFF 32u

typedef struct RJitTeddyPat8 {
    uint8_t len;
    uint8_t bucket;
    uint8_t ch[RJIT_TEDDY_MAX_PAT_LEN];
    uint8_t fold20[RJIT_TEDDY_MAX_PAT_LEN];
} RJitTeddyPat8;

typedef struct RJitTeddyInfo8 {
    int ok;
    uint32_t num_pats;
    uint32_t num_buckets;
    uint32_t fixed_off;
    uint32_t min_len;
    uint32_t max_len;
    uint32_t pos0;
    uint32_t pos1;
    uint8_t lut0[32]; /* [0..15] = low-nibble bucket mask, [16..31] = high-nibble bucket mask */
    uint8_t lut1[32];
    RJitTeddyPat8 pats[RJIT_TEDDY_MAX_PATS];
} RJitTeddyInfo8;

typedef struct RJitTeddyDfs8 {
    uint32_t pc;
    uint8_t len;
    uint8_t ch[RJIT_TEDDY_MAX_PAT_LEN];
    uint8_t fold20[RJIT_TEDDY_MAX_PAT_LEN];
} RJitTeddyDfs8;

static int rjit_teddy_add_pat8(RJitTeddyInfo8 *ti, const RJitTeddyDfs8 *st)
{
    if (st->len < 2u)
        return 0;
    for (uint32_t i = 0; i < ti->num_pats; i++) {
        /* If an already-recorded pattern is a prefix of `st` (or equal), `st` is redundant! */
        if (ti->pats[i].len <= st->len && memcmp(ti->pats[i].ch, st->ch, ti->pats[i].len) == 0 &&
            memcmp(ti->pats[i].fold20, st->fold20, ti->pats[i].len) == 0)
            return 1;
        /* If `st` is a strict prefix of `ti->pats[i]`, replace `pats[i]` with the shorter necessary prefix */
        if (st->len < ti->pats[i].len && memcmp(ti->pats[i].ch, st->ch, st->len) == 0 &&
            memcmp(ti->pats[i].fold20, st->fold20, st->len) == 0) {
            ti->pats[i].len = st->len;
            memcpy(ti->pats[i].ch, st->ch, st->len);
            memcpy(ti->pats[i].fold20, st->fold20, st->len);
            return 1;
        }
    }
    if (ti->num_pats >= RJIT_TEDDY_MAX_PATS)
        return 0;
    RJitTeddyPat8 *dst = &ti->pats[ti->num_pats++];
    memset(dst, 0, sizeof(*dst));
    dst->len = st->len;
    memcpy(dst->ch, st->ch, st->len);
    memcpy(dst->fold20, st->fold20, st->len);
    return 1;
}

static void rjit_teddy8_build_luts_for_pair(const RJitTeddyInfo8 *ti,
                                            const uint8_t bucket_of[RJIT_TEDDY_MAX_PATS],
                                            uint32_t p0, uint32_t p1, uint8_t lut0[32],
                                            uint8_t lut1[32])
{
    memset(lut0, 0, 32);
    memset(lut1, 0, 32);
    for (uint32_t m = 0; m < ti->num_pats; m++) {
        uint8_t bbit = (uint8_t)(1u << bucket_of[m]);
        uint8_t c0 = ti->pats[m].ch[p0];
        lut0[c0 & 0x0Fu] |= bbit;
        lut0[16u + (c0 >> 4)] |= bbit;
        if (ti->pats[m].fold20[p0]) {
            uint8_t c0u = (uint8_t)(c0 & ~0x20u);
            lut0[c0u & 0x0Fu] |= bbit;
            lut0[16u + (c0u >> 4)] |= bbit;
        }
        uint8_t c1 = ti->pats[m].ch[p1];
        lut1[c1 & 0x0Fu] |= bbit;
        lut1[16u + (c1 >> 4)] |= bbit;
        if (ti->pats[m].fold20[p1]) {
            uint8_t c1u = (uint8_t)(c1 & ~0x20u);
            lut1[c1u & 0x0Fu] |= bbit;
            lut1[16u + (c1u >> 4)] |= bbit;
        }
    }
}

static uint32_t rjit_teddy8_assign_and_cost(const RJitTeddyInfo8 *ti, uint32_t p0, uint32_t p1,
                                            uint8_t out_bucket[RJIT_TEDDY_MAX_PATS],
                                            uint32_t *out_nbuckets, uint32_t *out_ascii_hits)
{
    uint32_t K = ti->num_pats;
    if (K <= 8u) {
        for (uint32_t m = 0; m < K; m++)
            out_bucket[m] = (uint8_t)m;
        *out_nbuckets = K;
    } else {
        /* Greedy shared-(c0, c1) bucket packing into 8 buckets */
        uint16_t lo0[8] = {0}, hi0[8] = {0}, lo1[8] = {0}, hi1[8] = {0};
        uint8_t bcnt[8] = {0};
        uint32_t nb = 0;
        for (uint32_t m = 0; m < K; m++) {
            uint8_t c0 = ti->pats[m].ch[p0], f0 = ti->pats[m].fold20[p0];
            uint8_t c1 = ti->pats[m].ch[p1], f1 = ti->pats[m].fold20[p1];
            uint16_t m_lo0 = (uint16_t)(1u << (c0 & 15u));
            uint16_t m_hi0 =
                (uint16_t)((1u << (c0 >> 4)) | (f0 ? (1u << ((c0 & ~0x20u) >> 4)) : 0u));
            uint16_t m_lo1 = (uint16_t)(1u << (c1 & 15u));
            uint16_t m_hi1 =
                (uint16_t)((1u << (c1 >> 4)) | (f1 ? (1u << ((c1 & ~0x20u) >> 4)) : 0u));
            if (nb < 8u) {
                /* First check if an existing bucket ALREADY matches identical (m_lo0, m_hi0) or (m_lo1, m_hi1) */
                int exact_b = -1;
                for (uint32_t b = 0; b < nb; b++) {
                    if (lo0[b] == m_lo0 && hi0[b] == m_hi0 && lo1[b] == m_lo1 && hi1[b] == m_hi1) {
                        exact_b = (int)b;
                        break;
                    }
                }
                if (exact_b >= 0) {
                    out_bucket[m] = (uint8_t)exact_b;
                    bcnt[exact_b]++;
                    continue;
                }
                out_bucket[m] = (uint8_t)nb;
                lo0[nb] = m_lo0;
                hi0[nb] = m_hi0;
                lo1[nb] = m_lo1;
                hi1[nb] = m_hi1;
                bcnt[nb] = 1u;
                nb++;
                continue;
            }
            uint32_t best_b = 0, best_delta = UINT32_MAX;
            for (uint32_t b = 0; b < 8u; b++) {
                uint32_t old_v =
                    (uint32_t)__builtin_popcount(lo0[b]) * (uint32_t)__builtin_popcount(hi0[b]) *
                    (uint32_t)__builtin_popcount(lo1[b]) * (uint32_t)__builtin_popcount(hi1[b]);
                uint32_t new_v = (uint32_t)__builtin_popcount((unsigned)(lo0[b] | m_lo0)) *
                                 (uint32_t)__builtin_popcount((unsigned)(hi0[b] | m_hi0)) *
                                 (uint32_t)__builtin_popcount((unsigned)(lo1[b] | m_lo1)) *
                                 (uint32_t)__builtin_popcount((unsigned)(hi1[b] | m_hi1));
                uint32_t delta = (new_v - old_v) * 8u + (uint32_t)bcnt[b] * 3u;
                if (delta < best_delta) {
                    best_delta = delta;
                    best_b = b;
                }
            }
            out_bucket[m] = (uint8_t)best_b;
            lo0[best_b] |= m_lo0;
            hi0[best_b] |= m_hi0;
            lo1[best_b] |= m_lo1;
            hi1[best_b] |= m_hi1;
            bcnt[best_b]++;
        }
        *out_nbuckets = nb;
    }

    uint8_t lut0[32], lut1[32];
    rjit_teddy8_build_luts_for_pair(ti, out_bucket, p0, p1, lut0, lut1);

    /* Exact weighted joint collision score across printable ASCII [0x20..0x7E]^2 */
    uint8_t b0_ascii[95], b1_ascii[95], wt[95];
    for (uint32_t i = 0; i < 95u; i++) {
        uint32_t c = 0x20u + i;
        b0_ascii[i] = (uint8_t)(lut0[c & 15u] & lut0[16u + (c >> 4)]);
        b1_ascii[i] = (uint8_t)(lut1[c & 15u] & lut1[16u + (c >> 4)]);
        wt[i] = ((c >= 'a' && c <= 'z') || c == ' ' || c == 'e' || c == 't') ? 3u : 1u;
    }
    uint32_t raw_hits = 0, weighted_cost = 0;
    for (uint32_t i = 0; i < 95u; i++) {
        uint8_t m0 = b0_ascii[i];
        if (!m0)
            continue;
        uint32_t wi = wt[i];
        for (uint32_t j = 0; j < 95u; j++) {
            if (m0 & b1_ascii[j]) {
                raw_hits++;
                weighted_cost += wi * wt[j];
            }
        }
    }
    *out_ascii_hits = raw_hits;
    return weighted_cost;
}

static void rjit_extract_teddy8(RJitTeddyInfo8 *ti, const uint8_t *entry, uint32_t bc_len,
                                bool is_unicode, int has_byte_shuffle)
{
    memset(ti, 0, sizeof(*ti));
    if (!rjit_simd_teddy_enabled() || !has_byte_shuffle || bc_len == 0)
        return;

    uint8_t back_bm[256];
    rjit_anchor_build_back_targets(back_bm, entry, bc_len);

    /* 1. Optional fixed-width non-literal prefix lead-in (`D` bytes, `0 <= D <= 32`) */
    uint32_t p = 0u, fixed_off = 0u;
    int lead_budget = 32;
    while (p < bc_len && --lead_budget >= 0) {
        int op = entry[p];
        int sz = rjit_opcode_len(entry, p, bc_len);
        if (sz <= 0)
            return;
        if (rjit_anchor_is_zero_width_op(op)) {
            if (rjit_anchor_is_back_tgt(back_bm, p))
                return;
            p += (uint32_t)sz;
            continue;
        }
        uint8_t dummy_c = 0, dummy_f = 0;
        if (rjit_anchor_try_lit8(entry, p, op, is_unicode, &dummy_c, &dummy_f))
            break; /* reached literal start */
        if (op == REOP_split_goto_first || op == REOP_split_next_first ||
            op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first)
            break; /* reached top-level alternation split */

        uint32_t q_atom = 0, q_exit = 0, qmin = 0, qmax = 0;
        if (rjit_anchor_match_bounded_quant(entry, bc_len, p, back_bm, &q_atom, &q_exit, &qmin,
                                            &qmax) &&
            qmin == qmax && qmin > 0u) {
            uint32_t amin = 0, amax = 0;
            if (!rjit_anchor_atom_unit_bounds(entry, bc_len, q_atom, entry[q_atom], 0, 0,
                                              is_unicode, &amin, &amax) ||
                amin != amax)
                return;
            if (fixed_off + qmin * amin > RJIT_TEDDY_MAX_FIXED_OFF)
                return;
            fixed_off += qmin * amin;
            p = q_exit;
            continue;
        }
        if (rjit_anchor_is_back_tgt(back_bm, p))
            return;
        uint32_t next_p = p + (uint32_t)sz;
        if (next_p < bc_len) {
            int32_t nbt = rjit_branch_target(entry, next_p, entry[next_p]);
            if (nbt >= 0 && (uint32_t)nbt <= p)
                return;
        }
        uint32_t amin = 0, amax = 0;
        if (rjit_anchor_atom_unit_bounds(entry, bc_len, p, op, 0, 0, is_unicode, &amin, &amax) &&
            amin == amax) {
            if (fixed_off + amin > RJIT_TEDDY_MAX_FIXED_OFF)
                return;
            fixed_off += amin;
            p = next_p;
            continue;
        }
        return;
    }

    /* 2. Bounded strictly-forward DFS collecting all mandatory literal branch prefixes (`len >= 2`) */
    RJitTeddyDfs8 stack[48];
    uint32_t sp = 1u;
    memset(&stack[0], 0, sizeof(stack[0]));
    stack[0].pc = p;
    int dfs_budget = 384;

    while (sp > 0u) {
        RJitTeddyDfs8 cur = stack[--sp];
        for (;;) {
            if (--dfs_budget < 0 || cur.pc >= bc_len)
                return;
            int op = entry[cur.pc];
            int sz = rjit_opcode_len(entry, cur.pc, bc_len);
            if (sz <= 0)
                return;

            if (rjit_anchor_is_zero_width_op(op)) {
                cur.pc += (uint32_t)sz;
                continue;
            }
            if (op == REOP_lookahead || op == REOP_negative_lookahead || op == REOP_goto) {
                int32_t tgt = rjit_branch_target(entry, cur.pc, op);
                if (tgt <= (int32_t)cur.pc || (uint32_t)tgt >= bc_len) {
                    if (cur.len >= 2u && rjit_teddy_add_pat8(ti, &cur))
                        break;
                    return;
                }
                cur.pc = (uint32_t)tgt;
                continue;
            }
            if (op == REOP_split_goto_first || op == REOP_split_next_first ||
                op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first) {
                int32_t tgt = rjit_branch_target(entry, cur.pc, op);
                if (tgt <= (int32_t)cur.pc || (uint32_t)tgt >= bc_len) {
                    if (cur.len >= 2u && rjit_teddy_add_pat8(ti, &cur))
                        break;
                    return;
                }
                /* If branching budget is nearly full and we ALREADY have >= 2 mandatory literal chars,
                 * commit the current prefix instead of combinatorial suffix expansion! */
                if (sp + 1u >= 48u ||
                    (ti->num_pats + sp + 2u > RJIT_TEDDY_MAX_PATS && cur.len >= 2u)) {
                    if (cur.len >= 2u && rjit_teddy_add_pat8(ti, &cur))
                        break;
                    return;
                }
                RJitTeddyDfs8 alt = cur;
                alt.pc = (uint32_t)tgt;
                stack[sp++] = alt;
                cur.pc += 5u;
                continue;
            }

            uint8_t lch = 0, lf20 = 0;
            if (rjit_anchor_try_lit8(entry, cur.pc, op, is_unicode, &lch, &lf20)) {
                uint32_t next_p = cur.pc + (uint32_t)sz;
                int trailing_back_split = 0;
                if (next_p < bc_len) {
                    int nop = entry[next_p];
                    if (nop == REOP_split_goto_first || nop == REOP_split_next_first ||
                        nop == REOP_split_guard_goto_first || nop == REOP_split_guard_next_first) {
                        int32_t nbt = rjit_branch_target(entry, next_p, nop);
                        if (nbt >= 0 && (uint32_t)nbt <= cur.pc)
                            trailing_back_split = 1;
                    }
                }
                if (cur.len < RJIT_TEDDY_MAX_PAT_LEN) {
                    cur.ch[cur.len] = lch;
                    cur.fold20[cur.len] = lf20;
                    cur.len++;
                }
                if (trailing_back_split || cur.len >= RJIT_TEDDY_MAX_PAT_LEN) {
                    if (cur.len >= 2u && rjit_teddy_add_pat8(ti, &cur))
                        break;
                    return;
                }
                cur.pc = next_p;
                continue;
            }

            /* Non-literal / REOP_match / loop: path stops here; valid iff >= 2 literals accumulated */
            if (cur.len >= 2u && rjit_teddy_add_pat8(ti, &cur))
                break;
            return;
        }
    }

    if (ti->num_pats < 2u || ti->num_pats > RJIT_TEDDY_MAX_PATS)
        return;

    uint32_t min_l = UINT32_MAX, max_l = 0u;
    for (uint32_t m = 0; m < ti->num_pats; m++) {
        if (ti->pats[m].len < min_l)
            min_l = ti->pats[m].len;
        if (ti->pats[m].len > max_l)
            max_l = ti->pats[m].len;
    }
    if (min_l < 2u)
        return;

    ti->fixed_off = fixed_off;
    ti->min_len = min_l;
    ti->max_len = max_l;

    /* 3. Search all `0 <= p0 < p1 < min(min_len, 8)` pairs for minimum weighted collision volume */
    uint32_t search_lim = (min_l < 8u) ? min_l : 8u;
    uint32_t best_cost = UINT32_MAX, best_hits = UINT32_MAX;
    uint32_t best_p0 = 0u, best_p1 = 1u, best_nb = 0u;
    uint8_t best_bkt[RJIT_TEDDY_MAX_PATS];
    memset(best_bkt, 0, sizeof(best_bkt));

    for (uint32_t p0 = 0u; p0 < search_lim; p0++) {
        for (uint32_t p1 = p0 + 1u; p1 < search_lim; p1++) {
            uint8_t cand_bkt[RJIT_TEDDY_MAX_PATS];
            uint32_t nb = 0u, hits = 0u;
            uint32_t cost = rjit_teddy8_assign_and_cost(ti, p0, p1, cand_bkt, &nb, &hits);
            if (cost < best_cost) {
                best_cost = cost;
                best_hits = hits;
                best_p0 = p0;
                best_p1 = p1;
                best_nb = nb;
                memcpy(best_bkt, cand_bkt, ti->num_pats);
            }
        }
    }

    /* Require joint printable-ASCII collision rate <= 16% (out of 95*95 = 9,025 pairs) */
    if (best_hits > 1450u || best_nb == 0u)
        return;

    ti->pos0 = best_p0;
    ti->pos1 = best_p1;
    ti->num_buckets = best_nb;
    for (uint32_t m = 0; m < ti->num_pats; m++)
        ti->pats[m].bucket = best_bkt[m];
    rjit_teddy8_build_luts_for_pair(ti, best_bkt, best_p0, best_p1, ti->lut0, ti->lut1);
    ti->ok = 1;
}

/* ============================================================================
 * Whole-Body Zero-Backtrack Linear Regex Static Verifier & Register Allocator
 * (`rjit_analyze_zero_bt8` & `rjit_analyze_zero_bt16`):
 *   Proves at compile time that `entry[0 .. bc_len)` never pushes a `SPLIT` or
 *   `LOOKAHEAD` frame onto the backtrack stack across literals, character sets,
 *   zero-width assertions, fixed-count loops `{m}`, mutually-exclusive / tail
 *   greedy quantifiers (`X+`, `X*`, `X{m,n}`), auto-possessive optional single
 *   atoms `X?` (`{0, 1}`), disjoint terminator-guided lazy quantifiers, and
 *   prefix-free pure-literal reconverging alternation diamonds `(?:A|B|C)`.
 * ============================================================================ */

static int rjit_match_auto_poss_opt8(const uint8_t *entry, uint32_t bc_len, uint32_t pos, int op,
                                     int32_t tgt, uint32_t fall, bool is_unicode,
                                     uint32_t *out_atom_pc, uint32_t *out_exit_pc)
{
    if (!rjit_zero_bt_enabled())
        return 0;
    if ((op != REOP_split_next_first && op != REOP_split_guard_next_first) || tgt < 0 ||
        (uint32_t)tgt <= fall || (uint32_t)tgt >= bc_len)
        return 0;
    int lsz = rjit_opcode_len(entry, fall, bc_len);
    if (lsz <= 0 || fall + (uint32_t)lsz != (uint32_t)tgt ||
        !rjit_is_single_quant_atom_op(entry[fall]))
        return 0;
    if (rjit_has_external_target_in_span2(entry, bc_len, pos, UINT32_MAX, fall, (uint32_t)tgt))
        return 0;
    if (!rjit_is_tail_match(entry, bc_len, (uint32_t)tgt)) {
        uint64_t abm[4];
        if (entry[fall] == REOP_any) {
            abm[0] = abm[1] = abm[2] = abm[3] = UINT64_MAX;
        } else {
            rjit_build_bitmap8(abm, entry, fall, entry[fall], is_unicode);
        }
        if (!rjit_is_auto_possessive8(entry, bc_len, abm, is_unicode, (uint32_t)tgt))
            return 0;
    }
    *out_atom_pc = fall;
    *out_exit_pc = (uint32_t)tgt;
    return 1;
}

typedef struct RJitDiamondDfs8 {
    uint32_t pc;
    RJitLitArm8 arm;
} RJitDiamondDfs8;

static int rjit_match_lit_diamond8(RJitLitDiamond8 *di, const uint8_t *entry, uint32_t bc_len,
                                   uint32_t pos, int op, bool is_unicode)
{
    memset(di, 0, sizeof(*di));
    if (!rjit_zero_bt_enabled())
        return 0;
    if (op != REOP_split_next_first && op != REOP_split_guard_next_first)
        return 0;

    RJitDiamondDfs8 stk[32];
    uint32_t sp = 1u;
    memset(&stk[0], 0, sizeof(stk[0]));
    stk[0].pc = pos;
    uint32_t join_pc = 0u;
    int have_join = 0;
    int budget = 256;

    while (sp > 0u) {
        RJitDiamondDfs8 cur = stk[--sp];
        for (;;) {
            if (--budget < 0 || cur.pc >= bc_len)
                return 0;
            if (have_join && cur.pc == join_pc) {
                if (cur.arm.len == 0 || di->num_arms >= RJIT_DIAMOND_MAX_ARMS)
                    return 0;
                di->arms[di->num_arms++] = cur.arm;
                break;
            }
            if (have_join && cur.pc > join_pc)
                return 0;

            int cop = entry[cur.pc];
            int csz = rjit_opcode_len(entry, cur.pc, bc_len);
            if (csz <= 0)
                return 0;

            if (cop == REOP_split_next_first || cop == REOP_split_guard_next_first) {
                int32_t tgt = rjit_branch_target(entry, cur.pc, cop);
                uint32_t fall = cur.pc + (uint32_t)csz;
                if (tgt <= (int32_t)fall || (uint32_t)tgt >= bc_len || sp + 2u > 32u)
                    return 0;
                if (have_join && (uint32_t)tgt > join_pc)
                    return 0;
                stk[sp] = cur;
                stk[sp].pc = (uint32_t)tgt;
                sp++;
                cur.pc = fall;
                continue;
            }

            if (cop == REOP_goto) {
                uint32_t gpc = cur.pc;
                int g_hops = 0;
                while (gpc < bc_len && entry[gpc] == REOP_goto) {
                    if (++g_hops > 24)
                        return 0;
                    int32_t gt = rjit_branch_target(entry, gpc, REOP_goto);
                    if (gt <= (int32_t)gpc || (uint32_t)gt >= bc_len)
                        return 0;
                    gpc = (uint32_t)gt;
                    if (have_join && gpc == join_pc)
                        break;
                }
                if (cur.arm.len == 0)
                    return 0;
                if (!have_join) {
                    join_pc = gpc;
                    have_join = 1;
                } else if (gpc != join_pc) {
                    return 0;
                }
                if (di->num_arms >= RJIT_DIAMOND_MAX_ARMS)
                    return 0;
                di->arms[di->num_arms++] = cur.arm;
                break;
            }

            if (cur.arm.len >= RJIT_DIAMOND_MAX_LEN)
                return 0;
            uint8_t lch = 0, lf = 0;
            if (!rjit_anchor_try_lit8(entry, cur.pc, cop, is_unicode, &lch, &lf))
                return 0;
            cur.arm.ch[cur.arm.len] = lch;
            cur.arm.fold20[cur.arm.len] = lf;
            cur.arm.len++;
            cur.pc += (uint32_t)csz;
        }
    }

    if (!have_join || di->num_arms < 2u || join_pc <= pos || join_pc >= bc_len)
        return 0;

    for (uint32_t q = 0; q < bc_len;) {
        int qop = entry[q];
        int qsz = rjit_opcode_len(entry, q, bc_len);
        if (qsz <= 0)
            return 0;
        int32_t bt = rjit_branch_target(entry, q, qop);
        if (q < pos || q >= join_pc) {
            if (bt >= 0 && (uint32_t)bt > pos && (uint32_t)bt < join_pc)
                return 0;
        } else {
            if (bt >= 0 && ((uint32_t)bt <= q || (uint32_t)bt > join_pc))
                return 0;
        }
        q += (uint32_t)qsz;
    }

    for (uint32_t i = 0; i < di->num_arms; i++) {
        for (uint32_t j = i + 1u; j < di->num_arms; j++) {
            uint32_t ml = (di->arms[i].len < di->arms[j].len) ? di->arms[i].len : di->arms[j].len;
            int separated = 0;
            for (uint32_t t_idx = 0; t_idx < ml; t_idx++) {
                uint8_t a0 = di->arms[i].ch[t_idx];
                uint8_t a1 = di->arms[i].fold20[t_idx] ? (uint8_t)(a0 ^ 0x20u) : a0;
                uint8_t b0 = di->arms[j].ch[t_idx];
                uint8_t b1 = di->arms[j].fold20[t_idx] ? (uint8_t)(b0 ^ 0x20u) : b0;
                if (a0 != b0 && a0 != b1 && a1 != b0 && a1 != b1) {
                    separated = 1;
                    break;
                }
            }
            if (!separated)
                return 0;
        }
    }

    di->join_pc = join_pc;
    di->ok = 1;
    return 1;
}

static int rjit_test_search_fast_gate(void)
{
    static uint8_t cached = 0;
    uint8_t m = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(m == 0)) {
        const char *env = getenv("QJS_RJIT_DISABLE_TEST_SEARCH_FAST");
        m = (env && env[0] == '1') ? 2u : 1u;
        __atomic_store_n(&cached, m, __ATOMIC_RELAXED);
    }
    return m == 1u;
}

static int rjit_match_stateless_lookahead8(const uint8_t *entry, uint32_t bc_len, uint32_t pos,
                                           int op, bool is_unicode, int has_byte_shuffle,
                                           uint32_t *out_next_pc)
{
    if (!rjit_zero_bt_enabled() || !rjit_test_search_fast_gate())
        return 0;
    if (op != REOP_lookahead && op != REOP_negative_lookahead)
        return 0;
    int32_t tgt = rjit_branch_target(entry, pos, op);
    if (tgt <= (int32_t)(pos + 5u) || (uint32_t)tgt >= bc_len)
        return 0;
    uint32_t end_pc = (uint32_t)tgt - 1u;
    int term_op = (op == REOP_lookahead) ? REOP_lookahead_match : REOP_negative_lookahead_match;

    /* Ensure no external branch jumps into (pos, tgt) and internal branches stay inside [pos+5, end_pc] */
    for (uint32_t q = 0; q < bc_len;) {
        int qop = entry[q];
        int qsz = rjit_opcode_len(entry, q, bc_len);
        if (qsz <= 0)
            return 0;
        if (q < pos || q >= (uint32_t)tgt) {
            int32_t bt = rjit_branch_target(entry, q, qop);
            if (bt >= 0 && (uint32_t)bt > pos && (uint32_t)bt < (uint32_t)tgt)
                return 0;
        } else if (q > pos && q < end_pc) {
            int32_t bt = rjit_branch_target(entry, q, qop);
            if (bt >= 0 && ((uint32_t)bt < pos + 5u || (uint32_t)bt > end_pc))
                return 0;
        }
        q += (uint32_t)qsz;
    }

    uint32_t p = pos + 5u;
    while (p < end_pc) {
        int bop = entry[p];
        int bsz = rjit_opcode_len(entry, p, bc_len);
        if (bsz <= 0 || p + (uint32_t)bsz > end_pc)
            return 0;
        if (bop == REOP_literal_hint || bop == REOP_char || bop == REOP_char_i ||
            bop == REOP_char32 || bop == REOP_char32_i || bop == REOP_dot || bop == REOP_any ||
            bop == REOP_space || bop == REOP_not_space || bop == REOP_range ||
            bop == REOP_range_i || bop == REOP_range32 || bop == REOP_range32_i ||
            bop == REOP_prev || bop == REOP_line_start || bop == REOP_line_start_m ||
            bop == REOP_line_end || bop == REOP_line_end_m || bop == REOP_word_boundary ||
            bop == REOP_word_boundary_i || bop == REOP_not_word_boundary ||
            bop == REOP_not_word_boundary_i) {
            p += (uint32_t)bsz;
            continue;
        }
        if (bop == REOP_set_i32) {
            uint32_t q_atom = 0, q_exit = 0, q_min = 0, q_max = 0;
            if (rjit_match_bounded_set_bc(entry, bc_len, p, &q_atom, &q_exit, &q_min, &q_max) &&
                q_exit <= end_pc) {
                RJitQuantInfo8 qi;
                rjit_analyze_quant8(&qi, entry, q_atom, entry[q_atom], is_unicode,
                                    has_byte_shuffle);
                if (qi.mode != RJIT_Q8_NONE && q_max > 0u && q_min < q_max) {
                    if (!rjit_bounded_simd_quant_enabled() ||
                        !rjit_is_auto_possessive8(entry, bc_len, qi.bm, is_unicode, q_exit))
                        return 0;
                }
                p = q_exit;
                continue;
            }
            if (rjit_match_lazy_set_bc(entry, bc_len, p, &q_atom, &q_exit, &q_min, &q_max) &&
                q_exit <= end_pc) {
                RJitLazyQuantInfo8 li;
                if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, q_atom, entry[q_atom], is_unicode,
                                              q_exit, has_byte_shuffle) ||
                    !li.disjoint_xt)
                    return 0;
                p = q_exit;
                continue;
            }
            return 0;
        }
        if (bop == REOP_split_goto_first || bop == REOP_split_next_first ||
            bop == REOP_split_guard_goto_first || bop == REOP_split_guard_next_first) {
            int32_t btgt = rjit_branch_target(entry, p, bop);
            uint32_t bfall = p + (uint32_t)bsz;
            uint32_t q_atom = 0, q_exit = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, p, bop, btgt, bfall, &q_atom, &q_exit,
                                           &q_min, &q_max) &&
                q_exit <= end_pc) {
                RJitQuantInfo8 qi;
                rjit_analyze_quant8(&qi, entry, q_atom, entry[q_atom], is_unicode,
                                    has_byte_shuffle);
                if (qi.mode != RJIT_Q8_NONE && q_max > 0u && q_min < q_max) {
                    if (!rjit_bounded_simd_quant_enabled() ||
                        !rjit_is_auto_possessive8(entry, bc_len, qi.bm, is_unicode, q_exit))
                        return 0;
                }
                p = q_exit;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, p, bop, btgt, bfall, &q_atom, &q_exit,
                                         &q_min, &q_max) &&
                q_exit <= end_pc) {
                RJitLazyQuantInfo8 li;
                if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, q_atom, entry[q_atom], is_unicode,
                                              q_exit, has_byte_shuffle) ||
                    !li.disjoint_xt)
                    return 0;
                p = q_exit;
                continue;
            }
            if (rjit_match_auto_poss_opt8(entry, bc_len, p, bop, btgt, bfall, is_unicode, &q_atom,
                                          &q_exit) &&
                q_exit <= end_pc) {
                p = q_exit;
                continue;
            }
            RJitLitDiamond8 di;
            if (rjit_match_lit_diamond8(&di, entry, bc_len, p, bop, is_unicode) &&
                di.join_pc <= end_pc) {
                p = di.join_pc;
                continue;
            }
            return 0;
        }
        return 0;
    }
    if (p != end_pc || entry[end_pc] != term_op)
        return 0;
    *out_next_pc = (uint32_t)tgt;
    return 1;
}

static int rjit_analyze_zero_bt8(RJitZeroBtInfo *zbt, const uint8_t *entry, uint32_t bc_len,
                                 int cap_count, bool is_unicode, const uint8_t *is_target,
                                 int has_byte_shuffle)
{
    memset(zbt, 0, sizeof(*zbt));
    for (uint32_t i = 0; i < RJIT_ZERO_BT_MAX_SLOTS; i++) {
        zbt->slot_reg[i] = -1;
        zbt->slot_sp_off[i] = -1;
    }
    if (!rjit_zero_bt_enabled() || bc_len == 0 || cap_count < 0 ||
        cap_count > (int)RJIT_ZERO_BT_MAX_CAPS)
        return 0;
    if (entry[bc_len - 1u] != REOP_match)
        return 0;
    zbt->rdi_free = 1u;
    zbt->rsi_free = 1u;

    uint16_t write_cnt[RJIT_ZERO_BT_MAX_SLOTS];
    memset(write_cnt, 0, sizeof(write_cnt));
    uint32_t never_mandatory_mask = 0u;
    uint32_t max_fwd_target = 0u;
    int still_at_entry = !is_target[0];
    uint32_t entry_cand_mask = 0u;
    int in_save_run = 0;
    uint32_t save_run_mask = 0u;
    uint32_t tail_cand_mask = 0u;

    for (uint32_t pos = 0; pos < bc_len;) {
        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);
        if (sz <= 0)
            return 0;

        if (pos > 0u && is_target[pos])
            still_at_entry = 0;

        if (op == REOP_save_start || op == REOP_save_end) {
            uint32_t idx = 2u * entry[pos + 1] + (uint32_t)(op - REOP_save_start);
            if (idx >= RJIT_ZERO_BT_MAX_SLOTS)
                return 0;
            uint32_t bit = (1u << idx);
            if (write_cnt[idx] < 0xFFFFu)
                write_cnt[idx]++;
            zbt->written_mask |= bit;
            if (pos >= max_fwd_target && !(never_mandatory_mask & bit))
                zbt->mandatory_mask |= bit;
            if (still_at_entry)
                entry_cand_mask |= bit;
            if (!in_save_run) {
                in_save_run = 1;
                save_run_mask = bit;
            } else if (is_target[pos]) {
                save_run_mask = bit;
            } else {
                save_run_mask |= bit;
            }
            pos += (uint32_t)sz;
            continue;
        }

        if (op == REOP_literal_hint) {
            in_save_run = 0;
            save_run_mask = 0u;
            pos += (uint32_t)sz;
            continue;
        }

        still_at_entry = 0;

        if (op == REOP_match) {
            if (pos + 1u != bc_len)
                return 0;
            if (in_save_run && !is_target[pos])
                tail_cand_mask = save_run_mask;
            pos += 1u;
            continue;
        }

        in_save_run = 0;
        save_run_mask = 0u;

        if (op == REOP_save_reset) {
            uint32_t v1 = entry[pos + 1], v2 = entry[pos + 2];
            if (2u * v2 + 1u >= RJIT_ZERO_BT_MAX_SLOTS)
                return 0;
            for (uint32_t v = v1; v <= v2; v++) {
                for (uint32_t k = 0; k < 2u; k++) {
                    uint32_t idx = 2u * v + k;
                    uint32_t bit = (1u << idx);
                    if (write_cnt[idx] < 0xFFFFu)
                        write_cnt[idx]++;
                    zbt->written_mask |= bit;
                    zbt->mandatory_mask &= ~bit;
                    never_mandatory_mask |= bit;
                }
            }
            pos += (uint32_t)sz;
            continue;
        }

        if (op == REOP_char || op == REOP_char_i || op == REOP_char32 || op == REOP_char32_i ||
            op == REOP_dot || op == REOP_any || op == REOP_space || op == REOP_not_space ||
            op == REOP_range || op == REOP_range_i || op == REOP_range32 || op == REOP_range32_i ||
            op == REOP_prev || op == REOP_line_start || op == REOP_line_start_m ||
            op == REOP_line_end || op == REOP_line_end_m || op == REOP_word_boundary ||
            op == REOP_word_boundary_i || op == REOP_not_word_boundary ||
            op == REOP_not_word_boundary_i || op == REOP_search_lookahead ||
            op == REOP_set_char_pos || op == REOP_check_advance) {
            if (op == REOP_search_lookahead) {
                zbt->rdi_free = 0u;
                zbt->rsi_free = 0u;
            }
            pos += (uint32_t)sz;
            continue;
        }

        if (op == REOP_goto) {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            if (tgt < 0 || (uint32_t)tgt >= bc_len)
                return 0;
            if (tgt <= (int32_t)pos) {
                zbt->rdi_free = 0u;
                zbt->rsi_free = 0u;
            }
            if ((uint32_t)tgt > max_fwd_target)
                max_fwd_target = (uint32_t)tgt;
            pos += (uint32_t)sz;
            continue;
        }

        if (op == REOP_loop) {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            if (tgt < 0 || (uint32_t)tgt >= bc_len)
                return 0;
            zbt->rdi_free = 0u;
            zbt->rsi_free = 0u;
            if ((uint32_t)tgt > max_fwd_target)
                max_fwd_target = (uint32_t)tgt;
            pos += (uint32_t)sz;
            continue;
        }

        if (op == REOP_set_i32) {
            uint32_t q_atom = 0, q_exit = 0, q_min = 0, q_max = 0;
            if (rjit_match_bounded_set_bc(entry, bc_len, pos, &q_atom, &q_exit, &q_min, &q_max)) {
                int is_tail = rjit_simd_quant_enabled()
                                  ? rjit_is_tail_match(entry, bc_len, q_exit)
                                  : (q_exit + 3u <= bc_len && entry[q_exit] == REOP_save_end &&
                                     entry[q_exit + 2u] == REOP_match);
                RJitQuantInfo8 qi;
                rjit_analyze_quant8(&qi, entry, q_atom, entry[q_atom], is_unicode,
                                    has_byte_shuffle);
                if (qi.mode != RJIT_Q8_NONE && q_max > 0u && !is_tail && q_min < q_max) {
                    if (!rjit_bounded_simd_quant_enabled() ||
                        !rjit_is_auto_possessive8(entry, bc_len, qi.bm, is_unicode, q_exit))
                        return 0;
                }
                pos = q_exit;
                continue;
            }
            if (rjit_match_lazy_set_bc(entry, bc_len, pos, &q_atom, &q_exit, &q_min, &q_max)) {
                RJitLazyQuantInfo8 li;
                if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, q_atom, entry[q_atom], is_unicode,
                                              q_exit, has_byte_shuffle) ||
                    !li.disjoint_xt)
                    return 0;
                pos = q_exit;
                continue;
            }
            /* Raw REOP_set_i32 for fixed-count compound loop `(?:...){m}` terminating at REOP_loop */
            pos += (uint32_t)sz;
            continue;
        }

        if (op == REOP_split_goto_first || op == REOP_split_next_first ||
            op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first) {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            uint32_t q_atom = 0, q_exit = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom, &q_exit,
                                           &q_min, &q_max)) {
                int is_tail = rjit_simd_quant_enabled()
                                  ? rjit_is_tail_match(entry, bc_len, q_exit)
                                  : (q_exit + 3u <= bc_len && entry[q_exit] == REOP_save_end &&
                                     entry[q_exit + 2u] == REOP_match);
                RJitQuantInfo8 qi;
                rjit_analyze_quant8(&qi, entry, q_atom, entry[q_atom], is_unicode,
                                    has_byte_shuffle);
                if (qi.mode != RJIT_Q8_NONE && q_max > 0u && !is_tail && q_min < q_max) {
                    if (!rjit_bounded_simd_quant_enabled() ||
                        !rjit_is_auto_possessive8(entry, bc_len, qi.bm, is_unicode, q_exit))
                        return 0;
                }
                pos = q_exit;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom, &q_exit,
                                         &q_min, &q_max)) {
                RJitLazyQuantInfo8 li;
                if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, q_atom, entry[q_atom], is_unicode,
                                              q_exit, has_byte_shuffle) ||
                    !li.disjoint_xt)
                    return 0;
                pos = q_exit;
                continue;
            }
            if (rjit_match_auto_poss_opt8(entry, bc_len, pos, op, tgt, fall, is_unicode, &q_atom,
                                          &q_exit)) {
                pos = q_exit;
                continue;
            }
            RJitLitDiamond8 di;
            if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                pos = di.join_pc;
                continue;
            }
            return 0;
        }

        if (op == REOP_lookahead || op == REOP_negative_lookahead) {
            uint32_t la_next = 0;
            if (rjit_match_stateless_lookahead8(entry, bc_len, pos, op, is_unicode,
                                                has_byte_shuffle, &la_next)) {
                zbt->has_lookahead = 1u;
                if (la_next > max_fwd_target)
                    max_fwd_target = la_next;
                pos = la_next;
                continue;
            }
        }

        /* Any other opcode (stateful lookahead, back_reference, loop_split_*) requires backtrack stack */
        return 0;
    }

    uint32_t single_write_mask = 0u;
    for (uint32_t i = 0; i < RJIT_ZERO_BT_MAX_SLOTS; i++) {
        if (write_cnt[i] == 1u)
            single_write_mask |= (1u << i);
    }
    /* Note: Pass 0 marks `fall` of any split as `is_target`; check ONLY real branch targets for entry/tail fusion! */
    uint32_t real_tgt_0 = 0u, real_tgt_match = 0u;
    for (uint32_t q = 0; q < bc_len;) {
        int qop = entry[q];
        int qsz = rjit_opcode_len(entry, q, bc_len);
        if (qsz <= 0)
            break;
        int32_t bt = rjit_branch_target(entry, q, qop);
        if (bt == 0)
            real_tgt_0 = 1u;
        if (bt == (int32_t)(bc_len - 1u))
            real_tgt_match = 1u;
        q += (uint32_t)qsz;
    }
    if (real_tgt_0)
        entry_cand_mask = 0u;
    if (real_tgt_match)
        tail_cand_mask = 0u;

    zbt->fuse_entry_mask = entry_cand_mask & single_write_mask & zbt->mandatory_mask;
    zbt->fuse_tail_mask =
        tail_cand_mask & single_write_mask & zbt->mandatory_mask & ~zbt->fuse_entry_mask;
    zbt->opt_mask = zbt->written_mask & ~zbt->mandatory_mask;
    zbt->ok = 1;
    return 1;
}

static inline uint8_t rjit_compute_zbt_flags(const RJitZeroBtInfo *zbt, int cap_count)
{
    if (!zbt->ok)
        return 0u;
    uint8_t fl = 1u;
    if (cap_count >= 1 && cap_count <= (int)RJIT_ZERO_BT_MAX_CAPS) {
        uint64_t full = (2 * cap_count == 32) ? 0xFFFFFFFFULL : ((1ULL << (2 * cap_count)) - 1ULL);
        if ((zbt->mandatory_mask & (uint32_t)full) == (uint32_t)full)
            fl |= 2u;
    }
    if (zbt->has_lookahead) {
        rjit_tls_ptr()->zbt_la_compile_cnt++;
        fl |= 4u;
    }
    return fl;
}

#if defined(__x86_64__)
static inline int rjit_cpu_has_byte_shuffle(void)
{
#if defined(__SSSE3__)
    return 1;
#elif (defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)) && !defined(__ANDROID__)
    static int cached = -1;
#if defined(__GNUC__) || defined(__clang__)
    int v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
#else
    int v = *(volatile int *)&cached;
#endif
    if (v < 0) {
        v = tjit_arch_has_ssse3() ? 1 : 0;
#if defined(__GNUC__) || defined(__clang__)
        __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
#else
        *(volatile int *)&cached = v;
#endif
    }
    return v;
#else
    return 0;
#endif
}

/* Emit test of byte in EAX (0..255) against 256-bit bitmap; jump to fail_lbl on miss.
 * Does NOT clobber R13/R14/R15/RBP/RBX/R12. Clobbers RAX, RDX. */
static int rjit_emit_test_bitmap8(RJitCompiler *rc, const uint64_t bm[4], int32_t fail_lbl)
{
    TJitBuf *c = &rc->code;
    /* Analyze cardinality / single-range / 2-char case */
    int cnt = 0, first = -1, last = -1, second = -1, contiguous = 1;
    for (int i = 0; i < 256; i++) {
        if (bm[i >> 6] & (1ULL << (i & 63))) {
            if (first < 0)
                first = i;
            else if (cnt == 1)
                second = i;
            if (last >= 0 && i != last + 1)
                contiguous = 0;
            last = i;
            cnt++;
        }
    }
    if (cnt == 0) {
        x_jmp(c, fail_lbl);
        return 1;
    }
    if (cnt == 256) {
        return 1;
    }
    if (cnt == 1) {
        x_cmp32_ri(c, X_RAX, first);
        x_jcc(c, X_CC_NE, fail_lbl);
        return 1;
    }
    if (contiguous) {
        if (first != 0)
            x_sub32_ri(c, X_RAX, first);
        x_cmp32_ri(c, X_RAX, last - first);
        x_jcc(c, X_CC_A, fail_lbl);
        return 1;
    }
    if (cnt == 2 && (first ^ second) == 0x20) {
        x_or32_ri(c, X_RAX, 0x20);
        x_cmp32_ri(c, X_RAX, first | 0x20);
        x_jcc(c, X_CC_NE, fail_lbl);
        return 1;
    }
    if (cnt == 2) {
        int32_t ok_lbl = tb_new_label(c);
        x_cmp32_ri(c, X_RAX, first);
        x_jcc(c, X_CC_E, ok_lbl);
        x_cmp32_ri(c, X_RAX, second);
        x_jcc(c, X_CC_NE, fail_lbl);
        tb_bind(c, ok_lbl);
        return 1;
    }
    /* General 256-bit bitmap: 3 instructions (lea + bt + jnc)! */
    int32_t bm_lbl = rjit_intern_bitmap(rc, bm);
    if (bm_lbl < 0)
        return 0;
    x_lea_rip_label(c, X_RDX, bm_lbl);
    x_bt32_mr(c, X_RDX, X_RAX);
    x_jcc(c, X_CC_AE, fail_lbl); /* JAE == JNC (CF == 0 -> bit not set) */
    return 1;
}

/* Emit stack space check for `need_elems` StackElems (need_elems * 8 bytes).
 * Calls grow_stack_lbl with RSI = need_elems if sp + need*8 > stack_end. */
static void rjit_emit_check_stack(RJitCompiler *rc, uint32_t need_elems)
{
    TJitBuf *c = &rc->code;
    int32_t ok_lbl = tb_new_label(c);
    x_lea(c, X_RAX, X_R15, (int32_t)(need_elems * 8));
    x_cmp64_rm(c, X_RAX, X_RSP, 8); /* [rsp + 8] = stack_end */
    x_jcc(c, X_CC_BE, ok_lbl);
    x_mov_ri32(c, X_RSI, (int32_t)need_elems);
    x_lea_rip_label(c, X_RCX, ok_lbl);
    x_jmp(c, rc->grow_stack_lbl);
    tb_bind(c, ok_lbl);
}

/* Emit SAVE_CAPTURE(idx, val_reg): pushes (idx, old capture[idx]) and writes capture[idx] = val_reg */
static void rjit_emit_save_capture(RJitCompiler *rc, uint32_t idx, int val_reg, int is_null)
{
    TJitBuf *c = &rc->code;
    if (!is_null && val_reg == X_RAX) {
        x_mov_rr(c, X_R8, val_reg);
        val_reg = X_R8;
    }
    rjit_emit_check_stack(rc, 2);
    x_mov_ri64(c, X_RAX, (uint64_t)idx);
    x_mov_mr(c, X_R15, 0, X_RAX);
    x_mov_rm(c, X_RDX, X_R12, (int32_t)(idx * 8));
    x_mov_mr(c, X_R15, 8, X_RDX);
    x_add64_ri(c, X_R15, 16);
    if (is_null) {
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_RAX);
    } else {
        x_mov_mr(c, X_R12, (int32_t)(idx * 8), val_reg);
    }
}

/* Emit SAVE_CAPTURE_CHECK(idx, val_in_R8): calls shared subroutine save_cap_check_lbl */
static void rjit_emit_save_capture_check(RJitCompiler *rc, uint32_t idx, int val_reg)
{
    TJitBuf *c = &rc->code;
    int32_t ret_here = tb_new_label(c);
    if (val_reg != X_R8)
        x_mov_rr(c, X_R8, val_reg);
    x_mov_ri32(c, X_R9, (int32_t)idx);
    x_lea_rip_label(c, X_RCX, ret_here);
    x_jmp(c, rc->save_cap_check_lbl);
    tb_bind(c, ret_here);
}

/* Emit push of SPLIT frame with retry native label `retry_lbl` at current cptr (R13) */
static void rjit_emit_push_split(RJitCompiler *rc, int32_t retry_lbl)
{
    TJitBuf *c = &rc->code;
    rjit_emit_check_stack(rc, 3);
    x_lea_rip_label(c, X_RAX, retry_lbl);
    x_mov_mr(c, X_R15, 0, X_RAX);
    x_mov_mr(c, X_R15, 8, X_R13);
    x_mov_rr(c, X_RAX, X_RBP);
    x_mov_rm(c, X_RDX, X_RSP, 0);
    x_sub64_rr(c, X_RAX, X_RDX); /* bp byte offset from stack_buf */
    x_mov_mr(c, X_R15, 16, X_RAX);
    x_add64_ri(c, X_R15, 24);
    x_mov_rr(c, X_RBP, X_R15);
}

static void rjit_emit_ranges_step8(TJitBuf *c, const RJitQuantInfo8 *qi, int32_t stop_lbl)
{
    x_movdqu_rm(c, 10, X_R13, 0);
    for (int k = 0; k < qi->range_cnt; k++) {
        int dst = (qi->range_cnt == 1) ? 10 : ((k == 0) ? 11 : 12);
        if (dst != 10)
            x_movdqa_rr(c, dst, 10);
        if (qi->fold20[k])
            x_por(c, dst, 8);
        if (qi->lo[k] == qi->hi[k]) {
            x_pcmpeqb(c, dst, k * 2);
        } else {
            x_psubb(c, dst, k * 2);
            x_psubusb(c, dst, k * 2 + 1);
            x_pcmpeqb(c, dst, 9);
        }
        if (k > 0)
            x_por(c, 11, 12);
    }
    x_pmovmskb(c, X_RAX, (qi->range_cnt == 1) ? 10 : 11);
    if (qi->polarity == 1) {
        x_cmp32_ri(c, X_RAX, 0xFFFF);
        x_jcc(c, X_CC_NE, stop_lbl);
    } else {
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, stop_lbl);
    }
}

static void rjit_emit_nibble_step8(TJitBuf *c, const RJitQuantInfo8 *qi, int32_t stop_lbl)
{
    x_movdqu_rm(c, 4, X_R13, 0);
    x_movdqa_rr(c, 5, 4);
    x_psrlw_ri(c, 5, 4);
    x_pand(c, 4, 2);
    x_pand(c, 5, 2);
    x_movdqa_rr(c, 6, 0);
    x_pshufb(c, 6, 4);
    x_movdqa_rr(c, 4, 1);
    x_pshufb(c, 4, 5);
    x_pand(c, 6, 4);
    x_pcmpeqb(c, 6, 3);
    x_pmovmskb(c, X_RAX, 6);
    if (qi->polarity == 1) {
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, stop_lbl);
    } else {
        x_cmp32_ri(c, X_RAX, 0xFFFF);
        x_jcc(c, X_CC_NE, stop_lbl);
    }
}

static int rjit_emit_greedy_quant8(RJitCompiler *rc, const uint8_t *entry, uint32_t bc_len,
                                   uint32_t atom_pos, int lop, bool is_unicode, uint32_t quant_min,
                                   uint32_t quant_max, uint32_t exit_pc)
{
    TJitBuf *c = &rc->code;
    if (rc->pc_labels[exit_pc] < 0)
        rc->pc_labels[exit_pc] = tb_new_label(c);

    int is_tail;
    if (rjit_simd_quant_enabled())
        is_tail = rjit_is_tail_match(entry, bc_len, exit_pc);
    else
        is_tail = (exit_pc + 3u <= bc_len && entry[exit_pc] == REOP_save_end &&
                   entry[exit_pc + 2u] == REOP_match);

    RJitQuantInfo8 qi;
    rjit_analyze_quant8(&qi, entry, atom_pos, lop, is_unicode, rjit_cpu_has_byte_shuffle());

    if (qi.mode == RJIT_Q8_NONE) {
        if (quant_min > 0u)
            x_jmp(c, rc->no_match_lbl);
        return 1;
    }
    if (quant_max == 0u)
        return 1;

    const int has_upper = (quant_max < (uint32_t)INT32_MAX);
    const uint64_t min_bytes = (uint64_t)quant_min;
    const uint64_t max_bytes = (uint64_t)quant_max;
    const int auto_poss = (!is_tail && quant_min < quant_max && rjit_bounded_simd_quant_enabled())
                              ? rjit_is_auto_possessive8(entry, bc_len, qi.bm, is_unicode, exit_pc)
                              : 0;
    const int need_bt = (!is_tail && !auto_poss && quant_min < quant_max);
    const int need_min_check = (quant_min > 0u && qi.mode != RJIT_Q8_ALL);
    const int end_reg = has_upper ? X_R11 : X_R14;

    if (quant_min > 0u || has_upper) {
        x_mov_rr(c, X_RAX, X_R14);
        x_sub64_rr(c, X_RAX, X_R13);
        if (quant_min > 0u) {
            if (min_bytes <= 0x7FFFFFFFULL) {
                x_cmp64_ri(c, X_RAX, (int32_t)min_bytes);
            } else {
                x_mov_ri64(c, X_RDX, min_bytes);
                x_cmp64_rr(c, X_RAX, X_RDX);
            }
            x_jcc(c, X_CC_B, rc->no_match_lbl);
        }
    }

    if (need_bt || need_min_check) {
        if (quant_min == 0u) {
            x_mov_mr(c, X_RSP, 56, X_R13);
        } else {
            if (min_bytes <= 0x7FFFFFFFULL) {
                x_lea(c, X_RDX, X_R13, (int32_t)min_bytes);
            } else {
                x_mov_ri64(c, X_RDX, min_bytes);
                x_add64_rr(c, X_RDX, X_R13);
            }
            x_mov_mr(c, X_RSP, 56, X_RDX);
        }
    }

    if (has_upper) {
        if (quant_min == quant_max) {
            if (max_bytes <= 0x7FFFFFFFULL) {
                x_lea(c, X_R11, X_R13, (int32_t)max_bytes);
            } else {
                x_mov_ri64(c, X_R11, max_bytes);
                x_add64_rr(c, X_R11, X_R13);
            }
        } else {
            int32_t clamp_ok = tb_new_label(c);
            if (max_bytes <= 0x7FFFFFFFULL) {
                x_cmp64_ri(c, X_RAX, (int32_t)max_bytes);
                x_jcc(c, X_CC_BE, clamp_ok);
                x_mov_ri64(c, X_RAX, max_bytes);
            } else {
                x_mov_ri64(c, X_RDX, max_bytes);
                x_cmp64_rr(c, X_RAX, X_RDX);
                x_jcc(c, X_CC_BE, clamp_ok);
                x_mov_rr(c, X_RAX, X_RDX);
            }
            tb_bind(c, clamp_ok);
            x_mov_rr(c, X_R11, X_R13);
            x_add64_rr(c, X_R11, X_RAX);
        }
    }

    int32_t q_done = tb_new_label(c);
    const int use_simd = (!has_upper || quant_max > 4u);

    if (qi.mode == RJIT_Q8_ALL) {
        x_mov_rr(c, X_R13, end_reg);
    } else if (qi.mode == RJIT_Q8_RANGES && use_simd) {
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && qi.vec_exact) ? tb_new_label(c) : -1;
        int need_fold = 0, need_zero = 0;
        for (int k = 0; k < qi.range_cnt; k++) {
            if (qi.fold20[k])
                need_fold = 1;
            if (qi.lo[k] < qi.hi[k])
                need_zero = 1;
        }
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        for (int k = 0; k < qi.range_cnt; k++) {
            uint32_t lo4 = (uint32_t)qi.lo[k] * 0x01010101u;
            x_mov_ri32(c, X_RAX, (int32_t)lo4);
            x_movd_xr(c, k * 2, X_RAX);
            x_pshufd(c, k * 2, k * 2, 0);
            if (qi.lo[k] < qi.hi[k]) {
                uint32_t sp4 = (uint32_t)(uint8_t)(qi.hi[k] - qi.lo[k]) * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)sp4);
                x_movd_xr(c, k * 2 + 1, X_RAX);
                x_pshufd(c, k * 2 + 1, k * 2 + 1, 0);
            }
        }
        if (need_fold) {
            x_mov_ri32(c, X_RAX, 0x20202020);
            x_movd_xr(c, 8, X_RAX);
            x_pshufd(c, 8, 8, 0);
        }
        if (need_zero)
            x_pxor(c, 9, 9);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_ranges_step8(c, &qi, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, q_done);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_ranges_step8(c, &qi, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, q_done);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (qi.polarity == 1)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!qi.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, q_done);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else if (qi.mode == RJIT_Q8_NIBBLE && use_simd) {
        uint64_t nbm[4];
        memcpy(nbm, qi.nibble_lut, 32);
        int32_t lut_lbl = rjit_intern_bitmap(rc, nbm);
        if (lut_lbl < 0)
            return 0;
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && qi.vec_exact) ? tb_new_label(c) : -1;

        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        x_lea_rip_label(c, X_R10, lut_lbl);
        x_movdqu_rm(c, 0, X_R10, 0);
        x_movdqu_rm(c, 1, X_R10, 16);
        x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
        x_movd_xr(c, 2, X_RAX);
        x_pshufd(c, 2, 2, 0);
        x_pxor(c, 3, 3);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_nibble_step8(c, &qi, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, q_done);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_nibble_step8(c, &qi, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, q_done);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (qi.polarity == 0)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!qi.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, q_done);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else {
        int32_t q_loop = tb_new_label(c);
        tb_bind(c, q_loop);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, q_done);
        if (lop != REOP_any) {
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, qi.bm, q_done))
                return 0;
        }
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_loop);
    }

    tb_bind(c, q_done);
    if (need_min_check) {
        x_mov_rm(c, X_R8, X_RSP, 56);
        x_cmp64_rr(c, X_R13, X_R8);
        x_jcc(c, X_CC_B, rc->no_match_lbl);
    }
    if (need_bt) {
        int32_t q_bt = tb_new_label(c), q_last = tb_new_label(c), q_multi = tb_new_label(c);
        if (!need_min_check)
            x_mov_rm(c, X_R8, X_RSP, 56);
        x_cmp64_rr(c, X_R13, X_R8);
        x_jcc(c, X_CC_BE, rc->pc_labels[exit_pc]);
        x_lea(c, X_RAX, X_R8, 1);
        x_cmp64_rr(c, X_R13, X_RAX);
        x_jcc(c, X_CC_A, q_multi);

        rjit_emit_check_stack(rc, 3);
        x_mov_rm(c, X_R8, X_RSP, 56);
        x_lea_rip_label(c, X_RAX, rc->pc_labels[exit_pc]);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_mov_mr(c, X_R15, 8, X_R8);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, q_multi);
        rjit_emit_check_stack(rc, 6);
        x_mov_rm(c, X_R8, X_RSP, 56);
        x_lea_rip_label(c, X_RAX, rc->no_match_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_mov_mr(c, X_R15, 8, X_R8);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);

        x_lea_rip_label(c, X_RAX, q_bt);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, -1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, q_bt);
        x_cmp64_rm(c, X_R13, X_R15, -16);
        x_jcc(c, X_CC_BE, q_last);
        x_lea_rip_label(c, X_RAX, q_bt);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, -1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, q_last);
        x_sub64_ri(c, X_R15, 24);
        x_mov_rm(c, X_RAX, X_R15, 16);
        x_mov_rm(c, X_RBP, X_RSP, 0);
        x_add64_rr(c, X_RBP, X_RAX);
        x_jmp(c, rc->pc_labels[exit_pc]);
    }
    return 1;
}

static int rjit_emit_lazy_quant8(RJitCompiler *rc, const uint8_t *entry, uint32_t bc_len,
                                 uint32_t atom_pos, int lop, bool is_unicode, uint32_t quant_min,
                                 uint32_t quant_max, uint32_t exit_pc, int *out_handled)
{
    TJitBuf *c = &rc->code;
    *out_handled = 0;

    RJitLazyQuantInfo8 li;
    if (!rjit_analyze_lazy_quant8(&li, entry, bc_len, atom_pos, lop, is_unicode, exit_pc,
                                  rjit_cpu_has_byte_shuffle()))
        return 1;

    *out_handled = 1;
    if (rc->pc_labels[exit_pc] < 0)
        rc->pc_labels[exit_pc] = tb_new_label(c);

    if (quant_min > 0u) {
        if (!rjit_emit_greedy_quant8(rc, entry, bc_len, atom_pos, lop, is_unicode, quant_min,
                                     quant_min, exit_pc))
            return 0;
    }

    const int has_upper = (quant_max < (uint32_t)INT32_MAX);
    const uint32_t rem_max = has_upper ? (quant_max - quant_min) : (uint32_t)INT32_MAX;
    if (has_upper && rem_max == 0u) {
        x_jmp(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    const uint64_t max_bytes = (uint64_t)rem_max;
    const int can_bt = !li.disjoint_xt;
    const int end_reg = has_upper ? X_R11 : X_R14;

    if (has_upper) {
        x_mov_rr(c, X_RAX, X_R14);
        x_sub64_rr(c, X_RAX, X_R13);
        int32_t clamp_ok = tb_new_label(c);
        if (max_bytes <= 0x7FFFFFFFULL) {
            x_cmp64_ri(c, X_RAX, (int32_t)max_bytes);
            x_jcc(c, X_CC_BE, clamp_ok);
            x_mov_ri64(c, X_RAX, max_bytes);
        } else {
            x_mov_ri64(c, X_RDX, max_bytes);
            x_cmp64_rr(c, X_RAX, X_RDX);
            x_jcc(c, X_CC_BE, clamp_ok);
            x_mov_rr(c, X_RAX, X_RDX);
        }
        tb_bind(c, clamp_ok);
        x_mov_rr(c, X_R11, X_R13);
        x_add64_rr(c, X_R11, X_RAX);
        if (can_bt) {
            x_mov_mr(c, X_RSP, 32, X_R11); /* [rsp + 32] = max_cptr */
            x_xor32_rr(c, X_RAX, X_RAX);
            x_mov_mr(c, X_RSP, 56, X_RAX); /* [rsp + 56] = has_sentinel (0) */
        }
    }

    int32_t lazy_scan_lbl = tb_new_label(c);
    int32_t lazy_stop = tb_new_label(c);
    int32_t lazy_bt_lbl = (can_bt && has_upper) ? tb_new_label(c) : lazy_scan_lbl;
    const int use_simd = (!has_upper || rem_max > 4u);

    tb_bind(c, lazy_scan_lbl);
    if (li.cont.mode == RJIT_Q8_RANGES && use_simd) {
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && li.cont.vec_exact) ? tb_new_label(c) : -1;
        int need_fold = 0, need_zero = 0;
        for (int k = 0; k < li.cont.range_cnt; k++) {
            if (li.cont.fold20[k])
                need_fold = 1;
            if (li.cont.lo[k] < li.cont.hi[k])
                need_zero = 1;
        }
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        for (int k = 0; k < li.cont.range_cnt; k++) {
            uint32_t lo4 = (uint32_t)li.cont.lo[k] * 0x01010101u;
            x_mov_ri32(c, X_RAX, (int32_t)lo4);
            x_movd_xr(c, k * 2, X_RAX);
            x_pshufd(c, k * 2, k * 2, 0);
            if (li.cont.lo[k] < li.cont.hi[k]) {
                uint32_t sp4 = (uint32_t)(uint8_t)(li.cont.hi[k] - li.cont.lo[k]) * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)sp4);
                x_movd_xr(c, k * 2 + 1, X_RAX);
                x_pshufd(c, k * 2 + 1, k * 2 + 1, 0);
            }
        }
        if (need_fold) {
            x_mov_ri32(c, X_RAX, 0x20202020);
            x_movd_xr(c, 8, X_RAX);
            x_pshufd(c, 8, 8, 0);
        }
        if (need_zero)
            x_pxor(c, 9, 9);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_ranges_step8(c, &li.cont, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, lazy_stop);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_ranges_step8(c, &li.cont, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, lazy_stop);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (li.cont.polarity == 1)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!li.cont.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, lazy_stop);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else if (li.cont.mode == RJIT_Q8_NIBBLE && use_simd) {
        uint64_t nbm[4];
        memcpy(nbm, li.cont.nibble_lut, 32);
        int32_t lut_lbl = rjit_intern_bitmap(rc, nbm);
        if (lut_lbl < 0)
            return 0;
        int32_t vec_loop = tb_new_label(c), q_tail = tb_new_label(c), vec_stop = tb_new_label(c);
        int32_t vec_clamped = (has_upper && li.cont.vec_exact) ? tb_new_label(c) : -1;

        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);

        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, q_tail);
        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 4);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, q_tail);
        }

        x_lea_rip_label(c, X_R10, lut_lbl);
        x_movdqu_rm(c, 0, X_R10, 0);
        x_movdqu_rm(c, 1, X_R10, 16);
        x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
        x_movd_xr(c, 2, X_RAX);
        x_pshufd(c, 2, 2, 0);
        x_pxor(c, 3, 3);

        if (has_upper) {
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, (vec_clamped >= 0) ? vec_clamped : q_tail);
        }

        tb_bind(c, vec_loop);
        rjit_emit_nibble_step8(c, &li.cont, vec_stop);
        x_add64_ri(c, X_R13, 16);
        x_lea(c, X_RAX, X_R13, 16);
        x_cmp64_rr(c, X_RAX, end_reg);
        x_jcc(c, X_CC_BE, vec_loop);

        if (vec_clamped >= 0) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, lazy_stop);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, q_tail);
            tb_bind(c, vec_clamped);
            rjit_emit_nibble_step8(c, &li.cont, vec_stop);
            x_mov_rr(c, X_R13, X_R11);
            x_jmp(c, lazy_stop);
        }

        tb_bind(c, q_tail);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_tail);

        tb_bind(c, vec_stop);
        if (li.cont.polarity == 0)
            x_xor32_ri(c, X_RAX, 0xFFFF);
        x_bsf32_rr(c, X_RAX, X_RAX);
        x_add64_rr(c, X_R13, X_RAX);
        if (!li.cont.vec_exact) {
            x_jmp(c, q_tail);
        } else if (has_upper) {
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_BE, lazy_stop);
            x_mov_rr(c, X_R13, X_R11);
        }
    } else {
        int32_t q_loop = tb_new_label(c);
        tb_bind(c, q_loop);
        x_cmp64_rr(c, X_R13, end_reg);
        x_jcc(c, X_CC_AE, lazy_stop);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, li.cont.bm, lazy_stop))
            return 0;
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, q_loop);
    }

    tb_bind(c, lazy_stop);
    x_cmp64_rr(c, X_R13, X_R14);
    x_jcc(c, X_CC_AE, rc->no_match_lbl);
    x_movzx8_rm(c, X_RAX, X_R13, 0);
    if (!rjit_emit_test_bitmap8(rc, li.term_bm, rc->no_match_lbl))
        return 0;

    if (!can_bt) {
        x_jmp(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    if (!has_upper) {
        if (!li.term_subset_x) {
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, li.atom_bm, rc->pc_labels[exit_pc]))
                return 0;
        }
        rjit_emit_check_stack(rc, 3);
        x_lea_rip_label(c, X_RAX, lazy_bt_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, 1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);
        return 1;
    }

    {
        int32_t no_push_lbl = tb_new_label(c), have_sent_lbl = tb_new_label(c);
        x_cmp64_rr(c, X_R13, X_R11);
        x_jcc(c, X_CC_AE, no_push_lbl);
        if (!li.term_subset_x) {
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, li.atom_bm, no_push_lbl))
                return 0;
        }
        x_mov_rm(c, X_RAX, X_RSP, 56);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, have_sent_lbl);

        rjit_emit_check_stack(rc, 6);
        x_mov_rm(c, X_R8, X_RSP, 32); /* reload max_cptr across possible grow_stack */
        x_lea_rip_label(c, X_RAX, rc->no_match_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_mov_mr(c, X_R15, 8, X_R8);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);

        x_lea_rip_label(c, X_RAX, lazy_bt_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, 1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, have_sent_lbl);
        rjit_emit_check_stack(rc, 3);
        x_lea_rip_label(c, X_RAX, lazy_bt_lbl);
        x_mov_mr(c, X_R15, 0, X_RAX);
        x_lea(c, X_RAX, X_R13, 1);
        x_mov_mr(c, X_R15, 8, X_RAX);
        x_mov_rr(c, X_RAX, X_RBP);
        x_mov_rm(c, X_RDX, X_RSP, 0);
        x_sub64_rr(c, X_RAX, X_RDX);
        x_mov_mr(c, X_R15, 16, X_RAX);
        x_add64_ri(c, X_R15, 24);
        x_mov_rr(c, X_RBP, X_R15);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, no_push_lbl);
        x_mov_rm(c, X_RAX, X_RSP, 56);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, rc->pc_labels[exit_pc]);
        x_sub64_ri(c, X_R15, 24);
        x_mov_rm(c, X_RAX, X_R15, 16);
        x_mov_rm(c, X_RBP, X_RSP, 0);
        x_add64_rr(c, X_RBP, X_RAX);
        x_jmp(c, rc->pc_labels[exit_pc]);

        tb_bind(c, lazy_bt_lbl);
        x_mov_ri64(c, X_RAX, 1);
        x_mov_mr(c, X_RSP, 56, X_RAX);
        x_mov_rm(c, X_R11, X_R15, -16);
        x_mov_mr(c, X_RSP, 32, X_R11);
        x_jmp(c, lazy_scan_lbl);
    }
    return 1;
}

/* Emit packed 32/16/8-bit unrolled verification of anchor bytes `ai->ch[start_i .. end_i)` at `[base_reg + start_i]`.
 * Clobbers only RAX; preserves RCX, R8, R9, R10, R11, R13, R14. */
static void rjit_emit_verify_anchor_span8(TJitBuf *c, const RJitAnchorInfo8 *ai, int base_reg,
                                          uint32_t start_i, uint32_t end_i, int32_t mismatch_lbl)
{
    uint32_t i = start_i;
    while (i + 4u <= end_i) {
        uint32_t tgt32 = (uint32_t)ai->ch[i] | ((uint32_t)ai->ch[i + 1u] << 8) |
                         ((uint32_t)ai->ch[i + 2u] << 16) | ((uint32_t)ai->ch[i + 3u] << 24);
        uint32_t msk32 = (ai->fold20[i] ? 0x20u : 0u) | (ai->fold20[i + 1u] ? 0x2000u : 0u) |
                         (ai->fold20[i + 2u] ? 0x200000u : 0u) |
                         (ai->fold20[i + 3u] ? 0x20000000u : 0u);
        if (msk32 == 0u) {
            x_cmp32_mi(c, base_reg, (int32_t)i, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        } else {
            x_mov32_rm(c, X_RAX, base_reg, (int32_t)i);
            x_or32_ri(c, X_RAX, (int32_t)msk32);
            x_cmp32_ri(c, X_RAX, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        }
        i += 4u;
    }
    if (i + 2u <= end_i) {
        uint32_t tgt16 = (uint32_t)ai->ch[i] | ((uint32_t)ai->ch[i + 1u] << 8);
        uint32_t msk16 = (ai->fold20[i] ? 0x20u : 0u) | (ai->fold20[i + 1u] ? 0x2000u : 0u);
        x_movzx16_rm(c, X_RAX, base_reg, (int32_t)i);
        if (msk16 != 0u)
            x_or32_ri(c, X_RAX, (int32_t)msk16);
        x_cmp32_ri(c, X_RAX, (int32_t)tgt16);
        x_jcc(c, X_CC_NE, mismatch_lbl);
        i += 2u;
    }
    if (i < end_i) {
        x_movzx8_rm(c, X_RAX, base_reg, (int32_t)i);
        if (ai->fold20[i])
            x_or32_ri(c, X_RAX, 0x20);
        x_cmp32_ri(c, X_RAX, (int32_t)ai->ch[i]);
        x_jcc(c, X_CC_NE, mismatch_lbl);
    }
}

static int rjit_emit_first_last_anchor8(RJitCompiler *rc, const RJitAnchorInfo8 *ai,
                                        const RJitStartInfo8 *si, int has_filter,
                                        int32_t search_scan_lbl)
{
    TJitBuf *c = &rc->code;
    const uint32_t L = ai->len;
    const uint32_t span = L - 1u;
    const uint32_t min_b = ai->min_off;
    const uint32_t max_b = ai->max_off;
    const int need_fold = (ai->fold20[0] != 0 || ai->fold20[span] != 0);

    int32_t vec64_loop = tb_new_label(c);
    int32_t vec_loop = tb_new_label(c), vec_hit = tb_new_label(c), vec_next_bit = tb_new_label(c);
    int32_t scalar_tail = tb_new_label(c), scalar_next = tb_new_label(c);
    int32_t anchor_matched = tb_new_label(c), anchor_done = tb_new_label(c);

    if (si->mandatory && si->cnt == 0) {
        x_jmp(c, rc->ret_0_lbl);
        return 1;
    }

    /* Require at least (min_b + L) bytes remaining in [R13, R14) */
    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R13);
    x_cmp64_ri(c, X_RAX, (int32_t)(min_b + L));
    x_jcc(c, X_CC_B, rc->ret_0_lbl);

    /* R10 = q = R13 + min_b; R11 = scalar_limit = R14 - L */
    if (min_b > 0u)
        x_lea(c, X_R10, X_R13, (int32_t)min_b);
    else
        x_mov_rr(c, X_R10, X_R13);
    x_lea(c, X_R11, X_R14, -(int32_t)L);

    /* Check if at least (span + 16) bytes remain from R10 for dual 16B vector loads */
    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R10);
    x_cmp64_ri(c, X_RAX, (int32_t)(span + 16u));
    x_jcc(c, X_CC_B, scalar_tail);

    x_lea(c, X_R9, X_R14, -(int32_t)(span + 16u)); /* R9 = vec_limit */
    x_mov_ri32(c, X_RAX, (int32_t)((uint32_t)ai->ch[0] * 0x01010101u));
    x_movd_xr(c, 0, X_RAX);
    x_pshufd(c, 0, 0, 0); /* XMM0 = dup16(first) */
    x_mov_ri32(c, X_RAX, (int32_t)((uint32_t)ai->ch[span] * 0x01010101u));
    x_movd_xr(c, 1, X_RAX);
    x_pshufd(c, 1, 1, 0); /* XMM1 = dup16(last) */
    if (need_fold) {
        x_mov_ri32(c, X_RAX, 0x20202020);
        x_movd_xr(c, 2, X_RAX);
        x_pshufd(c, 2, 2, 0); /* XMM2 = dup16(0x20) */
    }

    /* 64B/iter (4x16B) First+Last Dual-Vector Unrolled Fast Scan (XMM0..XMM5 volatile only) */
    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R10);
    x_cmp64_ri(c, X_RAX, (int32_t)(span + 64u));
    x_jcc(c, X_CC_B, vec_loop);
    x_lea(c, X_RDX, X_R14, -(int32_t)(span + 64u)); /* RDX = vec64_limit */

    tb_bind(c, vec64_loop);
    for (int lane = 0; lane < 4; lane++) {
        int32_t off = lane * 16;
        x_movdqu_rm(c, 3, X_R10, off);
        x_movdqu_rm(c, 4, X_R10, off + (int32_t)span);
        if (ai->fold20[0])
            x_por(c, 3, 2);
        if (ai->fold20[span])
            x_por(c, 4, 2);
        x_pcmpeqb(c, 3, 0);
        x_pcmpeqb(c, 4, 1);
        x_pand(c, 3, 4);
        if (lane == 0)
            x_movdqa_rr(c, 5, 3);
        else
            x_por(c, 5, 3);
    }
    x_pmovmskb(c, X_RCX, 5);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NE, vec_loop);
    x_add64_ri(c, X_R10, 64);
    x_cmp64_rr(c, X_R10, X_RDX);
    x_jcc(c, X_CC_BE, vec64_loop);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_A, scalar_tail);

    /* 16B/cycle First+Last Dual-Vector Lane Bitmask AND Loop */
    tb_bind(c, vec_loop);
    x_movdqu_rm(c, 3, X_R10, 0);
    x_movdqu_rm(c, 4, X_R10, (int32_t)span);
    if (ai->fold20[0])
        x_por(c, 3, 2);
    if (ai->fold20[span])
        x_por(c, 4, 2);
    x_pcmpeqb(c, 3, 0);
    x_pcmpeqb(c, 4, 1);
    x_pand(c, 3, 4);
    x_pmovmskb(c, X_RCX, 3);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);
    x_jmp(c, scalar_tail);

    /* Multi-hit in-chunk bit-clear loop with inline packed 32/16/8-bit middle verification */
    tb_bind(c, vec_hit);
    x_bsf32_rr(c, X_RAX, X_RCX);
    x_mov_rr(c, X_R8, X_R10);
    x_add64_rr(c, X_R8, X_RAX); /* R8 = cand_q */
    if (L > 2u)
        rjit_emit_verify_anchor_span8(c, ai, X_R8, 1u, span, vec_next_bit);
    x_jmp(c, anchor_matched);

    tb_bind(c, vec_next_bit);
    x_lea(c, X_RDX, X_RCX, -1);
    x_and32_rr(c, X_RCX, X_RDX);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);

    /* Scalar tail for remaining < 16 positions up to R11 = cbuf_end - L */
    tb_bind(c, scalar_tail);
    x_cmp64_rr(c, X_R10, X_R11);
    x_jcc(c, X_CC_A, rc->ret_0_lbl);
    rjit_emit_verify_anchor_span8(c, ai, X_R10, 0u, L, scalar_next);
    x_mov_rr(c, X_R8, X_R10);
    x_jmp(c, anchor_matched);

    tb_bind(c, scalar_next);
    x_add64_ri(c, X_R10, 1);
    x_jmp(c, scalar_tail);

    /* Full L-byte anchor verified at R8 = q_hit! */
    tb_bind(c, anchor_matched);
    if (min_b == max_b) {
        if (min_b > 0u)
            x_lea(c, X_R13, X_R8, -(int32_t)min_b);
        else
            x_mov_rr(c, X_R13, X_R8);
        if (has_filter || (min_b > 0u && si->mandatory && si->cnt < 256)) {
            int32_t bm_miss = tb_new_label(c);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
                return 0;
            x_jmp(c, anchor_done);
            tb_bind(c, bm_miss);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
        }
    } else {
        int32_t keep_cptr = tb_new_label(c);
        x_mov_rr(c, X_RAX, X_R8);
        x_sub64_rr(c, X_RAX, X_R13);
        x_cmp64_ri(c, X_RAX, (int32_t)max_b);
        x_jcc(c, X_CC_BE, keep_cptr);
        x_lea(c, X_R13, X_R8, -(int32_t)max_b);
        tb_bind(c, keep_cptr);
        if (has_filter || (si->mandatory && si->cnt < 256)) {
            int32_t chk_bm = tb_new_label(c), bm_miss = tb_new_label(c);
            if (min_b > 0u)
                x_lea(c, X_R9, X_R8, -(int32_t)min_b);
            else
                x_mov_rr(c, X_R9, X_R8); /* R9 = latest valid cptr for q_hit */
            tb_bind(c, chk_bm);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
                return 0;
            x_jmp(c, anchor_done);
            tb_bind(c, bm_miss);
            x_add64_ri(c, X_R13, 1);
            x_cmp64_rr(c, X_R13, X_R9);
            x_jcc(c, X_CC_BE, chk_bm);
            x_jmp(c, search_scan_lbl);
        }
    }
    tb_bind(c, anchor_done);
    return 1;
}

static void rjit_emit_verify_teddy_pat8(TJitBuf *c, const RJitTeddyPat8 *pat, int base_reg,
                                        int32_t mismatch_lbl)
{
    uint32_t i = 0u, end_i = pat->len;
    while (i + 4u <= end_i) {
        uint32_t tgt32 = (uint32_t)pat->ch[i] | ((uint32_t)pat->ch[i + 1u] << 8) |
                         ((uint32_t)pat->ch[i + 2u] << 16) | ((uint32_t)pat->ch[i + 3u] << 24);
        uint32_t msk32 = (pat->fold20[i] ? 0x20u : 0u) | (pat->fold20[i + 1u] ? 0x2000u : 0u) |
                         (pat->fold20[i + 2u] ? 0x200000u : 0u) |
                         (pat->fold20[i + 3u] ? 0x20000000u : 0u);
        if (msk32 == 0u) {
            x_cmp32_mi(c, base_reg, (int32_t)i, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        } else {
            x_mov32_rm(c, X_RAX, base_reg, (int32_t)i);
            x_or32_ri(c, X_RAX, (int32_t)msk32);
            x_cmp32_ri(c, X_RAX, (int32_t)tgt32);
            x_jcc(c, X_CC_NE, mismatch_lbl);
        }
        i += 4u;
    }
    if (i + 2u <= end_i) {
        uint32_t tgt16 = (uint32_t)pat->ch[i] | ((uint32_t)pat->ch[i + 1u] << 8);
        uint32_t msk16 = (pat->fold20[i] ? 0x20u : 0u) | (pat->fold20[i + 1u] ? 0x2000u : 0u);
        x_movzx16_rm(c, X_RAX, base_reg, (int32_t)i);
        if (msk16 != 0u)
            x_or32_ri(c, X_RAX, (int32_t)msk16);
        x_cmp32_ri(c, X_RAX, (int32_t)tgt16);
        x_jcc(c, X_CC_NE, mismatch_lbl);
        i += 2u;
    }
    if (i < end_i) {
        x_movzx8_rm(c, X_RAX, base_reg, (int32_t)i);
        if (pat->fold20[i])
            x_or32_ri(c, X_RAX, 0x20);
        x_cmp32_ri(c, X_RAX, (int32_t)pat->ch[i]);
        x_jcc(c, X_CC_NE, mismatch_lbl);
    }
}

static int rjit_emit_teddy8(RJitCompiler *rc, const RJitTeddyInfo8 *ti, const RJitStartInfo8 *si,
                            int has_filter, int32_t search_scan_lbl)
{
    TJitBuf *c = &rc->code;
    uint64_t lbm0[4], lbm1[4];
    memcpy(lbm0, ti->lut0, 32);
    memcpy(lbm1, ti->lut1, 32);
    int32_t lut0_lbl = rjit_intern_bitmap(rc, lbm0);
    int32_t lut1_lbl = rjit_intern_bitmap(rc, lbm1);
    if (lut0_lbl < 0 || lut1_lbl < 0)
        return 0;

    if (si->mandatory && si->cnt == 0) {
        x_jmp(c, rc->ret_0_lbl);
        return 1;
    }

    const uint32_t D = ti->fixed_off;
    const uint32_t min_l = ti->min_len;
    const uint32_t vec_span = ti->max_len - 1u;
    int32_t vec_loop = tb_new_label(c), vec_hit = tb_new_label(c);
    int32_t scalar_tail = tb_new_label(c), scalar_loop = tb_new_label(c),
            scalar_next = tb_new_label(c);
    int32_t verify_cand = tb_new_label(c), cand_mismatch = tb_new_label(c);
    int32_t teddy_matched = tb_new_label(c), teddy_done = tb_new_label(c);

    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R13);
    x_cmp64_ri(c, X_RAX, (int32_t)(D + min_l));
    x_jcc(c, X_CC_B, rc->ret_0_lbl);

    if (D > 0u)
        x_lea(c, X_R10, X_R13, (int32_t)D);
    else
        x_mov_rr(c, X_R10, X_R13);
    x_lea(c, X_R11, X_R14, -(int32_t)min_l); /* R11 = scalar_limit */
    x_lea_rip_label(c, X_RDI, lut0_lbl);
    x_lea_rip_label(c, X_RSI, lut1_lbl);

    x_mov_rr(c, X_RAX, X_R14);
    x_sub64_rr(c, X_RAX, X_R10);
    x_cmp64_ri(c, X_RAX, (int32_t)(vec_span + 16u));
    x_jcc(c, X_CC_B, scalar_tail);

    x_lea(c, X_R9, X_R14, -(int32_t)(vec_span + 16u)); /* R9 = vec_limit */
    x_movdqu_rm(c, 0, X_RDI, 0);                       /* XMM0 = lut0_lo */
    x_movdqu_rm(c, 1, X_RDI, 16);                      /* XMM1 = lut0_hi */
    x_movdqu_rm(c, 2, X_RSI, 0);                       /* XMM2 = lut1_lo */
    x_movdqu_rm(c, 3, X_RSI, 16);                      /* XMM3 = lut1_hi */
    x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
    x_movd_xr(c, 4, X_RAX);
    x_pshufd(c, 4, 4, 0); /* XMM4 = 16x 0x0F */
    x_pxor(c, 5, 5);      /* XMM5 = 0 */

    /* 16B/cycle SSSE3 Teddy 8-Bucket Dual-Position Nibble Fingerprint Vector Loop */
    tb_bind(c, vec_loop);
    x_movdqu_rm(c, 6, X_R10, (int32_t)ti->pos0);
    x_movdqa_rr(c, 7, 6);
    x_psrlw_ri(c, 7, 4);
    x_pand(c, 6, 4);
    x_pand(c, 7, 4);
    x_movdqa_rr(c, 8, 0);
    x_pshufb(c, 8, 6);
    x_movdqa_rr(c, 6, 1);
    x_pshufb(c, 6, 7);
    x_pand(c, 8, 6); /* XMM8 = B0 */

    x_movdqu_rm(c, 6, X_R10, (int32_t)ti->pos1);
    x_movdqa_rr(c, 7, 6);
    x_psrlw_ri(c, 7, 4);
    x_pand(c, 6, 4);
    x_pand(c, 7, 4);
    x_movdqa_rr(c, 9, 2);
    x_pshufb(c, 9, 6);
    x_movdqa_rr(c, 6, 3);
    x_pshufb(c, 6, 7);
    x_pand(c, 9, 6); /* XMM9 = B1 */

    x_pand(c, 8, 9); /* M = B0 & B1 */
    x_pcmpeqb(c, 8, 5);
    x_pmovmskb(c, X_RCX, 8);
    x_xor32_ri(c, X_RCX, 0xFFFF);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);
    x_jmp(c, scalar_tail);

    tb_bind(c, vec_hit);
    x_bsf32_rr(c, X_RAX, X_RCX);
    x_mov_rr(c, X_R8, X_R10);
    x_add64_rr(c, X_R8, X_RAX); /* R8 = cand_q, ECX != 0 */
    x_jmp(c, verify_cand);

    tb_bind(c, scalar_tail);
    x_xor32_rr(c, X_RCX, X_RCX); /* ECX == 0 sentinel for scalar_tail */
    tb_bind(c, scalar_loop);
    x_cmp64_rr(c, X_R10, X_R11);
    x_jcc(c, X_CC_A, rc->ret_0_lbl);
    x_mov_rr(c, X_R8, X_R10);

    /* Shared bucket-dispatched candidate verifier (uses only RAX & RDX as scratch!) */
    tb_bind(c, verify_cand);
    x_movzx8_rm(c, X_RAX, X_R8, (int32_t)ti->pos0);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, 15);
    x_movzx8_rm_idx(c, X_RDX, X_RDI, X_RDX, 0, 0);
    x_shr32_ri(c, X_RAX, 4);
    x_movzx8_rm_idx(c, X_RAX, X_RDI, X_RAX, 0, 16);
    x_and32_rr(c, X_RDX, X_RAX);

    x_movzx8_rm(c, X_RAX, X_R8, (int32_t)ti->pos1);
    x_and32_ri(c, X_RAX, 15);
    x_movzx8_rm_idx(c, X_RAX, X_RSI, X_RAX, 0, 0);
    x_and32_rr(c, X_RDX, X_RAX);
    x_movzx8_rm(c, X_RAX, X_R8, (int32_t)ti->pos1);
    x_shr32_ri(c, X_RAX, 4);
    x_movzx8_rm_idx(c, X_RAX, X_RSI, X_RAX, 0, 16);
    x_and32_rr(c, X_RDX, X_RAX);
    x_jcc(c, X_CC_E, cand_mismatch);

    for (uint32_t b = 0; b < ti->num_buckets; b++) {
        int has_b = 0;
        for (uint32_t m = 0; m < ti->num_pats; m++) {
            if (ti->pats[m].bucket == b) {
                has_b = 1;
                break;
            }
        }
        if (!has_b)
            continue;
        int32_t skip_b = tb_new_label(c);
        x_test32_ri(c, X_RDX, 1u << b);
        x_jcc(c, X_CC_E, skip_b);
        for (uint32_t m = 0; m < ti->num_pats; m++) {
            if (ti->pats[m].bucket != b)
                continue;
            int32_t next_m = tb_new_label(c);
            if (ti->pats[m].len > min_l) {
                x_lea(c, X_RAX, X_R8, (int32_t)ti->pats[m].len);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, next_m);
            }
            rjit_emit_verify_teddy_pat8(c, &ti->pats[m], X_R8, next_m);
            x_jmp(c, teddy_matched);
            tb_bind(c, next_m);
        }
        tb_bind(c, skip_b);
    }

    tb_bind(c, cand_mismatch);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, scalar_next);
    x_lea(c, X_RAX, X_RCX, -1);
    x_and32_rr(c, X_RCX, X_RAX);
    x_jcc(c, X_CC_NE, vec_hit);
    x_add64_ri(c, X_R10, 16);
    x_cmp64_rr(c, X_R10, X_R9);
    x_jcc(c, X_CC_BE, vec_loop);
    x_jmp(c, scalar_tail);

    tb_bind(c, scalar_next);
    x_add64_ri(c, X_R10, 1);
    x_jmp(c, scalar_loop);

    tb_bind(c, teddy_matched);
    if (D > 0u)
        x_lea(c, X_R13, X_R8, -(int32_t)D);
    else
        x_mov_rr(c, X_R13, X_R8);
    if (has_filter || (D > 0u && si->mandatory && si->cnt < 256)) {
        int32_t bm_miss = tb_new_label(c);
        x_movzx8_rm(c, X_RAX, X_R13, 0);
        if (!rjit_emit_test_bitmap8(rc, si->bm, bm_miss))
            return 0;
        x_jmp(c, teddy_done);
        tb_bind(c, bm_miss);
        x_add64_ri(c, X_R13, 1);
        x_jmp(c, search_scan_lbl);
    }
    tb_bind(c, teddy_done);
    return 1;
}

static void rjit_assign_zbt_slots_amd64(RJitZeroBtInfo *zbt, int is_search)
{
    int rdi_avail = (int)zbt->rdi_free;
    int rsi_avail = (int)zbt->rsi_free;
    int can_use_r15_for_slot = (!is_search && zbt->fuse_entry_mask == 0u);
    int rbp_free = 1;
    uint32_t stage_cnt = 0u;
    zbt->uses_extra_reg0 = 0u;
    zbt->uses_extra_reg1 = (is_search || zbt->fuse_entry_mask != 0u) ? 1u : 0u;

    for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
        uint32_t bit = (1u << idx);
        if (!(zbt->written_mask & bit))
            continue;
        if ((zbt->fuse_entry_mask | zbt->fuse_tail_mask) & bit)
            continue;
        if (rdi_avail) {
            zbt->slot_reg[idx] = (int8_t)X_RDI;
            rdi_avail = 0;
        } else if (rsi_avail) {
            zbt->slot_reg[idx] = (int8_t)X_RSI;
            rsi_avail = 0;
        } else if (rbp_free) {
            zbt->slot_reg[idx] = (int8_t)X_RBP;
            zbt->uses_extra_reg0 = 1u;
            rbp_free = 0;
        } else if (can_use_r15_for_slot) {
            zbt->slot_reg[idx] = (int8_t)X_R15;
            zbt->uses_extra_reg1 = 1u;
            can_use_r15_for_slot = 0;
        } else {
            zbt->slot_reg[idx] = -1;
            zbt->slot_sp_off[idx] = (int16_t)(72u + stage_cnt * 8u);
            stage_cnt++;
        }
    }
    zbt->stack_stage_cnt = stage_cnt;
}

static void rjit_emit_zbt_cand_init_amd64(RJitCompiler *rc, int is_search)
{
    TJitBuf *c = &rc->code;
    if (is_search || rc->zbt.fuse_entry_mask != 0u)
        x_mov_rr(c, X_R15, X_R13);
    if (rc->zbt.opt_mask != 0u) {
        int zeroed_rax = 0;
        for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
            if (!(rc->zbt.opt_mask & (1u << idx)))
                continue;
            if (rc->zbt.slot_reg[idx] >= 0) {
                x_xor32_rr(c, rc->zbt.slot_reg[idx], rc->zbt.slot_reg[idx]);
            } else {
                if (!zeroed_rax) {
                    x_xor32_rr(c, X_RAX, X_RAX);
                    zeroed_rax = 1;
                }
                x_mov_mr(c, X_RSP, rc->zbt.slot_sp_off[idx], X_RAX);
            }
        }
    }
}

static void rjit_emit_zbt_save_amd64(RJitCompiler *rc, uint32_t idx)
{
    TJitBuf *c = &rc->code;
    uint32_t bit = (1u << idx);
    if ((rc->zbt.fuse_entry_mask | rc->zbt.fuse_tail_mask) & bit)
        return;
    if (rc->zbt.slot_reg[idx] >= 0)
        x_mov_rr(c, rc->zbt.slot_reg[idx], X_R13);
    else
        x_mov_mr(c, X_RSP, rc->zbt.slot_sp_off[idx], X_R13);
}

static void rjit_emit_zbt_reset_amd64(RJitCompiler *rc, uint32_t v1, uint32_t v2)
{
    TJitBuf *c = &rc->code;
    int zeroed_rax = 0;
    for (uint32_t v = v1; v <= v2; v++) {
        for (uint32_t k = 0; k < 2u; k++) {
            uint32_t idx = 2u * v + k;
            if (!(rc->zbt.written_mask & (1u << idx)))
                continue;
            if (rc->zbt.slot_reg[idx] >= 0) {
                x_xor32_rr(c, rc->zbt.slot_reg[idx], rc->zbt.slot_reg[idx]);
            } else {
                if (!zeroed_rax) {
                    x_xor32_rr(c, X_RAX, X_RAX);
                    zeroed_rax = 1;
                }
                x_mov_mr(c, X_RSP, rc->zbt.slot_sp_off[idx], X_RAX);
            }
        }
    }
}

static void rjit_emit_zbt_commit_amd64(RJitCompiler *rc)
{
    TJitBuf *c = &rc->code;
    for (uint32_t idx = 0; idx < RJIT_ZERO_BT_MAX_SLOTS; idx++) {
        uint32_t bit = (1u << idx);
        if (!(rc->zbt.written_mask & bit))
            continue;
        if (rc->zbt.fuse_entry_mask & bit) {
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), X_R15);
        } else if (rc->zbt.fuse_tail_mask & bit) {
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), X_R13);
        } else if (rc->zbt.slot_reg[idx] >= 0) {
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), rc->zbt.slot_reg[idx]);
        } else {
            x_mov_rm(c, X_RAX, X_RSP, rc->zbt.slot_sp_off[idx]);
            x_mov_mr(c, X_R12, (int32_t)(idx * 8u), X_RAX);
        }
    }
}

static void rjit_emit_lit_diamond8_amd64(RJitCompiler *rc, const RJitLitDiamond8 *di)
{
    TJitBuf *c = &rc->code;
    if (rc->pc_labels[di->join_pc] < 0)
        rc->pc_labels[di->join_pc] = tb_new_label(c);
    for (uint32_t m = 0; m < di->num_arms; m++) {
        const RJitLitArm8 *arm = &di->arms[m];
        int32_t next_lbl = (m + 1u < di->num_arms) ? tb_new_label(c) : rc->no_match_lbl;
        x_lea(c, X_RAX, X_R13, (int32_t)arm->len);
        x_cmp64_rr(c, X_RAX, X_R14);
        x_jcc(c, X_CC_A, next_lbl);
        uint32_t k = 0;
        while (k + 4u <= arm->len) {
            uint32_t target = (uint32_t)arm->ch[k] | ((uint32_t)arm->ch[k + 1u] << 8) |
                              ((uint32_t)arm->ch[k + 2u] << 16) | ((uint32_t)arm->ch[k + 3u] << 24);
            uint32_t fmask = (arm->fold20[k] ? 0x20u : 0u) | (arm->fold20[k + 1u] ? 0x2000u : 0u) |
                             (arm->fold20[k + 2u] ? 0x200000u : 0u) |
                             (arm->fold20[k + 3u] ? 0x20000000u : 0u);
            if (fmask == 0u) {
                x_cmp32_mi(c, X_R13, (int32_t)k, (int32_t)target);
            } else {
                x_mov32_rm(c, X_RAX, X_R13, (int32_t)k);
                x_or32_ri(c, X_RAX, (int32_t)fmask);
                x_cmp32_ri(c, X_RAX, (int32_t)target);
            }
            x_jcc(c, X_CC_NE, next_lbl);
            k += 4u;
        }
        if (k + 2u <= arm->len) {
            uint32_t target16 = (uint32_t)arm->ch[k] | ((uint32_t)arm->ch[k + 1u] << 8);
            uint32_t fmask16 = (arm->fold20[k] ? 0x20u : 0u) | (arm->fold20[k + 1u] ? 0x2000u : 0u);
            x_movzx16_rm(c, X_RAX, X_R13, (int32_t)k);
            if (fmask16 != 0u)
                x_or32_ri(c, X_RAX, (int32_t)fmask16);
            x_cmp32_ri(c, X_RAX, (int32_t)target16);
            x_jcc(c, X_CC_NE, next_lbl);
            k += 2u;
        }
        if (k < arm->len) {
            x_movzx8_rm(c, X_RAX, X_R13, (int32_t)k);
            if (arm->fold20[k])
                x_or32_ri(c, X_RAX, 0x20);
            x_cmp32_ri(c, X_RAX, (int32_t)arm->ch[k]);
            x_jcc(c, X_CC_NE, next_lbl);
        }
        x_add64_ri(c, X_R13, (int32_t)arm->len);
        x_jmp(c, rc->pc_labels[di->join_pc]);
        if (m + 1u < di->num_arms)
            tb_bind(c, next_lbl);
    }
}

static RJitEntryFn rjit_compile_8bit(const uint8_t *bc_buf, const uint8_t *entry, uint32_t bc_len,
                                     int cap_count, bool is_unicode, int is_search,
                                     const uint8_t *filter, const uint8_t *lookahead,
                                     uint8_t *out_zbt_flags)
{
    if (out_zbt_flags)
        *out_zbt_flags = 0u;
    if (bc_len == 0 || bc_len > 32768)
        return NULL;

    RJitCompiler rc;
    memset(&rc, 0, sizeof(rc));
    tb_init(&rc.code);
    rc.bc_len = bc_len;
    rc.cap_count = cap_count;
    rc.pc_labels = (int32_t *)malloc(bc_len * sizeof(int32_t));
    rc.is_target = (uint8_t *)calloc(bc_len + 1, 1);
    if (!rc.pc_labels || !rc.is_target)
        goto fail;
    for (uint32_t i = 0; i < bc_len; i++)
        rc.pc_labels[i] = -1;

    /* Pass 0: validate all opcodes & pre-allocate jump target labels */
    int has_quant_op = 0;
    for (uint32_t pos = 0; pos < bc_len;) {
        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);
        if (sz <= 0)
            goto fail;
        switch (op) {
        case REOP_invalid:
        case REOP_backward_back_reference:
        case REOP_backward_back_reference_i:
            goto fail; /* delegate rare backward backref to C VM */
        case REOP_save_start:
        case REOP_save_end:
            if (entry[pos + 1] >= (uint32_t)cap_count)
                goto fail;
            break;
        case REOP_save_reset:
            if (entry[pos + 2] >= (uint32_t)cap_count || entry[pos + 1] > entry[pos + 2])
                goto fail;
            break;
        case REOP_split_goto_first:
        case REOP_split_next_first:
        case REOP_split_guard_goto_first:
        case REOP_split_guard_next_first:
        case REOP_set_i32:
            has_quant_op = 1;
            break;
        default:
            break;
        }
        int32_t tgt = rjit_branch_target(entry, pos, op);
        if (tgt >= 0) {
            if ((uint32_t)tgt >= bc_len)
                goto fail;
            if (rc.pc_labels[tgt] < 0)
                rc.pc_labels[tgt] = tb_new_label(&rc.code);
            rc.is_target[tgt] = 1;
        }
        /* split_* also push fallthrough pos + sz as retry target */
        if (op == REOP_split_goto_first || op == REOP_split_next_first ||
            op == REOP_split_guard_goto_first || op == REOP_split_guard_next_first ||
            op == REOP_loop_split_goto_first || op == REOP_loop_split_next_first ||
            op == REOP_loop_check_adv_split_goto_first ||
            op == REOP_loop_check_adv_split_next_first) {
            uint32_t fall = pos + (uint32_t)sz;
            if (fall >= bc_len)
                goto fail;
            if (rc.pc_labels[fall] < 0)
                rc.pc_labels[fall] = tb_new_label(&rc.code);
            rc.is_target[fall] = 1;
        }
        pos += (uint32_t)sz;
    }

    rc.is_zero_bt = rjit_analyze_zero_bt8(&rc.zbt, entry, bc_len, cap_count, is_unicode,
                                          rc.is_target, rjit_cpu_has_byte_shuffle());
    if (rc.is_zero_bt)
        rjit_assign_zbt_slots_amd64(&rc.zbt, is_search);
    const int uses_rbp = (!rc.is_zero_bt || rc.zbt.uses_extra_reg0);
    const int uses_r15 = (!rc.is_zero_bt || rc.zbt.uses_extra_reg1);
    RJitStartInfo8 si = {0};
    RJitAnchorInfo8 ai = {0};
    RJitTeddyInfo8 ti = {0};
    int use_teddy = 0;
    int use_anchor = 0;
    int search_mandatory = 0;
    int is_win_la = 0;
    uint32_t la_cnt_h = 0u;
    uint32_t la_step_h = 0u;
    int simd_ready = 0;
    int use_simd_over_la = 0;
    int has_lookahead = 0;
    if (is_search) {
        rjit_extract_start_info8(&si, entry, bc_len, filter, is_unicode);
        rjit_extract_anchor8(&ai, entry, bc_len, is_unicode);
        rjit_extract_teddy8(&ti, entry, bc_len, is_unicode, rjit_cpu_has_byte_shuffle());
        use_teddy = ti.ok && (!ai.ok || (ai.min_off < ai.max_off && ti.min_len >= ai.len));
        use_anchor = (ai.ok && !use_teddy) || use_teddy;
        search_mandatory = si.mandatory;
        is_win_la = (lookahead != NULL && (lookahead[1] & RE_SEARCH_LOOKAHEAD_WINDOW) != 0);
        la_cnt_h = (!is_win_la && lookahead) ? RE_SEARCH_LOOKAHEAD_COUNT(lookahead) : 0u;
        la_step_h = (!is_win_la && lookahead) ? (uint32_t)(lookahead[3] - lookahead[2] + 1u) : 0u;
        simd_ready = search_mandatory &&
                     (si.cnt == 0 || si.single_ch >= 0 || si.pair_ci_ch >= 0 ||
                      si.simd_range_cnt > 0 || (si.nibble_ok && rjit_cpu_has_byte_shuffle()));
        use_simd_over_la =
            (!use_anchor && !is_win_la && lookahead != NULL && simd_ready && la_step_h <= 4u);
        has_lookahead = (!use_anchor && lookahead != NULL && !use_simd_over_la);
    }
#if defined(_WIN32)
    const uint32_t npushes = 6u + (uses_rbp ? 1u : 0u) + (uses_r15 ? 1u : 0u);
    /* Save only the Windows 64-bit non-volatile XMM6..XMM12 registers actually touched by this regex:
     * - ZBT and greedy/lazy/bounded quantifier SIMD scans touch at most XMM6..XMM12 (7 regs; XMM13..15 unused).
     * - Teddy / SIMD range / SSSE3 nibble search loops touch at most XMM6..XMM9 (4 regs).
     * - Plain literal/anchored/char/pair-ci regexes without quantifiers touch only XMM0..XMM5 (0 saves). */
    const uint32_t xmm_save_cnt =
        (rc.is_zero_bt || has_quant_op)
            ? 7u
            : ((is_search && (use_teddy || (!use_anchor && !has_lookahead && search_mandatory &&
                                            (si.simd_range_cnt > 0 ||
                                             (si.nibble_ok && rjit_cpu_has_byte_shuffle())))))
                   ? 4u
                   : 0u);
    const uint32_t xmm_save_bytes = xmm_save_cnt * 16u;
#else
    const uint32_t npushes = 4u + (uses_rbp ? 1u : 0u) + (uses_r15 ? 1u : 0u);
    const uint32_t xmm_save_bytes = 0u;
#endif
    const uint32_t base_sub = ((npushes & 1u) != 0u) ? 80u : 72u;
    const uint32_t zbt_stage_bytes =
        rc.is_zero_bt ? (((rc.zbt.stack_stage_cnt + 1u) & ~1u) * 8u) : 0u;
    const uint32_t xmm_save_off = base_sub + zbt_stage_bytes;
    const uint32_t frame_sub = xmm_save_off + xmm_save_bytes;

    TJitBuf *c = &rc.code;
    rc.ret_lbl = tb_new_label(c);
    rc.ret_0_lbl = tb_new_label(c);
    rc.no_match_lbl = (rc.is_zero_bt && !is_search) ? rc.ret_0_lbl : tb_new_label(c);
    rc.poll_timeout_lbl = tb_new_label(c);
    rc.grow_stack_lbl = rc.is_zero_bt ? -1 : tb_new_label(c);
    rc.save_cap_check_lbl = rc.is_zero_bt ? -1 : tb_new_label(c);
    rc.word_bm_lbl = -1;

    /* Prologue: SysV (RDI=s, RSI=capture, RDX=cptr, RCX=entry, R8=lookahead)
     * or Windows 64-bit (RCX=s, RDX=capture, R8=cptr, R9=entry, [entry_rsp+40]=lookahead) */
    x_arch_entry(c);
    if (uses_rbp)
        x_push(c, X_RBP);
#if defined(_WIN32)
    x_push(c, X_RDI);
    x_push(c, X_RSI);
#endif
    x_push(c, X_RBX);
    x_push(c, X_R12);
    x_push(c, X_R13);
    x_push(c, X_R14);
    if (uses_r15)
        x_push(c, X_R15);
    x_sub64_ri(c, X_RSP, (int32_t)frame_sub);
#if defined(_WIN32)
    for (uint32_t xr = 0; xr < xmm_save_cnt; xr++)
        x_movdqu_mr(c, X_RSP, (int32_t)(xmm_save_off + xr * 16u), (int)(6u + xr));
    x_mov_mr(c, X_RSP, 40, X_R9); /* [rsp + 40] = entry */
    x_mov_rm(c, X_RAX, X_RSP, (int32_t)(frame_sub + npushes * 8u + 40u));
    x_mov_mr(c, X_RSP, 64, X_RAX); /* [rsp + 64] = lookahead */
    x_mov_rr(c, X_RBX, X_RCX);     /* s */
    x_mov_rr(c, X_R12, X_RDX);     /* capture */
    x_mov_rr(c, X_R13, X_R8);      /* cptr */
#else
    x_mov_mr(c, X_RSP, 40, X_RCX); /* [rsp + 40] = entry */
    x_mov_mr(c, X_RSP, 64, X_R8);  /* [rsp + 64] = lookahead */
    x_mov_rr(c, X_RBX, X_RDI);     /* s */
    x_mov_rr(c, X_R12, X_RSI);     /* capture */
    x_mov_rr(c, X_R13, X_RDX);     /* cptr */
#endif
    x_mov_rm(c, X_R14, X_RBX, offsetof(REExecContext, cbuf_end));
    if (!rc.is_zero_bt) {
        x_mov_rm(c, X_R15, X_RBX, offsetof(REExecContext, stack_buf));
        x_mov_rr(c, X_RBP, X_R15);
        x_mov_mr(c, X_RSP, 0, X_R15); /* [rsp + 0] = stack_buf */
        x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, stack_size));
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_RAX, X_R15);
        x_mov_mr(c, X_RSP, 8, X_RAX); /* [rsp + 8] = stack_end */
    }
    x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, cbuf));
    x_mov_mr(c, X_RSP, 16, X_RAX); /* [rsp + 16] = cbuf */

    /* Integrated Outer Search Loop (RJIT v2 + 8-Bucket 16B/Cycle SIMD Nibble & Range Scanners) */
    int32_t search_scan_lbl = -1;
    if (is_search) {
        search_scan_lbl = tb_new_label(c);
        tb_bind(c, search_scan_lbl);
        if (use_teddy) {
            if (!rjit_emit_teddy8(&rc, &ti, &si, filter != NULL, search_scan_lbl))
                goto fail;
        } else if (ai.ok) {
            if (!rjit_emit_first_last_anchor8(&rc, &ai, &si, filter != NULL, search_scan_lbl))
                goto fail;
        } else if (has_lookahead && !is_win_la) {
            /* Z7: Pure-ASM YARR/Horspool Multi-Position Search Lookahead Scanner!
             * Advances `step = to - from + 1` bytes per cycle when `cptr[to]` misses union map! */
            uint32_t count = RE_SEARCH_LOOKAHEAD_COUNT(lookahead);
            uint32_t from = lookahead[2], to = lookahead[3];
            uint32_t step = to - from + 1;
            uint64_t ubm[4];
            rjit_expand_search_map8(ubm, lookahead + RE_SEARCH_LOOKAHEAD_HEADER);
            int32_t la_loop = tb_new_label(c), la_step = tb_new_label(c);
            int32_t la_adv1 = tb_new_label(c), la_matched = tb_new_label(c);
            /* R11 = last = cbuf_end - count; if cptr > last -> ret 0 */
            x_lea(c, X_R11, X_R14, -(int32_t)count);
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_A, rc.ret_0_lbl);

            tb_bind(c, la_loop);
            x_movzx8_rm(c, X_RAX, X_R13, (int32_t)to);
            if (!rjit_emit_test_bitmap8(&rc, ubm, la_step))
                goto fail;
            /* Union hit at cptr[to]: verify all positions 0..count-1 inline! */
            for (uint32_t pi = 0; pi < count; pi++) {
                uint64_t pbm[4];
                rjit_expand_search_map8(pbm, lookahead + RE_SEARCH_LOOKAHEAD_BASE +
                                                 pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                x_movzx8_rm(c, X_RAX, X_R13, (int32_t)pi);
                if (!rjit_emit_test_bitmap8(&rc, pbm, la_adv1))
                    goto fail;
            }
            x_jmp(c, la_matched);

            tb_bind(c, la_step);
            x_lea(c, X_RAX, X_R13, (int32_t)step);
            x_cmp64_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_A, rc.ret_0_lbl);
            x_mov_rr(c, X_R13, X_RAX);
            x_jmp(c, la_loop);

            tb_bind(c, la_adv1);
            x_cmp64_rr(c, X_R13, X_R11);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, la_loop);

            tb_bind(c, la_matched);
        } else if (has_lookahead) {
            /* Window lookahead fallback helper */
            int32_t la_hit = tb_new_label(c);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rm(c, X_RSI, X_RSP, 64);
            x_mov_rr(c, X_RDX, X_R13);
            x_lea(c, X_RCX, X_RSP, 56);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_scan_lookahead_helper);
            x_call_c_reg(c, X_RAX);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, la_hit);
            x_mov32_rm(c, X_RAX, X_RSP, 56);
            x_jmp(c, rc.ret_lbl);
            tb_bind(c, la_hit);
            x_mov_rr(c, X_R13, X_RAX);
        }
        if (!use_anchor && !has_lookahead && search_mandatory && si.cnt == 0) {
            x_jmp(c, rc.ret_0_lbl);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.single_ch >= 0) {
            /* Gear 1: Inline SSE2 4x16B (64-byte/iter) + 16B PCMPEQB + PMOVMSKB + BSF */
            int32_t vec64_loop = tb_new_label(c), vec16_check = tb_new_label(c);
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            uint32_t ch4 = (uint32_t)(uint8_t)si.single_ch * 0x01010101u;
            x_mov_ri32(c, X_RAX, (int32_t)ch4);
            x_movd_xr(c, 0, X_RAX);
            x_pshufd(c, 0, 0, 0);
            x_lea(c, X_RAX, X_R13, 64);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, vec16_check);
            tb_bind(c, vec64_loop);
            x_movdqu_rm(c, 1, X_R13, 0);
            x_pcmpeqb(c, 1, 0);
            x_movdqu_rm(c, 2, X_R13, 16);
            x_pcmpeqb(c, 2, 0);
            x_movdqu_rm(c, 3, X_R13, 32);
            x_pcmpeqb(c, 3, 0);
            x_movdqu_rm(c, 4, X_R13, 48);
            x_pcmpeqb(c, 4, 0);
            x_por(c, 1, 2);
            x_por(c, 3, 4);
            x_por(c, 1, 3);
            x_pmovmskb(c, X_RAX, 1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_loop);
            x_add64_ri(c, X_R13, 64);
            x_lea(c, X_RAX, X_R13, 64);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec64_loop);
            tb_bind(c, vec16_check);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);
            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 1, X_R13, 0);
            x_pcmpeqb(c, 1, 0);
            x_pmovmskb(c, X_RAX, 1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_hit);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);
            tb_bind(c, scalar_tail);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_cmp32_ri(c, X_RAX, si.single_ch);
            x_jcc(c, X_CC_E, scan_hit);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, scalar_tail);
            tb_bind(c, vec_hit);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            tb_bind(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.pair_ci_ch >= 0) {
            /* Gear 2: Inline SSE2 16-byte/cycle Case-Insensitive 2-Byte (POR 0x20 + PCMPEQB + PMOVMSKB + BSF) */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            uint32_t ch4 = (uint32_t)(uint8_t)si.pair_ci_ch * 0x01010101u;
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);
            x_mov_ri32(c, X_RAX, (int32_t)ch4);
            x_movd_xr(c, 0, X_RAX);
            x_pshufd(c, 0, 0, 0);
            x_mov_ri32(c, X_RAX, 0x20202020);
            x_movd_xr(c, 2, X_RAX);
            x_pshufd(c, 2, 2, 0);
            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 1, X_R13, 0);
            x_por(c, 1, 2);
            x_pcmpeqb(c, 1, 0);
            x_pmovmskb(c, X_RAX, 1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_hit);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);
            tb_bind(c, scalar_tail);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_or32_ri(c, X_RAX, 0x20);
            x_cmp32_ri(c, X_RAX, si.pair_ci_ch);
            x_jcc(c, X_CC_E, scan_hit);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, scalar_tail);
            tb_bind(c, vec_hit);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            tb_bind(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.simd_range_cnt > 0) {
            /* Gear 3: Inline SSE2 16-byte/cycle Unsigned 1..2 Byte-Range Vector Scanner:
             *   PSUBUSB(c -_u8 lo, hi - lo) == 0  <=>  lo <=_u8 c <=_u8 hi! */
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);
            const int need_fold =
                (si.simd_fold20[0] != 0) || (si.simd_range_cnt == 2 && si.simd_fold20[1] != 0);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);
            for (int k = 0; k < si.simd_range_cnt; k++) {
                uint32_t lo4 = (uint32_t)si.simd_lo[k] * 0x01010101u;
                uint32_t sp4 = (uint32_t)(uint8_t)(si.simd_hi[k] - si.simd_lo[k]) * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)lo4);
                x_movd_xr(c, k * 2, X_RAX);
                x_pshufd(c, k * 2, k * 2, 0);
                x_mov_ri32(c, X_RAX, (int32_t)sp4);
                x_movd_xr(c, k * 2 + 1, X_RAX);
                x_pshufd(c, k * 2 + 1, k * 2 + 1, 0);
            }
            if (need_fold) {
                x_mov_ri32(c, X_RAX, 0x20202020);
                x_movd_xr(c, 6, X_RAX);
                x_pshufd(c, 6, 6, 0);
            }
            x_pxor(c, 7, 7);

            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 4, X_R13, 0);
            if (si.simd_range_cnt == 1) {
                if (si.simd_fold20[0])
                    x_por(c, 4, 6);
                x_psubb(c, 4, 0);
                x_psubusb(c, 4, 1);
                x_pcmpeqb(c, 4, 7);
                x_pmovmskb(c, X_RAX, 4);
            } else {
                x_movdqa_rr(c, 5, 4);
                if (si.simd_fold20[0])
                    x_por(c, 5, 6);
                x_psubb(c, 5, 0);
                x_psubusb(c, 5, 1);
                x_pcmpeqb(c, 5, 7);
                if (si.simd_fold20[1])
                    x_por(c, 4, 6);
                x_psubb(c, 4, 2);
                x_psubusb(c, 4, 3);
                x_pcmpeqb(c, 4, 7);
                x_por(c, 5, 4);
                x_pmovmskb(c, X_RAX, 5);
            }
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, vec_hit);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);

            tb_bind(c, scalar_tail);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            for (int k = 0; k < si.simd_range_cnt; k++) {
                x_mov32_rr(c, X_RDX, X_RAX);
                if (si.simd_fold20[k])
                    x_or32_ri(c, X_RDX, 0x20);
                if (si.simd_lo[k] != 0)
                    x_sub32_ri(c, X_RDX, (int32_t)si.simd_lo[k]);
                x_cmp32_ri(c, X_RDX, (int32_t)(si.simd_hi[k] - si.simd_lo[k]));
                x_jcc(c, X_CC_BE, scan_hit);
            }
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, scalar_tail);

            tb_bind(c, vec_hit);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            tb_bind(c, scan_hit);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.nibble_ok &&
                   rjit_cpu_has_byte_shuffle()) {
            /* Gear 4: Inline SSSE3 8-Bucket 8-bit Nibble Bitmask Vector Scanner (16 chars / 16B per cycle):
             *   M = PSHUFB(lut_lo, V & 0x0F) & PSHUFB(lut_hi, (V >> 4) & 0x0F)
             *   PCMPEQB(M, 0) + PMOVMSKB -> 0xFFFF on all-miss; XOR 0xFFFF + BSF -> exact 1B lane offset! */
            uint64_t nbm[4];
            memcpy(nbm, si.nibble_lut, 32);
            int32_t lut_lbl = rjit_intern_bitmap(&rc, nbm);
            if (lut_lbl < 0)
                goto fail;
            int32_t vec_loop = tb_new_label(c), scalar_tail = tb_new_label(c);
            int32_t vec_hit = tb_new_label(c), scan_hit = tb_new_label(c);

            x_lea_rip_label(c, X_R10, lut_lbl);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, scalar_tail);

            x_movdqu_rm(c, 0, X_R10, 0);  /* XMM0 = lut_lo */
            x_movdqu_rm(c, 1, X_R10, 16); /* XMM1 = lut_hi */
            x_mov_ri32(c, X_RAX, 0x0F0F0F0F);
            x_movd_xr(c, 2, X_RAX);
            x_pshufd(c, 2, 2, 0); /* XMM2 = 16x 0x0F */
            x_pxor(c, 3, 3);      /* XMM3 = 0 */
            int32_t vec_next = tb_new_label(c);
            if (si.hull_ok) {
                uint32_t hlo4 = (uint32_t)si.hull_lo * 0x01010101u;
                uint32_t hsp4 = (uint32_t)si.hull_span * 0x01010101u;
                x_mov_ri32(c, X_RAX, (int32_t)hlo4);
                x_movd_xr(c, 7, X_RAX);
                x_pshufd(c, 7, 7, 0); /* XMM7 = hull_lo */
                x_mov_ri32(c, X_RAX, (int32_t)hsp4);
                x_movd_xr(c, 8, X_RAX);
                x_pshufd(c, 8, 8, 0); /* XMM8 = hull_span */
                if (si.hull_and7f) {
                    x_mov_ri32(c, X_RAX, 0x7F7F7F7F);
                    x_movd_xr(c, 9, X_RAX);
                    x_pshufd(c, 9, 9, 0); /* XMM9 = 0x7F */
                } else if (si.hull_or20) {
                    x_mov_ri32(c, X_RAX, 0x20202020);
                    x_movd_xr(c, 9, X_RAX);
                    x_pshufd(c, 9, 9, 0); /* XMM9 = 0x20 */
                }
            }

            tb_bind(c, vec_loop);
            x_movdqu_rm(c, 4, X_R13, 0);
            if (si.hull_ok) {
                x_movdqa_rr(c, 5, 4);
                if (si.hull_and7f)
                    x_pand(c, 5, 9);
                else if (si.hull_or20)
                    x_por(c, 5, 9);
                x_psubb(c, 5, 7);
                x_psubusb(c, 5, 8);
                x_pcmpeqb(c, 5, 3);
                x_pmovmskb(c, X_RAX, 5);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, vec_next);
            }
            x_movdqa_rr(c, 5, 4);
            x_psrlw_ri(c, 5, 4);
            x_pand(c, 4, 2);
            x_pand(c, 5, 2);
            x_movdqa_rr(c, 6, 0);
            x_pshufb(c, 6, 4);
            x_movdqa_rr(c, 4, 1);
            x_pshufb(c, 4, 5);
            x_pand(c, 6, 4);
            x_pcmpeqb(c, 6, 3);
            x_pmovmskb(c, X_RAX, 6);
            x_cmp32_ri(c, X_RAX, 0xFFFF);
            x_jcc(c, X_CC_NE, vec_hit);
            tb_bind(c, vec_next);
            x_add64_ri(c, X_R13, 16);
            x_lea(c, X_RAX, X_R13, 16);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_BE, vec_loop);

            tb_bind(c, scalar_tail);
            if (si.nibble_exact) {
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, rc.ret_0_lbl);
                x_movzx8_rm(c, X_RAX, X_R13, 0);
                x_mov32_rr(c, X_RCX, X_RAX);
                x_and32_ri(c, X_RCX, 15);
                x_movzx8_rm_idx(c, X_RDX, X_R10, X_RCX, 0, 0);
                x_shr32_ri(c, X_RAX, 4);
                x_movzx8_rm_idx(c, X_RAX, X_R10, X_RAX, 0, 16);
                x_test32_rr(c, X_RDX, X_RAX);
                x_jcc(c, X_CC_NE, scan_hit);
                x_add64_ri(c, X_R13, 1);
                x_jmp(c, scalar_tail);
            } else {
                int32_t tail_next = tb_new_label(c);
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, rc.ret_0_lbl);
                x_movzx8_rm(c, X_RAX, X_R13, 0);
                if (!rjit_emit_test_bitmap8(&rc, si.bm, tail_next))
                    goto fail;
                x_jmp(c, scan_hit);
                tb_bind(c, tail_next);
                x_add64_ri(c, X_R13, 1);
                x_jmp(c, scalar_tail);
            }

            tb_bind(c, vec_hit);
            x_xor32_ri(c, X_RAX, 0xFFFF);
            x_bsf32_rr(c, X_RAX, X_RAX);
            x_add64_rr(c, X_R13, X_RAX);
            if (!si.nibble_exact) {
                int32_t fp_retry = tb_new_label(c);
                x_movzx8_rm(c, X_RAX, X_R13, 0);
                if (!rjit_emit_test_bitmap8(&rc, si.bm, fp_retry))
                    goto fail;
                x_jmp(c, scan_hit);
                tb_bind(c, fp_retry);
                x_add64_ri(c, X_R13, 1);
                x_jmp(c, search_scan_lbl);
            }
            tb_bind(c, scan_hit);
        } else if (has_lookahead && filter) {
            int32_t flt_ok = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, flt_ok);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            int32_t flt_miss = tb_new_label(c);
            if (!rjit_emit_test_bitmap8(&rc, si.bm, flt_miss))
                goto fail;
            x_jmp(c, flt_ok);
            tb_bind(c, flt_miss);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
            tb_bind(c, flt_ok);
        } else if (!use_anchor && !has_lookahead && search_mandatory && si.cnt < 256) {
            /* High-density / non-SSSE3 fallback -> tight native bitmap scan loop */
            int32_t sc_hit = tb_new_label(c), sc_next = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(&rc, si.bm, sc_next))
                goto fail;
            x_jmp(c, sc_hit);
            tb_bind(c, sc_next);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
            tb_bind(c, sc_hit);
        }
        if (use_simd_over_la && si.cnt > 0 && la_cnt_h > 1u) {
            int32_t la_ok = tb_new_label(c), la_miss = tb_new_label(c);
            x_lea(c, X_RAX, X_R13, (int32_t)la_cnt_h);
            x_cmp64_rr(c, X_RAX, X_R14);
            x_jcc(c, X_CC_A, rc.ret_0_lbl);
            for (uint32_t pi = 1u; pi < la_cnt_h; pi++) {
                uint64_t pbm[4];
                rjit_expand_search_map8(pbm, lookahead + RE_SEARCH_LOOKAHEAD_BASE +
                                                 pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                x_movzx8_rm(c, X_RAX, X_R13, (int32_t)pi);
                if (!rjit_emit_test_bitmap8(&rc, pbm, la_miss))
                    goto fail;
            }
            x_jmp(c, la_ok);
            tb_bind(c, la_miss);
            x_add64_ri(c, X_R13, 1);
            x_jmp(c, search_scan_lbl);
            tb_bind(c, la_ok);
        }
        if (rc.is_zero_bt)
            rjit_emit_zbt_cand_init_amd64(&rc, 1);
        else
            x_mov_mr(c, X_RSP, 48, X_R13); /* [rsp + 48] = saved_search_cptr */
    } else if (rc.is_zero_bt) {
        rjit_emit_zbt_cand_init_amd64(&rc, 0);
    }

    const int32_t zbt_outer_no_match_lbl = rc.no_match_lbl;
    int32_t zbt_neg_la_fail_lbl = -1;

    /* Main single-pass compilation loop */
    for (uint32_t pos = 0; pos < bc_len;) {
        if (rc.pc_labels[pos] >= 0)
            tb_bind(c, rc.pc_labels[pos]);

        int op = entry[pos];
        int sz = rjit_opcode_len(entry, pos, bc_len);

        /* Multi-char REOP_char literal fusion (2..4 consecutive ASCII/8-bit chars!) */
        if (op == REOP_char) {
            uint32_t ch0 = get_u16(entry + pos + 1);
            if (ch0 >= 256) {
                x_jmp(c, rc.no_match_lbl);
                pos += (uint32_t)sz;
                continue;
            }
            uint8_t lit[4];
            lit[0] = (uint8_t)ch0;
            uint32_t lit_len = 1;
            uint32_t scan = pos + 3;
            while (lit_len < 4 && scan + 3 <= bc_len && !rc.is_target[scan] &&
                   entry[scan] == REOP_char) {
                uint32_t chn = get_u16(entry + scan + 1);
                if (chn >= 256)
                    break;
                lit[lit_len++] = (uint8_t)chn;
                scan += 3;
            }
            if (lit_len == 4) {
                uint32_t imm32;
                memcpy(&imm32, lit, 4);
                x_lea(c, X_RAX, X_R13, 4);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, rc.no_match_lbl);
                x_cmp32_mi(c, X_R13, 0, (int32_t)imm32);
                x_jcc(c, X_CC_NE, rc.no_match_lbl);
                x_add64_ri(c, X_R13, 4);
                pos = scan;
                continue;
            }
            if (lit_len >= 2) {
                uint16_t imm16;
                memcpy(&imm16, lit, 2);
                x_lea(c, X_RAX, X_R13, (int32_t)lit_len);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, rc.no_match_lbl);
                x_movzx16_rm(c, X_RAX, X_R13, 0);
                x_cmp32_ri(c, X_RAX, (int32_t)imm16);
                x_jcc(c, X_CC_NE, rc.no_match_lbl);
                if (lit_len == 3) {
                    x_movzx8_rm(c, X_RAX, X_R13, 2);
                    x_cmp32_ri(c, X_RAX, (int32_t)lit[2]);
                    x_jcc(c, X_CC_NE, rc.no_match_lbl);
                }
                x_add64_ri(c, X_R13, (int32_t)lit_len);
                pos = scan;
                continue;
            }
            /* Single byte REOP_char */
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.no_match_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_cmp32_ri(c, X_RAX, (int32_t)ch0);
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            x_add64_ri(c, X_R13, 1);
            pos += (uint32_t)sz;
            continue;
        }

        switch (op) {
        case REOP_literal_hint:
            break;

        case REOP_search_lookahead: {
            const uint8_t *slm = entry + pos;
            if (!(slm[1] & RE_SEARCH_LOOKAHEAD_WINDOW)) {
                uint32_t count = RE_SEARCH_LOOKAHEAD_COUNT(slm);
                x_lea(c, X_RAX, X_R13, (int32_t)count);
                x_cmp64_rr(c, X_RAX, X_R14);
                x_jcc(c, X_CC_A, rc.no_match_lbl);
                for (uint32_t pi = 0; pi < count; pi++) {
                    uint64_t pbm[4];
                    rjit_expand_search_map8(pbm, slm + RE_SEARCH_LOOKAHEAD_BASE +
                                                     pi * RE_SEARCH_LOOKAHEAD_MAP_BYTES);
                    x_movzx8_rm(c, X_RAX, X_R13, (int32_t)pi);
                    if (!rjit_emit_test_bitmap8(&rc, pbm, rc.no_match_lbl))
                        goto fail;
                }
                break;
            }
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rm(c, X_RSI, X_RSP, 40);
            if (pos != 0)
                x_add64_ri(c, X_RSI, (int32_t)pos);
            x_mov_rr(c, X_RDX, X_R13);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_search_lookahead_helper);
            x_call_c_reg(c, X_RAX);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, rc.ret_lbl);
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            break;
        }

        case REOP_match:
            if (rc.is_zero_bt)
                rjit_emit_zbt_commit_amd64(&rc);
            x_mov_ri32(c, X_RAX, 1);
            x_jmp(c, rc.ret_lbl);
            break;

        case REOP_char_i:
        case REOP_char32:
        case REOP_char32_i:
        case REOP_dot:
        case REOP_space:
        case REOP_not_space:
        case REOP_range:
        case REOP_range_i:
        case REOP_range32:
        case REOP_range32_i: {
            uint64_t bm[4];
            rjit_build_bitmap8(bm, entry, pos, op, is_unicode);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.no_match_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_add64_ri(c, X_R13, 1);
            if (!rjit_emit_test_bitmap8(&rc, bm, rc.no_match_lbl))
                goto fail;
            break;
        }

        case REOP_any:
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.no_match_lbl);
            x_add64_ri(c, X_R13, 1);
            break;

        case REOP_prev:
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            x_sub64_ri(c, X_R13, 1);
            break;

        case REOP_line_start:
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            break;

        case REOP_line_start_m: {
            int32_t ok_lbl = tb_new_label(c);
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_E, ok_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, -1);
            x_cmp32_ri(c, X_RAX, '\n');
            x_jcc(c, X_CC_E, ok_lbl);
            x_cmp32_ri(c, X_RAX, '\r');
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            tb_bind(c, ok_lbl);
            break;
        }

        case REOP_line_end:
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            break;

        case REOP_line_end_m: {
            int32_t ok_lbl = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_E, ok_lbl);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_cmp32_ri(c, X_RAX, '\n');
            x_jcc(c, X_CC_E, ok_lbl);
            x_cmp32_ri(c, X_RAX, '\r');
            x_jcc(c, X_CC_NE, rc.no_match_lbl);
            tb_bind(c, ok_lbl);
            break;
        }

        case REOP_word_boundary:
        case REOP_word_boundary_i:
        case REOP_not_word_boundary:
        case REOP_not_word_boundary_i: {
            int is_boundary = (op == REOP_word_boundary || op == REOP_word_boundary_i);
            if (rc.word_bm_lbl < 0) {
                uint64_t wbm[4] = {0, 0, 0, 0};
                for (uint32_t ch = 0; ch < 256; ch++)
                    if (lre_is_word_byte(ch))
                        wbm[ch >> 6] |= (1ULL << (ch & 63));
                rc.word_bm_lbl = rjit_intern_bitmap(&rc, wbm);
                if (rc.word_bm_lbl < 0)
                    goto fail;
            }
            int32_t prev_done = tb_new_label(c), cur_done = tb_new_label(c);
            /* R8d = v1 (prev is word) */
            x_xor32_rr(c, X_R8, X_R8);
            x_cmp64_rm(c, X_R13, X_RSP, 16);
            x_jcc(c, X_CC_E, prev_done);
            x_movzx8_rm(c, X_RAX, X_R13, -1);
            x_lea_rip_label(c, X_RDX, rc.word_bm_lbl);
            x_bt32_mr(c, X_RDX, X_RAX);
            x_setcc(c, X_CC_B, X_R8); /* SETC */
            tb_bind(c, prev_done);
            /* R9d = v2 (cur is word) */
            x_xor32_rr(c, X_R9, X_R9);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, cur_done);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            x_lea_rip_label(c, X_RDX, rc.word_bm_lbl);
            x_bt32_mr(c, X_RDX, X_RAX);
            x_setcc(c, X_CC_B, X_R9); /* SETC */
            tb_bind(c, cur_done);
            x_xor32_rr(c, X_R8, X_R9);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, is_boundary ? X_CC_E : X_CC_NE, rc.no_match_lbl);
            break;
        }

        case REOP_goto: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            if ((uint32_t)tgt <= pos) {
                x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
                int32_t no_poll = tb_new_label(c);
                x_jcc(c, X_CC_G, no_poll);
                x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
                x_jmp(c, rc.poll_timeout_lbl);
                tb_bind(c, no_poll);
            }
            x_jmp(c, rc.pc_labels[tgt]);
            break;
        }

        case REOP_split_goto_first:
        case REOP_split_next_first: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            /* 16B/Cycle SIMD Single-Atom Greedy Quantifier (X+, X*, and X{0,n}) */
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc,
                                           &q_exit_pc, &q_min, &q_max)) {
                if (!rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                             is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc, &q_exit_pc,
                                         &q_min, &q_max)) {
                int lq_handled = 0;
                if (!rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                           is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            if (rjit_match_auto_poss_opt8(entry, bc_len, pos, op, tgt, fall, is_unicode, &q_atom_pc,
                                          &q_exit_pc)) {
                int32_t skip_opt = tb_new_label(c);
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, skip_opt);
                if (entry[q_atom_pc] != REOP_any) {
                    uint64_t obm[4];
                    rjit_build_bitmap8(obm, entry, q_atom_pc, entry[q_atom_pc], is_unicode);
                    x_movzx8_rm(c, X_RAX, X_R13, 0);
                    if (!rjit_emit_test_bitmap8(&rc, obm, skip_opt))
                        goto fail;
                }
                x_add64_ri(c, X_R13, 1);
                tb_bind(c, skip_opt);
                pos = q_exit_pc;
                continue;
            }
            {
                RJitLitDiamond8 di;
                if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                    rjit_emit_lit_diamond8_amd64(&rc, &di);
                    pos = di.join_pc;
                    continue;
                }
            }
            /* Forward literal peek: skip split push when next char cannot match the first-tried literal */
            if ((uint32_t)tgt > pos) {
                uint32_t probe = (op == REOP_split_next_first) ? fall : (uint32_t)tgt;
                if (probe + 2 < bc_len && entry[probe] == REOP_save_start)
                    probe += 2;
                if (probe + 3 <= bc_len && entry[probe] == REOP_char) {
                    uint32_t pch = get_u16(entry + probe + 1);
                    if (pch < 256) {
                        int32_t do_split = tb_new_label(c);
                        x_cmp64_rr(c, X_R13, X_R14);
                        x_jcc(c, X_CC_AE, do_split);
                        x_movzx8_rm(c, X_RAX, X_R13, 0);
                        x_cmp32_ri(c, X_RAX, (int32_t)pch);
                        x_jcc(c, X_CC_E, do_split);
                        /* First branch guaranteed to fail on *cptr -> jump straight to second branch! */
                        if (op == REOP_split_next_first)
                            x_jmp(c, rc.pc_labels[tgt]);
                        else
                            x_jmp(c, rc.pc_labels[fall]);
                        tb_bind(c, do_split);
                    }
                }
            }
            int32_t retry_lbl =
                (op == REOP_split_goto_first) ? rc.pc_labels[fall] : rc.pc_labels[tgt];
            rjit_emit_push_split(&rc, retry_lbl);
            if (op == REOP_split_goto_first)
                x_jmp(c, rc.pc_labels[tgt]);
            break;
        }

        case REOP_split_guard_goto_first:
        case REOP_split_guard_next_first: {
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_greedy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc,
                                           &q_exit_pc, &q_min, &q_max)) {
                if (!rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                             is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_quant_bc(entry, bc_len, pos, op, tgt, fall, &q_atom_pc, &q_exit_pc,
                                         &q_min, &q_max)) {
                int lq_handled = 0;
                if (!rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                           is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            if (rjit_match_auto_poss_opt8(entry, bc_len, pos, op, tgt, fall, is_unicode, &q_atom_pc,
                                          &q_exit_pc)) {
                int32_t skip_opt = tb_new_label(c);
                x_cmp64_rr(c, X_R13, X_R14);
                x_jcc(c, X_CC_AE, skip_opt);
                if (entry[q_atom_pc] != REOP_any) {
                    uint64_t obm[4];
                    rjit_build_bitmap8(obm, entry, q_atom_pc, entry[q_atom_pc], is_unicode);
                    x_movzx8_rm(c, X_RAX, X_R13, 0);
                    if (!rjit_emit_test_bitmap8(&rc, obm, skip_opt))
                        goto fail;
                }
                x_add64_ri(c, X_R13, 1);
                tb_bind(c, skip_opt);
                pos = q_exit_pc;
                continue;
            }
            {
                RJitLitDiamond8 di;
                if (rjit_match_lit_diamond8(&di, entry, bc_len, pos, op, is_unicode)) {
                    rjit_emit_lit_diamond8_amd64(&rc, &di);
                    pos = di.join_pc;
                    continue;
                }
            }
            uint32_t retry_pc = (op == REOP_split_guard_goto_first) ? fall : (uint32_t)tgt;
            int32_t retry_lbl = rc.pc_labels[retry_pc];
            int atom_op = entry[retry_pc];
            uint64_t bm[4];
            rjit_build_bitmap8(bm, entry, retry_pc, atom_op, is_unicode);
            int32_t skip_push = tb_new_label(c);
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, skip_push);
            x_movzx8_rm(c, X_RAX, X_R13, 0);
            if (!rjit_emit_test_bitmap8(&rc, bm, skip_push))
                goto fail;
            rjit_emit_push_split(&rc, retry_lbl);
            if (op == REOP_split_guard_goto_first) {
                x_jmp(c, rc.pc_labels[tgt]);
                tb_bind(c, skip_push);
                x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
                x_jcc(c, X_CC_G, rc.pc_labels[tgt]);
                x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
                x_jmp(c, rc.poll_timeout_lbl);
            } else {
                int32_t done_sg = tb_new_label(c);
                x_jmp(c, done_sg);
                tb_bind(c, skip_push);
                x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
                x_jcc(c, X_CC_G, done_sg);
                x_lea_rip_label(c, X_RCX, done_sg);
                x_jmp(c, rc.poll_timeout_lbl);
                tb_bind(c, done_sg);
            }
            break;
        }

        case REOP_save_start:
        case REOP_save_end: {
            uint32_t idx = 2u * entry[pos + 1] + (uint32_t)(op - REOP_save_start);
            if (rc.is_zero_bt)
                rjit_emit_zbt_save_amd64(&rc, idx);
            else
                rjit_emit_save_capture(&rc, idx, X_R13, 0);
            break;
        }

        case REOP_save_reset: {
            uint32_t v1 = entry[pos + 1], v2 = entry[pos + 2];
            if (rc.is_zero_bt) {
                rjit_emit_zbt_reset_amd64(&rc, v1, v2);
            } else {
                for (uint32_t v = v1; v <= v2; v++) {
                    rjit_emit_save_capture(&rc, 2u * v, 0, 1);
                    rjit_emit_save_capture(&rc, 2u * v + 1u, 0, 1);
                }
            }
            break;
        }

        case REOP_set_i32: {
            uint32_t q_atom_pc = 0, q_exit_pc = 0, q_min = 0, q_max = 0;
            if (rjit_match_bounded_set_bc(entry, bc_len, pos, &q_atom_pc, &q_exit_pc, &q_min,
                                          &q_max)) {
                if (!rjit_emit_greedy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                             is_unicode, q_min, q_max, q_exit_pc))
                    goto fail;
                pos = q_exit_pc;
                continue;
            }
            if (rjit_match_lazy_set_bc(entry, bc_len, pos, &q_atom_pc, &q_exit_pc, &q_min,
                                       &q_max)) {
                int lq_handled = 0;
                if (!rjit_emit_lazy_quant8(&rc, entry, bc_len, q_atom_pc, entry[q_atom_pc],
                                           is_unicode, q_min, q_max, q_exit_pc, &lq_handled))
                    goto fail;
                if (lq_handled) {
                    pos = q_exit_pc;
                    continue;
                }
            }
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            uint32_t val = get_u32(entry + pos + 2);
            x_mov_ri64(c, X_R8, (uint64_t)val);
            if (rc.is_zero_bt)
                x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_R8);
            else
                rjit_emit_save_capture_check(&rc, idx, X_R8);
            break;
        }

        case REOP_loop: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            int32_t tgt = rjit_branch_target(entry, pos, op);
            x_mov_rm(c, X_R8, X_R12, (int32_t)(idx * 8));
            x_sub64_ri(c, X_R8, 1);
            if (rc.is_zero_bt)
                x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_R8);
            else
                rjit_emit_save_capture_check(&rc, idx, X_R8);
            x_test64_rr(c, X_R8, X_R8);
            int32_t loop_done = tb_new_label(c);
            x_jcc(c, X_CC_E, loop_done);
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, rc.pc_labels[tgt]);
            x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
            x_jmp(c, rc.poll_timeout_lbl);
            tb_bind(c, loop_done);
            break;
        }

        case REOP_loop_split_goto_first:
        case REOP_loop_split_next_first:
        case REOP_loop_check_adv_split_goto_first:
        case REOP_loop_check_adv_split_next_first: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            uint32_t limit = get_u32(entry + pos + 2);
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint32_t fall = pos + (uint32_t)sz;
            int is_chk = (op == REOP_loop_check_adv_split_goto_first ||
                          op == REOP_loop_check_adv_split_next_first);
            int is_next =
                (op == REOP_loop_split_next_first || op == REOP_loop_check_adv_split_next_first);
            int32_t le_limit = tb_new_label(c), done_lbl = tb_new_label(c);
            x_mov_rm(c, X_R8, X_R12, (int32_t)(idx * 8));
            x_sub64_ri(c, X_R8, 1);
            rjit_emit_save_capture_check(&rc, idx, X_R8);
            x_cmp32_ri(c, X_R8, (int32_t)limit);
            x_jcc(c, X_CC_BE, le_limit);
            /* val2 > limit -> normal loop */
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, rc.pc_labels[tgt]);
            x_lea_rip_label(c, X_RCX, rc.pc_labels[tgt]);
            x_jmp(c, rc.poll_timeout_lbl);

            tb_bind(c, le_limit);
            if (is_chk) {
                int32_t adv_ok = tb_new_label(c);
                x_cmp32_ri(c, X_R8, (int32_t)limit);
                x_jcc(c, X_CC_E, adv_ok);
                x_cmp64_rm(c, X_R13, X_R12, (int32_t)((idx + 1) * 8));
                x_jcc(c, X_CC_E, rc.no_match_lbl);
                tb_bind(c, adv_ok);
            }
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_E, done_lbl);
            rjit_emit_push_split(&rc, is_next ? rc.pc_labels[tgt] : rc.pc_labels[fall]);
            if (!is_next)
                x_jmp(c, rc.pc_labels[tgt]);
            tb_bind(c, done_lbl);
            break;
        }

        case REOP_set_char_pos: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            if (rc.is_zero_bt)
                x_mov_mr(c, X_R12, (int32_t)(idx * 8), X_R13);
            else
                rjit_emit_save_capture_check(&rc, idx, X_R13);
            break;
        }

        case REOP_lookahead:
        case REOP_negative_lookahead: {
            if (rc.is_zero_bt) {
                x_mov_mr(c, X_RSP, 32, X_R13);
                if (op == REOP_negative_lookahead) {
                    zbt_neg_la_fail_lbl = tb_new_label(c);
                    rc.no_match_lbl = zbt_neg_la_fail_lbl;
                }
                break;
            }
            int32_t tgt = rjit_branch_target(entry, pos, op);
            uint64_t type =
                (op == REOP_lookahead) ? RE_EXEC_STATE_LOOKAHEAD : RE_EXEC_STATE_NEGATIVE_LOOKAHEAD;
            rjit_emit_check_stack(&rc, 3);
            x_lea_rip_label(c, X_RAX, rc.pc_labels[tgt]);
            x_mov_mr(c, X_R15, 0, X_RAX);
            x_mov_mr(c, X_R15, 8, X_R13);
            x_mov_rr(c, X_RAX, X_RBP);
            x_mov_rm(c, X_RDX, X_RSP, 0);
            x_sub64_rr(c, X_RAX, X_RDX);
            x_mov_ri64(c, X_RDX, type << RJIT_BP_TYPE_SHIFT);
            x_or64_rr(c, X_RAX, X_RDX);
            x_mov_mr(c, X_R15, 16, X_RAX);
            x_add64_ri(c, X_R15, 24);
            x_mov_rr(c, X_RBP, X_R15);
            break;
        }

        case REOP_lookahead_match: {
            if (rc.is_zero_bt) {
                x_mov_rm(c, X_R13, X_RSP, 32);
                break;
            }
            x_mov_mr(c, X_RSP, 24, X_R15);
            x_mov_mr(c, X_RSP, 32, X_RBP);
            x_mov_mr(c, X_RSP, 56, X_R13);
            x_mov_rr(c, X_RDI, X_RBX);
            x_lea(c, X_RSI, X_RSP, 24);
            x_lea(c, X_RDX, X_RSP, 32);
            x_lea(c, X_RCX, X_RSP, 56);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_lookahead_match_helper);
            x_call_c_reg(c, X_RAX);
            x_mov_rm(c, X_R15, X_RSP, 24);
            x_mov_rm(c, X_RBP, X_RSP, 32);
            x_mov_rm(c, X_R13, X_RSP, 56);
            x_jmp_reg(c, X_RAX);
            break;
        }

        case REOP_negative_lookahead_match: {
            if (rc.is_zero_bt) {
                rc.no_match_lbl = zbt_outer_no_match_lbl;
                x_jmp(c, zbt_outer_no_match_lbl);
                tb_bind(c, zbt_neg_la_fail_lbl);
                zbt_neg_la_fail_lbl = -1;
                x_mov_rm(c, X_R13, X_RSP, 32);
                break;
            }
            x_mov_mr(c, X_RSP, 24, X_R15);
            x_mov_mr(c, X_RSP, 32, X_RBP);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rr(c, X_RSI, X_R12);
            x_lea(c, X_RDX, X_RSP, 24);
            x_lea(c, X_RCX, X_RSP, 32);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_neg_lookahead_match_helper);
            x_call_c_reg(c, X_RAX);
            x_mov_rm(c, X_R15, X_RSP, 24);
            x_mov_rm(c, X_RBP, X_RSP, 32);
            x_jmp(c, rc.no_match_lbl);
            break;
        }

        case REOP_back_reference:
        case REOP_back_reference_i: {
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rr(c, X_RSI, X_R12);
            x_mov_rr(c, X_RDX, X_R13);
            x_mov_rm(c, X_RCX, X_RSP, 40);
            if (pos != 0)
                x_add64_ri(c, X_RCX, (int32_t)pos);
            x_mov_ri32(c, X_R8, (op == REOP_back_reference_i) ? 1 : 0);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_backref8_helper);
            x_call_c_reg(c, X_RAX);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            x_mov_rr(c, X_R13, X_RAX);
            break;
        }

        case REOP_check_advance: {
            uint32_t idx = (uint32_t)(2 * cap_count) + entry[pos + 1];
            x_cmp64_rm(c, X_R13, X_R12, (int32_t)(idx * 8));
            x_jcc(c, X_CC_E, rc.no_match_lbl);
            break;
        }

        default:
            goto fail;
        }
        pos += (uint32_t)sz;
    }

    /* Shared Backtrack / Zero-Backtrack Next-Candidate Handler (no_match_lbl) */
    if (rc.is_zero_bt) {
        if (is_search) {
            tb_bind(c, rc.no_match_lbl);
            x_mov_rr(c, X_R13, X_R15); /* saved_search_cptr directly from GPR R15 */
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_add64_ri(c, X_R13, 1);
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, search_scan_lbl);
            x_lea_rip_label(c, X_RCX, search_scan_lbl);
            x_jmp(c, rc.poll_timeout_lbl);
        }
    } else {
        tb_bind(c, rc.no_match_lbl);
        int32_t undo_loop = tb_new_label(c), pop_state = tb_new_label(c);
        int32_t at_root = tb_new_label(c);
        tb_bind(c, undo_loop);
        x_cmp64_rr(c, X_R15, X_RBP);
        x_jcc(c, X_CC_BE, pop_state);
        x_sub64_ri(c, X_R15, 16);
        x_mov32_rm(c, X_RAX, X_R15, 0);
        x_mov_rm(c, X_RDX, X_R15, 8);
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_RAX, X_R12);
        x_mov_mr(c, X_RAX, 0, X_RDX);
        x_jmp(c, undo_loop);

        tb_bind(c, pop_state);
        x_cmp64_rm(c, X_RBP, X_RSP, 0); /* bp == stack_buf? */
        x_jcc(c, X_CC_E, is_search ? at_root : rc.ret_0_lbl);
        x_sub64_ri(c, X_R15, 24);
        x_mov_rm(c, X_RCX, X_R15, 0);  /* native retry address */
        x_mov_rm(c, X_R13, X_R15, 8);  /* cptr */
        x_mov_rm(c, X_RAX, X_R15, 16); /* bp_word: low 61 bits = byte_off, high 3 bits = type */
        x_mov_rr(c, X_RDX, X_RAX);
        x_shr64_ri(c, X_RDX, RJIT_BP_TYPE_SHIFT);
        x_shl64_ri(c, X_RAX, 3);
        x_shr64_ri(c, X_RAX, 3);
        x_mov_rm(c, X_RBP, X_RSP, 0);
        x_add64_rr(c, X_RBP, X_RAX);
        x_cmp32_ri(c, X_RDX, RE_EXEC_STATE_LOOKAHEAD);
        x_jcc(c, X_CC_E, rc.no_match_lbl);
        x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
        x_jcc(c, X_CC_LE, rc.poll_timeout_lbl);
        x_jmp_reg(c, X_RCX);

        if (is_search) {
            tb_bind(c, at_root);
            x_mov_rm(c, X_R13, X_RSP, 48); /* saved_search_cptr */
            x_cmp64_rr(c, X_R13, X_R14);
            x_jcc(c, X_CC_AE, rc.ret_0_lbl);
            x_add64_ri(c, X_R13, 1);
            x_sub32_mi(c, X_RBX, offsetof(REExecContext, interrupt_counter), 1);
            x_jcc(c, X_CC_G, search_scan_lbl);
            x_lea_rip_label(c, X_RCX, search_scan_lbl);
            x_jmp(c, rc.poll_timeout_lbl);
        }
    }

    /* Shared Timeout Poll Cold Stub (input: RCX = resume native target) */
    tb_bind(c, rc.poll_timeout_lbl);
    x_mov_mr(c, X_RSP, 24, X_RCX);
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_poll_timeout_helper);
    x_call_c_reg(c, X_RAX);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, rc.ret_lbl);
    x_mov_rm(c, X_RCX, X_RSP, 24);
    x_jmp_reg(c, X_RCX);

    if (!rc.is_zero_bt) {
        /* Shared Stack Realloc Cold Stub (input: RSI = need_elems, RCX = resume native target) */
        tb_bind(c, rc.grow_stack_lbl);
        x_mov_mr(c, X_RSP, 24, X_RCX);
        x_mov_mr(c, X_RSP, 0, X_R15); /* temp slot for &sp */
        x_mov_mr(c, X_RSP, 8, X_RBP); /* temp slot for &bp */
        x_mov_rr(c, X_RCX, X_RSI);    /* arg4: need_elems */
        x_mov_rr(c, X_RDI, X_RBX);    /* arg1: s */
        x_lea(c, X_RSI, X_RSP, 0);    /* arg2: &sp */
        x_lea(c, X_RDX, X_RSP, 8);    /* arg3: &bp */
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_grow_stack);
        x_call_c_reg(c, X_RAX);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, rc.ret_lbl);
        x_mov_rm(c, X_R15, X_RSP, 0);
        x_mov_rm(c, X_RBP, X_RSP, 8);
        x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, stack_buf));
        x_mov_mr(c, X_RSP, 0, X_RAX);
        x_mov_rm(c, X_RDX, X_RBX, offsetof(REExecContext, stack_size));
        x_shl64_ri(c, X_RDX, 3);
        x_add64_rr(c, X_RDX, X_RAX);
        x_mov_mr(c, X_RSP, 8, X_RDX);
        x_mov_rm(c, X_RCX, X_RSP, 24);
        x_jmp_reg(c, X_RCX);

        /* Shared SAVE_CAPTURE_CHECK Subroutine (R9d = idx, R8 = new_val, RCX = resume target) */
        tb_bind(c, rc.save_cap_check_lbl);
        {
            int32_t scan_loop = tb_new_label(c), do_push = tb_new_label(c),
                    write_val = tb_new_label(c);
            int32_t push_ok = tb_new_label(c);
            x_mov_rr(c, X_R10, X_R15); /* sp1 = sp */
            tb_bind(c, scan_loop);
            x_cmp64_rr(c, X_R10, X_RBP);
            x_jcc(c, X_CC_BE, do_push);
            x_sub64_ri(c, X_R10, 16);
            x_mov32_rm(c, X_RAX, X_R10, 0);
            x_cmp32_rr(c, X_RAX, X_R9);
            x_jcc(c, X_CC_E, write_val);
            x_jmp(c, scan_loop);

            tb_bind(c, do_push);
            x_lea(c, X_RAX, X_R15, 16);
            x_cmp64_rm(c, X_RAX, X_RSP, 8);
            x_jcc(c, X_CC_BE, push_ok);
            /* Need grow_stack: preserve R8, R9, RCX across grow_stack */
            x_mov_mr(c, X_RSP, 32, X_RCX);
            x_mov_rr(c, X_R11, X_R8);
            x_mov_rr(c, X_R10, X_R9);
            x_mov_mr(c, X_RSP, 0, X_R15);
            x_mov_mr(c, X_RSP, 8, X_RBP);
            x_mov_rr(c, X_RDI, X_RBX);
            x_lea(c, X_RSI, X_RSP, 0);
            x_lea(c, X_RDX, X_RSP, 8);
            x_mov_ri32(c, X_RCX, 2);
            /* Save R8/R9 on C stack across call */
            x_push(c, X_R8);
            x_push(c, X_R9);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)rjit_grow_stack);
            x_call_c_reg(c, X_RAX);
            x_pop(c, X_R9);
            x_pop(c, X_R8);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, rc.ret_lbl);
            x_mov_rm(c, X_R15, X_RSP, 0);
            x_mov_rm(c, X_RBP, X_RSP, 8);
            x_mov_rm(c, X_RAX, X_RBX, offsetof(REExecContext, stack_buf));
            x_mov_mr(c, X_RSP, 0, X_RAX);
            x_mov_rm(c, X_RDX, X_RBX, offsetof(REExecContext, stack_size));
            x_shl64_ri(c, X_RDX, 3);
            x_add64_rr(c, X_RDX, X_RAX);
            x_mov_mr(c, X_RSP, 8, X_RDX);
            x_mov_rm(c, X_RCX, X_RSP, 32);

            tb_bind(c, push_ok);
            x_mov32_rr(c, X_RAX, X_R9);
            x_mov_mr(c, X_R15, 0, X_RAX);
            x_shl64_ri(c, X_RAX, 3);
            x_add64_rr(c, X_RAX, X_R12);
            x_mov_rm(c, X_RDX, X_RAX, 0);
            x_mov_mr(c, X_R15, 8, X_RDX);
            x_add64_ri(c, X_R15, 16);

            tb_bind(c, write_val);
            x_mov32_rr(c, X_RAX, X_R9);
            x_shl64_ri(c, X_RAX, 3);
            x_add64_rr(c, X_RAX, X_R12);
            x_mov_mr(c, X_RAX, 0, X_R8);
            x_jmp_reg(c, X_RCX);
        }
    } /* !rc.is_zero_bt */

    /* Return 0 & Epilogue */
    tb_bind(c, rc.ret_0_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    tb_bind(c, rc.ret_lbl);
#if defined(_WIN32)
    for (uint32_t xr = 0; xr < xmm_save_cnt; xr++)
        x_movdqu_rm(c, (int)(6u + xr), X_RSP, (int32_t)(xmm_save_off + xr * 16u));
#endif
    x_add64_ri(c, X_RSP, (int32_t)frame_sub);
    if (uses_r15)
        x_pop(c, X_R15);
    x_pop(c, X_R14);
    x_pop(c, X_R13);
    x_pop(c, X_R12);
    x_pop(c, X_RBX);
#if defined(_WIN32)
    x_pop(c, X_RSI);
    x_pop(c, X_RDI);
#endif
    if (uses_rbp)
        x_pop(c, X_RBP);
    x_ret(c);

    /* Emit 256-bit constant bitmaps & nibble LUTs after code (16-byte aligned inside same RX chunk) */
    x_align_code_trap(c, 15u);
    for (uint32_t i = 0; i < rc.bitmap_cnt; i++) {
        tb_bind(c, rc.bitmaps[i].lbl);
        const uint8_t *raw = (const uint8_t *)rc.bitmaps[i].bm;
        tb_emit_bytes(c, raw, 32);
    }

    if (c->len > 24576 || !tb_link(c))
        goto fail;

    RJitGlobal *rg = rjit_get_tls(1);
    uint8_t *rx = rg ? tjit_arena_publish(&rg->arena, c->buf, c->len) : NULL;
    if (rx && out_zbt_flags)
        *out_zbt_flags = rjit_compute_zbt_flags(&rc.zbt, cap_count);
    free(rc.pc_labels);
    free(rc.is_target);
    tb_free(&rc.code);
    return (RJitEntryFn)(uintptr_t)rx;

fail:
    free(rc.pc_labels);
    free(rc.is_target);
    tb_free(&rc.code);
    return NULL;
}
#elif defined(__aarch64__)
#include "jit/tjit_aarch64_rjit.inc"
#endif

static inline void rjit_compute_bc_sigs(const uint8_t *bc_buf, uint64_t *psig0, uint64_t *psig1)
{
    uint64_t s0 = 0;
    memcpy(&s0, bc_buf, 8);
    uint32_t blen = re_body_len(bc_buf);
    uint64_t s1 = blen;
    if (likely(blen >= 8)) {
        uint64_t h8 = 0, t8 = 0;
        memcpy(&h8, bc_buf + RE_HEADER_LEN, 8);
        memcpy(&t8, bc_buf + RE_HEADER_LEN + blen - 8, 8);
        s1 = h8 ^ ((t8 << 19) | (t8 >> 45));
    } else if (likely(blen > 0)) {
        for (uint32_t i = 0; i < blen; i++)
            s1 = (s1 * 1315423911ULL) ^ bc_buf[RE_HEADER_LEN + i];
    }
    *psig0 = s0;
    *psig1 = s1;
}

static inline uint32_t rjit_slot_for_bc(const uint8_t *bc_buf, uint8_t cbuf_type)
{
    return (uint32_t)((((uintptr_t)bc_buf >> 4) ^ ((uintptr_t)bc_buf >> 16) ^
                       ((uint32_t)cbuf_type * 0x5bd1u)) &
                      RJIT_CACHE_MASK);
}

/* AJ-5 v2: Sound 256-bit 8-bit start-byte bitmap proof for sticky/anchored regexes (is_search == 0).
 * Supports large Unicode property regexes (up to 64 KB bytecode, e.g. \p{ID_Start}\p{ID_Continue}*).
 * Returns 1 if every accepting path must consume a first byte in bm[0..3], or 0 if nullable/unknown. */
static int rjit_compute_start_bm8(const uint8_t *code, uint32_t code_len, uint64_t bm[4])
{
    int pending[256];
    uint64_t visited[1024]; /* 65,536 bits */
    int count = 1, budget = 2048;
    memset(bm, 0, 32);
    memset(visited, 0, sizeof(visited));
    if (code_len == 0)
        return 0;
    pending[0] = 0;
    visited[0] = 1ULL;
    while (count > 0) {
        int pc = pending[--count];
        for (;;) {
            if (--budget < 0 || pc < 0 || (uint32_t)pc >= code_len)
                return 0;
            int op = code[pc];
            int size = rjit_opcode_len(code, (uint32_t)pc, code_len);
            if (size <= 0)
                return 0;
            switch (op) {
            case REOP_save_start:
            case REOP_save_end:
            case REOP_save_reset:
            case REOP_line_start:
            case REOP_line_start_m:
            case REOP_line_end:
            case REOP_line_end_m:
            case REOP_word_boundary:
            case REOP_word_boundary_i:
            case REOP_not_word_boundary:
            case REOP_not_word_boundary_i:
            case REOP_set_i32:
            case REOP_set_char_pos:
            case REOP_search_lookahead:
            case REOP_literal_hint:
                pc += size;
                continue;
            case REOP_lookahead:
                pc += 5;
                continue;
            case REOP_negative_lookahead:
            case REOP_goto: {
                int64_t tgt = (int64_t)pc + 5 + (int32_t)get_u32(code + pc + 1);
                if (tgt < 0 || (uint64_t)tgt >= code_len || tgt >= 65536)
                    return 0;
                if ((visited[tgt >> 6] >> (tgt & 63)) & 1ULL)
                    break;
                visited[tgt >> 6] |= (1ULL << (tgt & 63));
                pc = (int)tgt;
                continue;
            }
            case REOP_split_goto_first:
            case REOP_split_next_first:
            case REOP_split_guard_goto_first:
            case REOP_split_guard_next_first: {
                int64_t tgt = (int64_t)pc + 5 + (int32_t)get_u32(code + pc + 1);
                if (tgt < 0 || (uint64_t)tgt >= code_len || tgt >= 65536)
                    return 0;
                if (!((visited[tgt >> 6] >> (tgt & 63)) & 1ULL)) {
                    if (count >= (int)countof(pending))
                        return 0;
                    visited[tgt >> 6] |= (1ULL << (tgt & 63));
                    pending[count++] = (int)tgt;
                }
                pc += 5;
                continue;
            }
            case REOP_char:
            case REOP_char32: {
                uint32_t c = (op == REOP_char) ? get_u16(code + pc + 1) : get_u32(code + pc + 1);
                if (c < 256u)
                    bm[c >> 6] |= (1ULL << (c & 63));
                break;
            }
            case REOP_range:
            case REOP_range32: {
                uint32_t n = get_u16(code + pc + 1);
                uint32_t stride = (op == REOP_range) ? 4u : 8u;
                const uint8_t *rp = code + pc + 3;
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t low = (stride == 4u) ? get_u16(rp + 4u * i) : get_u32(rp + 8u * i);
                    uint32_t high =
                        (stride == 4u) ? get_u16(rp + 4u * i + 2u) : get_u32(rp + 8u * i + 4u);
                    if (low > 255u)
                        break;
                    if (high > 255u)
                        high = 255u;
                    for (uint32_t c = low; c <= high; c++)
                        bm[c >> 6] |= (1ULL << (c & 63));
                }
                break;
            }
            case REOP_space:
                bm[0] |= (1ULL << 0x09) | (1ULL << 0x0a) | (1ULL << 0x0b) | (1ULL << 0x0c) |
                         (1ULL << 0x0d) | (1ULL << 0x20);
                bm[2] |= (1ULL << (0xa0 - 128));
                break;
            case REOP_dot:
                bm[0] |= ~((1ULL << 0x0a) | (1ULL << 0x0d));
                bm[1] |= ~0ULL;
                bm[2] |= ~0ULL;
                bm[3] |= ~0ULL;
                break;
            default:
                return 0;
            }
            break;
        }
    }
    return 1;
}

extern uint64_t lre_rjit_bc_free_gen(void);
extern uint64_t lre_rjit_tls_id(void);
extern uint64_t lre_rjit_bc_addr_gen(const uint8_t *bc_buf);
extern int lre_rjit_entry_still_valid(const void *entry_obj, const uint8_t *bc_buf);
static inline uint32_t rjit_bc_addr_bkt(const uint8_t *bc_buf)
{
    return (uint32_t)(((uint64_t)(uintptr_t)bc_buf * UINT64_C(11400714819323198485)) >> 57) & 127u;
}

uint64_t lre_rjit_bc_addr_gen(const uint8_t *bc_buf)
{
    RJitTLSState *tls = rjit_tls_ptr();
    if (tls->inst)
        rjit_sync_global_invalidation(tls, tls->inst);
    return bc_buf ? tls->bc_addr_gen[rjit_bc_addr_bkt(bc_buf)] : tls->bc_free_gen;
}

int lre_rjit_entry_still_valid(const void *entry_obj, const uint8_t *bc_buf)
{
    if (!entry_obj || !bc_buf)
        return 0;
    RJitTLSState *tls = rjit_tls_ptr();
    RJitGlobal *rg = tls->inst;
    if (!rg)
        return 0;
    rjit_sync_global_invalidation(tls, rg);
    uintptr_t p = (uintptr_t)entry_obj;
    uintptr_t lo = (uintptr_t)&rg->cache[0];
    uintptr_t hi = (uintptr_t)&rg->cache[RJIT_CACHE_SIZE];
    if (unlikely(p < lo || p >= hi || ((p - lo) % sizeof(RJitCacheEntry)) != 0))
        return 0;
    const RJitCacheEntry *e = (const RJitCacheEntry *)entry_obj;
    return (__atomic_load_n(&e->state, __ATOMIC_ACQUIRE) == 2u &&
            __atomic_load_n(&e->bc_buf, __ATOMIC_RELAXED) == bc_buf && e->fn != NULL);
}

void lre_rjit_invalidate_ex(const uint8_t *bc_buf, int cross_thread)
{
    RJitTLSState *tls = rjit_tls_ptr();
    uint64_t prev_seen = tls->seen_global_free_gen;
    uint64_t ggen = prev_seen;
    if (unlikely(cross_thread != 0))
        ggen = __atomic_add_fetch(&rjit_global_free_gen, 1ULL, __ATOMIC_RELEASE);
    tls->bc_free_gen++;
    if (bc_buf)
        tls->bc_addr_gen[rjit_bc_addr_bkt(bc_buf)]++;
    RJitGlobal *rg = tls->inst;
    if (!rg || !bc_buf)
        return;
    if (unlikely(cross_thread != 0) && prev_seen + 1ULL == ggen)
        tls->seen_global_free_gen = ggen;
    for (uint8_t ct = 0; ct <= 2; ct++) {
        uint32_t base = rjit_slot_for_bc(bc_buf, ct);
        for (uint32_t w = 0; w < 4; w++) {
            RJitCacheEntry *e = &rg->cache[(base + w) & RJIT_CACHE_MASK];
            if (e->bc_buf == bc_buf) {
                e->has_sticky_filter = 0;
                e->state = 0;
                e->bc_buf = NULL;
                e->entry = NULL;
                e->fn = NULL;
            }
        }
    }
}

void lre_rjit_invalidate(const uint8_t *bc_buf)
{
    lre_rjit_invalidate_ex(bc_buf, 1);
}

static inline void rjit_compute_full_sig(const uint8_t *bc_buf, uint32_t total_len,
                                         uint32_t entry_off, int32_t lookahead_off,
                                         int32_t filter_off, uint16_t flags, uint8_t cap_cnt,
                                         uint8_t srch, uint8_t cbuf_type, uint64_t *ph0,
                                         uint64_t *ph1)
{
    uint64_t h0 = 0x9e3779b97f4a7c15ULL ^ ((uint64_t)total_len << 32) ^ entry_off ^
                  ((uint64_t)cbuf_type << 56);
    uint64_t h1 = 0xbf58476d1ce4e5b9ULL ^ ((uint64_t)(uint32_t)lookahead_off << 32) ^
                  (uint32_t)filter_off ^ ((uint64_t)flags << 16) ^ ((uint64_t)cap_cnt << 8) ^
                  ((uint64_t)cbuf_type << 2) ^ srch;
    uint32_t i = 0;
    while (i + 8 <= total_len) {
        uint64_t w = 0;
        memcpy(&w, bc_buf + i, 8);
        h0 = (h0 ^ w) * 0xbf58476d1ce4e5b9ULL;
        h1 = (h1 + (w ^ (h0 >> 29))) * 0x94d049bb133111ebULL;
        i += 8;
    }
    while (i < total_len) {
        uint64_t b = bc_buf[i++];
        h0 = (h0 ^ b) * 0x100000001b3ULL;
        h1 = (h1 ^ (b << 7)) * 0x9e3779b97f4a7c15ULL;
    }
    h0 ^= h0 >> 31;
    h1 ^= h1 >> 31;
    *ph0 = h0;
    *ph1 = h1;
}

static inline RJitSigEntry *rjit_find_sig_entry(RJitGlobal *rg, const uint8_t *bc_buf,
                                                uint32_t total_len, uint32_t body_len,
                                                uint32_t entry_off, int32_t lookahead_off,
                                                int32_t filter_off, uint16_t flags, uint8_t cap_cnt,
                                                uint8_t srch, uint8_t cbuf_type, uint64_t fh0,
                                                uint64_t fh1, RJitSigEntry **out_victim)
{
    uint32_t sbase = (uint32_t)((fh0 ^ (fh1 >> 17)) & RJIT_SIG_CACHE_MASK);
    RJitSigEntry *sv = &rg->sig_cache[sbase];
    for (uint32_t w = 0; w < 4; w++) {
        RJitSigEntry *se = &rg->sig_cache[(sbase + w) & RJIT_SIG_CACHE_MASK];
        if (se->state >= 1 && se->full_hash0 == fh0 && se->full_hash1 == fh1 &&
            se->total_bc_len == total_len && se->body_len == body_len &&
            se->entry_off == entry_off && se->lookahead_off == lookahead_off &&
            se->filter_off == filter_off && se->flags == flags && se->cap_count == cap_cnt &&
            se->is_search == srch && se->cbuf_type == cbuf_type && se->bc_copy != NULL &&
            memcmp(se->bc_copy, bc_buf, total_len) == 0) {
            return se;
        }
        if (se->state == 0 && sv->state != 0)
            sv = se;
    }
    if (out_victim)
        *out_victim = sv;
    return NULL;
}

static RJitEntryFn rjit_lookup8(REExecContext *s, const uint8_t *bc_buf, const uint8_t *entry,
                                int is_search, const uint8_t *filter, const uint8_t *lookahead)
{
    if (unlikely(!lre_rjit_rt_allowed(s->opaque)))
        return NULL;
    RJitGlobal *rg = rjit_get_tls(1);
    if (!rg || unlikely(s->capture_count > 255))
        return NULL;
    uint32_t body_len = (uint32_t)(s->bytecode_end - entry);
    if (unlikely(body_len == 0 || body_len > 262144))
        return NULL;
    uint16_t flags = (uint16_t)lre_get_flags(bc_buf);
    uint8_t cap_cnt = (uint8_t)s->capture_count;
    uint8_t srch = (uint8_t)(is_search ? 1 : 0);
    uint64_t sig0, sig1;
    rjit_compute_bc_sigs(bc_buf, &sig0, &sig1);
    uint32_t base = rjit_slot_for_bc(bc_buf, 0);

    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *e = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        if (__atomic_load_n(&e->state, __ATOMIC_ACQUIRE) >= 2 &&
            __atomic_load_n(&e->bc_buf, __ATOMIC_RELAXED) == bc_buf && e->cbuf_type == 0 &&
            e->sig0 == sig0 && e->sig1 == sig1 && e->entry == entry && e->body_len == body_len &&
            e->flags == flags && e->cap_count == cap_cnt && e->is_search == srch) {
            return e->fn;
        }
    }

    uint32_t total_bc_len =
        (entry >= bc_buf && s->bytecode_end >= entry) ? (uint32_t)(s->bytecode_end - bc_buf) : 0u;
    uint32_t entry_off = (entry >= bc_buf) ? (uint32_t)(entry - bc_buf) : 0u;
    int32_t lookahead_off = (lookahead && lookahead >= bc_buf && lookahead <= s->bytecode_end)
                                ? (int32_t)(lookahead - bc_buf)
                                : -1;
    int32_t filter_off =
        (filter && filter >= bc_buf && filter <= s->bytecode_end) ? (int32_t)(filter - bc_buf) : -1;
    const int can_sig_cache = (total_bc_len >= RE_HEADER_LEN && total_bc_len <= 32768u &&
                               (!lookahead || lookahead_off >= 0) && (!filter || filter_off >= 0));

    RJitEntryFn fn = NULL;
    RJitCacheEntry *victim = &rg->cache[base];
    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *e = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        if (e->bc_buf == bc_buf && e->cbuf_type == 0 && e->sig0 == sig0 && e->sig1 == sig1 &&
            e->entry == entry && e->body_len == body_len && e->flags == flags &&
            e->cap_count == cap_cnt && e->is_search == srch) {
            if (e->state == 2) {
                fn = e->fn;
            } else if (e->state == 1) {
                uint8_t zfl = 0u;
                fn = rjit_compile_8bit(bc_buf, entry, body_len, s->capture_count, s->is_unicode,
                                       is_search, filter, lookahead, &zfl);
                e->fn = fn;
                e->zbt_flags = zfl;
                uint8_t nst = fn ? 2 : 3;
                __atomic_store_n(&e->state, nst, __ATOMIC_RELEASE);
                if (can_sig_cache) {
                    uint64_t fh0, fh1;
                    rjit_compute_full_sig(bc_buf, total_bc_len, entry_off, lookahead_off,
                                          filter_off, flags, cap_cnt, srch, 0, &fh0, &fh1);
                    RJitSigEntry *se = rjit_find_sig_entry(rg, bc_buf, total_bc_len, body_len,
                                                           entry_off, lookahead_off, filter_off,
                                                           flags, cap_cnt, srch, 0, fh0, fh1, NULL);
                    if (se) {
                        se->fn = fn;
                        se->zbt_flags = zfl;
                        se->state = nst;
                    }
                }
            }
            return fn;
        }
        if (e->state == 0 && victim->state != 0)
            victim = e;
    }

    uint8_t new_state = 1;
    uint8_t sticky_flt = 0;
    uint8_t new_zfl = 0;
    uint64_t sbm[4] = {0, 0, 0, 0};
    if (can_sig_cache) {
        uint64_t fh0, fh1;
        rjit_compute_full_sig(bc_buf, total_bc_len, entry_off, lookahead_off, filter_off, flags,
                              cap_cnt, srch, 0, &fh0, &fh1);
        RJitSigEntry *se_victim = NULL;
        RJitSigEntry *se =
            rjit_find_sig_entry(rg, bc_buf, total_bc_len, body_len, entry_off, lookahead_off,
                                filter_off, flags, cap_cnt, srch, 0, fh0, fh1, &se_victim);
        if (se) {
            sticky_flt = se->has_sticky_filter;
            memcpy(sbm, se->start_bm, 32);
            if (se->state >= 2) {
                fn = se->fn;
                new_zfl = se->zbt_flags;
                new_state = se->state;
            } else {
                fn = rjit_compile_8bit(bc_buf, entry, body_len, s->capture_count, s->is_unicode,
                                       is_search, filter, lookahead, &new_zfl);
                new_state = fn ? 2 : 3;
                se->fn = fn;
                se->zbt_flags = new_zfl;
                se->state = new_state;
            }
        } else {
            sticky_flt = (!srch) ? (uint8_t)rjit_compute_start_bm8(entry, body_len, sbm) : 0;
            if (!srch && !sticky_flt && bc_buf != NULL && entry > bc_buf + RE_HEADER_LEN) {
                size_t full_bl = re_body_len(bc_buf), sk0 = 0;
                const uint8_t *oflt = re_start_filter(bc_buf + RE_HEADER_LEN, full_bl, &sk0);
                if (oflt && bc_buf + RE_HEADER_LEN + sk0 == entry) {
                    sbm[0] = sbm[1] = sbm[2] = sbm[3] = 0;
                    for (uint32_t c = 0; c < 256u; c++) {
                        if (re_start_filter_contains(oflt, c))
                            sbm[c >> 6] |= (UINT64_C(1) << (c & 63u));
                    }
                    sticky_flt = 1u;
                }
            } else if (srch && !(flags & LRE_FLAG_MULTILINE)) {
                if (filter != NULL) {
                    sbm[0] = sbm[1] = sbm[2] = sbm[3] = 0;
                    for (uint32_t c = 0; c < 256u; c++) {
                        if (re_start_filter_contains(filter, c))
                            sbm[c >> 6] |= (UINT64_C(1) << (c & 63u));
                    }
                    sticky_flt = 2u;
                } else if (rjit_compute_start_bm8(entry, body_len, sbm)) {
                    sticky_flt = 2u;
                }
            }
            uint8_t *cp = (uint8_t *)malloc(total_bc_len);
            if (cp && se_victim) {
                memcpy(cp, bc_buf, total_bc_len);
                free(se_victim->bc_copy);
                se_victim->bc_copy = cp;
                se_victim->full_hash0 = fh0;
                se_victim->full_hash1 = fh1;
                se_victim->total_bc_len = total_bc_len;
                se_victim->body_len = body_len;
                se_victim->entry_off = entry_off;
                se_victim->lookahead_off = lookahead_off;
                se_victim->filter_off = filter_off;
                se_victim->flags = flags;
                se_victim->cap_count = cap_cnt;
                se_victim->is_search = srch;
                se_victim->cbuf_type = 0;
                se_victim->has_sticky_filter = sticky_flt;
                se_victim->zbt_flags = 0;
                memcpy(se_victim->start_bm, sbm, 32);
                se_victim->fn = NULL;
                se_victim->state = 1;
            } else {
                free(cp);
            }
        }
    } else {
        sticky_flt = (!srch) ? (uint8_t)rjit_compute_start_bm8(entry, body_len, sbm) : 0;
        if (!srch && !sticky_flt && bc_buf != NULL && entry > bc_buf + RE_HEADER_LEN) {
            size_t full_bl = re_body_len(bc_buf), sk0 = 0;
            const uint8_t *oflt = re_start_filter(bc_buf + RE_HEADER_LEN, full_bl, &sk0);
            if (oflt && bc_buf + RE_HEADER_LEN + sk0 == entry) {
                sbm[0] = sbm[1] = sbm[2] = sbm[3] = 0;
                for (uint32_t c = 0; c < 256u; c++) {
                    if (re_start_filter_contains(oflt, c))
                        sbm[c >> 6] |= (UINT64_C(1) << (c & 63u));
                }
                sticky_flt = 1u;
            }
        } else if (srch && !(flags & LRE_FLAG_MULTILINE)) {
            if (filter != NULL) {
                sbm[0] = sbm[1] = sbm[2] = sbm[3] = 0;
                for (uint32_t c = 0; c < 256u; c++) {
                    if (re_start_filter_contains(filter, c))
                        sbm[c >> 6] |= (UINT64_C(1) << (c & 63u));
                }
                sticky_flt = 2u;
            } else if (rjit_compute_start_bm8(entry, body_len, sbm)) {
                sticky_flt = 2u;
            }
        }
    }

    __atomic_store_n(&victim->state, 0, __ATOMIC_RELEASE);
    victim->entry = entry;
    victim->lookahead = lookahead;
    victim->sig0 = sig0;
    victim->sig1 = sig1;
    victim->body_len = body_len;
    victim->flags = flags;
    victim->cap_count = cap_cnt;
    victim->is_search = srch;
    victim->cbuf_type = 0;
    victim->has_sticky_filter = sticky_flt;
    victim->zbt_flags = new_zfl;
    memcpy(victim->start_bm, sbm, 32);
    victim->fn = fn;
    __atomic_store_n(&victim->bc_buf, bc_buf, __ATOMIC_RELAXED);
    __atomic_store_n(&victim->state, new_state, __ATOMIC_RELEASE);
    return fn;
}

static __attribute__((noinline)) int rjit_exec_top8_reentrant(const RJitCacheEntry *e,
                                                              uint8_t **capture,
                                                              const uint8_t *cbuf, int cindex,
                                                              int clen, void *opaque)
{
    REExecContext s;
    int cap_cnt = e->cap_count;
    s.cbuf = cbuf;
    s.cbuf_end = cbuf + clen;
    s.bytecode_end = e->entry + e->body_len;
    s.cbuf_type = 0;
    s.capture_count = cap_cnt;
    s.is_unicode = (e->flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    s.interrupt_counter = INTERRUPT_COUNTER_INIT;
    s.opaque = opaque;
    const uint8_t zfl = e->zbt_flags;
    if (!(zfl & 1u)) {
        s.stack_buf = s.static_stack_buf;
        s.stack_size = countof(s.static_stack_buf);
    }
    if (!(zfl & 2u))
        memset(capture, 0, (size_t)(cap_cnt * 2) * sizeof(uint8_t *));
    int ret = rjit_invoke_entry(e->fn, &s, capture, cbuf + cindex, e->entry, e->lookahead);
    if (unlikely((zfl & 2u) && ret <= 0))
        memset(capture, 0, (size_t)(cap_cnt * 2) * sizeof(uint8_t *));
    if (unlikely(!(zfl & 1u) && s.stack_buf != s.static_stack_buf))
        lre_realloc(opaque, s.stack_buf, 0);
    return ret;
}

/* Top-level O(1) RJIT fast entry for lre_exec (cbuf_type == 0):
 * Skips re_search_prefix_len / re_start_filter / re_search_lookahead_size on cache hit,
 * and reuses a re-entrancy-guarded TLS REExecContext (avoiding 768B per-call stack frame). */
static inline int rjit_try_exec_top8(uint8_t **capture, const uint8_t *bc_buf, const uint8_t *cbuf,
                                     int cindex, int clen, void *opaque, int *phandled)
{
    if (unlikely(!lre_rjit_rt_allowed(opaque))) {
        *phandled = 0;
        return 0;
    }
    RJitTLSState *tls = rjit_tls_ptr();
    RJitGlobal *rg = tls->inst;
    if (unlikely(!rg)) {
        *phandled = 0;
        return 0;
    }
    rjit_sync_global_invalidation(tls, rg);
    uint64_t sig0, sig1;
    rjit_compute_bc_sigs(bc_buf, &sig0, &sig1);
    uint32_t base = rjit_slot_for_bc(bc_buf, 0);
    RJitCacheEntry *e = NULL;
    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        uint8_t st = __atomic_load_n(&cand->state, __ATOMIC_ACQUIRE);
        if (st >= 1 && __atomic_load_n(&cand->bc_buf, __ATOMIC_RELAXED) == bc_buf &&
            cand->cbuf_type == 0 && likely(cand->sig0 == sig0 && cand->sig1 == sig1)) {
            if (cand->has_sticky_filter == 1u &&
                (cindex >= clen ||
                 !((cand->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL))) {
                int cap2 = cand->cap_count * 2;
                for (int k = 0; k < cap2; k++)
                    capture[k] = NULL;
                *phandled = 1;
                return 0;
            }
            if (st == 2 && cand->fn)
                e = cand;
            break;
        }
    }
    if (unlikely(!e)) {
        *phandled = 0;
        return 0;
    }
    *phandled = 1;
    if (unlikely(tls->busy))
        return rjit_exec_top8_reentrant(e, capture, cbuf, cindex, clen, opaque);
    tls->busy = 1;
    REExecContext *s = &tls->ctx;
    int cap_cnt = e->cap_count;
    s->cbuf = cbuf;
    s->cbuf_end = cbuf + clen;
    s->bytecode_end = e->entry + e->body_len;
    s->cbuf_type = 0;
    s->capture_count = cap_cnt;
    s->is_unicode = (e->flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    s->interrupt_counter = INTERRUPT_COUNTER_INIT;
    s->opaque = opaque;
    const uint8_t zfl = e->zbt_flags;
    if (!(zfl & 1u)) {
        s->stack_buf = s->static_stack_buf;
        s->stack_size = countof(s->static_stack_buf);
    }
    if (!(zfl & 2u)) {
        if (likely(cap_cnt == 1)) {
            capture[0] = NULL;
            capture[1] = NULL;
        } else {
            memset(capture, 0, (size_t)(cap_cnt * 2) * sizeof(uint8_t *));
        }
    }
    int ret = rjit_invoke_entry(e->fn, s, capture, cbuf + cindex, e->entry, e->lookahead);
    if (unlikely((zfl & 2u) && ret <= 0))
        memset(capture, 0, (size_t)(cap_cnt * 2) * sizeof(uint8_t *));
    if (unlikely(!(zfl & 1u) && s->stack_buf != s->static_stack_buf))
        lre_realloc(opaque, s->stack_buf, 0);
    tls->busy = 0;
    return ret;
}

int lre_rjit_sticky_reject8(const uint8_t *bc_buf, const uint8_t *cbuf, int cindex, int clen)
{
    RJitTLSState *tls = rjit_tls_ptr();
    RJitGlobal *rg = tls->inst;
    if (unlikely(!rg))
        return 0;
    rjit_sync_global_invalidation(tls, rg);
    uint64_t sig0, sig1;
    rjit_compute_bc_sigs(bc_buf, &sig0, &sig1);
    uint32_t base = rjit_slot_for_bc(bc_buf, 0);
    RJitCacheEntry *c0 = &rg->cache[base & RJIT_CACHE_MASK];
    if (likely(c0->bc_buf == bc_buf && __atomic_load_n(&c0->state, __ATOMIC_ACQUIRE) >= 1 &&
               c0->cbuf_type == 0 && c0->sig0 == sig0 && c0->sig1 == sig1)) {
        return (c0->has_sticky_filter == 1u) &&
               (cindex >= clen ||
                !((c0->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL));
    }
    for (uint32_t w = 1; w < 4; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        if (cand->bc_buf == bc_buf && __atomic_load_n(&cand->state, __ATOMIC_ACQUIRE) >= 1 &&
            cand->cbuf_type == 0 && cand->sig0 == sig0 && cand->sig1 == sig1) {
            return (cand->has_sticky_filter == 1u) &&
                   (cindex >= clen ||
                    !((cand->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL));
        }
    }
    return 0;
}

#ifdef QJS_TEST_CTOR_CACHE_PROBES
TJIT_EXPORT uint32_t lre_rjit_debug_compiled_count(int cbuf_type)
{
    RJitTLSState *tls = rjit_tls_ptr();
    RJitGlobal *rg = tls->inst;
    if (!rg)
        return 0;
    rjit_sync_global_invalidation(tls, rg);
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < RJIT_CACHE_SIZE; i++) {
        const RJitCacheEntry *e = &rg->cache[i];
        if (e->state == 2 && e->fn != NULL && (cbuf_type < 0 || (int)e->cbuf_type == cbuf_type))
            cnt++;
    }
    return cnt;
}

TJIT_EXPORT uint32_t lre_rjit_debug_zero_bt_count(int cbuf_type)
{
    RJitTLSState *tls = rjit_tls_ptr();
    RJitGlobal *rg = tls->inst;
    if (!rg)
        return 0;
    rjit_sync_global_invalidation(tls, rg);
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < RJIT_CACHE_SIZE; i++) {
        const RJitCacheEntry *e = &rg->cache[i];
        if (e->state == 2 && e->fn != NULL && (e->zbt_flags & 1u) != 0u &&
            (cbuf_type < 0 || (int)e->cbuf_type == cbuf_type))
            cnt++;
    }
    return cnt;
}
#endif

typedef struct LREZeroBtSession {
    const void *entry_obj;
    const uint8_t *bc_buf;
    const uint8_t *cbuf;
    int clen;
    int shift;
    uint8_t cap_count;
    uint8_t zbt_flags;
    uint8_t is_unicode;
    uint8_t cbuf_type;
} LREZeroBtSession;

int lre_rjit_open_zero_bt_session(LREZeroBtSession *sess, const uint8_t *bc_buf,
                                  const uint8_t *cbuf, int clen, int shift)
{
    RJitGlobal *rg = rjit_get_tls(1);
    if (unlikely(!rg))
        return 0;
    uint16_t re_flags = (uint16_t)lre_get_flags(bc_buf);
    bool is_u = (re_flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    uint8_t ct = shift ? (is_u ? 2u : 1u) : 0u;
    if (ct != 0u)
        return 0;
    uint64_t sig0, sig1;
    rjit_compute_bc_sigs(bc_buf, &sig0, &sig1);
    uint32_t base = rjit_slot_for_bc(bc_buf, ct);

    /* Fast path: O(1) cache hit on already-compiled bytecode */
    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        uint8_t st = __atomic_load_n(&cand->state, __ATOMIC_ACQUIRE);
        if (st >= 2 && __atomic_load_n(&cand->bc_buf, __ATOMIC_RELAXED) == bc_buf &&
            cand->cbuf_type == ct && likely(cand->sig0 == sig0 && cand->sig1 == sig1)) {
            if (st != 2 || !cand->fn || !(cand->zbt_flags & 1u))
                return 0;
            sess->entry_obj = cand;
            sess->bc_buf = bc_buf;
            sess->cbuf = cbuf;
            sess->clen = clen;
            sess->shift = shift;
            sess->cap_count = cand->cap_count;
            sess->zbt_flags = cand->zbt_flags;
            sess->is_unicode = is_u ? 1u : 0u;
            sess->cbuf_type = ct;
            return 1;
        }
    }

    /* Cold path: derive exact entry/filter/lookahead & eagerly compile to RJIT */
    const uint8_t *entry = bc_buf + RE_HEADER_LEN;
    const uint8_t *filter = NULL, *lookahead = NULL;
    size_t body_len = re_body_len(bc_buf), skip = 0;
    int prefix = re_search_prefix_len(entry, body_len);
    bool sticky_filter_checked = false;

#ifdef FRAME_RE_WIDTH8_ENABLED
    if (ct == 0u && prefix == 0 && body_len >= 13 && entry[0] == REOP_lookahead &&
        (entry[5] == REOP_range || entry[5] == REOP_range32)) {
        filter = re_start_filter(entry, body_len, &skip);
        if (filter) {
            entry += skip;
            filter = NULL;
            sticky_filter_checked = true;
        }
    }
#endif
    const uint8_t *bc_end = bc_buf + RE_HEADER_LEN + body_len;
    if (!sticky_filter_checked) {
        const uint8_t *tests = entry + prefix;
        if (body_len > (size_t)prefix && tests[0] == REOP_search_lookahead) {
            unsigned length = re_search_lookahead_size(tests, body_len - prefix, false);
            if (!length)
                return 0;
            lookahead = tests;
            tests += length;
        }
        filter = re_start_filter(tests, bc_end - tests, &skip);
        if (filter || lookahead)
            entry = tests + skip;
    }
    if (prefix == 0 && (filter != NULL || lookahead != NULL))
        return 0;

    REExecContext s_tmp;
    memset(&s_tmp, 0, sizeof(s_tmp));
    s_tmp.is_unicode = is_u;
    s_tmp.capture_count = re_capture_count(bc_buf);
    s_tmp.bytecode_end = bc_end;
    s_tmp.cbuf_type = (int)ct;

    if (ct == 0u) {
        const uint8_t *body_entry =
            (prefix != 0) ? ((filter != NULL || lookahead != NULL) ? entry : (entry + prefix))
                          : entry;
        const uint8_t *eff_flt = (prefix != 0) ? filter : NULL;
        const uint8_t *eff_la = (prefix != 0) ? lookahead : NULL;
        RJitEntryFn fn = rjit_lookup8(&s_tmp, bc_buf, body_entry, prefix != 0, eff_flt, eff_la);
        if (!fn)
            fn = rjit_lookup8(&s_tmp, bc_buf, body_entry, prefix != 0, eff_flt, eff_la);
        if (!fn)
            return 0;
    }

    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        if (__atomic_load_n(&cand->state, __ATOMIC_ACQUIRE) == 2 &&
            __atomic_load_n(&cand->bc_buf, __ATOMIC_RELAXED) == bc_buf && cand->cbuf_type == ct &&
            cand->sig0 == sig0 && cand->sig1 == sig1) {
            if (!cand->fn || !(cand->zbt_flags & 1u))
                return 0;
            sess->entry_obj = cand;
            sess->bc_buf = bc_buf;
            sess->cbuf = cbuf;
            sess->clen = clen;
            sess->shift = shift;
            sess->cap_count = cand->cap_count;
            sess->zbt_flags = cand->zbt_flags;
            sess->is_unicode = is_u ? 1u : 0u;
            sess->cbuf_type = ct;
            return 1;
        }
    }
    return 0;
}

void lre_rjit_extract_sess_sticky_bm(const LREZeroBtSession *sess, uint8_t *out_mode,
                                     uint64_t out_bm[4])
{
    *out_mode = 0u;
    if (!sess || !sess->entry_obj)
        return;
    const RJitCacheEntry *e = (const RJitCacheEntry *)sess->entry_obj;
    if (e->has_sticky_filter == 1u) {
        memcpy(out_bm, e->start_bm, 32);
        *out_mode = 1u;
    }
}

int lre_rjit_bind_bt_session(const uint8_t *bc_buf, int shift, const void **out_entry,
                             uint8_t *out_sticky_mode, uint64_t out_start_bm[4],
                             uint8_t *out_zbt_flags)
{
    *out_entry = NULL;
    *out_sticky_mode = 0u;
    *out_zbt_flags = 0u;
    memset(out_start_bm, 0, 32);

    size_t body_len = re_body_len(bc_buf), skip = 0;
    const uint8_t *raw_entry = bc_buf + RE_HEADER_LEN;
    int prefix = re_search_prefix_len(raw_entry, body_len);
    const uint8_t *orig_flt = NULL;
    if (prefix == 0) {
        orig_flt = re_start_filter(raw_entry, body_len, &skip);
        if (orig_flt) {
            for (uint32_t c = 0; c < 256u; c++) {
                if (re_start_filter_contains(orig_flt, c))
                    out_start_bm[c >> 6] |= (UINT64_C(1) << (c & 63u));
            }
            /* Mode 1 rejects all >= 256 as well (8-bit); Mode 2 rejects < 256 when bit==0 (16-bit safe) */
            *out_sticky_mode = shift ? 2u : 1u;
        }
    }

    /* AG2: Only sticky/anchored (prefix == 0) regexes bind direct bt_entry; search regexes
     * (prefix != 0, e.g. marked dynamic rules) run through lre_exec's search prefilters/hotness
     * gate without eager 4 KiB REExecContext setup or double rjit_lookup compilation! */
    if (prefix != 0)
        return 0;

    RJitGlobal *rg = rjit_get_tls(1);
    if (unlikely(!rg))
        return 0;
    uint16_t re_flags = (uint16_t)lre_get_flags(bc_buf);
    bool is_u = (re_flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    uint8_t ct = shift ? (is_u ? 2u : 1u) : 0u;
    if (ct != 0u)
        return 0;
    /* Do not bypass literal_hint / trailing_ascii_reject specialized bytecodes via direct bt_entry */
    if ((body_len >= 11 + RE_LITERAL_HINT_SIZE && bc_buf[RE_HEADER_LEN + 11] == REOP_literal_hint &&
         ct <= 1u && re_literal_prefix_len(raw_entry, body_len) == 11) ||
        (ct == 0u && prefix != 0)) {
        /* For search-prefixed regexes, still bind compiled RJIT entry if no literal_hint, except let
         * re_exec_trailing_ascii_reject run through lre_exec if applicable. Wait: re_exec_trailing_ascii_reject
         * only scans long multi-char literals on search regexes; stickyjs-tokens has prefix == 0! */
    }
    if (body_len >= 11 + RE_LITERAL_HINT_SIZE && bc_buf[RE_HEADER_LEN + 11] == REOP_literal_hint &&
        ct <= 1u && re_literal_prefix_len(raw_entry, body_len) == 11)
        return 0;

    uint64_t sig0, sig1;
    rjit_compute_bc_sigs(bc_buf, &sig0, &sig1);
    uint32_t base = rjit_slot_for_bc(bc_buf, ct);

    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        uint8_t st = __atomic_load_n(&cand->state, __ATOMIC_ACQUIRE);
        if (st >= 2 && __atomic_load_n(&cand->bc_buf, __ATOMIC_RELAXED) == bc_buf &&
            cand->cbuf_type == ct && cand->sig0 == sig0 && cand->sig1 == sig1) {
            if (cand->has_sticky_filter == 1u) {
                memcpy(out_start_bm, cand->start_bm, 32);
                *out_sticky_mode = 1u;
            }
            if (st == 2 && cand->fn && (prefix == 0 || ct != 0u)) {
                *out_entry = cand;
                *out_zbt_flags = cand->zbt_flags;
                return 1;
            }
            if (st == 2 && cand->fn && prefix == 0) {
                *out_entry = cand;
                *out_zbt_flags = cand->zbt_flags;
                return 1;
            }
            break;
        }
    }

    /* Warm compile non-search (sticky/anchored, prefix == 0) regexes directly into rg->cache */
    const uint8_t *entry = raw_entry;
    const uint8_t *filter = NULL, *lookahead = NULL;
    bool sticky_filter_checked = false;
    size_t sk2 = 0;
#ifdef FRAME_RE_WIDTH8_ENABLED
    if (ct == 0u && prefix == 0 && body_len >= 13 && entry[0] == REOP_lookahead &&
        (entry[5] == REOP_range || entry[5] == REOP_range32)) {
        filter = re_start_filter(entry, body_len, &sk2);
        if (filter) {
            entry += sk2;
            filter = NULL;
            sticky_filter_checked = true;
        }
    }
#endif
    const uint8_t *bc_end = bc_buf + RE_HEADER_LEN + body_len;
    if (!sticky_filter_checked) {
        const uint8_t *tests = entry + prefix;
        if (body_len > (size_t)prefix && tests[0] == REOP_search_lookahead) {
            unsigned length = re_search_lookahead_size(tests, body_len - prefix, false);
            if (!length)
                return 0;
            lookahead = tests;
            tests += length;
        }
        filter = re_start_filter(tests, bc_end - tests, &sk2);
        if (filter || lookahead)
            entry = tests + sk2;
    }
    if (prefix == 0 && lookahead != NULL)
        return 0;

    REExecContext s_tmp;
    memset(&s_tmp, 0, sizeof(s_tmp));
    s_tmp.is_unicode = is_u;
    s_tmp.capture_count = re_capture_count(bc_buf);
    s_tmp.bytecode_end = bc_end;
    s_tmp.cbuf_type = (int)ct;

    if (ct == 0u) {
        const uint8_t *body_entry =
            (prefix != 0) ? ((filter != NULL || lookahead != NULL) ? entry : (entry + prefix))
                          : entry;
        const uint8_t *eff_flt = (prefix != 0) ? filter : NULL;
        const uint8_t *eff_la = (prefix != 0) ? lookahead : NULL;
        RJitEntryFn fn = rjit_lookup8(&s_tmp, bc_buf, body_entry, prefix != 0, eff_flt, eff_la);
        if (!fn)
            fn = rjit_lookup8(&s_tmp, bc_buf, body_entry, prefix != 0, eff_flt, eff_la);
    }

    for (uint32_t w = 0; w < 4; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        uint8_t st = __atomic_load_n(&cand->state, __ATOMIC_ACQUIRE);
        if (st >= 2 && __atomic_load_n(&cand->bc_buf, __ATOMIC_RELAXED) == bc_buf &&
            cand->cbuf_type == ct && cand->sig0 == sig0 && cand->sig1 == sig1) {
            if (cand->has_sticky_filter == 1u) {
                memcpy(out_start_bm, cand->start_bm, 32);
                *out_sticky_mode = 1u;
            }
            /* Only bypass lre_exec directly when prefix == 0 (sticky/anchored) so search regexes
             * continue to benefit from re_exec_trailing_ascii_reject when applicable. */
            if (st == 2 && cand->fn && prefix == 0) {
                *out_entry = cand;
                *out_zbt_flags = cand->zbt_flags;
                return 1;
            }
            break;
        }
    }
    return 0;
}

int lre_rjit_exec_bt_cached(const void *entry_obj, uint8_t **capture, const uint8_t *cbuf,
                            int cindex, int clen, int shift, void *opaque)
{
    const RJitCacheEntry *e = (const RJitCacheEntry *)entry_obj;
    if (!shift) {
        RJitTLSState *tls = rjit_tls_ptr();
        if (unlikely(tls->busy))
            return rjit_exec_top8_reentrant(e, capture, cbuf, cindex, clen, opaque);
        tls->busy = 1;
        REExecContext *s = &tls->ctx;
        int cap_cnt = e->cap_count;
        s->cbuf = cbuf;
        s->cbuf_end = cbuf + clen;
        s->bytecode_end = e->entry + e->body_len;
        s->cbuf_type = 0;
        s->capture_count = cap_cnt;
        s->is_unicode = (e->flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
        s->interrupt_counter = INTERRUPT_COUNTER_INIT;
        s->opaque = opaque;
        const uint8_t zfl = e->zbt_flags;
        if (!(zfl & 1u)) {
            s->stack_buf = s->static_stack_buf;
            s->stack_size = countof(s->static_stack_buf);
        }
        if (!(zfl & 2u)) {
            if (likely(cap_cnt == 1)) {
                capture[0] = NULL;
                capture[1] = NULL;
            } else {
                memset(capture, 0, (size_t)(cap_cnt * 2) * sizeof(uint8_t *));
            }
        }
        int ret = rjit_invoke_entry(e->fn, s, capture, cbuf + cindex, e->entry, e->lookahead);
        if (unlikely((zfl & 2u) && ret <= 0))
            memset(capture, 0, (size_t)(cap_cnt * 2) * sizeof(uint8_t *));
        if (unlikely(!(zfl & 1u) && s->stack_buf != s->static_stack_buf))
            lre_realloc(opaque, s->stack_buf, 0);
        tls->busy = 0;
        return ret;
    }
    return lre_exec(capture, e->bc_buf, cbuf, cindex, clen, 1, opaque);
}

int lre_rjit_step_zero_bt_session(const LREZeroBtSession *sess, uint8_t **capture, int cindex,
                                  void *opaque)
{
    const RJitCacheEntry *e = (const RJitCacheEntry *)sess->entry_obj;
    const uint8_t *cbuf = sess->cbuf;
    const int clen = sess->clen;
    const uint8_t ct = sess->cbuf_type;

    if (unlikely(e->bc_buf != sess->bc_buf || e->cbuf_type != ct ||
                 __atomic_load_n(&e->state, __ATOMIC_ACQUIRE) != 2 || !e->fn)) {
        LREZeroBtSession refreshed;
        if (unlikely(!lre_rjit_rt_allowed(opaque)) ||
            !lre_rjit_open_zero_bt_session(&refreshed, sess->bc_buf, cbuf, clen, sess->shift))
            return lre_exec(capture, sess->bc_buf, (uint8_t *)cbuf, cindex, clen, sess->shift,
                            opaque);
        e = (const RJitCacheEntry *)refreshed.entry_obj;
    }

    if (e->has_sticky_filter == 1u) {
        if (ct == 0u) {
            if (cindex >= clen || !((e->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL))
                return 0;
        } else {
            const uint16_t *u16_buf = (const uint16_t *)cbuf;
            uint16_t ch16 = (cindex < clen) ? u16_buf[cindex] : 0xFFFFu;
            if (cindex >= clen || ch16 >= 256u || !((e->start_bm[ch16 >> 6] >> (ch16 & 63)) & 1ULL))
                return 0;
        }
    } else if (e->has_sticky_filter == 2u && ct == 0u && cindex >= 0 && (clen - cindex) < 32) {
        while (cindex < clen) {
            uint8_t ch8 = cbuf[cindex];
            if ((e->start_bm[ch8 >> 6] >> (ch8 & 63u)) & 1ULL)
                break;
            cindex++;
        }
        if (cindex >= clen)
            return 0;
    }

    const uint8_t *cptr;
    size_t byte_end;
    if (ct == 0u) {
        cptr = cbuf + cindex;
        byte_end = (size_t)clen;
    } else {
        cptr = cbuf + ((size_t)cindex << 1);
        byte_end = (size_t)clen << 1;
        if (ct == 2u && 0 < cindex && cindex < clen) {
            const uint16_t *p = (const uint16_t *)cptr;
            if (is_lo_surrogate(p[0]) && is_hi_surrogate(p[-1]))
                cptr = (const uint8_t *)(p - 1);
        }
    }

    RJitTLSState *tls = rjit_tls_ptr();
    if (unlikely(tls->busy)) {
        REExecContext s_loc;
        s_loc.cbuf = cbuf;
        s_loc.cbuf_end = cbuf + byte_end;
        s_loc.bytecode_end = e->entry + e->body_len;
        s_loc.cbuf_type = (int)ct;
        s_loc.capture_count = e->cap_count;
        s_loc.is_unicode = sess->is_unicode != 0u;
        s_loc.interrupt_counter = INTERRUPT_COUNTER_INIT;
        s_loc.opaque = opaque;
        return rjit_invoke_entry(e->fn, &s_loc, capture, cptr, e->entry, e->lookahead);
    }

    tls->busy = 1;
    REExecContext *s = &tls->ctx;
    s->cbuf = cbuf;
    s->cbuf_end = cbuf + byte_end;
    s->bytecode_end = e->entry + e->body_len;
    s->cbuf_type = (int)ct;
    s->capture_count = e->cap_count;
    s->is_unicode = sess->is_unicode != 0u;
    s->interrupt_counter = INTERRUPT_COUNTER_INIT;
    s->opaque = opaque;
    int ret = rjit_invoke_entry(e->fn, s, capture, cptr, e->entry, e->lookahead);
    tls->busy = 0;
    return ret;
}

uint64_t lre_rjit_bc_free_gen(void)
{
    return rjit_tls_ptr()->bc_free_gen + __atomic_load_n(&rjit_global_free_gen, __ATOMIC_ACQUIRE);
}

uint64_t lre_rjit_tls_id(void)
{
    RJitTLSState *tls = rjit_tls_ptr();
    if (unlikely(tls->state < 0))
        return 0ULL;
    uint64_t id = tls->tls_inst_id;
    if (unlikely(id == 0ULL)) {
        id = __atomic_fetch_add(&rjit_next_tls_id, 1ULL, __ATOMIC_RELAXED);
        tls->tls_inst_id = id;
    }
    return id;
}

void lre_rjit_note_zbt_exec_shape_hit(int shift, uint32_t caps_filled, int kind_mask)
{
    RJitTLSState *tls = rjit_tls_ptr();
    tls->zbt_exec_shape_hits[shift ? 1 : 0]++;
    tls->zbt_exec_shape_caps += caps_filled;
    if (kind_mask & 1)
        tls->zbt_exec_shape_groups_hits++;
    if (kind_mask & 2)
        tls->zbt_exec_shape_indices_hits++;
    if (kind_mask & 4)
        tls->zbt_exec_shape_match_hits++;
}

#ifdef QJS_TEST_CTOR_CACHE_PROBES
TJIT_EXPORT uint32_t lre_rjit_debug_zbt_exec_shape_count(int kind)
{
    const RJitTLSState *tls = rjit_tls_ptr();
    if (kind < 0)
        return tls->zbt_exec_shape_hits[0] + tls->zbt_exec_shape_hits[1];
    if (kind == 2)
        return tls->zbt_exec_shape_caps;
    if (kind == 3)
        return tls->zbt_exec_shape_groups_hits;
    if (kind == 4)
        return tls->zbt_exec_shape_indices_hits;
    if (kind == 5)
        return tls->zbt_exec_shape_match_hits;
    return tls->zbt_exec_shape_hits[kind ? 1 : 0];
}
#endif

int lre_rjit_exec_zero_bt_once(const LREZeroBtSession *sess, const uint8_t *cbuf, int clen,
                               uint8_t **capture, int cindex, void *opaque)
{
    const RJitCacheEntry *e = (const RJitCacheEntry *)sess->entry_obj;
    const uint8_t ct = sess->cbuf_type;

    if (unlikely(e->bc_buf != sess->bc_buf || e->cbuf_type != ct ||
                 __atomic_load_n(&e->state, __ATOMIC_ACQUIRE) != 2 || !e->fn)) {
        LREZeroBtSession refreshed;
        if (unlikely(!lre_rjit_rt_allowed(opaque)) ||
            !lre_rjit_open_zero_bt_session(&refreshed, sess->bc_buf, cbuf, clen, sess->shift)) {
            int cap2 = (int)sess->cap_count * 2;
            for (int k = 0; k < cap2; k++)
                capture[k] = NULL;
            return lre_exec(capture, sess->bc_buf, (uint8_t *)cbuf, cindex, clen, sess->shift,
                            opaque);
        }
        e = (const RJitCacheEntry *)refreshed.entry_obj;
    }

    if (ct == 2u && 0 < cindex && cindex < clen) {
        const uint16_t *u16_buf = (const uint16_t *)cbuf;
        if (unlikely(is_lo_surrogate(u16_buf[cindex]) && is_hi_surrogate(u16_buf[cindex - 1])))
            cindex--;
    }

    if (e->has_sticky_filter == 1u) {
        if (ct == 0u) {
            if (cindex >= clen || !((e->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL))
                return 0;
        } else {
            const uint16_t *u16_buf = (const uint16_t *)cbuf;
            uint16_t ch16 = (cindex < clen) ? u16_buf[cindex] : 0xFFFFu;
            if (cindex >= clen || ch16 >= 256u || !((e->start_bm[ch16 >> 6] >> (ch16 & 63)) & 1ULL))
                return 0;
        }
    } else if (e->has_sticky_filter == 2u && ct == 0u && cindex >= 0 && (clen - cindex) < 32) {
        while (cindex < clen) {
            uint8_t ch8 = cbuf[cindex];
            if ((e->start_bm[ch8 >> 6] >> (ch8 & 63u)) & 1ULL)
                break;
            cindex++;
        }
        if (cindex >= clen)
            return 0;
    }

    if (!(e->zbt_flags & 2u))
        memset(capture, 0, (size_t)(e->cap_count * 2u) * sizeof(uint8_t *));

    const uint8_t *cptr = (ct == 0u) ? (cbuf + cindex) : (cbuf + ((size_t)cindex << 1));
    size_t byte_end = (ct == 0u) ? (size_t)clen : ((size_t)clen << 1);

    RJitTLSState *tls = rjit_tls_ptr();
    if (unlikely(tls->busy)) {
        REExecContext s_loc;
        s_loc.cbuf = cbuf;
        s_loc.cbuf_end = cbuf + byte_end;
        s_loc.bytecode_end = e->entry + e->body_len;
        s_loc.cbuf_type = (int)ct;
        s_loc.capture_count = e->cap_count;
        s_loc.is_unicode = sess->is_unicode != 0u;
        s_loc.interrupt_counter = INTERRUPT_COUNTER_INIT;
        s_loc.opaque = opaque;
        return rjit_invoke_entry(e->fn, &s_loc, capture, cptr, e->entry, e->lookahead);
    }

    tls->busy = 1;
    REExecContext *s = &tls->ctx;
    s->cbuf = cbuf;
    s->cbuf_end = cbuf + byte_end;
    s->bytecode_end = e->entry + e->body_len;
    s->cbuf_type = (int)ct;
    s->capture_count = e->cap_count;
    s->is_unicode = sess->is_unicode != 0u;
    s->interrupt_counter = INTERRUPT_COUNTER_INIT;
    s->opaque = opaque;
    int ret = rjit_invoke_entry(e->fn, s, capture, cptr, e->entry, e->lookahead);
    tls->busy = 0;
    return ret;
}

void lre_rjit_note_zbt_test_search_hit(int shift, int kind)
{
    RJitTLSState *tls = rjit_tls_ptr();
    tls->zbt_test_search_hits[shift ? 1 : 0]++;
    if (kind == 0)
        tls->zbt_test_hits++;
    else if (kind == 1)
        tls->zbt_search_hits++;
    else if (kind == 2)
        tls->zbt_bool_fusion_hits++;
}

#ifdef QJS_TEST_CTOR_CACHE_PROBES
TJIT_EXPORT uint32_t lre_rjit_debug_zbt_test_search_count(int kind)
{
    const RJitTLSState *tls = rjit_tls_ptr();
    if (kind < 0)
        return tls->zbt_test_search_hits[0] + tls->zbt_test_search_hits[1];
    if (kind == 2)
        return tls->zbt_test_hits;
    if (kind == 3)
        return tls->zbt_search_hits;
    if (kind == 4)
        return tls->zbt_bool_fusion_hits;
    if (kind == 5)
        return tls->zbt_la_compile_cnt;
    return tls->zbt_test_search_hits[kind ? 1 : 0];
}
#endif

int lre_rjit_exec_zero_bt_scalar(const LREZeroBtSession *sess, const uint8_t *cbuf, int clen,
                                 int cindex, int *out_start, int *out_end, void *opaque)
{
    const RJitCacheEntry *e = (const RJitCacheEntry *)sess->entry_obj;
    const uint8_t ct = sess->cbuf_type;
    uint8_t *scratch_cap[80];

    if (unlikely(e->bc_buf != sess->bc_buf || e->cbuf_type != ct ||
                 __atomic_load_n(&e->state, __ATOMIC_ACQUIRE) != 2 || !e->fn)) {
        LREZeroBtSession refreshed;
        if (unlikely(!lre_rjit_rt_allowed(opaque)) ||
            !lre_rjit_open_zero_bt_session(&refreshed, sess->bc_buf, cbuf, clen, sess->shift)) {
            int alloc_cnt = lre_get_alloc_count(sess->bc_buf);
            if (unlikely(alloc_cnt > (int)countof(scratch_cap)))
                return LRE_RET_MEMORY_ERROR;
            memset(scratch_cap, 0, (size_t)alloc_cnt * sizeof(uint8_t *));
            int rc = lre_exec(scratch_cap, sess->bc_buf, (uint8_t *)cbuf, cindex, clen, sess->shift,
                              opaque);
            if (rc == 1) {
                *out_start = (int)((scratch_cap[0] - cbuf) >> sess->shift);
                *out_end = (int)((scratch_cap[1] - cbuf) >> sess->shift);
            }
            return rc;
        }
        e = (const RJitCacheEntry *)refreshed.entry_obj;
    }

    if (ct == 2u && 0 < cindex && cindex < clen) {
        const uint16_t *u16_buf = (const uint16_t *)cbuf;
        if (unlikely(is_lo_surrogate(u16_buf[cindex]) && is_hi_surrogate(u16_buf[cindex - 1])))
            cindex--;
    }

    if (e->has_sticky_filter == 1u) {
        if (ct == 0u) {
            if (cindex >= clen || !((e->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL))
                return 0;
        } else {
            const uint16_t *u16_buf = (const uint16_t *)cbuf;
            uint16_t ch16 = (cindex < clen) ? u16_buf[cindex] : 0xFFFFu;
            if (cindex >= clen || ch16 >= 256u || !((e->start_bm[ch16 >> 6] >> (ch16 & 63)) & 1ULL))
                return 0;
        }
    } else if (e->has_sticky_filter == 2u && ct == 0u && cindex >= 0 && (clen - cindex) < 32) {
        while (cindex < clen) {
            uint8_t ch8 = cbuf[cindex];
            if ((e->start_bm[ch8 >> 6] >> (ch8 & 63u)) & 1ULL)
                break;
            cindex++;
        }
        if (cindex >= clen)
            return 0;
    }

    const uint8_t *cptr = (ct == 0u) ? (cbuf + cindex) : (cbuf + ((size_t)cindex << 1));
    size_t byte_end = (ct == 0u) ? (size_t)clen : ((size_t)clen << 1);
    scratch_cap[0] = (uint8_t *)cptr;
    scratch_cap[1] = (uint8_t *)cptr;

    RJitTLSState *tls = rjit_tls_ptr();
    int ret;
    if (unlikely(tls->busy)) {
        REExecContext s_loc;
        s_loc.cbuf = cbuf;
        s_loc.cbuf_end = cbuf + byte_end;
        s_loc.bytecode_end = e->entry + e->body_len;
        s_loc.cbuf_type = (int)ct;
        s_loc.capture_count = e->cap_count;
        s_loc.is_unicode = sess->is_unicode != 0u;
        s_loc.interrupt_counter = INTERRUPT_COUNTER_INIT;
        s_loc.opaque = opaque;
        ret = rjit_invoke_entry(e->fn, &s_loc, scratch_cap, cptr, e->entry, e->lookahead);
    } else {
        tls->busy = 1;
        REExecContext *s = &tls->ctx;
        s->cbuf = cbuf;
        s->cbuf_end = cbuf + byte_end;
        s->bytecode_end = e->entry + e->body_len;
        s->cbuf_type = (int)ct;
        s->capture_count = e->cap_count;
        s->is_unicode = sess->is_unicode != 0u;
        s->interrupt_counter = INTERRUPT_COUNTER_INIT;
        s->opaque = opaque;
        ret = rjit_invoke_entry(e->fn, s, scratch_cap, cptr, e->entry, e->lookahead);
        tls->busy = 0;
    }

    if (ret == 1) {
        int sh = (ct == 0u) ? 0 : 1;
        *out_start = (int)((scratch_cap[0] - cbuf) >> sh);
        *out_end = (int)((scratch_cap[1] - cbuf) >> sh);
    }
    return ret;
}

typedef struct LREGeneralRjitSession {
    const void *entry_obj;
    const uint8_t *bc_buf;
    void *exec_ctx;
    const uint8_t *cbuf;
    int clen;
    uint8_t cbuf_type;
    uint8_t cap_count;
    uint8_t zbt_flags;
    uint8_t took_tls;
} LREGeneralRjitSession;

int lre_rjit_open_general_session(LREGeneralRjitSession *gs, const uint8_t *bc_buf,
                                  const uint8_t *cbuf, int clen, int shift, void *opaque)
{
    if (unlikely(!lre_rjit_rt_allowed(opaque)))
        return 0;
    RJitGlobal *rg = rjit_get_tls(1);
    RJitTLSState *tls = rjit_tls_ptr();
    if (unlikely(!rg || tls->busy))
        return 0;
    uint16_t re_flags = (uint16_t)lre_get_flags(bc_buf);
    bool is_u = (re_flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    uint8_t ct = shift ? (is_u ? 2u : 1u) : 0u;
    if (ct != 0u)
        return 0;
    uint64_t sig0, sig1;
    rjit_compute_bc_sigs(bc_buf, &sig0, &sig1);
    uint32_t base = rjit_slot_for_bc(bc_buf, ct);
    const RJitCacheEntry *e = NULL;
    for (uint32_t w = 0; w < 4u; w++) {
        RJitCacheEntry *cand = &rg->cache[(base + w) & RJIT_CACHE_MASK];
        uint8_t st = __atomic_load_n(&cand->state, __ATOMIC_ACQUIRE);
        if (st >= 2u && __atomic_load_n(&cand->bc_buf, __ATOMIC_RELAXED) == bc_buf &&
            cand->cbuf_type == ct && likely(cand->sig0 == sig0 && cand->sig1 == sig1)) {
            if (st != 2u || !cand->fn)
                return 0;
            e = cand;
            break;
        }
    }
    if (!e)
        return 0;
    tls->busy = 1;
    REExecContext *s = &tls->ctx;
    size_t byte_end = (ct == 0u) ? (size_t)clen : ((size_t)clen << 1);
    s->cbuf = cbuf;
    s->cbuf_end = cbuf + byte_end;
    s->bytecode_end = e->entry + e->body_len;
    s->cbuf_type = (int)ct;
    s->capture_count = e->cap_count;
    s->is_unicode = is_u;
    s->opaque = opaque;
    if (!(e->zbt_flags & 1u)) {
        s->stack_buf = s->static_stack_buf;
        s->stack_size = countof(s->static_stack_buf);
    }
    gs->entry_obj = e;
    gs->bc_buf = bc_buf;
    gs->exec_ctx = s;
    gs->cbuf = cbuf;
    gs->clen = clen;
    gs->cbuf_type = ct;
    gs->cap_count = e->cap_count;
    gs->zbt_flags = e->zbt_flags;
    gs->took_tls = 1u;
    return 1;
}

int lre_rjit_step_general_session(LREGeneralRjitSession *gs, uint8_t **capture, int cindex)
{
    const RJitCacheEntry *e = (const RJitCacheEntry *)gs->entry_obj;
    REExecContext *s = (REExecContext *)gs->exec_ctx;
    const uint8_t *cbuf = gs->cbuf;
    const int clen = gs->clen;
    const uint8_t ct = gs->cbuf_type;
    if (unlikely(e->bc_buf != gs->bc_buf || e->cbuf_type != ct ||
                 __atomic_load_n(&e->state, __ATOMIC_ACQUIRE) != 2u || !e->fn))
        return lre_exec(capture, gs->bc_buf, cbuf, cindex, clen, ct ? 1 : 0, s->opaque);
    if (e->has_sticky_filter == 1u) {
        if (ct == 0u) {
            if (cindex >= clen || !((e->start_bm[cbuf[cindex] >> 6] >> (cbuf[cindex] & 63)) & 1ULL))
                return 0;
        } else {
            const uint16_t *u16_buf = (const uint16_t *)cbuf;
            uint16_t ch16 = (cindex < clen) ? u16_buf[cindex] : 0xFFFFu;
            if (cindex >= clen || ch16 >= 256u || !((e->start_bm[ch16 >> 6] >> (ch16 & 63)) & 1ULL))
                return 0;
        }
    } else if (e->has_sticky_filter == 2u && ct == 0u && cindex >= 0 && (clen - cindex) < 32) {
        while (cindex < clen) {
            uint8_t ch8 = cbuf[cindex];
            if ((e->start_bm[ch8 >> 6] >> (ch8 & 63u)) & 1ULL)
                break;
            cindex++;
        }
        if (cindex >= clen)
            return 0;
    }
    if (!(gs->zbt_flags & 2u)) {
        if (likely(gs->cap_count == 1u)) {
            capture[0] = NULL;
            capture[1] = NULL;
        } else {
            memset(capture, 0, (size_t)(gs->cap_count * 2u) * sizeof(uint8_t *));
        }
    }
    const uint8_t *cptr = (ct == 0u) ? (cbuf + cindex) : (cbuf + ((size_t)cindex << 1));
    s->interrupt_counter = INTERRUPT_COUNTER_INIT;
    int ret = rjit_invoke_entry(e->fn, s, capture, cptr, e->entry, e->lookahead);
    if (unlikely((gs->zbt_flags & 2u) && ret <= 0))
        memset(capture, 0, (size_t)(gs->cap_count * 2u) * sizeof(uint8_t *));
    return ret;
}

void lre_rjit_close_general_session(LREGeneralRjitSession *gs)
{
    REExecContext *s = (REExecContext *)gs->exec_ctx;
    if (s) {
        if (!(gs->zbt_flags & 1u) && unlikely(s->stack_buf != s->static_stack_buf)) {
            lre_realloc(s->opaque, s->stack_buf, 0);
            s->stack_buf = s->static_stack_buf;
        }
        gs->exec_ctx = NULL;
    }
    if (gs->took_tls) {
        rjit_tls_ptr()->busy = 0;
        gs->took_tls = 0;
    }
}

#ifdef QJS_RJIT_UNDEF_X86_64
#undef __x86_64__
#undef QJS_RJIT_UNDEF_X86_64
#endif

#endif /* QJS_RJIT_ARCH_OK */
