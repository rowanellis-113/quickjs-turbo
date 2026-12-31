/* QuickJS-Turbo TJIT Submodule: Runtime State, W^X Code Publishing & Object/Closure Pools */
#include "src/common/internal/interpreter-env.h"

static inline int tjit_ptr_in_arena_res(const TJitRuntime *jrt, const uint8_t *p)
{
#ifdef __aarch64__
    const size_t max_rel_span = (120ULL << 20);
#else
    const size_t max_rel_span = (1ULL << 30);
#endif
    if (!jrt || !jrt->arena_res_base || jrt->arena_res_size > max_rel_span)
        return 0;
    if (p < jrt->arena_res_base || p >= jrt->arena_res_base + jrt->arena_res_size)
        return 0;
    if ((jrt->chunks && !jrt->chunks->is_subslice) ||
        (jrt->tier1_chunks && !jrt->tier1_chunks->is_subslice))
        return 0;
    if (jrt->arena_res_used + (size_t)TJIT_CHUNK_SIZE > jrt->arena_t1_top)
        return 0;
    return 1;
}

#ifdef __x86_64__
static inline void x_call_stub(TJitBuf *b, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub)) {
        x_call_rel32_ext(b, (uint64_t)(uintptr_t)stub);
    } else {
        x_mov_ri64(b, X_RAX, (uint64_t)(uintptr_t)stub);
        x_call_reg(b, X_RAX);
    }
}

static inline void x_call_stub_r11(TJitBuf *b, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub)) {
        x_call_rel32_ext(b, (uint64_t)(uintptr_t)stub);
    } else {
        x_mov_ri64(b, X_R11, (uint64_t)(uintptr_t)stub);
        x_call_reg(b, X_R11);
    }
}

static inline void x_jmp_stub(TJitBuf *b, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub)) {
        x_jmp_rel32_ext(b, (uint64_t)(uintptr_t)stub);
    } else {
        x_mov_ri64(b, X_RAX, (uint64_t)(uintptr_t)stub);
        x_jmp_reg(b, X_RAX);
    }
}

#endif /* __x86_64__ */

static uint8_t *tjit_arena_publish_buf_ex(TJitRuntime *jrt, const TJitBuf *b, int is_temp_t1)
{
    size_t len = b->len;
    size_t aligned_len = (len + 15u) & ~(size_t)15u;
    TJitChunk *ch = is_temp_t1 ? jrt->tier1_chunks : jrt->chunks;
    if (!ch || ch->used + aligned_len > ch->size) {
        TJitChunk *reused = NULL;
        if (is_temp_t1 && jrt->tier1_chunks) {
            TJitChunk **pp = &jrt->tier1_chunks;
            while (*pp) {
                TJitChunk *cand = *pp;
                if (cand->used == 0 && aligned_len <= cand->size) {
                    *pp = cand->next;
                    cand->next = jrt->tier1_chunks;
                    jrt->tier1_chunks = cand;
                    reused = cand;
                    break;
                }
                pp = &cand->next;
            }
        }
        ch = reused ? reused : tjit_arena_new_chunk_ex(jrt, aligned_len, is_temp_t1);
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
            if (!tjit_arch_patch_ext_rel32(dst, p->disp_off, p->target_addr)) {
                size_t clean_end =
                    (dst_off + aligned_len < ch->rx_end) ? (dst_off + aligned_len) : ch->rx_end;
                if (clean_end > dst_off)
                    tjit_arch_fill_trap(dst, clean_end - dst_off);
                tjit_wx_rollback(ch, page_lo, page_hi);
                return NULL;
            }
        }
    }
    size_t fill_end = (page_hi > ch->rx_end) ? (page_hi - dst_off) : aligned_len;
    if (fill_end > len)
        tjit_arch_fill_trap(dst + len, fill_end - len);
    if (tjit_wx_end_write_rx(jrt, ch, page_lo, page_hi) != 0)
        return NULL;
    ch->used += aligned_len;
    if (page_hi > ch->rx_end)
        ch->rx_end = page_hi;
    tjit_arch_flush_icache(dst, fill_end);
    ch->is_exec = 1;
    return dst;
}

#if defined(_WIN32) && defined(__x86_64__)
/* Single C-to-JIT ABI entry trampoline on Windows 64-bit:
 * Preserves callee-saved RDI, RSI, and XMM6..XMM15 once at the C boundary so all
 * compiled functions and internal JIT-to-JIT stubs keep compact internal register conventions.
 * Signature: void abi_enter_tramp(const uint8_t *code [RCX], TJitState *st [RDX]) */
static uint8_t *tjit_ensure_abi_enter_tramp(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->abi_enter_tramp)
        return jrt->abi_enter_tramp;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    x_arch_entry(c);
    x_push(c, X_RBP);
    x_mov_rr(c, X_RBP, X_RSP);
    x_push(c, X_RDI);
    x_push(c, X_RSI);
    /* Entry RSP%16==8; +3 pushes (24B) => RSP%16==0; -96B => RSP%16==0 before CALL.
     * Baseline/Tier-2 JIT allocates at most XMM6..XMM11 (XMM12..XMM15 are never modified). */
    x_sub64_ri(c, X_RSP, 96);
    for (int xr = 6; xr <= 11; xr++)
        x_movdqu_mr(c, X_RSP, (xr - 6) * 16, xr);
    x_mov_rr(c, X_RAX, X_RCX);
    x_mov_rr(c, X_RDI, X_RDX);
    x_call_reg(c, X_RAX);
    for (int xr = 6; xr <= 11; xr++)
        x_movdqu_rm(c, xr, X_RSP, (xr - 6) * 16);
    x_add64_ri(c, X_RSP, 96);
    x_pop(c, X_RSI);
    x_pop(c, X_RDI);
    x_pop(c, X_RBP);
    x_ret(c);
    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->abi_enter_tramp = tjit_arena_publish_buf_ex(jrt, &buf, 0);
    tb_free(&buf);
    return jrt->abi_enter_tramp;
}
#endif

static inline uint8_t *tjit_arena_publish_stub(TJitRuntime *jrt, const TJitBuf *b, const char *name)
{
    uint8_t *rx = tjit_arena_publish_buf_ex(jrt, b, 0);
    if (rx && jrt && jrt->perf_map_fp && name) {
        fprintf((FILE *)jrt->perf_map_fp, "%llx %x tjit_stub:%s\n",
                (unsigned long long)(uintptr_t)rx, b->len, name);
        fflush((FILE *)jrt->perf_map_fp);
    }
    return rx;
}

_Static_assert(sizeof(JSValue) == 16 && offsetof(JSValue, tag) == 8, "TJIT requires 16B JSValue");
_Static_assert(JS_TAG_INT == 0 && JS_TAG_BOOL == 1 && JS_TAG_OBJECT == -1 && JS_TAG_FIRST < 0,
               "TJIT tag sign/value invariant");
_Static_assert(JS_TAG_STRING == -7 && JS_TAG_STRING_ROPE == -6 && JS_ATOM_TAG_INT == (1U << 31),
               "TJIT string tag & atom tag invariant");
#define TJIT_RC_OFF                                                                                \
    ((int32_t)offsetof(JSMallocBlockHeader, ref_count) -                                           \
     (int32_t)offsetof(JSMallocBlockHeader, user_data))
_Static_assert(sizeof(((JSMallocBlockHeader *)0)->ref_count) == 4, "TJIT 32-bit ref_count");

/* ---- Runtime init / teardown ---- */
extern int qjs_turbo_default_jit_disabled(void);

static inline bool tjit_env_explicitly_disabled(void)
{
    int def = qjs_turbo_default_jit_disabled();
    if (def == 1)
        return true;
    if (def == 0)
        return qjs_internal_interp_frame_disabled() != 0;
    const char *env = getenv("QJS_BASELINE_JIT");
    if (env && (env[0] == '0' || env[0] == 'n' || env[0] == 'N' || env[0] == 'f' || env[0] == 'F'))
        return true;
    if (qjs_internal_interp_frame_disabled())
        return true;
    return false;
}

static TJitRuntime *tjit_ensure_runtime_ex(JSRuntime *rt, bool ignore_default)
{
    if (rt->tjit_rt)
        return rt->tjit_rt;
    if (!ignore_default && tjit_env_explicitly_disabled())
        return NULL;
    if (*(((unsigned char *)(rt)) + offsetof(JSRuntime, current_stack_frame) - 1) == 2)
        return NULL;
#if defined(__GLIBC__) && !defined(QJS_TJIT_ASAN_ACTIVE)
    {
        static int s_tjit_mallopt_done = 0;
        if (!__atomic_exchange_n(&s_tjit_mallopt_done, 1, __ATOMIC_RELAXED)) {
            /* AF1: 4 MiB virtual top pad + 32 MiB trim threshold halves sysmalloc/sbrk
             * (__default_morecore) syscalls on 4..12 MiB cyclic nursery waves while untouched
             * top-pad pages stay purely virtual (0.00 MiB physical Peak RSS delta on small heaps). */
            mallopt(M_TOP_PAD, 4 * 1024 * 1024);
            mallopt(M_TRIM_THRESHOLD, 32 * 1024 * 1024);
        }
    }
#endif
    TJitRuntime *jrt = (TJitRuntime *)calloc(1, sizeof(TJitRuntime));
    if (!jrt)
        return NULL;
    jrt->max_bytes = TJIT_DEFAULT_MAX_BYTES;
    jrt->bc_free_epoch = 1;
    jrt->threshold = 16; /* fast tier-up for hot loops & benchmarks */
    jrt->enabled = 1;
    const char *th = getenv("QJS_BASELINE_JIT_THRESHOLD");
    if (th && th[0]) {
        int v = atoi(th);
        if (v >= 1 && v <= 65535) {
            jrt->threshold = (uint32_t)v;
            jrt->threshold_custom = 1;
        }
    }
    const char *vb = getenv("QJS_BASELINE_JIT_VERBOSE");
    jrt->verbose = (vb && vb[0] == '1') ? 1 : 0;
    {
        const char *gcs = getenv("QJS_JIT_GC_STRESS");
        if (gcs && gcs[0] == '1')
            JS_SetGCThreshold(rt, 0);
    }
    const char *pm_path = getenv("QJS_JIT_PERF_MAP_PATH");
    const char *pm_en = getenv("QJS_JIT_PERF_MAP");
    if ((pm_path && pm_path[0]) || (pm_en && pm_en[0] == '1')) {
        char map_fn[256];
        const char *tmp_dir = getenv("TMPDIR");
#ifdef __ANDROID__
        const char *def_tmp = (tmp_dir && tmp_dir[0]) ? tmp_dir : "/data/local/tmp";
#else
        const char *def_tmp = (tmp_dir && tmp_dir[0]) ? tmp_dir : "/tmp";
#endif
        if (pm_path && pm_path[0])
            snprintf(map_fn, sizeof(map_fn), "%s", pm_path);
        else
            snprintf(map_fn, sizeof(map_fn), "%s/perf-%d.map", def_tmp, (int)getpid());
        jrt->perf_map_fp = fopen(map_fn, "a");
    }
    jrt->owner_rt = rt;
    memset(jrt->prop_bkt_by_size_idx, 0xFF, sizeof(jrt->prop_bkt_by_size_idx));
    for (uint32_t mb = 0; mb < 6u; mb++)
        jrt->med_fsize_by_bkt[mb] =
            (uint16_t)(((1024u << mb) - (uint32_t)sizeof(JSMallocBlockHeader)) +
                       (uint32_t)MALLOC_OVERHEAD);
    for (uint32_t si = 0; si < JS_ARENA_BLOCK_SIZE_COUNT && si < 32u; si++) {
        uint32_t bsz = (uint32_t)arena_block_sizes[si];
        uint32_t ubytes = bsz - (uint32_t)sizeof(JSMallocBlockHeader);
        jrt->arena_bsize_by_idx[si] = (uint16_t)bsz;
        jrt->arena_fsize_by_idx[si] = (uint16_t)(ubytes + (uint32_t)MALLOC_OVERHEAD);
        uint32_t pslots = ubytes / (uint32_t)sizeof(JSProperty);
        uint32_t vslots = ubytes / (uint32_t)sizeof(JSValue);
        jrt->prop_slots_by_size_idx[si] = (pslots > 255u) ? 255u : (uint8_t)pslots;
        jrt->val_slots_by_size_idx[si] = (vslots > 255u) ? 255u : (uint8_t)vslots;
        if (pslots >= 28u)
            jrt->prop_bkt_by_size_idx[si] = 4u;
        else if (pslots >= 16u)
            jrt->prop_bkt_by_size_idx[si] = 3u;
        else if (pslots >= 8u)
            jrt->prop_bkt_by_size_idx[si] = 2u;
        else if (pslots >= 4u)
            jrt->prop_bkt_by_size_idx[si] = 1u;
        else if (pslots >= 2u)
            jrt->prop_bkt_by_size_idx[si] = 0u;
    }
#ifdef QJS_PROPERTY_IC
    jrt->prop_ic_epoch_ptr = &rt->property_ic_epoch;
#endif
    rt->tjit_rt = jrt;
    return jrt;
}

static inline TJitRuntime *tjit_ensure_runtime(JSRuntime *rt)
{
    return tjit_ensure_runtime_ex(rt, false);
}

static void tjit_invalidate_regexp_bc(JSRuntime *rt, const uint8_t *bc_buf)
{
    extern void lre_rjit_invalidate_ex(const uint8_t *bc_buf, int cross_thread);
    extern uint64_t lre_rjit_tls_id(void);
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    int cross = 1;
    if (likely(jrt != NULL)) {
        uint64_t tid = lre_rjit_tls_id();
        if (unlikely(tid != 0ULL && jrt->rjit_owner_tls_id != tid)) {
            if (jrt->rjit_owner_tls_id == 0ULL)
                jrt->rjit_owner_tls_id = tid;
            else
                jrt->rjit_migrated = 1u;
        }
        cross = (jrt->rjit_migrated != 0u);
    }
    lre_rjit_invalidate_ex(bc_buf, cross);
}

static void tjit_on_runtime_init(JSRuntime *rt)
{
    if (!tjit_env_explicitly_disabled()) {
        TJitRuntime *jrt = tjit_ensure_runtime(rt);
        if (jrt && jrt->rjit_owner_tls_id == 0ULL) {
            extern uint64_t lre_rjit_tls_id(void);
            jrt->rjit_owner_tls_id = lre_rjit_tls_id();
        }
    }
}

#define TJIT_BC_FRAME_KIND(b)                                                                      \
    (((unsigned char *)(b))[offsetof(JSFunctionBytecode, byte_code_buf) - 1])

static __maybe_unused void tjit_begin_compile_pic_deps(TJitRuntime *jrt, JSFunctionBytecode *b)
{
    if (jrt) {
        jrt->cur_compiling_bc = (void *)b;
        jrt->cur_inl_pic_cnt = 0;
        jrt->cur_inl_pic_overflow = 0;
    }
}

static __maybe_unused void tjit_end_compile_pic_deps(TJitRuntime *jrt)
{
    if (jrt) {
        jrt->cur_compiling_bc = NULL;
        jrt->cur_inl_pic_cnt = 0;
        jrt->cur_inl_pic_overflow = 0;
    }
}

static __maybe_unused void tjit_finalize_compile_pic_deps(TJitRuntime *jrt, TJitCode *jc)
{
    if (!jrt)
        return;
    if (jc) {
        if (jrt->cur_inl_pic_overflow) {
            jc->inl_pic_bc_cnt = 0xFFFFu;
        } else if (jrt->cur_inl_pic_cnt > 0 && !jc->inl_pic_bcs) {
            void **deps = (void **)malloc((size_t)jrt->cur_inl_pic_cnt * sizeof(void *));
            if (deps) {
                memcpy(deps, jrt->cur_inl_pic_bcs, (size_t)jrt->cur_inl_pic_cnt * sizeof(void *));
                jc->inl_pic_bcs = deps;
                jc->inl_pic_bc_cnt = jrt->cur_inl_pic_cnt;
            } else {
                jc->inl_pic_bc_cnt = 0xFFFFu;
            }
        }
    }
    tjit_end_compile_pic_deps(jrt);
}

static __maybe_unused void tjit_record_compile_pic_dep(JSRuntime *rt, JSFunctionBytecode *dep_b)
{
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (!jrt || !jrt->cur_compiling_bc || !dep_b || (void *)dep_b == jrt->cur_compiling_bc)
        return;
    for (uint16_t i = 0; i < jrt->cur_inl_pic_cnt; i++) {
        if (jrt->cur_inl_pic_bcs[i] == (void *)dep_b)
            return;
    }
    if (jrt->cur_inl_pic_cnt < 64u)
        jrt->cur_inl_pic_bcs[jrt->cur_inl_pic_cnt++] = (void *)dep_b;
    else
        jrt->cur_inl_pic_overflow = 1;
}

static inline void tjit_bind_code(JSFunctionBytecode *b, TJitCode *jc)
{
    TJitRuntime *jrt = (b && b->realm && b->realm->rt) ? b->realm->rt->tjit_rt : NULL;
    unsigned char cur_fk = TJIT_BC_FRAME_KIND(b);
    jc->orig_frame_kind =
        (cur_fk == 0x80u && b->tjit_code) ? b->tjit_code->orig_frame_kind : cur_fk;
    if (b->tjit_code && b->tjit_code != jc) {
        TJitCode *old_jc = b->tjit_code;
        if (jrt && (old_jc->prev_code || old_jc->next_code || jrt->code_list == old_jc)) {
            if (old_jc->prev_code)
                old_jc->prev_code->next_code = old_jc->next_code;
            else
                jrt->code_list = old_jc->next_code;
            if (old_jc->next_code)
                old_jc->next_code->prev_code = old_jc->prev_code;
            old_jc->prev_code = old_jc->next_code = NULL;
        }
    }
    jc->owner_bc = (void *)b;
    if (jrt && !(jc->prev_code || jc->next_code || jrt->code_list == jc)) {
        jc->prev_code = NULL;
        jc->next_code = jrt->code_list;
        if (jrt->code_list)
            jrt->code_list->prev_code = jc;
        jrt->code_list = jc;
    }
    b->tjit_code = jc;
    if (b->func_kind == JS_FUNC_NORMAL && !jc->disabled && (jc->flags & TJIT_FLAG_FAST_CALL) &&
        !((jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) && !(jc->flags & TJIT_FLAG_HAS_LOOP)) &&
        !(!(jc->flags & TJIT_FLAG_HAS_LOOP) &&
          (jc->bytecode_len <= 4u || (!(jc->flags & TJIT_FLAG_HAS_FCLOSURE) && b->var_count == 0 &&
                                      jc->bytecode_len <= 6u)))) {
        TJIT_BC_FRAME_KIND(b) = 0x80u;
    } else if (TJIT_BC_FRAME_KIND(b) == 0x80u) {
        TJIT_BC_FRAME_KIND(b) = jc->orig_frame_kind;
    }
}

static inline void tjit_sync_code_call_entries(TJitRuntime *jrt, TJitCode *jc)
{
    if (!jrt || !jc)
        return;
    if (jc->disabled) {
        jc->dcs_lane_idx = 5;
        jc->pcs_lane_idx = 3;
        if (jrt->dcs_lanes[5]) {
            jc->fast_call_entry = jrt->dcs_lanes[5];
            jc->direct_entry = jrt->dcs_lanes[5];
            jc->direct_borrow_entry = jrt->dcs_lanes[5];
        }
        if (jrt->pcs_lanes[3])
            jc->proto_call_entry = jrt->pcs_lanes[3];
        return;
    }
    uint8_t *fe = NULL;
    if (jc->folded_entry_off > 0u && jc->entry != NULL)
        fe = jc->entry + jc->folded_entry_off;
    else if (jc->folded_bkt >= 1u && jc->folded_bkt <= 4u && jc->body_entry_off > 0u)
        fe = jrt->folded_prologues[jc->folded_bkt - 1u];
    int use_tramp = (jc->tier2_countdown > 0u);
    uint8_t *base_fce = fe ? fe : jrt->dcs_lanes[jc->dcs_lane_idx];
    jc->fast_call_entry = (use_tramp && jrt->dcs_t2_cd_tramp) ? jrt->dcs_t2_cd_tramp : base_fce;
    jc->proto_call_entry = (use_tramp && jrt->pcs_t2_cd_tramp) ? jrt->pcs_t2_cd_tramp
                                                               : jrt->pcs_lanes[jc->pcs_lane_idx];
    uint8_t *de = jc->fast_call_entry;
    if (!use_tramp && !fe) {
        const JSFunctionBytecode *ob = (const JSFunctionBytecode *)jc->owner_bc;
        int lc = ob ? tjit_code_lc_lane_idx(ob, jc) : -1;
        if (lc >= 0 && jrt->light_call_lanes[lc])
            de = jrt->light_call_lanes[lc];
    }
    jc->direct_entry = de ? de : jrt->dcs_lanes[5];
    jc->direct_borrow_entry = ((jc->flags & TJIT_FLAG_BORROW_DCS) != 0u && jc->direct_entry != NULL)
                                  ? jc->direct_entry
                                  : (jrt->dcs_bmat_tramp ? jrt->dcs_bmat_tramp : jrt->dcs_lanes[5]);
}

static inline void tjit_unbind_code_frame_kind(JSFunctionBytecode *b, TJitCode *jc)
{
    if (TJIT_BC_FRAME_KIND(b) == 0x80u)
        TJIT_BC_FRAME_KIND(b) = jc->orig_frame_kind;
    jc->folded_entry_off = 0;
    jc->folded_bkt = 0;
    jc->dcs_lane_idx = 5;
    jc->pcs_lane_idx = 3;
    if (b && b->realm && b->realm->rt && b->realm->rt->tjit_rt) {
        TJitRuntime *jrt_u = b->realm->rt->tjit_rt;
        if (jrt_u->dcs_lanes[5]) {
            jc->fast_call_entry = jrt_u->dcs_lanes[5];
            jc->direct_entry = jrt_u->dcs_lanes[5];
            jc->direct_borrow_entry = jrt_u->dcs_lanes[5];
        }
        if (jrt_u->pcs_lanes[3])
            jc->proto_call_entry = jrt_u->pcs_lanes[3];
    }
}

typedef struct TJitInlinePropHdr {
    uint32_t allocation_bytes;
    uint32_t property_capacity;
} TJitInlinePropHdr;

static inline size_t tjit_obj_inline_tail_bytes(const JSObject *p)
{
    if (!(p->turbo_obj_flags & 64u))
        return 0;
    if ((p->class_id == JS_CLASS_BYTECODE_FUNCTION || p->class_id == JS_CLASS_ASYNC_FUNCTION) &&
        p->u.func.function_bytecode)
        return (size_t)p->u.func.function_bytecode->closure_var_count * sizeof(JSVarRef *);
    if (p->class_id == JS_CLASS_ARRAY_ITERATOR || p->class_id == JS_CLASS_STRING_ITERATOR)
        return sizeof(JSArrayIteratorData);
    return 0;
}

static inline int tjit_obj_inline_prop_current(const JSObject *p)
{
    if (!(p->turbo_obj_flags & 32u))
        return 0;
    size_t tail_b = tjit_obj_inline_tail_bytes(p);
    size_t off = (sizeof(JSObject) + tail_b + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
    return (const uint8_t *)p->prop == (const uint8_t *)p + off;
}

static inline size_t tjit_obj_prop_usable_bytes(JSRuntime *rt, const JSObject *p)
{
    if (!p->prop)
        return 0;
    if (p->turbo_obj_flags & 32u) {
        size_t tail_b = tjit_obj_inline_tail_bytes(p);
        size_t off = (sizeof(JSObject) + tail_b + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
        const TJitInlinePropHdr *hdr =
            (const TJitInlinePropHdr *)((const uint8_t *)p + off - sizeof(TJitInlinePropHdr));
        if ((const uint8_t *)p->prop == (const uint8_t *)hdr + sizeof(TJitInlinePropHdr))
            return (size_t)hdr->property_capacity * sizeof(JSProperty);
    }
    return js_arena_usable_size(rt, p->prop);
}

static __attribute__((noinline)) JSProperty *tjit_realloc_obj_prop(JSContext *ctx, JSObject *p,
                                                                   size_t need)
{
    if (p->turbo_obj_flags & 32u) {
        size_t tail_b = tjit_obj_inline_tail_bytes(p);
        size_t off = (sizeof(JSObject) + tail_b + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
        TJitInlinePropHdr *hdr =
            (TJitInlinePropHdr *)((uint8_t *)p + off - sizeof(TJitInlinePropHdr));
        if ((uint8_t *)p->prop == (uint8_t *)hdr + sizeof(TJitInlinePropHdr)) {
            if (need <= (size_t)hdr->property_capacity * sizeof(JSProperty))
                return p->prop;
            JSProperty *np = (JSProperty *)js_malloc(ctx, need);
            if (!np)
                return NULL;
            memcpy(np, p->prop, (size_t)hdr->property_capacity * sizeof(JSProperty));
            return np;
        }
    }
    return (JSProperty *)js_realloc(ctx, p->prop, need);
}

static void tjit_free_single_code(JSRuntime *rt, TJitCode *jc)
{
    if (rt->tjit_rt && (jc->prev_code || jc->next_code || rt->tjit_rt->code_list == jc)) {
        if (jc->prev_code)
            jc->prev_code->next_code = jc->next_code;
        else
            rt->tjit_rt->code_list = jc->next_code;
        if (jc->next_code)
            jc->next_code->prev_code = jc->prev_code;
        jc->prev_code = jc->next_code = NULL;
    }
#ifdef QJS_PROPERTY_IC
    if (jc->obj_sites) {
        TJitObjLitSite *sites = (TJitObjLitSite *)jc->obj_sites;
        for (uint32_t i = 0; i < jc->obj_site_cnt; i++) {
            if (sites[i].shape) {
                js_property_ic_release_cached_shape(rt, sites[i].shape);
                sites[i].shape = NULL;
            }
        }
        free(sites);
        jc->obj_sites = NULL;
    }
#else
    (void)rt;
#endif
    if (jc->coro_inst_shape) {
        JSShape *cis = (JSShape *)jc->coro_inst_shape;
        jc->coro_inst_shape = NULL;
        jc->coro_fn_shape = NULL;
        jc->coro_inst_proto = NULL;
        js_free_shape(rt, cis);
    }
    if (jc->resume_tab) {
        free(jc->resume_tab);
        jc->resume_tab = NULL;
    }
    if (jc->inl_calls) {
        free(jc->inl_calls);
        jc->inl_calls = NULL;
    }
    if (jc->inl_pic_bcs) {
        free(jc->inl_pic_bcs);
        jc->inl_pic_bcs = NULL;
    }
    jc->inl_pic_bc_cnt = 0;
    jc->owner_bc = NULL;
    free(jc);
}

static inline int tjit_code_uses_pic_owner(const TJitCode *jc, const JSFunctionBytecode *owner)
{
    if (!jc || !owner)
        return 0;
    if (jc->inl_pic_bc_cnt == 0xFFFFu)
        return 1;
    for (uint16_t i = 0; i < jc->inl_pic_bc_cnt; i++) {
        if (jc->inl_pic_bcs[i] == (const void *)owner)
            return 1;
    }
    return 0;
}

static inline int tjit_bc_on_active_stack(JSRuntime *rt, const JSFunctionBytecode *b)
{
    for (JSStackFrame *sf = rt->current_stack_frame; sf; sf = sf->prev_frame) {
        if (JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
            JSObject *fn = JS_VALUE_GET_OBJ(sf->cur_func);
            if (js_class_has_bytecode(fn->class_id) && fn->u.func.function_bytecode == b)
                return 1;
        }
    }
    return 0;
}

static void tjit_detach_and_retire_or_free_code(JSRuntime *rt, JSFunctionBytecode *b, TJitCode *jc,
                                                int free_now)
{
    TJitRuntime *jrt = rt->tjit_rt;
    if (b && b->tjit_code == jc) {
        tjit_unbind_code_frame_kind(b, jc);
        b->tjit_code = NULL;
        if (b->tjit_hotness != UINT32_MAX)
            b->tjit_hotness = 0;
    }
    if (jrt) {
        jrt->bc_free_epoch++;
        memset(jrt->ctor_bc_cache, 0, sizeof(jrt->ctor_bc_cache));
    }
    if (free_now) {
        tjit_free_single_code(rt, jc);
    } else if (jrt) {
        if (jc->prev_code || jc->next_code || jrt->code_list == jc) {
            if (jc->prev_code)
                jc->prev_code->next_code = jc->next_code;
            else
                jrt->code_list = jc->next_code;
            if (jc->next_code)
                jc->next_code->prev_code = jc->prev_code;
            jc->prev_code = jc->next_code = NULL;
        }
        jc->next_retired = jrt->retired_code_list;
        jrt->retired_code_list = jc;
    }
}

static __maybe_unused int tjit_is_pic_owner_active_inlined(JSRuntime *rt,
                                                           const JSFunctionBytecode *owner)
{
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (!jrt || !owner || !rt->current_stack_frame)
        return 0;
    for (JSStackFrame *sf = rt->current_stack_frame; sf; sf = sf->prev_frame) {
        if (JS_VALUE_GET_TAG(sf->cur_func) != JS_TAG_OBJECT)
            continue;
        JSObject *fn = JS_VALUE_GET_OBJ(sf->cur_func);
        if (!js_class_has_bytecode(fn->class_id))
            continue;
        JSFunctionBytecode *fb = fn->u.func.function_bytecode;
        if (!fb)
            continue;
        if (fb->tjit_code && tjit_code_uses_pic_owner(fb->tjit_code, owner))
            return 1;
        for (TJitCode *rjc = jrt->retired_code_list; rjc; rjc = rjc->next_retired) {
            if (rjc->owner_bc == (const void *)fb && tjit_code_uses_pic_owner(rjc, owner))
                return 1;
        }
    }
    return 0;
}

static __maybe_unused void tjit_on_property_ic_purged(JSRuntime *rt, JSFunctionBytecode *owner)
{
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (!jrt || !owner)
        return;
    int free_now =
        (rt->current_stack_frame == NULL && !rt->in_free && rt->gc_phase == JS_GC_PHASE_NONE);
    if (owner->tjit_code)
        tjit_detach_and_retire_or_free_code(rt, owner, owner->tjit_code, free_now);
    for (TJitCode *jc = jrt->code_list, *next; jc; jc = next) {
        next = jc->next_code;
        if (!tjit_code_uses_pic_owner(jc, owner))
            continue;
        JSFunctionBytecode *cb = (JSFunctionBytecode *)jc->owner_bc;
        if (cb && tjit_bc_on_active_stack(rt, cb))
            continue;
        tjit_detach_and_retire_or_free_code(rt, cb, jc, free_now);
    }
}

#ifdef QJS_PROPERTY_IC
static __maybe_unused void *tjit_pre_property_ic_purge(JSRuntime *rt)
{
    if (!rt || !rt->tjit_rt || !rt->property_ic_list)
        return NULL;
    JSPropertyIC *saved_head = NULL;
    JSPropertyIC *ic = rt->property_ic_list;
    while (ic) {
        JSPropertyIC *next = ic->next;
        JSFunctionBytecode *owner = ic->owner;
        if (rt->current_stack_frame != NULL) {
            if (tjit_bc_on_active_stack(rt, owner)) {
                ic = next;
                continue;
            }
            if (tjit_is_pic_owner_active_inlined(rt, owner)) {
                if (ic->prev)
                    ic->prev->next = ic->next;
                else
                    rt->property_ic_list = ic->next;
                if (ic->next)
                    ic->next->prev = ic->prev;
                ic->prev = NULL;
                ic->next = saved_head;
                if (saved_head)
                    saved_head->prev = ic;
                saved_head = ic;
                ic = next;
                continue;
            }
        }
        tjit_on_property_ic_purged(rt, owner);
        ic = next;
    }
    return saved_head;
}

static __maybe_unused void tjit_post_property_ic_purge(JSRuntime *rt, void *saved_ptr)
{
    JSPropertyIC *saved = (JSPropertyIC *)saved_ptr;
    if (!rt || !saved)
        return;
    JSPropertyIC *tail = saved;
    while (tail->next)
        tail = tail->next;
    tail->next = rt->property_ic_list;
    if (rt->property_ic_list)
        rt->property_ic_list->prev = tail;
    saved->prev = NULL;
    rt->property_ic_list = saved;
}
#else
static __maybe_unused void *tjit_pre_property_ic_purge(JSRuntime *rt)
{
    (void)rt;
    return NULL;
}
static __maybe_unused void tjit_post_property_ic_purge(JSRuntime *rt, void *s)
{
    (void)rt;
    (void)s;
}
#endif

static void tjit_on_bytecode_free(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (b->cpool && b->cpool_count > 0) {
        for (int i = 0; i < b->cpool_count; i++) {
            JSValue cv = b->cpool[i];
            if (JS_VALUE_GET_TAG(cv) == JS_TAG_STRING) {
                JSString *cs = JS_VALUE_GET_STRING(cv);
                if (cs && JS_REF_COUNT(cs) <= 1 && !cs->is_wide_char && cs->len >= 8)
                    tjit_invalidate_regexp_bc(rt, str8(cs));
            }
        }
    }
    TJitRuntime *jrt = rt->tjit_rt;
    if (jrt) {
        jrt->bc_free_epoch++;
        memset(jrt->ctor_bc_cache, 0, sizeof(jrt->ctor_bc_cache));
        if (jrt->ctor_pool) {
            TJitCtorCache *cp = (TJitCtorCache *)jrt->ctor_pool;
            for (uint32_t ci = 0; ci < jrt->ctor_pool_next; ci++) {
                if (cp[ci].bp_cb == b) {
                    for (uint32_t w = 0; w < cp[ci].final_cnt; w++) {
                        if (cp[ci].final_shapes[w]) {
                            JSShape *fs = cp[ci].final_shapes[w];
                            cp[ci].final_shapes[w] = NULL;
                            js_free_shape(rt, fs);
                        }
                        if (cp[ci].empty_shapes[w]) {
                            JSShape *es = cp[ci].empty_shapes[w];
                            cp[ci].empty_shapes[w] = NULL;
                            js_free_shape(rt, es);
                        }
                        cp[ci].final_protos[w] = NULL;
                        cp[ci].final_nt_shapes[w] = NULL;
                    }
                    cp[ci].bp_cb = NULL;
                    cp[ci].bp_complete = 0;
                    cp[ci].final_cnt = 0;
                    cp[ci].final_epoch = 0;
                    cp[ci].bp_ext_shape = NULL;
                    memset(cp[ci].bp_arg_shapes, 0, sizeof(cp[ci].bp_arg_shapes));
                    if (cp[ci].bp_state == 1)
                        cp[ci].bp_state = -1;
                }
                if (cp[ci].wrap_cb == b) {
                    cp[ci].wrap_cb = NULL;
                    cp[ci].init_epoch = 0;
                    cp[ci].proto_shape = NULL;
                    cp[ci].init_fn_shape = NULL;
                    cp[ci].fproto_shape = NULL;
                    cp[ci].cached_apply_fn = NULL;
                }
            }
        }
        for (TJitClosSiteChunk *cc = (TJitClosSiteChunk *)jrt->clos_site_chunks; cc;
             cc = cc->next) {
            for (uint32_t i = 0; i < cc->used; i++) {
                if (cc->sites[i].owner_b == (void *)b || cc->sites[i].ccb == (void *)b) {
                    cc->sites[i].owner_b = NULL;
                    cc->sites[i].ccb = NULL;
                }
            }
        }
        for (TJitCode *rjc = jrt->retired_code_list; rjc; rjc = rjc->next_retired) {
            if (rjc->owner_bc == (void *)b)
                rjc->owner_bc = NULL;
            if (rjc->inl_pic_bcs && rjc->inl_pic_bc_cnt != 0xFFFFu) {
                for (uint16_t i = 0; i < rjc->inl_pic_bc_cnt; i++) {
                    if (rjc->inl_pic_bcs[i] == (void *)b)
                        rjc->inl_pic_bcs[i] = NULL;
                }
            }
        }
        for (TJitCode *jc = jrt->code_list, *next; jc; jc = next) {
            next = jc->next_code;
            if (jc->owner_bc == (void *)b || !tjit_code_uses_pic_owner(jc, b))
                continue;
            JSFunctionBytecode *cb = (JSFunctionBytecode *)jc->owner_bc;
            if (cb && !tjit_bc_on_active_stack(rt, cb))
                tjit_detach_and_retire_or_free_code(rt, cb, jc, 0);
        }
    }
    if (b->tjit_code) {
        TJitCode *jc = b->tjit_code;
        tjit_unbind_code_frame_kind(b, jc);
        b->tjit_code = NULL;
        tjit_free_single_code(rt, jc);
    }
}

static int tjit_is_enabled_rt(JSRuntime *rt)
{
    return rt->tjit_rt && rt->tjit_rt->enabled;
}

#define TJIT_MEGA_CACHE_BITS 15
#define TJIT_MEGA_CACHE_SIZE (1u << TJIT_MEGA_CACHE_BITS)
#define TJIT_MEGA_MISS_TAG 0x7fffffff
#define TJIT_MEGA_EXC_TAG 0x7ffffffe
#define TJIT_MEGA_KIND_PROTO 0xFFFEu
#define TJIT_MEGA_KIND_UNSET 0xFFFFu

typedef struct TJitMegaEntry {
    JSShape *shape;    /*  0..7 : receiver->shape (js_dup_shape-pinned when prs_off4 >= 0xFFFE) */
    uint64_t epoch;    /*  8..15: rt->property_ic_epoch for PROTO/UNSET */
    JSObject *holder;  /* 16..23: proto JSObject* for PROTO, NULL for OWN/UNSET */
    uint32_t atom;     /* 24..27: JSAtom */
    uint16_t slot;     /* 28..29: prop slot */
    uint16_t prs_off4; /* 30..31: (&prs[slot]-sh)>>2 for OWN; 0xFFFE=PROTO, 0xFFFF=UNSET */
} TJitMegaEntry;
_Static_assert(sizeof(TJitMegaEntry) == 32, "TJitMegaEntry 32B");

#define TJIT_MEGA_TRANS_BITS 13
#define TJIT_MEGA_TRANS_SIZE (1u << TJIT_MEGA_TRANS_BITS)

typedef struct TJitMegaTransEntry {
    void *old_shape;
    void *new_shape;
    uint64_t epoch;
    uint32_t atom;
    uint16_t slot;
    uint16_t new_size;
} TJitMegaTransEntry;
_Static_assert(sizeof(TJitMegaTransEntry) == 32, "TJitMegaTransEntry 32B");

#define TJIT_ISTR_CACHE_BITS 11
#define TJIT_ISTR_CACHE_SIZE (1u << TJIT_ISTR_CACHE_BITS)
#define TJIT_ISTR_SLOT_UNSET 0xFFFFFFFEu
#define TJIT_ISTR_SLOT_PROTO 0xFFFFFFFFu
typedef struct TJitIStrPropEntry {
    JSShape *shape;
    JSString *str;
    uint32_t atom;
    uint32_t slot;
    union {
        struct {
            uint32_t hash_mask;
            uint32_t pad;
        };
        uint64_t mega_epoch;
    };
} TJitIStrPropEntry;
_Static_assert(sizeof(TJitIStrPropEntry) == 32, "TJitIStrPropEntry 32B");

#define TJIT_BRIC_POOL_MAX 32768u
typedef struct TJitBracketICSite {
    JSShape
        *proto_shape; /*  0..7 : receiver->shape for PROTO/UNSET (JS_IC_MEGA_CACHED + mega_epoch) */
    JSObject *holder; /*  8..15: prototype holder for PROTO, NULL for UNSET */
    uint64_t mega_epoch; /* 16..23: rt->property_ic_mega_epoch */
    uint16_t own_slot;   /* 24..25: learned own slot (0xFFFF = uninitialized) */
    uint16_t proto_slot; /* 26..27: prototype slot (0xFFFF = UNSET) */
    uint32_t atom;       /* 28..31: constant JSAtom */
} TJitBracketICSite;
_Static_assert(sizeof(TJitBracketICSite) == 32, "TJitBracketICSite 32B");

static inline TJitBracketICSite *tjit_alloc_bric_site(TJitRuntime *jrt, uint32_t atom)
{
    if (!jrt)
        return NULL;
    if (!jrt->bric_pool) {
        jrt->bric_pool = calloc(TJIT_BRIC_POOL_MAX, sizeof(TJitBracketICSite));
        if (!jrt->bric_pool)
            return NULL;
    }
    if (jrt->bric_pool_next >= TJIT_BRIC_POOL_MAX)
        return NULL;
    TJitBracketICSite *s = &((TJitBracketICSite *)jrt->bric_pool)[jrt->bric_pool_next++];
    s->own_slot = 0xFFFFu;
    s->proto_slot = 0xFFFFu;
    s->atom = atom;
    return s;
}

static inline TJitIStrPropEntry *tjit_ensure_istr_cache(TJitRuntime *jrt)
{
    if (!jrt->istr_cache)
        jrt->istr_cache = calloc(TJIT_ISTR_CACHE_SIZE, sizeof(TJitIStrPropEntry));
    return (TJitIStrPropEntry *)jrt->istr_cache;
}

#define TJIT_SK_CACHE_BITS 13
#define TJIT_SK_CACHE_SIZE (1u << TJIT_SK_CACHE_BITS)
#define TJIT_SK_INLINE_MAX 32u

typedef struct TJitStrKeyEntry {
    JSShape *shape;                        /*  0..7  */
    JSShape *pinned_shape;                 /*  8..15 */
    uint64_t epoch;                        /* 16..23 */
    uint32_t hash;                         /* 24..27 */
    uint32_t atom;                         /* 28..31 */
    uint32_t slot;                         /* 32..35 */
    uint16_t len;                          /* 36..37 */
    uint16_t has_inline_key;               /* 38..39 */
    uint32_t neg_prop_cnt;                 /* 40..43 */
    uint8_t key_bytes[TJIT_SK_INLINE_MAX]; /* 44..75 */
    uint32_t neg_del_cnt;                  /* 76..79 */
} TJitStrKeyEntry;
_Static_assert(sizeof(TJitStrKeyEntry) == 80, "TJitStrKeyEntry 80B");

static inline TJitMegaTransEntry *tjit_ensure_mega_trans_cache(TJitRuntime *jrt)
{
    if (!jrt->mega_trans_cache)
        jrt->mega_trans_cache = calloc(TJIT_MEGA_TRANS_SIZE, sizeof(TJitMegaTransEntry));
    return (TJitMegaTransEntry *)jrt->mega_trans_cache;
}

static inline TJitStrKeyEntry *tjit_ensure_sk_cache(TJitRuntime *jrt)
{
    if (!jrt->sk_cache)
        jrt->sk_cache = calloc(TJIT_SK_CACHE_SIZE, sizeof(TJitStrKeyEntry));
    return (TJitStrKeyEntry *)jrt->sk_cache;
}

static inline void tjit_record_mega_trans(JSRuntime *rt, TJitRuntime *jrt, JSShape *old_sh,
                                          JSShape *new_sh, uint32_t atom)
{
    uint64_t ep = rt->property_ic_epoch;
    if (!jrt || !ep || rt->malloc_state.malloc_limit != 0 || rt->in_free ||
        rt->gc_phase != JS_GC_PHASE_NONE || !old_sh->is_hashed || !new_sh->is_hashed ||
        (old_sh->proto && rt->class_array[old_sh->proto->class_id].finalizer != NULL) ||
        new_sh->prop_count != old_sh->prop_count + 1 || old_sh->prop_count > 65534 ||
        new_sh->prop_size > 65535)
        return;
    TJitMegaTransEntry *tc = tjit_ensure_mega_trans_cache(jrt);
    if (!tc)
        return;
    uint32_t idx =
        (uint32_t)((((uintptr_t)old_sh >> 5) ^ (atom * 0x9e3779b1u)) & (TJIT_MEGA_TRANS_SIZE - 1u));
    TJitMegaTransEntry *e = &tc[idx];
    JSShape *prev_os = (JSShape *)e->old_shape;
    JSShape *prev_ns = (JSShape *)e->new_shape;
    e->old_shape = js_dup_shape(old_sh);
    e->new_shape = js_dup_shape(new_sh);
    e->epoch = ep;
    e->atom = atom;
    e->slot = (uint16_t)old_sh->prop_count;
    e->new_size = (uint16_t)new_sh->prop_size;
    if (prev_os) {
        js_free_shape(rt, prev_os);
        js_free_shape(rt, prev_ns);
    }
}

void qjs_tjit_invalidate_norm_shape(JSRuntime *rt, JSShape *sh)
{
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (jrt && jrt->norm_sh_cache[TJIT_NORM_SH_SLOT(sh)] == (void *)sh)
        jrt->norm_sh_cache[TJIT_NORM_SH_SLOT(sh)] = NULL;
}

void qjs_tjit_clear_norm_shapes(JSRuntime *rt)
{
    if (rt && rt->tjit_rt)
        memset(rt->tjit_rt->norm_sh_cache, 0, sizeof(rt->tjit_rt->norm_sh_cache));
}

void qjs_tjit_invalidate_elided_args(JSContext *ctx, JSObject *p)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (likely(!jrt || !jrt->has_elided_args_code))
        return;
    if (p->class_id != JS_CLASS_OBJECT)
        return;
    int is_oproto = (!p->shape || p->shape->proto == NULL ||
                     (JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) &&
                      p == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])));
    if (!is_oproto)
        return;
    int any_left = 0;
    for (TJitCode *jc = jrt->code_list, *next; jc; jc = next) {
        next = jc->next_code;
        if (!(jc->flags & TJIT_FLAG_ELIDED_ARGS))
            continue;
        JSFunctionBytecode *cb = (JSFunctionBytecode *)jc->owner_bc;
        if (cb && cb->realm && JS_IsObject(cb->realm->class_proto[JS_CLASS_OBJECT]) &&
            JS_VALUE_GET_OBJ(cb->realm->class_proto[JS_CLASS_OBJECT]) != p) {
            any_left = 1;
            continue;
        }
        jc->disabled = 1;
        tjit_sync_code_call_entries(jrt, jc);
        if (cb)
            tjit_detach_and_retire_or_free_code(rt, cb, jc, 0);
    }
    if (!any_left)
        jrt->has_elided_args_code = 0;
}

static inline void tjit_zero_and_discard(void *ptr, size_t bytes)
{
    if (!ptr || bytes == 0)
        return;
#if (defined(__linux__) || defined(__ANDROID__)) && !defined(QJS_TJIT_ASAN_ACTIVE)
    size_t psz = tjit_os_page_size();
    uintptr_t start = (uintptr_t)ptr;
    uintptr_t end = start + bytes;
    uintptr_t p_lo = (start + psz - 1u) & ~(uintptr_t)(psz - 1u);
    uintptr_t p_hi = end & ~(uintptr_t)(psz - 1u);
    if (p_hi > p_lo && madvise((void *)p_lo, (size_t)(p_hi - p_lo), MADV_DONTNEED) == 0) {
        if (p_lo > start)
            memset((void *)start, 0, (size_t)(p_lo - start));
        if (end > p_hi)
            memset((void *)p_hi, 0, (size_t)(end - p_hi));
        return;
    }
#elif defined(__APPLE__) && !defined(QJS_TJIT_ASAN_ACTIVE)
    memset(ptr, 0, bytes);
    size_t psz = tjit_os_page_size();
    uintptr_t start = (uintptr_t)ptr;
    uintptr_t end = start + bytes;
    uintptr_t p_lo = (start + psz - 1u) & ~(uintptr_t)(psz - 1u);
    uintptr_t p_hi = end & ~(uintptr_t)(psz - 1u);
    if (p_hi > p_lo)
        (void)madvise((void *)p_lo, (size_t)(p_hi - p_lo), MADV_FREE);
    return;
#endif
    memset(ptr, 0, bytes);
}

static void tjit_reclaim_dead_tier1_chunks(JSRuntime *rt, TJitRuntime *jrt)
{
    if (!jrt || rt->current_stack_frame != NULL || rt->gc_phase != JS_GC_PHASE_NONE)
        return;
    while (jrt->retired_code_list) {
        TJitCode *rjc = jrt->retired_code_list;
        jrt->retired_code_list = rjc->next_retired;
        rjc->next_retired = NULL;
        tjit_free_single_code(rt, rjc);
    }
    for (TJitChunk *ch = jrt->tier1_chunks; ch; ch = ch->next) {
        if (ch->used == 0)
            continue;
        int has_live = 0;
        const uint8_t *lo = ch->base;
        const uint8_t *hi = ch->base + ch->size;
        for (TJitCode *jc = jrt->code_list; jc; jc = jc->next_code) {
            if (jc->entry >= lo && jc->entry < hi) {
                has_live = 1;
                break;
            }
        }
        if (has_live)
            continue;
#if defined(_WIN32)
        if (ch->rx_end > 0)
            (void)VirtualFree(ch->base, ch->rx_end, MEM_DECOMMIT);
#elif defined(TJIT_DARWIN_MAP_JIT)
        if (ch->rx_end > 0) {
#ifdef MADV_FREE_REUSABLE
            (void)madvise(ch->base, ch->rx_end, MADV_FREE_REUSABLE);
#else
            (void)madvise(ch->base, ch->rx_end, MADV_FREE);
#endif
        }
#elif defined(__APPLE__)
        if (ch->rx_end > 0) {
            /* XNU vm_map_reusable_pages requires VM_PROT_WRITE; transition RX -> RW ->
             * MADV_FREE_REUSABLE -> PROT_NONE so there is never a W+X window and EINVAL is avoided. */
            (void)mprotect(ch->base, ch->rx_end, PROT_READ | PROT_WRITE);
#ifdef MADV_FREE_REUSABLE
            (void)madvise(ch->base, ch->rx_end, MADV_FREE_REUSABLE);
#else
            (void)madvise(ch->base, ch->rx_end, MADV_FREE);
#endif
            (void)mprotect(ch->base, ch->rx_end, PROT_NONE);
        }
#else
        if (ch->rx_end > 0) {
            (void)mprotect(ch->base, ch->rx_end, PROT_NONE);
            (void)madvise(ch->base, ch->rx_end, MADV_DONTNEED);
        }
#endif
        ch->used = 0;
        ch->rx_end = 0;
        ch->is_exec = 0;
    }
    /* Fixed-point collapse: release non-subslice empty chunks and unwind all
     * contiguous empty subslice chunks from arena_t1_top regardless of MRU order. */
    int progressed;
    do {
        progressed = 0;
        TJitChunk **pp = &jrt->tier1_chunks;
        while (*pp) {
            TJitChunk *ch = *pp;
            if (ch->used != 0) {
                pp = &ch->next;
                continue;
            }
            if (!ch->is_subslice) {
                *pp = ch->next;
                if (jrt->total_bytes >= ch->size)
                    jrt->total_bytes -= ch->size;
                else
                    jrt->total_bytes = 0;
#if defined(_WIN32)
                VirtualFree(ch->base, 0, MEM_RELEASE);
#else
                munmap(ch->base, ch->size);
#endif
                free(ch);
                progressed = 1;
                continue;
            }
            if (jrt->arena_res_base && ch->base == jrt->arena_res_base + jrt->arena_t1_top) {
                *pp = ch->next;
                jrt->arena_t1_top += ch->size;
                if (jrt->total_bytes >= ch->size)
                    jrt->total_bytes -= ch->size;
                else
                    jrt->total_bytes = 0;
                free(ch);
                progressed = 1;
                continue;
            }
            pp = &ch->next;
        }
    } while (progressed);
}

static void tjit_flush_pools(JSRuntime *rt)
{
    if (rt->gc_phase != JS_GC_PHASE_NONE)
        return;
    if (rt->fast_pools && rt->fast_pools->iter_result_shape) {
        JSShape *ish = rt->fast_pools->iter_result_shape;
        rt->fast_pools->iter_result_shape = NULL;
        js_free_shape(rt, ish);
    }
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt)
        return;
    js_hybrid_flush_med_pools(rt);
    memset(jrt->norm_sh_cache, 0, sizeof(jrt->norm_sh_cache));
    if (jrt->io_pool) {
        TJitInstanceOfCache *ioc = (TJitInstanceOfCache *)jrt->io_pool;
        for (uint32_t i = 0; i < jrt->io_pool_next; i++) {
            JSShape *rs = ioc[i].rhs_shape;
            JSShape *cs = ioc[i].custom_holder_shape;
            memset(&ioc[i], 0, sizeof(ioc[i]));
            if (rs)
                js_free_shape(rt, rs);
            if (cs)
                js_free_shape(rt, cs);
        }
    }
#ifdef QJS_PROPERTY_IC
    for (int rpass = 0; rpass < 2; rpass++) {
        for (TJitCode *jc = (rpass == 0 ? jrt->code_list : jrt->retired_code_list); jc;
             jc = (rpass == 0 ? jc->next_code : jc->next_retired)) {
            if (jc->coro_inst_shape) {
                JSShape *cis = (JSShape *)jc->coro_inst_shape;
                jc->coro_inst_shape = NULL;
                jc->coro_fn_shape = NULL;
                jc->coro_inst_proto = NULL;
                js_free_shape(rt, cis);
            }
            if (jc->obj_sites) {
                TJitObjLitSite *sites = (TJitObjLitSite *)jc->obj_sites;
                for (uint32_t i = 0; i < jc->obj_site_cnt; i++) {
                    if (sites[i].shape) {
                        JSShape *osh = sites[i].shape;
                        sites[i].shape = NULL;
                        js_property_ic_release_cached_shape(rt, osh);
                    }
                }
            }
        }
    }
#endif
    if (jrt->mega_trans_cache) {
        TJitMegaTransEntry *tc = (TJitMegaTransEntry *)jrt->mega_trans_cache;
        for (uint32_t i = 0; i < TJIT_MEGA_TRANS_SIZE; i++) {
            if (tc[i].old_shape) {
                JSShape *os = (JSShape *)tc[i].old_shape;
                JSShape *ns = (JSShape *)tc[i].new_shape;
                tc[i].old_shape = NULL;
                tc[i].new_shape = NULL;
                js_free_shape(rt, os);
                js_free_shape(rt, ns);
            }
        }
        tjit_zero_and_discard(jrt->mega_trans_cache,
                              TJIT_MEGA_TRANS_SIZE * sizeof(TJitMegaTransEntry));
    }
    if (jrt->istr_cache)
        tjit_zero_and_discard(jrt->istr_cache, TJIT_ISTR_CACHE_SIZE * sizeof(TJitIStrPropEntry));
    jrt->ap_fast_sh = NULL;
    jrt->ap_pop_fn = NULL;
    jrt->ap_push_fn = NULL;
    if (jrt->sk_cache) {
        TJitStrKeyEntry *sk = (TJitStrKeyEntry *)jrt->sk_cache;
        int free_table = (rt->current_stack_frame == NULL);
        if (free_table)
            jrt->sk_cache = NULL;
        for (uint32_t i = 0; i < TJIT_SK_CACHE_SIZE; i++) {
            if (sk[i].pinned_shape) {
                JSShape *ps = sk[i].pinned_shape;
                sk[i].pinned_shape = NULL;
                js_free_shape(rt, ps);
            }
        }
        if (free_table)
            free(sk);
        else
            tjit_zero_and_discard(sk, TJIT_SK_CACHE_SIZE * sizeof(TJitStrKeyEntry));
    }
    if (jrt->mega_cache)
        tjit_zero_and_discard(jrt->mega_cache, TJIT_MEGA_CACHE_SIZE * sizeof(TJitMegaEntry));
    if (jrt->bric_pool) {
        TJitBracketICSite *bp = (TJitBracketICSite *)jrt->bric_pool;
        for (uint32_t i = 0; i < jrt->bric_pool_next; i++) {
            bp[i].proto_shape = NULL;
            bp[i].holder = NULL;
            bp[i].mega_epoch = 0;
        }
    }
    jrt->ta_proto_ctx = NULL;
    jrt->ta_proto_epoch = 0;
    if (jrt->ctor_pool) {
        void **cp_raw = (void **)jrt->ctor_pool;
        (void)cp_raw;
        extern void tjit_flush_ctor_final_shapes(JSRuntime * rt, TJitRuntime * jrt);
        tjit_flush_ctor_final_shapes(rt, jrt);
    }
    for (int b = 0; b < 5; b++) {
        if (jrt->obj_pool_ext[b]) {
            while (jrt->obj_pool_ext_n[b] > 0) {
                JSObject *p = (JSObject *)jrt->obj_pool_ext[b][--jrt->obj_pool_ext_n[b]];
                TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
                if (!tjit_obj_inline_prop_current(p))
                    js_free_rt(rt, p->prop);
                js_free_rt(rt, p);
            }
            free(jrt->obj_pool_ext[b]);
            jrt->obj_pool_ext[b] = NULL;
        }
        while (jrt->obj_pool_n[b] > 0) {
            JSObject *p = (JSObject *)jrt->obj_pool[b][--jrt->obj_pool_n[b]];
            TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
            if (!tjit_obj_inline_prop_current(p))
                js_free_rt(rt, p->prop);
            js_free_rt(rt, p);
        }
    }
    for (uint32_t sb = 0; sb < 4u; sb++) {
        size_t sbytes = get_shape_size(4u << sb, 4u << sb);
        (void)sbytes;
        while (jrt->shape_pool_n[sb] > 0) {
            void *sp = jrt->shape_pool[sb][--jrt->shape_pool_n[sb]];
            TJIT_ASAN_UNPOISON(sp, sbytes);
            js_free_rt(rt, sp);
        }
    }
    while (jrt->prom_obj_pool_n > 0)
        js_free_rt(rt, jrt->prom_obj_pool[--jrt->prom_obj_pool_n]);
    while (jrt->prom_data_pool_n > 0)
        js_free_rt(rt, jrt->prom_data_pool[--jrt->prom_data_pool_n]);
    while (jrt->prom_fndata_pool_n > 0)
        js_free_rt(rt, jrt->prom_fndata_pool[--jrt->prom_fndata_pool_n]);
    while (jrt->prom_sr_pool_n > 0)
        js_free_rt(rt, jrt->prom_sr_pool[--jrt->prom_sr_pool_n]);
    while (jrt->gen_data_pool_n > 0)
        js_free_rt(rt, jrt->gen_data_pool[--jrt->gen_data_pool_n]);
    while (jrt->agen_data_pool_n > 0)
        js_free_rt(rt, jrt->agen_data_pool[--jrt->agen_data_pool_n]);
    while (jrt->prom_react_pool_n > 0) {
        void *rp_d = jrt->prom_react_pool[--jrt->prom_react_pool_n];
        TJIT_ASAN_UNPOISON(rp_d, 64);
        js_free_rt(rt, rp_d);
    }
    while (jrt->job2_pool_n > 0)
        js_free_rt(rt, jrt->job2_pool[--jrt->job2_pool_n]);
    for (int cb = 0; cb < 2; cb++) {
        while (jrt->coro_buf_pool_n[cb] > 0)
            js_free_rt(rt, jrt->coro_buf_pool[cb][--jrt->coro_buf_pool_n[cb]]);
    }
    while (jrt->afunc_data_pool_n > 0)
        js_free_rt(rt, jrt->afunc_data_pool[--jrt->afunc_data_pool_n]);
    while (jrt->re_res_pool_n > 0) {
        JSObject *rp = (JSObject *)jrt->re_res_pool[--jrt->re_res_pool_n];
        js_free_rt(rt, rp->u.array.u.values);
        if (!tjit_obj_inline_prop_current(rp))
            js_free_rt(rt, rp->prop);
        js_free_rt(rt, rp);
    }
    if (jrt->json_str_cache) {
        TJitJsonStrShapeSlot *jsc = (TJitJsonStrShapeSlot *)jrt->json_str_cache;
        for (uint32_t i = 0; i < 64u; i++) {
            if (jsc[i].sh) {
                JSShape *s_sh = jsc[i].sh;
                jsc[i].sh = NULL;
                js_free_shape(rt, s_sh);
            }
        }
    }
    for (int ci = 0; ci < 4; ci++) {
        if (jrt->coll_empty_shape[ci]) {
            JSShape *csh = (JSShape *)jrt->coll_empty_shape[ci];
            jrt->coll_empty_shape[ci] = NULL;
            jrt->coll_empty_proto[ci] = NULL;
            js_free_shape(rt, csh);
        }
        jrt->coll_ctor_cached[ci] = NULL;
        jrt->coll_ctor_shape[ci] = NULL;
        jrt->coll_ctor_epoch[ci] = 0;
    }
    while (jrt->coll_state_pool_n > 0) {
        void *cs_p = jrt->coll_state_pool[--jrt->coll_state_pool_n];
        TJIT_ASAN_UNPOISON(cs_p, sizeof(JSMapState));
        js_free_rt(rt, cs_p);
    }
    while (jrt->map_rec_pool_n > 0) {
        void *mr_p = jrt->map_rec_pool[--jrt->map_rec_pool_n];
        TJIT_ASAN_UNPOISON(mr_p, sizeof(JSMapRecord));
        js_free_rt(rt, mr_p);
    }
    tjit_flush_re_exec_shape_cache(rt, jrt);
    jrt->re_inst_clean_shape = NULL;
    jrt->re_inst_clean_epoch = 0;
    jrt->gen_next_cfunc_obj = NULL;
    jrt->gen_next_ctx = NULL;
    if (jrt->substr_cache) {
        TJitSubstrEntry *sc = (TJitSubstrEntry *)jrt->substr_cache;
        int free_table = (rt->current_stack_frame == NULL);
        if (free_table)
            jrt->substr_cache = NULL;
        for (uint32_t i = 0; i < 2048u; i++) {
            if (sc[i].s) {
                JSString *ss = sc[i].s;
                sc[i].s = NULL;
                JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_STRING, ss));
            }
        }
        if (free_table)
            free(sc);
        else
            tjit_zero_and_discard(sc, 2048u * sizeof(TJitSubstrEntry));
    }
    if (jrt->obj_pool4_big) {
        while (jrt->obj_pool4_big_n > 0) {
            JSObject *p = (JSObject *)jrt->obj_pool4_big[--jrt->obj_pool4_big_n];
            js_free_rt(rt, p->prop);
            js_free_rt(rt, p);
        }
        free(jrt->obj_pool4_big);
        jrt->obj_pool4_big = NULL;
    }
    while (jrt->arr_pool_n > 0) {
        JSObject *p = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
        js_free_rt(rt, p->u.array.u.values);
        if (!tjit_obj_inline_prop_current(p))
            js_free_rt(rt, p->prop);
        js_free_rt(rt, p);
    }
    jrt->arr_pool_ctx = NULL;
    jrt->arr_pool_ash = NULL;
    for (uint32_t ci = 0; ci < TJIT_CORO_INST_CACHE_SIZE; ci++) {
        if (jrt->coro_inst_cache[ci].ish) {
            js_free_shape(rt, (JSShape *)jrt->coro_inst_cache[ci].ish);
            jrt->coro_inst_cache[ci].ish = NULL;
        }
        jrt->coro_inst_cache[ci].fp = NULL;
        jrt->coro_inst_cache[ci].fsh = NULL;
        jrt->coro_inst_cache[ci].proto = NULL;
    }
    while (jrt->clos_pool_n > 0) {
        JSObject *p = (JSObject *)jrt->clos_pool[--jrt->clos_pool_n];
        TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
        js_free_rt(rt, p->prop);
        js_free_shape(rt, p->shape);
        js_free_rt(rt, p);
    }
    jrt->clos_tmpl_shape = NULL;
    jrt->clos_tmpl_ctx = NULL;
    while (jrt->clos_proto_pool_n > 0) {
        JSObject *p = (JSObject *)jrt->clos_proto_pool[--jrt->clos_proto_pool_n];
        TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
        js_free_rt(rt, p->prop);
        js_free_shape(rt, p->shape);
        js_free_rt(rt, p);
    }
    jrt->clos_proto_tmpl_shape = NULL;
    jrt->clos_proto_tmpl_ctx = NULL;
    memset(jrt->ctor_bc_cache, 0, sizeof(jrt->ctor_bc_cache));
    while (jrt->regexp_pool_n > 0) {
        JSObject *p = (JSObject *)jrt->regexp_pool[--jrt->regexp_pool_n];
        if (!tjit_obj_inline_prop_current(p))
            js_free_rt(rt, p->prop);
        js_free_shape(rt, p->shape);
        js_free_rt(rt, p);
    }
    while (jrt->vref_pool_n > 0) {
        void *vp = jrt->vref_pool[--jrt->vref_pool_n];
        TJIT_ASAN_UNPOISON(vp, sizeof(JSVarRef));
        js_free_rt(rt, vp);
    }
    jrt->sp_ctx = NULL;
    jrt->sp_epoch = 0;
    tjit_reclaim_dead_tier1_chunks(rt, jrt);
    js_arena_flush_empty(rt);
}

static inline int tjit_is_std_zero_tail_class(JSClassID cid);
static inline __attribute__((hot)) __maybe_unused int
tjit_try_recycle_plain_obj(JSRuntime *rt, JSObject *obj, JSProperty *prop)
{
    TJitRuntime *jrt = rt->tjit_rt;
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return 0;
#endif
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->malloc_state.malloc_limit != 0 || obj->is_exotic || obj->is_prototype))
        return 0;
    if (obj->turbo_obj_flags == TJIT_TURBO_CAP64) {
        JSMallocBlockHeader *ob64 = container_of(obj, JSMallocBlockHeader, user_data);
        if (unlikely(ob64->u.block_idx == JS_ARENA_FREE_NIL ||
                     ob64->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT ||
                     js_arena_usable_size(rt, prop) < 32u * sizeof(JSProperty) ||
                     jrt->obj_pool4_big_n >= 24576u))
            return 0;
        if (!jrt->obj_pool4_big)
            jrt->obj_pool4_big = (void **)malloc(24576u * sizeof(void *));
        if (!jrt->obj_pool4_big)
            return 0;
        ob64->hybrid_young = 0;
        ob64->mark = 0;
        obj->prop = prop;
        JS_REF_COUNT(obj) = 0;
        jrt->obj_pool4_big[jrt->obj_pool4_big_n++] = obj;
        return 1;
    }
    int bkt = -1;
    if ((obj->turbo_obj_flags & ~32u) == 0) {
        JSMallocBlockHeader *ob = container_of(obj, JSMallocBlockHeader, user_data);
        if (unlikely(ob->u.block_idx == JS_ARENA_FREE_NIL ||
                     ob->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
            return 0;
        if (obj->turbo_obj_flags == 32u) {
            if (unlikely(!tjit_is_std_zero_tail_class(obj->class_id)))
                return 0;
            size_t off = (sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
            if (likely((const uint8_t *)prop == (const uint8_t *)obj + off)) {
                uint32_t icap = ((const TJitInlinePropHdr *)((const uint8_t *)obj + off -
                                                             sizeof(TJitInlinePropHdr)))
                                    ->property_capacity;
                bkt = (icap >= 16u)  ? 3
                      : (icap >= 8u) ? 2
                      : (icap >= 4u) ? 1
                      : (icap >= 2u) ? 0
                                     : -1;
            } else {
                JSMallocBlockHeader *pb = container_of(prop, JSMallocBlockHeader, user_data);
                if (unlikely(pb->u.block_idx == JS_ARENA_FREE_NIL ||
                             pb->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
                    return 0;
                uint8_t tb = jrt->prop_bkt_by_size_idx[pb->block_size_idx];
                bkt = (tb <= 4u) ? (int)tb : -1;
            }
        } else {
            JSMallocBlockHeader *pb = container_of(prop, JSMallocBlockHeader, user_data);
            if (unlikely(pb->u.block_idx == JS_ARENA_FREE_NIL ||
                         pb->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
                return 0;
            uint8_t tb = jrt->prop_bkt_by_size_idx[pb->block_size_idx];
            bkt = (tb <= 4u) ? (int)tb : -1;
        }
    }
    if (bkt < 0)
        return 0;
    if (jrt->obj_pool_n[bkt] >= 2048u) {
        if (jrt->compiled_funcs < 4u || jrt->obj_pool_ext_n[bkt] >= 24576u)
            return 0;
        if (!jrt->obj_pool_ext[bkt]) {
            jrt->obj_pool_ext[bkt] = (void **)malloc(24576u * sizeof(void *));
            if (!jrt->obj_pool_ext[bkt])
                return 0;
        }
    }
    {
        JSMallocBlockHeader *ob_h = container_of(obj, JSMallocBlockHeader, user_data);
        uint8_t keep_tf = (uint8_t)(obj->turbo_obj_flags & 32u);
        ob_h->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
        ob_h->hybrid_young = 0;
        ob_h->mark = 0;
        obj->is_prototype = 0;
        obj->extensible = 1;
        obj->free_mark = 0;
        obj->is_exotic = 0;
        obj->fast_array = 0;
        obj->is_constructor = 0;
        obj->is_uncatchable_error = 0;
        obj->tmp_mark = 0;
        obj->is_HTMLDDA = 0;
        obj->turbo_obj_flags = keep_tf;
        obj->class_id = JS_CLASS_OBJECT;
        obj->first_weak_ref = NULL;
        obj->u.opaque = NULL;
        obj->prop = prop;
        JS_REF_COUNT(obj) = 0;
    }
    TJIT_ASAN_POISON(obj, sizeof(JSObject));
    if (jrt->obj_pool_n[bkt] < 2048u)
        jrt->obj_pool[bkt][jrt->obj_pool_n[bkt]++] = obj;
    else
        jrt->obj_pool_ext[bkt][jrt->obj_pool_ext_n[bkt]++] = obj;
    return 1;
}

static inline void tjit_arena_free_str_block(JSRuntime *rt, void *ptr)
{
#if !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(QJS_DEBUGGER) && !defined(FORCE_GC_AT_MALLOC)
    JSMallocBlockHeader *b = container_of(ptr, JSMallocBlockHeader, user_data);
    if (likely(b->u.block_idx != JS_ARENA_FREE_NIL)) {
        if (likely(b->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
            unsigned int block_idx = b->u.block_idx;
            unsigned int block_size_idx = b->block_size_idx;
            unsigned int block_size = arena_block_sizes[block_size_idx];
            size_t free_size = (size_t)block_size - sizeof(JSMallocBlockHeader) + MALLOC_OVERHEAD;
            JSArena *ar =
                (JSArena *)((uint8_t *)b - (size_t)block_size * block_idx - sizeof(JSArena));
            JSMallocState *s = &rt->malloc_state;
            if (likely(free_size <= s->malloc_size && s->malloc_count > 1 &&
                       (ar->n_used_blocks > 1 ||
                        (rt->fast_pool_ok && !rt->in_free && !rt->malloc_state.malloc_limit &&
                         rt->empty_arena_cnt[block_size_idx] < 32u)))) {
                s->malloc_count--;
                s->malloc_size -= free_size;
                b->u.free_next = ar->first_free_block;
                ar->first_free_block = (uint16_t)block_idx;
                if (unlikely(ar->n_used_blocks == ar->n_blocks))
                    list_add(&ar->free_link, &rt->arena_state.free_arena_list[block_size_idx]);
                if (unlikely(--ar->n_used_blocks == 0))
                    (void)js_arena_try_retain_empty(rt, ar, block_size_idx);
                return;
            }
        }
    } else {
        uint8_t mbi = (uint8_t)(b->block_size_idx - 0xf0u);
        if (likely(mbi < 6u)) {
            size_t usz = ((size_t)1024u << mbi) - sizeof(JSMallocBlockHeader);
            size_t fsz = usz + MALLOC_OVERHEAD;
            JSMallocState *s = &rt->malloc_state;
            if (likely(fsz <= s->malloc_size && s->malloc_count > 1 && rt->fast_pool_ok &&
                       !rt->in_free && !rt->malloc_state.malloc_limit &&
                       rt->med_blk_pool_n[mbi] < 32u)) {
                s->malloc_count--;
                s->malloc_size -= fsz;
                rt->med_blk_pool[mbi][rt->med_blk_pool_n[mbi]++] = b;
                return;
            }
        }
    }
#endif
    js_free_rt(rt, ptr);
}

static inline __attribute__((hot)) __maybe_unused int tjit_try_fast_free_str_rc1(JSRuntime *rt,
                                                                                 JSString *sv)
{
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return 0;
#endif
    if (unlikely(!qjs_tjit_pools_allowed(rt) || rt->in_free || rt->gc_phase != JS_GC_PHASE_NONE ||
                 rt->hybrid_free_active || rt->hybrid_sync_free_budget != 0 ||
                 rt->malloc_state.malloc_limit != 0 || sv->atom_type))
        return 0;
    if (likely(sv->kind == JS_STRING_KIND_NORMAL)) {
        JS_REF_COUNT(sv) = 0;
        tjit_arena_free_str_block(rt, sv);
        return 1;
    }
    if (sv->kind == JS_STRING_KIND_SLICE) {
        JSString *cur_s = sv;
        for (;;) {
            JSStringSlice *sl = (JSStringSlice *)&cur_s[1];
            JSString *par = sl->parent;
            JS_REF_COUNT(cur_s) = 0;
            tjit_arena_free_str_block(rt, cur_s);
            if (likely(JS_REF_COUNT(par) > 1)) {
                JS_REF_COUNT(par)--;
                return 1;
            }
            if (likely(JS_REF_COUNT(par) == 1 && !par->atom_type)) {
                if (par->kind == JS_STRING_KIND_NORMAL) {
                    JS_REF_COUNT(par) = 0;
                    tjit_arena_free_str_block(rt, par);
                    return 1;
                }
                if (par->kind == JS_STRING_KIND_SLICE) {
                    cur_s = par;
                    continue;
                }
            }
            JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_STRING, par));
            return 1;
        }
    }
    return 0;
}

static inline __attribute__((hot)) __maybe_unused int
tjit_try_recycle_fast_array_ex(JSRuntime *rt, JSObject *obj, JSProperty *prop, JSValue *vals,
                               int prefer_re_pool)
{
    TJitRuntime *jrt = rt->tjit_rt;
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return 0;
#endif
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->malloc_state.malloc_limit != 0 || !obj->fast_array || !obj->extensible ||
                 obj->is_prototype || (obj->turbo_obj_flags & ~32u) != 0))
        return 0;
    JSMallocBlockHeader *ob = container_of(obj, JSMallocBlockHeader, user_data);
    JSMallocBlockHeader *vb = container_of(vals, JSMallocBlockHeader, user_data);
    if (unlikely(ob->u.block_idx == JS_ARENA_FREE_NIL || vb->u.block_idx == JS_ARENA_FREE_NIL ||
                 ob->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT ||
                 vb->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
        return 0;
    uint32_t prop_cap_slots = 0;
    if (obj->turbo_obj_flags == 32u) {
        if (unlikely(obj->class_id != JS_CLASS_ARRAY))
            return 0;
        size_t off = (sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
        if (likely((const uint8_t *)prop == (const uint8_t *)obj + off)) {
            prop_cap_slots = ((const TJitInlinePropHdr *)((const uint8_t *)obj + off -
                                                          sizeof(TJitInlinePropHdr)))
                                 ->property_capacity;
        } else {
            JSMallocBlockHeader *pb = container_of(prop, JSMallocBlockHeader, user_data);
            if (unlikely(pb->u.block_idx == JS_ARENA_FREE_NIL ||
                         pb->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
                return 0;
            prop_cap_slots = jrt->prop_slots_by_size_idx[pb->block_size_idx];
        }
    } else {
        JSMallocBlockHeader *pb = container_of(prop, JSMallocBlockHeader, user_data);
        if (unlikely(pb->u.block_idx == JS_ARENA_FREE_NIL ||
                     pb->block_size_idx >= JS_ARENA_BLOCK_SIZE_COUNT))
            return 0;
        prop_cap_slots = jrt->prop_slots_by_size_idx[pb->block_size_idx];
    }
    uint32_t val_cap_slots =
        (vb->u.block_idx != JS_ARENA_FREE_NIL && vb->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)
            ? jrt->val_slots_by_size_idx[vb->block_size_idx]
            : ((vb->u.block_idx == JS_ARENA_FREE_NIL && vb->block_size_idx == 0xf0u)
                   ? (uint32_t)((1024u - sizeof(JSMallocBlockHeader)) / sizeof(JSValue))
                   : 0u);
    ob->hybrid_young = 0;
    ob->mark = 0;
    if (!prefer_re_pool && jrt->arr_pool_n < TJIT_ARR_POOL_MAX && prop_cap_slots >= 1u &&
        val_cap_slots >= 8u && val_cap_slots <= 63u) {
        obj->u.array.u1.size = (int)val_cap_slots;
        obj->prop = prop;
        obj->u.array.u.values = vals;
        JS_REF_COUNT(obj) = 0;
        jrt->arr_pool[jrt->arr_pool_n++] = obj;
        return 1;
    }
    if (prop_cap_slots >= 4u && val_cap_slots >= 1u && val_cap_slots <= 31u &&
        jrt->re_res_pool_n < 256u) {
        obj->u.array.u1.size = (int)val_cap_slots;
        obj->prop = prop;
        obj->u.array.u.values = vals;
        JS_REF_COUNT(obj) = 0;
        jrt->re_res_pool[jrt->re_res_pool_n++] = obj;
        return 1;
    }
    if (jrt->arr_pool_n < TJIT_ARR_POOL_MAX && prop_cap_slots >= 1u && val_cap_slots >= 8u &&
        val_cap_slots <= 63u) {
        obj->u.array.u1.size = (int)val_cap_slots;
        obj->prop = prop;
        obj->u.array.u.values = vals;
        JS_REF_COUNT(obj) = 0;
        jrt->arr_pool[jrt->arr_pool_n++] = obj;
        return 1;
    }
    return 0;
}

static __maybe_unused int tjit_try_recycle_fast_array(JSRuntime *rt, JSObject *obj,
                                                      JSProperty *prop, JSValue *vals)
{
    return tjit_try_recycle_fast_array_ex(rt, obj, prop, vals, 0);
}

static void tjit_free_var_ref_blk(JSRuntime *rt, JSVarRef *vr)
{
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
        TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
        jrt->vref_pool[jrt->vref_pool_n++] = vr;
        return;
    }
    js_free_rt(rt, vr);
}

static JSVarRef *tjit_alloc_var_ref_blk(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && jrt->vref_pool_n > 0)) {
        JSVarRef *vr = (JSVarRef *)jrt->vref_pool[--jrt->vref_pool_n];
        TJIT_ASAN_UNPOISON(vr, sizeof(JSVarRef));
        return vr;
    }
    return (JSVarRef *)js_malloc(ctx, sizeof(JSVarRef));
}

static int tjit_try_recycle_closure_ex(JSRuntime *rt, JSObject *p, int already_unlinked)
{
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->gc_phase == JS_GC_PHASE_REMOVE_CYCLES || rt->malloc_state.malloc_limit != 0 ||
                 !p->extensible || p->is_prototype || p->first_weak_ref || p->u.func.home_object ||
                 p->class_id != JS_CLASS_BYTECODE_FUNCTION))
        return 0;
    int is_proto_clos = 0;
    if (p->shape == (JSShape *)jrt->clos_tmpl_shape) {
        if (unlikely(jrt->clos_pool_n >= TJIT_CLOS_POOL_MAX || p->shape->prop_count != 2))
            return 0;
    } else if (p->shape == (JSShape *)jrt->clos_proto_tmpl_shape) {
        if (unlikely(jrt->clos_proto_pool_n >= TJIT_CLOS_POOL_MAX || p->shape->prop_count != 3))
            return 0;
        is_proto_clos = 1;
    } else {
        return 0;
    }
    JSShapeProperty *prs = get_shape_prop(p->shape);
    if (unlikely((prs[0].flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                 (prs[1].flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                 JS_VALUE_HAS_REF_COUNT(p->prop[0].u.value) ||
                 (is_proto_clos && (prs[2].flags & JS_PROP_TMASK) != JS_PROP_AUTOINIT)))
        return 0;
    if (is_proto_clos) {
        JSContext *realm = js_autoinit_get_realm(&p->prop[2]);
        if (likely(JS_REF_COUNT(realm) > 1))
            JS_REF_COUNT(realm)--;
        else
            JS_FreeContext(realm);
    }
    JSValue nm_val = p->prop[1].u.value;
    if (JS_VALUE_HAS_REF_COUNT(nm_val)) {
        void *nm_ptr = JS_VALUE_GET_PTR(nm_val);
        if (likely(JS_VALUE_GET_TAG(nm_val) == JS_TAG_STRING && JS_REF_COUNT(nm_ptr) > 1))
            JS_REF_COUNT(nm_ptr)--;
        else
            JS_FreeValueRT(rt, nm_val);
    }
    JSFunctionBytecode *b = p->u.func.function_bytecode;
    if (likely(b != NULL)) {
        JSVarRef **var_refs = (JSVarRef **)(p + 1);
        int cvc = b->closure_var_count;
        for (int i = 0; i < cvc; i++) {
            JSVarRef *vr = var_refs[i];
            if (vr) {
                if (--JS_REF_COUNT(vr) == 0) {
                    if (likely(!vr->is_coro)) {
                        if (!vr->is_detached) {
                            vr->stack_frame->var_refs[vr->var_ref_idx] = NULL;
                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                            } else {
                                js_free_rt(rt, vr);
                            }
                        } else {
                            list_del(&vr->header.link);
                            JS_HYBRID_YOUNG(&vr->header) = 0;
                            JS_GC_MARK(&vr->header) = 0;
                            JSValue vrv = vr->value;
                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                            } else {
                                js_free_rt(rt, vr);
                            }
                            if (JS_VALUE_HAS_REF_COUNT(vrv)) {
                                void *vp = JS_VALUE_GET_PTR(vrv);
                                if (JS_REF_COUNT(vp) > 1)
                                    JS_REF_COUNT(vp)--;
                                else
                                    JS_FreeValueRT(rt, vrv);
                            }
                        }
                    } else {
                        JS_REF_COUNT(vr) = 1;
                        free_var_ref(rt, vr);
                    }
                }
            }
        }
        if (likely(JS_REF_COUNT(b) > 1))
            JS_REF_COUNT(b)--;
        else
            JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b));
        p->u.func.function_bytecode = NULL;
    }
    if (!already_unlinked)
        remove_gc_object(&p->header);
    p->header.link.next = NULL;
    p->header.link.prev = NULL;
    JS_HYBRID_YOUNG(&p->header) = 0;
    JS_GC_MARK(&p->header) = 0;
    JS_REF_COUNT(p) = 0;
    TJIT_ASAN_POISON(p, sizeof(JSObject));
    if (is_proto_clos)
        jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
    else
        jrt->clos_pool[jrt->clos_pool_n++] = p;
    return 1;
}
static __maybe_unused int tjit_try_recycle_closure(JSRuntime *rt, JSObject *p)
{
    return tjit_try_recycle_closure_ex(rt, p, 0);
}
static __maybe_unused int tjit_try_recycle_closure_unlinked(JSRuntime *rt, JSObject *p)
{
    return tjit_try_recycle_closure_ex(rt, p, 1);
}

static __attribute__((noinline, hot)) void
tjit_fast_graph_drop_rc1_nonobj(JSRuntime *rt, JSValue fv, void *vp, uint32_t ftag, JSValue *defer,
                                uint32_t *p_dn)
{
    if (likely(ftag == (uint32_t)JS_TAG_STRING)) {
#ifndef ENABLE_DUMPS
        JSString *sv = (JSString *)vp;
        if (likely(!sv->atom_type)) {
            if (likely(sv->kind == JS_STRING_KIND_NORMAL)) {
                JS_REF_COUNT(sv) = 0;
                tjit_arena_free_str_block(rt, sv);
                return;
            }
            if (sv->kind == JS_STRING_KIND_SLICE) {
                JSString *cur_s = sv;
                for (;;) {
                    JSStringSlice *sl = (JSStringSlice *)&cur_s[1];
                    JSString *par = sl->parent;
                    JS_REF_COUNT(cur_s) = 0;
                    tjit_arena_free_str_block(rt, cur_s);
                    if (likely(JS_REF_COUNT(par) > 1)) {
                        JS_REF_COUNT(par)--;
                        return;
                    }
                    if (likely(JS_REF_COUNT(par) == 1 && !par->atom_type)) {
                        if (par->kind == JS_STRING_KIND_NORMAL) {
                            JS_REF_COUNT(par) = 0;
                            tjit_arena_free_str_block(rt, par);
                            return;
                        }
                        if (par->kind == JS_STRING_KIND_SLICE) {
                            cur_s = par;
                            continue;
                        }
                    }
                    defer[(*p_dn)++] = JS_MKPTR(JS_TAG_STRING, par);
                    return;
                }
            }
        }
#endif
        defer[(*p_dn)++] = fv;
    } else if (ftag == (uint32_t)JS_TAG_BIG_INT) {
        JS_REF_COUNT(vp) = 0;
        qjs_bigint_pool_put(rt, (JSBigInt *)vp);
    } else {
        defer[(*p_dn)++] = fv;
    }
}

static inline void tjit_fast_graph_drop_rc1(JSRuntime *rt, JSValue fv, void *vp, uint32_t ftag,
                                            JSObject **work, uint32_t *p_wn, JSValue *defer,
                                            uint32_t *p_dn)
{
    if (likely(ftag == (uint32_t)JS_TAG_OBJECT)) {
        JSGCObjectHeader *gh = (JSGCObjectHeader *)vp;
        if (likely(*p_wn < 64u && JS_GC_TYPE(gh) == JS_GC_OBJ_TYPE_JS_OBJECT)) {
            JS_REF_COUNT(gh) = 0;
            work[(*p_wn)++] = (JSObject *)gh;
        } else {
            defer[(*p_dn)++] = fv;
        }
        return;
    }
    tjit_fast_graph_drop_rc1_nonobj(rt, fv, vp, ftag, defer, p_dn);
}

#ifdef QJS_PROPERTY_IC
#define TJIT_CAN_FAST_REL_SHAPE(rt_, sh_, min_)                                                    \
    (JS_REF_COUNT(sh_) > (min_) ||                                                                 \
     (JS_REF_COUNT(sh_) >= 1 &&                                                                    \
      (!(sh_)->proto || ((sh_)->is_hashed & JS_IC_PROTO_WEAK) ||                                   \
       ((min_) > 1 && ((rt_)->property_ic_gc_mode & (JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS))) ||    \
       JS_REF_COUNT((sh_)->proto) > 1)))
#define TJIT_FAST_REL_SHAPE(rt_, jrt_, sh_, min_)                                                  \
    do {                                                                                           \
        int32_t _sh_rc = --JS_REF_COUNT(sh_);                                                      \
        if (unlikely(_sh_rc < (min_))) {                                                           \
            if (_sh_rc <= 0) {                                                                     \
                uint32_t _ns = TJIT_NORM_SH_SLOT(sh_);                                             \
                if ((jrt_)->norm_sh_cache[_ns] == (void *)(sh_))                                   \
                    (jrt_)->norm_sh_cache[_ns] = NULL;                                             \
                js_free_shape0((rt_), (sh_));                                                      \
            } else if (_sh_rc == (min_) - 1 && (sh_)->proto &&                                     \
                       !((sh_)->is_hashed & JS_IC_PROTO_WEAK) &&                                   \
                       !((rt_)->property_ic_gc_mode & (JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS))) {   \
                (sh_)->is_hashed |= JS_IC_PROTO_WEAK;                                              \
                JS_REF_COUNT((sh_)->proto)--;                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)
#else
#define TJIT_CAN_FAST_REL_SHAPE(rt_, sh_, min_)                                                    \
    (JS_REF_COUNT(sh_) > 1 || !(sh_)->proto || JS_REF_COUNT((sh_)->proto) > 1)
#define TJIT_FAST_REL_SHAPE(rt_, jrt_, sh_, min_)                                                  \
    do {                                                                                           \
        if (unlikely(--JS_REF_COUNT(sh_) <= 0)) {                                                  \
            uint32_t _ns = TJIT_NORM_SH_SLOT(sh_);                                                 \
            if ((jrt_)->norm_sh_cache[_ns] == (void *)(sh_))                                       \
                (jrt_)->norm_sh_cache[_ns] = NULL;                                                 \
            js_free_shape0((rt_), (sh_));                                                          \
        }                                                                                          \
    } while (0)
#endif

/* G1: Bounded non-recursive worklist fast graph teardown for short-lived plain objects,
 * nested property trees, single-instance PropertyIC shapes, fast arrays (arr_pool / re_res_pool),
 * template & general bytecode closures + detached JSVarRefs, RegExps, and completed Generators.
 * Strict loop invariant: (dn + wn) <= 64 at every step; zero recursion, zero re-entrant JS calls
 * while tearing down fast nodes, and 100% clean defer[] drain after work[] is empty. */
static void delete_map_weak_ref(JSRuntime *rt, JSMapRecord *mr);
static __attribute__((noinline, hot)) void tjit_try_collapse_self_vref_rc1(JSRuntime *rt,
                                                                           JSObject *obj);

static __attribute__((noinline, hot)) __maybe_unused int
tjit_try_fast_free_obj_graph(JSRuntime *rt, JSObject *root)
{
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return 0;
#endif
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->gc_phase != JS_GC_PHASE_NONE || rt->hybrid_free_active ||
                 rt->hybrid_sync_free_budget != 0 || rt->malloc_state.malloc_limit != 0))
        return 0;

    JSObject *work[64];
    JSValue defer[96];
    JSObject *sv_pend[16];
    uint32_t wn = 0, dn = 0, svn = 0;
    uint64_t fast_frees = 0;
    int32_t root_orig_rc = JS_REF_COUNT(root);
    JS_REF_COUNT(root) = 0;
    JSObject *cur = root;

#define TJIT_GRAPH_DROP_VAL(fv_)                                                                   \
    do {                                                                                           \
        JSValue _fv = (fv_);                                                                       \
        uint32_t _ftag = (uint32_t)JS_VALUE_GET_TAG(_fv);                                          \
        if (_ftag >= (uint32_t)JS_TAG_FIRST) {                                                     \
            void *_vp = JS_VALUE_GET_PTR(_fv);                                                     \
            int32_t _vrc = JS_REF_COUNT(_vp);                                                      \
            if (likely(_vrc > 1)) {                                                                \
                int32_t _nrc = _vrc - 1;                                                           \
                JS_REF_COUNT(_vp) = _nrc;                                                          \
                if (unlikely(_nrc == 1 && _ftag == (uint32_t)JS_TAG_OBJECT &&                      \
                             (((JSObject *)_vp)->turbo_obj_flags & TJIT_TURBO_SELF_VREF) &&        \
                             svn < 16u)) {                                                         \
                    sv_pend[svn++] = (JSObject *)_vp;                                              \
                }                                                                                  \
            } else if (likely(_vrc == 1)) {                                                        \
                tjit_fast_graph_drop_rc1(rt, _fv, _vp, _ftag, work, &wn, defer, &dn);              \
            }                                                                                      \
        }                                                                                          \
    } while (0)

    for (;;) {
        uint16_t fcid = cur->class_id;

        /* 1. Plain JS_CLASS_OBJECT (including nested trees & rc==1 strings/arrays/closures) */
        if (likely(fcid == JS_CLASS_OBJECT)) {
            if (unlikely(cur->turbo_obj_flags & TJIT_TURBO_SELF_VREF))
                cur->turbo_obj_flags &= ~TJIT_TURBO_SELF_VREF;
            if (likely(!cur->is_exotic && !cur->is_prototype && !cur->first_weak_ref &&
                       ((cur->turbo_obj_flags & ~32u) == 0 ||
                        cur->turbo_obj_flags == TJIT_TURBO_CAP64))) {
                JSShape *fsh = cur->shape;
                uint32_t fpcnt = (uint32_t)fsh->prop_count;
                JSProperty *fprop = cur->prop;
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(fpcnt <= 32u && dn + wn + fpcnt <= 96u &&
                           (fpcnt == 0u || fprop != NULL) &&
                           TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                    int ok_norm = 1;
                    if (fpcnt > 0u) {
                        uint32_t nslot = TJIT_NORM_SH_SLOT(fsh);
                        if (unlikely(jrt->norm_sh_cache[nslot] != (void *)fsh)) {
                            JSShapeProperty *fpr = get_shape_prop(fsh);
                            for (uint32_t pi = 0; pi < fpcnt; pi++) {
                                if (unlikely(fpr[pi].flags & JS_PROP_TMASK)) {
                                    ok_norm = 0;
                                    break;
                                }
                            }
                            if (likely(ok_norm && JS_REF_COUNT(fsh) > 1))
                                jrt->norm_sh_cache[nslot] = fsh;
                        }
                    }
                    if (likely(ok_norm)) {
                        list_del(&cur->header.link);
                        {
                            uint32_t fi = 0;
                            for (; fi + 1u < fpcnt; fi += 2u) {
                                JSValue _v0 = fprop[fi].u.value;
                                JSValue _v1 = fprop[fi + 1u].u.value;
                                if (likely((((int32_t)JS_VALUE_GET_TAG(_v0) |
                                             (int32_t)JS_VALUE_GET_TAG(_v1)) >= 0)))
                                    continue;
                                TJIT_GRAPH_DROP_VAL(_v0);
                                TJIT_GRAPH_DROP_VAL(_v1);
                            }
                            if (fi < fpcnt)
                                TJIT_GRAPH_DROP_VAL(fprop[fi].u.value);
                        }
                        int z_cap = (fsh->prop_size == 0 && fpcnt == 0u);
                        TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                        if (!fprop && z_cap && cur->turbo_obj_flags == 0 && !cur->u.opaque &&
                            !tjit_obj_inline_prop_current(cur) && jrt->prom_obj_pool_n < 1024u) {
                            JSMallocBlockHeader *ob_z =
                                container_of(cur, JSMallocBlockHeader, user_data);
                            if (likely(ob_z->u.block_idx != JS_ARENA_FREE_NIL &&
                                       ob_z->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                                cur->shape = NULL;
                                ob_z->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
                                ob_z->hybrid_young = 0;
                                ob_z->mark = 0;
                                JS_REF_COUNT(cur) = 0;
                                jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = cur;
                            } else {
                                js_free_rt(rt, cur);
                            }
                        } else if (!(fprop && tjit_try_recycle_plain_obj(rt, cur, fprop))) {
                            if (fprop && !tjit_obj_inline_prop_current(cur))
                                js_free_rt(rt, fprop);
                            js_free_rt(rt, cur);
                        }
                        fast_frees++;
                        goto next_graph_node;
                    }
                }
            }
        }
        /* 2. Dense Fast JS_CLASS_ARRAY (standard arrays, Object.keys, slice/map, RegExp.exec) */
        else if (fcid == JS_CLASS_ARRAY) {
            if (likely(cur->fast_array && !cur->is_prototype && !cur->first_weak_ref &&
                       (cur->turbo_obj_flags & ~32u) == 0)) {
                JSShape *fsh = cur->shape;
                uint32_t fpcnt = (uint32_t)fsh->prop_count;
                uint32_t acnt = (uint32_t)cur->u.array.count;
                JSProperty *fprop = cur->prop;
                JSValue *avals = cur->u.array.u.values;
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(fpcnt <= 8u && acnt <= 64u && dn + wn + fpcnt + acnt <= 96u &&
                           (fpcnt == 0u || fprop != NULL) && (acnt == 0u || avals != NULL) &&
                           TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                    int ok_arr = 1;
                    if (fpcnt > 0u) {
                        uint32_t nslot = TJIT_NORM_SH_SLOT(fsh);
                        if (unlikely(jrt->norm_sh_cache[nslot] != (void *)fsh)) {
                            JSShapeProperty *fpr = get_shape_prop(fsh);
                            for (uint32_t pi = 0; pi < fpcnt; pi++) {
                                if (unlikely(fpr[pi].flags & JS_PROP_TMASK)) {
                                    ok_arr = 0;
                                    break;
                                }
                            }
                            if (likely(ok_arr && JS_REF_COUNT(fsh) > 1))
                                jrt->norm_sh_cache[nslot] = fsh;
                        }
                    }
                    if (likely(ok_arr)) {
                        list_del(&cur->header.link);
                        if (!(fpcnt == 1u && !JS_VALUE_HAS_REF_COUNT(fprop[0].u.value))) {
                            for (uint32_t fi = 0; fi < fpcnt; fi++)
                                TJIT_GRAPH_DROP_VAL(fprop[fi].u.value);
                        }
                        {
                            uint32_t ai = 0;
                            for (; ai + 1u < acnt; ai += 2u) {
                                JSValue _v0 = avals[ai];
                                JSValue _v1 = avals[ai + 1u];
                                if (likely((((int32_t)JS_VALUE_GET_TAG(_v0) |
                                             (int32_t)JS_VALUE_GET_TAG(_v1)) >= 0)))
                                    continue;
                                TJIT_GRAPH_DROP_VAL(_v0);
                                TJIT_GRAPH_DROP_VAL(_v1);
                            }
                            if (ai < acnt)
                                TJIT_GRAPH_DROP_VAL(avals[ai]);
                        }
                        int prefer_re = (fpcnt >= 3u);
                        TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                        if (!(fprop && avals &&
                              tjit_try_recycle_fast_array_ex(rt, cur, fprop, avals, prefer_re))) {
                            if (avals)
                                js_free_rt(rt, avals);
                            if (fprop && !tjit_obj_inline_prop_current(cur))
                                js_free_rt(rt, fprop);
                            js_free_rt(rt, cur);
                        }
                        fast_frees++;
                        goto next_graph_node;
                    }
                }
            }
        }
        /* 3. JS_CLASS_BYTECODE_FUNCTION (0x48 pooled template closures + general closures) */
        else if (fcid == JS_CLASS_BYTECODE_FUNCTION) {
            if (likely(!cur->is_prototype && !cur->first_weak_ref && !cur->u.func.home_object)) {
                if ((cur->turbo_obj_flags & TJIT_TURBO_FAST_CLOS) == TJIT_TURBO_FAST_CLOS &&
                    cur->extensible) {
                    JSShape *csh = cur->shape;
                    int is_proto_clos = -1;
                    if (csh == (JSShape *)jrt->clos_tmpl_shape &&
                        jrt->clos_pool_n < TJIT_CLOS_POOL_MAX && csh->prop_count == 2) {
                        is_proto_clos = 0;
                    } else if (csh == (JSShape *)jrt->clos_proto_tmpl_shape &&
                               jrt->clos_proto_pool_n < TJIT_CLOS_POOL_MAX &&
                               csh->prop_count == 3) {
                        is_proto_clos = 1;
                    }
                    JSFunctionBytecode *cb = cur->u.func.function_bytecode;
                    uint32_t cvc = cb ? (uint32_t)cb->closure_var_count : 0u;
                    if (likely(is_proto_clos >= 0 && (!cb || JS_REF_COUNT(cb) > 1) &&
                               dn + wn + 1u + cvc <= 96u)) {
                        JSShapeProperty *cprs = get_shape_prop(csh);
                        int ok_fc = ((cprs[0].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                     (cprs[1].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                     !JS_VALUE_HAS_REF_COUNT(cur->prop[0].u.value) &&
                                     (!is_proto_clos ||
                                      ((cprs[2].flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT &&
                                       JS_REF_COUNT(js_autoinit_get_realm(&cur->prop[2])) > 1)));
                        if (likely(ok_fc && cvc > 0u)) {
                            JSVarRef **vrefs = (JSVarRef **)(cur + 1);
                            for (uint32_t vi = 0; vi < cvc; vi++) {
                                JSVarRef *vr = vrefs[vi];
                                if (vr && JS_REF_COUNT(vr) <= 1 && unlikely(vr->is_coro)) {
                                    ok_fc = 0;
                                    break;
                                }
                            }
                        }
                        if (likely(ok_fc)) {
                            list_del(&cur->header.link);
                            if (is_proto_clos)
                                JS_REF_COUNT(js_autoinit_get_realm(&cur->prop[2]))--;
                            TJIT_GRAPH_DROP_VAL(cur->prop[1].u.value);
                            if (likely(cb != NULL)) {
                                JSVarRef **vrefs = (JSVarRef **)(cur + 1);
                                for (uint32_t vi = 0; vi < cvc; vi++) {
                                    JSVarRef *vr = vrefs[vi];
                                    if (vr && --JS_REF_COUNT(vr) == 0) {
                                        if (!vr->is_detached) {
                                            vr->stack_frame->var_refs[vr->var_ref_idx] = NULL;
                                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                                            } else {
                                                js_free_rt(rt, vr);
                                            }
                                        } else {
                                            list_del(&vr->header.link);
                                            JS_HYBRID_YOUNG(&vr->header) = 0;
                                            JS_GC_MARK(&vr->header) = 0;
                                            JSValue vrv = vr->value;
                                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                                            } else {
                                                js_free_rt(rt, vr);
                                            }
                                            TJIT_GRAPH_DROP_VAL(vrv);
                                        }
                                    }
                                }
                                JS_REF_COUNT(cb)--;
                                cur->u.func.function_bytecode = NULL;
                            }
                            JS_HYBRID_YOUNG(&cur->header) = 0;
                            JS_GC_MARK(&cur->header) = 0;
                            JS_REF_COUNT(cur) = 0;
                            TJIT_ASAN_POISON(cur, sizeof(JSObject));
                            if (is_proto_clos)
                                jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = cur;
                            else
                                jrt->clos_pool[jrt->clos_pool_n++] = cur;
                            fast_frees++;
                            goto next_graph_node;
                        }
                    }
                } else if ((cur->turbo_obj_flags & ~(32u | 64u)) == 0) {
                    JSShape *fsh = cur->shape;
                    uint32_t fpcnt = (uint32_t)fsh->prop_count;
                    JSFunctionBytecode *cb = cur->u.func.function_bytecode;
                    uint32_t cvc =
                        (cb && cur->u.func.var_refs) ? (uint32_t)cb->closure_var_count : 0u;
                    int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                        (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                        1;
#endif
                    int ok_clos =
                        (fpcnt <= 8u && dn + wn + fpcnt + cvc <= 96u &&
                         (fpcnt == 0u || cur->prop != NULL) && (!cb || JS_REF_COUNT(cb) > 1) &&
                         TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min));
                    if (likely(ok_clos && fpcnt > 0u)) {
                        JSShapeProperty *cprs = get_shape_prop(fsh);
                        for (uint32_t pi = 0; pi < fpcnt; pi++) {
                            uint8_t tf = (uint8_t)(cprs[pi].flags & JS_PROP_TMASK);
                            if (tf == JS_PROP_NORMAL)
                                continue;
                            if (tf == JS_PROP_AUTOINIT &&
                                JS_REF_COUNT(js_autoinit_get_realm(&cur->prop[pi])) > 1)
                                continue;
                            ok_clos = 0;
                            break;
                        }
                    }
                    if (likely(ok_clos && cvc > 0u)) {
                        JSVarRef **vrefs = cur->u.func.var_refs;
                        for (uint32_t vi = 0; vi < cvc; vi++) {
                            JSVarRef *vr = vrefs[vi];
                            if (vr && JS_REF_COUNT(vr) <= 1 && unlikely(vr->is_coro)) {
                                ok_clos = 0;
                                break;
                            }
                        }
                    }
                    if (likely(ok_clos)) {
                        list_del(&cur->header.link);
                        JSProperty *fprop = cur->prop;
                        if (fpcnt > 0u) {
                            JSShapeProperty *cprs = get_shape_prop(fsh);
                            for (uint32_t pi = 0; pi < fpcnt; pi++) {
                                if ((cprs[pi].flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT)
                                    JS_REF_COUNT(js_autoinit_get_realm(&fprop[pi]))--;
                                else
                                    TJIT_GRAPH_DROP_VAL(fprop[pi].u.value);
                            }
                        }
                        if (likely(cb != NULL)) {
                            JSVarRef **vrefs = cur->u.func.var_refs;
                            if (vrefs) {
                                for (uint32_t vi = 0; vi < cvc; vi++) {
                                    JSVarRef *vr = vrefs[vi];
                                    if (vr && --JS_REF_COUNT(vr) == 0) {
                                        if (!vr->is_detached) {
                                            vr->stack_frame->var_refs[vr->var_ref_idx] = NULL;
                                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                                            } else {
                                                js_free_rt(rt, vr);
                                            }
                                        } else {
                                            list_del(&vr->header.link);
                                            JS_HYBRID_YOUNG(&vr->header) = 0;
                                            JS_GC_MARK(&vr->header) = 0;
                                            JSValue vrv = vr->value;
                                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                                            } else {
                                                js_free_rt(rt, vr);
                                            }
                                            TJIT_GRAPH_DROP_VAL(vrv);
                                        }
                                    }
                                }
                                if (!(cur->turbo_obj_flags & 64u))
                                    js_free_rt(rt, vrefs);
                            }
                            JS_REF_COUNT(cb)--;
                        }
                        TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                        if (fprop && !tjit_obj_inline_prop_current(cur))
                            js_free_rt(rt, fprop);
                        js_free_rt(rt, cur);
                        fast_frees++;
                        goto next_graph_node;
                    }
                }
            }
        }
        /* 4. JS_CLASS_REGEXP */
        else if (fcid == JS_CLASS_REGEXP) {
            if (likely(!cur->is_exotic && !cur->is_prototype && !cur->first_weak_ref &&
                       (cur->turbo_obj_flags & ~32u) == 0)) {
                JSShape *fsh = cur->shape;
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                JSProperty *fprop = cur->prop;
                JSString *rbc = cur->u.regexp.bytecode;
                JSString *rpat = cur->u.regexp.pattern;
                if (likely(JS_REF_COUNT(fsh) > fsh_min && fsh->prop_count == 1 && fprop != NULL &&
                           !(get_shape_prop(fsh)[0].flags & JS_PROP_TMASK) &&
                           !JS_VALUE_HAS_REF_COUNT(fprop[0].u.value) && rbc != NULL &&
                           rpat != NULL && JS_REF_COUNT(rbc) > 1 && JS_REF_COUNT(rpat) > 1)) {
                    list_del(&cur->header.link);
                    JS_REF_COUNT(rbc)--;
                    JS_REF_COUNT(rpat)--;
                    if (likely(jrt->regexp_pool_n < TJIT_REGEXP_POOL_MAX)) {
                        JS_HYBRID_YOUNG(&cur->header) = 0;
                        JS_GC_MARK(&cur->header) = 0;
                        cur->u.opaque = NULL;
                        JS_REF_COUNT(cur) = 0;
                        jrt->regexp_pool[jrt->regexp_pool_n++] = cur;
                    } else {
                        JS_REF_COUNT(fsh)--;
                        cur->class_id = JS_CLASS_OBJECT;
                        cur->u.opaque = NULL;
                        if (!tjit_try_recycle_plain_obj(rt, cur, fprop)) {
                            if (!tjit_obj_inline_prop_current(cur))
                                js_free_rt(rt, fprop);
                            js_free_rt(rt, cur);
                        }
                    }
                    fast_frees++;
                    goto next_graph_node;
                }
            }
        }
        /* 5. Completed JS_CLASS_GENERATOR -> prom_obj_pool + gen_data_pool */
        else if (fcid == JS_CLASS_GENERATOR) {
            if (likely(tjit_try_fast_free_completed_gen_ex(rt, cur, 0))) {
                fast_frees++;
                goto next_graph_node;
            }
        }
        /* 6. JS_CLASS_BOUND_FUNCTION (fn.bind(thisArg, ...args) short-lived bound closures) */
        else if (fcid == JS_CLASS_BOUND_FUNCTION) {
            if (likely(!cur->is_exotic && !cur->is_prototype && !cur->first_weak_ref &&
                       (cur->turbo_obj_flags & ~32u) == 0)) {
                JSShape *fsh = cur->shape;
                uint32_t fpcnt = (uint32_t)fsh->prop_count;
                JSProperty *fprop = cur->prop;
                JSBoundFunction *bf = cur->u.bound_function;
                uint32_t b_argc = (bf && bf->argc > 0) ? (uint32_t)bf->argc : 0u;
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(bf != NULL && bf->argc >= 0 && b_argc <= 16u && fpcnt <= 8u &&
                           dn + wn + fpcnt + 2u + b_argc <= 96u && (fpcnt == 0u || fprop != NULL) &&
                           TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                    int ok_bf = 1;
                    if (fpcnt > 0u) {
                        uint32_t nslot = TJIT_NORM_SH_SLOT(fsh);
                        if (unlikely(jrt->norm_sh_cache[nslot] != (void *)fsh)) {
                            JSShapeProperty *fpr = get_shape_prop(fsh);
                            for (uint32_t pi = 0; pi < fpcnt; pi++) {
                                if (unlikely(fpr[pi].flags & JS_PROP_TMASK)) {
                                    ok_bf = 0;
                                    break;
                                }
                            }
                            if (likely(ok_bf && JS_REF_COUNT(fsh) > 1))
                                jrt->norm_sh_cache[nslot] = fsh;
                        }
                    }
                    if (likely(ok_bf)) {
                        list_del(&cur->header.link);
                        for (uint32_t fi = 0; fi < fpcnt; fi++)
                            TJIT_GRAPH_DROP_VAL(fprop[fi].u.value);
                        TJIT_GRAPH_DROP_VAL(bf->func_obj);
                        TJIT_GRAPH_DROP_VAL(bf->this_val);
                        for (uint32_t bi = 0; bi < b_argc; bi++)
                            TJIT_GRAPH_DROP_VAL(bf->argv[bi]);
                        js_free_rt(rt, bf);
                        cur->u.bound_function = NULL;
                        TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                        cur->class_id = JS_CLASS_OBJECT;
                        if (!(fprop && tjit_try_recycle_plain_obj(rt, cur, fprop))) {
                            if (fprop && !tjit_obj_inline_prop_current(cur))
                                js_free_rt(rt, fprop);
                            js_free_rt(rt, cur);
                        }
                        fast_frees++;
                        goto next_graph_node;
                    }
                }
            }
        }
        /* 7. JS_CLASS_MAP..JS_CLASS_WEAKSET (including qs WeakMap -> cycleMap nested collections!) */
        else if (fcid >= JS_CLASS_MAP && fcid <= JS_CLASS_WEAKSET) {
            if (likely(!cur->is_exotic && !cur->is_prototype && !cur->first_weak_ref &&
                       cur->turbo_obj_flags == 0 && cur->prop == NULL)) {
                JSMapState *s = cur->u.map_state;
                JSShape *fsh = cur->shape;
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                uint32_t rcnt = s ? (uint32_t)s->record_count : 0u;
                uint32_t drop_budget = s ? (s->is_weak ? rcnt : (rcnt * 2u)) : 0u;
                if (likely((!s || rcnt <= 32u) && dn + wn + drop_budget <= 96u &&
                           fsh->prop_count == 0 && fsh->prop_size == 0 &&
                           TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                    int mr_ok = 1;
                    if (s) {
                        struct list_head *mel;
                        list_for_each(mel, &s->records)
                        {
                            JSMapRecord *mr = list_entry(mel, JSMapRecord, link);
                            if (unlikely(mr->ref_count > 1)) {
                                mr_ok = 0;
                                break;
                            }
                        }
                    }
                    if (likely(mr_ok)) {
                        if (s) {
                            struct list_head *mel, *mel1;
                            if (s->is_weak) {
                                list_for_each(mel, &s->records)
                                {
                                    JSMapRecord *mr = list_entry(mel, JSMapRecord, link);
                                    if (!mr->empty)
                                        delete_map_weak_ref(rt, mr);
                                }
                            }
                            list_for_each_safe(mel, mel1, &s->records)
                            {
                                JSMapRecord *mr = list_entry(mel, JSMapRecord, link);
                                if (!mr->empty) {
                                    JSValue mk = mr->key;
                                    JSValue mv = mr->value;
                                    mr->empty = true;
                                    if (!s->is_weak)
                                        TJIT_GRAPH_DROP_VAL(mk);
                                    TJIT_GRAPH_DROP_VAL(mv);
                                }
                                if (likely(jrt->map_rec_pool_n < 1024u)) {
                                    TJIT_ASAN_POISON(mr, sizeof(JSMapRecord));
                                    jrt->map_rec_pool[jrt->map_rec_pool_n++] = mr;
                                } else {
                                    js_free_rt(rt, mr);
                                }
                            }
#ifdef QJS_BASELINE_JIT
                            if (s->hash_table != s->inline_buckets)
                                js_free_rt(rt, s->hash_table);
#else
                            js_free_rt(rt, s->hash_table);
#endif
                            cur->u.map_state = NULL;
                            if (likely(jrt->coll_state_pool_n < 256u)) {
                                TJIT_ASAN_POISON(s, sizeof(JSMapState));
                                jrt->coll_state_pool[jrt->coll_state_pool_n++] = s;
                            } else {
                                js_free_rt(rt, s);
                            }
                        }
                        list_del(&cur->header.link);
                        TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                        cur->shape = NULL;
                        JSMallocBlockHeader *ob_mg =
                            container_of(cur, JSMallocBlockHeader, user_data);
                        if (likely(jrt->prom_obj_pool_n < 1024u &&
                                   ob_mg->u.block_idx != JS_ARENA_FREE_NIL &&
                                   ob_mg->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                            JS_HYBRID_YOUNG(&cur->header) = 0;
                            JS_GC_MARK(&cur->header) = 0;
                            JS_REF_COUNT(cur) = 0;
                            jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = cur;
                        } else {
                            js_free_rt(rt, cur);
                        }
                        fast_frees++;
                        goto next_graph_node;
                    }
                }
            }
        }

        /* Non-fast node: if root itself, restore RC and decline; if child, defer to clean post-drain */
        if (fast_frees == 0 && wn == 0 && dn == 0) {
            JS_REF_COUNT(root) = root_orig_rc;
            return 0;
        }
        JS_REF_COUNT(cur) = 1;
        defer[dn++] = JS_MKPTR(JS_TAG_OBJECT, cur);

    next_graph_node:
        if (wn > 0u) {
            cur = work[--wn];
            continue;
        }
        break;
    }

#undef TJIT_GRAPH_DROP_VAL

    if (unlikely(rt->hybrid_gc_report))
        rt->hybrid_gc_fast_frees += fast_frees;
    for (uint32_t di = 0; di < dn; di++)
        JS_FreeValueRT(rt, defer[di]);
    if (unlikely(svn > 0u)) {
        for (uint32_t si = 0; si < svn; si++) {
            JSObject *svo = sv_pend[si];
            if (JS_REF_COUNT(svo) == 1 && (svo->turbo_obj_flags & TJIT_TURBO_SELF_VREF))
                tjit_try_collapse_self_vref_rc1(rt, svo);
        }
    }
    return 1;
}

static __maybe_unused __attribute__((noinline, hot)) int
tjit_try_fast_free_leaf_nonplain(JSRuntime *rt, JSObject *p)
{
#if !defined(ENABLE_DUMPS) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(QJS_DEBUGGER) &&          \
    !defined(FORCE_GC_AT_MALLOC)
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt != NULL)) {
        uint16_t cid = p->class_id;
        if (cid == JS_CLASS_ARRAY) {
            JSShape *fsh = p->shape;
            JSContext *actx = (JSContext *)jrt->arr_pool_ctx;
            uint32_t acnt = (uint32_t)p->u.array.count;
            JSProperty *fprop = p->prop;
            JSValue *avals = p->u.array.u.values;
            if (likely(actx && fsh == actx->array_shape && p->fast_array && p->extensible &&
                       (p->turbo_obj_flags & ~32u) == 0 && acnt <= 63u && fprop != NULL &&
                       avals != NULL && jrt->arr_pool_n < TJIT_ARR_POOL_MAX &&
                       !JS_VALUE_HAS_REF_COUNT(fprop[0].u.value))) {
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(JS_REF_COUNT(fsh) > fsh_min)) {
                    JSMallocBlockHeader *ob = container_of(p, JSMallocBlockHeader, user_data);
                    JSMallocBlockHeader *vb = container_of(avals, JSMallocBlockHeader, user_data);
                    JSMallocBlockHeader *pb = container_of(fprop, JSMallocBlockHeader, user_data);
                    int vb_small = (vb->u.block_idx != JS_ARENA_FREE_NIL &&
                                    vb->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT);
                    int vb_med0 =
                        (vb->u.block_idx == JS_ARENA_FREE_NIL && vb->block_size_idx == 0xf0u);
                    if (likely(ob->u.block_idx != JS_ARENA_FREE_NIL &&
                               ob->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT &&
                               (vb_small || vb_med0) &&
                               (p->turbo_obj_flags == 32u ||
                                (pb->u.block_idx != JS_ARENA_FREE_NIL &&
                                 pb->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT &&
                                 jrt->prop_slots_by_size_idx[pb->block_size_idx] >= 1u)))) {
                        uint32_t vcap = vb_small
                                            ? jrt->val_slots_by_size_idx[vb->block_size_idx]
                                            : (uint32_t)((1024u - sizeof(JSMallocBlockHeader)) /
                                                         sizeof(JSValue));
                        if (likely(vcap >= 8u && vcap <= 63u)) {
                            /* AF2: Single-pass 2-wide progressive element release (halves i.slice() scan in mitt!) */
                            uint32_t ai = 0;
                            for (; ai + 1u < acnt; ai += 2u) {
                                JSValue v0 = avals[ai];
                                JSValue v1 = avals[ai + 1u];
                                int32_t t0 = JS_VALUE_GET_TAG(v0);
                                int32_t t1 = JS_VALUE_GET_TAG(v1);
                                if (likely((t0 | t1) >= 0))
                                    continue;
                                if (t0 < 0) {
                                    void *vp0 = JS_VALUE_GET_PTR(v0);
                                    if (likely(JS_REF_COUNT(vp0) > 1)) {
                                        JS_REF_COUNT(vp0)--;
                                        avals[ai] = JS_UNDEFINED;
                                    } else if (t0 == JS_TAG_STRING &&
                                               likely(tjit_try_fast_free_str_rc1(
                                                   rt, (JSString *)vp0))) {
                                        avals[ai] = JS_UNDEFINED;
                                    } else {
                                        goto leaf_slow_fallback;
                                    }
                                }
                                if (t1 < 0) {
                                    void *vp1 = JS_VALUE_GET_PTR(v1);
                                    if (likely(JS_REF_COUNT(vp1) > 1)) {
                                        JS_REF_COUNT(vp1)--;
                                        avals[ai + 1u] = JS_UNDEFINED;
                                    } else if (t1 == JS_TAG_STRING &&
                                               likely(tjit_try_fast_free_str_rc1(
                                                   rt, (JSString *)vp1))) {
                                        avals[ai + 1u] = JS_UNDEFINED;
                                    } else {
                                        goto leaf_slow_fallback;
                                    }
                                }
                            }
                            if (ai < acnt) {
                                JSValue v0 = avals[ai];
                                int32_t t0 = JS_VALUE_GET_TAG(v0);
                                if (t0 < 0) {
                                    void *vp0 = JS_VALUE_GET_PTR(v0);
                                    if (likely(JS_REF_COUNT(vp0) > 1)) {
                                        JS_REF_COUNT(vp0)--;
                                        avals[ai] = JS_UNDEFINED;
                                    } else if (t0 == JS_TAG_STRING &&
                                               likely(tjit_try_fast_free_str_rc1(
                                                   rt, (JSString *)vp0))) {
                                        avals[ai] = JS_UNDEFINED;
                                    } else {
                                        goto leaf_slow_fallback;
                                    }
                                }
                            }
                            list_del(&p->header.link);
                            JS_REF_COUNT(fsh)--;
                            ob->hybrid_young = 0;
                            ob->mark = 0;
                            p->u.array.u1.size = (int)vcap;
                            JS_REF_COUNT(p) = 0;
                            jrt->arr_pool[jrt->arr_pool_n++] = p;
                            return 1;
                        }
                    }
                }
            }
        } else if (cid == JS_CLASS_OBJECT) {
            JSShape *fsh = p->shape;
            uint32_t fpcnt = (uint32_t)fsh->prop_count;
            JSProperty *fprop = p->prop;
            if (likely(!p->is_exotic && (p->turbo_obj_flags & ~32u) == 0 && fpcnt <= 28u &&
                       (fpcnt == 0u || fprop != NULL))) {
                int sh_norm = 1;
                if (fpcnt > 0u) {
                    uint32_t nslot = TJIT_NORM_SH_SLOT(fsh);
                    if (unlikely(jrt->norm_sh_cache[nslot] != (void *)fsh)) {
                        JSShapeProperty *fpr = get_shape_prop(fsh);
                        for (uint32_t pi = 0; pi < fpcnt; pi++) {
                            if (unlikely(fpr[pi].flags & JS_PROP_TMASK)) {
                                sh_norm = 0;
                                break;
                            }
                        }
                        if (likely(sh_norm && JS_REF_COUNT(fsh) > 1))
                            jrt->norm_sh_cache[nslot] = fsh;
                    }
                }
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(sh_norm && JS_REF_COUNT(fsh) > fsh_min)) {
                    int pv_ok = 1;
                    int has_rc1_str = 0;
                    for (uint32_t fi = 0; fi < fpcnt; fi++) {
                        JSValue pv = fprop[fi].u.value;
                        int32_t ptag = JS_VALUE_GET_TAG(pv);
                        if (ptag >= 0)
                            continue;
                        void *vp = JS_VALUE_GET_PTR(pv);
                        if (likely(JS_REF_COUNT(vp) > 1))
                            continue;
                        if (ptag == JS_TAG_STRING && JS_REF_COUNT(vp) == 1 &&
                            !((JSString *)vp)->atom_type &&
                            (((JSString *)vp)->kind == JS_STRING_KIND_NORMAL ||
                             ((JSString *)vp)->kind == JS_STRING_KIND_SLICE)) {
                            has_rc1_str = 1;
                            continue;
                        }
                        pv_ok = 0;
                        break;
                    }
                    if (likely(pv_ok)) {
                        if (!fprop) {
                            JSMallocBlockHeader *ob0 =
                                container_of(p, JSMallocBlockHeader, user_data);
                            if (likely(fsh->prop_size == 0 && p->turbo_obj_flags == 0 &&
                                       !p->u.opaque && jrt->prom_obj_pool_n < 1024u &&
                                       ob0->u.block_idx != JS_ARENA_FREE_NIL &&
                                       ob0->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                                list_del(&p->header.link);
                                JS_REF_COUNT(fsh)--;
                                p->shape = NULL;
                                ob0->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
                                ob0->hybrid_young = 0;
                                ob0->mark = 0;
                                JS_REF_COUNT(p) = 0;
                                jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
                                return 1;
                            }
                        } else {
                            JSMallocBlockHeader *ob =
                                container_of(p, JSMallocBlockHeader, user_data);
                            int bkt = -1;
                            if (likely(ob->u.block_idx != JS_ARENA_FREE_NIL &&
                                       ob->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                                size_t ioff = (sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) &
                                              ~(size_t)15u;
                                if (p->turbo_obj_flags == 32u &&
                                    (const uint8_t *)fprop == (const uint8_t *)p + ioff) {
                                    uint32_t icap =
                                        ((const TJitInlinePropHdr *)((const uint8_t *)p + ioff -
                                                                     sizeof(TJitInlinePropHdr)))
                                            ->property_capacity;
                                    bkt = (icap >= 28u)   ? 4
                                          : (icap >= 16u) ? 3
                                          : (icap >= 8u)  ? 2
                                          : (icap >= 4u)  ? 1
                                          : (icap >= 2u)  ? 0
                                                          : -1;
                                } else {
                                    JSMallocBlockHeader *pb =
                                        container_of(fprop, JSMallocBlockHeader, user_data);
                                    if (likely(pb->u.block_idx != JS_ARENA_FREE_NIL &&
                                               pb->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                                        uint8_t tb = jrt->prop_bkt_by_size_idx[pb->block_size_idx];
                                        bkt = (tb <= 4u) ? (int)tb : -1;
                                    }
                                }
                            }
                            if (likely(bkt >= 0 && jrt->obj_pool_n[bkt] < 2048u)) {
                                if (!has_rc1_str) {
                                    for (uint32_t fi = 0; fi < fpcnt; fi++) {
                                        if (JS_VALUE_HAS_REF_COUNT(fprop[fi].u.value)) {
                                            JS_REF_COUNT(JS_VALUE_GET_PTR(fprop[fi].u.value))--;
                                            fprop[fi].u.value = JS_UNDEFINED;
                                        }
                                    }
                                } else {
                                    for (uint32_t fi = 0; fi < fpcnt; fi++) {
                                        JSValue pv = fprop[fi].u.value;
                                        if (JS_VALUE_HAS_REF_COUNT(pv)) {
                                            void *vp = JS_VALUE_GET_PTR(pv);
                                            fprop[fi].u.value = JS_UNDEFINED;
                                            if (JS_REF_COUNT(vp) > 1)
                                                JS_REF_COUNT(vp)--;
                                            else if (!tjit_try_fast_free_str_rc1(rt,
                                                                                 (JSString *)vp))
                                                JS_FreeValueRT(rt, pv);
                                        }
                                    }
                                }
                                list_del(&p->header.link);
                                JS_REF_COUNT(fsh)--;
                                ob->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
                                ob->hybrid_young = 0;
                                ob->mark = 0;
                                p->extensible = 1;
                                p->free_mark = 0;
                                p->is_constructor = 0;
                                p->is_uncatchable_error = 0;
                                p->tmp_mark = 0;
                                p->is_HTMLDDA = 0;
                                p->u.opaque = NULL;
                                JS_REF_COUNT(p) = 0;
                                jrt->obj_pool[bkt][jrt->obj_pool_n[bkt]++] = p;
                                return 1;
                            }
                        }
                    }
                }
            }
        } else if (cid == JS_CLASS_BYTECODE_FUNCTION) {
            JSShape *csh = p->shape;
            JSFunctionBytecode *cb = p->u.func.function_bytecode;
            int is_pclos = (csh == (JSShape *)jrt->clos_proto_tmpl_shape);
            if (likely((p->turbo_obj_flags & TJIT_TURBO_FAST_CLOS) == TJIT_TURBO_FAST_CLOS &&
                       p->extensible && !p->u.func.home_object &&
                       (csh == (JSShape *)jrt->clos_tmpl_shape || is_pclos) &&
                       (is_pclos
                            ? (jrt->clos_proto_pool_n < TJIT_CLOS_POOL_MAX && csh->prop_count == 3)
                            : (jrt->clos_pool_n < TJIT_CLOS_POOL_MAX && csh->prop_count == 2)) &&
                       cb != NULL && JS_REF_COUNT(cb) > 1 && cb->closure_var_count <= 4)) {
                JSContext *tctx =
                    (JSContext *)(is_pclos ? jrt->clos_proto_tmpl_ctx : jrt->clos_tmpl_ctx);
                JSContext *rlm_p = is_pclos ? js_autoinit_get_realm(&p->prop[2]) : NULL;
                if (likely(tctx && (tctx->closure_template_mode & 5u) == 5u &&
                           tctx->closure_template_shapes[is_pclos] == csh &&
                           !JS_VALUE_HAS_REF_COUNT(p->prop[0].u.value) &&
                           (!is_pclos || (rlm_p && JS_REF_COUNT(rlm_p) > 1)))) {
                    JSValue nm_v = p->prop[1].u.value;
                    void *nm_p = JS_VALUE_HAS_REF_COUNT(nm_v) ? JS_VALUE_GET_PTR(nm_v) : NULL;
                    uint32_t cvc = (uint32_t)cb->closure_var_count;
                    if (likely(!nm_p || JS_REF_COUNT(nm_p) > 1)) {
                        if (cvc <= 1u) {
                            JSVarRef *vr0 = (cvc == 1u) ? ((JSVarRef **)(p + 1))[0] : NULL;
                            if (!vr0 || JS_REF_COUNT(vr0) > 1) {
                                if (is_pclos)
                                    JS_REF_COUNT(rlm_p)--;
                                if (nm_p)
                                    JS_REF_COUNT(nm_p)--;
                                if (vr0)
                                    JS_REF_COUNT(vr0)--;
                                list_del(&p->header.link);
                                JS_REF_COUNT(cb)--;
                                p->u.func.function_bytecode = NULL;
                                JS_HYBRID_YOUNG(&p->header) = 0;
                                JS_GC_MARK(&p->header) = 0;
                                JS_REF_COUNT(p) = 0;
                                if (is_pclos)
                                    jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
                                else
                                    jrt->clos_pool[jrt->clos_pool_n++] = p;
                                return 1;
                            } else if (JS_REF_COUNT(vr0) == 1 &&
                                       likely(!vr0->is_coro &&
                                              jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                void *vrv_p =
                                    (vr0->is_detached && JS_VALUE_HAS_REF_COUNT(vr0->value))
                                        ? JS_VALUE_GET_PTR(vr0->value)
                                        : NULL;
                                if (likely(!vrv_p ||
                                           JS_REF_COUNT(vrv_p) > (1 + (vrv_p == nm_p ? 1 : 0)))) {
                                    if (is_pclos)
                                        JS_REF_COUNT(rlm_p)--;
                                    if (nm_p)
                                        JS_REF_COUNT(nm_p)--;
                                    if (!vr0->is_detached) {
                                        vr0->stack_frame->var_refs[vr0->var_ref_idx] = NULL;
                                    } else {
                                        list_del(&vr0->header.link);
                                        JS_HYBRID_YOUNG(&vr0->header) = 0;
                                        JS_GC_MARK(&vr0->header) = 0;
                                        if (vrv_p)
                                            JS_REF_COUNT(vrv_p)--;
                                    }
                                    JS_REF_COUNT(vr0) = 0;
                                    jrt->vref_pool[jrt->vref_pool_n++] = vr0;
                                    list_del(&p->header.link);
                                    JS_REF_COUNT(cb)--;
                                    p->u.func.function_bytecode = NULL;
                                    JS_HYBRID_YOUNG(&p->header) = 0;
                                    JS_GC_MARK(&p->header) = 0;
                                    JS_REF_COUNT(p) = 0;
                                    if (is_pclos)
                                        jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
                                    else
                                        jrt->clos_pool[jrt->clos_pool_n++] = p;
                                    return 1;
                                }
                            }
                        } else if (likely(jrt->vref_pool_n + cvc <= TJIT_VREF_POOL_MAX)) {
                            /* AE1: Inline 2..4-capture closure recycling (mitt 2-capture listeners, zod/superstruct) */
                            JSVarRef **vrs = (JSVarRef **)(p + 1);
                            int ok_m = 1;
                            for (uint32_t vi = 0; vi < cvc; vi++) {
                                JSVarRef *vr = vrs[vi];
                                if (!vr)
                                    continue;
                                for (uint32_t pj = 0; pj < vi; pj++) {
                                    if (unlikely(vrs[pj] == vr)) {
                                        ok_m = 0;
                                        break;
                                    }
                                }
                                if (unlikely(!ok_m))
                                    break;
                                if (JS_REF_COUNT(vr) == 1) {
                                    if (unlikely(vr->is_coro)) {
                                        ok_m = 0;
                                        break;
                                    }
                                    if (vr->is_detached && JS_VALUE_HAS_REF_COUNT(vr->value)) {
                                        void *vp = JS_VALUE_GET_PTR(vr->value);
                                        if (unlikely(JS_REF_COUNT(vp) <=
                                                     (int32_t)(cvc + (vp == nm_p ? 1u : 0u)))) {
                                            ok_m = 0;
                                            break;
                                        }
                                    }
                                } else if (unlikely(JS_REF_COUNT(vr) < 1)) {
                                    ok_m = 0;
                                    break;
                                }
                            }
                            if (likely(ok_m)) {
                                if (is_pclos)
                                    JS_REF_COUNT(rlm_p)--;
                                if (nm_p)
                                    JS_REF_COUNT(nm_p)--;
                                for (uint32_t vi = 0; vi < cvc; vi++) {
                                    JSVarRef *vr = vrs[vi];
                                    if (vr && --JS_REF_COUNT(vr) == 0) {
                                        if (!vr->is_detached) {
                                            vr->stack_frame->var_refs[vr->var_ref_idx] = NULL;
                                        } else {
                                            list_del(&vr->header.link);
                                            JS_HYBRID_YOUNG(&vr->header) = 0;
                                            JS_GC_MARK(&vr->header) = 0;
                                            if (JS_VALUE_HAS_REF_COUNT(vr->value))
                                                JS_REF_COUNT(JS_VALUE_GET_PTR(vr->value))--;
                                        }
                                        jrt->vref_pool[jrt->vref_pool_n++] = vr;
                                    }
                                }
                                list_del(&p->header.link);
                                JS_REF_COUNT(cb)--;
                                p->u.func.function_bytecode = NULL;
                                JS_HYBRID_YOUNG(&p->header) = 0;
                                JS_GC_MARK(&p->header) = 0;
                                JS_REF_COUNT(p) = 0;
                                if (is_pclos)
                                    jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
                                else
                                    jrt->clos_pool[jrt->clos_pool_n++] = p;
                                return 1;
                            }
                        }
                    }
                }
            }
        } else if (cid == JS_CLASS_REGEXP) {
            /* AM4c: Inline JS_CLASS_REGEXP RC==1 -> regexp_pool[32] (eliminates 48,000 OP_regexp graph frees in slugify!) */
            JSShape *fsh = p->shape;
            JSProperty *fprop = p->prop;
            JSString *rbc = p->u.regexp.bytecode;
            JSString *rpat = p->u.regexp.pattern;
            if (likely(!p->is_exotic && p->extensible && (p->turbo_obj_flags & ~32u) == 0 &&
                       fsh->prop_count == 1 && fprop != NULL &&
                       !(get_shape_prop(fsh)[0].flags & JS_PROP_TMASK) &&
                       !JS_VALUE_HAS_REF_COUNT(fprop[0].u.value) && rbc != NULL && rpat != NULL &&
                       JS_REF_COUNT(rbc) > 1 && JS_REF_COUNT(rpat) > 1)) {
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(JS_REF_COUNT(fsh) > fsh_min)) {
                    list_del(&p->header.link);
                    JS_REF_COUNT(rbc)--;
                    JS_REF_COUNT(rpat)--;
                    if (likely(jrt->regexp_pool_n < TJIT_REGEXP_POOL_MAX)) {
                        JS_HYBRID_YOUNG(&p->header) = 0;
                        JS_GC_MARK(&p->header) = 0;
                        p->u.opaque = NULL;
                        JS_REF_COUNT(p) = 0;
                        jrt->regexp_pool[jrt->regexp_pool_n++] = p;
                        return 1;
                    }
                    JS_REF_COUNT(fsh)--;
                    p->class_id = JS_CLASS_OBJECT;
                    p->u.opaque = NULL;
                    if (!tjit_try_recycle_plain_obj(rt, p, fprop)) {
                        if (!tjit_obj_inline_prop_current(p))
                            js_free_rt(rt, fprop);
                        js_free_rt(rt, p);
                    }
                    return 1;
                }
            }
        }
    }
leaf_slow_fallback:;
#endif
    return tjit_try_fast_free_leaf_obj_slow(rt, p);
}

static inline int tjit_try_fast_free_leaf_obj(JSRuntime *rt, JSObject *p)
{
#if !defined(ENABLE_DUMPS) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(QJS_DEBUGGER) &&          \
    !defined(FORCE_GC_AT_MALLOC)
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled &&
               ((rt->fast_pool_ok & !rt->in_free & (rt->gc_phase == JS_GC_PHASE_NONE) &
                 !rt->hybrid_free_active & !rt->hybrid_gc_report) != 0) &&
               rt->malloc_state.malloc_limit == 0 && !p->is_prototype && !p->first_weak_ref)) {
        if (likely(p->class_id == JS_CLASS_OBJECT)) {
            JSShape *fsh = p->shape;
            uint32_t fpcnt = (uint32_t)fsh->prop_count;
            JSProperty *fprop = p->prop;
            if (likely(
                    !p->is_exotic && (p->turbo_obj_flags & ~32u) == 0 && fpcnt <= 4u &&
                    (fpcnt == 0u || (fprop != NULL &&
                                     jrt->norm_sh_cache[TJIT_NORM_SH_SLOT(fsh)] == (void *)fsh)))) {
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(JS_REF_COUNT(fsh) > fsh_min)) {
                    int pv_ok = 1;
                    for (uint32_t fi = 0; fi < fpcnt; fi++) {
                        JSValue pv = fprop[fi].u.value;
                        if (JS_VALUE_HAS_REF_COUNT(pv) &&
                            unlikely(JS_REF_COUNT(JS_VALUE_GET_PTR(pv)) <= 1)) {
                            pv_ok = 0;
                            break;
                        }
                    }
                    if (likely(pv_ok)) {
                        JSMallocBlockHeader *ob = container_of(p, JSMallocBlockHeader, user_data);
                        if (!fprop) {
                            if (likely(fsh->prop_size == 0 && p->turbo_obj_flags == 0 &&
                                       !p->u.opaque && jrt->prom_obj_pool_n < 1024u &&
                                       ob->u.block_idx != JS_ARENA_FREE_NIL &&
                                       ob->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                                list_del(&p->header.link);
                                JS_REF_COUNT(fsh)--;
                                p->shape = NULL;
                                ob->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
                                ob->hybrid_young = 0;
                                ob->mark = 0;
                                JS_REF_COUNT(p) = 0;
                                jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
                                return 1;
                            }
                        } else if (likely(ob->u.block_idx != JS_ARENA_FREE_NIL &&
                                          ob->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                            int bkt = -1;
                            size_t ioff =
                                (sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
                            if (p->turbo_obj_flags == 32u &&
                                (const uint8_t *)fprop == (const uint8_t *)p + ioff) {
                                uint32_t icap =
                                    ((const TJitInlinePropHdr *)((const uint8_t *)p + ioff -
                                                                 sizeof(TJitInlinePropHdr)))
                                        ->property_capacity;
                                bkt = (icap >= 28u)   ? 4
                                      : (icap >= 16u) ? 3
                                      : (icap >= 8u)  ? 2
                                      : (icap >= 4u)  ? 1
                                      : (icap >= 2u)  ? 0
                                                      : -1;
                            } else {
                                JSMallocBlockHeader *pb =
                                    container_of(fprop, JSMallocBlockHeader, user_data);
                                if (likely(pb->u.block_idx != JS_ARENA_FREE_NIL &&
                                           pb->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                                    uint8_t tb = jrt->prop_bkt_by_size_idx[pb->block_size_idx];
                                    bkt = (tb <= 4u) ? (int)tb : -1;
                                }
                            }
                            if (likely(bkt >= 0 && jrt->obj_pool_n[bkt] < 2048u)) {
                                for (uint32_t fi = 0; fi < fpcnt; fi++) {
                                    if (JS_VALUE_HAS_REF_COUNT(fprop[fi].u.value)) {
                                        JS_REF_COUNT(JS_VALUE_GET_PTR(fprop[fi].u.value))--;
                                        fprop[fi].u.value = JS_UNDEFINED;
                                    }
                                }
                                list_del(&p->header.link);
                                JS_REF_COUNT(fsh)--;
                                ob->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
                                ob->hybrid_young = 0;
                                ob->mark = 0;
                                p->extensible = 1;
                                p->free_mark = 0;
                                p->is_constructor = 0;
                                p->is_uncatchable_error = 0;
                                p->tmp_mark = 0;
                                p->is_HTMLDDA = 0;
                                p->u.opaque = NULL;
                                JS_REF_COUNT(p) = 0;
                                jrt->obj_pool[bkt][jrt->obj_pool_n[bkt]++] = p;
                                return 1;
                            }
                        }
                    }
                }
            }
        }
        return tjit_try_fast_free_leaf_nonplain(rt, p);
    }
    return tjit_try_fast_free_leaf_obj_slow(rt, p);
#else
    return tjit_try_fast_free_leaf_obj_slow(rt, p);
#endif
}

/* AI2: Zero-barrier synchronous 1-hop `letrec` self-VarRef & Star-method closure-cycle collapse!
 * Fired ONLY when a `TJIT_TURBO_SELF_VREF`-tagged JSObject's ref_count drops `2 -> 1`.
 * Proves in bounded O(prop_count) that 100% of remaining references to `obj` and `vr_self` are
 * internal to `obj` + its `rc == 1` method closures (`EarleyBoyer` rule_loop, `qs` SideChannel,
 * `hono` Context), breaks `vr_self->value = JS_UNDEFINED`, and recycles the entire subgraph into
 * TJIT pools before minor GC ever triggers. */
static __attribute__((noinline)) void tjit_try_collapse_self_vref_rc1(JSRuntime *rt, JSObject *obj)
{
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return;
#endif
    if (unlikely(JS_REF_COUNT(obj) != 1 || !(obj->turbo_obj_flags & TJIT_TURBO_SELF_VREF) ||
                 obj->is_prototype || obj->first_weak_ref || rt->in_free ||
                 rt->gc_phase != JS_GC_PHASE_NONE || rt->hybrid_free_active))
        return;

    uint16_t cid = obj->class_id;
    if (cid == JS_CLASS_BYTECODE_FUNCTION) {
        JSFunctionBytecode *cb = obj->u.func.function_bytecode;
        JSVarRef **vrs = obj->u.func.var_refs;
        if (unlikely(!cb || !vrs || cb->closure_var_count <= 0 || cb->closure_var_count > 16))
            return;
        uint32_t cvc = (uint32_t)cb->closure_var_count;
        JSVarRef *vr_self = NULL;
        uint32_t k_self = 0;
        for (uint32_t vi = 0; vi < cvc; vi++) {
            JSVarRef *vr = vrs[vi];
            if (vr && vr->is_detached && !vr->is_coro &&
                JS_VALUE_GET_TAG(vr->value) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(vr->value) == obj) {
                if (unlikely(vr_self != NULL && vr_self != vr))
                    return;
                vr_self = vr;
                k_self++;
            }
        }
        if (vr_self != NULL && (uint32_t)JS_REF_COUNT(vr_self) == k_self) {
            obj->turbo_obj_flags &= ~TJIT_TURBO_SELF_VREF;
            vr_self->value = JS_UNDEFINED;
            if (!tjit_try_fast_free_leaf_obj(rt, obj) && !tjit_try_fast_free_obj_graph(rt, obj))
                JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, obj));
        }
        return;
    }

    if (cid == JS_CLASS_OBJECT && !obj->is_exotic && obj->shape != NULL && obj->prop != NULL) {
        JSShape *sh = obj->shape;
        uint32_t pcnt = (uint32_t)sh->prop_count;
        if (unlikely(pcnt == 0u || pcnt > 28u))
            return;
        TJitRuntime *jrt = rt->tjit_rt;
        int sh_norm = (jrt && jrt->norm_sh_cache[TJIT_NORM_SH_SLOT(sh)] == (void *)sh);
        const JSShapeProperty *fpr = sh_norm ? NULL : get_shape_prop(sh);
        JSProperty *prop = obj->prop;
        JSVarRef *vr_self = NULL;
        uint32_t k_self = 0;
        for (uint32_t pi = 0; pi < pcnt; pi++) {
            if (fpr && unlikely((fpr[pi].flags & JS_PROP_TMASK) != 0))
                continue;
            JSValue pv = prop[pi].u.value;
            if (JS_VALUE_GET_TAG(pv) != JS_TAG_OBJECT)
                continue;
            JSObject *co = JS_VALUE_GET_OBJ(pv);
            if (co->class_id != JS_CLASS_BYTECODE_FUNCTION || JS_REF_COUNT(co) != 1 ||
                co->is_prototype || co->first_weak_ref)
                continue;
            JSFunctionBytecode *ccb = co->u.func.function_bytecode;
            JSVarRef **cvrs = co->u.func.var_refs;
            if (!ccb || !cvrs || ccb->closure_var_count <= 0 || ccb->closure_var_count > 16)
                continue;
            uint32_t ccvc = (uint32_t)ccb->closure_var_count;
            for (uint32_t vi = 0; vi < ccvc; vi++) {
                JSVarRef *vr = cvrs[vi];
                if (vr && vr->is_detached && !vr->is_coro &&
                    JS_VALUE_GET_TAG(vr->value) == JS_TAG_OBJECT &&
                    JS_VALUE_GET_OBJ(vr->value) == obj) {
                    if (unlikely(vr_self != NULL && vr_self != vr))
                        return;
                    vr_self = vr;
                    k_self++;
                }
            }
        }
        if (vr_self != NULL && (uint32_t)JS_REF_COUNT(vr_self) == k_self) {
            obj->turbo_obj_flags &= ~TJIT_TURBO_SELF_VREF;
            vr_self->value = JS_UNDEFINED;
            if (!tjit_try_fast_free_obj_graph(rt, obj))
                JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, obj));
        }
    }
}

static inline void tjit_free_heap_vrefs_for_sf(JSRuntime *rt, JSStackFrame *sf)
{
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(!jrt || !jrt->heap_vrefs_list))
        return;
    TJitHeapVrefsNode **pp = (TJitHeapVrefsNode **)&jrt->heap_vrefs_list;
    while (*pp) {
        TJitHeapVrefsNode *n = *pp;
        if (n->sf == sf) {
            *pp = n->next;
            sf->var_refs = NULL;
            sf->var_ref_count = 0;
            js_free_rt(rt, n);
            return;
        }
        pp = &n->next;
    }
}

/* AI2: Frame-exit `close_var_refs` hook:
 *   1. Non-escaping local `letrec` closures (`EarleyBoyer` rule_loop, `micromark` helpers) & non-escaping
 *      local Star hubs (`JS_REF_COUNT(obj) == 1` in owned `sf->var_buf` + `JS_REF_COUNT(vr) == 1 + k_self`)
 *      are detached as `JS_UNDEFINED` and recycled synchronously BEFORE any detached cycle is ever formed!
 *   2. Escaping self-captured closures & Star hubs (`qs` SideChannel, `hono` Context) are stamped with
 *      `TJIT_TURBO_SELF_VREF` (0x01u) so they collapse synchronously when their last external owner drops `2 -> 1`. */
static void tjit_close_var_refs_fast(JSRuntime *rt, JSStackFrame *sf)
{
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->gc_phase != JS_GC_PHASE_NONE || rt->hybrid_free_active ||
                 sf->cur_gc_obj != NULL || sf->var_refs == NULL || sf->var_ref_count == 0)) {
        close_var_refs(rt, sf);
        tjit_free_heap_vrefs_for_sf(rt, sf);
        return;
    }

    JSObject *dead_objs[8];
    uint32_t n_dead = 0;
    JSValue *vbuf = sf->var_buf;
    uint32_t vcnt = 0;
    if (vbuf != NULL && JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT) {
        JSObject *fo = JS_VALUE_GET_OBJ(sf->cur_func);
        if (fo->class_id == JS_CLASS_BYTECODE_FUNCTION && fo->u.func.function_bytecode != NULL) {
            JSFunctionBytecode *fb = fo->u.func.function_bytecode;
            if (!(fb->tjit_code && (fb->tjit_code->flags & TJIT_FLAG_NO_REF_LOCALS)))
                vcnt = (uint32_t)fb->var_count;
        }
    }

    uint32_t vrc = (uint32_t)sf->var_ref_count;
    JSVarRef **s_vrs = sf->var_refs;
    for (uint32_t i = 0; i < vrc; i++) {
        JSVarRef *vr = s_vrs[i];
        if (!vr || vr->is_detached || vr->is_coro || !vr->pvalue)
            continue;
        int32_t vr_rc = JS_REF_COUNT(vr);
        if (vr_rc < 1)
            continue;
        JSValue val = *vr->pvalue;
        if (JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT)
            continue;
        JSObject *obj = JS_VALUE_GET_OBJ(val);
        if (unlikely(obj->is_prototype || obj->first_weak_ref))
            continue;
        uint16_t cid = obj->class_id;
        uint32_t k_self = 0;
        if (cid == JS_CLASS_BYTECODE_FUNCTION) {
            JSFunctionBytecode *cb = obj->u.func.function_bytecode;
            JSVarRef **cvrs = obj->u.func.var_refs;
            if (cb && cvrs && cb->closure_var_count > 0 && cb->closure_var_count <= 16) {
                for (int vi = 0; vi < cb->closure_var_count; vi++) {
                    if (cvrs[vi] == vr)
                        k_self++;
                }
            }
        } else if (cid == JS_CLASS_OBJECT && !obj->is_exotic && obj->shape != NULL &&
                   obj->prop != NULL) {
            uint32_t pcnt = (uint32_t)obj->shape->prop_count;
            if (pcnt >= 1u && pcnt <= 28u) {
                const JSShapeProperty *fpr = get_shape_prop(obj->shape);
                for (uint32_t pi = 0; pi < pcnt; pi++) {
                    if (unlikely((fpr[pi].flags & JS_PROP_TMASK) != 0))
                        continue;
                    JSValue pv = obj->prop[pi].u.value;
                    if (JS_VALUE_GET_TAG(pv) != JS_TAG_OBJECT)
                        continue;
                    JSObject *co = JS_VALUE_GET_OBJ(pv);
                    if (co->class_id != JS_CLASS_BYTECODE_FUNCTION || JS_REF_COUNT(co) != 1 ||
                        co->is_prototype || co->first_weak_ref)
                        continue;
                    JSFunctionBytecode *ccb = co->u.func.function_bytecode;
                    JSVarRef **cvrs = co->u.func.var_refs;
                    if (!ccb || !cvrs || ccb->closure_var_count <= 0 || ccb->closure_var_count > 16)
                        continue;
                    for (int vi = 0; vi < ccb->closure_var_count; vi++) {
                        if (cvrs[vi] == vr)
                            k_self++;
                    }
                }
            }
        }
        if (k_self == 0u)
            continue;

        /* Note: In QuickJS, sf->var_refs[i] is a weak backpointer (0 refcount on vr);
         * vr_rc is the EXACT number of closure var_refs[] entries referencing vr! */
        int in_owned_vbuf = (vcnt > 0 && vr->pvalue >= vbuf && vr->pvalue < vbuf + vcnt);
        if (JS_REF_COUNT(obj) == 1 && in_owned_vbuf && (uint32_t)vr_rc == k_self && n_dead < 8u) {
            *vr->pvalue = JS_UNDEFINED;
            dead_objs[n_dead++] = obj;
            continue;
        }

        /* Escaping self-referencing closure or Star-method hub: stamp 0x01u for 2->1 synchronous collapse! */
        obj->turbo_obj_flags |= TJIT_TURBO_SELF_VREF;
    }

    close_var_refs(rt, sf);
    tjit_free_heap_vrefs_for_sf(rt, sf);

    for (uint32_t d = 0; d < n_dead; d++) {
        JSObject *dobj = dead_objs[d];
        if (!tjit_try_fast_free_leaf_obj(rt, dobj) && !tjit_try_fast_free_obj_graph(rt, dobj))
            JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, dobj));
    }
}

static __attribute__((noinline, hot)) int tjit_try_fast_free_leaf_obj_slow(JSRuntime *rt,
                                                                           JSObject *p)
{
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return 0;
#endif
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) || rt->in_free ||
                 rt->gc_phase != JS_GC_PHASE_NONE || rt->hybrid_free_active ||
                 rt->hybrid_sync_free_budget != 0 || rt->malloc_state.malloc_limit != 0))
        return 0;

    uint16_t cid = p->class_id;
    if (unlikely(p->turbo_obj_flags & TJIT_TURBO_SELF_VREF))
        p->turbo_obj_flags &= ~TJIT_TURBO_SELF_VREF;
    if (likely(cid == JS_CLASS_OBJECT)) {
        if (likely(!p->is_exotic && !p->is_prototype && !p->first_weak_ref &&
                   ((p->turbo_obj_flags & ~32u) == 0 || p->turbo_obj_flags == TJIT_TURBO_CAP64))) {
            JSShape *fsh = p->shape;
            uint32_t fpcnt = (uint32_t)fsh->prop_count;
            JSProperty *fprop = p->prop;
            if (likely(fpcnt <= 32u && (fpcnt == 0u || fprop != NULL))) {
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                    if (fpcnt > 0u) {
                        uint32_t nslot = TJIT_NORM_SH_SLOT(fsh);
                        if (unlikely(jrt->norm_sh_cache[nslot] != (void *)fsh)) {
                            JSShapeProperty *fpr = get_shape_prop(fsh);
                            for (uint32_t pi = 0; pi < fpcnt; pi++) {
                                if (unlikely(fpr[pi].flags & JS_PROP_TMASK))
                                    return 0;
                            }
                            if (likely(JS_REF_COUNT(fsh) > 1))
                                jrt->norm_sh_cache[nslot] = fsh;
                        }
                        for (uint32_t fi = 0; fi < fpcnt; fi++) {
                            JSValue pv = fprop[fi].u.value;
                            if (JS_VALUE_HAS_REF_COUNT(pv)) {
                                void *vp = JS_VALUE_GET_PTR(pv);
                                if (likely(JS_REF_COUNT(vp) > 1)) {
                                    JS_REF_COUNT(vp)--;
                                    fprop[fi].u.value = JS_UNDEFINED;
                                } else {
                                    int32_t ptag = JS_VALUE_GET_TAG(pv);
                                    if (ptag == JS_TAG_STRING &&
                                        likely(tjit_try_fast_free_str_rc1(rt, (JSString *)vp))) {
                                        fprop[fi].u.value = JS_UNDEFINED;
                                    } else if (ptag == JS_TAG_BIG_INT) {
                                        fprop[fi].u.value = JS_UNDEFINED;
                                        JS_REF_COUNT(vp) = 0;
                                        qjs_bigint_pool_put(rt, (JSBigInt *)vp);
                                    } else {
                                        return tjit_try_fast_free_obj_graph(rt, p);
                                    }
                                }
                            }
                        }
                    }
                    int z_cap = (fsh->prop_size == 0 && fpcnt == 0u);
                    list_del(&p->header.link);
                    TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                    if (!fprop && z_cap && p->turbo_obj_flags == 0 && !p->u.opaque &&
                        !tjit_obj_inline_prop_current(p) && jrt->prom_obj_pool_n < 1024u) {
                        JSMallocBlockHeader *ob_z = container_of(p, JSMallocBlockHeader, user_data);
                        if (likely(ob_z->u.block_idx != JS_ARENA_FREE_NIL &&
                                   ob_z->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                            p->shape = NULL;
                            ob_z->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
                            ob_z->hybrid_young = 0;
                            ob_z->mark = 0;
                            JS_REF_COUNT(p) = 0;
                            jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
                        } else {
                            js_free_rt(rt, p);
                        }
                    } else if (!(fprop && tjit_try_recycle_plain_obj(rt, p, fprop))) {
                        if (fprop && !tjit_obj_inline_prop_current(p))
                            js_free_rt(rt, fprop);
                        js_free_rt(rt, p);
                    }
                    if (unlikely(rt->hybrid_gc_report))
                        rt->hybrid_gc_fast_frees++;
                    return 1;
                }
            }
        }
    } else if (cid == JS_CLASS_ARRAY) {
        if (likely(p->fast_array && !p->is_prototype && !p->first_weak_ref &&
                   (p->turbo_obj_flags & ~32u) == 0)) {
            JSShape *fsh = p->shape;
            uint32_t fpcnt = (uint32_t)fsh->prop_count;
            uint32_t acnt = (uint32_t)p->u.array.count;
            JSProperty *fprop = p->prop;
            JSValue *avals = p->u.array.u.values;
            if (likely(fpcnt >= 1u && fpcnt <= 4u && acnt <= 1024u && fprop != NULL &&
                       (acnt == 0u || avals != NULL) &&
                       !JS_VALUE_HAS_REF_COUNT(fprop[0].u.value))) {
                int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                    (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                    1;
#endif
                if (likely(TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                    uint32_t nslot = TJIT_NORM_SH_SLOT(fsh);
                    if (unlikely(jrt->norm_sh_cache[nslot] != (void *)fsh)) {
                        JSShapeProperty *fpr = get_shape_prop(fsh);
                        for (uint32_t pi = 0; pi < fpcnt; pi++) {
                            if (unlikely(fpr[pi].flags & JS_PROP_TMASK))
                                return 0;
                        }
                        if (likely(JS_REF_COUNT(fsh) > 1))
                            jrt->norm_sh_cache[nslot] = fsh;
                    }
                    for (uint32_t pi = 1u; pi < fpcnt; pi++) {
                        JSValue pv = fprop[pi].u.value;
                        if (JS_VALUE_HAS_REF_COUNT(pv)) {
                            void *vp = JS_VALUE_GET_PTR(pv);
                            if (likely(JS_REF_COUNT(vp) > 1)) {
                                JS_REF_COUNT(vp)--;
                                fprop[pi].u.value = JS_UNDEFINED;
                            } else if (JS_VALUE_GET_TAG(pv) == JS_TAG_STRING &&
                                       likely(tjit_try_fast_free_str_rc1(rt, (JSString *)vp))) {
                                fprop[pi].u.value = JS_UNDEFINED;
                            } else {
                                return tjit_try_fast_free_obj_graph(rt, p);
                            }
                        }
                    }
                    for (uint32_t ai = 0; ai < acnt;) {
                        if (ai + 1u < acnt && (((int32_t)JS_VALUE_GET_TAG(avals[ai]) |
                                                (int32_t)JS_VALUE_GET_TAG(avals[ai + 1u])) >= 0)) {
                            ai += 2u;
                            continue;
                        }
                        JSValue av = avals[ai];
                        if (JS_VALUE_HAS_REF_COUNT(av)) {
                            void *vp = JS_VALUE_GET_PTR(av);
                            if (likely(JS_REF_COUNT(vp) > 1)) {
                                JS_REF_COUNT(vp)--;
                                avals[ai] = JS_UNDEFINED;
                            } else {
                                int32_t atag = JS_VALUE_GET_TAG(av);
                                if (atag == JS_TAG_STRING &&
                                    likely(tjit_try_fast_free_str_rc1(rt, (JSString *)vp))) {
                                    avals[ai] = JS_UNDEFINED;
                                } else if (atag == JS_TAG_OBJECT && JS_REF_COUNT(vp) == 1 &&
                                           JS_GC_TYPE((JSGCObjectHeader *)vp) ==
                                               JS_GC_OBJ_TYPE_JS_OBJECT &&
                                           likely(
                                               tjit_try_fast_free_leaf_obj(rt, (JSObject *)vp))) {
                                    avals[ai] = JS_UNDEFINED;
                                } else if (atag == JS_TAG_OBJECT && JS_REF_COUNT(vp) == 1 &&
                                           JS_GC_TYPE((JSGCObjectHeader *)vp) ==
                                               JS_GC_OBJ_TYPE_JS_OBJECT &&
                                           ((JSObject *)vp)->class_id == JS_CLASS_DATE &&
                                           !((JSObject *)vp)->is_exotic &&
                                           !((JSObject *)vp)->is_prototype &&
                                           !((JSObject *)vp)->first_weak_ref &&
                                           (((JSObject *)vp)->turbo_obj_flags & ~32u) == 0 &&
                                           !JS_VALUE_HAS_REF_COUNT(
                                               ((JSObject *)vp)->u.object_data) &&
                                           ((JSObject *)vp)->shape->prop_count == 0) {
                                    /* AO2a: Inline Date RC==1 -> prom_obj_pool / obj_pool teardown */
                                    JSObject *eo = (JSObject *)vp;
                                    JSShape *dsh = eo->shape;
                                    JSProperty *eprop = eo->prop;
                                    int32_t dmin =
#ifdef QJS_PROPERTY_IC
                                        (int32_t)js_property_ic_shape_refs(dsh) + 1;
#else
                                        1;
#endif
                                    if (unlikely(!TJIT_CAN_FAST_REL_SHAPE(rt, dsh, dmin)))
                                        return (acnt <= 64u) ? tjit_try_fast_free_obj_graph(rt, p)
                                                             : 0;
                                    list_del(&eo->header.link);
                                    TJIT_FAST_REL_SHAPE(rt, jrt, dsh, dmin);
                                    eo->shape = NULL;
                                    eo->u.object_data = JS_UNDEFINED;
                                    if (eo->turbo_obj_flags == 0 && eprop == NULL &&
                                        dsh->prop_size == 0) {
                                        if (likely(jrt->prom_obj_pool_n < 1024u)) {
                                            JS_HYBRID_YOUNG(&eo->header) = 0;
                                            JS_GC_MARK(&eo->header) = 0;
                                            JS_REF_COUNT(eo) = 0;
                                            jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = eo;
                                        } else {
                                            js_free_rt(rt, eo);
                                        }
                                    } else {
                                        eo->class_id = JS_CLASS_OBJECT;
                                        eo->u.opaque = NULL;
                                        if (!(eprop && tjit_try_recycle_plain_obj(rt, eo, eprop))) {
                                            if (eprop && !tjit_obj_inline_prop_current(eo))
                                                js_free_rt(rt, eprop);
                                            js_free_rt(rt, eo);
                                        }
                                    }
                                    avals[ai] = JS_UNDEFINED;
                                } else if (atag == JS_TAG_BIG_INT) {
                                    avals[ai] = JS_UNDEFINED;
                                    JS_REF_COUNT(vp) = 0;
                                    qjs_bigint_pool_put(rt, (JSBigInt *)vp);
                                } else {
                                    return (acnt <= 64u) ? tjit_try_fast_free_obj_graph(rt, p) : 0;
                                }
                            }
                        }
                        ai++;
                    }
                    list_del(&p->header.link);
                    TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                    if (!(fprop && avals &&
                          tjit_try_recycle_fast_array_ex(rt, p, fprop, avals,
                                                         fpcnt >= 3u ? 1 : 0))) {
                        if (avals)
                            js_free_rt(rt, avals);
                        if (!tjit_obj_inline_prop_current(p))
                            js_free_rt(rt, fprop);
                        js_free_rt(rt, p);
                    }
                    if (unlikely(rt->hybrid_gc_report))
                        rt->hybrid_gc_fast_frees++;
                    return 1;
                }
            }
        }
    } else if (cid == JS_CLASS_BYTECODE_FUNCTION) {
        if (likely(!p->is_prototype && !p->first_weak_ref && !p->u.func.home_object &&
                   p->extensible &&
                   (p->turbo_obj_flags & TJIT_TURBO_FAST_CLOS) == TJIT_TURBO_FAST_CLOS)) {
            JSShape *csh = p->shape;
            int is_proto_clos = -1;
            if (csh == (JSShape *)jrt->clos_tmpl_shape && jrt->clos_pool_n < TJIT_CLOS_POOL_MAX &&
                csh->prop_count == 2) {
                is_proto_clos = 0;
            } else if (csh == (JSShape *)jrt->clos_proto_tmpl_shape &&
                       jrt->clos_proto_pool_n < TJIT_CLOS_POOL_MAX && csh->prop_count == 3) {
                is_proto_clos = 1;
            }
            JSFunctionBytecode *cb = p->u.func.function_bytecode;
            uint32_t cvc = cb ? (uint32_t)cb->closure_var_count : 0u;
            if (likely(is_proto_clos >= 0 && cvc <= TJIT_CLOS_TAIL_CAP &&
                       (!cb || JS_REF_COUNT(cb) > 1))) {
                JSContext *tctx =
                    (JSContext *)(is_proto_clos ? jrt->clos_proto_tmpl_ctx : jrt->clos_tmpl_ctx);
                int sh_props_ok = (tctx && (tctx->closure_template_mode & 5u) == 5u &&
                                   tctx->closure_template_shapes[is_proto_clos] == csh);
                if (unlikely(!sh_props_ok)) {
                    JSShapeProperty *cprs = get_shape_prop(csh);
                    sh_props_ok =
                        (((cprs[0].flags | cprs[1].flags) & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                         (!is_proto_clos || (cprs[2].flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT));
                }
                if (likely(
                        sh_props_ok && !JS_VALUE_HAS_REF_COUNT(p->prop[0].u.value) &&
                        (!is_proto_clos || JS_REF_COUNT(js_autoinit_get_realm(&p->prop[2])) > 1))) {
                    /* X2: Zero-loop O(1) fast path for 0/1-capture closures (mitt, zustand, validator, xstate) */
                    if (likely(cvc <= 1u)) {
                        JSValue nm_val = p->prop[1].u.value;
                        void *nm_ptr =
                            JS_VALUE_HAS_REF_COUNT(nm_val) ? JS_VALUE_GET_PTR(nm_val) : NULL;
                        if (unlikely(nm_ptr && JS_REF_COUNT(nm_ptr) <= 1))
                            return tjit_try_fast_free_obj_graph(rt, p);
                        JSVarRef *vr0 = (cvc == 1u) ? ((JSVarRef **)(p + 1))[0] : NULL;
                        void *vr0_vptr = NULL;
                        if (vr0 && JS_REF_COUNT(vr0) <= 1) {
                            if (unlikely(vr0->is_coro))
                                return tjit_try_fast_free_obj_graph(rt, p);
                            if (vr0->is_detached && JS_VALUE_HAS_REF_COUNT(vr0->value)) {
                                vr0_vptr = JS_VALUE_GET_PTR(vr0->value);
                                int32_t need_rc = (vr0_vptr == nm_ptr) ? 2 : 1;
                                if (unlikely(JS_REF_COUNT(vr0_vptr) <= need_rc))
                                    return tjit_try_fast_free_obj_graph(rt, p);
                            }
                        }
                        if (nm_ptr)
                            JS_REF_COUNT(nm_ptr)--;
                        if (vr0_vptr)
                            JS_REF_COUNT(vr0_vptr)--;
                        list_del(&p->header.link);
                        if (is_proto_clos)
                            JS_REF_COUNT(js_autoinit_get_realm(&p->prop[2]))--;
                        if (likely(cb != NULL)) {
                            if (vr0 && --JS_REF_COUNT(vr0) == 0) {
                                if (!vr0->is_detached) {
                                    vr0->stack_frame->var_refs[vr0->var_ref_idx] = NULL;
                                } else {
                                    list_del(&vr0->header.link);
                                    JS_HYBRID_YOUNG(&vr0->header) = 0;
                                    JS_GC_MARK(&vr0->header) = 0;
                                }
                                if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                    TJIT_ASAN_POISON(vr0, sizeof(JSVarRef));
                                    jrt->vref_pool[jrt->vref_pool_n++] = vr0;
                                } else {
                                    js_free_rt(rt, vr0);
                                }
                            }
                            JS_REF_COUNT(cb)--;
                            p->u.func.function_bytecode = NULL;
                        }
                        JS_HYBRID_YOUNG(&p->header) = 0;
                        JS_GC_MARK(&p->header) = 0;
                        JS_REF_COUNT(p) = 0;
                        TJIT_ASAN_POISON(p, sizeof(JSObject));
                        if (is_proto_clos)
                            jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
                        else
                            jrt->clos_pool[jrt->clos_pool_n++] = p;
                        if (unlikely(rt->hybrid_gc_report))
                            rt->hybrid_gc_fast_frees++;
                        return 1;
                    }
                    void *dec_ptrs[TJIT_CLOS_TAIL_CAP + 1u];
                    uint32_t ndec = 0;
                    int ok_vr = 1;
                    JSValue nm_val = p->prop[1].u.value;
                    if (JS_VALUE_HAS_REF_COUNT(nm_val))
                        dec_ptrs[ndec++] = JS_VALUE_GET_PTR(nm_val);
                    JSVarRef **vrefs = (JSVarRef **)(p + 1);
                    for (uint32_t vi = 0; vi < cvc; vi++) {
                        JSVarRef *vr = vrefs[vi];
                        if (!vr)
                            continue;
                        for (uint32_t pj = 0; pj < vi; pj++) {
                            if (unlikely(vrefs[pj] == vr)) {
                                ok_vr = 0;
                                break;
                            }
                        }
                        if (unlikely(!ok_vr))
                            break;
                        if (JS_REF_COUNT(vr) <= 1) {
                            if (unlikely(vr->is_coro)) {
                                ok_vr = 0;
                                break;
                            }
                            if (vr->is_detached && JS_VALUE_HAS_REF_COUNT(vr->value))
                                dec_ptrs[ndec++] = JS_VALUE_GET_PTR(vr->value);
                        }
                    }
                    if (likely(ok_vr)) {
                        for (uint32_t di = 0; di < ndec; di++) {
                            if (unlikely(JS_REF_COUNT(dec_ptrs[di]) <= 1)) {
                                while (di > 0u) {
                                    di--;
                                    JS_REF_COUNT(dec_ptrs[di])++;
                                }
                                return tjit_try_fast_free_obj_graph(rt, p);
                            }
                            JS_REF_COUNT(dec_ptrs[di])--;
                        }
                        list_del(&p->header.link);
                        if (is_proto_clos)
                            JS_REF_COUNT(js_autoinit_get_realm(&p->prop[2]))--;
                        if (likely(cb != NULL)) {
                            for (uint32_t vi = 0; vi < cvc; vi++) {
                                JSVarRef *vr = vrefs[vi];
                                if (vr && --JS_REF_COUNT(vr) == 0) {
                                    if (!vr->is_detached) {
                                        vr->stack_frame->var_refs[vr->var_ref_idx] = NULL;
                                    } else {
                                        list_del(&vr->header.link);
                                        JS_HYBRID_YOUNG(&vr->header) = 0;
                                        JS_GC_MARK(&vr->header) = 0;
                                    }
                                    if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                        TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                        jrt->vref_pool[jrt->vref_pool_n++] = vr;
                                    } else {
                                        js_free_rt(rt, vr);
                                    }
                                }
                            }
                            JS_REF_COUNT(cb)--;
                            p->u.func.function_bytecode = NULL;
                        }
                        JS_HYBRID_YOUNG(&p->header) = 0;
                        JS_GC_MARK(&p->header) = 0;
                        JS_REF_COUNT(p) = 0;
                        TJIT_ASAN_POISON(p, sizeof(JSObject));
                        if (is_proto_clos)
                            jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
                        else
                            jrt->clos_pool[jrt->clos_pool_n++] = p;
                        if (unlikely(rt->hybrid_gc_report))
                            rt->hybrid_gc_fast_frees++;
                        return 1;
                    }
                }
            }
        }
    } else if (cid == JS_CLASS_DATE) {
        if (likely(!p->is_exotic && !p->is_prototype && !p->first_weak_ref &&
                   (p->turbo_obj_flags & ~32u) == 0 && !JS_VALUE_HAS_REF_COUNT(p->u.object_data))) {
            JSShape *fsh = p->shape;
            JSProperty *fprop = p->prop;
            int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                1;
#endif
            if (likely(fsh->prop_count == 0 && TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                list_del(&p->header.link);
                TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                p->shape = NULL;
                p->u.object_data = JS_UNDEFINED;
                if (p->turbo_obj_flags == 0 && fprop == NULL && fsh->prop_size == 0) {
                    if (likely(jrt->prom_obj_pool_n < 1024u)) {
                        JS_HYBRID_YOUNG(&p->header) = 0;
                        JS_GC_MARK(&p->header) = 0;
                        JS_REF_COUNT(p) = 0;
                        jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
                    } else {
                        js_free_rt(rt, p);
                    }
                } else {
                    p->class_id = JS_CLASS_OBJECT;
                    p->u.opaque = NULL;
                    if (!(fprop && tjit_try_recycle_plain_obj(rt, p, fprop))) {
                        if (fprop && !tjit_obj_inline_prop_current(p))
                            js_free_rt(rt, fprop);
                        js_free_rt(rt, p);
                    }
                }
                if (unlikely(rt->hybrid_gc_report))
                    rt->hybrid_gc_fast_frees++;
                return 1;
            }
        }
    } else if (cid == JS_CLASS_REGEXP) {
        if (likely(!p->is_exotic && !p->is_prototype && !p->first_weak_ref && p->extensible &&
                   (p->turbo_obj_flags & ~32u) == 0)) {
            JSShape *fsh = p->shape;
            JSProperty *fprop = p->prop;
            JSString *rbc = p->u.regexp.bytecode;
            JSString *rpat = p->u.regexp.pattern;
            int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                1;
#endif
            if (likely(fsh->prop_count == 1 && fprop != NULL &&
                       !(get_shape_prop(fsh)[0].flags & JS_PROP_TMASK) &&
                       !JS_VALUE_HAS_REF_COUNT(fprop[0].u.value) && rbc != NULL && rpat != NULL &&
                       JS_REF_COUNT(rbc) > 1 && JS_REF_COUNT(rpat) > 1 &&
                       TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                list_del(&p->header.link);
                JS_REF_COUNT(rbc)--;
                JS_REF_COUNT(rpat)--;
                if (likely(jrt->regexp_pool_n < TJIT_REGEXP_POOL_MAX)) {
                    JS_HYBRID_YOUNG(&p->header) = 0;
                    JS_GC_MARK(&p->header) = 0;
                    p->u.opaque = NULL;
                    JS_REF_COUNT(p) = 0;
                    jrt->regexp_pool[jrt->regexp_pool_n++] = p;
                } else {
                    TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                    p->class_id = JS_CLASS_OBJECT;
                    p->u.opaque = NULL;
                    if (!tjit_try_recycle_plain_obj(rt, p, fprop)) {
                        if (!tjit_obj_inline_prop_current(p))
                            js_free_rt(rt, fprop);
                        js_free_rt(rt, p);
                    }
                }
                if (unlikely(rt->hybrid_gc_report))
                    rt->hybrid_gc_fast_frees++;
                return 1;
            }
        }
    } else if (cid == JS_CLASS_MAP_ITERATOR || cid == JS_CLASS_SET_ITERATOR) {
        if (likely(!p->is_exotic && !p->is_prototype && !p->first_weak_ref &&
                   p->turbo_obj_flags == 0 && p->prop == NULL)) {
            JSShape *fsh = p->shape;
            int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                1;
#endif
            TJitMapIterLayout *it = (TJitMapIterLayout *)p->u.opaque;
            int obj_ok = (!it || !JS_VALUE_HAS_REF_COUNT(it->obj) ||
                          JS_REF_COUNT(JS_VALUE_GET_PTR(it->obj)) > 1);
            if (likely(obj_ok && fsh->prop_count == 0 && fsh->prop_size == 0 &&
                       TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                if (it) {
                    if (it->cur_record)
                        map_decref_record(rt, it->cur_record);
                    if (JS_VALUE_HAS_REF_COUNT(it->obj))
                        JS_REF_COUNT(JS_VALUE_GET_PTR(it->obj))--;
                    p->u.opaque = NULL;
                    js_free_rt(rt, it);
                }
                list_del(&p->header.link);
                TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                p->shape = NULL;
                JSMallocBlockHeader *ob_mi = container_of(p, JSMallocBlockHeader, user_data);
                if (likely(jrt->prom_obj_pool_n < 1024u &&
                           ob_mi->u.block_idx != JS_ARENA_FREE_NIL &&
                           ob_mi->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                    JS_HYBRID_YOUNG(&p->header) = 0;
                    JS_GC_MARK(&p->header) = 0;
                    JS_REF_COUNT(p) = 0;
                    jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
                } else {
                    js_free_rt(rt, p);
                }
                if (unlikely(rt->hybrid_gc_report))
                    rt->hybrid_gc_fast_frees++;
                return 1;
            }
        }
    } else if (cid >= JS_CLASS_MAP && cid <= JS_CLASS_WEAKSET) {
        if (likely(!p->is_exotic && !p->is_prototype && !p->first_weak_ref &&
                   p->turbo_obj_flags == 0 && p->prop == NULL)) {
            JSMapState *s = p->u.map_state;
            JSShape *fsh = p->shape;
            int32_t fsh_min =
#ifdef QJS_PROPERTY_IC
                (int32_t)js_property_ic_shape_refs(fsh) + 1;
#else
                1;
#endif
            if (likely((!s || s->record_count <= 32u) && fsh->prop_count == 0 &&
                       fsh->prop_size == 0 && TJIT_CAN_FAST_REL_SHAPE(rt, fsh, fsh_min))) {
                int all_rec_safe = 1;
                if (s && s->record_count > 0) {
                    struct list_head *el;
                    list_for_each(el, &s->records)
                    {
                        JSMapRecord *mr = list_entry(el, JSMapRecord, link);
                        if (unlikely(mr->ref_count > 1)) {
                            all_rec_safe = 0;
                            break;
                        }
                        if (!mr->empty) {
                            if (!s->is_weak && JS_VALUE_HAS_REF_COUNT(mr->key) &&
                                JS_REF_COUNT(JS_VALUE_GET_PTR(mr->key)) <= 1 &&
                                JS_VALUE_GET_TAG(mr->key) != JS_TAG_STRING) {
                                all_rec_safe = 0;
                                break;
                            }
                            if (JS_VALUE_HAS_REF_COUNT(mr->value) &&
                                JS_REF_COUNT(JS_VALUE_GET_PTR(mr->value)) <= 1 &&
                                JS_VALUE_GET_TAG(mr->value) != JS_TAG_STRING) {
                                all_rec_safe = 0;
                                break;
                            }
                        }
                    }
                }
                if (likely(all_rec_safe)) {
                    if (s) {
                        struct list_head *el, *el1;
                        if (s->is_weak) {
                            list_for_each(el, &s->records)
                            {
                                JSMapRecord *mr = list_entry(el, JSMapRecord, link);
                                if (!mr->empty)
                                    delete_map_weak_ref(rt, mr);
                            }
                        }
                        list_for_each_safe(el, el1, &s->records)
                        {
                            JSMapRecord *mr = list_entry(el, JSMapRecord, link);
                            if (!mr->empty) {
                                if (!s->is_weak)
                                    JS_FreeValueRT(rt, mr->key);
                                JS_FreeValueRT(rt, mr->value);
                            }
                            if (likely(jrt->map_rec_pool_n < 1024u)) {
                                TJIT_ASAN_POISON(mr, sizeof(JSMapRecord));
                                jrt->map_rec_pool[jrt->map_rec_pool_n++] = mr;
                            } else {
                                js_free_rt(rt, mr);
                            }
                        }
#ifdef QJS_BASELINE_JIT
                        if (s->hash_table != s->inline_buckets)
                            js_free_rt(rt, s->hash_table);
#else
                        js_free_rt(rt, s->hash_table);
#endif
                        p->u.map_state = NULL;
                        if (likely(jrt->coll_state_pool_n < 256u)) {
                            TJIT_ASAN_POISON(s, sizeof(JSMapState));
                            jrt->coll_state_pool[jrt->coll_state_pool_n++] = s;
                        } else {
                            js_free_rt(rt, s);
                        }
                    }
                    list_del(&p->header.link);
                    TJIT_FAST_REL_SHAPE(rt, jrt, fsh, fsh_min);
                    p->shape = NULL;
                    JSMallocBlockHeader *ob_ms = container_of(p, JSMallocBlockHeader, user_data);
                    if (likely(jrt->prom_obj_pool_n < 1024u &&
                               ob_ms->u.block_idx != JS_ARENA_FREE_NIL &&
                               ob_ms->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT)) {
                        JS_HYBRID_YOUNG(&p->header) = 0;
                        JS_GC_MARK(&p->header) = 0;
                        JS_REF_COUNT(p) = 0;
                        jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
                    } else {
                        js_free_rt(rt, p);
                    }
                    if (unlikely(rt->hybrid_gc_report))
                        rt->hybrid_gc_fast_frees++;
                    return 1;
                }
            }
        }
        return tjit_try_fast_free_obj_graph(rt, p);
    }
    if (cid == JS_CLASS_BYTECODE_FUNCTION &&
        (p->turbo_obj_flags & TJIT_TURBO_FAST_CLOS) == TJIT_TURBO_FAST_CLOS && p->extensible &&
        !p->is_prototype && !p->first_weak_ref && !p->u.func.home_object) {
        JSShape *csh = p->shape;
        int is_pclos = (csh == (JSShape *)jrt->clos_proto_tmpl_shape) ? 1
                       : (csh == (JSShape *)jrt->clos_tmpl_shape)     ? 0
                                                                      : -1;
        JSFunctionBytecode *cb = p->u.func.function_bytecode;
        uint32_t cvc = cb ? (uint32_t)cb->closure_var_count : 0u;
        if (likely(is_pclos >= 0 && cb != NULL && JS_REF_COUNT(cb) > 1 &&
                   cvc <= TJIT_CLOS_TAIL_CAP &&
                   (is_pclos ? (jrt->clos_proto_pool_n < TJIT_CLOS_POOL_MAX && csh->prop_count == 3)
                             : (jrt->clos_pool_n < TJIT_CLOS_POOL_MAX && csh->prop_count == 2)))) {
            JSShapeProperty *cprs = get_shape_prop(csh);
            JSValue nm_v = p->prop[1].u.value;
            void *nm_p = JS_VALUE_HAS_REF_COUNT(nm_v) ? JS_VALUE_GET_PTR(nm_v) : NULL;
            if (likely((cprs[0].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                       (cprs[1].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                       !JS_VALUE_HAS_REF_COUNT(p->prop[0].u.value) &&
                       (!nm_p || JS_REF_COUNT(nm_p) > 1) &&
                       (!is_pclos || ((cprs[2].flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT &&
                                      JS_REF_COUNT(js_autoinit_get_realm(&p->prop[2])) > 1)))) {
                JSVarRef **vrefs = (JSVarRef **)(p + 1);
                int vr_ok = 1;
                for (uint32_t vi = 0; vi < cvc; vi++) {
                    JSVarRef *vr = vrefs[vi];
                    if (!vr)
                        continue;
                    int32_t vrc = JS_REF_COUNT(vr);
                    if (vrc > (int32_t)(cvc - vi))
                        continue;
                    if (vrc < 1) {
                        vr_ok = 0;
                        break;
                    }
                    if (vrc > 1) {
                        for (uint32_t vj = vi + 1u; vj < cvc; vj++) {
                            if (vrefs[vj] == vr) {
                                vr_ok = 0;
                                break;
                            }
                        }
                        if (!vr_ok)
                            break;
                        continue;
                    }
                    if (unlikely(vr->is_coro)) {
                        vr_ok = 0;
                        break;
                    }
                    if (vr->is_detached && JS_VALUE_HAS_REF_COUNT(vr->value)) {
                        void *vp = JS_VALUE_GET_PTR(vr->value);
                        if (JS_REF_COUNT(vp) <= (int32_t)cvc + (vp == nm_p ? 1 : 0)) {
                            vr_ok = 0;
                            break;
                        }
                    }
                }
                if (likely(vr_ok)) {
                    list_del(&p->header.link);
                    if (is_pclos)
                        JS_REF_COUNT(js_autoinit_get_realm(&p->prop[2]))--;
                    if (nm_p)
                        JS_REF_COUNT(nm_p)--;
                    for (uint32_t vi = 0; vi < cvc; vi++) {
                        JSVarRef *vr = vrefs[vi];
                        if (vr && --JS_REF_COUNT(vr) == 0) {
                            if (!vr->is_detached) {
                                vr->stack_frame->var_refs[vr->var_ref_idx] = NULL;
                            } else {
                                list_del(&vr->header.link);
                                JS_HYBRID_YOUNG(&vr->header) = 0;
                                JS_GC_MARK(&vr->header) = 0;
                                if (JS_VALUE_HAS_REF_COUNT(vr->value))
                                    JS_REF_COUNT(JS_VALUE_GET_PTR(vr->value))--;
                            }
                            if (likely(jrt->vref_pool_n < TJIT_VREF_POOL_MAX)) {
                                TJIT_ASAN_POISON(vr, sizeof(JSVarRef));
                                jrt->vref_pool[jrt->vref_pool_n++] = vr;
                            } else {
                                js_free_rt(rt, vr);
                            }
                        }
                    }
                    JS_REF_COUNT(cb)--;
                    p->u.func.function_bytecode = NULL;
                    JS_HYBRID_YOUNG(&p->header) = 0;
                    JS_GC_MARK(&p->header) = 0;
                    JS_REF_COUNT(p) = 0;
                    TJIT_ASAN_POISON(p, sizeof(JSObject));
                    if (is_pclos)
                        jrt->clos_proto_pool[jrt->clos_proto_pool_n++] = p;
                    else
                        jrt->clos_pool[jrt->clos_pool_n++] = p;
                    if (unlikely(rt->hybrid_gc_report))
                        rt->hybrid_gc_fast_frees++;
                    return 1;
                }
            }
        }
    }
    if (cid == JS_CLASS_GENERATOR) {
        if (likely(tjit_try_fast_free_completed_gen_ex(rt, p, 0)))
            return 1;
        return 0;
    }
    if (cid == JS_CLASS_ARRAY && (uint32_t)p->u.array.count > 64u)
        return 0;
    if (cid != JS_CLASS_OBJECT && cid != JS_CLASS_ARRAY && cid != JS_CLASS_BYTECODE_FUNCTION &&
        cid != JS_CLASS_REGEXP && cid != JS_CLASS_DATE && cid != JS_CLASS_BOUND_FUNCTION &&
        !(cid >= JS_CLASS_MAP && cid <= JS_CLASS_WEAKSET))
        return 0;
    return tjit_try_fast_free_obj_graph(rt, p);
}

static inline int tjit_is_std_zero_tail_class(JSClassID cid)
{
    switch (cid) {
    case JS_CLASS_OBJECT:
    case JS_CLASS_ERROR:
    case JS_CLASS_DATE:
    case JS_CLASS_C_FUNCTION_DATA:
    case JS_CLASS_FOR_IN_ITERATOR:
    case JS_CLASS_REGEXP:
    case JS_CLASS_MAP:
    case JS_CLASS_SET:
    case JS_CLASS_WEAKMAP:
    case JS_CLASS_WEAKSET:
    case JS_CLASS_MAP_ITERATOR:
    case JS_CLASS_SET_ITERATOR:
    case JS_CLASS_ARRAY_ITERATOR:
    case JS_CLASS_STRING_ITERATOR:
    case JS_CLASS_REGEXP_STRING_ITERATOR:
    case JS_CLASS_GENERATOR:
    case JS_CLASS_PROMISE:
    case JS_CLASS_PROMISE_RESOLVE_FUNCTION:
    case JS_CLASS_PROMISE_REJECT_FUNCTION:
    case JS_CLASS_ASYNC_FUNCTION_RESOLVE:
    case JS_CLASS_ASYNC_FUNCTION_REJECT:
    case JS_CLASS_ASYNC_FROM_SYNC_ITERATOR:
    case JS_CLASS_ASYNC_GENERATOR:
        return 1;
    default:
        return 0;
    }
}

static inline __attribute__((hot)) __maybe_unused int
tjit_try_recycle_freed_obj(JSRuntime *rt, JSObject *p, JSProperty *fprop, uint16_t orig_cid,
                           int was_inline, uint8_t orig_tflags)
{
#if !defined(FORCE_GC_AT_MALLOC)
    if (unlikely(!tjit_is_std_zero_tail_class(orig_cid) && orig_cid != JS_CLASS_ARRAY))
        return 0;
    if (unlikely((orig_tflags & ~(uint8_t)(32u | TJIT_TURBO_CAP64)) != 0u))
        return 0;
    if (!fprop || fprop == (JSProperty *)arena_zero_block(rt)->user_data) {
        if (unlikely(was_inline || orig_tflags != 0u))
            return 0;
        p->prop = NULL;
        return tjit_try_recycle_prom_obj(rt, p);
    }
    if (was_inline && unlikely(!tjit_is_std_zero_tail_class(orig_cid)))
        return 0;
    p->class_id = JS_CLASS_OBJECT;
    p->is_exotic = 0;
    p->is_prototype = 0;
    p->turbo_obj_flags = was_inline ? 32u : (orig_tflags & TJIT_TURBO_CAP64);
    return tjit_try_recycle_plain_obj(rt, p, fprop);
#else
    (void)rt;
    (void)p;
    (void)fprop;
    (void)orig_cid;
    (void)was_inline;
    (void)orig_tflags;
    return 0;
#endif
}

static inline __attribute__((hot)) __maybe_unused void *tjit_alloc_shape_blk(JSContext *ctx,
                                                                             size_t req_size)
{
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    const size_t s0 = get_shape_size(4u, 4u);
    const size_t s1 = get_shape_size(8u, 8u);
    const size_t s2 = get_shape_size(16u, 16u);
    const size_t s3 = get_shape_size(32u, 32u);
    if (likely(req_size <= s3 && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->in_free && !rt->malloc_state.malloc_limit)) {
        uint32_t bkt = (req_size <= s0) ? 0u : (req_size <= s1) ? 1u : (req_size <= s2) ? 2u : 3u;
        size_t bbytes = get_shape_size(4u << bkt, 4u << bkt);
        if (likely(jrt->shape_pool_n[bkt] > 0)) {
            void *p = jrt->shape_pool[bkt][--jrt->shape_pool_n[bkt]];
            TJIT_ASAN_UNPOISON(p, bbytes);
            memset(p, 0, bbytes);
            return p;
        }
        return js_malloc(ctx, bbytes);
    }
#endif
    return js_malloc(ctx, req_size);
}

static inline __attribute__((hot)) __maybe_unused void
tjit_free_shape_blk(JSRuntime *rt, void *sh_alloc, size_t cur_size)
{
#if !defined(FORCE_GC_AT_MALLOC)
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(sh_alloc && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(rt))) {
        size_t usable = cur_size;
#if !defined(QJS_TJIT_ASAN_ACTIVE)
        const JSMallocBlockHeader *bh = container_of(sh_alloc, JSMallocBlockHeader, user_data);
        if (likely(bh->u.block_idx != JS_ARENA_FREE_NIL &&
                   bh->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT))
            usable = (size_t)arena_block_sizes[bh->block_size_idx] - sizeof(JSMallocBlockHeader);
#endif
        const size_t s0 = get_shape_size(4u, 4u);
        const size_t s1 = get_shape_size(8u, 8u);
        const size_t s2 = get_shape_size(16u, 16u);
        const size_t s3 = get_shape_size(32u, 32u);
        int bkt = (usable >= s3 && cur_size <= s3)   ? 3
                  : (usable >= s2 && cur_size <= s2) ? 2
                  : (usable >= s1 && cur_size <= s1) ? 1
                  : (usable >= s0 && cur_size <= s0) ? 0
                                                     : -1;
        if (likely(bkt >= 0 && jrt->shape_pool_n[bkt] < TJIT_SHAPE_POOL_MAX)) {
            if (jrt->norm_sh_cache[TJIT_NORM_SH_SLOT(sh_alloc)] == sh_alloc)
                jrt->norm_sh_cache[TJIT_NORM_SH_SLOT(sh_alloc)] = NULL;
            TJIT_ASAN_POISON(sh_alloc, get_shape_size(4u << (uint32_t)bkt, 4u << (uint32_t)bkt));
            jrt->shape_pool[bkt][jrt->shape_pool_n[bkt]++] = sh_alloc;
            return;
        }
    }
#else
    (void)cur_size;
#endif
    js_free_rt(rt, sh_alloc);
}

int tjit_try_new_shape_obj(JSContext *ctx, JSShape *sh, JSClassID class_id, JSProperty *props,
                           JSValue *pout)
{
    if (unlikely(sh->prop_size == 0 && !props && sh->prop_count == 0 &&
                 class_id != JS_CLASS_ARRAY && class_id != JS_CLASS_C_FUNCTION)) {
        JSRuntime *rt0 = ctx->rt;
        JSObject *p = NULL;
#if !defined(FORCE_GC_AT_MALLOC)
        TJitRuntime *jrt0 = rt0->tjit_rt;
        int is_zt0 = (class_id == JS_CLASS_OBJECT || tjit_is_std_zero_tail_class(class_id));
        if (likely(is_zt0 && jrt0 && jrt0->enabled && qjs_tjit_pools_allowed(rt0) &&
                   !rt0->in_free && !rt0->malloc_state.malloc_limit &&
                   rt0->malloc_state.malloc_size < rt0->malloc_gc_threshold &&
                   TJIT_NO_DUMP_FREE(rt0))) {
            if (likely(jrt0->prom_obj_pool_n > 0)) {
                p = (JSObject *)jrt0->prom_obj_pool[--jrt0->prom_obj_pool_n];
                TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
            } else if (rt0->malloc_state.malloc_size + 256u < rt0->malloc_gc_threshold) {
                p = (JSObject *)js_malloc_rt(rt0, sizeof(JSObject));
            }
        }
#endif
        if (!p) {
            js_trigger_gc(rt0, sizeof(JSObject));
            p = (JSObject *)js_malloc(ctx, sizeof(JSObject));
            if (unlikely(!p)) {
                js_free_shape(rt0, sh);
                *pout = JS_EXCEPTION;
                return 1;
            }
        }
#ifdef QJS_PROPERTY_IC
        if (unlikely((sh->is_hashed & JS_IC_PROTO_WEAK) != 0)) {
            sh->is_hashed &= (uint8_t)~JS_IC_PROTO_WEAK;
            if (sh->proto)
                JS_REF_COUNT(sh->proto)++;
        }
#endif
        p->class_id = class_id;
        p->extensible = true;
        p->free_mark = 0;
        p->is_exotic = 0;
        p->fast_array = 0;
        p->is_constructor = 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->turbo_obj_flags = 0;
        p->first_weak_ref = NULL;
        memset(&p->u, 0, sizeof(p->u));
        switch (class_id) {
        case JS_CLASS_ARGUMENTS:
        case JS_CLASS_MAPPED_ARGUMENTS:
        case JS_CLASS_UINT8C_ARRAY:
        case JS_CLASS_INT8_ARRAY:
        case JS_CLASS_UINT8_ARRAY:
        case JS_CLASS_INT16_ARRAY:
        case JS_CLASS_UINT16_ARRAY:
        case JS_CLASS_INT32_ARRAY:
        case JS_CLASS_UINT32_ARRAY:
        case JS_CLASS_BIG_INT64_ARRAY:
        case JS_CLASS_BIG_UINT64_ARRAY:
        case JS_CLASS_FLOAT16_ARRAY:
        case JS_CLASS_FLOAT32_ARRAY:
        case JS_CLASS_FLOAT64_ARRAY:
            p->is_exotic = 1;
            p->fast_array = 1;
            break;
        case JS_CLASS_DATAVIEW:
            break;
        case JS_CLASS_ERROR:
        case JS_CLASS_NUMBER:
        case JS_CLASS_STRING:
        case JS_CLASS_BOOLEAN:
        case JS_CLASS_SYMBOL:
        case JS_CLASS_DATE:
        case JS_CLASS_BIG_INT:
            p->u.object_data = JS_UNDEFINED;
            if (rt0->class_array[class_id].exotic)
                p->is_exotic = 1;
            break;
        default:
            if (class_id != JS_CLASS_OBJECT && rt0->class_array[class_id].exotic)
                p->is_exotic = 1;
            break;
        }
        p->shape = sh;
        p->prop = NULL;
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt0, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        *pout = JS_MKPTR(JS_TAG_OBJECT, p);
        return 1;
    }
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    int prop_size = sh->prop_size;
    int is_arr = (class_id == JS_CLASS_ARRAY && (props != NULL || likely(sh == ctx->array_shape)));
    int is_zt = (class_id == JS_CLASS_OBJECT || tjit_is_std_zero_tail_class(class_id));
    if (likely((is_zt || is_arr) && prop_size >= 1 && prop_size <= 28 && jrt && jrt->enabled &&
               qjs_tjit_pools_allowed(rt) && !rt->in_free && !rt->malloc_state.malloc_limit &&
               rt->malloc_state.malloc_size < rt->malloc_gc_threshold && TJIT_NO_DUMP_FREE(rt))) {
        int bkt = (prop_size <= 2)    ? 0
                  : (prop_size <= 4)  ? 1
                  : (prop_size <= 8)  ? 2
                  : (prop_size <= 16) ? 3
                                      : 4;
        JSObject *p = NULL;
        for (int sb = bkt; sb <= bkt + 1 && sb <= 4 && !p; sb++) {
            uint32_t pn = jrt->obj_pool_n[sb];
            for (uint32_t k = 0; k < pn && k < 4u; k++) {
                uint32_t idx = pn - 1u - k;
                JSObject *cand = (JSObject *)jrt->obj_pool[sb][idx];
                TJIT_ASAN_UNPOISON(cand, sizeof(JSObject));
                if (likely(is_zt || (cand->turbo_obj_flags & 32u) == 0)) {
                    jrt->obj_pool[sb][idx] = jrt->obj_pool[sb][pn - 1u];
                    jrt->obj_pool_n[sb] = pn - 1u;
                    p = cand;
                    break;
                }
                TJIT_ASAN_POISON(cand, sizeof(JSObject));
            }
            if (!p) {
                uint32_t en = jrt->obj_pool_ext_n[sb];
                for (uint32_t k = 0; k < en && k < 4u; k++) {
                    uint32_t idx = en - 1u - k;
                    JSObject *cand = (JSObject *)jrt->obj_pool_ext[sb][idx];
                    TJIT_ASAN_UNPOISON(cand, sizeof(JSObject));
                    if (likely(is_zt || (cand->turbo_obj_flags & 32u) == 0)) {
                        jrt->obj_pool_ext[sb][idx] = jrt->obj_pool_ext[sb][en - 1u];
                        jrt->obj_pool_ext_n[sb] = en - 1u;
                        p = cand;
                        break;
                    }
                    TJIT_ASAN_POISON(cand, sizeof(JSObject));
                }
            }
        }
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
        if (!p && is_zt && bkt <= 3 &&
            rt->malloc_state.malloc_size + 512u < rt->malloc_gc_threshold) {
            uint32_t bcap = 2u << (uint32_t)bkt;
            size_t ioff = (sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u;
            size_t tot = ioff + (size_t)bcap * sizeof(JSProperty);
            p = (JSObject *)js_malloc_rt(rt, tot);
            if (likely(p != NULL)) {
                TJitInlinePropHdr *ih =
                    (TJitInlinePropHdr *)((uint8_t *)p + ioff - sizeof(TJitInlinePropHdr));
                ih->allocation_bytes = (uint32_t)tot;
                ih->property_capacity = bcap;
                p->turbo_obj_flags = 32u;
                p->prop = (JSProperty *)((uint8_t *)p + ioff);
            }
        }
#endif
        if (p) {
#ifdef QJS_PROPERTY_IC
            if (unlikely((sh->is_hashed & JS_IC_PROTO_WEAK) != 0)) {
                sh->is_hashed &= (uint8_t)~JS_IC_PROTO_WEAK;
                if (sh->proto)
                    JS_REF_COUNT(sh->proto)++;
            }
#endif
            JSProperty *prop = p->prop;
            uint8_t tf = (uint8_t)(p->turbo_obj_flags & 32u);
            TJIT_ASAN_UNPOISON(prop, (size_t)prop_size * sizeof(JSProperty));
            p->class_id = class_id;
            p->extensible = true;
            p->free_mark = 0;
            p->is_exotic =
                (class_id == JS_CLASS_ARRAY)
                    ? 1
                    : (class_id != JS_CLASS_OBJECT && rt->class_array[class_id].exotic != NULL);
            p->fast_array = (class_id == JS_CLASS_ARRAY);
            p->is_constructor = 0;
            p->is_uncatchable_error = 0;
            p->tmp_mark = 0;
            p->is_HTMLDDA = 0;
            p->is_prototype = 0;
            p->turbo_obj_flags = tf;
            p->first_weak_ref = NULL;
            memset(&p->u, 0, sizeof(p->u));
            if (class_id == JS_CLASS_DATE || class_id == JS_CLASS_ERROR)
                p->u.object_data = JS_UNDEFINED;
            p->shape = sh;
            p->prop = prop;
            if (props) {
                for (int i = 0; i < sh->prop_count; i++)
                    prop[i] = props[i];
                for (int i = sh->prop_count; i < prop_size; i++)
                    prop[i].u.value = JS_UNDEFINED;
            } else if (class_id == JS_CLASS_ARRAY) {
                prop[0].u.value = js_int32(0);
                for (int i = 1; i < prop_size; i++)
                    prop[i].u.value = JS_UNDEFINED;
            } else {
                for (int i = 0; i < prop_size; i++)
                    prop[i].u.value = JS_UNDEFINED;
            }
            JS_REF_COUNT(p) = 1;
            add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
            *pout = JS_MKPTR(JS_TAG_OBJECT, p);
            return 1;
        }
    }
#else
    (void)ctx;
    (void)sh;
    (void)class_id;
    (void)props;
    (void)pout;
#endif
    return 0;
}

static inline __attribute__((hot)) __maybe_unused JSMapRecord *tjit_alloc_map_record(JSContext *ctx)
{
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->map_rec_pool_n > 0)) {
        JSMapRecord *mr = (JSMapRecord *)jrt->map_rec_pool[--jrt->map_rec_pool_n];
        TJIT_ASAN_UNPOISON(mr, sizeof(JSMapRecord));
        return mr;
    }
#endif
    return (JSMapRecord *)js_malloc(ctx, sizeof(JSMapRecord));
}

static inline __attribute__((hot)) __maybe_unused void tjit_free_map_record(JSRuntime *rt,
                                                                            JSMapRecord *mr)
{
#if !defined(FORCE_GC_AT_MALLOC)
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->map_rec_pool_n < 1024u)) {
        TJIT_ASAN_POISON(mr, sizeof(JSMapRecord));
        jrt->map_rec_pool[jrt->map_rec_pool_n++] = mr;
        return;
    }
#endif
    js_free_rt(rt, mr);
}

static inline __attribute__((hot)) __maybe_unused void tjit_free_coll_state(JSRuntime *rt,
                                                                            JSMapState *s)
{
#if !defined(FORCE_GC_AT_MALLOC)
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->coll_state_pool_n < 256u)) {
        TJIT_ASAN_POISON(s, sizeof(JSMapState));
        jrt->coll_state_pool[jrt->coll_state_pool_n++] = s;
        return;
    }
#endif
    js_free_rt(rt, s);
}

static inline JSValue tjit_alloc_std_fast_array(JSContext *ctx, int32_t init_len, int32_t min_cap)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
#if !defined(FORCE_GC_AT_MALLOC)
    JSShape *ash = ctx->array_shape;
    int32_t req_cap = min_cap > init_len ? min_cap : init_len;
    if (likely(req_cap <= 63 && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && ash != NULL && ash->is_hashed &&
               ash->prop_count == 1)) {
        if (unlikely(jrt->arr_pool_ctx != (void *)ctx)) {
            while (jrt->arr_pool_n > 0) {
                JSObject *oldp = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
                js_free_rt(rt, oldp->u.array.u.values);
                if (!tjit_obj_inline_prop_current(oldp))
                    js_free_rt(rt, oldp->prop);
                js_free_rt(rt, oldp);
            }
            jrt->arr_pool_ctx = ctx;
            jrt->arr_pool_ash = NULL;
        }
        if (likely(
                jrt->arr_pool_n > 0 &&
                (req_cap <= 8 ||
                 ((JSObject *)jrt->arr_pool[jrt->arr_pool_n - 1u])->u.array.u1.size >= req_cap))) {
            JSObject *p = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
            JS_REF_COUNT(p) = 1;
            p->shape = js_dup_shape(ash);
            p->extensible = true;
            p->free_mark = 0;
            p->is_exotic = 1;
            p->fast_array = 1;
            p->is_constructor = 0;
            p->is_uncatchable_error = 0;
            p->tmp_mark = 0;
            p->is_HTMLDDA = 0;
            p->is_prototype = 0;
            p->turbo_obj_flags = (p->turbo_obj_flags & 32u);
            p->class_id = JS_CLASS_ARRAY;
            p->first_weak_ref = NULL;
            if (unlikely(p->u.array.u1.size < 8))
                p->u.array.u1.size = 8;
            p->u.array.count = 0;
            p->prop[0].u.value = js_int32(init_len);
            add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
            return JS_MKPTR(JS_TAG_OBJECT, p);
        }
    }
#endif
    JSValue arr = JS_NewArray(ctx);
    if (unlikely(JS_IsException(arr)))
        return arr;
    JSObject *ro = JS_VALUE_GET_OBJ(arr);
    int32_t cap = (min_cap < 8) ? 8 : min_cap;
    if (cap > 0) {
        JSValue *vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * (size_t)cap);
        if (unlikely(!vbuf)) {
            JS_FreeValue(ctx, arr);
            return JS_EXCEPTION;
        }
        ro->u.array.u.values = vbuf;
        ro->u.array.u1.size = cap;
    }
    if (init_len > 0)
        ro->prop[0].u.value = js_int32(init_len);
    return arr;
}

static void tjit_on_runtime_free(JSRuntime *rt)
{
    if (rt->tjit_rt) {
        tjit_flush_pools(rt);
        if (rt->tjit_rt->verbose) {
            fprintf(stderr, "[TJIT] compiled=%u arena=%zu B bailouts=%u\n",
                    rt->tjit_rt->compiled_funcs, rt->tjit_rt->total_bytes, rt->tjit_rt->bailouts);
        }
        free(rt->tjit_rt->io_pool);
        rt->tjit_rt->io_pool = NULL;
        free(rt->tjit_rt->gcell_pool);
        rt->tjit_rt->gcell_pool = NULL;
        free(rt->tjit_rt->ctor_pool);
        rt->tjit_rt->ctor_pool = NULL;
        for (int b = 0; b < 5; b++) {
            free(rt->tjit_rt->obj_pool_ext[b]);
            rt->tjit_rt->obj_pool_ext[b] = NULL;
        }
        free(rt->tjit_rt->obj_pool4_big);
        rt->tjit_rt->obj_pool4_big = NULL;
        if (rt->tjit_rt->latin1_chars) {
            void **lc = (void **)rt->tjit_rt->latin1_chars;
            for (int i = 0; i < 256; i++) {
                if (lc[i])
                    JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_STRING, lc[i]));
            }
            free(lc);
            rt->tjit_rt->latin1_chars = NULL;
        }
        free(rt->tjit_rt->mega_cache);
        rt->tjit_rt->mega_cache = NULL;
        free(rt->tjit_rt->mega_trans_cache);
        rt->tjit_rt->mega_trans_cache = NULL;
        free(rt->tjit_rt->istr_cache);
        rt->tjit_rt->istr_cache = NULL;
        free(rt->tjit_rt->sk_cache);
        rt->tjit_rt->sk_cache = NULL;
        free(rt->tjit_rt->tz_cache);
        rt->tjit_rt->tz_cache = NULL;
        tjit_free_re_exec_shape_cache(rt, rt->tjit_rt);
        free(rt->tjit_rt->substr_cache);
        rt->tjit_rt->substr_cache = NULL;
        free(rt->tjit_rt->json_str_cache);
        rt->tjit_rt->json_str_cache = NULL;
        free(rt->tjit_rt->call_ic_pool);
        rt->tjit_rt->call_ic_pool = NULL;
        free(rt->tjit_rt->dyn_call_pool);
        rt->tjit_rt->dyn_call_pool = NULL;
        free(rt->tjit_rt->bric_pool);
        rt->tjit_rt->bric_pool = NULL;
        {
            TJitClosSiteChunk *cc = (TJitClosSiteChunk *)rt->tjit_rt->clos_site_chunks;
            while (cc) {
                TJitClosSiteChunk *nx = cc->next;
                free(cc);
                cc = nx;
            }
            rt->tjit_rt->clos_site_chunks = NULL;
        }
        if (rt->tjit_rt->perf_map_fp) {
            fclose((FILE *)rt->tjit_rt->perf_map_fp);
            rt->tjit_rt->perf_map_fp = NULL;
        }
        while (rt->tjit_rt->heap_vrefs_list) {
            TJitHeapVrefsNode *hn = (TJitHeapVrefsNode *)rt->tjit_rt->heap_vrefs_list;
            rt->tjit_rt->heap_vrefs_list = hn->next;
            js_free_rt(rt, hn);
        }
        while (rt->tjit_rt->retired_code_list) {
            TJitCode *rjc = rt->tjit_rt->retired_code_list;
            rt->tjit_rt->retired_code_list = rjc->next_retired;
            rjc->next_retired = NULL;
            tjit_free_single_code(rt, rjc);
        }
        tjit_arena_free_all(rt->tjit_rt);
        free(rt->tjit_rt);
        rt->tjit_rt = NULL;
    }
}
