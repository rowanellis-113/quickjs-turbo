/* QuickJS-Turbo TJIT Submodule: Arithmetic/Property Slow Helpers & Polymorphic/Megamorphic IC Stubs */
/* ---- C Slow-Path Helpers (called from cold tail stubs; return 0=ok, 1=exception) ---- */
static __maybe_unused int tjit_slow_interrupt(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    if (unlikely(__js_poll_interrupts(st->ctx)))
        return 1;
#ifdef QJS_DEBUGGER
    {
        JSRuntime *rt = st->ctx->rt;
        if (unlikely(qjs_debug_needs_bailout(rt) && rt->tjit_rt &&
                     rt->tjit_rt->top_bailout_st == (void *)st)) {
            st->exit_kind = TJIT_EXIT_DEBUG_BAILOUT;
            return 2;
        }
    }
#endif
    return 0;
}

static __maybe_unused int tjit_tco_poll_interrupts(TJitState *st, JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    if (likely(!rt->interrupt_handler)) {
        ctx->interrupt_counter = JS_INTERRUPT_COUNTER_INIT;
        return 0;
    }
    if (st->ctx == NULL)
        tjit_materialize_thin_self_chain(st);
    st->sp = st->stack_buf;
    st->pc = st->b->byte_code_buf;
    JSStackFrame *created_sf = NULL;
    if (st->sf == NULL) {
        tjit_lazy_init_leaf_sf(st);
        created_sf = st->sf;
    }
    st->sf->cur_pc = st->pc;
    if (__js_poll_interrupts(ctx)) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    if (created_sf && rt->current_stack_frame == created_sf) {
        rt->current_stack_frame = created_sf->prev_frame;
        st->sf = NULL;
    }
    return 0;
}

#ifdef QJS_DEBUGGER
static __maybe_unused int tjit_slow_debug_nop(TJitState *st, uint32_t pc_off)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    if (unlikely(qjs_debug_session_active(rt))) {
        tjit_ensure_leaf_sf_pc(st, 1);
        for (JSValue *p = st->stack_buf; p < st->sp; p++) {
            if (unlikely(JS_VALUE_GET_TAG(*p) == TJIT_TAG_BORROWED_SELF))
                *p = JS_DupValue(ctx, st->func_obj);
        }
        QJSDebugFrame tmp_df;
        bool pushed_df = false;
        uint8_t ro_args = ((st->b->arg_count > 0 && st->b->tjit_code &&
                            (((TJitCode *)st->b->tjit_code)->flags & TJIT_FLAG_NO_PUT_ARG)) ||
                           (rt->tjit_rt && rt->tjit_rt->top_bailout_st == (void *)st &&
                            rt->tjit_rt->top_bailout_ro_args))
                              ? 1u
                              : 0u;
        if (!qjs_debug_has_frame(rt, st->sf)) {
            st->pc = st->b->byte_code_buf + pc_off + 1u;
            qjs_debug_push_frame(rt, &tmp_df, st->sf, st->b, st->stack_buf, &st->sp, &st->pc,
                                 st->this_obj, ro_args);
            pushed_df = true;
        }
        int drc = qjs_debug_on_fast_debugger_stmt(ctx, st->sf, st->b, pc_off);
        if (pushed_df)
            qjs_debug_pop_frame(rt, &tmp_df, drc != 0, false);
        if (unlikely(drc != 0))
            return 1;
        if (unlikely(qjs_debug_needs_bailout(rt))) {
            st->pc = st->b->byte_code_buf + pc_off + 1u;
            if (rt->tjit_rt && rt->tjit_rt->top_bailout_st == (void *)st) {
                st->exit_kind = TJIT_EXIT_DEBUG_BAILOUT;
                return 2;
            }
            if (st->b->func_kind == JS_FUNC_NORMAL && !qjs_debug_has_frame(rt, st->sf)) {
                for (JSValue *p = st->stack_buf; p < st->sp; p++) {
                    uint32_t ptag = (uint32_t)JS_VALUE_GET_TAG(*p);
                    if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_GOSUB_BASE))
                        *p = JS_NewInt32(ctx, (int32_t)(ptag & 0x1ffffu));
                    else if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_CATCH_BASE))
                        *p = JS_MKVAL(JS_TAG_CATCH_OFFSET, (int32_t)(ptag & 0x1ffffu));
                }
                for (JSValue *p = st->stack_buf; p + 1 < st->sp; p++) {
                    if (unlikely(JS_VALUE_GET_TAG(p[1]) == TJIT_TAG_FAST_ARR_ITER)) {
                        if (tjit_materialize_fast_arr_iter(ctx, p) < 0)
                            return 1;
                    }
                }
                QJSDebugResumeState rs;
                rs.sf = st->sf;
                rs.b = st->b;
                rs.var_buf = st->var_buf;
                rs.arg_buf = st->arg_buf;
                rs.stack_buf = st->stack_buf;
                rs.sp = st->sp;
                rs.pc = st->pc;
                rs.var_refs = st->var_refs;
                rs.this_obj = st->this_obj;
                rs.func_obj = st->func_obj;
                rs.new_target = st->new_target;
                rs.argc = st->argc;
                rs.argv = st->argv;
                rs.is_readonly_args = ro_args;
                JSValue dbg_ret = JS_CallInternalDebug(ctx, JS_MKPTR(JS_TAG_INT, &rs), st->this_obj,
                                                       st->new_target, st->argc, st->argv,
                                                       QJS_DEBUG_CALL_FLAG_RESUME);
                st->sp = rs.sp;
                st->pc = rs.pc;
                while (st->sp > st->stack_buf) {
                    st->sp--;
                    JS_FreeValue(ctx, *st->sp);
                }
                if (unlikely(JS_IsException(dbg_ret))) {
                    st->exit_kind = TJIT_EXIT_EXCEPTION;
                } else {
                    st->result = dbg_ret;
                    st->exit_kind = TJIT_EXIT_RETURN;
                }
                return 2;
            }
        }
    }
    return 0;
}
#endif

static inline JSValue tjit_compact_bigint(JSContext *ctx, JSBigInt *r)
{
    if (likely(r->len > 1))
        return JS_MKPTR(JS_TAG_BIG_INT, r);
    js_slimb_t v = (js_slimb_t)r->tab[0];
    qjs_bigint_pool_put(ctx->rt, r);
    return __JS_NewShortBigInt(ctx, v);
}

static inline void tjit_release_bi(JSRuntime *rt, JSBigInt *bi)
{
    if (--JS_REF_COUNT(bi) <= 0)
        qjs_bigint_pool_put(rt, bi);
}

static __maybe_unused int tjit_asm_bigint_eq_same_len(const JSBigInt *a, const JSBigInt *b)
{
    uint32_t len = (uint32_t)a->len;
    if (len == 8u)
        return memcmp(a->tab, b->tab, 32u) == 0;
    return memcmp(a->tab, b->tab, (size_t)len * sizeof(js_limb_t)) == 0;
}

static inline void tjit_bi_load_u256_ext(const JSBigInt *p, uint64_t *w)
{
    uint32_t n = (uint32_t)p->len;
    uint32_t ext = (p->tab[n - 1u] >> 31) ? UINT32_MAX : 0u;
    w[0] = (uint64_t)p->tab[0] | ((uint64_t)(n > 1u ? p->tab[1] : ext) << 32);
    w[1] = (uint64_t)(n > 2u ? p->tab[2] : ext) | ((uint64_t)(n > 3u ? p->tab[3] : ext) << 32);
    w[2] = (uint64_t)(n > 4u ? p->tab[4] : ext) | ((uint64_t)(n > 5u ? p->tab[5] : ext) << 32);
    w[3] = (uint64_t)(n > 6u ? p->tab[6] : ext) | ((uint64_t)(n > 7u ? p->tab[7] : ext) << 32);
    w[4] = (uint64_t)(n > 8u ? p->tab[8] : ext) | ((uint64_t)ext << 32);
}

static inline uint32_t tjit_bi_addsub_5w_len(const uint64_t a[5], const uint64_t b[5], int is_sub,
                                             uint64_t s[5])
{
    if (!is_sub) {
        uint64_t r0 = a[0] + b[0], c0 = (r0 < a[0]);
        uint64_t u1 = a[1] + b[1], r1 = u1 + c0, c1 = (u1 < a[1]) | (r1 < u1);
        uint64_t u2 = a[2] + b[2], r2 = u2 + c1, c2 = (u2 < a[2]) | (r2 < u2);
        uint64_t u3 = a[3] + b[3], r3 = u3 + c2, c3 = (u3 < a[3]) | (r3 < u3);
        s[0] = r0;
        s[1] = r1;
        s[2] = r2;
        s[3] = r3;
        s[4] = a[4] + b[4] + c3;
    } else {
        uint64_t r0 = a[0] - b[0], bw0 = (a[0] < b[0]);
        uint64_t u1 = a[1] - b[1], r1 = u1 - bw0, bw1 = (a[1] < b[1]) | (u1 < bw0);
        uint64_t u2 = a[2] - b[2], r2 = u2 - bw1, bw2 = (a[2] < b[2]) | (u2 < bw1);
        uint64_t u3 = a[3] - b[3], r3 = u3 - bw2, bw3 = (a[3] < b[3]) | (u3 < bw2);
        s[0] = r0;
        s[1] = r1;
        s[2] = r2;
        s[3] = r3;
        s[4] = a[4] - b[4] - bw3;
    }
    if ((s[4] >> 63) == 0u) {
        uint32_t nw = 5u;
        while (nw > 1u && s[nw - 1u] == 0u)
            nw--;
        uint64_t top = s[nw - 1u];
        return (top >> 32) ? (nw * 2u + (uint32_t)(top >> 63))
                           : (nw * 2u - 1u + (uint32_t)((uint32_t)top >> 31));
    } else {
        uint32_t nw = 5u;
        while (nw > 1u && s[nw - 1u] == UINT64_MAX)
            nw--;
        uint64_t top = s[nw - 1u];
        return ((uint32_t)(top >> 32) != UINT32_MAX)
                   ? (nw * 2u + ((top >> 63) == 0u ? 1u : 0u))
                   : (nw * 2u - 1u + (((uint32_t)top >> 31) == 0u ? 1u : 0u));
    }
}

/* Returns: 1 = handled (result at sp[-2]), -1 = OOM exception, 0 = not BigInt pair */
static __maybe_unused __attribute__((hot)) int
tjit_bigint_add_sub_fast(JSContext *ctx, JSValue *sp, JSValue op1, JSValue op2, int is_sub)
{
    int t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
    if (t1 == JS_TAG_BIG_INT && t2 == JS_TAG_BIG_INT) {
        JSBigInt *p1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
        JSBigInt *p2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
        if (p1->len == 2 && p2->len == 2) {
            int64_t v1 = (int64_t)((uint64_t)p1->tab[0] | ((uint64_t)p1->tab[1] << 32));
            int64_t v2 = (int64_t)((uint64_t)p2->tab[0] | ((uint64_t)p2->tab[1] << 32));
            uint64_t ures = is_sub ? ((uint64_t)v1 - (uint64_t)v2) : ((uint64_t)v1 + (uint64_t)v2);
            int ovf = is_sub
                          ? (int)((((uint64_t)v1 ^ (uint64_t)v2) & ((uint64_t)v1 ^ ures)) >> 63)
                          : (int)((((uint64_t)v1 ^ ~(uint64_t)v2) & ((uint64_t)v1 ^ ures)) >> 63);
            if (likely(!ovf)) {
                int64_t sres = (int64_t)ures;
                JSRuntime *rt = ctx->rt;
                if (unlikely(sres >= INT32_MIN && sres <= INT32_MAX)) {
                    tjit_release_bi(rt, p1);
                    tjit_release_bi(rt, p2);
                    sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)sres);
                    return 1;
                }
                if (JS_REF_COUNT(p1) == 1 && p1 != p2) {
                    p1->tab[0] = (js_limb_t)ures;
                    p1->tab[1] = (js_limb_t)(ures >> 32);
                    tjit_release_bi(rt, p2);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, p1);
                    return 1;
                }
                if (JS_REF_COUNT(p2) == 1 && p1 != p2) {
                    p2->tab[0] = (js_limb_t)ures;
                    p2->tab[1] = (js_limb_t)(ures >> 32);
                    tjit_release_bi(rt, p1);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, p2);
                    return 1;
                }
                JSBigInt *res = qjs_bigint_alloc_fast(ctx, 2);
                tjit_release_bi(rt, p1);
                tjit_release_bi(rt, p2);
                if (unlikely(!res)) {
                    sp[-2] = JS_UNDEFINED;
                    sp[-1] = JS_UNDEFINED;
                    return -1;
                }
                res->tab[0] = (js_limb_t)ures;
                res->tab[1] = (js_limb_t)(ures >> 32);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, res);
                return 1;
            }
        }
        if (likely(p1->len <= 9 && p2->len <= 9)) {
            uint64_t a[5], b[5], s[5];
            if (likely(p1->len == 8 && (p1->tab[7] >> 31) == 0)) {
                memcpy(a, p1->tab, 32);
                a[4] = 0;
            } else {
                tjit_bi_load_u256_ext(p1, a);
            }
            if (likely(p2->len == 8 && (p2->tab[7] >> 31) == 0)) {
                memcpy(b, p2->tab, 32);
                b[4] = 0;
            } else {
                tjit_bi_load_u256_ext(p2, b);
            }
            uint32_t l = tjit_bi_addsub_5w_len(a, b, is_sub, s);
            JSRuntime *rt = ctx->rt;
            if (unlikely(l == 1u)) {
                tjit_release_bi(rt, p1);
                tjit_release_bi(rt, p2);
                sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)s[0]);
                return 1;
            }
            if (JS_REF_COUNT(p1) == 1 && (uint32_t)p1->len == l && p1 != p2) {
                qjs_bigint_store_u64_pos(p1->tab, s, l);
                tjit_release_bi(rt, p2);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, p1);
                return 1;
            }
            if (JS_REF_COUNT(p2) == 1 && (uint32_t)p2->len == l && p1 != p2) {
                qjs_bigint_store_u64_pos(p2->tab, s, l);
                tjit_release_bi(rt, p1);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, p2);
                return 1;
            }
            JSBigInt *res = qjs_bigint_alloc_fast(ctx, (int)l);
            tjit_release_bi(rt, p1);
            tjit_release_bi(rt, p2);
            if (unlikely(!res)) {
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                return -1;
            }
            qjs_bigint_store_u64_pos(res->tab, s, l);
            sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, res);
            return 1;
        }
        JSBigInt *res = js_bigint_add(ctx, p1, p2, is_sub);
        tjit_release_bi(ctx->rt, p1);
        tjit_release_bi(ctx->rt, p2);
        if (unlikely(!res)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            return -1;
        }
        sp[-2] = tjit_compact_bigint(ctx, res);
        return 1;
    }
    if ((t1 == JS_TAG_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) ||
        (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_BIG_INT)) {
        JSBigInt *bp = (JSBigInt *)JS_VALUE_GET_PTR((t1 == JS_TAG_BIG_INT) ? op1 : op2);
        int32_t sv = JS_VALUE_GET_SHORT_BIG_INT((t1 == JS_TAG_SHORT_BIG_INT) ? op1 : op2);
        if (sv == 0 && !(is_sub && t1 == JS_TAG_SHORT_BIG_INT)) {
            sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, bp);
            return 1;
        }
        if (!is_sub && sv > 0 && JS_REF_COUNT(bp) == 1 && bp->len >= 2) {
            uint32_t lo = bp->tab[0];
            uint32_t sum0 = lo + (uint32_t)sv;
            if (likely(sum0 >= lo &&
                       !(bp->len == 2 && bp->tab[1] == 0xFFFFFFFFu && (sum0 & 0x80000000u)))) {
                bp->tab[0] = sum0;
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, bp);
                return 1;
            }
        }
        if (likely(bp->len <= 9)) {
            uint64_t a[5], b[5], s[5];
            uint64_t sext = (sv < 0) ? UINT64_MAX : 0u;
            uint64_t sv64 = (uint64_t)(int64_t)sv;
            if (t1 == JS_TAG_BIG_INT) {
                tjit_bi_load_u256_ext(bp, a);
                b[0] = sv64;
                b[1] = sext;
                b[2] = sext;
                b[3] = sext;
                b[4] = sext;
            } else {
                a[0] = sv64;
                a[1] = sext;
                a[2] = sext;
                a[3] = sext;
                a[4] = sext;
                tjit_bi_load_u256_ext(bp, b);
            }
            uint32_t l = tjit_bi_addsub_5w_len(a, b, is_sub, s);
            JSRuntime *rt = ctx->rt;
            if (unlikely(l == 1u)) {
                tjit_release_bi(rt, bp);
                sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)s[0]);
                return 1;
            }
            if (JS_REF_COUNT(bp) == 1 && (uint32_t)bp->len == l) {
                qjs_bigint_store_u64_pos(bp->tab, s, l);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, bp);
                return 1;
            }
            JSBigInt *res = qjs_bigint_alloc_fast(ctx, (int)l);
            tjit_release_bi(rt, bp);
            if (unlikely(!res)) {
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                return -1;
            }
            qjs_bigint_store_u64_pos(res->tab, s, l);
            sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, res);
            return 1;
        }
        JSBigIntBuf buf;
        JSBigInt *sp_bi = js_bigint_set_si(&buf, (js_slimb_t)sv);
        JSBigInt *res = (t1 == JS_TAG_BIG_INT) ? js_bigint_add(ctx, bp, sp_bi, is_sub)
                                               : js_bigint_add(ctx, sp_bi, bp, is_sub);
        tjit_release_bi(ctx->rt, bp);
        if (unlikely(!res)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            return -1;
        }
        sp[-2] = tjit_compact_bigint(ctx, res);
        return 1;
    }
    if (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) {
        int64_t v1 = JS_VALUE_GET_SHORT_BIG_INT(op1);
        int64_t v2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
        int64_t v = is_sub ? (v1 - v2) : (v1 + v2);
        if (likely(v >= INT32_MIN && v <= INT32_MAX)) {
            sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)v);
            return 1;
        }
        JSBigInt *r = qjs_bigint_alloc_fast(ctx, 2);
        if (unlikely(!r)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            return -1;
        }
        r->tab[0] = (js_limb_t)(uint64_t)v;
        r->tab[1] = (js_limb_t)((uint64_t)v >> 32);
        sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, r);
        return 1;
    }
    return 0;
}

#if defined(__SIZEOF_INT128__)
/* Compute |a| * |b| into r[0..7] (512-bit unsigned) for na <= 8, nb <= 8; returns 1 on success, 0 on -2^255 edge */
static __maybe_unused __attribute__((hot, always_inline)) inline int
tjit_bi_mul_u256_words(const JSBigInt *a, const JSBigInt *b, uint64_t *r, int *out_neg)
{
    uint32_t na = (uint32_t)a->len, nb = (uint32_t)b->len;
    int a_neg = (int)(a->tab[na - 1u] >> 31);
    int b_neg = (int)(b->tab[nb - 1u] >> 31);
    uint64_t a0, a1, a2, a3;
    if (likely((na == 8u || na == 9u) && !a_neg)) {
        uint64_t aw[4];
        memcpy(aw, a->tab, 32);
        a0 = aw[0];
        a1 = aw[1];
        a2 = aw[2];
        a3 = aw[3];
    } else {
        uint32_t aext = a_neg ? UINT32_MAX : 0u;
        a0 = (uint64_t)a->tab[0] | ((uint64_t)(na > 1u ? a->tab[1] : aext) << 32);
        a1 =
            (uint64_t)(na > 2u ? a->tab[2] : aext) | ((uint64_t)(na > 3u ? a->tab[3] : aext) << 32);
        a2 =
            (uint64_t)(na > 4u ? a->tab[4] : aext) | ((uint64_t)(na > 5u ? a->tab[5] : aext) << 32);
        a3 =
            (uint64_t)(na > 6u ? a->tab[6] : aext) | ((uint64_t)(na > 7u ? a->tab[7] : aext) << 32);
    }
    if (a_neg) {
        a0 = ~a0 + 1u;
        uint64_t c = (a0 == 0u);
        a1 = ~a1 + c;
        c &= (a1 == 0u);
        a2 = ~a2 + c;
        c &= (a2 == 0u);
        a3 = ~a3 + c;
        if (unlikely(c && a3 == 0u))
            return 0;
    }
    *out_neg = a_neg ^ b_neg;
    r[8] = 0;
    if (a == b) {
        if (a2 == 0 && a3 == 0) {
            __uint128_t p00 = (__uint128_t)a0 * a0;
            __uint128_t p01 = (__uint128_t)a0 * a1;
            __uint128_t p11 = (__uint128_t)a1 * a1;
            uint64_t m1 = (uint64_t)p01;
            uint64_t m2 = (uint64_t)(p01 >> 64);
            uint64_t m3 = m2 >> 63;
            m2 = (m2 << 1) | (m1 >> 63);
            m1 = m1 << 1;
            r[0] = (uint64_t)p00;
            __uint128_t s1 = (__uint128_t)m1 + (uint64_t)(p00 >> 64);
            r[1] = (uint64_t)s1;
            __uint128_t s2 = p11 + m2 + (uint64_t)(s1 >> 64);
            r[2] = (uint64_t)s2;
            r[3] = m3 + (uint64_t)(s2 >> 64);
            r[4] = 0;
            r[5] = 0;
            r[6] = 0;
            r[7] = 0;
            return 1;
        }
        __uint128_t t = (__uint128_t)a0 * a1;
        uint64_t x1 = (uint64_t)t;
        t = (__uint128_t)a0 * a2 + (uint64_t)(t >> 64);
        uint64_t x2 = (uint64_t)t;
        t = (__uint128_t)a0 * a3 + (uint64_t)(t >> 64);
        uint64_t x3 = (uint64_t)t, x4 = (uint64_t)(t >> 64);
        t = (__uint128_t)a1 * a2 + x3;
        x3 = (uint64_t)t;
        t = (__uint128_t)a1 * a3 + x4 + (uint64_t)(t >> 64);
        x4 = (uint64_t)t;
        uint64_t x5 = (uint64_t)(t >> 64);
        t = (__uint128_t)a2 * a3 + x5;
        x5 = (uint64_t)t;
        uint64_t x6 = (uint64_t)(t >> 64);
        uint64_t x7 = x6 >> 63;
        x6 = (x6 << 1) | (x5 >> 63);
        x5 = (x5 << 1) | (x4 >> 63);
        x4 = (x4 << 1) | (x3 >> 63);
        x3 = (x3 << 1) | (x2 >> 63);
        x2 = (x2 << 1) | (x1 >> 63);
        x1 = x1 << 1;
        t = (__uint128_t)a0 * a0;
        r[0] = (uint64_t)t;
        t = (__uint128_t)x1 + (uint64_t)(t >> 64);
        r[1] = (uint64_t)t;
        t = (__uint128_t)a1 * a1 + x2 + (uint64_t)(t >> 64);
        r[2] = (uint64_t)t;
        t = (__uint128_t)x3 + (uint64_t)(t >> 64);
        r[3] = (uint64_t)t;
        t = (__uint128_t)a2 * a2 + x4 + (uint64_t)(t >> 64);
        r[4] = (uint64_t)t;
        t = (__uint128_t)x5 + (uint64_t)(t >> 64);
        r[5] = (uint64_t)t;
        t = (__uint128_t)a3 * a3 + x6 + (uint64_t)(t >> 64);
        r[6] = (uint64_t)t;
        r[7] = x7 + (uint64_t)(t >> 64);
        return 1;
    }
    uint64_t b0, b1, b2, b3;
    if (likely((nb == 8u || nb == 9u) && !b_neg)) {
        uint64_t bw[4];
        memcpy(bw, b->tab, 32);
        b0 = bw[0];
        b1 = bw[1];
        b2 = bw[2];
        b3 = bw[3];
    } else {
        uint32_t bext = b_neg ? UINT32_MAX : 0u;
        b0 = (uint64_t)b->tab[0] | ((uint64_t)(nb > 1u ? b->tab[1] : bext) << 32);
        b1 =
            (uint64_t)(nb > 2u ? b->tab[2] : bext) | ((uint64_t)(nb > 3u ? b->tab[3] : bext) << 32);
        b2 =
            (uint64_t)(nb > 4u ? b->tab[4] : bext) | ((uint64_t)(nb > 5u ? b->tab[5] : bext) << 32);
        b3 =
            (uint64_t)(nb > 6u ? b->tab[6] : bext) | ((uint64_t)(nb > 7u ? b->tab[7] : bext) << 32);
    }
    if (b_neg) {
        b0 = ~b0 + 1u;
        uint64_t c = (b0 == 0u);
        b1 = ~b1 + c;
        c &= (b1 == 0u);
        b2 = ~b2 + c;
        c &= (b2 == 0u);
        b3 = ~b3 + c;
        if (unlikely(c && b3 == 0u))
            return 0;
    }
    __uint128_t t = (__uint128_t)a0 * b0;
    r[0] = (uint64_t)t;
    t = (__uint128_t)a0 * b1 + (uint64_t)(t >> 64);
    r[1] = (uint64_t)t;
    t = (__uint128_t)a0 * b2 + (uint64_t)(t >> 64);
    r[2] = (uint64_t)t;
    t = (__uint128_t)a0 * b3 + (uint64_t)(t >> 64);
    r[3] = (uint64_t)t;
    r[4] = (uint64_t)(t >> 64);
    t = (__uint128_t)a1 * b0 + r[1];
    r[1] = (uint64_t)t;
    t = (__uint128_t)a1 * b1 + r[2] + (uint64_t)(t >> 64);
    r[2] = (uint64_t)t;
    t = (__uint128_t)a1 * b2 + r[3] + (uint64_t)(t >> 64);
    r[3] = (uint64_t)t;
    t = (__uint128_t)a1 * b3 + r[4] + (uint64_t)(t >> 64);
    r[4] = (uint64_t)t;
    r[5] = (uint64_t)(t >> 64);
    t = (__uint128_t)a2 * b0 + r[2];
    r[2] = (uint64_t)t;
    t = (__uint128_t)a2 * b1 + r[3] + (uint64_t)(t >> 64);
    r[3] = (uint64_t)t;
    t = (__uint128_t)a2 * b2 + r[4] + (uint64_t)(t >> 64);
    r[4] = (uint64_t)t;
    t = (__uint128_t)a2 * b3 + r[5] + (uint64_t)(t >> 64);
    r[5] = (uint64_t)t;
    r[6] = (uint64_t)(t >> 64);
    t = (__uint128_t)a3 * b0 + r[3];
    r[3] = (uint64_t)t;
    t = (__uint128_t)a3 * b1 + r[4] + (uint64_t)(t >> 64);
    r[4] = (uint64_t)t;
    t = (__uint128_t)a3 * b2 + r[5] + (uint64_t)(t >> 64);
    r[5] = (uint64_t)t;
    t = (__uint128_t)a3 * b3 + r[6] + (uint64_t)(t >> 64);
    r[6] = (uint64_t)t;
    r[7] = (uint64_t)(t >> 64);
    return 1;
}
#endif

static inline
    __attribute__((always_inline)) void tjit_bi_copy_u64_limbs(js_limb_t *dst, const uint64_t *rw,
                                                               uint32_t l)
{
    if (likely(l == 16u)) {
        memcpy(dst, rw, 64u);
    } else if (l == 17u) {
        memcpy(dst, rw, 64u);
        dst[16] = (js_limb_t)rw[8];
    } else if (l == 15u) {
        memcpy(dst, rw, 56u);
        dst[14] = (js_limb_t)rw[7];
    } else if (l == 8u) {
        memcpy(dst, rw, 32u);
    } else {
        uint32_t nw = l >> 1;
        for (uint32_t i = 0; i < nw; i++) {
            uint64_t w = rw[i];
            dst[i * 2u] = (js_limb_t)w;
            dst[i * 2u + 1u] = (js_limb_t)(w >> 32);
        }
        if (l & 1u)
            dst[l - 1u] = (js_limb_t)rw[nw];
    }
}

static __maybe_unused __attribute__((hot)) int tjit_bigint_mul_fast_op(JSContext *ctx, JSValue *sp,
                                                                       JSValue op1, JSValue op2)
{
    int t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
    if (t1 == JS_TAG_BIG_INT && t2 == JS_TAG_BIG_INT) {
        JSBigInt *p1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
        JSBigInt *p2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
#if defined(__SIZEOF_INT128__)
        if (likely((p1->len <= 8 ||
                    (p1->len == 9 && (p1->tab[8] == 0u || p1->tab[8] == UINT32_MAX))) &&
                   (p2->len <= 8 ||
                    (p2->len == 9 && (p2->tab[8] == 0u || p2->tab[8] == UINT32_MAX))))) {
            uint64_t rw[9];
            rw[8] = 0;
            int prod_neg = 0;
            if (likely(tjit_bi_mul_u256_words(p1, p2, rw, &prod_neg))) {
                uint32_t l;
                if (!prod_neg) {
                    l = qjs_bigint_u64_pos_len(rw, 8u);
                } else {
                    uint64_t bw = 0;
                    for (uint32_t k = 0; k < 9u; k++) {
                        uint64_t v = rw[k];
                        rw[k] = (uint64_t)0 - v - bw;
                        bw = (v | bw) != 0u ? 1u : 0u;
                    }
                    uint32_t nw = 9u;
                    while (nw > 1u && rw[nw - 1u] == UINT64_MAX)
                        nw--;
                    uint64_t top = rw[nw - 1u];
                    l = ((uint32_t)(top >> 32) != UINT32_MAX)
                            ? (nw * 2u + ((top >> 63) == 0u ? 1u : 0u))
                            : (nw * 2u - 1u + (((uint32_t)top >> 31) == 0u ? 1u : 0u));
                }
                JSRuntime *rt = ctx->rt;
                if (unlikely(l == 1u)) {
                    tjit_release_bi(rt, p1);
                    tjit_release_bi(rt, p2);
                    sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)rw[0]);
                    return 1;
                }
                if (JS_REF_COUNT(p1) == 1 && (uint32_t)p1->len == l && p1 != p2) {
                    tjit_bi_copy_u64_limbs(p1->tab, rw, l);
                    tjit_release_bi(rt, p2);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, p1);
                    return 1;
                }
                if (JS_REF_COUNT(p2) == 1 && (uint32_t)p2->len == l && p1 != p2) {
                    tjit_bi_copy_u64_limbs(p2->tab, rw, l);
                    tjit_release_bi(rt, p1);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, p2);
                    return 1;
                }
                JSBigInt *res = qjs_bigint_alloc_fast(ctx, (int)l);
                tjit_release_bi(rt, p1);
                tjit_release_bi(rt, p2);
                if (unlikely(!res)) {
                    sp[-2] = JS_UNDEFINED;
                    sp[-1] = JS_UNDEFINED;
                    return -1;
                }
                tjit_bi_copy_u64_limbs(res->tab, rw, l);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, res);
                return 1;
            }
        }
#endif
        JSBigInt *r = NULL;
        if (!qjs_bigint_mul_fast(ctx, p1, p2, &r))
            r = js_bigint_mul(ctx, p1, p2);
        tjit_release_bi(ctx->rt, p1);
        tjit_release_bi(ctx->rt, p2);
        if (unlikely(!r)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            return -1;
        }
        sp[-2] = tjit_compact_bigint(ctx, r);
        return 1;
    }
    if ((t1 == JS_TAG_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) ||
        (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_BIG_INT)) {
        JSValue bv = (t1 == JS_TAG_BIG_INT) ? op1 : op2;
        JSBigInt *bp = (JSBigInt *)JS_VALUE_GET_PTR(bv);
        int32_t sv = JS_VALUE_GET_SHORT_BIG_INT((t1 == JS_TAG_SHORT_BIG_INT) ? op1 : op2);
        if (sv == 0) {
            tjit_release_bi(ctx->rt, bp);
            sp[-2] = __JS_NewShortBigInt(ctx, 0);
            return 1;
        }
        if (sv == 1) {
            sp[-2] = bv;
            return 1;
        }
#if defined(__SIZEOF_INT128__)
        if (likely(bp->len <= 8 ||
                   (bp->len == 9 && (bp->tab[8] == 0u || bp->tab[8] == UINT32_MAX)))) {
            uint32_t na = (uint32_t)bp->len;
            int a_neg = (int)(bp->tab[na - 1u] >> 31);
            int b_neg = (sv < 0);
            uint64_t um = b_neg ? (uint64_t)(-(int64_t)sv) : (uint64_t)sv;
            uint32_t aext = a_neg ? UINT32_MAX : 0u;
            uint64_t a0 = (uint64_t)bp->tab[0] | ((uint64_t)(na > 1u ? bp->tab[1] : aext) << 32);
            uint64_t a1 = (uint64_t)(na > 2u ? bp->tab[2] : aext) |
                          ((uint64_t)(na > 3u ? bp->tab[3] : aext) << 32);
            uint64_t a2 = (uint64_t)(na > 4u ? bp->tab[4] : aext) |
                          ((uint64_t)(na > 5u ? bp->tab[5] : aext) << 32);
            uint64_t a3 = (uint64_t)(na > 6u ? bp->tab[6] : aext) |
                          ((uint64_t)(na > 7u ? bp->tab[7] : aext) << 32);
            int ok_abs = 1;
            if (a_neg) {
                a0 = ~a0 + 1u;
                uint64_t c = (a0 == 0u);
                a1 = ~a1 + c;
                c &= (a1 == 0u);
                a2 = ~a2 + c;
                c &= (a2 == 0u);
                a3 = ~a3 + c;
                if (unlikely(c && a3 == 0u))
                    ok_abs = 0;
            }
            if (likely(ok_abs)) {
                uint64_t r[6];
                __uint128_t t = (__uint128_t)a0 * um;
                r[0] = (uint64_t)t;
                t = (__uint128_t)a1 * um + (uint64_t)(t >> 64);
                r[1] = (uint64_t)t;
                t = (__uint128_t)a2 * um + (uint64_t)(t >> 64);
                r[2] = (uint64_t)t;
                t = (__uint128_t)a3 * um + (uint64_t)(t >> 64);
                r[3] = (uint64_t)t;
                r[4] = (uint64_t)(t >> 64);
                r[5] = 0;
                uint32_t l;
                if (a_neg ^ b_neg) {
                    uint64_t bw = 0;
                    for (uint32_t k = 0; k < 6u; k++) {
                        uint64_t v = r[k];
                        r[k] = (uint64_t)0 - v - bw;
                        bw = (v | bw) != 0u ? 1u : 0u;
                    }
                    uint32_t nw = 6u;
                    while (nw > 1u && r[nw - 1u] == UINT64_MAX)
                        nw--;
                    uint64_t top = r[nw - 1u];
                    l = ((uint32_t)(top >> 32) != UINT32_MAX)
                            ? (nw * 2u + ((top >> 63) == 0u ? 1u : 0u))
                            : (nw * 2u - 1u + (((uint32_t)top >> 31) == 0u ? 1u : 0u));
                } else {
                    l = qjs_bigint_u64_pos_len(r, 5u);
                }
                if (unlikely(l == 1u)) {
                    tjit_release_bi(ctx->rt, bp);
                    sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)r[0]);
                    return 1;
                }
                if (JS_REF_COUNT(bp) == 1 && (uint32_t)bp->len == l) {
                    qjs_bigint_store_u64_pos(bp->tab, r, l);
                    sp[-2] = bv;
                    return 1;
                }
                JSBigInt *res = qjs_bigint_alloc_fast(ctx, (int)l);
                tjit_release_bi(ctx->rt, bp);
                if (unlikely(!res)) {
                    sp[-2] = JS_UNDEFINED;
                    sp[-1] = JS_UNDEFINED;
                    return -1;
                }
                qjs_bigint_store_u64_pos(res->tab, r, l);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, res);
                return 1;
            }
        }
#endif
        JSBigIntBuf buf;
        JSBigInt *sp_bi = js_bigint_set_si(&buf, (js_slimb_t)sv);
        JSBigInt *res = js_bigint_mul(ctx, bp, sp_bi);
        tjit_release_bi(ctx->rt, bp);
        if (unlikely(!res)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            return -1;
        }
        sp[-2] = tjit_compact_bigint(ctx, res);
        return 1;
    }
    if (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) {
        int64_t v =
            (int64_t)JS_VALUE_GET_SHORT_BIG_INT(op1) * (int64_t)JS_VALUE_GET_SHORT_BIG_INT(op2);
        if (likely(v >= INT32_MIN && v <= INT32_MAX)) {
            sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)v);
            return 1;
        }
        JSBigInt *r = qjs_bigint_alloc_fast(ctx, 2);
        if (unlikely(!r)) {
            sp[-2] = JS_UNDEFINED;
            sp[-1] = JS_UNDEFINED;
            return -1;
        }
        r->tab[0] = (js_limb_t)(uint64_t)v;
        r->tab[1] = (js_limb_t)((uint64_t)v >> 32);
        sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, r);
        return 1;
    }
    return 0;
}

static __maybe_unused __attribute__((hot)) int tjit_bigint_mod_fast_op(JSContext *ctx, JSValue *sp,
                                                                       JSValue op1, JSValue op2)
{
    int t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
#if defined(__SIZEOF_INT128__) || (defined(_MSC_VER) && defined(_M_X64))
    if (likely(t1 == JS_TAG_BIG_INT && t2 == JS_TAG_BIG_INT)) {
        JSBigInt *bp1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
        JSBigInt *bp2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
        JSBigInt *br = NULL;
        int b_sign = (int)(bp2->tab[bp2->len - 1] >> 31);
        if (js_bigint_try_divrem_stack(ctx, bp1, bp2, bp1->len, bp2->len,
                                       (int)(bp1->tab[bp1->len - 1] >> 31), b_sign, true, &br)) {
            tjit_release_bi(ctx->rt, bp1);
            tjit_release_bi(ctx->rt, bp2);
            if (unlikely(!br)) {
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                return -1;
            }
            sp[-2] = tjit_compact_bigint(ctx, br);
            return 1;
        }
    } else if (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_BIG_INT) {
        /* Any canonical JS_TAG_BIG_INT has |bp2| > INT32_MAX >= |sv| (except INT32_MIN vs 2^31)! */
        JSBigInt *bp2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
        int32_t sv = JS_VALUE_GET_SHORT_BIG_INT(op1);
        if (likely(bp2->len > 2 || sv != INT32_MIN)) {
            tjit_release_bi(ctx->rt, bp2);
            sp[-2] = op1;
            return 1;
        }
    } else if (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) {
        int32_t v1 = JS_VALUE_GET_SHORT_BIG_INT(op1), v2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
        if (likely(v2 != 0 && !(v1 == INT32_MIN && v2 == -1))) {
            sp[-2] = __JS_NewShortBigInt(ctx, v1 % v2);
            return 1;
        }
    }
#endif
    return 0;
}

static __maybe_unused void tjit_asm_free_val_ctx(JSContext *ctx, void *ptr, int32_t tag)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(JS_REF_COUNT(ptr) > 1)) {
        int32_t nrc = --JS_REF_COUNT(ptr);
        if (unlikely(nrc == 1 && tag == JS_TAG_OBJECT &&
                     (((JSObject *)ptr)->turbo_obj_flags & TJIT_TURBO_SELF_VREF)))
            tjit_try_collapse_self_vref_rc1(rt, (JSObject *)ptr);
        return;
    }
    if (tag == JS_TAG_OBJECT) {
        if (likely(tjit_try_fast_free_leaf_obj(rt, (JSObject *)ptr)))
            return;
    } else if (tag == JS_TAG_STRING) {
        if (likely(tjit_try_fast_free_str_rc1(rt, (JSString *)ptr)))
            return;
    } else if (tag == JS_TAG_BIG_INT) {
        tjit_release_bi(rt, (JSBigInt *)ptr);
        return;
    }
    JS_FreeValue(ctx, JS_MKPTR(tag, ptr));
}

static __maybe_unused void tjit_asm_free_val_st(TJitState *st, void *ptr, int32_t tag)
{
    if (unlikely(st->ctx == NULL)) {
        JSValue *saved_sp = st->sp;
        tjit_materialize_thin_self_chain(st);
        if (st->b && (uintptr_t)(saved_sp - st->stack_buf) <= (uintptr_t)st->b->stack_size)
            st->sp = saved_sp;
    }
    tjit_asm_free_val_ctx(st->ctx, ptr, tag);
}

static __maybe_unused void tjit_slow_free_val(TJitState *st, void *ptr, int32_t tag)
{
    tjit_asm_free_val_st(st, ptr, tag);
}

static __maybe_unused int tjit_slow_add(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue op1 = sp[-2], op2 = sp[-1];
    int t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
    if ((t1 == JS_TAG_BIG_INT || t1 == JS_TAG_SHORT_BIG_INT) &&
        (t2 == JS_TAG_BIG_INT || t2 == JS_TAG_SHORT_BIG_INT)) {
        /* General in-place BigInt accumulator when `op1` is uniquely held by `sp[-2]` + the
         * target local/arg overwritten by the immediately following OP_put_loc/OP_put_arg. */
        const uint8_t *bi_bc_start = st->b ? st->b->byte_code_buf : NULL;
        const uint8_t *bi_bc_end = st->b ? (bi_bc_start + st->b->byte_code_len) : NULL;
        if (t1 == JS_TAG_BIG_INT && st->b && st->pc >= bi_bc_start && st->pc + 1 < bi_bc_end &&
            *st->pc == OP_add) {
            JSBigInt *p1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
            if (JS_REF_COUNT(p1) == 2 && p1->len >= 2 &&
                (t2 == JS_TAG_SHORT_BIG_INT || JS_VALUE_GET_PTR(op2) != p1)) {
                const uint8_t *nbc = st->pc + 1;
                const uint8_t *bc_end = bi_bc_end;
                {
                    int nop = nbc[0];
                    int32_t lidx = -1;
                    int is_arg_acc = 0;
                    if (st->var_buf) {
                        if (nop >= OP_put_loc0 && nop <= OP_put_loc3)
                            lidx = nop - OP_put_loc0;
                        else if (nop == OP_put_loc8 && nbc + 1 < bc_end)
                            lidx = nbc[1];
                        else if (nop == OP_put_loc && nbc + 2 < bc_end)
                            lidx = get_u16(nbc + 1);
                    }
                    if (lidx < 0 && st->arg_buf) {
                        if (nop >= OP_put_arg0 && nop <= OP_put_arg3) {
                            lidx = nop - OP_put_arg0;
                            is_arg_acc = 1;
                        } else if (nop == OP_put_arg && nbc + 2 < bc_end) {
                            lidx = get_u16(nbc + 1);
                            is_arg_acc = 1;
                        }
                    }
                    if (lidx >= 0 && lidx < (is_arg_acc ? st->b->arg_count : st->b->var_count)) {
                        JSValue sv = is_arg_acc ? st->arg_buf[lidx] : st->var_buf[lidx];
                        if (JS_VALUE_GET_TAG(sv) == JS_TAG_BIG_INT &&
                            JS_VALUE_GET_PTR(sv) == (void *)p1) {
                            if (t2 == JS_TAG_SHORT_BIG_INT) {
                                int32_t s2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
                                if (s2 > 0) {
                                    uint32_t lo = p1->tab[0];
                                    uint32_t sum0 = lo + (uint32_t)s2;
                                    if (likely(sum0 >= lo &&
                                               !(p1->len == 2 && p1->tab[1] == 0xFFFFFFFFu &&
                                                 (sum0 & 0x80000000u)))) {
                                        p1->tab[0] = sum0;
                                        sp[-2] = op1;
                                        st->sp = sp - 1;
                                        return 0;
                                    }
                                }
                            } else if (p1->len == 8) {
                                JSBigInt *p2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
                                if (p2->len == 8) {
                                    uint64_t a0 =
                                        (uint64_t)p1->tab[0] | ((uint64_t)p1->tab[1] << 32);
                                    uint64_t a1 =
                                        (uint64_t)p1->tab[2] | ((uint64_t)p1->tab[3] << 32);
                                    uint64_t a2 =
                                        (uint64_t)p1->tab[4] | ((uint64_t)p1->tab[5] << 32);
                                    uint64_t a3 =
                                        (uint64_t)p1->tab[6] | ((uint64_t)p1->tab[7] << 32);
                                    uint64_t b0 =
                                        (uint64_t)p2->tab[0] | ((uint64_t)p2->tab[1] << 32);
                                    uint64_t b1 =
                                        (uint64_t)p2->tab[2] | ((uint64_t)p2->tab[3] << 32);
                                    uint64_t b2 =
                                        (uint64_t)p2->tab[4] | ((uint64_t)p2->tab[5] << 32);
                                    uint64_t b3 =
                                        (uint64_t)p2->tab[6] | ((uint64_t)p2->tab[7] << 32);
                                    uint64_t r0 = a0 + b0, c0 = (r0 < a0);
                                    uint64_t u1 = a1 + b1, r1 = u1 + c0, c1 = (u1 < a1) | (r1 < u1);
                                    uint64_t u2 = a2 + b2, r2 = u2 + c1, c2 = (u2 < a2) | (r2 < u2);
                                    uint64_t r3 = a3 + b3 + c2;
                                    if (likely(!((((a3 ^ ~b3) & (a3 ^ r3)) >> 63)) &&
                                               (int64_t)r3 != (int64_t)(int32_t)r3)) {
                                        p1->tab[0] = (js_limb_t)r0;
                                        p1->tab[1] = (js_limb_t)(r0 >> 32);
                                        p1->tab[2] = (js_limb_t)r1;
                                        p1->tab[3] = (js_limb_t)(r1 >> 32);
                                        p1->tab[4] = (js_limb_t)r2;
                                        p1->tab[5] = (js_limb_t)(r2 >> 32);
                                        p1->tab[6] = (js_limb_t)r3;
                                        p1->tab[7] = (js_limb_t)(r3 >> 32);
                                        tjit_release_bi(ctx->rt, p2);
                                        sp[-2] = op1;
                                        st->sp = sp - 1;
                                        return 0;
                                    }
                                }
                            } else if (p1->len == 2) {
                                JSBigInt *p2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
                                if (p2->len == 2) {
                                    int64_t v1 = (int64_t)((uint64_t)p1->tab[0] |
                                                           ((uint64_t)p1->tab[1] << 32));
                                    int64_t v2 = (int64_t)((uint64_t)p2->tab[0] |
                                                           ((uint64_t)p2->tab[1] << 32));
                                    uint64_t ures = (uint64_t)v1 + (uint64_t)v2;
                                    int64_t sres = (int64_t)ures;
                                    if (likely(!((((uint64_t)v1 ^ ~(uint64_t)v2) &
                                                  ((uint64_t)v1 ^ ures)) >>
                                                 63) &&
                                               (sres < INT32_MIN || sres > INT32_MAX))) {
                                        p1->tab[0] = (js_limb_t)ures;
                                        p1->tab[1] = (js_limb_t)(ures >> 32);
                                        tjit_release_bi(ctx->rt, p2);
                                        sp[-2] = op1;
                                        st->sp = sp - 1;
                                        return 0;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        int rc = tjit_bigint_add_sub_fast(ctx, sp, op1, op2, 0);
        if (unlikely(rc < 0)) {
            tjit_ensure_leaf_sf_pc(st, 1);
            return 1;
        }
        st->sp = sp - 1;
        return 0;
    }
    if (likely((t1 == JS_TAG_STRING || t1 == JS_TAG_STRING_ROPE) &&
               (t2 == JS_TAG_STRING || t2 == JS_TAG_STRING_ROPE))) {
        /* G6-4b: General In-Place & Geometric-Slack String Accumulator (`loc += str`)!
         * When OP_add is immediately followed by OP_put_loc/OP_set_loc on `loc` holding `op1`:
         *  - If `JS_REF_COUNT(p1) == 2 && p1->atom_type == 0` (only `loc` + `sp[-2]`, so no slice or alias exists!)
         *    and `js_malloc_usable_size` fits `len1 + len2`, append `p2` in-place in O(len2) with 0 alloc!
         *  - Otherwise, if `len1 > 0`, allocate 2x geometric capacity slack via `js_alloc_string` so the
         *    next iterations hit the O(1) in-place path without Rope/O(N^2) churn! */
        const uint8_t *bc_start = st->b ? st->b->byte_code_buf : NULL;
        const uint8_t *bc_end = st->b ? (bc_start + st->b->byte_code_len) : NULL;
        if (t1 == JS_TAG_STRING && t2 == JS_TAG_STRING && st->b && st->pc >= bc_start &&
            st->pc + 1 < bc_end && *st->pc == OP_add) {
            const uint8_t *nbc = st->pc + 1;
            {
                int nop = nbc[0];
                int32_t lidx = -1;
                int32_t aidx = -1;
                int is_red_acc = 0;
                if (st->var_buf) {
                    if (nop >= OP_put_loc0 && nop <= OP_put_loc3)
                        lidx = nop - OP_put_loc0;
                    else if (nop >= OP_set_loc0 && nop <= OP_set_loc3)
                        lidx = nop - OP_set_loc0;
                    else if ((nop == OP_put_loc8 || nop == OP_set_loc8) && nbc + 1 < bc_end)
                        lidx = nbc[1];
                    else if ((nop == OP_put_loc || nop == OP_set_loc) && nbc + 2 < bc_end)
                        lidx = get_u16(nbc + 1);
                }
                if (lidx < 0 && st->arg_buf) {
                    if (nop >= OP_put_arg0 && nop <= OP_put_arg3)
                        aidx = nop - OP_put_arg0;
                    else if (nop >= OP_set_arg0 && nop <= OP_set_arg3)
                        aidx = nop - OP_set_arg0;
                    else if ((nop == OP_put_arg || nop == OP_set_arg) && nbc + 2 < bc_end)
                        aidx = get_u16(nbc + 1);
                }
                if (lidx < 0 && aidx < 0 && nop == OP_return && st->arg_buf && st->argc >= 1 &&
                    ctx->rt->tjit_rt && ctx->rt->tjit_rt->top_reduce_st == (void *)st)
                    is_red_acc = 1;
                if ((lidx >= 0 && lidx < st->b->var_count) ||
                    (aidx >= 0 && aidx < st->b->arg_count) || is_red_acc) {
                    JSValue sv = is_red_acc ? st->arg_buf[0]
                                            : ((aidx >= 0) ? st->arg_buf[aidx] : st->var_buf[lidx]);
                    JSString *p1 = JS_VALUE_GET_STRING(op1);
                    JSString *p2 = JS_VALUE_GET_STRING(op2);
                    if (JS_VALUE_GET_TAG(sv) == JS_TAG_STRING && JS_VALUE_GET_STRING(sv) == p1 &&
                        p1 != p2 && p1->is_wide_char == p2->is_wide_char) {
                        uint32_t len1 = p1->len, len2 = p2->len;
                        uint32_t nlen = len1 + len2;
                        if (len2 == 0) {
                            JS_FreeValue(ctx, op2);
                            st->sp = sp - 1;
                            return 0;
                        }
                        if (len1 > 0 && nlen <= 262144u) {
                            size_t req_sz = sizeof(JSString) + ((size_t)nlen << p1->is_wide_char) +
                                            1u - p1->is_wide_char;
                            if (JS_REF_COUNT(p1) == 2 && !p1->atom_type &&
                                p1->kind == JS_STRING_KIND_NORMAL &&
                                js_malloc_usable_size(ctx, p1) >= req_sz) {
                                if (unlikely(p1->hash))
                                    p1->hash = 0;
                                if (p1->is_wide_char) {
                                    memcpy(str16(p1) + len1, str16(p2), (size_t)len2 << 1);
                                } else {
                                    memcpy(str8(p1) + len1, str8(p2), len2);
                                    str8(p1)[nlen] = '\0';
                                }
                                p1->len = nlen;
                                JS_FreeValue(ctx, op2);
                                sp[-2] = op1;
                                st->sp = sp - 1;
                                return 0;
                            }
                            uint32_t cap =
                                (nlen < 32u) ? 64u : ((nlen <= 131072u) ? (nlen * 2u) : 262144u);
                            JSString *ns = js_alloc_string(ctx, (int)cap, p1->is_wide_char);
                            if (unlikely(!ns)) {
                                JS_FreeValue(ctx, op1);
                                JS_FreeValue(ctx, op2);
                                st->sp = sp - 2;
                                tjit_ensure_leaf_sf_pc(st, 1);
                                tjit_capture_backtrace_if_needed(ctx);
                                return 1;
                            }
                            if (p1->is_wide_char) {
                                memcpy(str16(ns), str16(p1), (size_t)len1 << 1);
                                memcpy(str16(ns) + len1, str16(p2), (size_t)len2 << 1);
                            } else {
                                memcpy(str8(ns), str8(p1), len1);
                                memcpy(str8(ns) + len1, str8(p2), len2);
                                str8(ns)[nlen] = '\0';
                            }
                            ns->len = nlen;
                            JS_FreeValue(ctx, op1);
                            JS_FreeValue(ctx, op2);
                            sp[-2] = JS_MKPTR(JS_TAG_STRING, ns);
                            st->sp = sp - 1;
                            return 0;
                        }
                    }
                }
            }
        }
        if (t1 == JS_TAG_STRING && t2 == JS_TAG_STRING) {
            JSString *a = JS_VALUE_GET_STRING(op1);
            JSString *b = JS_VALUE_GET_STRING(op2);
            if (unlikely(a->len == 0)) {
                tjit_dec_or_free_val(ctx, op1);
                sp[-2] = op2;
                st->sp = sp - 1;
                return 0;
            }
            if (unlikely(b->len == 0)) {
                tjit_dec_or_free_val(ctx, op2);
                sp[-2] = op1;
                st->sp = sp - 1;
                return 0;
            }
            if (likely(!a->is_wide_char && !b->is_wide_char && a->len <= JS_STRING_ROPE_SHORT_LEN &&
                       b->len <= JS_STRING_ROPE_SHORT_LEN)) {
                size_t nlen = (size_t)a->len + (size_t)b->len;
                if (JS_REF_COUNT(a) == 1 && !a->atom_type && a->kind == JS_STRING_KIND_NORMAL &&
                    js_malloc_usable_size(ctx, a) >= sizeof(JSString) + nlen + 1u) {
                    if (unlikely(a->hash))
                        a->hash = 0;
                    memcpy(str8(a) + a->len, str8(b), b->len);
                    a->len = (uint32_t)nlen;
                    str8(a)[nlen] = '\0';
                    tjit_dec_or_free_val(ctx, op2);
                    sp[-2] = op1;
                    st->sp = sp - 1;
                    return 0;
                }
                size_t alloc_len = nlen;
                if (nlen < 40u && st->b && st->pc >= bc_start && st->pc + 3 < bc_end &&
                    *st->pc == OP_add) {
                    const uint8_t *nbc = st->pc + 1;
                    if ((nbc[0] == OP_push_const8 && nbc + 2 < bc_end && nbc[2] == OP_add) ||
                        (nbc[0] == OP_push_const && nbc + 5 < bc_end && nbc[5] == OP_add))
                        alloc_len = 40u;
                }
                JSString *out = js_alloc_string(ctx, (int)alloc_len, 0);
                if (unlikely(!out)) {
                    JS_FreeValue(ctx, op1);
                    JS_FreeValue(ctx, op2);
                    st->sp = sp - 2;
                    tjit_ensure_leaf_sf_pc(st, 1);
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                uint8_t *dst = str8(out);
                memcpy(dst, str8(a), a->len);
                memcpy(dst + a->len, str8(b), b->len);
                dst[nlen] = '\0';
                out->len = (uint32_t)nlen;
                tjit_dec_or_free_val(ctx, op1);
                tjit_dec_or_free_val(ctx, op2);
                sp[-2] = JS_MKPTR(JS_TAG_STRING, out);
                st->sp = sp - 1;
                return 0;
            }
        }
        JSValue res = JS_ConcatString(ctx, op1, op2);
        if (unlikely(JS_IsException(res))) {
            st->sp = sp - 2;
            tjit_ensure_leaf_sf_pc(st, 1);
            return 1;
        }
        sp[-2] = res;
        st->sp = sp - 1;
        return 0;
    }
    if (t1 == JS_TAG_STRING && t2 == JS_TAG_INT) {
        JSString *a = JS_VALUE_GET_STRING(op1);
        if (unlikely(a->len == 0)) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
            JSValue res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(op2));
#else
            char ibuf[16];
            int ilen = (int)i32toa(ibuf, JS_VALUE_GET_INT(op2));
            JSValue res = js_new_string8_len(ctx, ibuf, ilen);
#endif
            tjit_dec_or_free_val(ctx, op1);
            if (unlikely(JS_IsException(res))) {
                st->sp = sp - 2;
                tjit_ensure_leaf_sf_pc(st, 1);
                return 1;
            }
            sp[-2] = res;
            st->sp = sp - 1;
            return 0;
        }
        if (likely(!a->is_wide_char && a->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            char ibuf[16];
            size_t ilen = i32toa(ibuf, JS_VALUE_GET_INT(op2));
            size_t nlen = (size_t)a->len + ilen;
            if (JS_REF_COUNT(a) == 1 && !a->atom_type && a->kind == JS_STRING_KIND_NORMAL &&
                js_malloc_usable_size(ctx, a) >= sizeof(JSString) + nlen + 1u) {
                if (unlikely(a->hash))
                    a->hash = 0;
                memcpy(str8(a) + a->len, ibuf, ilen);
                a->len = (uint32_t)nlen;
                str8(a)[nlen] = '\0';
                sp[-2] = op1;
                st->sp = sp - 1;
                return 0;
            }
            const uint8_t *bc_start_i = st->b ? st->b->byte_code_buf : NULL;
            const uint8_t *bc_end_i = st->b ? (bc_start_i + st->b->byte_code_len) : NULL;
            size_t alloc_len = nlen;
            if (nlen < 40u && st->b && st->pc >= bc_start_i && st->pc + 3 < bc_end_i &&
                *st->pc == OP_add) {
                const uint8_t *nbc = st->pc + 1;
                if ((nbc[0] == OP_push_const8 && nbc + 2 < bc_end_i && nbc[2] == OP_add) ||
                    (nbc[0] == OP_push_const && nbc + 5 < bc_end_i && nbc[5] == OP_add))
                    alloc_len = 40u;
            }
            JSString *out = js_alloc_string(ctx, (int)alloc_len, 0);
            if (unlikely(!out)) {
                JS_FreeValue(ctx, op1);
                st->sp = sp - 2;
                tjit_ensure_leaf_sf_pc(st, 1);
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            uint8_t *dst = str8(out);
            memcpy(dst, str8(a), a->len);
            memcpy(dst + a->len, ibuf, ilen);
            dst[nlen] = '\0';
            out->len = (uint32_t)nlen;
            tjit_dec_or_free_val(ctx, op1);
            sp[-2] = JS_MKPTR(JS_TAG_STRING, out);
            st->sp = sp - 1;
            return 0;
        }
    }
    if (t1 == JS_TAG_INT && t2 == JS_TAG_STRING) {
        JSString *b = JS_VALUE_GET_STRING(op2);
        if (unlikely(b->len == 0)) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
            JSValue res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(op1));
#else
            char ibuf[16];
            int ilen = (int)i32toa(ibuf, JS_VALUE_GET_INT(op1));
            JSValue res = js_new_string8_len(ctx, ibuf, ilen);
#endif
            tjit_dec_or_free_val(ctx, op2);
            if (unlikely(JS_IsException(res))) {
                st->sp = sp - 2;
                tjit_ensure_leaf_sf_pc(st, 1);
                return 1;
            }
            sp[-2] = res;
            st->sp = sp - 1;
            return 0;
        }
        if (likely(!b->is_wide_char && b->len <= JS_STRING_ROPE_SHORT_LEN)) {
            char ibuf[16];
            size_t ilen = i32toa(ibuf, JS_VALUE_GET_INT(op1));
            size_t nlen = ilen + (size_t)b->len;
            JSString *out = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!out)) {
                JS_FreeValue(ctx, op2);
                st->sp = sp - 2;
                tjit_ensure_leaf_sf_pc(st, 1);
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            uint8_t *dst = str8(out);
            memcpy(dst, ibuf, ilen);
            memcpy(dst + ilen, str8(b), b->len);
            dst[nlen] = '\0';
            tjit_dec_or_free_val(ctx, op2);
            sp[-2] = JS_MKPTR(JS_TAG_STRING, out);
            st->sp = sp - 1;
            return 0;
        }
    }
    if ((t2 == JS_TAG_STRING && JS_VALUE_GET_STRING(op2)->len == 0 && JS_TAG_IS_FLOAT64(t1)) ||
        (t1 == JS_TAG_STRING && JS_VALUE_GET_STRING(op1)->len == 0 && JS_TAG_IS_FLOAT64(t2))) {
        JSValue num = (t2 == JS_TAG_STRING) ? op1 : op2;
        JSValue estr = (t2 == JS_TAG_STRING) ? op2 : op1;
        JSValue res = js_number_toString(ctx, num, 0, NULL, 1);
        tjit_dec_or_free_val(ctx, estr);
        if (unlikely(JS_IsException(res))) {
            st->sp = sp - 2;
            tjit_ensure_leaf_sf_pc(st, 1);
            return 1;
        }
        sp[-2] = res;
        st->sp = sp - 1;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    if (unlikely(js_add_slow(ctx, sp)))
        return 1;
    st->sp = sp - 1;
    return 0;
}

static __maybe_unused int tjit_slow_sub(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int rc = tjit_bigint_add_sub_fast(ctx, sp, sp[-2], sp[-1], 1);
    if (likely(rc > 0)) {
        st->sp = sp - 1;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 0);
    if (unlikely(rc < 0 || js_binary_arith_slow(ctx, sp, OP_sub)))
        return 1;
    st->sp = sp - 1;
    return 0;
}

static __maybe_unused int tjit_slow_mul(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int rc = tjit_bigint_mul_fast_op(ctx, sp, sp[-2], sp[-1]);
    if (likely(rc > 0)) {
        st->sp = sp - 1;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 0);
    if (unlikely(rc < 0 || js_binary_arith_slow(ctx, sp, OP_mul)))
        return 1;
    st->sp = sp - 1;
    return 0;
}

static inline int tjit_fast_number_mod(JSValue op1, JSValue op2, JSValue *out)
{
    int64_t t1 = JS_VALUE_GET_NORM_TAG(op1);
    int64_t t2 = JS_VALUE_GET_NORM_TAG(op2);
    if (unlikely((t1 != JS_TAG_INT && t1 != JS_TAG_FLOAT64) ||
                 (t2 != JS_TAG_INT && t2 != JS_TAG_FLOAT64)))
        return 0;
    double d1 = (t1 == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(op1) : JS_VALUE_GET_FLOAT64(op1);
    double d2 = (t2 == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(op2) : JS_VALUE_GET_FLOAT64(op2);
    /* Bit-exact hardware remainder for exact 52-bit integer doubles (positive or
     * negative divisor), trivial |d1| < |d2|, and exact |d2| == 1.0 fractional
     * remainder without calling libm fmod() or materializing a lazy JSStackFrame. */
    double ad2 = fabs(d2);
    if (likely(ad2 > 0.0 && ad2 < 4503599627370496.0 && d1 > -4503599627370496.0 &&
               d1 < 4503599627370496.0)) {
        int64_t i1 = (int64_t)d1;
        int64_t i2 = (int64_t)ad2;
        if (likely((double)i1 == d1 && (double)i2 == ad2)) {
            int64_t r = i1 % i2;
            if (r == 0 && signbit(d1))
                *out = js_float64(-0.0);
            else if (r >= INT32_MIN && r <= INT32_MAX)
                *out = js_int32((int32_t)r);
            else
                *out = js_float64((double)r);
            return 1;
        }
        if (fabs(d1) < ad2) {
            *out = js_float64(d1);
            return 1;
        }
        if (ad2 == 1.0) {
            double r = d1 - trunc(d1);
            *out = js_float64((r == 0.0 && signbit(d1)) ? -0.0 : r);
            return 1;
        }
    }
    *out = js_float64(fmod(d1, d2));
    return 1;
}

static __maybe_unused int tjit_slow_mod(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue fast_res;
    if (likely(tjit_fast_number_mod(sp[-2], sp[-1], &fast_res))) {
        sp[-2] = fast_res;
        st->sp = sp - 1;
        return 0;
    }
    int rc = tjit_bigint_mod_fast_op(ctx, sp, sp[-2], sp[-1]);
    if (likely(rc > 0)) {
        st->sp = sp - 1;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 0);
    if (unlikely(rc < 0 || js_binary_arith_slow(ctx, sp, OP_mod)))
        return 1;
    st->sp = sp - 1;
    return 0;
}

/* Fused (sp[-2] * sp[-1]) % mod_slot (with optional pow2-style intermediate set_loc + final put_loc!).
 * packed_info:
 *   bit 0..15  = mod_idx
 *   bit 16     = mod_is_arg (1 = arg_buf, 0 = var_buf)
 *   bit 17     = has_dst_loc (pow2 pattern: OP_mul; OP_set_loc dst; OP_get_slot mod; OP_mod; OP_put_loc dst)
 *   bit 18..31 = dst_loc
 */
static __maybe_unused __attribute__((hot)) int tjit_bi_stub_add(JSContext *ctx, JSValue *sp)
{
    return tjit_bigint_add_sub_fast(ctx, sp, sp[-2], sp[-1], 0);
}
static __maybe_unused __attribute__((hot)) int tjit_bi_stub_sub(JSContext *ctx, JSValue *sp)
{
    return tjit_bigint_add_sub_fast(ctx, sp, sp[-2], sp[-1], 1);
}
static __maybe_unused __attribute__((hot)) int tjit_bi_stub_mul(JSContext *ctx, JSValue *sp)
{
    return tjit_bigint_mul_fast_op(ctx, sp, sp[-2], sp[-1]);
}
static __maybe_unused __attribute__((hot)) int tjit_bi_stub_mod(JSContext *ctx, JSValue *sp)
{
    return tjit_bigint_mod_fast_op(ctx, sp, sp[-2], sp[-1]);
}

static __maybe_unused int tjit_asm_str_eq_same_len(JSString *a, JSString *b)
{
    uint32_t len = a->len;
    if (len == 0)
        return 1;
    if (likely(!a->is_wide_char && !b->is_wide_char))
        return memcmp(str8(a), str8(b), len) == 0;
    if (a->is_wide_char && b->is_wide_char && a->kind == JS_STRING_KIND_NORMAL &&
        b->kind == JS_STRING_KIND_NORMAL)
        return memcmp(str16(a), str16(b), (size_t)len * 2) == 0;
    return js_string_memcmp(a, b, len) == 0;
}

static inline int tjit_fast_val_to_int32(JSValue v, int32_t *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_INT || tag == JS_TAG_BOOL) {
        *out = JS_VALUE_GET_INT(v);
        return 1;
    }
    if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_NULL) {
        *out = 0;
        return 1;
    }
    if (JS_TAG_IS_FLOAT64(tag)) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (unlikely(isnan(d) || isinf(d) || d == 0.0)) {
            *out = 0;
            return 1;
        }
        /* Exact single-instruction int64 truncation for |d| < 2^63 (no libm fmod!) */
        if (likely(d > -9223372036854775808.0 && d < 9223372036854775808.0)) {
            int64_t i64 = (int64_t)d;
            *out = (int32_t)(uint32_t)(uint64_t)i64;
            return 1;
        }
    }
    return 0;
}

static inline int tjit_fast_val_to_f64_num(JSValue v, double *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_INT) {
        *out = (double)JS_VALUE_GET_INT(v);
        return 1;
    }
    if (JS_TAG_IS_FLOAT64(tag)) {
        *out = JS_VALUE_GET_FLOAT64(v);
        return 1;
    }
    if (tag == JS_TAG_BOOL) {
        *out = (double)JS_VALUE_GET_INT(v);
        return 1;
    }
    if (tag == JS_TAG_NULL) {
        *out = 0.0;
        return 1;
    }
    if (tag == JS_TAG_UNDEFINED) {
        *out = NAN;
        return 1;
    }
    return 0;
}

static __maybe_unused int tjit_slow_binop(TJitState *st, int op)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int is_un = (op == OP_neg || op == OP_not || op == OP_inc || op == OP_dec || op == OP_plus ||
                 op == OP_lnot);
    JSValue op2 = sp[-1], op1 = is_un ? JS_UNDEFINED : sp[-2];
    JSValue res;
    switch (op) {
    case OP_add: {
        int rc = tjit_bigint_add_sub_fast(ctx, sp, op1, op2, 0);
        if (rc > 0) {
            st->sp = sp - 1;
            return 0;
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (rc < 0 || js_add_slow(ctx, sp))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_sub: {
        double d1, d2;
        if (likely(tjit_fast_val_to_f64_num(op1, &d1) && tjit_fast_val_to_f64_num(op2, &d2))) {
            double dr = d1 - d2;
            if (dr >= -2147483648.0 && dr <= 2147483647.0) {
                int32_t ir = (int32_t)dr;
                sp[-2] =
                    ((double)ir == dr && !(ir == 0 && signbit(dr))) ? js_int32(ir) : js_float64(dr);
            } else {
                sp[-2] = js_float64(dr);
            }
            st->sp = sp - 1;
            return 0;
        }
        int rc = tjit_bigint_add_sub_fast(ctx, sp, op1, op2, 1);
        if (rc > 0) {
            st->sp = sp - 1;
            return 0;
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (rc < 0 || js_binary_arith_slow(ctx, sp, OP_sub))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_mul: {
        double d1, d2;
        if (likely(tjit_fast_val_to_f64_num(op1, &d1) && tjit_fast_val_to_f64_num(op2, &d2))) {
            double dr = d1 * d2;
            if (dr >= -2147483648.0 && dr <= 2147483647.0) {
                int32_t ir = (int32_t)dr;
                sp[-2] =
                    ((double)ir == dr && !(ir == 0 && signbit(dr))) ? js_int32(ir) : js_float64(dr);
            } else {
                sp[-2] = js_float64(dr);
            }
            st->sp = sp - 1;
            return 0;
        }
        int rc = tjit_bigint_mul_fast_op(ctx, sp, op1, op2);
        if (rc > 0) {
            st->sp = sp - 1;
            return 0;
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (rc < 0 || js_binary_arith_slow(ctx, sp, OP_mul))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_div: {
        if (JS_VALUE_GET_TAG(op1) == JS_TAG_BIG_INT && JS_VALUE_GET_TAG(op2) == JS_TAG_BIG_INT) {
            JSBigInt *bp1 = (JSBigInt *)JS_VALUE_GET_PTR(op1),
                     *bp2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
            JSBigInt *br = NULL;
            if (js_bigint_try_divrem_stack(ctx, bp1, bp2, bp1->len, bp2->len,
                                           (int)(bp1->tab[bp1->len - 1] >> 31),
                                           (int)(bp2->tab[bp2->len - 1] >> 31), false, &br)) {
                tjit_release_bi(ctx->rt, bp1);
                tjit_release_bi(ctx->rt, bp2);
                if (unlikely(!br)) {
                    sp[-2] = JS_UNDEFINED;
                    sp[-1] = JS_UNDEFINED;
                    tjit_ensure_leaf_sf_pc(st, 0);
                    return 1;
                }
                sp[-2] = tjit_compact_bigint(ctx, br);
                st->sp = sp - 1;
                return 0;
            }
        } else if (JS_VALUE_GET_TAG(op1) == JS_TAG_SHORT_BIG_INT &&
                   JS_VALUE_GET_TAG(op2) == JS_TAG_SHORT_BIG_INT) {
            int32_t v1 = JS_VALUE_GET_SHORT_BIG_INT(op1), v2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
            if (likely(v2 != 0 && !(v1 == INT32_MIN && v2 == -1))) {
                sp[-2] = __JS_NewShortBigInt(ctx, v1 / v2);
                st->sp = sp - 1;
                return 0;
            }
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_binary_arith_slow(ctx, sp, OP_div))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_mod: {
        JSValue fast_res;
        if (likely(tjit_fast_number_mod(op1, op2, &fast_res))) {
            sp[-2] = fast_res;
            st->sp = sp - 1;
            return 0;
        }
        int rc = tjit_bigint_mod_fast_op(ctx, sp, op1, op2);
        if (rc > 0) {
            st->sp = sp - 1;
            return 0;
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (rc < 0 || js_binary_arith_slow(ctx, sp, OP_mod))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_pow:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_binary_arith_slow(ctx, sp, OP_pow))
            return 1;
        st->sp = sp - 1;
        return 0;
    case OP_shr: {
        int32_t i1, i2;
        if (likely(tjit_fast_val_to_int32(op1, &i1) && tjit_fast_val_to_int32(op2, &i2))) {
            uint32_t ur = (uint32_t)i1 >> ((uint32_t)i2 & 31u);
            sp[-2] = (ur <= (uint32_t)INT32_MAX) ? js_int32((int32_t)ur) : js_float64((double)ur);
            st->sp = sp - 1;
            return 0;
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_shr_slow(ctx, sp))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_shl:
    case OP_sar:
    case OP_and:
    case OP_xor:
    case OP_or: {
        int32_t fi1, fi2;
        if (likely(tjit_fast_val_to_int32(op1, &fi1) && tjit_fast_val_to_int32(op2, &fi2))) {
            int32_t fr;
            if (op == OP_and)
                fr = fi1 & fi2;
            else if (op == OP_or)
                fr = fi1 | fi2;
            else if (op == OP_xor)
                fr = fi1 ^ fi2;
            else if (op == OP_shl)
                fr = (int32_t)((uint32_t)fi1 << ((uint32_t)fi2 & 31u));
            else
                fr = fi1 >> ((uint32_t)fi2 & 31u);
            sp[-2] = js_int32(fr);
            st->sp = sp - 1;
            return 0;
        }
        int t1 = JS_VALUE_GET_TAG(op1), t2 = JS_VALUE_GET_TAG(op2);
        if (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) {
            int32_t v1 = JS_VALUE_GET_SHORT_BIG_INT(op1), v2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
            if (op == OP_and) {
                sp[-2] = __JS_NewShortBigInt(ctx, v1 & v2);
                st->sp = sp - 1;
                return 0;
            }
            if (op == OP_or) {
                sp[-2] = __JS_NewShortBigInt(ctx, v1 | v2);
                st->sp = sp - 1;
                return 0;
            }
            if (op == OP_xor) {
                sp[-2] = __JS_NewShortBigInt(ctx, v1 ^ v2);
                st->sp = sp - 1;
                return 0;
            }
            if (op == OP_sar && v2 >= 0) {
                sp[-2] = __JS_NewShortBigInt(ctx, v2 >= 31 ? (v1 >> 31) : (v1 >> v2));
                st->sp = sp - 1;
                return 0;
            }
            if (op == OP_shl && v2 >= 0 && v2 <= 224) {
                if (v1 == 0 || v2 == 0) {
                    sp[-2] = __JS_NewShortBigInt(ctx, v1);
                    st->sp = sp - 1;
                    return 0;
                }
                if (v2 <= 32) {
                    int64_t sh = (int64_t)((uint64_t)(int64_t)v1 << v2);
                    if (sh >= INT32_MIN && sh <= INT32_MAX) {
                        sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)sh);
                        st->sp = sp - 1;
                        return 0;
                    }
                    JSBigInt *r2 = qjs_bigint_alloc_fast(ctx, 2);
                    if (unlikely(!r2)) {
                        tjit_ensure_leaf_sf_pc(st, 0);
                        return 1;
                    }
                    r2->tab[0] = (js_limb_t)(uint64_t)sh;
                    r2->tab[1] = (js_limb_t)((uint64_t)sh >> 32);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, r2);
                    st->sp = sp - 1;
                    return 0;
                }
                uint64_t s[5];
                uint64_t sext = (v1 < 0) ? UINT64_MAX : 0u;
                for (uint32_t k = 0; k < 5u; k++)
                    s[k] = sext;
                uint32_t woff = (uint32_t)v2 >> 6, boff = (uint32_t)v2 & 63u;
                for (uint32_t k = 0; k < woff; k++)
                    s[k] = 0u;
                uint64_t uv = (uint64_t)(int64_t)v1;
                s[woff] = uv << boff;
                if (woff + 1u < 5u)
                    s[woff + 1u] = boff ? ((uv >> (64u - boff)) | (sext << boff)) : sext;
                uint32_t l;
                if (v1 > 0) {
                    uint32_t nw = 5u;
                    while (nw > 1u && s[nw - 1u] == 0u)
                        nw--;
                    uint64_t top = s[nw - 1u];
                    l = (top >> 32) ? (nw * 2u + (uint32_t)(top >> 63))
                                    : (nw * 2u - 1u + (uint32_t)((uint32_t)top >> 31));
                } else {
                    uint32_t nw = 5u;
                    while (nw > 1u && s[nw - 1u] == UINT64_MAX)
                        nw--;
                    uint64_t top = s[nw - 1u];
                    l = ((uint32_t)(top >> 32) != UINT32_MAX)
                            ? (nw * 2u + ((top >> 63) == 0u ? 1u : 0u))
                            : (nw * 2u - 1u + (((uint32_t)top >> 31) == 0u ? 1u : 0u));
                }
                JSBigInt *rb = qjs_bigint_alloc_fast(ctx, (int)l);
                if (unlikely(!rb)) {
                    tjit_ensure_leaf_sf_pc(st, 0);
                    return 1;
                }
                qjs_bigint_store_u64_pos(rb->tab, s, l);
                sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, rb);
                st->sp = sp - 1;
                return 0;
            }
        } else if ((t1 == JS_TAG_BIG_INT || t1 == JS_TAG_SHORT_BIG_INT) &&
                   (t2 == JS_TAG_BIG_INT || t2 == JS_TAG_SHORT_BIG_INT)) {
            if (op == OP_and) {
                if (t1 == JS_TAG_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) {
                    int32_t m2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
                    if (likely(m2 >= 0)) {
                        JSBigInt *bp1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
                        int32_t rv = (int32_t)(bp1->tab[0] & (uint32_t)m2);
                        tjit_release_bi(ctx->rt, bp1);
                        sp[-2] = __JS_NewShortBigInt(ctx, rv);
                        st->sp = sp - 1;
                        return 0;
                    }
                } else if (t1 == JS_TAG_SHORT_BIG_INT && t2 == JS_TAG_BIG_INT) {
                    int32_t m1 = JS_VALUE_GET_SHORT_BIG_INT(op1);
                    if (likely(m1 >= 0)) {
                        JSBigInt *bp2 = (JSBigInt *)JS_VALUE_GET_PTR(op2);
                        int32_t rv = (int32_t)((uint32_t)m1 & bp2->tab[0]);
                        tjit_release_bi(ctx->rt, bp2);
                        sp[-2] = __JS_NewShortBigInt(ctx, rv);
                        st->sp = sp - 1;
                        return 0;
                    }
                }
            }
            if (op == OP_sar && t1 == JS_TAG_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT) {
                JSBigInt *bp1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
                int32_t sh = JS_VALUE_GET_SHORT_BIG_INT(op2);
                uint32_t na = (uint32_t)bp1->len;
                uint32_t eff_na = (na == 9u && bp1->tab[8] == 0u) ? 8u : na;
                if (sh >= 64 && sh <= 256 && eff_na <= 8u && (bp1->tab[na - 1u] >> 31) == 0u) {
                    uint64_t src[5] = {0, 0, 0, 0, 0};
                    memcpy(src, bp1->tab, (size_t)eff_na * 4u);
                    uint32_t wsh = (uint32_t)sh >> 6, bsh = (uint32_t)sh & 63u;
                    if (wsh >= 4u) {
                        tjit_release_bi(ctx->rt, bp1);
                        sp[-2] = __JS_NewShortBigInt(ctx, 0);
                        st->sp = sp - 1;
                        return 0;
                    }
                    uint64_t w[4] = {0, 0, 0, 0};
                    for (uint32_t k = 0; k < 4u - wsh; k++)
                        w[k] = bsh ? ((src[k + wsh] >> bsh) | (src[k + wsh + 1u] << (64u - bsh)))
                                   : src[k + wsh];
                    uint32_t l = qjs_bigint_u64_pos_len(w, 4u - wsh);
                    if (l == 1u && w[0] <= (uint64_t)INT32_MAX) {
                        tjit_release_bi(ctx->rt, bp1);
                        sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)w[0]);
                        st->sp = sp - 1;
                        return 0;
                    }
                    JSBigInt *rb = qjs_bigint_alloc_fast(ctx, (int)l);
                    if (unlikely(!rb)) {
                        tjit_ensure_leaf_sf_pc(st, 0);
                        return 1;
                    }
                    qjs_bigint_store_u64_pos(rb->tab, w, l);
                    tjit_release_bi(ctx->rt, bp1);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, rb);
                    st->sp = sp - 1;
                    return 0;
                }
                if (likely(sh > 0 && sh < 64 && eff_na <= 8u && (bp1->tab[na - 1u] >> 31) == 0u)) {
                    na = eff_na;
                    uint64_t w[4] = {0, 0, 0, 0};
                    memcpy(w, bp1->tab, (size_t)na * 4u);
                    uint32_t rsh = (uint32_t)sh, lsh = 64u - rsh;
                    w[0] = (w[0] >> rsh) | (w[1] << lsh);
                    w[1] = (w[1] >> rsh) | (w[2] << lsh);
                    w[2] = (w[2] >> rsh) | (w[3] << lsh);
                    w[3] = (w[3] >> rsh);
                    uint32_t l = qjs_bigint_u64_pos_len(w, 4u);
                    if (unlikely(l == 1u)) {
                        tjit_release_bi(ctx->rt, bp1);
                        sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)w[0]);
                        st->sp = sp - 1;
                        return 0;
                    }
                    if (JS_REF_COUNT(bp1) == 1 && na == l) {
                        memcpy(bp1->tab, w, (size_t)l * 4u);
                        sp[-2] = op1;
                        st->sp = sp - 1;
                        return 0;
                    }
                    JSBigInt *res = qjs_bigint_alloc_fast(ctx, (int)l);
                    tjit_release_bi(ctx->rt, bp1);
                    if (unlikely(!res)) {
                        tjit_ensure_leaf_sf_pc(st, 0);
                        return 1;
                    }
                    memcpy(res->tab, w, (size_t)l * 4u);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, res);
                    st->sp = sp - 1;
                    return 0;
                }
            }
            if (t1 == JS_TAG_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT &&
                (op == OP_shl || op == OP_sar)) {
                int fr = qjs_binary_logic_bigint_fast(ctx, sp, (OPCodeEnum)op, op1, op2);
                if (fr > 0) {
                    st->sp = sp - 1;
                    return 0;
                }
                if (fr < 0) {
                    tjit_ensure_leaf_sf_pc(st, 0);
                    return 1;
                }
            } else if (op == OP_and && t1 == JS_TAG_BIG_INT && t2 == JS_TAG_SHORT_BIG_INT &&
                       JS_VALUE_GET_SHORT_BIG_INT(op2) >= 0) {
                JSBigInt *bp1 = (JSBigInt *)JS_VALUE_GET_PTR(op1);
                int32_t mask_v = (int32_t)(bp1->tab[0] & (uint32_t)JS_VALUE_GET_SHORT_BIG_INT(op2));
                tjit_release_bi(ctx->rt, bp1);
                sp[-2] = __JS_NewShortBigInt(ctx, mask_v);
                st->sp = sp - 1;
                return 0;
            } else if (op == OP_and || op == OP_or || op == OP_xor) {
                JSBigInt *bp1 = (t1 == JS_TAG_BIG_INT) ? (JSBigInt *)JS_VALUE_GET_PTR(op1) : NULL;
                JSBigInt *bp2 = (t2 == JS_TAG_BIG_INT) ? (JSBigInt *)JS_VALUE_GET_PTR(op2) : NULL;
                if (likely((!bp1 || bp1->len <= 8) && (!bp2 || bp2->len <= 8))) {
                    uint64_t a[5], b_w[5], s[5];
                    if (bp1) {
                        tjit_bi_load_u256_ext(bp1, a);
                    } else {
                        int64_t sv1 = JS_VALUE_GET_SHORT_BIG_INT(op1);
                        uint64_t sx1 = (sv1 < 0) ? UINT64_MAX : 0u;
                        a[0] = (uint64_t)sv1;
                        a[1] = sx1;
                        a[2] = sx1;
                        a[3] = sx1;
                        a[4] = sx1;
                    }
                    if (bp2) {
                        tjit_bi_load_u256_ext(bp2, b_w);
                    } else {
                        int64_t sv2 = JS_VALUE_GET_SHORT_BIG_INT(op2);
                        uint64_t sx2 = (sv2 < 0) ? UINT64_MAX : 0u;
                        b_w[0] = (uint64_t)sv2;
                        b_w[1] = sx2;
                        b_w[2] = sx2;
                        b_w[3] = sx2;
                        b_w[4] = sx2;
                    }
                    if (op == OP_and) {
                        for (int k = 0; k < 5; k++)
                            s[k] = a[k] & b_w[k];
                    } else if (op == OP_or) {
                        for (int k = 0; k < 5; k++)
                            s[k] = a[k] | b_w[k];
                    } else {
                        for (int k = 0; k < 5; k++)
                            s[k] = a[k] ^ b_w[k];
                    }
                    uint32_t l;
                    if ((s[4] >> 63) == 0u) {
                        uint32_t nw = 5u;
                        while (nw > 1u && s[nw - 1u] == 0u)
                            nw--;
                        uint64_t top = s[nw - 1u];
                        l = (top >> 32) ? (nw * 2u + (uint32_t)(top >> 63))
                                        : (nw * 2u - 1u + (uint32_t)((uint32_t)top >> 31));
                    } else {
                        uint32_t nw = 5u;
                        while (nw > 1u && s[nw - 1u] == UINT64_MAX)
                            nw--;
                        uint64_t top = s[nw - 1u];
                        l = ((uint32_t)(top >> 32) != UINT32_MAX)
                                ? (nw * 2u + ((top >> 63) == 0u ? 1u : 0u))
                                : (nw * 2u - 1u + (((uint32_t)top >> 31) == 0u ? 1u : 0u));
                    }
                    JSRuntime *rt = ctx->rt;
                    if (l == 1u) {
                        if (bp1)
                            tjit_release_bi(rt, bp1);
                        if (bp2)
                            tjit_release_bi(rt, bp2);
                        sp[-2] = __JS_NewShortBigInt(ctx, (js_slimb_t)s[0]);
                        st->sp = sp - 1;
                        return 0;
                    }
                    if (bp1 && JS_REF_COUNT(bp1) == 1 && (uint32_t)bp1->len == l && bp1 != bp2) {
                        qjs_bigint_store_u64_pos(bp1->tab, s, l);
                        if (bp2)
                            tjit_release_bi(rt, bp2);
                        sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, bp1);
                        st->sp = sp - 1;
                        return 0;
                    }
                    if (bp2 && JS_REF_COUNT(bp2) == 1 && (uint32_t)bp2->len == l && bp1 != bp2) {
                        qjs_bigint_store_u64_pos(bp2->tab, s, l);
                        if (bp1)
                            tjit_release_bi(rt, bp1);
                        sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, bp2);
                        st->sp = sp - 1;
                        return 0;
                    }
                    JSBigInt *rb = qjs_bigint_alloc_fast(ctx, (int)l);
                    if (bp1)
                        tjit_release_bi(rt, bp1);
                    if (bp2)
                        tjit_release_bi(rt, bp2);
                    if (unlikely(!rb)) {
                        tjit_ensure_leaf_sf_pc(st, 0);
                        return 1;
                    }
                    qjs_bigint_store_u64_pos(rb->tab, s, l);
                    sp[-2] = JS_MKPTR(JS_TAG_BIG_INT, rb);
                    st->sp = sp - 1;
                    return 0;
                }
            }
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_binary_logic_slow(ctx, sp, (OPCodeEnum)op))
            return 1;
        st->sp = sp - 1;
        return 0;
    }
    case OP_lt:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_relational_slow(ctx, sp, OP_lt))
            return 1;
        st->sp = sp - 1;
        return 0;
    case OP_lte:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_relational_slow(ctx, sp, OP_lte))
            return 1;
        st->sp = sp - 1;
        return 0;
    case OP_gt:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_relational_slow(ctx, sp, OP_gt))
            return 1;
        st->sp = sp - 1;
        return 0;
    case OP_gte:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_relational_slow(ctx, sp, OP_gte))
            return 1;
        st->sp = sp - 1;
        return 0;
    case OP_eq:
    case OP_neq:
        if (JS_VALUE_GET_TAG(op1) == JS_TAG_STRING && JS_VALUE_GET_TAG(op2) == JS_TAG_STRING) {
            JSString *s1 = JS_VALUE_GET_STRING(op1), *s2 = JS_VALUE_GET_STRING(op2);
            int r = (s1 == s2) || (s1->len == s2->len && tjit_asm_str_eq_same_len(s1, s2));
            JS_FreeValue(ctx, op1);
            JS_FreeValue(ctx, op2);
            sp[-2] = JS_NewBool(ctx, r ^ (op == OP_neq));
            st->sp = sp - 1;
            return 0;
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_eq_slow(ctx, sp, op == OP_neq))
            return 1;
        st->sp = sp - 1;
        return 0;
    case OP_strict_eq:
    case OP_strict_neq: {
        if (JS_VALUE_GET_TAG(op1) == JS_TAG_STRING && JS_VALUE_GET_TAG(op2) == JS_TAG_STRING) {
            JSString *s1 = JS_VALUE_GET_STRING(op1), *s2 = JS_VALUE_GET_STRING(op2);
            int r = (s1 == s2) || (s1->len == s2->len && tjit_asm_str_eq_same_len(s1, s2));
            JS_FreeValue(ctx, op1);
            JS_FreeValue(ctx, op2);
            sp[-2] = JS_NewBool(ctx, r ^ (op == OP_strict_neq));
            st->sp = sp - 1;
            return 0;
        }
        int r = js_strict_eq(ctx, op1, op2);
        JS_FreeValue(ctx, op1);
        JS_FreeValue(ctx, op2);
        sp[-2] = JS_NewBool(ctx, r ^ (op == OP_strict_neq));
        st->sp = sp - 1;
        return 0;
    }
    case OP_neg: {
        JSValue v = sp[-1];
        if (JS_VALUE_GET_TAG(v) == JS_TAG_BIG_INT) {
            JSBigInt *bp = (JSBigInt *)JS_VALUE_GET_PTR(v);
            if (likely(bp->len <= 8)) {
                uint64_t a[5], s[5];
                tjit_bi_load_u256_ext(bp, a);
                uint64_t bw = 0;
                for (uint32_t k = 0; k < 5u; k++) {
                    uint64_t wk = a[k];
                    s[k] = (uint64_t)0 - wk - bw;
                    bw = (wk | bw) != 0u ? 1u : 0u;
                }
                uint32_t l;
                if ((s[4] >> 63) == 0u) {
                    uint32_t nw = 5u;
                    while (nw > 1u && s[nw - 1u] == 0u)
                        nw--;
                    uint64_t top = s[nw - 1u];
                    l = (top >> 32) ? (nw * 2u + (uint32_t)(top >> 63))
                                    : (nw * 2u - 1u + (uint32_t)((uint32_t)top >> 31));
                } else {
                    uint32_t nw = 5u;
                    while (nw > 1u && s[nw - 1u] == UINT64_MAX)
                        nw--;
                    uint64_t top = s[nw - 1u];
                    l = ((uint32_t)(top >> 32) != UINT32_MAX)
                            ? (nw * 2u + ((top >> 63) == 0u ? 1u : 0u))
                            : (nw * 2u - 1u + (((uint32_t)top >> 31) == 0u ? 1u : 0u));
                }
                if (unlikely(l == 1u)) {
                    tjit_release_bi(ctx->rt, bp);
                    sp[-1] = __JS_NewShortBigInt(ctx, (js_slimb_t)s[0]);
                    return 0;
                }
                if (JS_REF_COUNT(bp) == 1 && (uint32_t)bp->len == l) {
                    qjs_bigint_store_u64_pos(bp->tab, s, l);
                    return 0;
                }
                JSBigInt *res = qjs_bigint_alloc_fast(ctx, (int)l);
                tjit_release_bi(ctx->rt, bp);
                if (unlikely(!res)) {
                    tjit_ensure_leaf_sf_pc(st, 0);
                    return 1;
                }
                qjs_bigint_store_u64_pos(res->tab, s, l);
                sp[-1] = JS_MKPTR(JS_TAG_BIG_INT, res);
                return 0;
            }
        } else if (JS_VALUE_GET_TAG(v) == JS_TAG_SHORT_BIG_INT) {
            int64_t nv = -(int64_t)JS_VALUE_GET_SHORT_BIG_INT(v);
            if (likely(nv <= INT32_MAX)) {
                sp[-1] = __JS_NewShortBigInt(ctx, (js_slimb_t)nv);
                return 0;
            }
        }
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_unary_arith_slow(ctx, sp, OP_neg))
            return 1;
        return 0;
    }
    case OP_inc:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_unary_arith_slow(ctx, sp, OP_inc))
            return 1;
        return 0;
    case OP_dec:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_unary_arith_slow(ctx, sp, OP_dec))
            return 1;
        return 0;
    case OP_not:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_not_slow(ctx, sp))
            return 1;
        return 0;
    case OP_plus:
        tjit_ensure_leaf_sf_pc(st, 0);
        if (js_unary_arith_slow(ctx, sp, OP_plus))
            return 1;
        return 0;
    case OP_lnot: {
        JSValue op_v = sp[-1];
        int bv = JS_ToBoolFree(ctx, op_v);
        if (bv < 0) {
            sp[-1] = JS_UNDEFINED;
            return 1;
        }
        sp[-1] = JS_NewBool(ctx, !bv);
        return 0;
    }
    default:
        (void)res;
        return 1;
    }
}

static __maybe_unused int tjit_slow_inc_dec_loc(TJitState *st, int idx, int is_dec)
{
    JSContext *ctx = st->ctx;
    JSValue v = st->var_buf[idx];
    int vt = JS_VALUE_GET_TAG(v);
    if (vt == JS_TAG_INT || JS_TAG_IS_FLOAT64(vt)) {
        double d = (vt == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(v) : JS_VALUE_GET_FLOAT64(v);
        st->var_buf[idx] = js_number(is_dec ? (d - 1.0) : (d + 1.0));
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 0);
    JSValue tmp[1] = {JS_DupValue(ctx, v)};
    if (js_unary_arith_slow(ctx, tmp + 1, is_dec ? OP_dec : OP_inc)) {
        return 1;
    }
    JS_FreeValue(ctx, st->var_buf[idx]);
    st->var_buf[idx] = tmp[0];
    return 0;
}

static __maybe_unused int tjit_slow_add_loc(TJitState *st, int idx)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue lhs = st->var_buf[idx], rhs = sp[-1];
    int lt = JS_VALUE_GET_TAG(lhs), rt = JS_VALUE_GET_TAG(rhs);
    if ((lt == JS_TAG_INT || JS_TAG_IS_FLOAT64(lt)) &&
        (rt == JS_TAG_INT || JS_TAG_IS_FLOAT64(rt))) {
        double dl = (lt == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(lhs) : JS_VALUE_GET_FLOAT64(lhs);
        double dr = (rt == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(rhs) : JS_VALUE_GET_FLOAT64(rhs);
        st->sp = sp - 1;
        st->var_buf[idx] = js_number(dl + dr);
        return 0;
    }
    if ((lt == JS_TAG_BIG_INT || lt == JS_TAG_SHORT_BIG_INT) &&
        (rt == JS_TAG_BIG_INT || rt == JS_TAG_SHORT_BIG_INT)) {
        if (lt == JS_TAG_SHORT_BIG_INT && rt == JS_TAG_SHORT_BIG_INT) {
            int64_t v =
                (int64_t)JS_VALUE_GET_SHORT_BIG_INT(lhs) + (int64_t)JS_VALUE_GET_SHORT_BIG_INT(rhs);
            if (likely(v >= INT32_MIN && v <= INT32_MAX)) {
                st->var_buf[idx] = __JS_NewShortBigInt(ctx, (js_slimb_t)v);
                st->sp = sp - 1;
                return 0;
            }
        }
        JSValue pair[2] = {lhs, rhs};
        st->var_buf[idx] = JS_UNDEFINED;
        st->sp = sp - 1;
        int rc = tjit_bigint_add_sub_fast(ctx, pair + 2, lhs, rhs, 0);
        if (unlikely(rc < 0)) {
            tjit_ensure_leaf_sf_pc(st, 2);
            return 1;
        }
        st->var_buf[idx] = pair[0];
        return 0;
    }
    if (likely(lt == JS_TAG_STRING && rt == JS_TAG_STRING)) {
        /* G6-4b parity for fused `loc += str` (TJIT_SLOW_ADD_LOC): lhs lives only in var_buf[idx],
         * so JS_REF_COUNT(p1) == 1 guarantees exclusive ownership (no alias/slice) for O(1) append. */
        JSString *p1 = JS_VALUE_GET_STRING(lhs);
        JSString *p2 = JS_VALUE_GET_STRING(rhs);
        uint32_t len1 = p1->len, len2 = p2->len;
        if (len2 == 0) {
            JS_FreeValue(ctx, rhs);
            st->sp = sp - 1;
            return 0;
        }
        if (len1 == 0) {
            JS_FreeValue(ctx, lhs);
            st->var_buf[idx] = rhs;
            st->sp = sp - 1;
            return 0;
        }
        uint32_t nlen = len1 + len2;
        if (p1 != p2 && p1->is_wide_char == p2->is_wide_char && nlen <= 262144u) {
            size_t req_sz =
                sizeof(JSString) + ((size_t)nlen << p1->is_wide_char) + 1u - p1->is_wide_char;
            if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL &&
                js_malloc_usable_size(ctx, p1) >= req_sz) {
                if (unlikely(p1->hash))
                    p1->hash = 0;
                if (p1->is_wide_char) {
                    memcpy(str16(p1) + len1, str16(p2), (size_t)len2 << 1);
                } else {
                    memcpy(str8(p1) + len1, str8(p2), len2);
                    str8(p1)[nlen] = '\0';
                }
                p1->len = nlen;
                JS_FreeValue(ctx, rhs);
                st->sp = sp - 1;
                return 0;
            }
            uint32_t cap = (nlen < 32u) ? 64u : ((nlen <= 131072u) ? (nlen * 2u) : 262144u);
            JSString *ns = js_alloc_string(ctx, (int)cap, p1->is_wide_char);
            if (unlikely(!ns)) {
                JS_FreeValue(ctx, rhs);
                st->sp = sp - 1;
                tjit_ensure_leaf_sf_pc(st, 2);
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            if (p1->is_wide_char) {
                memcpy(str16(ns), str16(p1), (size_t)len1 << 1);
                memcpy(str16(ns) + len1, str16(p2), (size_t)len2 << 1);
            } else {
                memcpy(str8(ns), str8(p1), len1);
                memcpy(str8(ns) + len1, str8(p2), len2);
                str8(ns)[nlen] = '\0';
            }
            ns->len = nlen;
            JS_FreeValue(ctx, lhs);
            JS_FreeValue(ctx, rhs);
            st->var_buf[idx] = JS_MKPTR(JS_TAG_STRING, ns);
            st->sp = sp - 1;
            return 0;
        }
    }
    if (lt == JS_TAG_STRING && rt == JS_TAG_INT) {
        JSString *p1 = JS_VALUE_GET_STRING(lhs);
        if (unlikely(p1->len == 0)) {
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
            JSValue res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(rhs));
#else
            char ibuf[16];
            int ilen = (int)i32toa(ibuf, JS_VALUE_GET_INT(rhs));
            JSValue res = js_new_string8_len(ctx, ibuf, ilen);
#endif
            st->sp = sp - 1;
            if (unlikely(JS_IsException(res))) {
                tjit_ensure_leaf_sf_pc(st, 2);
                return 1;
            }
            JS_FreeValue(ctx, lhs);
            st->var_buf[idx] = res;
            return 0;
        }
        if (likely(!p1->is_wide_char && p1->len <= 262144u - 16u)) {
            char ibuf[16];
            uint32_t ilen = (uint32_t)i32toa(ibuf, JS_VALUE_GET_INT(rhs));
            uint32_t nlen = p1->len + ilen;
            size_t req_sz = sizeof(JSString) + (size_t)nlen + 1u;
            if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL &&
                js_malloc_usable_size(ctx, p1) >= req_sz) {
                if (unlikely(p1->hash))
                    p1->hash = 0;
                memcpy(str8(p1) + p1->len, ibuf, ilen);
                str8(p1)[nlen] = '\0';
                p1->len = nlen;
                st->sp = sp - 1;
                return 0;
            }
            uint32_t cap = (nlen < 32u) ? 64u : ((nlen <= 131072u) ? (nlen * 2u) : 262144u);
            JSString *ns = js_alloc_string(ctx, (int)cap, 0);
            if (unlikely(!ns)) {
                st->sp = sp - 1;
                tjit_ensure_leaf_sf_pc(st, 2);
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            memcpy(str8(ns), str8(p1), p1->len);
            memcpy(str8(ns) + p1->len, ibuf, ilen);
            str8(ns)[nlen] = '\0';
            ns->len = nlen;
            JS_FreeValue(ctx, lhs);
            st->var_buf[idx] = JS_MKPTR(JS_TAG_STRING, ns);
            st->sp = sp - 1;
            return 0;
        }
    }
    tjit_ensure_leaf_sf_pc(st, 2);
    JSValue pair[2];
    pair[0] = JS_DupValue(ctx, lhs);
    pair[1] = rhs;
    st->sp = sp - 1;
    if (js_add_slow(ctx, pair + 2)) {
        return 1;
    }
    JS_FreeValue(ctx, st->var_buf[idx]);
    st->var_buf[idx] = pair[0];
    return 0;
}

static __maybe_unused int tjit_slow_to_bool(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue v = sp[-1];
    st->sp = sp - 1;
    int r = JS_ToBoolFree(ctx, v);
    return r; /* 0 or 1 */
}

static inline int tjit_direct_call_js_nt(JSContext *ctx, JSValueConst func_obj,
                                         JSValueConst this_obj, JSValueConst new_target, int argc,
                                         JSValue *call_argv, JSValue *pret, int is_ctor);
static inline int tjit_direct_call_js(JSContext *ctx, JSValueConst func_obj, JSValueConst this_val,
                                      int argc, JSValue *call_argv, JSValue *pret);
static __maybe_unused TJitMegaEntry *tjit_ensure_mega_cache(TJitRuntime *jrt);
static __maybe_unused void tjit_mega_cache_fill(JSContext *ctx, JSShape *rec_sh, uint32_t atom,
                                                JSObject *holder, uint32_t slot);

static inline int tc_atom_can_lower_bracket_to_field(JSContext *ctx, uint32_t atom)
{
    if (!ctx || __JS_AtomIsTaggedInt((JSAtom)atom))
        return 0;
    JSRuntime *rt = ctx->rt;
    if (atom == 0 || atom >= (uint32_t)rt->atom_size || !rt->atom_array[atom])
        return 0;
    JSString *s = (JSString *)rt->atom_array[atom];
    if (s->atom_type == JS_ATOM_TYPE_SYMBOL || s->atom_type == JS_ATOM_TYPE_GLOBAL_SYMBOL)
        return 1;
    if (s->atom_type != JS_ATOM_TYPE_STRING)
        return 0;
    uint32_t dummy_idx = 0;
    if (JS_AtomIsArrayIndex(ctx, &dummy_idx, (JSAtom)atom))
        return 0;
    if (JS_AtomIsNumericIndex(ctx, (JSAtom)atom) != 0)
        return 0;
    return 1;
}

typedef struct TJitStrProtoInfo {
    int mode; /* 0=none, 1=sproto own normal data */
    JSObject *sproto;
    JSShape *sproto_sh;
    int32_t slot;
    uint32_t prs_off;
} TJitStrProtoInfo;

static __maybe_unused void tc_classify_str_proto(JSContext *ctx, uint32_t atom,
                                                 TJitStrProtoInfo *info)
{
    memset(info, 0, sizeof(*info));
    if ((JSAtom)atom == JS_ATOM_length || __JS_AtomIsTaggedInt((JSAtom)atom) ||
        JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_STRING]) != JS_TAG_OBJECT)
        return;
    JSObject *sproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_STRING]);
    if (!sproto || sproto->class_id != JS_CLASS_STRING)
        return;
    JSProperty *spr = NULL;
    JSShapeProperty *sprs = find_own_property(&spr, sproto, (JSAtom)atom);
    if (sprs && (sprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
        sproto->is_prototype = true;
        info->mode = 1;
        info->sproto = sproto;
        info->sproto_sh = sproto->shape;
        info->slot = (int32_t)(spr - sproto->prop);
        info->prs_off = (uint32_t)((const uint8_t *)sprs - (const uint8_t *)sproto->shape);
    }
}

static inline int tjit_is_typed_array_cid(uint32_t cid)
{
    return (uint32_t)(cid - JS_CLASS_UINT8C_ARRAY) <=
           (uint32_t)(JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
}

static __maybe_unused int tjit_ta_proto_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    uint64_t ep = rt->property_ic_epoch;
    if (unlikely(!jrt || !ep || !ctx->class_proto))
        return 0;
    if (likely(jrt->ta_proto_ctx == (void *)ctx && jrt->ta_proto_epoch == ep))
        return 1;
    JSObject *tap = NULL;
    for (uint32_t cid = JS_CLASS_UINT8C_ARRAY; cid <= JS_CLASS_FLOAT64_ARRAY; cid++) {
        if (JS_VALUE_GET_TAG(ctx->class_proto[cid]) != JS_TAG_OBJECT)
            return 0;
        JSObject *cp = JS_VALUE_GET_OBJ(ctx->class_proto[cid]);
        if (!cp || cp->is_exotic || !cp->shape)
            return 0;
        JSObject *p_up = cp->shape->proto;
        if (!p_up || p_up->is_exotic || !p_up->shape)
            return 0;
        if (!tap)
            tap = p_up;
        else if (tap != p_up)
            return 0;
    }
    if (!tap)
        return 0;
    JSAtom a_bl = JS_ATOM_NULL, a_bo = JS_ATOM_NULL, a_buf = JS_ATOM_NULL;
    JSShapeProperty *tprops = get_shape_prop(tap->shape);
    for (int i = 0; i < tap->shape->prop_count; i++) {
        JSAtom ca = tprops[i].atom;
        if (__JS_AtomIsTaggedInt(ca) || (uint32_t)ca >= (uint32_t)rt->atom_size)
            continue;
        JSAtomStruct *as = rt->atom_array[ca];
        if (!as || atom_is_free(as) || as->is_wide_char || as->atom_type != JS_ATOM_TYPE_STRING)
            continue;
        const uint8_t *ab = str8(as);
        if (as->len == 10 && memcmp(ab, "byteLength", 10) == 0)
            a_bl = ca;
        else if (as->len == 10 && memcmp(ab, "byteOffset", 10) == 0)
            a_bo = ca;
        else if (as->len == 6 && memcmp(ab, "buffer", 6) == 0)
            a_buf = ca;
    }
    if (!a_bl || !a_bo || !a_buf)
        return 0;
    for (uint32_t cid = JS_CLASS_UINT8C_ARRAY; cid <= JS_CLASS_FLOAT64_ARRAY; cid++) {
        JSObject *cp = JS_VALUE_GET_OBJ(ctx->class_proto[cid]);
        JSProperty *dpr = NULL;
        if (find_own_property(&dpr, cp, JS_ATOM_length) || find_own_property(&dpr, cp, a_bl) ||
            find_own_property(&dpr, cp, a_bo) || find_own_property(&dpr, cp, a_buf))
            return 0;
    }
    JSAtom ta_atoms[4] = {JS_ATOM_length, a_bl, a_bo, a_buf};
    JSObject *getters[4];
    for (int i = 0; i < 4; i++) {
        JSProperty *gpr = NULL;
        JSShapeProperty *gprs = find_own_property(&gpr, tap, ta_atoms[i]);
        if (!gprs || (gprs->flags & JS_PROP_TMASK) != JS_PROP_GETSET)
            return 0;
        JSObject *g = gpr->u.getset.getter;
        if (!g || g->class_id != JS_CLASS_C_FUNCTION || g->u.cfunc.cproto != JS_CFUNC_getter)
            return 0;
        getters[i] = g;
    }
    if (getters[0]->u.cfunc.c_function.getter != js_typed_array_get_length ||
        getters[1]->u.cfunc.c_function.getter != js_typed_array_get_byteLength ||
        getters[2]->u.cfunc.c_function.getter != js_typed_array_get_byteOffset ||
        getters[3]->u.cfunc.c_function.getter != js_typed_array_get_buffer)
        return 0;
    tap->is_prototype = true;
    for (uint32_t cid = JS_CLASS_UINT8C_ARRAY; cid <= JS_CLASS_FLOAT64_ARRAY; cid++)
        JS_VALUE_GET_OBJ(ctx->class_proto[cid])->is_prototype = true;
    jrt->ta_len_getter = getters[0];
    jrt->ta_blen_getter = getters[1];
    jrt->ta_boff_getter = getters[2];
    jrt->ta_buf_getter = getters[3];
    jrt->ta_atom_byteLength = (uint32_t)a_bl;
    jrt->ta_atom_byteOffset = (uint32_t)a_bo;
    jrt->ta_atom_buffer = (uint32_t)a_buf;
    jrt->ta_proto_ctx = (void *)ctx;
    jrt->ta_proto_epoch = rt->property_ic_epoch;
    return jrt->ta_proto_epoch != 0;
}

static inline int tjit_try_fast_ta_prop_get(JSContext *ctx, JSObject *p, uint32_t atom,
                                            JSValue *out)
{
    if (!tjit_is_typed_array_cid(p->class_id) || !p->shape || p->shape->prop_count != 0)
        return 0;
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (!tjit_ta_proto_intact(ctx, jrt))
        return 0;
    if (atom != JS_ATOM_length && atom != jrt->ta_atom_byteLength &&
        atom != jrt->ta_atom_byteOffset && atom != jrt->ta_atom_buffer)
        return 0;
    if (p->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[p->class_id]))
        return 0;
    JSTypedArray *ta = p->u.typed_array;
    if (unlikely(!ta || ta->track_rab || !ta->buffer))
        return 0;
    JSArrayBuffer *ab = ta->buffer->u.array_buffer;
    if (unlikely(!ab || ab->detached || ab->max_byte_length >= 0))
        return 0;
    if (atom == JS_ATOM_length) {
        *out = js_int32((int32_t)p->u.array.count);
        return 1;
    }
    if (atom == jrt->ta_atom_byteLength) {
        *out = js_uint32(ta->length);
        return 1;
    }
    if (atom == jrt->ta_atom_byteOffset) {
        *out = js_uint32(ta->offset);
        return 1;
    }
    *out = js_dup(JS_MKPTR(JS_TAG_OBJECT, ta->buffer));
    return 1;
}

/* Dual-ISA cold-fill & unhashed/TypedArray/BracketIC helper for poly/mega property get.
 * Populates 4-way mega_cache, learns site->churn>>16 on unhashed own shapes, or learns bric->own_slot!
 * mode: 0 = JSPropertyICSite* in ptr_arg, 1 = TJitBracketICSite* in ptr_arg.
 * Returns 0 on hit (*out_val written, dup'd), 1 on miss (caller falls back to C IC/slow path). */
static __maybe_unused int tjit_portable_mega_bric_get(JSContext *ctx, JSObject *p, uint32_t atom,
                                                      void *ptr_arg, uint32_t mode,
                                                      JSValue *out_val)
{
    if (unlikely(!p || !p->shape))
        return 1;
    if (p->is_exotic) {
        if (tjit_try_fast_ta_prop_get(ctx, p, atom, out_val)) {
#ifdef QJS_PROPERTY_IC
            if (mode == 0)
                tjit_ic_poison_homo_hint((JSPropertyICSite *)ptr_arg);
#endif
            return 0;
        }
        if (p->class_id == JS_CLASS_ARRAY) {
            if (__JS_AtomIsTaggedInt(atom))
                return 1;
            if (atom == JS_ATOM_length && p->fast_array && p->shape->prop_count >= 1 &&
                get_shape_prop(p->shape)[0].atom == JS_ATOM_length &&
                !(get_shape_prop(p->shape)[0].flags & JS_PROP_TMASK)) {
#ifdef QJS_PROPERTY_IC
                if (mode == 0)
                    tjit_ic_poison_homo_hint((JSPropertyICSite *)ptr_arg);
#endif
                *out_val = JS_DupValue(ctx, p->prop[0].u.value);
                return 0;
            }
        } else if (tjit_is_typed_array_cid(p->class_id)) {
            if (__JS_AtomIsTaggedInt(atom) || atom >= (uint32_t)ctx->rt->atom_size)
                return 1;
            JSAtomStruct *as = ctx->rt->atom_array[atom];
            if (!as || atom_is_free(as))
                return 1;
            if (as->atom_type < JS_ATOM_TYPE_SYMBOL) {
                if (as->is_wide_char || as->len <= 0)
                    return 1;
                uint8_t c0 = str8(as)[0];
                if (c0 != '_' && (uint32_t)(c0 - 'a') > 25u)
                    return 1;
            }
        } else {
            return 1;
        }
    }
    JSShape *sh = p->shape;
    JSProperty *pr = NULL;
    JSShapeProperty *prs =
        (!p->is_exotic || p->class_id == JS_CLASS_ARRAY || tjit_is_typed_array_cid(p->class_id))
            ? find_own_property(&pr, p, (JSAtom)atom)
            : NULL;
    if (prs) {
        if (unlikely((prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                     JS_IsUninitialized(pr->u.value))) {
#ifdef QJS_PROPERTY_IC
            if (mode == 0 && (prs->flags & JS_PROP_TMASK) == JS_PROP_GETSET)
                tjit_ic_poison_homo_hint((JSPropertyICSite *)ptr_arg);
#endif
            return 1;
        }
        uint32_t slot = (uint32_t)(pr - p->prop);
        {
            uint32_t prs_off4 = (uint32_t)(offsetof(JSShape, hash_table) >> 2) + 1u +
                                (uint32_t)sh->prop_hash_mask + (slot << 1);
            TJitRuntime *jrt_m = ctx->rt->tjit_rt;
            TJitMegaEntry *mc = (prs_off4 < 0xFFFEu && slot <= 65532u && jrt_m)
                                    ? tjit_ensure_mega_cache(jrt_m)
                                    : NULL;
            if (mc) {
                uint32_t idx0 = (uint32_t)((((uintptr_t)sh >> 5) ^ (atom * 0x9e3779b1u)) &
                                           (TJIT_MEGA_CACHE_SIZE - 4u));
                uint32_t way = ((uint32_t)((uintptr_t)sh >> 9) ^ (atom >> 2)) & 3u;
                for (uint32_t w = 0; w < 4u; w++) {
                    if (mc[idx0 + w].shape == (void *)sh && mc[idx0 + w].atom == atom) {
                        way = w;
                        goto wr_own_mc;
                    }
                }
                for (uint32_t w = 0; w < 4u; w++) {
                    if (mc[idx0 + w].shape == NULL) {
                        way = w;
                        break;
                    }
                }
            wr_own_mc:
                mc[idx0 + way].shape = (void *)sh;
                mc[idx0 + way].holder = NULL;
                mc[idx0 + way].epoch = 0;
                mc[idx0 + way].atom = atom;
                mc[idx0 + way].slot = (uint16_t)slot;
                mc[idx0 + way].prs_off4 = (uint16_t)prs_off4;
            }
            if (!p->is_exotic && jrt_m && atom < (uint32_t)ctx->rt->atom_size) {
                JSAtomStruct *ias = ctx->rt->atom_array[atom];
                if (ias && !atom_is_free(ias) &&
                    (ias->atom_type == JS_ATOM_TYPE_SYMBOL ||
                     ias->atom_type == JS_ATOM_TYPE_GLOBAL_SYMBOL ||
                     (mode == 1 && ias->atom_type == JS_ATOM_TYPE_STRING))) {
                    TJitIStrPropEntry *ict = tjit_ensure_istr_cache(jrt_m);
                    if (ict) {
                        uint32_t ii = (uint32_t)((((uintptr_t)sh >> 5) ^ ((uintptr_t)ias >> 4)) &
                                                 (TJIT_ISTR_CACHE_SIZE - 1u));
                        ict[ii].shape = sh;
                        ict[ii].str = (JSString *)ias;
                        ict[ii].atom = atom;
                        ict[ii].slot = slot;
                        ict[ii].hash_mask = (uint32_t)sh->prop_hash_mask;
                    }
                }
            }
        }
#ifdef QJS_PROPERTY_IC
        if (mode == 0)
            tjit_ic_update_homo_own_slot((JSPropertyICSite *)ptr_arg, slot, p->is_exotic);
#endif
        if (mode == 1 && ptr_arg && !p->is_exotic && slot < 65535u) {
            TJitBracketICSite *bric = (TJitBracketICSite *)ptr_arg;
            bric->own_slot = (uint16_t)slot;
        }
        *out_val = JS_DupValue(ctx, pr->u.value);
        return 0;
    }
    JSObject *cur = sh->proto;
    int hops = 0;
    while (cur && hops < 16) {
        if (unlikely(cur->is_exotic && cur->class_id != JS_CLASS_ARRAY))
            return 1;
        JSShapeProperty *cprs = find_own_property(&pr, cur, (JSAtom)atom);
        if (cprs) {
            if (unlikely((cprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
                         JS_IsUninitialized(pr->u.value))) {
#ifdef QJS_PROPERTY_IC
                if (mode == 0 && (cprs->flags & JS_PROP_TMASK) == JS_PROP_GETSET)
                    tjit_ic_poison_homo_hint((JSPropertyICSite *)ptr_arg);
#endif
                return 1;
            }
            uint32_t pslot = (uint32_t)(pr - cur->prop);
#ifdef QJS_PROPERTY_IC
            if (mode == 0)
                tjit_ic_poison_homo_hint((JSPropertyICSite *)ptr_arg);
#endif
            if ((sh->is_hashed & 1u) && (!p->is_exotic || p->class_id == JS_CLASS_ARRAY ||
                                         tjit_is_typed_array_cid(p->class_id)))
                tjit_mega_cache_fill(ctx, sh, atom, cur, pslot);
            *out_val = JS_DupValue(ctx, pr->u.value);
            return 0;
        }
        cur = cur->shape ? cur->shape->proto : NULL;
        hops++;
    }
    if (cur == NULL) {
#ifdef QJS_PROPERTY_IC
        if (mode == 0)
            tjit_ic_poison_homo_hint((JSPropertyICSite *)ptr_arg);
#endif
        if ((sh->is_hashed & 1u) && (!p->is_exotic || p->class_id == JS_CLASS_ARRAY ||
                                     tjit_is_typed_array_cid(p->class_id)))
            tjit_mega_cache_fill(ctx, sh, atom, NULL, 0);
        *out_val = JS_UNDEFINED;
        return 0;
    }
    return 1;
}

static inline int tjit_try_fast_get_prim_proto_prop(JSContext *ctx, JSValueConst recv, JSAtom atom,
                                                    JSValue *out_val)
{
    int tag = JS_VALUE_GET_TAG(recv);
    int cid = -1;
    if (tag == JS_TAG_STRING || tag == JS_TAG_STRING_ROPE) {
        if (atom == JS_ATOM_length) {
            uint32_t slen = (tag == JS_TAG_STRING) ? (uint32_t)JS_VALUE_GET_STRING(recv)->len
                                                   : JS_VALUE_GET_STRING_ROPE(recv)->len;
            *out_val = js_int32((int32_t)slen);
            return 1;
        }
        if (__JS_AtomIsTaggedInt(atom))
            return 0;
        cid = JS_CLASS_STRING;
    } else if (tag == JS_TAG_INT || JS_TAG_IS_FLOAT64(tag)) {
        cid = JS_CLASS_NUMBER;
    } else if (tag == JS_TAG_BOOL) {
        cid = JS_CLASS_BOOLEAN;
    } else if (tag == JS_TAG_SYMBOL) {
        cid = JS_CLASS_SYMBOL;
    } else if (tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT) {
        cid = JS_CLASS_BIG_INT;
    } else {
        return 0;
    }
    if (unlikely(!ctx->class_proto || JS_VALUE_GET_TAG(ctx->class_proto[cid]) != JS_TAG_OBJECT))
        return 0;
    JSObject *cur = JS_VALUE_GET_OBJ(ctx->class_proto[cid]);
    for (int hop = 0; hop < 4 && cur; hop++) {
        if (unlikely(cur->is_exotic)) {
            if (cur->class_id != JS_CLASS_STRING ||
                JS_VALUE_GET_TAG(cur->u.object_data) != JS_TAG_STRING ||
                JS_VALUE_GET_STRING(cur->u.object_data)->len != 0)
                return 0;
        }
        JSProperty *pr = NULL;
        JSShapeProperty *prs = find_own_property(&pr, cur, atom);
        if (prs) {
            if (likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                *out_val = JS_DupValue(ctx, pr->u.value);
                return 1;
            }
            return 0;
        }
        cur = cur->shape ? cur->shape->proto : NULL;
    }
    if (cur == NULL) {
        *out_val = JS_UNDEFINED;
        return 1;
    }
    return 0;
}

static __maybe_unused int tjit_slow_get_field(TJitState *st, uint32_t atom, int is_field2)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_OBJECT) {
        JSValue pval;
        if (likely(tjit_try_fast_get_prim_proto_prop(ctx, sp[-1], (JSAtom)atom, &pval))) {
            if (is_field2) {
                *sp++ = pval;
                st->sp = sp;
            } else {
                JS_FreeValue(ctx, sp[-1]);
                sp[-1] = pval;
            }
            return 0;
        }
    }
    int is_bric = (is_field2 & 2) != 0;
    uint32_t pc_adv = is_bric ? 6u : 5u;
    is_field2 &= 1;
    if (JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT) {
        JSObject *rx_fast = JS_VALUE_GET_OBJ(sp[-1]);
        JSValue ta_fast_val;
        if (tjit_try_fast_ta_prop_get(ctx, rx_fast, atom, &ta_fast_val)) {
            if (is_field2) {
                *sp++ = ta_fast_val;
                st->sp = sp;
            } else {
                JS_FreeValue(ctx, sp[-1]);
                sp[-1] = ta_fast_val;
            }
            return 0;
        }
        if (tjit_is_typed_array_cid(rx_fast->class_id) && !__JS_AtomIsTaggedInt((JSAtom)atom) &&
            JS_AtomIsNumericIndex(ctx, (JSAtom)atom) == 0) {
            JSObject *cur = rx_fast;
            for (int hops = 0; cur && hops < 5; hops++) {
                if (hops > 0 && cur->is_exotic)
                    break;
                JSProperty *pr_t = NULL;
                JSShapeProperty *prs_t = find_own_property(&pr_t, cur, (JSAtom)atom);
                if (prs_t) {
                    if (likely((prs_t->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                        if (hops > 0)
                            tjit_mega_cache_fill(ctx, rx_fast->shape, atom, cur,
                                                 (uint32_t)(pr_t - cur->prop));
                        JSValue tv = JS_DupValue(ctx, pr_t->u.value);
                        if (is_field2) {
                            *sp++ = tv;
                            st->sp = sp;
                        } else {
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-1] = tv;
                        }
                        return 0;
                    }
                    break;
                }
                cur = cur->shape ? cur->shape->proto : NULL;
                if (!cur) {
                    tjit_mega_cache_fill(ctx, rx_fast->shape, atom, NULL, 0);
                    if (is_field2) {
                        *sp++ = JS_UNDEFINED;
                        st->sp = sp;
                    } else {
                        JS_FreeValue(ctx, sp[-1]);
                        sp[-1] = JS_UNDEFINED;
                    }
                    return 0;
                }
            }
        }
    }
    if (is_bric) {
        tjit_ensure_leaf_sf_pc(st, pc_adv);
        JSValue bval = JS_GetProperty(ctx, sp[-1], (JSAtom)atom);
        if (unlikely(JS_IsException(bval)))
            return 1;
        if (is_field2) {
            *sp++ = bval;
            st->sp = sp;
        } else {
            JS_FreeValue(ctx, sp[-1]);
            sp[-1] = bval;
        }
        return 0;
    }
#ifdef QJS_PROPERTY_IC
    if (JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT) {
        JSObject *receiver = JS_VALUE_GET_OBJ(sp[-1]);
        if (likely(!receiver->is_exotic ||
                   (receiver->class_id == JS_CLASS_ARRAY && !__JS_AtomIsTaggedInt((JSAtom)atom)))) {
            JSPropertyICSite *gsite =
                js_property_ic_is_ptr(st->b->property_ic) ? js_ic_site(ctx, st->b, st->pc) : NULL;
            if (!tjit_ic_is_site_ptr(gsite))
                gsite = NULL;
            JSObject *getter = NULL;
            int have_getter = 0;
            if ((st->b->property_ic == JS_IC_DISABLED || (gsite && gsite->megamorphic)) &&
                (receiver->shape->is_hashed & 1u) && !__JS_AtomIsTaggedInt((JSAtom)atom)) {
                JSPropertyICMegaEntry *me =
                    js_ic_mega_lookup(ctx->rt, receiver->shape, (JSAtom)atom);
                if (me) {
                    uint32_t mk = me->slot_kind & 0xffu;
                    uint32_t ms = me->slot_kind >> 8;
                    if (mk == JS_IC_OWN || mk == JS_IC_REPLACE) {
                        JSValue mval = js_dup(receiver->prop[ms].u.value);
                        if (is_field2) {
                            *sp++ = mval;
                            st->sp = sp;
                        } else {
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-1] = mval;
                        }
                        return 0;
                    }
                    if (mk == JS_IC_PROTO) {
                        JSValue mval = js_dup(me->holder->prop[ms].u.value);
                        if (is_field2) {
                            *sp++ = mval;
                            st->sp = sp;
                        } else {
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-1] = mval;
                        }
                        return 0;
                    }
                    if (mk == JS_IC_UNSET) {
                        if (is_field2) {
                            *sp++ = JS_UNDEFINED;
                            st->sp = sp;
                        } else {
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-1] = JS_UNDEFINED;
                        }
                        return 0;
                    }
                    if (mk == JS_IC_GETTER) {
                        JSObject *gh = me->holder ? me->holder : receiver;
                        getter = gh->prop[ms].u.getset.getter;
                        have_getter = 1;
                    }
                } else {
                    JSObject *mp = receiver;
                    for (unsigned mdepth = 0;
                         mp && (!mp->is_exotic || mp->class_id == JS_CLASS_ARRAY) && mdepth <= 16u;
                         mdepth++, mp = mp->shape ? mp->shape->proto : NULL) {
                        JSProperty *mpr = NULL;
                        JSShapeProperty *mprs = find_own_property(&mpr, mp, (JSAtom)atom);
                        if (mprs) {
                            if ((mprs->flags & JS_PROP_TMASK) == JS_PROP_GETSET &&
                                (mp == receiver || ctx->rt->property_ic_epoch)) {
                                uint32_t gslot = (uint32_t)(mpr - mp->prop);
                                JSObject *gholder = (mp == receiver) ? NULL : mp;
                                for (JSObject *cur_p = receiver->shape->proto;
                                     mp != receiver && cur_p; cur_p = cur_p->shape->proto) {
                                    cur_p->is_prototype = true;
                                    if (cur_p == mp)
                                        break;
                                }
                                js_ic_mega_install(ctx->rt, receiver->shape, (JSAtom)atom, gslot,
                                                   JS_IC_GETTER, gholder);
                                getter = mpr->u.getset.getter;
                                have_getter = 1;
                            }
                            break;
                        }
                    }
                }
            } else if (gsite) {
                JSPropertyICWay *gway = js_ic_match(ctx->rt, gsite, receiver->shape);
                if (gway && gway->kind == JS_IC_GETTER) {
                    JSObject *gh = gway->holder ? gway->holder : receiver;
                    getter = gh->prop[gway->slot].u.getset.getter;
                    have_getter = 1;
                }
            }
            if (have_getter) {
                if (unlikely(!getter)) {
                    if (is_field2) {
                        *sp++ = JS_UNDEFINED;
                        st->sp = sp;
                    } else {
                        JS_FreeValue(ctx, sp[-1]);
                        sp[-1] = JS_UNDEFINED;
                    }
                    return 0;
                }
                JSValue gval;
                if (getter->class_id == JS_CLASS_BYTECODE_FUNCTION) {
                    tjit_ensure_leaf_sf_pc(st, pc_adv);
                    JS_REF_COUNT(getter)++;
                    int drc = tjit_direct_call_js(ctx, JS_MKPTR(JS_TAG_OBJECT, getter), sp[-1], 0,
                                                  sp, &gval);
                    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, getter));
                    if (drc >= 0) {
                        if (unlikely(drc != 0))
                            return 1;
                        if (is_field2) {
                            *sp++ = gval;
                            st->sp = sp;
                        } else {
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-1] = gval;
                        }
                        return 0;
                    }
                }
            }
        }
    }
    tjit_ensure_leaf_sf_pc(st, pc_adv);
    JSValue val = js_property_ic_get(ctx, st->b, st->pc, sp[-1], (JSAtom)atom);
#else
    tjit_ensure_leaf_sf_pc(st, pc_adv);
    JSValue val = JS_GetProperty(ctx, sp[-1], (JSAtom)atom);
#endif
    if (unlikely(JS_IsException(val)))
        return 1;
    if (is_field2) {
        *sp++ = val;
        st->sp = sp;
    } else {
        JS_FreeValue(ctx, sp[-1]);
        sp[-1] = val;
    }
    return 0;
}

static __maybe_unused int tjit_slow_put_field(TJitState *st, uint32_t atom)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (unlikely((JSAtom)atom == JS_ATOM_length && JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT &&
                 JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_INT)) {
        JSObject *p = JS_VALUE_GET_OBJ(sp[-2]);
        int32_t nlen = JS_VALUE_GET_INT(sp[-1]);
        if (likely(p->class_id == JS_CLASS_ARRAY && nlen >= 0 && p->shape &&
                   p->shape->prop_count >= 1 &&
                   get_shape_prop(p->shape)[0].atom == JS_ATOM_length &&
                   (get_shape_prop(p->shape)[0].flags &
                    (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                       (JS_PROP_WRITABLE | JS_PROP_LENGTH))) {
            if (p->fast_array) {
                uint32_t old_len = p->u.array.count;
                if ((uint32_t)nlen < old_len) {
                    uint32_t i = old_len;
                    while (i > (uint32_t)nlen) {
                        i--;
                        JSValue ev = p->u.array.u.values[i];
                        p->u.array.u.values[i] = JS_UNDEFINED;
                        p->u.array.count = i;
                        if (unlikely(JS_VALUE_HAS_REF_COUNT(ev))) {
                            tjit_ensure_leaf_sf_pc(st, 5);
                            JS_FreeValue(ctx, ev);
                        }
                    }
                    p->prop[0].u.value = sp[-1];
                } else {
                    p->prop[0].u.value = sp[-1];
                }
                tjit_dec_or_free_val(ctx, sp[-2]);
                st->sp = sp - 2;
                return 0;
            } else if (p->shape->prop_count - p->shape->deleted_prop_count == 1) {
                /* Sparse array with no own elements remaining (only non-configurable length). */
                p->prop[0].u.value = sp[-1];
                tjit_dec_or_free_val(ctx, sp[-2]);
                st->sp = sp - 2;
                return 0;
            }
        }
    }
#ifdef QJS_PROPERTY_IC
    if (likely(JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT)) {
        JSPropertyIC *ic = st->b->property_ic;
        JSPropertyICSite *msite = NULL;
        int is_mega = (ic == JS_IC_DISABLED);
        if (!is_mega && js_property_ic_is_ptr(ic)) {
            uint32_t mpos = (uint32_t)(st->pc - st->b->byte_code_buf) >> 2;
            msite = (mpos < ic->map_count) ? ic->map[mpos] : NULL;
            if (tjit_ic_is_site_ptr(msite) && msite->megamorphic)
                is_mega = 1;
        }
        if (is_mega) {
            JSObject *p = JS_VALUE_GET_OBJ(sp[-2]);
            JSShape *sh = p->shape;
            JSRuntime *rt = ctx->rt;
            TJitRuntime *jrt = rt->tjit_rt;
            if (likely(!p->is_exotic && !p->is_prototype && sh->is_hashed &&
                       !__JS_AtomIsTaggedInt((JSAtom)atom))) {
                if (likely(p->extensible && !sh->deleted_prop_count && jrt &&
                           jrt->mega_trans_cache && rt->property_ic_epoch)) {
                    TJitMegaTransEntry *tc = (TJitMegaTransEntry *)jrt->mega_trans_cache;
                    uint32_t tidx = (uint32_t)((((uintptr_t)sh >> 5) ^ (atom * 0x9e3779b1u)) &
                                               (TJIT_MEGA_TRANS_SIZE - 1u));
                    TJitMegaTransEntry *te = &tc[tidx];
                    if (likely(te->old_shape == (void *)sh && te->atom == atom &&
                               te->epoch == rt->property_ic_epoch)) {
                        JSShape *new_sh = (JSShape *)te->new_shape;
                        if (new_sh->prop_size != sh->prop_size) {
                            size_t need = (size_t)new_sh->prop_size * sizeof(p->prop[0]);
                            if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                                JSProperty *props = tjit_realloc_obj_prop(ctx, p, need);
                                if (unlikely(!props))
                                    goto slow_put_ic;
                                p->prop = props;
                            }
                        }
                        tjit_ic_poison_homo_hint(msite);
                        p->shape = js_dup_shape(new_sh);
                        p->prop[te->slot].u.value = sp[-1];
                        js_free_shape(rt, sh);
                        JS_FreeValue(ctx, sp[-2]);
                        st->sp = sp - 2;
                        return 0;
                    }
                }
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, p, (JSAtom)atom);
                if (prs) {
                    if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                               JS_PROP_WRITABLE)) {
                        tjit_ic_update_homo_own_slot(msite, (uint32_t)(pr - p->prop), 0);
                        set_value(ctx, &pr->u.value, sp[-1]);
                        JS_FreeValue(ctx, sp[-2]);
                        st->sp = sp - 2;
                        return 0;
                    }
                    tjit_ic_poison_homo_hint(msite);
                } else if (likely(p->extensible && !sh->deleted_prop_count &&
                                  js_ic_can_transition(ctx, p, (JSAtom)atom))) {
                    tjit_ic_poison_homo_hint(msite);
                    JSShape *new_sh = find_hashed_shape_prop(rt, sh, (JSAtom)atom, JS_PROP_C_W_E);
                    if (likely(new_sh && new_sh->prop_count == sh->prop_count + 1)) {
                        if (new_sh->prop_size != sh->prop_size) {
                            size_t need = (size_t)new_sh->prop_size * sizeof(p->prop[0]);
                            if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                                JSProperty *props = tjit_realloc_obj_prop(ctx, p, need);
                                if (unlikely(!props))
                                    goto slow_put_ic;
                                p->prop = props;
                            }
                        }
                        tjit_record_mega_trans(rt, jrt, sh, new_sh, atom);
                        p->shape = js_dup_shape(new_sh);
                        p->prop[sh->prop_count].u.value = sp[-1];
                        js_free_shape(rt, sh);
                        JS_FreeValue(ctx, sp[-2]);
                        st->sp = sp - 2;
                        return 0;
                    }
                    tjit_ensure_leaf_sf_pc(st, 5);
                    JSShape *old_sh = js_dup_shape(sh);
                    JSProperty *npr = add_property(ctx, p, (JSAtom)atom, JS_PROP_C_W_E);
                    if (unlikely(!npr)) {
                        js_free_shape(rt, old_sh);
                        JS_FreeValue(ctx, sp[-1]);
                        JS_FreeValue(ctx, sp[-2]);
                        st->sp = sp - 2;
                        return 1;
                    }
                    tjit_record_mega_trans(rt, jrt, old_sh, p->shape, atom);
                    js_free_shape(rt, old_sh);
                    npr->u.value = sp[-1];
                    JS_FreeValue(ctx, sp[-2]);
                    st->sp = sp - 2;
                    return 0;
                }
            }
            /* P2a: Megamorphic own & prototype JS_PROP_GETSET setter dispatch via tjit_direct_call_js */
            if ((!p->is_exotic ||
                 (p->class_id == JS_CLASS_ARRAY && !__JS_AtomIsTaggedInt((JSAtom)atom) &&
                  (JSAtom)atom != JS_ATOM_length &&
                  JS_AtomIsNumericIndex(ctx, (JSAtom)atom) == 0)) &&
                (sh->is_hashed & 1u) && !__JS_AtomIsTaggedInt((JSAtom)atom)) {
                JSObject *setter = NULL;
                JSPropertyICMegaEntry *me = js_ic_mega_lookup(rt, sh, (JSAtom)atom);
                if (me) {
                    uint32_t mk = me->slot_kind & 0xffu;
                    uint32_t ms = me->slot_kind >> 8;
                    if (mk == JS_IC_GETTER || mk == JS_IC_SETTER) {
                        JSObject *sh_h = me->holder ? me->holder : p;
                        if (likely(sh_h->shape && ms < (uint32_t)sh_h->shape->prop_count &&
                                   get_shape_prop(sh_h->shape)[ms].atom == (JSAtom)atom &&
                                   (get_shape_prop(sh_h->shape)[ms].flags & JS_PROP_TMASK) ==
                                       JS_PROP_GETSET))
                            setter = sh_h->prop[ms].u.getset.setter;
                    }
                } else {
                    JSObject *mp = p;
                    for (unsigned mdepth = 0;
                         mp && (!mp->is_exotic || mp->class_id == JS_CLASS_ARRAY) && mdepth <= 16u;
                         mdepth++, mp = mp->shape ? mp->shape->proto : NULL) {
                        JSProperty *mpr = NULL;
                        JSShapeProperty *mprs = find_own_property(&mpr, mp, (JSAtom)atom);
                        if (mprs) {
                            if ((mprs->flags & JS_PROP_TMASK) == JS_PROP_GETSET &&
                                mpr->u.getset.setter != NULL) {
                                setter = mpr->u.getset.setter;
                                if (mp == p || rt->property_ic_epoch) {
                                    uint32_t sslot = (uint32_t)(mpr - mp->prop);
                                    JSObject *sholder = (mp == p) ? NULL : mp;
                                    for (JSObject *cur_p = sh->proto; mp != p && cur_p;
                                         cur_p = cur_p->shape->proto) {
                                        cur_p->is_prototype = true;
                                        if (cur_p == mp)
                                            break;
                                    }
                                    js_ic_mega_install(rt, sh, (JSAtom)atom, sslot, JS_IC_GETTER,
                                                       sholder);
                                }
                            }
                            break;
                        }
                    }
                }
                if (setter && setter->class_id == JS_CLASS_BYTECODE_FUNCTION) {
                    tjit_ensure_leaf_sf_pc(st, 5);
                    JS_REF_COUNT(setter)++;
                    JSValue sret = JS_UNDEFINED;
                    int drc = tjit_direct_call_js(ctx, JS_MKPTR(JS_TAG_OBJECT, setter), sp[-2], 1,
                                                  &sp[-1], &sret);
                    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, setter));
                    if (drc >= 0) {
                        if (drc == 0)
                            tjit_dec_or_free_val(ctx, sret);
                        JS_FreeValue(ctx, sp[-1]);
                        JS_FreeValue(ctx, sp[-2]);
                        st->sp = sp - 2;
                        return (drc != 0) ? 1 : 0;
                    }
                }
            }
        } else if (tjit_ic_is_site_ptr(msite)) {
            /* P2b: Monomorphic/Polymorphic JS_IC_SETTER direct TJIT call (skipping JS_CallFree) */
            JSObject *p = JS_VALUE_GET_OBJ(sp[-2]);
            JSRuntime *rt = ctx->rt;
            if (!p->is_exotic) {
                JSPropertyICWay *sway = js_ic_match(rt, msite, p->shape);
                JSObject *setter = NULL;
                if (sway && sway->kind == JS_IC_SETTER) {
                    JSObject *sh_h = sway->holder ? sway->holder : p;
                    setter = sh_h->prop[sway->slot].u.getset.setter;
                }
                if (setter && setter->class_id == JS_CLASS_BYTECODE_FUNCTION) {
                    tjit_ensure_leaf_sf_pc(st, 5);
                    JS_REF_COUNT(setter)++;
                    JSValue sret = JS_UNDEFINED;
                    int drc = tjit_direct_call_js(ctx, JS_MKPTR(JS_TAG_OBJECT, setter), sp[-2], 1,
                                                  &sp[-1], &sret);
                    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, setter));
                    if (drc >= 0) {
                        if (drc == 0)
                            tjit_dec_or_free_val(ctx, sret);
                        JS_FreeValue(ctx, sp[-1]);
                        JS_FreeValue(ctx, sp[-2]);
                        st->sp = sp - 2;
                        return (drc != 0) ? 1 : 0;
                    }
                }
            }
        }
    }
slow_put_ic:
#endif
    tjit_ensure_leaf_sf_pc(st, 5);
#ifdef QJS_PROPERTY_IC
    int ret = js_property_ic_put(ctx, st->b, st->pc, sp[-2], (JSAtom)atom, sp[-1]);
#else
    int ret = JS_SetPropertyInternal(ctx, sp[-2], (JSAtom)atom, sp[-1], sp[-2],
                                     st->b->is_strict_mode ? JS_PROP_THROW : 0);
#endif
    JS_FreeValue(ctx, sp[-2]);
    st->sp = sp - 2;
    return (ret < 0) ? 1 : 0;
}

static __maybe_unused uint8_t *tjit_ensure_ta_get_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ta_get_stub)
        return (uint8_t *)jrt->ta_get_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_u32 = tb_new_label(c), u32_f64 = tb_new_label(c);
    int32_t try_u8c = tb_new_label(c), load_u8 = tb_new_label(c);
    int32_t try_i8 = tb_new_label(c), try_u16 = tb_new_label(c);
    int32_t try_i16 = tb_new_label(c), try_f32 = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_B, miss_lbl);
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_A, miss_lbl);

    /* Guard !ta->track_rab so resizable ArrayBuffer OOB falls back cleanly */
    x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_RDI, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.array.u.ptr));

    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
    x_jcc(c, X_CC_NE, try_u32);
    tb_bind(c, load_u8);
    x_add64_rr(c, X_RSI, X_RCX);
    x_movzx8_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_u32);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_NE, try_u8c);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RSI, X_RAX);
    x_mov32_rm(c, X_RAX, X_RSI, 0); /* zero-extends uint32 into RAX! */
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_S, u32_f64);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);
    tb_bind(c, u32_f64);
    x_cvtsi2sd64(c, 1, X_RAX);
    x_movq_rx(c, X_RAX, 1);
    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
    x_ret(c);

    tb_bind(c, try_u8c);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_E, load_u8);

    tb_bind(c, try_i8);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
    x_jcc(c, X_CC_NE, try_u16);
    x_add64_rr(c, X_RSI, X_RCX);
    x_movsx8_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_u16);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
    x_jcc(c, X_CC_NE, try_i16);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 1);
    x_add64_rr(c, X_RSI, X_RAX);
    x_movzx16_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_i16);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
    x_jcc(c, X_CC_NE, try_f32);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 1);
    x_add64_rr(c, X_RSI, X_RAX);
    x_movsx16_rm(c, X_RAX, X_RSI, 0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_ret(c);

    tb_bind(c, try_f32);
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rr(c, X_RAX, X_RCX);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RSI, X_RAX);
    x_cvtss2sd_rm(c, 1, X_RSI, 0);
    x_movq_rx(c, X_RAX, 1);
    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, -1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ta_get_stub");
    tb_free(&buf);
    jrt->ta_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Shared Pure-ASM TypedArray Indexed Store Stub (UINT8, UINT8C, INT8, INT16, UINT16, UINT32):
 * Inputs: R8 = JSObject *p (rc > 1), R9D = p->class_id, ECX = uint32_t idx (< count), [R13-16]:[R13-8] = val
 * Outputs: EAX = 0 on commit (obj rc decremented & R13 -= 48); EAX = 1 on miss */
static __maybe_unused uint8_t *tjit_ensure_ta_put_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ta_put_stub)
        return (uint8_t *)jrt->ta_put_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_u8c = tb_new_label(c), u8c_pos = tb_new_label(c), u8c_ok = tb_new_label(c);
    int32_t val_f64 = tb_new_label(c), val_ready = tb_new_label(c);
    int32_t try_16 = tb_new_label(c), store_16 = tb_new_label(c);
    int32_t try_u32 = tb_new_label(c), commit_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);

    int32_t try_f32_put = tb_new_label(c), f32_int = tb_new_label(c), f32_store = tb_new_label(c);
    x_arch_entry(c);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_B, miss_lbl);
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_A, miss_lbl);

    /* Guard !ta->track_rab && !ta->buffer->u.array_buffer->immutable */
    x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_RDI, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSTypedArray, buffer));
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSObject, u.array_buffer));
    x_test8_mi(c, X_RDI, (int32_t)offsetof(JSArrayBuffer, immutable), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.array.u.ptr));

    /* Float32Array fast path (gl-matrix mat4/vec3/quat): supports FLOAT64 (incl. NaN/+-Inf) and INT32 */
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
    x_jcc(c, X_CC_NE, try_f32_put);
    x_mov32_rm(c, X_RDX, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_NE, f32_int);
    x_movsd_rm(c, 1, X_R13, -16);
    x_cvtsd2ss(c, 1, 1);
    x_jmp(c, f32_store);
    tb_bind(c, f32_int);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_cvtsi2ss(c, 1, X_RAX);
    tb_bind(c, f32_store);
    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RSI, X_RCX);
    x_movss_mr(c, X_RSI, 0, 1);
    x_jmp(c, commit_lbl);

    tb_bind(c, try_f32_put);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_A, miss_lbl);

    /* Special clamp semantics for JS_CLASS_UINT8C_ARRAY (INT32 fast path) */
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
    x_jcc(c, X_CC_NE, try_u8c);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NS, u8c_pos);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_jmp(c, u8c_ok);
    tb_bind(c, u8c_pos);
    x_cmp32_ri(c, X_RAX, 255);
    x_jcc(c, X_CC_BE, u8c_ok);
    x_mov_ri32(c, X_RAX, 255);
    tb_bind(c, u8c_ok);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov8_mr(c, X_RSI, 0, X_RAX);
    x_jmp(c, commit_lbl);

    /* Non-clamped integer TypedArrays (INT8, UINT8, INT16, UINT16, UINT32): accept INT32 or in-range FLOAT64 */
    tb_bind(c, try_u8c);
    x_mov32_rm(c, X_RDX, X_R13, -8);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, val_f64);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_jmp(c, val_ready);

    tb_bind(c, val_f64);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RAX, X_R13, -16);
    x_movq_xr(c, 1, X_RAX);
    x_cvttsd2si64(c, X_RAX, 1);
    x_mov_rr(c, X_RDI, X_RAX);
    x_neg64(c, X_RDI);
    x_jcc(c, X_CC_O, miss_lbl); /* NaN / Inf / |d| >= 2^63 */

    int32_t store_8 = tb_new_label(c);
    tb_bind(c, val_ready);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
    x_jcc(c, X_CC_E, store_8);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
    x_jcc(c, X_CC_NE, try_16);
    tb_bind(c, store_8);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov8_mr(c, X_RSI, 0, X_RAX);
    x_jmp(c, commit_lbl);

    tb_bind(c, try_16);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
    x_jcc(c, X_CC_E, store_16);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
    x_jcc(c, X_CC_NE, try_u32);
    tb_bind(c, store_16);
    x_shl64_ri(c, X_RCX, 1);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov16_mr(c, X_RSI, 0, X_RAX);
    x_jmp(c, commit_lbl);

    tb_bind(c, try_u32);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RSI, X_RCX);
    x_mov32_mr(c, X_RSI, 0, X_RAX);

    tb_bind(c, commit_lbl);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 48);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ta_put_stub");
    tb_free(&buf);
    jrt->ta_put_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Shared Pure-ASM Property Transition Stub (handles JS_IC_TRANSITION + pre-sized JS_IC_TRANSITION_RESIZE):
 * Inputs: R8 = JSObject *p (rc > 1), R10 = old JSShape*, R11 = JSPropertyICWay*, R12 = JSContext*, R13 = sp
 * Output: EAX = 0 (hit: shape transitioned, prop written, p->rc--, R13 -= 32), EAX = 1 (miss -> slow) */
/* Zero-stack, zero-this-RC transition stub for `this.<dst> = (<slot> | <imm>)`!
 * Inputs: R8 = this_obj, R10 = old JSShape*, R11 = &site_pf->primary (JSPropertyICWay*),
 *         R12 = JSContext*, (RSI, EDI) = un-dupped rhs (ptr64, tag32)!
 * Output: EAX = 0 (hit: transitioned + dupped rhs + stored!), EAX = 1 (miss -> pf_miss) */
static __maybe_unused uint8_t *tjit_ensure_put_this_trans_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->put_this_trans_stub)
        return jrt->put_this_trans_stub;
    uint8_t *mtp_stub = tjit_ensure_mega_this_put_stub(jrt);
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c), trans_ready = tb_new_label(c), cap_ok = tb_new_label(c),
            not_weak = tb_new_label(c);
    int32_t way_matched = tb_new_label(c), sec_loop = tb_new_label(c), do_replace = tb_new_label(c),
            rep_old_ok = tb_new_label(c);
    int32_t go_mega_this = tb_new_label(c);
    x_arch_entry(c);
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_NE, mtp_stub ? go_mega_this : miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_E, way_matched);
    x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov_rm(c, X_R11, X_R11, offsetof(JSPropertyICSite, secondary));
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, miss_lbl);
    tb_bind(c, sec_loop);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, shape), X_R10);
    x_jcc(c, X_CC_E, way_matched);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, sec_loop);
    x_jmp(c, miss_lbl);

    tb_bind(c, way_matched);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, kind));
    x_cmp32_ri(c, X_RCX, JS_IC_REPLACE);
    x_jcc(c, X_CC_E, do_replace);
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, trans_ready);
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION_RESIZE);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_jmp(c, trans_ready);

    tb_bind(c, do_replace);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, rep_old_ok);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, rep_old_ok);
    x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
    x_store_jsval(c, X_R9, 0, X_RSI, X_RDI);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (mtp_stub) {
        tb_bind(c, go_mega_this);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mtp_stub);
        x_jmp_reg(c, X_RAX);
    }

    tb_bind(c, trans_ready);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t ex_off = _bf->obj_ext_off, eo_off = _bf->obj_exotic_off, pr_off = _bf->obj_proto_off;
        uint8_t ex_m = _bf->obj_ext_mask, eo_m = _bf->obj_exotic_mask, pr_m = _bf->obj_proto_mask;
        x_test8_mi(c, X_R8, (int32_t)ex_off, ex_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)eo_off, eo_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)pr_off, pr_m);
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, transition));
    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICWay, kind), JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, cap_ok);
    x_mov_rm(c, X_RAX, X_R8, offsetof(JSObject, prop));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    {
        int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
        int32_t inl_prop_off =
            (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
        int32_t chk_bsi = tb_new_label(c), chk_cap64 = tb_new_label(c);
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t c64_off = _bf->obj_tcap64_off, tf32_off = _bf->obj_tflags32_off,
               tf64_off = _bf->obj_tflags64_off;
        uint8_t c64_m = _bf->obj_tcap64_mask, tf32_m = _bf->obj_tflags32_mask,
                tf64_m = _bf->obj_tflags64_mask;
        x_test8_mi(c, X_R8, (int32_t)tf32_off, tf32_m);
        x_jcc(c, X_CC_E, chk_bsi);
        x_test8_mi(c, X_R8, (int32_t)tf64_off, tf64_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_lea(c, X_RCX, X_R8, inl_prop_off);
        x_cmp64_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_NE, chk_bsi);
        x_mov32_rm(c, X_RCX, X_RAX, -4);
        x_cmp32_rm(c, X_RCX, X_R9, offsetof(JSShape, prop_size));
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_bsi);
        x_movzx8_rm(c, X_RCX, X_RAX, bsi_off);
        x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
        x_jcc(c, X_CC_AE, chk_cap64);
        x_shl64_ri(c, X_RCX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
        x_add64_rr(c, X_RAX, X_RCX);
        x_movzx16_rm(c, X_RCX, X_RAX, 0);
        x_sub32_ri(c, X_RCX, (int32_t)sizeof(JSMallocBlockHeader));
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_shl64_ri(c, X_RDX, 4);
        x_cmp64_rr(c, X_RCX, X_RDX);
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_cap64);
        x_test8_mi(c, X_R8, (int32_t)c64_off, c64_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_cmp32_ri(c, X_RDX, 32);
        x_jcc(c, X_CC_A, miss_lbl);
    }
    tb_bind(c, cap_ok);
    x_test8_mi(c, X_R9, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_E, not_weak);
    x_and8_mi(c, X_R9, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSShape, proto));
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, not_weak);
    x_add32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_R9);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
    x_store_jsval(c, X_R9, 0, X_RSI, X_RDI);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);
    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);
    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "put_this_trans_stub");
    tb_free(&buf);
    jrt->put_this_trans_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_put_trans_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->put_trans_stub)
        return jrt->put_trans_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t check_resize = tb_new_label(c);
    int32_t trans_ready = tb_new_label(c);
    int32_t cap_ok = tb_new_label(c);
    int32_t not_weak = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, kind));
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, trans_ready);
    tb_bind(c, check_resize);
    x_cmp32_ri(c, X_RCX, JS_IC_TRANSITION_RESIZE);
    x_jcc(c, X_CC_NE, miss_lbl);

    tb_bind(c, trans_ready);
    /* Verify rt->property_ic_epoch */
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Verify extensible && !is_exotic && !is_prototype */
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t ex_off = _bf->obj_ext_off, eo_off = _bf->obj_exotic_off, pr_off = _bf->obj_proto_off;
        uint8_t ex_m = _bf->obj_ext_mask, eo_m = _bf->obj_exotic_mask, pr_m = _bf->obj_proto_mask;
        x_test8_mi(c, X_R8, (int32_t)ex_off, ex_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)eo_off, eo_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)pr_off, pr_m);
        x_jcc(c, X_CC_NE, miss_lbl);
    }

    /* Verify old shape rc > 1 and load new shape R9 = way->transition */
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, transition));

    /* If JS_IC_TRANSITION_RESIZE, check p->prop arena block capacity >= R9->prop_size * 16 */
    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICWay, kind), JS_IC_TRANSITION);
    x_jcc(c, X_CC_E, cap_ok);
    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, prop));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, miss_lbl);
    {
        int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
        int32_t inl_prop_off =
            (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
        int32_t chk_bsi = tb_new_label(c), chk_cap64 = tb_new_label(c);
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        size_t c64_off = _bf->obj_tcap64_off, tf32_off = _bf->obj_tflags32_off,
               tf64_off = _bf->obj_tflags64_off;
        uint8_t c64_m = _bf->obj_tcap64_mask, tf32_m = _bf->obj_tflags32_mask,
                tf64_m = _bf->obj_tflags64_mask;
        x_test8_mi(c, X_R8, (int32_t)tf32_off, tf32_m);
        x_jcc(c, X_CC_E, chk_bsi);
        x_test8_mi(c, X_R8, (int32_t)tf64_off, tf64_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_lea(c, X_RAX, X_R8, inl_prop_off);
        x_cmp64_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_NE, chk_bsi);
        x_mov32_rm(c, X_RCX, X_RSI, -4);
        x_cmp32_rm(c, X_RCX, X_R9, offsetof(JSShape, prop_size));
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_bsi);
        x_movzx8_rm(c, X_RCX, X_RSI, bsi_off);
        x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
        x_jcc(c, X_CC_AE, chk_cap64);
        x_shl64_ri(c, X_RCX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
        x_add64_rr(c, X_RAX, X_RCX);
        x_movzx16_rm(c, X_RCX, X_RAX, 0);
        x_sub32_ri(c, X_RCX, (int32_t)sizeof(JSMallocBlockHeader));
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_shl64_ri(c, X_RDX, 4);
        x_cmp64_rr(c, X_RCX, X_RDX);
        x_jcc(c, X_CC_AE, cap_ok);
        x_jmp(c, miss_lbl);
        tb_bind(c, chk_cap64);
        x_test8_mi(c, X_R8, (int32_t)c64_off, c64_m);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov32_rm(c, X_RDX, X_R9, offsetof(JSShape, prop_size));
        x_cmp32_ri(c, X_RDX, 32);
        x_jcc(c, X_CC_A, miss_lbl);
    }

    tb_bind(c, cap_ok);
    x_test8_mi(c, X_R9, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_E, not_weak);
    x_and8_mi(c, X_R9, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSShape, proto));
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, not_weak);

    x_add32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_R9);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 32);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "put_trans_stub");
    tb_free(&buf);
    jrt->put_trans_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Zero-GC-Intrusion Direct-Mapped Megamorphic Property Cache (1024 x 16B = 16 KiB) + Shared Pure-ASM Stubs:
 * Never holds GC refcounts on JSShape; every hit verifies live receiver->shape's prop_count, prop_hash_mask,
 * prs[slot].atom, and prs[slot].flags in 4 ALU/load ops (100% ABA-proof across shape free/realloc!). */
static __maybe_unused TJitMegaEntry *tjit_ensure_mega_cache(TJitRuntime *jrt)
{
    if (!jrt->mega_cache)
        jrt->mega_cache = calloc(TJIT_MEGA_CACHE_SIZE, sizeof(TJitMegaEntry));
    return (TJitMegaEntry *)jrt->mega_cache;
}

static inline void **tjit_ensure_latin1_chars(TJitRuntime *jrt)
{
    if (!jrt->latin1_chars)
        jrt->latin1_chars = calloc(256, sizeof(void *));
    return (void **)jrt->latin1_chars;
}

static inline JSValue tjit_new_char_fast(JSContext *ctx, uint32_t ch)
{
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (likely(ch < 256u && jrt)) {
        void **lc = tjit_ensure_latin1_chars(jrt);
        if (likely(lc)) {
            if (likely(lc[ch] != NULL))
                return JS_DupValue(ctx, JS_MKPTR(JS_TAG_STRING, lc[ch]));
            JSValue s = js_new_string_char(ctx, (uint16_t)ch);
            if (unlikely(JS_IsException(s)))
                return s;
            lc[ch] = JS_VALUE_GET_PTR(JS_DupValue(ctx, s));
            return s;
        }
    }
    return js_new_string_char(ctx, (uint16_t)ch);
}

static __maybe_unused int tjit_shape_has_int_like_atom(JSRuntime *rt, JSShape *sh)
{
    JSShapeProperty *prs = get_shape_prop(sh);
    uint32_t cnt = sh->prop_count;
    for (uint32_t i = 0; i < cnt; i++) {
        JSAtom a = prs[i].atom;
        if (a == JS_ATOM_NULL)
            continue;
        if (__JS_AtomIsTaggedInt(a))
            return 1;
        if ((int)a < rt->atom_size) {
            JSAtomStruct *as = rt->atom_array[a];
            if (!atom_is_free(as) && as->atom_type == JS_ATOM_TYPE_STRING && as->len > 0) {
                uint32_t c0 = string_get(as, 0);
                if (c0 == '-' || (c0 >= '0' && c0 <= '9'))
                    return 1;
            }
        }
    }
    return 0;
}

static inline int tjit_str_oob_proto_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    uint64_t ep = rt->property_ic_epoch;
    if (unlikely(!ep || !jrt || !ctx->class_proto))
        return 0;
    JSValue spv = ctx->class_proto[JS_CLASS_STRING];
    JSValue opv = ctx->class_proto[JS_CLASS_OBJECT];
    if (unlikely(JS_VALUE_GET_TAG(spv) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(opv) != JS_TAG_OBJECT))
        return 0;
    JSObject *sp = JS_VALUE_GET_OBJ(spv);
    JSObject *op = JS_VALUE_GET_OBJ(opv);
    if (unlikely(sp->class_id != JS_CLASS_STRING || op->is_exotic ||
                 JS_VALUE_GET_TAG(sp->u.object_data) != JS_TAG_STRING ||
                 JS_VALUE_GET_STRING(sp->u.object_data)->len != 0 || sp->shape->proto != op ||
                 op->shape->proto != NULL))
        return 0;
    if (likely(jrt->str_oob_epoch == ep && jrt->str_oob_sproto_shape == sp->shape &&
               jrt->str_oob_oproto_shape == op->shape &&
               jrt->str_oob_sproto_cnt == sp->shape->prop_count &&
               jrt->str_oob_oproto_cnt == op->shape->prop_count))
        return 1;
    if (tjit_shape_has_int_like_atom(rt, sp->shape) || tjit_shape_has_int_like_atom(rt, op->shape))
        return 0;
    jrt->str_oob_epoch = ep;
    jrt->str_oob_sproto_shape = sp->shape;
    jrt->str_oob_oproto_shape = op->shape;
    jrt->str_oob_sproto_cnt = sp->shape->prop_count;
    jrt->str_oob_oproto_cnt = op->shape->prop_count;
    return 1;
}

static inline int tjit_arr_oob_proto_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    uint64_t ep = rt->property_ic_epoch;
    if (unlikely(!ep || !jrt || !ctx->class_proto || !ctx->array_shape))
        return 0;
    JSValue apv = ctx->class_proto[JS_CLASS_ARRAY];
    JSValue opv = ctx->class_proto[JS_CLASS_OBJECT];
    if (unlikely(JS_VALUE_GET_TAG(apv) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(opv) != JS_TAG_OBJECT))
        return 0;
    JSObject *ap = JS_VALUE_GET_OBJ(apv);
    JSObject *op = JS_VALUE_GET_OBJ(opv);
    if (unlikely(ap->class_id != JS_CLASS_ARRAY || !ap->fast_array || ap->u.array.count != 0 ||
                 op->is_exotic || ctx->array_shape->proto != ap || ap->shape->proto != op ||
                 op->shape->proto != NULL))
        return 0;
    if (likely(jrt->arr_oob_epoch == ep && jrt->arr_oob_aproto_shape == ap->shape &&
               jrt->arr_oob_oproto_shape == op->shape &&
               jrt->arr_oob_aproto_cnt == (uint32_t)ap->shape->prop_count &&
               jrt->arr_oob_oproto_cnt == (uint32_t)op->shape->prop_count))
        return 1;
    if (tjit_shape_has_int_like_atom(rt, ap->shape) || tjit_shape_has_int_like_atom(rt, op->shape))
        return 0;
    jrt->arr_oob_epoch = ep;
    jrt->arr_oob_aproto_shape = ap->shape;
    jrt->arr_oob_oproto_shape = op->shape;
    jrt->arr_oob_aproto_cnt = (uint32_t)ap->shape->prop_count;
    jrt->arr_oob_oproto_cnt = (uint32_t)op->shape->prop_count;
    return 1;
}

/* Shared Pure-ASM String Indexed Access Stub (NORMAL/SLICE/INDIRECT, 8-bit/16-bit -> cached 1-char JSString):
 * Inputs: R8 = JSString *str (live), ECX = int32_t idx
 * Preserves: RBX, R8, R12, R13, R14, R15
 * Outputs: RAX:RDX = dup'd 1-char JSValue (EDX = JS_TAG_STRING) on Latin-1 cache hit, or RAX = 0 on miss */
static __maybe_unused uint8_t *tjit_ensure_str_idx_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->str_idx_stub)
        return jrt->str_idx_stub;
    void **lc = tjit_ensure_latin1_chars(jrt);
    if (!lc)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t sl_lbl = tb_new_label(c), ind_lbl = tb_new_label(c);
    int32_t have_ptr = tb_new_label(c), wide_lbl = tb_new_label(c);
    int32_t lookup_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_RCX, X_RCX);
    x_mov32_rm(c, X_RAX, X_R8, 0);
    x_mov32_rr(c, X_RDI, X_RAX);
    x_and32_ri(c, X_RDI, 0x7fffffff);
    x_cmp32_rr(c, X_RCX, X_RDI);
    x_jcc(c, X_CC_AE, miss_lbl);

    x_mov32_rm(c, X_RDX, X_R8, 4);
    x_shr32_ri(c, X_RDX, 28);
    x_and32_ri(c, X_RDX, 3);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_NORMAL);
    x_jcc(c, X_CC_NE, sl_lbl);
    x_lea(c, X_RDI, X_R8, (int32_t)sizeof(JSString));
    x_jmp(c, have_ptr);

    tb_bind(c, sl_lbl);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_SLICE);
    x_jcc(c, X_CC_NE, ind_lbl);
    x_mov_rm(c, X_RSI, X_R8, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
    x_mov32_rm(c, X_RDX, X_R8, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
    x_lea(c, X_RDI, X_RSI, (int32_t)sizeof(JSString));
    x_add64_rr(c, X_RDI, X_RDX);
    x_jmp(c, have_ptr);

    tb_bind(c, ind_lbl);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_INDIRECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDI, X_R8, (int32_t)sizeof(JSString));

    tb_bind(c, have_ptr);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_S, wide_lbl);
    x_add64_rr(c, X_RDI, X_RCX);
    x_movzx8_rm(c, X_RAX, X_RDI, 0);
    x_jmp(c, lookup_lbl);

    tb_bind(c, wide_lbl);
    x_shl64_ri(c, X_RCX, 1);
    x_add64_rr(c, X_RDI, X_RCX);
    x_movzx16_rm(c, X_RAX, X_RDI, 0);
    x_cmp32_ri(c, X_RAX, 256);
    x_jcc(c, X_CC_AE, miss_lbl);

    tb_bind(c, lookup_lbl);
    x_shl64_ri(c, X_RAX, 3);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)lc);
    x_add64_rr(c, X_RDI, X_RAX);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov_ri32(c, X_RDX, JS_TAG_STRING);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "str_idx_stub");
    tb_free(&buf);
    jrt->str_idx_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Shared Pure-ASM Megamorphic Get Stub:
 * Inputs: R8 = JSObject *p (live), R10 = JSShape *sh (p->shape), ECX = uint32_t atom
 * Preserves: RBX, R8, R12, R13, R14, R15
 * Outputs: RAX:RDX = dup'd JSValue on hit (OWN / PROTO / UNSET->undefined), or EDX = TJIT_MEGA_MISS_TAG on miss */

static __maybe_unused void tjit_mega_cache_fill(JSContext *ctx, JSShape *rec_sh, uint32_t atom,
                                                JSObject *holder, uint32_t slot)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    uint64_t ep = rt->property_ic_mega_epoch;
    if (!jrt || !jrt->mega_cache || !ep || rt->in_free || rt->gc_phase != JS_GC_PHASE_NONE ||
        rt->malloc_state.malloc_limit != 0 || (rec_sh->is_hashed & JS_IC_PROTO_WEAK) ||
        slot > 65533u)
        return;
    if (!(rec_sh->is_hashed & 1u)) {
        if (!holder && rec_sh->prop_count == 0 && rec_sh->proto != NULL &&
            JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) &&
            rec_sh->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) &&
            !rec_sh->proto->is_exotic && rec_sh->proto->shape != NULL &&
            rec_sh->proto->shape->proto == NULL) {
            rec_sh->proto->is_prototype = true;
        }
        return;
    }
    /* Mark every prototype along rec_sh->proto .. holder/NULL as is_prototype: zero refcount!
     * Only mark rec_sh with JS_IC_MEGA_CACHED and commit the cache entry once the traversal
     * cleanly reaches holder (NULL for negative caches, up to 16 hops; up to 5 hops for proto hits). */
    const int max_hops = (holder == NULL) ? 16 : 5;
    JSObject *cur = rec_sh->proto;
    int reached = (cur == holder);
    if (reached && cur != NULL)
        cur->is_prototype = true;
    for (int hops = 0; cur && !reached && hops < max_hops; hops++) {
        cur->is_prototype = true;
        cur = cur->shape->proto;
        if (cur == holder) {
            if (cur != NULL)
                cur->is_prototype = true;
            reached = 1;
        }
    }
    if (!reached)
        return;
    rec_sh->is_hashed |= JS_IC_MEGA_CACHED;
    TJitMegaEntry *mc = (TJitMegaEntry *)jrt->mega_cache;
    uint32_t idx0 =
        (uint32_t)((((uintptr_t)rec_sh >> 5) ^ (atom * 0x9e3779b1u)) & (TJIT_MEGA_CACHE_SIZE - 4u));
    TJitMegaEntry *e = NULL;
    for (uint32_t w = 0; w < 4u; w++) {
        TJitMegaEntry *ew = &mc[idx0 + w];
        if (ew->shape == rec_sh && ew->atom == atom) {
            e = ew;
            break;
        }
    }
    if (!e) {
        for (uint32_t w = 0; w < 4u; w++) {
            TJitMegaEntry *ew = &mc[idx0 + w];
            if (!ew->shape) {
                e = ew;
                break;
            }
        }
    }
    if (!e) {
        for (uint32_t w = 0; w < 4u; w++) {
            TJitMegaEntry *ew = &mc[idx0 + w];
            if (ew->prs_off4 < TJIT_MEGA_KIND_PROTO) {
                e = ew;
                break;
            }
        }
    }
    if (!e) {
        uint32_t vic = (uint32_t)((((uintptr_t)rec_sh >> 12) ^ (uintptr_t)rec_sh ^ atom) & 3u);
        e = &mc[idx0 + vic];
    }
    e->shape = rec_sh;
    e->epoch = ep;
    e->holder = holder;
    e->atom = atom;
    e->slot = holder ? (uint16_t)slot : 0xFFFFu;
    e->prs_off4 = holder ? TJIT_MEGA_KIND_PROTO : TJIT_MEGA_KIND_UNSET;
}

static __maybe_unused uint8_t *tjit_ensure_mega_get_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->mega_get_stub)
        return jrt->mega_get_stub;
    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);
    if (!mcache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t probe_own = tb_new_label(c);
    int32_t chk_proto_unset = tb_new_label(c);
    int32_t hit_unset_cached = tb_new_label(c);
    int32_t own_loop = tb_new_label(c);
    int32_t own_next = tb_new_label(c);
    int32_t skip_fill = tb_new_label(c);
    int32_t try_proto = tb_new_label(c);
    int32_t proto_loop = tb_new_label(c);
    int32_t proto_chain = tb_new_label(c);
    int32_t proto_cnext = tb_new_label(c);
    int32_t proto_next = tb_new_label(c);
    int32_t ret_undef = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }
    const int32_t ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    x_arch_entry(c);
    x_mov32_rr(c, X_R9, X_RCX); /* R9 = zero-extended atom */

    /* 1. R1: Cache-first 4-way set-associative 128B lookup: idx0 = ((sh >> 5) ^ (atom * 0x9e3779b1u)) & (SIZE - 4) */
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_RDX, X_R9);
    x_xor32_rr(c, X_RAX, X_RDX);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
    x_shl64_ri(c, X_RAX, 5); /* * 32B */
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, X_RDI, X_RAX); /* RDI = &mcache[idx0] */
    {
        int32_t mg_try_w1 = tb_new_label(c), mg_try_w2 = tb_new_label(c);
        int32_t mg_try_w3 = tb_new_label(c), mg_hit_w = tb_new_label(c);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mg_try_w1);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_E, mg_hit_w);
        tb_bind(c, mg_try_w1);
        x_add64_ri(c, X_RDI, 32);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mg_try_w2);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_E, mg_hit_w);
        tb_bind(c, mg_try_w2);
        x_add64_ri(c, X_RDI, 32);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mg_try_w3);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_E, mg_hit_w);
        tb_bind(c, mg_try_w3);
        x_add64_ri(c, X_RDI, 32);
        x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, probe_own);
        x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaEntry, atom));
        x_jcc(c, X_CC_NE, probe_own);
        tb_bind(c, mg_hit_w);
    }

    x_mov32_rm(c, X_R11, X_RDI, offsetof(TJitMegaEntry, slot)); /* R11D = (prs_off4 << 16) | slot */
    x_mov32_rr(c, X_RCX, X_R11);
    x_shr32_ri(c, X_RCX, 16);
    x_cmp32_ri(c, X_RCX, (int32_t)TJIT_MEGA_KIND_PROTO);
    x_jcc(c, X_CC_AE, chk_proto_unset);

    /* 1a. Cached OWN entry: zero-GC ABA verification against live R10 */
    x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaEntry, slot));
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
    x_cmp32_rr(c, X_RSI, X_RAX);
    x_jcc(c, X_CC_AE, probe_own);
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
    x_add64_rr(c, X_RAX, X_RSI);
    x_add64_rr(c, X_RAX, X_RSI);
    x_add64_ri(c, X_RAX, ht_off4_plus1);
    x_cmp64_rr(c, X_RCX, X_RAX);
    x_jcc(c, X_CC_NE, probe_own);

    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RCX, X_R10);
    x_mov32_rm(c, X_RAX, X_RCX, 4);
    x_cmp32_rr(c, X_RAX, X_R9);
    x_jcc(c, X_CC_NE, probe_own);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_shr32_ri(c, X_RAX, 26);
    x_and32_ri(c, X_RAX, JS_PROP_TMASK);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov32_rr(c, X_RDI, X_RSI);
    x_shl64_ri(c, X_RSI, 4);
    x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RSI);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    /* 1b. Cached PROTO / UNSET entry (JS_IC_MEGA_CACHED + property_ic_mega_epoch -> zero-refcount ABA-proof) */
    tb_bind(c, chk_proto_unset);
    {
        int32_t pu_r8_ok = tb_new_label(c), pu_chk_ta = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, pu_r8_ok);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, probe_own);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, pu_r8_ok);
        x_sub32_ri(c, X_RAX, JS_CLASS_UINT8C_ARRAY);
        x_cmp32_ri(c, X_RAX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_A, probe_own);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RSI, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, probe_own);
        x_mov_rm(c, X_RSI, X_RSI, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RSI, X_RSI, X_R9, 3, 0);
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, probe_own);
        x_mov32_rm(c, X_RAX, X_RSI, 0);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_LE, probe_own); /* wide_char (bit 31) or len == 0 -> check symbol/slow */
        x_movzx8_rm(c, X_RAX, X_RSI, (int32_t)sizeof(JSString));
        x_cmp32_ri(c, X_RAX, '_');
        x_jcc(c, X_CC_E, pu_r8_ok);
        x_sub32_ri(c, X_RAX, 'a');
        x_cmp32_ri(c, X_RAX, 25);
        x_jcc(c, X_CC_A, pu_chk_ta);
        x_jmp(c, pu_r8_ok);
        tb_bind(c, pu_chk_ta);
        x_jmp(c, probe_own);
        tb_bind(c, pu_r8_ok);
    }
    if (jrt->prop_ic_epoch_ptr) {
        x_mov_ri64(c, X_RAX,
                   (uint64_t)(uintptr_t)((uint8_t *)jrt->prop_ic_epoch_ptr +
                                         (offsetof(JSRuntime, property_ic_mega_epoch) -
                                          offsetof(JSRuntime, property_ic_epoch))));
        x_mov_rm(c, X_RAX, X_RAX, 0);
    } else {
        x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_RSI, offsetof(JSRuntime, property_ic_mega_epoch));
    }
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, probe_own);
    x_cmp64_mr(c, X_RDI, offsetof(TJitMegaEntry, epoch), X_RAX);
    x_jcc(c, X_CC_NE, probe_own);
    x_cmp32_ri(c, X_RCX, (int32_t)TJIT_MEGA_KIND_UNSET);
    x_jcc(c, X_CC_E, hit_unset_cached);
    /* Cached PROTO hit! Load holder->prop[slot] */
    x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaEntry, slot));
    x_shl64_ri(c, X_RSI, 4);
    x_mov_rm(c, X_RCX, X_RDI, offsetof(TJitMegaEntry, holder));
    x_mov_rm(c, X_RCX, X_RCX, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RSI);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, hit_unset_cached);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    /* 2. Cache miss: probe receiver->shape (R10) hash table directly in ASM */
    int32_t own_mask_zero = tb_new_label(c);
    tb_bind(c, probe_own);
    x_mov32_rm(c, X_R11, X_R10, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, own_mask_zero);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);

    x_mov_rr(c, X_RDI, X_R11);
    x_shl64_ri(c, X_RDI, 2);
    x_lea(c, X_RSI, X_R10, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_RDI, X_RSI);

    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_RDI);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, try_proto);

    tb_bind(c, own_loop);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_RSI, X_RAX);
    x_shl64_ri(c, X_RSI, 3);
    x_add64_rr(c, X_RSI, X_RDI);
    x_mov32_rm(c, X_RDX, X_RSI, 4);
    x_cmp32_rr(c, X_RDX, X_R9);
    x_jcc(c, X_CC_NE, own_next);

    x_mov32_rm(c, X_RDX, X_RSI, 0);
    x_shr32_ri(c, X_RDX, 26);
    x_and32_ri(c, X_RDX, JS_PROP_TMASK);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Populate OWN mcache entry if slot < 65534 and prs_off4 < 0xFFFE (and don't clobber a pinned entry without freeing) */
    x_cmp32_ri(c, X_RAX, 65533);
    x_jcc(c, X_CC_A, skip_fill);
    x_mov_rr(c, X_RDX, X_RSI);
    x_sub64_rr(c, X_RDX, X_R10);
    x_shr64_ri(c, X_RDX, 2);
    x_cmp64_ri(c, X_RDX, (int32_t)(TJIT_MEGA_KIND_PROTO - 1u));
    x_jcc(c, X_CC_A, skip_fill);
    x_mov_rr(c, X_RCX, X_R10);
    x_shr64_ri(c, X_RCX, 5);
    x_mov_ri32(c, X_R11, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_R11, X_R9);
    x_xor32_rr(c, X_RCX, X_R11);
    x_and32_ri(c, X_RCX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 4u));
    x_shl64_ri(c, X_RCX, 5);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, X_RCX, X_RDI);
    {
        /* R1: Scan 4-way set for empty way, else pseudo-random unpinned way! */
        int32_t w_sel_done = tb_new_label(c), find_vic = tb_new_label(c);
        int32_t chk_e1 = tb_new_label(c), chk_e2 = tb_new_label(c), chk_e3 = tb_new_label(c);
        x_cmp64_mi32(c, X_RCX, offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_E, w_sel_done);
        x_cmp64_mi32(c, X_RCX, 32 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, chk_e2);
        x_add64_ri(c, X_RCX, 32);
        x_jmp(c, w_sel_done);
        tb_bind(c, chk_e2);
        x_cmp64_mi32(c, X_RCX, 64 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, chk_e3);
        x_add64_ri(c, X_RCX, 64);
        x_jmp(c, w_sel_done);
        tb_bind(c, chk_e3);
        x_cmp64_mi32(c, X_RCX, 96 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, find_vic);
        x_add64_ri(c, X_RCX, 96);
        x_jmp(c, w_sel_done);
        tb_bind(c, find_vic);
        x_mov_rr(c, X_RDI, X_R10);
        x_shr64_ri(c, X_RDI, 12);
        x_xor32_rr(c, X_RDI, X_R9);
        x_and32_ri(c, X_RDI, 3);
        x_shl64_ri(c, X_RDI, 5);
        x_add64_rr(c, X_RCX, X_RDI);
        x_movzx16_rm(c, X_R11, X_RCX, offsetof(TJitMegaEntry, prs_off4));
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, chk_e1);
        x_jmp(c, w_sel_done);
        tb_bind(c, chk_e1);
        x_jmp(c, skip_fill);
        tb_bind(c, w_sel_done);
    }
    x_mov_mr(c, X_RCX, offsetof(TJitMegaEntry, shape), X_R10);
    x_mov_mi32(c, X_RCX, offsetof(TJitMegaEntry, holder), 0);
    x_mov_mi32(c, X_RCX, offsetof(TJitMegaEntry, holder) + 4, 0);
    x_mov32_mr(c, X_RCX, offsetof(TJitMegaEntry, atom), X_R9);
    x_mov16_mr(c, X_RCX, offsetof(TJitMegaEntry, slot), X_RAX);
    x_mov16_mr(c, X_RCX, offsetof(TJitMegaEntry, prs_off4), X_RDX);
    x_mov32_rm(c, X_R11, X_RCX, offsetof(TJitMegaEntry, slot));
    {
        int32_t have_r11_own = tb_new_label(c);
        x_jmp(c, have_r11_own);
        tb_bind(c, skip_fill);
        x_xor32_rr(c, X_R11, X_R11);
        tb_bind(c, have_r11_own);
    }
    x_mov32_rr(c, X_RDI, X_RAX);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RAX);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, own_next);
    x_mov32_rm(c, X_RAX, X_RSI, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, own_loop);
    x_jmp(c, try_proto);

    tb_bind(c, own_mask_zero);
    x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
    x_mov32_rm(c, X_RAX, X_R10, (int32_t)offsetof(JSShape, hash_table));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, own_loop);

    /* 3. Not own on receiver: handle TypedArray builtin getters + walk up to 4 prototypes! */
    tb_bind(c, try_proto);
    {
        int32_t r8_ok = tb_new_label(c), ta_walk_chk = tb_new_label(c);
        int32_t ta_try_bl = tb_new_label(c), ta_try_bo = tb_new_label(c),
                ta_try_buf = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, r8_ok);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, r8_ok);
        x_mov32_rr(c, X_RCX, X_RAX);
        x_sub32_ri(c, X_RCX, JS_CLASS_UINT8C_ARRAY);
        x_cmp32_ri(c, X_RCX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_A, miss_lbl);
        /* TypedArray fast builtin getters (.length / .byteLength / .byteOffset / .buffer) when ta_proto_epoch matches! */
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt);
        x_cmp64_mr(c, X_RDI, offsetof(TJitRuntime, ta_proto_ctx), X_R12);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        if (jrt->prop_ic_epoch_ptr) {
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
            x_mov_rm(c, X_RSI, X_RSI, 0);
        } else {
            x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RSI, X_RSI, offsetof(JSRuntime, property_ic_epoch));
        }
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, ta_walk_chk);
        x_cmp64_mr(c, X_RDI, offsetof(TJitRuntime, ta_proto_epoch), X_RSI);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, class_proto));
        x_mov32_rr(c, X_RCX, X_RAX);
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm_idx(c, X_RSI, X_RSI, X_RCX, 0, 0);
        x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RSI);
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.typed_array));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test8_mi(c, X_RSI, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_RDI, X_RSI, offsetof(JSTypedArray, buffer));
        x_mov_rm(c, X_RDI, X_RDI, offsetof(JSObject, u.array_buffer));
        x_test8_mi(c, X_RDI, (int32_t)offsetof(JSArrayBuffer, detached), 0xff);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_cmp32_mi(c, X_RDI, offsetof(JSArrayBuffer, max_byte_length), 0);
        x_jcc(c, X_CC_GE, miss_lbl);
        x_cmp32_ri(c, X_R9, JS_ATOM_length);
        x_jcc(c, X_CC_NE, ta_try_bl);
        x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);
        tb_bind(c, ta_try_bl);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)&jrt->ta_atom_byteLength);
        x_cmp32_rm(c, X_R9, X_RDI, 0);
        x_jcc(c, X_CC_NE, ta_try_bo);
        x_mov32_rm(c, X_RAX, X_RSI, offsetof(JSTypedArray, length));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);
        tb_bind(c, ta_try_bo);
        x_cmp32_rm(c, X_R9, X_RDI,
                   (int32_t)(offsetof(TJitRuntime, ta_atom_byteOffset) -
                             offsetof(TJitRuntime, ta_atom_byteLength)));
        x_jcc(c, X_CC_NE, ta_try_buf);
        x_mov32_rm(c, X_RAX, X_RSI, offsetof(JSTypedArray, offset));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);
        tb_bind(c, ta_try_buf);
        x_cmp32_rm(c, X_R9, X_RDI,
                   (int32_t)(offsetof(TJitRuntime, ta_atom_buffer) -
                             offsetof(TJitRuntime, ta_atom_byteLength)));
        x_jcc(c, X_CC_NE, ta_walk_chk);
        x_mov_rm(c, X_RAX, X_RSI, offsetof(JSTypedArray, buffer));
        x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_ri32(c, X_RDX, JS_TAG_OBJECT);
        x_mov_ri32(c, X_R11, -1);
        x_ret(c);

        /* Non-numeric identifier atom ('a'..'z' or '_') on TypedArray walks prototype chain & fills mcache! */
        tb_bind(c, ta_walk_chk);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RSI, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, miss_lbl);
        x_mov_rm(c, X_RSI, X_RSI, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RSI, X_RSI, X_R9, 3, 0);
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 0);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_movzx8_rm(c, X_RAX, X_RSI, (int32_t)sizeof(JSString));
        x_cmp32_ri(c, X_RAX, '_');
        x_jcc(c, X_CC_E, r8_ok);
        x_sub32_ri(c, X_RAX, 'a');
        x_cmp32_ri(c, X_RAX, 25);
        x_jcc(c, X_CC_A, miss_lbl);
        tb_bind(c, r8_ok);
    }
    x_mov_ri32(c, X_RSI, 4);
    x_mov_rm(c, X_R10, X_R10, offsetof(JSShape, proto));

    tb_bind(c, proto_loop);
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, ret_undef);
    {
        int32_t r10_ok = tb_new_label(c);
        x_test8_mi(c, X_R10, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, r10_ok);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        tb_bind(c, r10_ok);
    }
    int32_t proto_mask_zero = tb_new_label(c);
    x_mov_rm(c, X_RDI, X_R10, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R11, X_RDI, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, proto_mask_zero);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);

    x_shl64_ri(c, X_R11, 2);
    x_lea(c, X_RCX, X_RDI, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_R11, X_RCX);

    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_R11);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, proto_next);

    tb_bind(c, proto_chain);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_RCX, X_RAX);
    x_shl64_ri(c, X_RCX, 3);
    x_add64_rr(c, X_RCX, X_R11);
    x_mov32_rm(c, X_RDX, X_RCX, 4);
    x_cmp32_rr(c, X_RDX, X_R9);
    x_jcc(c, X_CC_NE, proto_cnext);

    /* Found on prototype R10 at slot EAX! Verify normal data property */
    x_mov32_rm(c, X_RDX, X_RCX, 0);
    x_shr32_ri(c, X_RDX, 26);
    x_and32_ri(c, X_RDX, JS_PROP_TMASK);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);
    /* Cache PROTO hit: RSP % 16 == 8 on entry -> 4 pushes + 8B sub (40B) make RSP % 16 == 0 and preserve R9! */
    x_push(c, X_R8);
    x_push(c, X_R9);
    x_push(c, X_R10);
    x_push(c, X_RAX);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rr(c, X_RDI, X_R12);                           /* arg1: ctx */
    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, shape)); /* arg2: rec_sh */
    x_mov32_rr(c, X_RDX, X_R9);                          /* arg3: atom */
    x_mov_rr(c, X_RCX, X_R10);                           /* arg4: holder */
    x_mov32_rr(c, X_R8, X_RAX);                          /* arg5: slot */
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_mega_cache_fill);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_pop(c, X_RAX);
    x_pop(c, X_R10);
    x_pop(c, X_R9);
    x_pop(c, X_R8);
    x_mov_ri32(c, X_R11, (int32_t)0xFFFE0000u);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rm(c, X_RCX, X_R10, offsetof(JSObject, prop));
    x_add64_rr(c, X_RCX, X_RAX);
    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, proto_cnext);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, proto_chain);
    x_jmp(c, proto_next);

    tb_bind(c, proto_mask_zero);
    x_lea(c, X_R11, X_RDI, (int32_t)offsetof(JSShape, hash_table) + 4);
    x_mov32_rm(c, X_RAX, X_RDI, (int32_t)offsetof(JSShape, hash_table));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, proto_chain);

    tb_bind(c, proto_next);
    x_sub32_ri(c, X_RSI, 1);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm(c, X_R10, X_RDI, offsetof(JSShape, proto));
    x_jmp(c, proto_loop);

    /* Cache UNSET (undefined) hit: RSP % 16 == 8 -> 2 pushes + 8B sub (24B) aligns RSP % 16 == 0 and preserves R9! */
    tb_bind(c, ret_undef);
    x_push(c, X_R8);
    x_push(c, X_R9);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rr(c, X_RDI, X_R12);                           /* arg1: ctx */
    x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, shape)); /* arg2: rec_sh */
    x_mov32_rr(c, X_RDX, X_R9);                          /* arg3: atom */
    x_xor32_rr(c, X_RCX, X_RCX);                         /* arg4: holder = NULL */
    x_xor32_rr(c, X_R8, X_R8);                           /* arg5: slot = 0 */
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_mega_cache_fill);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_pop(c, X_R9);
    x_pop(c, X_R8);
    x_mov_ri32(c, X_R11, (int32_t)0xFFFF0000u);
    x_mov_ri32(c, X_RAX, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "mega_get_stub");
    tb_free(&buf);
    jrt->mega_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Shared Pure-ASM Megamorphic Put (In-Place Replace) Stub:
 * Inputs: R8 = JSObject *p (rc > 1), R10 = JSShape *sh, ECX = uint32_t atom, R13 = sp
 * Outputs: EAX = 0 (replaced in place, p->rc--, R13 -= 32), EAX = 1 (miss -> slow) */
static __maybe_unused uint8_t *tjit_build_mega_put_stub_common(TJitRuntime *jrt, int is_this_put)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    uint8_t *cached = is_this_put ? jrt->mega_this_put_stub : jrt->mega_put_stub;
    if (cached)
        return cached;
    TJitMegaEntry *mcache = tjit_ensure_mega_cache(jrt);
    TJitMegaTransEntry *tcache = tjit_ensure_mega_trans_cache(jrt);
    if (!mcache || !tcache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t probe_own = tb_new_label(c), own_loop = tb_new_label(c), own_next = tb_new_label(c);
    int32_t do_store = tb_new_label(c), old_ok = tb_new_label(c);
    int32_t try_trans_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);
    int32_t pop_do_store = is_this_put ? tb_new_label(c) : do_store;
    int32_t pop_miss_lbl = is_this_put ? tb_new_label(c) : miss_lbl;
    const int ptr_reg = is_this_put ? X_R11 : X_RDI;
    const int slot_reg = is_this_put ? X_RDX : X_RSI;

    size_t eo_off = 0, pr_off = 0, ex_off = 0, tf_off = 0;
    uint8_t eo_m = 0, pr_m = 0, ex_m = 0, tf_m = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        eo_off = _bf->obj_exotic_off;
        eo_m = _bf->obj_exotic_mask;
        pr_off = _bf->obj_proto_off;
        pr_m = _bf->obj_proto_mask;
        ex_off = _bf->obj_ext_off;
        ex_m = _bf->obj_ext_mask;
        tf_off = _bf->obj_tflags32_off;
        tf_m = _bf->obj_tflags32_mask;
    }
    const int32_t ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

    x_arch_entry(c);
    x_test8_mi(c, X_R8, (int32_t)eo_off, eo_m);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_test8_mi(c, X_R8, (int32_t)pr_off, pr_m);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rr(c, X_R9, X_RCX);

    /* 1. 4-Slot L1d Shape-Header Fast Scan */
    {
        int32_t mp_mcache = tb_new_label(c), mp_fs[4];
        const int32_t wr_mask =
            (int32_t)((uint32_t)(JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH) << 26);
        const int32_t wr_expect = (int32_t)((uint32_t)JS_PROP_WRITABLE << 26);
        for (int k = 0; k < 4; k++)
            mp_fs[k] = tb_new_label(c);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, mp_mcache);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, ptr_reg, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, ptr_reg, X_RDX);
        for (int k = 0; k < 4; k++) {
            if (k > 0) {
                x_cmp32_ri(c, X_RAX, k);
                x_jcc(c, X_CC_BE, mp_mcache);
            }
            x_mov32_rm(c, X_RDX, ptr_reg, k * 8 + 4);
            x_cmp32_rr(c, X_RDX, X_R9);
            x_jcc(c, X_CC_E, mp_fs[k]);
        }
        x_jmp(c, mp_mcache);
        for (int k = 0; k < 4; k++) {
            tb_bind(c, mp_fs[k]);
            x_mov32_rm(c, X_RAX, ptr_reg, k * 8);
            x_and32_ri(c, X_RAX, wr_mask);
            x_cmp32_ri(c, X_RAX, wr_expect);
            x_jcc(c, X_CC_NE, miss_lbl);
            if (k == 0)
                x_xor32_rr(c, slot_reg, slot_reg);
            else
                x_mov_ri32(c, slot_reg, k);
            x_jmp(c, do_store);
        }
        tb_bind(c, mp_mcache);
    }

    /* 2. 2-way 64B megamorphic cache lookup */
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_RDX, X_R9);
    x_xor32_rr(c, X_RAX, X_RDX);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 2u));
    x_shl64_ri(c, X_RAX, 5);
    x_mov_ri64(c, ptr_reg, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, ptr_reg, X_RAX);
    {
        int32_t mp_w1 = tb_new_label(c), mp_wh = tb_new_label(c);
        x_cmp64_mr(c, ptr_reg, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, mp_w1);
        x_mov32_rm(c, X_RAX, ptr_reg, offsetof(TJitMegaEntry, atom));
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_E, mp_wh);
        tb_bind(c, mp_w1);
        x_add64_ri(c, ptr_reg, 32);
        x_cmp64_mr(c, ptr_reg, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, probe_own);
        x_mov32_rm(c, X_RAX, ptr_reg, offsetof(TJitMegaEntry, atom));
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_NE, probe_own);
        tb_bind(c, mp_wh);
    }

    x_movzx16_rm(c, X_RCX, ptr_reg, offsetof(TJitMegaEntry, prs_off4));
    x_cmp32_ri(c, X_RCX, (int32_t)TJIT_MEGA_KIND_PROTO);
    x_jcc(c, X_CC_AE, probe_own);
    x_movzx16_rm(c, slot_reg, ptr_reg, offsetof(TJitMegaEntry, slot));
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
    x_cmp32_rr(c, slot_reg, X_RAX);
    x_jcc(c, X_CC_AE, probe_own);
    x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
    x_add64_rr(c, X_RAX, slot_reg);
    x_add64_rr(c, X_RAX, slot_reg);
    x_add64_ri(c, X_RAX, ht_off4_plus1);
    x_cmp64_rr(c, X_RCX, X_RAX);
    x_jcc(c, X_CC_NE, probe_own);

    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RCX, X_R10);
    x_mov32_rm(c, X_RAX, X_RCX, 4);
    x_cmp32_rr(c, X_RAX, X_R9);
    x_jcc(c, X_CC_NE, probe_own);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_shr32_ri(c, X_RAX, 26);
    x_and32_ri(c, X_RAX, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
    x_cmp32_ri(c, X_RAX, JS_PROP_WRITABLE);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_jmp(c, do_store);

    /* 3. Probe receiver->shape hash table */
    tb_bind(c, probe_own);
    if (is_this_put) {
        x_push(c, X_RSI);
        x_push(c, X_RDI);
    }
    x_mov32_rm(c, X_R11, X_R10, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, try_trans_lbl);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);

    x_mov_rr(c, X_RDI, X_R11);
    x_shl64_ri(c, X_RDI, 2);
    x_lea(c, X_RSI, X_R10, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_RDI, X_RSI);

    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_RDI);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, try_trans_lbl);

    tb_bind(c, own_loop);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_RCX, X_RAX);
    x_shl64_ri(c, X_RCX, 3);
    x_add64_rr(c, X_RCX, X_RDI);
    x_mov32_rm(c, X_RDX, X_RCX, 4);
    x_cmp32_rr(c, X_RDX, X_R9);
    x_jcc(c, X_CC_NE, own_next);

    x_mov32_rm(c, X_RDX, X_RCX, 0);
    x_shr32_ri(c, X_RDX, 26);
    x_and32_ri(c, X_RDX, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
    x_cmp32_ri(c, X_RDX, JS_PROP_WRITABLE);
    x_jcc(c, X_CC_NE, pop_miss_lbl);

    x_mov_rr(c, X_RSI, X_RAX);
    x_cmp32_ri(c, X_RSI, 65533);
    x_jcc(c, X_CC_A, pop_do_store);
    x_mov_rr(c, X_RDX, X_RCX);
    x_sub64_rr(c, X_RDX, X_R10);
    x_shr64_ri(c, X_RDX, 2);
    x_cmp64_ri(c, X_RDX, (int32_t)(TJIT_MEGA_KIND_PROTO - 1u));
    x_jcc(c, X_CC_A, pop_do_store);
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_R11, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_R11, X_R9);
    x_xor32_rr(c, X_RAX, X_R11);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_CACHE_SIZE - 2u));
    x_shl64_ri(c, X_RAX, 5);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)mcache);
    x_add64_rr(c, X_RAX, X_RDI);
    {
        int32_t mp_fw1 = tb_new_label(c), mp_fok = tb_new_label(c);
        x_movzx16_rm(c, X_R11, X_RAX, offsetof(TJitMegaEntry, prs_off4));
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, mp_fw1);
        x_cmp64_mr(c, X_RAX, offsetof(TJitMegaEntry, shape), X_R10);
        x_jcc(c, X_CC_E, mp_fok);
        x_cmp64_mi32(c, X_RAX, offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_E, mp_fok);
        x_cmp64_mi32(c, X_RAX, 32 + (int32_t)offsetof(TJitMegaEntry, shape), 0);
        x_jcc(c, X_CC_NE, mp_fok);
        tb_bind(c, mp_fw1);
        x_add64_ri(c, X_RAX, 32);
        x_movzx16_rm(c, X_R11, X_RAX, offsetof(TJitMegaEntry, prs_off4));
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, pop_do_store);
        tb_bind(c, mp_fok);
    }
    x_mov_mr(c, X_RAX, offsetof(TJitMegaEntry, shape), X_R10);
    x_mov_mi32(c, X_RAX, offsetof(TJitMegaEntry, holder), 0);
    x_mov_mi32(c, X_RAX, offsetof(TJitMegaEntry, holder) + 4, 0);
    x_mov32_mr(c, X_RAX, offsetof(TJitMegaEntry, atom), X_R9);
    x_mov16_mr(c, X_RAX, offsetof(TJitMegaEntry, slot), X_RSI);
    x_mov16_mr(c, X_RAX, offsetof(TJitMegaEntry, prs_off4), X_RDX);
    x_jmp(c, pop_do_store);

    tb_bind(c, own_next);
    x_mov32_rm(c, X_RAX, X_RCX, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, own_loop);

    /* 4. Resize-aware megamorphic ADD transition via pinned mega_trans_cache */
    tb_bind(c, try_trans_lbl);
    x_test8_mi(c, X_R8, (int32_t)ex_off, ex_m);
    x_jcc(c, X_CC_E, pop_miss_lbl);
    x_mov_rr(c, X_RAX, X_R10);
    x_shr64_ri(c, X_RAX, 5);
    x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
    x_imul32_rr(c, X_RDX, X_R9);
    x_xor32_rr(c, X_RAX, X_RDX);
    x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_TRANS_SIZE - 1u));
    x_shl64_ri(c, X_RAX, 5);
    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)tcache);
    x_add64_rr(c, X_RDI, X_RAX);
    x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, old_shape), X_R10);
    x_jcc(c, X_CC_NE, pop_miss_lbl);
    x_mov32_rm(c, X_RAX, X_RDI, offsetof(TJitMegaTransEntry, atom));
    x_cmp32_rr(c, X_RAX, X_R9);
    x_jcc(c, X_CC_NE, pop_miss_lbl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, pop_miss_lbl);
    x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, epoch), X_RAX);
    x_jcc(c, X_CC_NE, pop_miss_lbl);
    {
        int32_t mp_cap_ok = tb_new_label(c), mp_chk_bsi = tb_new_label(c),
                mp_chk_cap64 = tb_new_label(c);
        int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
        int32_t inl_prop_off =
            (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
        size_t c64_off = tjit_bf_layout()->obj_tcap64_off,
               tf64_off = tjit_bf_layout()->obj_tflags64_off;
        uint8_t c64_m = tjit_bf_layout()->obj_tcap64_mask,
                tf64_m = tjit_bf_layout()->obj_tflags64_mask;

        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, pop_miss_lbl);
        x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaTransEntry, new_size));
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_size));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_E, mp_cap_ok);

        x_test8_mi(c, X_R8, (int32_t)tf_off, tf_m);
        x_jcc(c, X_CC_E, mp_chk_bsi);
        x_test8_mi(c, X_R8, (int32_t)tf64_off, tf64_m);
        x_jcc(c, X_CC_NE, pop_miss_lbl);
        x_lea(c, X_RAX, X_R8, inl_prop_off);
        x_cmp64_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, mp_chk_bsi);
        x_mov32_rm(c, X_RAX, X_RCX, -4);
        x_cmp32_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_AE, mp_cap_ok);
        x_jmp(c, pop_miss_lbl);

        tb_bind(c, mp_chk_bsi);
        x_movzx8_rm(c, X_RDX, X_RCX, bsi_off);
        x_cmp32_ri(c, X_RDX, JS_ARENA_BLOCK_SIZE_COUNT);
        x_jcc(c, X_CC_AE, mp_chk_cap64);
        x_shl64_ri(c, X_RDX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
        x_add64_rr(c, X_RAX, X_RDX);
        x_movzx16_rm(c, X_RDX, X_RAX, 0);
        x_sub32_ri(c, X_RDX, (int32_t)sizeof(JSMallocBlockHeader));
        x_shl64_ri(c, X_RSI, 4);
        x_cmp64_rr(c, X_RDX, X_RSI);
        x_jcc(c, X_CC_AE, mp_cap_ok);
        x_jmp(c, pop_miss_lbl);

        tb_bind(c, mp_chk_cap64);
        x_test8_mi(c, X_R8, (int32_t)c64_off, c64_m);
        x_jcc(c, X_CC_E, pop_miss_lbl);
        x_cmp32_ri(c, X_RSI, 32);
        x_jcc(c, X_CC_A, pop_miss_lbl);

        tb_bind(c, mp_cap_ok);
    }
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, pop_miss_lbl);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitMegaTransEntry, new_shape));
#ifdef QJS_PROPERTY_IC
    {
        int32_t pw_ok = tb_new_label(c);
        x_test8_mi(c, X_RAX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
        x_jcc(c, X_CC_E, pw_ok);
        x_and8_mi(c, X_RAX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
        x_mov_rm(c, X_RSI, X_RAX, offsetof(JSShape, proto));
        x_add32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        tb_bind(c, pw_ok);
    }
#endif
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
    x_movzx16_rm(c, X_RSI, X_RDI, offsetof(TJitMegaTransEntry, slot));
    x_shl64_ri(c, X_RSI, 4);
    x_add64_rr(c, X_RCX, X_RSI);
    if (is_this_put) {
        x_pop(c, X_RDI);
        x_pop(c, X_RSI);
        x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
        x_store_jsval(c, X_RCX, 0, X_RSI, X_RDI);
    } else {
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_RCX, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 32);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (is_this_put) {
        tb_bind(c, pop_miss_lbl);
        x_pop(c, X_RDI);
        x_pop(c, X_RSI);
        x_jmp(c, miss_lbl);

        tb_bind(c, pop_do_store);
        x_mov32_rr(c, X_RDX, X_RSI);
        x_pop(c, X_RDI);
        x_pop(c, X_RSI);
    }

    tb_bind(c, do_store);
    x_shl64_ri(c, slot_reg, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, slot_reg);
    x_load_jsval(c, X_RAX, X_RCX, X_R9, 0);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, old_ok);
    if (!is_this_put) {
        x_cmp64_rr(c, X_RAX, X_R8);
        x_jcc(c, X_CC_E, miss_lbl);
    }
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, old_ok);
    if (is_this_put) {
        x_dup_if_ref(c, X_RSI, X_RDI, TJIT_RC_OFF);
        x_store_jsval(c, X_R9, 0, X_RSI, X_RDI);
    } else {
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 32);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx =
        tjit_arena_publish_stub(jrt, &buf, is_this_put ? "mega_this_put_stub" : "mega_put_stub");
    tb_free(&buf);
    if (is_this_put)
        jrt->mega_this_put_stub = rx;
    else
        jrt->mega_put_stub = rx;
    return rx;
#else
    (void)jrt;
    (void)is_this_put;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_mega_put_stub(TJitRuntime *jrt)
{
    return tjit_build_mega_put_stub_common(jrt, 0);
}

static __maybe_unused uint8_t *tjit_ensure_mega_this_put_stub(TJitRuntime *jrt)
{
    return tjit_build_mega_put_stub_common(jrt, 1);
}

/* Shared Pure-ASM Interned String-Key Property Lookup Stub (OP_get_array_el / OP_get_array_el2):
 * Resolves JS_ATOM_TYPE_STRING -> JSAtom via rt->atom_hash pointer match and delegates to mega_get_stub,
 * accelerating own properties, 4-hop prototype methods (e.g. skipSpace), and unset properties in 0 C calls!
 * Inputs: R12 = JSContext *ctx, R13 = sp ([R13-32] = obj, [R13-16] = prop)
 * Outputs: EAX = 0 (hit: sp updated, refs adjusted), EAX = 1 (miss -> slow fallback) */

typedef uint64_t __attribute__((__may_alias__)) tjit_u64_alias_t;
static inline void tjit_copy_jsval_gpr(JSValue *dst, const JSValue *src)
{
    const volatile tjit_u64_alias_t *s = (const volatile tjit_u64_alias_t *)(const void *)src;
    uint64_t w0 = s[0], w1 = s[1];
    tjit_u64_alias_t *d = (tjit_u64_alias_t *)(void *)dst;
    d[0] = w0;
    d[1] = w1;
}

static __maybe_unused int tjit_asm_str_key_at0_ex(JSContext *ctx, JSValue *sp_top, int is_el2)
{
    if (JS_VALUE_GET_TAG(sp_top[-2]) != JS_TAG_OBJECT)
        return 1;
    JSObject *obj = JS_VALUE_GET_OBJ(sp_top[-2]);
    int ktag = JS_VALUE_GET_TAG(sp_top[-1]);
    JSValue *dst_slot = is_el2 ? &sp_top[-1] : &sp_top[-2];
    if (ktag == JS_TAG_INT || ktag == JS_TAG_SHORT_BIG_INT) {
        int64_t bi = (ktag == JS_TAG_INT) ? (int64_t)JS_VALUE_GET_INT(sp_top[-1])
                                          : JS_VALUE_GET_SHORT_BIG_INT(sp_top[-1]);
        if ((uint64_t)bi <= JS_ATOM_MAX_INT) {
            uint32_t pidx = (uint32_t)bi;
            if (obj->fast_array &&
                (obj->class_id == JS_CLASS_ARRAY || obj->class_id == JS_CLASS_ARGUMENTS)) {
                if (pidx < (uint32_t)obj->u.array.count) {
                    JSValue eval = JS_DupValue(ctx, obj->u.array.u.values[pidx]);
                    if (!is_el2)
                        tjit_dec_or_free_val(ctx, sp_top[-2]);
                    tjit_copy_jsval_gpr(dst_slot, &eval);
                    return 0;
                }
                if (obj->class_id == JS_CLASS_ARRAY && obj->shape == ctx->array_shape &&
                    tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt)) {
                    JSValue uval = JS_UNDEFINED;
                    if (!is_el2)
                        tjit_dec_or_free_val(ctx, sp_top[-2]);
                    tjit_copy_jsval_gpr(dst_slot, &uval);
                    return 0;
                }
            }
            if (!obj->fast_array &&
                (obj->class_id == JS_CLASS_OBJECT || obj->class_id == JS_CLASS_ARRAY)) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, obj, __JS_AtomFromUInt32(pidx));
                if (prs) {
                    if (likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                        JSValue eval = JS_DupValue(ctx, pr->u.value);
                        if (!is_el2)
                            tjit_dec_or_free_val(ctx, sp_top[-2]);
                        tjit_copy_jsval_gpr(dst_slot, &eval);
                        return 0;
                    }
                } else if (obj->shape->proto == NULL ||
                           (tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt) &&
                            ((obj->class_id == JS_CLASS_OBJECT &&
                              obj->shape->proto ==
                                  JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])) ||
                             (obj->class_id == JS_CLASS_ARRAY &&
                              obj->shape->proto ==
                                  JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]))))) {
                    JSValue uval = JS_UNDEFINED;
                    if (!is_el2)
                        tjit_dec_or_free_val(ctx, sp_top[-2]);
                    tjit_copy_jsval_gpr(dst_slot, &uval);
                    return 0;
                }
            }
        }
        return 1;
    }
    if (ktag != JS_TAG_STRING)
        return 1;
    JSString *str = JS_VALUE_GET_STRING(sp_top[-1]);
    if ((obj->class_id == JS_CLASS_ARRAY || obj->class_id == JS_CLASS_OBJECT ||
         obj->class_id == JS_CLASS_ARGUMENTS) &&
        !str->is_wide_char && str->len >= 1 && str->len <= 9) {
        const uint8_t *sb = str8(str);
        uint32_t c0 = (uint32_t)sb[0] - (uint32_t)'0';
        if (c0 <= 9u && (str->len == 1 || c0 != 0u)) {
            uint32_t pidx = c0, ok_num = 1u;
            for (uint32_t k = 1u; k < (uint32_t)str->len; k++) {
                uint32_t d = (uint32_t)sb[k] - (uint32_t)'0';
                if (d > 9u) {
                    ok_num = 0u;
                    break;
                }
                pidx = pidx * 10u + d;
            }
            if (likely(ok_num && pidx <= JS_ATOM_MAX_INT)) {
                JSValue eval;
                int got = 0;
                if (obj->fast_array) {
                    if (likely(pidx < (uint32_t)obj->u.array.count)) {
                        eval = JS_DupValue(ctx, obj->u.array.u.values[pidx]);
                        got = 1;
                    } else if (obj->shape == ctx->array_shape &&
                               tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt)) {
                        eval = JS_UNDEFINED;
                        got = 1;
                    }
                } else if (!obj->is_exotic) {
                    JSProperty *pr = NULL;
                    JSShapeProperty *prs = find_own_property(&pr, obj, __JS_AtomFromUInt32(pidx));
                    if (prs) {
                        if (likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                   !JS_IsUninitialized(pr->u.value))) {
                            eval = JS_DupValue(ctx, pr->u.value);
                            got = 1;
                        }
                    } else if (obj->shape->proto == NULL ||
                               (tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt) &&
                                ((obj->class_id == JS_CLASS_OBJECT &&
                                  obj->shape->proto ==
                                      JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])) ||
                                 (obj->class_id == JS_CLASS_ARRAY &&
                                  obj->shape->proto ==
                                      JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]))))) {
                        eval = JS_UNDEFINED;
                        got = 1;
                    }
                }
                if (likely(got)) {
                    tjit_dec_or_free_val(ctx, sp_top[-1]);
                    if (!is_el2)
                        tjit_dec_or_free_val(ctx, sp_top[-2]);
                    tjit_copy_jsval_gpr(dst_slot, &eval);
                    return 0;
                }
            }
        }
    }
    JSValue val;
    if (likely(tjit_try_get_obj_str_key(ctx, obj, str, &val))) {
        if (likely(JS_REF_COUNT(str) > 1))
            JS_REF_COUNT(str)--;
        else
            JS_FreeValue(ctx, sp_top[-1]);
        if (!is_el2) {
            if (likely(JS_REF_COUNT(obj) > 1))
                JS_REF_COUNT(obj)--;
            else
                JS_FreeValue(ctx, sp_top[-2]);
        }
        tjit_copy_jsval_gpr(dst_slot, &val);
        return 0;
    }
    return 1;
}

static __maybe_unused int tjit_asm_str_key_at0(JSContext *ctx, JSValue *sp_top)
{
    return tjit_asm_str_key_at0_ex(ctx, sp_top, 0);
}

static __maybe_unused uint8_t *tjit_ensure_str_key_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->str_key_get_stub)
        return jrt->str_key_get_stub;
    uint8_t *mg_stub = tjit_ensure_mega_get_stub(jrt);
    if (!mg_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t atom_loop = tb_new_label(c);
    int32_t atom_found = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    int32_t sym_key_lbl = tb_new_label(c), hash_lookup_lbl = tb_new_label(c);
    int32_t sym_istr_miss_lbl = tb_new_label(c);
    JSString ds_sym, ds_gsym;
    memset(&ds_sym, 0, sizeof(ds_sym));
    ds_sym.atom_type = JS_ATOM_TYPE_SYMBOL;
    memset(&ds_gsym, 0, sizeof(ds_gsym));
    ds_gsym.atom_type = JS_ATOM_TYPE_GLOBAL_SYMBOL;
    uint32_t sym_at_val = 0, gsym_at_val = 0;
    memcpy(&sym_at_val, (const uint8_t *)&ds_sym + 4, 4);
    memcpy(&gsym_at_val, (const uint8_t *)&ds_gsym + 4, 4);
    x_arch_entry(c);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
    x_jcc(c, X_CC_NE, sym_key_lbl);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);

    uint8_t *rec_obj_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (rec_obj_st && !tjit_ptr_in_arena_res(jrt, rec_obj_st))
        rec_obj_st = NULL;
    x_mov_rm(c, X_R8, X_R13, -32);  /* JSObject *obj */
    x_mov_rm(c, X_RSI, X_R13, -16); /* JSString *str */
    int32_t at0_lbl = tb_new_label(c);
    int32_t exotic_str_lbl = tb_new_label(c);
    int32_t c_at0_lbl = tb_new_label(c);
    int32_t drop_obj1_istr = tb_new_label(c);
    /* Check str->atom_type: atom_type == 0 always takes pure-ASM sk_cache (at0_lbl, including rc == 1)! */
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, (int32_t)at_mask);
    x_jcc(c, X_CC_E, at0_lbl);
    x_cmp32_ri(c, X_RDX, (int32_t)at_val);
    x_jcc(c, X_CC_NE, miss_lbl);
    /* Interned JS_ATOM_TYPE_STRING: probe 64KB zero-GC (JSShape*, JSString*) istr_cache first (OWN & UNSET in 0 calls)! */
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    size_t exo_top_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_top_m = tjit_bf_layout()->obj_exotic_mask;
    const int32_t istr_ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    int32_t interned_verified_lbl = tb_new_label(c);
    int32_t probe_istr_lbl = tb_new_label(c);
    int32_t istr_chk_digit_lbl = tb_new_label(c);
    int32_t istr_commit_lbl = tb_new_label(c);

    x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, at0_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_jmp(c, interned_verified_lbl);

    tb_bind(c, exotic_str_lbl);
    {
        /* Pure-ASM canonical 1-2 digit ASCII string index fast path for dense fast_array (`r[i]` in array for..in) */
        int32_t not_fast_arr = tb_new_label(c), arr_idx_ok = tb_new_label(c);
        size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
        uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
        JSString d_km_a, d_kn_a;
        memset(&d_km_a, 0, sizeof(d_km_a));
        d_km_a.kind = 3;
        memset(&d_kn_a, 0, sizeof(d_kn_a));
        d_kn_a.kind = JS_STRING_KIND_NORMAL;
        uint32_t km_ma = 0, kn_va = 0;
        memcpy(&km_ma, (const uint8_t *)&d_km_a + 4, 4);
        memcpy(&kn_va, (const uint8_t *)&d_kn_a + 4, 4);

        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, not_fast_arr);
        x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
        x_jcc(c, X_CC_E, not_fast_arr);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, not_fast_arr);
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, not_fast_arr);
        x_mov32_rm(c, X_RAX, X_RSI, 0);
        x_lea(c, X_RCX, X_RAX, -1);
        x_cmp32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_A, not_fast_arr);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, (int32_t)km_ma);
        x_cmp32_ri(c, X_RAX, (int32_t)kn_va);
        x_jcc(c, X_CC_NE, not_fast_arr);
        x_movzx8_rm(c, X_RDX, X_RSI, (int32_t)sizeof(JSString));
        x_sub32_ri(c, X_RDX, '0');
        x_cmp32_ri(c, X_RDX, 9);
        x_jcc(c, X_CC_A, not_fast_arr);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, arr_idx_ok);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, not_fast_arr);
        x_movzx8_rm(c, X_RAX, X_RSI, (int32_t)sizeof(JSString) + 1);
        x_sub32_ri(c, X_RAX, '0');
        x_cmp32_ri(c, X_RAX, 9);
        x_jcc(c, X_CC_A, not_fast_arr);
        x_mov32_rr(c, X_R9, X_RDX);
        x_shl32_ri(c, X_RDX, 3);
        x_add32_rr(c, X_RDX, X_R9);
        x_add32_rr(c, X_RDX, X_R9);
        x_add32_rr(c, X_RDX, X_RAX);

        tb_bind(c, arr_idx_ok);
        x_cmp32_rm(c, X_RDX, X_R8, offsetof(JSObject, u.array.count));
        x_jcc(c, X_CC_AE, not_fast_arr);
        x_shl64_ri(c, X_RDX, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_RCX, X_RDX);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, not_fast_arr);
    }
    x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, c_at0_lbl);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, (int32_t)at_mask);
    x_cmp32_ri(c, X_RDX, (int32_t)at_val);
    x_jcc(c, X_CC_NE, c_at0_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_jmp(c, istr_chk_digit_lbl);

    /* X3: Probe istr_cache FIRST for non-exotic plain objects (handles non-index digit-leading atoms + O(1) UNSET!) */
    tb_bind(c, interned_verified_lbl);
    tb_bind(c, probe_istr_lbl);
    if (icache) {
        int32_t istr_have_atom = tb_new_label(c), istr_chk_unset = tb_new_label(c);
        int32_t istr_have_ksh = tb_new_label(c);
        const int32_t oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
        x_test8_mi(c, X_R8, (int32_t)exo_top_o, exo_top_m);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_mov_rr(c, X_R11, X_R10);
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, istr_have_ksh);
        x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, class_proto));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, istr_have_ksh);
        x_cmp32_mi(c, X_RCX, oproto_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, istr_have_ksh);
        x_mov_rm(c, X_RCX, X_RCX, oproto_off);
        x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RCX);
        x_jcc(c, X_CC_NE, istr_have_ksh);
        x_mov_rr(c, X_R11, X_RCX);
        x_or64_ri(c, X_R11, 1);
        tb_bind(c, istr_have_ksh);
        x_mov_rr(c, X_RCX, X_R11);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_rr(c, X_RDX, X_RSI);
        x_shr64_ri(c, X_RDX, 4);
        x_xor32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R11);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RAX, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, istr_chk_digit_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RCX, X_RCX, X_R9, 3, 0);
        x_cmp64_rr(c, X_RCX, X_RSI);
        x_jcc(c, X_CC_NE, istr_chk_digit_lbl);
        x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
        x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, istr_chk_unset);
        x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_ri(c, X_RCX, istr_ht_off4_plus1);
        x_shl64_ri(c, X_RCX, 2);
        x_add64_rr(c, X_RCX, X_R10);
        x_cmp32_rm(c, X_R9, X_RCX, 4);
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_test32_mi(c, X_RCX, 0, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, miss_lbl);
        x_shl64_ri(c, X_RDX, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RCX, X_RDX);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, istr_commit_lbl);

        /* X3: Direct O(1) negative UNSET hit in istr_cache (RAX = rt, RDI = ie) -> 0 calls to mega_get_stub! */
        tb_bind(c, istr_chk_unset);
        x_cmp32_ri(c, X_RDX, (int32_t)TJIT_ISTR_SLOT_UNSET);
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, istr_have_atom);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RAX);
        x_jcc(c, X_CC_NE, istr_have_atom);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
        x_jmp(c, istr_commit_lbl);

        tb_bind(c, istr_have_atom);
        x_mov32_rr(c, X_RCX, X_R9);
        x_jmp(c, atom_found);
    }

    /* Leading ASCII digit '0'..'9' on istr_cache miss routes to C numeric/non-index classifier */
    tb_bind(c, istr_chk_digit_lbl);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
    x_jcc(c, X_CC_E, sym_istr_miss_lbl);
    x_mov32_rm(c, X_RDX, X_RSI, 0);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_LE, hash_lookup_lbl);
    x_movzx8_rm(c, X_RDX, X_RSI, (int32_t)sizeof(JSString));
    x_sub32_ri(c, X_RDX, '0');
    x_cmp32_ri(c, X_RDX, 9);
    x_jcc(c, X_CC_BE, c_at0_lbl);

    /* Resolve JSAtom index via rt->atom_hash[str->hash & (rt->atom_hash_size - 1)] */
    tb_bind(c, hash_lookup_lbl);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_and32_ri(c, X_RAX, JS_ATOM_HASH_MASK);
    if (jrt->owner_rt)
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
    x_mov32_rm(c, X_RDX, X_RDI, offsetof(JSRuntime, atom_hash_size));
    x_sub32_ri(c, X_RDX, 1);
    x_and32_rr(c, X_RAX, X_RDX);
    x_mov_rm(c, X_RCX, X_RDI, offsetof(JSRuntime, atom_hash));
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RCX, X_RAX);
    x_mov32_rm(c, X_RCX, X_RCX, 0);
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSRuntime, atom_array));

    tb_bind(c, atom_loop);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm_idx(c, X_RAX, X_RDI, X_RCX, 3, 0);
    x_cmp64_rr(c, X_RAX, X_RSI);
    x_jcc(c, X_CC_E, atom_found);
    x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSString, hash_next));
    x_jmp(c, atom_loop);

    tb_bind(c, atom_found);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_S, miss_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_sub64_ri(c, X_RSP, 8);
    x_call_stub(c, jrt, mg_stub);
    x_add64_ri(c, X_RSP, 8);
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_jcc(c, X_CC_E, miss_lbl);

    /* Hit! Reload str from [R13 - 16]; populate istr_cache on OWN (slot=EDI), UNSET (slot=0xFFFFFFFE + mega_epoch) & PROTO (0xFFFFFFFF) */
    x_mov_rm(c, X_RSI, X_R13, -16);
    if (icache) {
        int32_t skip_istr_fill = tb_new_label(c), istr_try_unset = tb_new_label(c);
        int32_t istr_proto_fill = tb_new_label(c), istr_write_hm = tb_new_label(c);
        x_mov32_rm(c, X_RCX, X_R13, -8);
        x_add32_ri(c, X_RCX, 8); /* JS_TAG_SYMBOL(-8) -> 0, JS_TAG_STRING(-7) -> 1 */
        x_cmp32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_A, skip_istr_fill);
        x_test8_mi(c, X_R8, (int32_t)exo_top_o, exo_top_m);
        x_jcc(c, X_CC_NE, skip_istr_fill);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_RCX, X_R10);
        x_shr64_ri(c, X_RCX, 5);
        x_cmp32_ri(c, X_R11, (int32_t)0xFFFE0000u);
        x_jcc(c, X_CC_AE, istr_try_unset);
        x_mov32_rr(c, X_R11, X_RDI);
        x_jmp(c, istr_write_hm);

        tb_bind(c, istr_try_unset);
        {
            int32_t istr_unset_ksh_ok = tb_new_label(c);
            int32_t istr_unset_chk_hashed = tb_new_label(c);
            const int32_t oproto_off2 = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            x_cmp32_ri(c, X_R11, (int32_t)0xFFFF0000u);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
            x_jcc(c, X_CC_NE, istr_unset_chk_hashed);
            x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, class_proto));
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, istr_unset_chk_hashed);
            x_cmp32_mi(c, X_RDI, oproto_off2 + 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, istr_unset_chk_hashed);
            x_mov_rm(c, X_RDI, X_RDI, oproto_off2);
            x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RDI);
            x_jcc(c, X_CC_NE, istr_unset_chk_hashed);
            const TJitBitfieldLayout *bf_u = tjit_bf_layout();
            x_test8_mi(c, X_RDI, (int32_t)bf_u->obj_exotic_off, bf_u->obj_exotic_mask);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            x_test8_mi(c, X_RDI, (int32_t)bf_u->obj_proto_off, bf_u->obj_proto_mask);
            x_jcc(c, X_CC_E, istr_proto_fill);
            x_mov_rm(c, X_RCX, X_RDI, offsetof(JSObject, shape));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, istr_proto_fill);
            x_cmp64_mi32(c, X_RCX, offsetof(JSShape, proto), 0);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            x_mov_rr(c, X_R10, X_RDI);
            x_or64_ri(c, X_R10, 1);
            x_mov_rr(c, X_RCX, X_R10);
            x_shr64_ri(c, X_RCX, 5);
            x_jmp(c, istr_unset_ksh_ok);
            tb_bind(c, istr_unset_chk_hashed);
            x_movzx8_rm(c, X_RDI, X_R10, offsetof(JSShape, is_hashed));
            x_and32_ri(c, X_RDI, 1 | JS_IC_MEGA_CACHED | JS_IC_PROTO_WEAK);
            x_cmp32_ri(c, X_RDI, 1 | JS_IC_MEGA_CACHED);
            x_jcc(c, X_CC_NE, istr_proto_fill);
            tb_bind(c, istr_unset_ksh_ok);
        }
        x_mov_rr(c, X_RDI, X_RSI);
        x_shr64_ri(c, X_RDI, 4);
        x_xor32_rr(c, X_RCX, X_RDI);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RCX, X_RCX, offsetof(JSRuntime, property_ic_mega_epoch));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, skip_istr_fill);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, atom), X_R9);
        x_mov32_mi32(c, X_RDI, offsetof(TJitIStrPropEntry, slot), (int32_t)TJIT_ISTR_SLOT_UNSET);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RCX);
        x_jmp(c, skip_istr_fill);

        tb_bind(c, istr_proto_fill);
        x_mov_rr(c, X_RCX, X_R10);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_ri32(c, X_R11, -1);

        tb_bind(c, istr_write_hm);
        x_mov_rr(c, X_RDI, X_RSI);
        x_shr64_ri(c, X_RDI, 4);
        x_xor32_rr(c, X_RCX, X_RDI);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        /* Avoid redundant L1 cache-line dirtying on repeated PROTO hits */
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        int32_t do_istr_wr = tb_new_label(c);
        x_jcc(c, X_CC_NE, do_istr_wr);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_jcc(c, X_CC_NE, do_istr_wr);
        x_cmp32_rm(c, X_R11, X_RDI, offsetof(TJitIStrPropEntry, slot));
        x_jcc(c, X_CC_E, skip_istr_fill);
        tb_bind(c, do_istr_wr);
        x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        x_mov_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, atom), X_R9);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, slot), X_R11);
        x_mov32_mr(c, X_RDI, offsetof(TJitIStrPropEntry, hash_mask), X_RCX);
        tb_bind(c, skip_istr_fill);
    }
    tb_bind(c, istr_commit_lbl);
    x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
    x_sub64_ri(c, X_R13, 16);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, drop_obj1_istr);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, drop_obj1_istr);
    if (rec_obj_st) {
        int32_t obj1_c = tb_new_label(c);
        x_push(c, X_R8);
        x_mov_rr(c, X_RAX, X_R8);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_obj_st);
        x_pop(c, X_R8);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, obj1_c);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
        tb_bind(c, obj1_c);
    }
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R8);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, at0_lbl);
    {
        /* X3: Pure-ASM unified (`atom_type == 0` OR `JS_ATOM_TYPE_STRING`, NORMAL / SLICE / INDIRECT, len <= 32,
         * RC(obj) >= 1, RC(str) >= 1) sk_cache lookup! Covers sliced GraphQL / lexer tokens in ~20 instructions! */
        int32_t sl_k_lbl = tb_new_label(c), ind_k_lbl = tb_new_label(c),
                have_sbytes = tb_new_label(c);
        int32_t hash_ready = tb_new_label(c), hash_lp = tb_new_label(c), hash_xor = tb_new_label(c);
        int32_t chk_le16 = tb_new_label(c), chk_lt8 = tb_new_label(c), chk_lt4 = tb_new_label(c),
                bytes_ok = tb_new_label(c);
        int32_t neg_hit_chk = tb_new_label(c), commit_at0 = tb_new_label(c),
                drop_str1_lbl = tb_new_label(c);
        int32_t drop_obj1_at0 = tb_new_label(c), after_obj_at0 = tb_new_label(c);
        JSString d_at2, d_km, d_kn, d_ks, d_ki;
        memset(&d_at2, 0, sizeof(d_at2));
        d_at2.atom_type = 2;
        memset(&d_km, 0, sizeof(d_km));
        d_km.kind = 3;
        memset(&d_kn, 0, sizeof(d_kn));
        d_kn.kind = JS_STRING_KIND_NORMAL;
        memset(&d_ks, 0, sizeof(d_ks));
        d_ks.kind = JS_STRING_KIND_SLICE;
        memset(&d_ki, 0, sizeof(d_ki));
        d_ki.kind = JS_STRING_KIND_INDIRECT;
        uint32_t at2_m = 0, km_m = 0, kn_v = 0, ks_v = 0, ki_v = 0;
        memcpy(&at2_m, (const uint8_t *)&d_at2 + 4, 4);
        memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
        memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);
        memcpy(&ks_v, (const uint8_t *)&d_ks + 4, 4);
        memcpy(&ki_v, (const uint8_t *)&d_ki + 4, 4);
        size_t exo_o = tjit_bf_layout()->obj_exotic_off;
        uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;

        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, exotic_str_lbl);

        /* AJ4b: Empty plain `{}` (`prop_count == 0`, `proto == Object.prototype`) short-key miss in ~12 ASM instructions! */
        {
            int32_t non_empty_obj = tb_new_label(c);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
            x_jcc(c, X_CC_NE, non_empty_obj);
            x_mov32_rm(c, X_R9, X_RSI, 0);
            x_and32_ri(c, X_R9, 0x7fffffff);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt);
            x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitRuntime, obj_proto_min_plen));
            x_jcc(c, X_CC_AE, non_empty_obj);
            x_mov_rm(c, X_RAX, X_R10, offsetof(JSShape, proto));
            x_cmp64_rm(c, X_RAX, X_RDI, offsetof(TJitRuntime, obj_proto_min_plen_ptr));
            x_jcc(c, X_CC_NE, non_empty_obj);
            if (jrt->prop_ic_epoch_ptr) {
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
                x_mov_rm(c, X_RAX, X_RAX, 0);
            } else {
                x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
            }
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, non_empty_obj);
            x_cmp64_rm(c, X_RAX, X_RDI, offsetof(TJitRuntime, obj_proto_min_plen_epoch));
            x_jcc(c, X_CC_NE, non_empty_obj);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
            x_jmp(c, commit_at0);
            tb_bind(c, non_empty_obj);
        }

        /* Check !is_wide_char && len <= 32 in one unsigned compare (bit 31 is is_wide_char) */
        x_mov32_rm(c, X_R9, X_RSI, 0);
        x_cmp32_ri(c, X_R9, (int32_t)TJIT_SK_INLINE_MAX);
        x_jcc(c, X_CC_A, c_at0_lbl);

        /* Check (atom_type == 0 || atom_type == JS_ATOM_TYPE_STRING) and resolve sbytes into R11 */
        x_mov32_rm(c, X_RDX, X_RSI, 4);
        x_test32_ri(c, X_RDX, (int32_t)at2_m);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)km_m);
        x_cmp32_ri(c, X_RCX, (int32_t)kn_v);
        x_jcc(c, X_CC_NE, sl_k_lbl);
        x_lea(c, X_R11, X_RSI, (int32_t)sizeof(JSString));
        x_jmp(c, have_sbytes);

        tb_bind(c, sl_k_lbl);
        x_cmp32_ri(c, X_RCX, (int32_t)ks_v);
        x_jcc(c, X_CC_NE, ind_k_lbl);
        x_mov_rm(c, X_R11, X_RSI, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
        x_mov32_rm(c, X_RAX, X_R11, 4);
        x_and32_ri(c, X_RAX, (int32_t)km_m);
        x_cmp32_ri(c, X_RAX, (int32_t)kn_v);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RCX, X_RSI, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
        x_lea(c, X_R11, X_R11, (int32_t)sizeof(JSString));
        x_add64_rr(c, X_R11, X_RCX);
        x_jmp(c, have_sbytes);

        tb_bind(c, ind_k_lbl);
        x_cmp32_ri(c, X_RCX, (int32_t)ki_v);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rm(c, X_R11, X_RSI, (int32_t)sizeof(JSString));

        tb_bind(c, have_sbytes);
        /* Load cached str->hash or compute exact hash_string8(sbytes=R11, len=R9d, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK */
        x_and32_ri(c, X_RDX, JS_ATOM_HASH_MASK);
        x_jcc(c, X_CC_NE, hash_ready);
        x_mov_ri32(c, X_RDX, JS_ATOM_TYPE_STRING);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, hash_xor);
        x_mov_rr(c, X_RDI, X_R11);
        x_mov32_rr(c, X_RCX, X_R9);
        x_mov_ri32(c, X_R10, 263);
        tb_bind(c, hash_lp);
        x_imul32_rr(c, X_RDX, X_R10);
        x_movzx8_rm(c, X_RAX, X_RDI, 0);
        x_add32_rr(c, X_RDX, X_RAX);
        x_add64_ri(c, X_RDI, 1);
        x_sub32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_NE, hash_lp);
        tb_bind(c, hash_xor);
        x_mov_ri32(c, X_RAX, (int32_t)0x61c88647u);
        x_imul32_rr(c, X_RAX, X_R9);
        x_xor32_rr(c, X_RDX, X_RAX);
        x_and32_ri(c, X_RDX, JS_ATOM_HASH_MASK);
        x_mov32_rr(c, X_RAX, X_RDX);
        x_or32_rm(c, X_RAX, X_RSI, 4);
        x_mov32_mr(c, X_RSI, 4, X_RAX);

        tb_bind(c, hash_ready);
        /* Probe jrt->sk_cache[(((uintptr_t)sh >> 5) ^ h ^ (h >> 11)) & (TJIT_SK_CACHE_SIZE - 1)] (80B stride) */
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt);
        x_mov_rm(c, X_RDI, X_RDI, offsetof(TJitRuntime, sk_cache));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_RAX, X_R10);
        x_shr64_ri(c, X_RAX, 5);
        x_xor32_rr(c, X_RAX, X_RDX);
        x_mov32_rr(c, X_RCX, X_RDX);
        x_shr32_ri(c, X_RCX, 11);
        x_xor32_rr(c, X_RAX, X_RCX);
        x_and32_ri(c, X_RAX, (int32_t)(TJIT_SK_CACHE_SIZE - 1u));
        x_mov32_rr(c, X_RCX, X_RAX);
        x_shl64_ri(c, X_RAX, 6);
        x_shl64_ri(c, X_RCX, 4);
        x_add64_rr(c, X_RAX, X_RCX); /* * 80 */
        x_add64_rr(c, X_RDI, X_RAX); /* RDI = se */

        x_cmp64_mr(c, X_RDI, offsetof(TJitStrKeyEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_cmp32_rm(c, X_RDX, X_RDI, offsetof(TJitStrKeyEntry, hash));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_movzx16_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, len));
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_movzx16_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, has_inline_key));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_at0_lbl);

        /* Exact 0-OOB inline byte comparison for len in 0..32 (sbytes = R11, se = RDI) */
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, bytes_ok);
        x_mov_rr(c, X_RDX, X_R11);
        x_cmp32_ri(c, X_R9, 16);
        x_jcc(c, X_CC_BE, chk_le16);
        x_mov_rm(c, X_RCX, X_RDX, 0);
        x_cmp64_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rm(c, X_RCX, X_RDX, 8);
        x_cmp64_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) + 8);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_add64_rr(c, X_RDX, X_R9);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_mov_rm(c, X_RCX, X_RDX, -16);
        x_cmp64_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 16);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rm(c, X_RCX, X_RDX, -8);
        x_cmp64_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 8);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_jmp(c, bytes_ok);

        tb_bind(c, chk_le16);
        x_cmp32_ri(c, X_R9, 8);
        x_jcc(c, X_CC_B, chk_lt8);
        x_mov_rm(c, X_RCX, X_RDX, 0);
        x_cmp64_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_R9);
        x_mov_rm(c, X_RCX, X_RCX, -8);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_cmp64_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 8);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_jmp(c, bytes_ok);

        tb_bind(c, chk_lt8);
        x_cmp32_ri(c, X_R9, 4);
        x_jcc(c, X_CC_B, chk_lt4);
        x_mov32_rm(c, X_RCX, X_RDX, 0);
        x_cmp32_rm(c, X_RCX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_R9);
        x_mov32_rm(c, X_RCX, X_RCX, -4);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_cmp32_rm(c, X_RCX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 4);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_jmp(c, bytes_ok);

        tb_bind(c, chk_lt4);
        x_movzx8_rm(c, X_RCX, X_RDX, 0);
        x_movzx8_rm(c, X_RAX, X_RDI, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_R9);
        x_movzx8_rm(c, X_RCX, X_RCX, -1);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_movzx8_rm(c, X_RAX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes) - 1);
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_shr32_ri(c, X_R9, 1);
        x_add64_rr(c, X_RDX, X_R9);
        x_movzx8_rm(c, X_RCX, X_RDX, 0);
        x_mov_rr(c, X_RAX, X_RDI);
        x_add64_rr(c, X_RAX, X_R9);
        x_movzx8_rm(c, X_RAX, X_RAX, (int32_t)offsetof(TJitStrKeyEntry, key_bytes));
        x_cmp32_rr(c, X_RCX, X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);

        int32_t proto_hit_chk = tb_new_label(c);
        tb_bind(c, bytes_ok);
        x_mov32_rm(c, X_RCX, X_RDI, offsetof(TJitStrKeyEntry, slot));
        x_cmp32_ri(c, X_RCX, -1);
        x_jcc(c, X_CC_E, neg_hit_chk);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, proto_hit_chk);

        /* Positive hit: verify slot < sh->prop_count, prs[slot].atom == se->atom, normal data prop */
        x_cmp32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, c_at0_lbl);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_add32_ri(c, X_RAX, 1);
        x_shl64_ri(c, X_RAX, 2);
        x_add64_rr(c, X_RAX, X_R10);
        x_lea(c, X_RAX, X_RAX, (int32_t)offsetof(JSShape, hash_table));
        x_mov32_rr(c, X_RDX, X_RCX);
        x_shl64_ri(c, X_RDX, 3);
        x_add64_rr(c, X_RAX, X_RDX);
        x_mov32_rm(c, X_RDX, X_RAX, 4);
        x_cmp32_rm(c, X_RDX, X_RDI, offsetof(TJitStrKeyEntry, atom));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RDX, X_RAX, 0);
        x_shr32_ri(c, X_RDX, 26);
        x_and32_ri(c, X_RDX, JS_PROP_TMASK);
        x_jcc(c, X_CC_NE, c_at0_lbl);

        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, commit_at0);

        /* Prototype normal-data hit: verify mega_epoch and load holder->prop[slot & 0x7fffffff] */
        tb_bind(c, proto_hit_chk);
        if (jrt->prop_ic_epoch_ptr) {
            x_mov_ri64(c, X_RAX,
                       (uint64_t)(uintptr_t)((uint8_t *)jrt->prop_ic_epoch_ptr +
                                             (offsetof(JSRuntime, property_ic_mega_epoch) -
                                              offsetof(JSRuntime, property_ic_epoch))));
            x_mov_rm(c, X_RAX, X_RAX, 0);
        } else {
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
        }
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitStrKeyEntry, epoch), X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitStrKeyEntry, neg_prop_cnt));
        x_mov32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, neg_del_cnt));
        x_shl64_ri(c, X_RAX, 32);
        x_or64_rr(c, X_R9, X_RAX);
        x_and32_ri(c, X_RCX, 0x7fffffff);
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, commit_at0);

        /* Negative hit: verify epoch + neg_prop_cnt + neg_del_cnt (safe for dictionary unhashed shapes too!) */
        tb_bind(c, neg_hit_chk);
        if (jrt->prop_ic_epoch_ptr) {
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
            x_mov_rm(c, X_RAX, X_RAX, 0);
        } else {
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
        }
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_at0_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitStrKeyEntry, epoch), X_RAX);
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_count));
        x_cmp32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, neg_prop_cnt));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, deleted_prop_count));
        x_cmp32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, neg_del_cnt));
        x_jcc(c, X_CC_NE, c_at0_lbl);
        {
            int32_t neg_empty_ok = tb_new_label(c);
            x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_count));
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, neg_empty_ok);
            x_sub32_ri(c, X_RCX, 1);
            x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_hash_mask));
            x_shl64_ri(c, X_RAX, 2);
            x_add64_rr(c, X_RAX, X_R10);
            x_mov_rm_idx(c, X_RAX, X_RAX, X_RCX, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
            x_shr64_ri(c, X_RAX, 32);
            x_cmp32_rm(c, X_RAX, X_RDI, offsetof(TJitStrKeyEntry, atom));
            x_jcc(c, X_CC_NE, c_at0_lbl);
            tb_bind(c, neg_empty_ok);
        }
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);

        tb_bind(c, commit_at0);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, drop_obj1_at0);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        tb_bind(c, after_obj_at0);
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, drop_str1_lbl);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, drop_obj1_at0);
        if (rec_obj_st) {
            int32_t ao_c = tb_new_label(c);
            x_push(c, X_RSI);
            x_push(c, X_R8);
            x_sub64_ri(c, X_RSP, 8);
            x_mov_rr(c, X_RAX, X_R8);
            x_mov_rr(c, X_RDI, X_R12);
            x_call_stub(c, jrt, rec_obj_st);
            x_add64_ri(c, X_RSP, 8);
            x_pop(c, X_R8);
            x_pop(c, X_RSI);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, after_obj_at0);
            tb_bind(c, ao_c);
        }
        x_push(c, X_RSI);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rr(c, X_RSI, X_R8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
        x_call_c_reg(c, X_RAX);
        x_pop(c, X_RSI);
        x_jmp(c, after_obj_at0);

        tb_bind(c, drop_str1_lbl);
        x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
        x_xor32_rr(c, X_RDX, X_RDX);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_hybrid_drop_string1);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, c_at0_lbl);
    }
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_str_key_at0);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub64_ri(c, X_R13, 16);
    x_ret(c);

    int32_t try_sbi_key = tb_new_label(c);
    tb_bind(c, sym_key_lbl);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
    x_jcc(c, X_CC_NE, try_sbi_key);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R8, X_R13, -32);
    x_mov_rm(c, X_RSI, X_R13, -16);
    /* AC3: istr_commit_lbl recycles RC(R8) == 1 via drop_obj1_istr! Do not bail on RC(R8) == 1! */
    x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    if (icache) {
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_jmp(c, probe_istr_lbl);
    }
    tb_bind(c, sym_istr_miss_lbl);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_rr(c, X_RDX, X_RAX);
    x_and32_ri(c, X_RDX, (int32_t)at_mask);
    x_cmp32_ri(c, X_RDX, (int32_t)gsym_at_val);
    x_jcc(c, X_CC_E, hash_lookup_lbl);
    x_cmp32_ri(c, X_RDX, (int32_t)sym_at_val);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RCX, X_RSI, offsetof(JSString, hash_next));
    x_jmp(c, atom_found);

    tb_bind(c, try_sbi_key);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_SHORT_BIG_INT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_E, c_at0_lbl);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "str_key_get_stub");
    tb_free(&buf);
    jrt->str_key_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* R2a: Shared Pure-ASM Bracket Constant-Atom Property IC Stub (TJitBracketICSite):
 * Inputs: R8 = JSObject *p, R10 = JSShape *sh, R11 = TJitBracketICSite *bric, ECX = uint32_t atom
 * Outputs: RAX:RDX = dup'd JSValue on hit, or EDX = TJIT_MEGA_MISS_TAG on miss */
static __maybe_unused uint8_t *tjit_ensure_bric_get_stub(TJitRuntime *jrt)
{
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->bric_get_stub)
        return jrt->bric_get_stub;
    uint8_t *mg_stub = tjit_ensure_mega_get_stub(jrt);
    if (!mg_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t skip_learn = tb_new_label(c), set_poly_own = tb_new_label(c);

    x_arch_entry(c);
    /* RSP % 16 == 8 on entry -> push R11 (8B) aligns RSP % 16 == 0 before call mg_stub! */
    x_push(c, X_R11);
    x_call_stub(c, jrt, mg_stub);
    x_pop(c, X_RCX); /* RCX = bric; RAX:RDX = val, R11D = kind_slot, EDI = slot */
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_jcc(c, X_CC_E, skip_learn);
    x_cmp32_ri(c, X_R11, (int32_t)0xFFFE0000u);
    x_jcc(c, X_CC_AE, skip_learn);
    x_cmp32_ri(c, X_RDI, 65533);
    x_jcc(c, X_CC_A, skip_learn);
    x_movzx16_rm(c, X_RSI, X_RCX, offsetof(TJitBracketICSite, own_slot));
    x_cmp32_ri(c, X_RSI, 0xFFFF);
    x_jcc(c, X_CC_NE, set_poly_own);
    x_mov16_mr(c, X_RCX, offsetof(TJitBracketICSite, own_slot), X_RDI);
    x_ret(c);

    tb_bind(c, set_poly_own);
    x_cmp32_rr(c, X_RSI, X_RDI);
    x_jcc(c, X_CC_E, skip_learn);
    x_cmp32_ri(c, X_RSI, 0xFFFE);
    x_jcc(c, X_CC_E, skip_learn);
    x_mov_ri32(c, X_RSI, 0xFFFE);
    x_mov16_mr(c, X_RCX, offsetof(TJitBracketICSite, own_slot), X_RSI);

    tb_bind(c, skip_learn);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "bric_get_stub");
    tb_free(&buf);
    jrt->bric_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

#ifdef QJS_PROPERTY_IC
/* Shared Pure-ASM Property IC Extended Way Handler (JS_IC_PROTO, JS_IC_UNSET, JS_IC_GETTER_FIELD, JS_IC_GETTER_BOOL):
 * Shrinks every inline OP_get_field site by ~75 bytes AND executes TypeScript ES5 field/bool getters in 0 C calls!
 * Inputs: R8 = receiver (JSObject*), R11 = matched JSPropertyICWay*, ECX = way->kind, R12 = JSContext*
 * Preserves: RBX, R8, R12, R13, R14, R15
 * Outputs: RAX:RDX = dup'd JSValue on hit, or EDX = TJIT_MEGA_MISS_TAG on miss */

/* Shared Pure-ASM Zero-Arg JS_IC_GETTER Call Stub:
 * Invoked from ic_way_ext_stub when way->kind == JS_IC_GETTER and getter is a compiled FAST_CALL JS function.
 * Inputs: RBX = caller TJitState*, R12 = JSContext*, R8 = JSObject *receiver, R10 = JSObject *getter,
 *         R11 = JSFunctionBytecode *cb, RSI = caller cur_pc (bc + getter_pc + 5).
 * Preserves: RBX, R8 (reloaded if still alive), R12, R13, R14, R15.
 * Outputs: RAX:RDX = dup'd return value, EDX = TJIT_MEGA_MISS_TAG (miss), or EDX = TJIT_MEGA_EXC_TAG (exception). */
static __maybe_unused uint8_t *tjit_ensure_getter_call_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->getter_call_stub)
        return jrt->getter_call_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t miss_lbl = tb_new_label(c);
    int32_t vrc_zero = tb_new_label(c), stack_ok = tb_new_label(c);
    int32_t init_var_loop = tb_new_label(c), init_var_done = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);
    int32_t sf_unl = tb_new_label(c), sf_done = tb_new_label(c);
    int32_t vrc_scan = tb_new_label(c), vrc_call = tb_new_label(c);
    int32_t fv_loop = tb_new_label(c), fv_next = tb_new_label(c), free_var_done = tb_new_label(c),
            free_var_c = tb_new_label(c);
    int32_t unroot_g_slow = tb_new_label(c), unroot_g_done = tb_new_label(c);
    int32_t unroot_r8_slow = tb_new_label(c), unroot_r8_done = tb_new_label(c);

    const int32_t OFF_STACK = 0; /* stack_buf[20] = 320B */
    const int32_t OFF_VAR = 320; /* var_buf[16] = 256B */
    /* [576..639] = 64B lazy var_refs[8], [640..735] = 96B reserved lazy JSStackFrame */
    const int32_t OFF_CST = 736; /* TJitState = 160B */
    const int32_t OFF_SAVE_R8 = 896;
    const int32_t OFF_SAVE_GETTER = 904;
    const int32_t OFF_CALLER_ST = 920; /* OFF_CST + 184 */
    const int32_t OFF_CALLER_PC = 928; /* OFF_CST + 192 */
    const int32_t GETTER_FRAME = 936;  /* 936 + 8 ret = 944B (16B aligned) */

    x_arch_entry(c);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_test64_rr(c, X_R9, X_R9);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R9, offsetof(TJitCode, flags));
    x_and32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
    x_cmp32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_cmp32_ri(c, X_RDI, 16);
    x_jcc(c, X_CC_A, miss_lbl);

    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_ref_count));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, vrc_zero);
    x_cmp32_ri(c, X_RAX, 8);
    x_jcc(c, X_CC_A, miss_lbl);
    x_test32_mi(c, X_R9, offsetof(TJitCode, flags), TJIT_FLAG_LAZY_VREFS);
    x_jcc(c, X_CC_E, miss_lbl);
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, stack_size));
    x_cmp32_ri(c, X_RAX, 20);
    x_jcc(c, X_CC_A, miss_lbl);
    x_jmp(c, stack_ok);

    tb_bind(c, vrc_zero);
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, stack_size));
    x_cmp32_ri(c, X_RAX, 20);
    x_jcc(c, X_CC_A, miss_lbl);
    tb_bind(c, stack_ok);

    x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Stack overflow guard */
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_lea(c, X_RDI, X_RSP, -3584 * TJIT_STACK_MARGIN_SCALE);
    x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
    x_jcc(c, X_CC_B, miss_lbl);

    /* Zero-JSStackFrame lazy protocol: record caller_st & caller_pc without calling tjit_lazy_init_leaf_sf! */
    x_lea(c, X_RCX, X_RSI, -5);
    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
    {
        int32_t c_sf_null = tb_new_label(c);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, c_sf_null);
        x_mov_mr(c, X_RDI, offsetof(JSStackFrame, cur_pc), X_RSI);
        tb_bind(c, c_sf_null);
    }

    x_sub64_ri(c, X_RSP, GETTER_FRAME);
    x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_add32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RSP, OFF_SAVE_R8, X_R8);
    x_mov_mr(c, X_RSP, OFF_SAVE_GETTER, X_R10);
    x_mov_mr(c, X_RSP, OFF_CALLER_ST, X_RBX);
    x_mov_mr(c, X_RSP, OFF_CALLER_PC, X_RCX);

    /* Init var_buf[0..var_count-1] to JS_UNDEFINED */
    x_lea(c, X_RDI, X_RSP, OFF_VAR);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_buf), X_RDI);
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, init_var_done);
    tb_bind(c, init_var_loop);
    x_mov_mi32(c, X_RDI, 0, 0);
    x_mov_mi32(c, X_RDI, 8, JS_TAG_UNDEFINED);
    x_add64_ri(c, X_RDI, 16);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, init_var_loop);
    tb_bind(c, init_var_done);

    /* Populate TJitState cst with lazy sf = NULL */
    x_lea(c, X_RSI, X_RSP, OFF_STACK);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, arg_buf), X_RSI);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, sp), X_RSI);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, stack_buf), X_RSI);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, argv), X_RSI);
    x_mov32_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, argc), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, pc), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, result), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, result) + 8, JS_TAG_UNDEFINED);
    x_mov32_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, exit_kind), 0);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, ctx), X_R12);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, b), X_R11);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, sf), 0);
    x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, cpool));
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, cpool), X_RAX);
    x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_refs), X_RAX);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj), X_R8);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
    x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj), X_R10);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target), 0);
    x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);

    /* Direct call to getter JIT entry! */
    x_lea(c, X_RDI, X_RSP, OFF_CST);
    x_mov_rm(c, X_RAX, X_R9, offsetof(TJitCode, entry));
    x_call_reg(c, X_RAX);

    x_cmp32_mi(c, X_RSP, OFF_CST + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, exc_lbl);

    /* Unlink lazy sf only if materialized during getter execution */
    x_mov_rm(c, X_RSI, X_RSP, OFF_CST + offsetof(TJitState, sf));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, sf_done);
    x_movzx16_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, var_ref_count));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, sf_unl);
    x_mov_rm(c, X_RDI, X_RSI, offsetof(JSStackFrame, var_refs));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, sf_unl);
    x_lea(c, X_RAX, X_RSI, -64);
    x_cmp64_rr(c, X_RDI, X_RAX);
    x_jcc(c, X_CC_NE, vrc_call);
    tb_bind(c, vrc_scan);
    x_cmp64_mi32(c, X_RDI, 0, 0);
    x_jcc(c, X_CC_NE, vrc_call);
    x_add64_ri(c, X_RDI, 8);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, vrc_scan);
    x_jmp(c, sf_unl);
    tb_bind(c, vrc_call);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_RSI, X_RSP, OFF_CST + offsetof(TJitState, sf));
    tb_bind(c, sf_unl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDI, X_RSI, offsetof(JSStackFrame, prev_frame));
    x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);
    tb_bind(c, sf_done);

    /* Free var_buf[0..var_count-1] */
    x_mov_rm(c, X_R11, X_RSP, OFF_CST + offsetof(TJitState, b));
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, free_var_done);
    x_lea(c, X_RDI, X_RSP, OFF_VAR);
    tb_bind(c, fv_loop);
    x_mov32_rm(c, X_RDX, X_RDI, 8);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, fv_next);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, free_var_c);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, fv_next);
    x_add64_ri(c, X_RDI, 16);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, fv_loop);
    tb_bind(c, free_var_done);

    /* Release getter (+1) */
    x_mov_rm(c, X_R10, X_RSP, OFF_SAVE_GETTER);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, unroot_g_slow);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jmp(c, unroot_g_done);
    tb_bind(c, unroot_g_slow);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R10);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    tb_bind(c, unroot_g_done);

    /* Release receiver (+1) while preserving R8 */
    x_mov_rm(c, X_R8, X_RSP, OFF_SAVE_R8);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, unroot_r8_slow);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jmp(c, unroot_r8_done);
    tb_bind(c, unroot_r8_slow);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_xor32_rr(c, X_R8, X_R8);
    tb_bind(c, unroot_r8_done);

    x_load_jsval(c, X_RAX, X_RCX, X_RSP, OFF_CST + offsetof(TJitState, result));
    x_mov32_rr(c, X_RDX, X_RCX);
    x_add64_ri(c, X_RSP, GETTER_FRAME);
    x_ret(c);

    tb_bind(c, free_var_c);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_jmp(c, free_var_done);

    tb_bind(c, exc_lbl);
    x_lea(c, X_RDI, X_RSP, OFF_CST);
    x_lea(c, X_RSI, X_RSP, OFF_STACK);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_RSI, X_RSP, OFF_SAVE_GETTER);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_RSI, X_RSP, OFF_SAVE_R8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_EXC_TAG);
    x_add64_ri(c, X_RSP, GETTER_FRAME);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "getter_call_stub");
    tb_free(&buf);
    jrt->getter_call_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* AF-2/AF-5: Zero-JS_GetProperty C-getter & 7B/9B `return this.<field>` JS-getter fast helper!
 * Writes result to *out_res; returns 0=ok, 1=exception, -1=miss */
static __maybe_unused int tjit_asm_ext_getter(TJitState *st, uint8_t *cur_pc, JSObject *recv,
                                              JSObject *gfn, JSValue *out_res)
{
    JSContext *ctx = st->ctx;
    if (gfn->class_id == JS_CLASS_C_FUNCTION) {
        if (unlikely(gfn->u.cfunc.realm != ctx))
            return -1;
        JSCFunctionEnum cp = gfn->u.cfunc.cproto;
        JSValue tval = JS_MKPTR(JS_TAG_OBJECT, recv);
        if (cp == JS_CFUNC_getter) {
            JSCFunctionType fn = gfn->u.cfunc.c_function;
            if (unlikely(st->sf == NULL)) {
                st->pc = cur_pc - 5;
                tjit_lazy_init_leaf_sf(st);
            }
            st->sf->cur_pc = cur_pc;
            JSRuntime *rt = ctx->rt;
            JSStackFrame sf;
            memset(&sf, 0, sizeof(sf));
            sf.prev_frame = rt->current_stack_frame;
            sf.cur_func = JS_MKPTR(JS_TAG_OBJECT, gfn);
            rt->current_stack_frame = &sf;
            JSValue r = fn.getter(ctx, tval);
            if (unlikely(JS_IsException(r)))
                tjit_capture_backtrace_if_needed(ctx);
            rt->current_stack_frame = sf.prev_frame;
            ctx->interrupt_counter--;
            *out_res = r;
            return JS_IsException(r) ? 1 : 0;
        }
        if (cp == JS_CFUNC_getter_magic) {
            JSCFunctionType fn = gfn->u.cfunc.c_function;
            int mg = gfn->u.cfunc.magic;
            if (fn.getter_magic == js_map_get_size &&
                recv->class_id == (uint16_t)(JS_CLASS_MAP + mg) && recv->u.opaque) {
                JSMapState *ms = (JSMapState *)recv->u.opaque;
                *out_res = js_int32((int32_t)ms->record_count);
                ctx->interrupt_counter--;
                return 0;
            }
            if (unlikely(st->sf == NULL)) {
                st->pc = cur_pc - 5;
                tjit_lazy_init_leaf_sf(st);
            }
            st->sf->cur_pc = cur_pc;
            JSRuntime *rt = ctx->rt;
            JSStackFrame sf;
            memset(&sf, 0, sizeof(sf));
            sf.prev_frame = rt->current_stack_frame;
            sf.cur_func = JS_MKPTR(JS_TAG_OBJECT, gfn);
            rt->current_stack_frame = &sf;
            JSValue r = fn.getter_magic(ctx, tval, mg);
            if (unlikely(JS_IsException(r)))
                tjit_capture_backtrace_if_needed(ctx);
            rt->current_stack_frame = sf.prev_frame;
            ctx->interrupt_counter--;
            *out_res = r;
            return JS_IsException(r) ? 1 : 0;
        }
        return -1;
    }
    /* 7B (`OP_push_this; OP_get_field(atom); OP_return`) or
     * 9B (`OP_push_this; OP_put_loc0; OP_get_loc0; OP_get_field(atom); OP_return`) JS getter! */
    JSFunctionBytecode *cb = gfn->u.func.function_bytecode;
    if (cb->realm == ctx && cb->func_kind == JS_FUNC_NORMAL && !recv->is_exotic) {
        const uint8_t *gbc = cb->byte_code_buf;
        uint32_t f_atom = 0;
        if (cb->byte_code_len == 7 && gbc[0] == OP_push_this && gbc[1] == OP_get_field &&
            gbc[6] == OP_return)
            f_atom = get_u32(gbc + 2);
        else if (cb->byte_code_len == 9 && gbc[0] == OP_push_this && gbc[1] == OP_put_loc0 &&
                 gbc[2] == OP_get_loc0 && gbc[3] == OP_get_field && gbc[8] == OP_return)
            f_atom = get_u32(gbc + 4);
        if (f_atom != 0) {
#ifdef QJS_PROPERTY_IC
            uint32_t gf_off = (cb->byte_code_len == 7) ? 1u : 3u;
            if (js_property_ic_is_ptr(cb->property_ic)) {
                JSPropertyIC *ic = cb->property_ic;
                JSPropertyICSite *gs =
                    ((gf_off >> 2) < ic->map_count) ? ic->map[gf_off >> 2] : NULL;
                if (likely(tjit_ic_is_site_ptr(gs) && gs->primary.shape == recv->shape &&
                           gs->primary.kind == JS_IC_OWN)) {
                    JSValue v = recv->prop[gs->primary.slot].u.value;
                    if (JS_VALUE_HAS_REF_COUNT(v))
                        JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
                    ctx->interrupt_counter--;
                    *out_res = v;
                    return 0;
                }
            }
#endif
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, recv, (JSAtom)f_atom);
            if (likely(prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                JSValue v = pr->u.value;
                if (JS_VALUE_HAS_REF_COUNT(v))
                    JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
                ctx->interrupt_counter--;
                *out_res = v;
                return 0;
            }
        }
    }
    return -1;
}

static __maybe_unused uint8_t *tjit_ensure_ic_way_ext_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ic_way_ext_stub)
        return jrt->ic_way_ext_stub;
    uint8_t *gcall_stub = tjit_ensure_getter_call_stub(jrt);
    if (!gcall_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t chk_unset = tb_new_label(c);
    int32_t chk_gfield = tb_new_label(c);
    int32_t chk_gbool = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }
    int allow_inline_getter = js_ic_inline_getter_enabled() ? 1 : 0;

    x_arch_entry(c);
    x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* R9 = ctx->rt; verify property_ic_epoch != 0 && way->epoch == property_ic_epoch */
    x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSRuntime, property_ic_epoch));
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* 1. JS_IC_PROTO */
    x_cmp32_ri(c, X_RCX, JS_IC_PROTO);
    x_jcc(c, X_CC_NE, chk_unset);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, holder));
    x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    /* 2. JS_IC_UNSET */
    tb_bind(c, chk_unset);
    x_cmp32_ri(c, X_RCX, JS_IC_UNSET);
    x_jcc(c, X_CC_NE, allow_inline_getter ? chk_gfield : miss_lbl);
    x_mov_ri32(c, X_RAX, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    if (allow_inline_getter) {
        /* 3. JS_IC_GETTER_FIELD & JS_IC_GETTER_BOOL */
        tb_bind(c, chk_gfield);
#ifdef ENABLE_DUMPS
        {
            JSRuntime drt;
            memset(&drt, 0, sizeof(drt));
            drt.dump_flags = 0xffffffu;
            size_t df_off = 0;
            uint32_t df_m = 0;
            for (size_t k = 0; k + 4 <= sizeof(drt); k += 4) {
                uint32_t w;
                memcpy(&w, (const uint8_t *)&drt + k, 4);
                if (w) {
                    df_off = k;
                    df_m = w;
                    break;
                }
            }
            if (df_m) {
                x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
                x_test32_mi(c, X_R9, (int32_t)df_off, (int32_t)df_m);
                x_jcc(c, X_CC_NE, miss_lbl);
            }
        }
#endif
        x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 2);
        x_jcc(c, X_CC_LE, miss_lbl);

        x_cmp32_ri(c, X_RCX, JS_IC_GETTER_FIELD);
        x_jcc(c, X_CC_NE, chk_gbool);
        x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);

        int32_t chk_getter = tb_new_label(c);
        int32_t have_gh = tb_new_label(c);
        int32_t try_jit_getter = tb_new_label(c);
        int32_t ret_undef_g = tb_new_label(c);
        tb_bind(c, chk_gbool);
        x_cmp32_ri(c, X_RCX, JS_IC_GETTER_BOOL);
        x_jcc(c, X_CC_NE, chk_getter);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_mov32_rm(c, X_RAX, X_R11, offsetof(JSPropertyICWay, slot));
        x_test32_rr(c, X_RAX, X_RAX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_BOOL);
        x_ret(c);

        /* 4. JS_IC_GETTER: inline 2B closure var_ref getter + shared pure-ASM getter_call_stub! */
        tb_bind(c, chk_getter);
        x_cmp32_ri(c, X_RCX, JS_IC_GETTER);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, holder));
        x_test64_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_NE, have_gh);
        x_mov_rr(c, X_R9, X_R8);
        tb_bind(c, have_gh);
        x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_mov_rm(c, X_R10, X_R9, offsetof(JSProperty, u.getset.getter));
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, ret_undef_g);
        int32_t try_ext_c_or_prop = tb_new_label(c), ext_g_exc = tb_new_label(c),
                chk_bc_len = tb_new_label(c);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_E, try_ext_c_or_prop);
        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
        x_mov32_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, byte_code_len));
        x_cmp32_ri(c, X_RAX, 7);
        if (1) {
            /* F3-5: Pure-ASM 7B `return this.<field>` JS getter via callee's JS_IC_OWN site (0 C calls!) */
            int32_t not_7b = tb_new_label(c);
            x_jcc(c, X_CC_NE, not_7b);
#ifdef QJS_PROPERTY_IC
            x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, byte_code_buf));
            x_cmp8_mi(c, X_R9, 0, OP_push_this);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_cmp8_mi(c, X_R9, 1, OP_get_field);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_cmp8_mi(c, X_R9, 6, OP_return);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, property_ic));
            x_cmp64_ri(c, X_R9, (int32_t)JS_IC_TAG_MAX);
            x_jcc(c, X_CC_BE, try_ext_c_or_prop);
            x_cmp32_mi(c, X_R9, offsetof(JSPropertyIC, map_count), 0);
            x_jcc(c, X_CC_E, try_ext_c_or_prop);
            x_mov_rm(c, X_R9, X_R9,
                     offsetof(JSPropertyIC, map)); /* ic->map[0] (offset 1 >> 2 == 0) */
            x_cmp64_ri(c, X_R9, 8);
            x_jcc(c, X_CC_BE, try_ext_c_or_prop);
            x_test32_ri(c, X_R9, 3);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, shape));
            x_cmp64_mr(c, X_R9, offsetof(JSPropertyICSite, primary.shape), X_RCX);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_cmp32_mi(c, X_R9, offsetof(JSPropertyICSite, primary.kind), JS_IC_OWN);
            x_jcc(c, X_CC_NE, try_ext_c_or_prop);
            x_mov32_rm(c, X_RCX, X_R9, offsetof(JSPropertyICSite, primary.slot));
            x_shl64_ri(c, X_RCX, 4);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_add64_rr(c, X_R9, X_RCX);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
            x_ret(c);
#else
            x_jmp(c, try_ext_c_or_prop);
#endif
            tb_bind(c, not_7b);
        }
        x_cmp32_ri(c, X_RAX, 9);
        x_jcc(c, X_CC_E, try_ext_c_or_prop);
        x_jmp(c, chk_bc_len);

        tb_bind(c, try_ext_c_or_prop);
        /* Save R8 (receiver), RSI (caller pc+5), R10 (gfn) + 16B JSValue out slot: 40B -> RSP 16B-aligned! */
        x_sub64_ri(c, X_RSP, 40);
        x_mov_mr(c, X_RSP, 16, X_R8);
        x_mov_mr(c, X_RSP, 24, X_RSI);
        x_mov_mr(c, X_RSP, 32, X_R10);
        /* Pass (RBX=st, RSI=caller pc+5, RDX=recv, RCX=gfn, R8=out_res); lazy sf init happens only inside opaque C getters */
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_rr(c, X_RDX, X_R8);
        x_mov_rr(c, X_RCX, X_R10);
        x_mov_rr(c, X_R8, X_RSP);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_ext_getter);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_R8, X_RSP, 16);
        x_mov_rm(c, X_RSI, X_RSP, 24);
        x_mov_rm(c, X_R10, X_RSP, 32);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_G, ext_g_exc);
        if (1) {
            int32_t ext_g_miss = tb_new_label(c);
            x_jcc(c, X_CC_S, ext_g_miss);
            x_load_jsval(c, X_RAX, X_RDX, X_RSP, 0);
            x_add64_ri(c, X_RSP, 40);
            x_ret(c);
            tb_bind(c, ext_g_exc);
            x_add64_ri(c, X_RSP, 40);
            x_mov_ri32(c, X_RDX, TJIT_MEGA_EXC_TAG);
            x_ret(c);
            tb_bind(c, ext_g_miss);
            x_add64_ri(c, X_RSP, 40);
            x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
            x_jcc(c, X_CC_NE, miss_lbl);
            x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
            x_jmp(c, try_jit_getter);
        }

        /* B1: 2-byte Rollup/ESM closure export getter (OP_get_var_ref0..3 + OP_return) -> 0-frame load! */
        tb_bind(c, chk_bc_len);
        x_cmp32_mi(c, X_R11, offsetof(JSFunctionBytecode, byte_code_len), 2);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSFunctionBytecode, byte_code_buf));
        x_movzx16_rm(c, X_RAX, X_R9, 0);
        x_mov32_rr(c, X_RCX, X_RAX);
        x_shr32_ri(c, X_RCX, 8);
        x_cmp32_ri(c, X_RCX, OP_return);
        x_jcc(c, X_CC_NE, try_jit_getter);
        x_and32_ri(c, X_RAX, 0xff);
        x_sub32_ri(c, X_RAX, OP_get_var_ref0);
        x_cmp32_ri(c, X_RAX, 3);
        x_jcc(c, X_CC_A, try_jit_getter);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, closure_var_count));
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_AE, try_jit_getter);
        x_mov_rm(c, X_R9, X_R10, offsetof(JSObject, u.func.var_refs));
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_R9, X_RAX);
        x_mov_rm(c, X_R9, X_R9, 0);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);

        /* B2: Delegate compiled FAST_CALL JS getter to shared getter_call_stub */
        tb_bind(c, try_jit_getter);
        x_jmp_stub(c, jrt, gcall_stub);

        tb_bind(c, ret_undef_g);
        x_mov_ri32(c, X_RAX, 0);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
        x_ret(c);
    }

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ic_way_ext_stub");
    tb_free(&buf);
    jrt->ic_way_ext_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Shared Pure-ASM Polymorphic + Runtime-Megamorphic Get Dispatcher:
 * Called ONLY when primary.shape != R10 or primary.kind != JS_IC_OWN!
 * Keeps monomorphic OWN path branchless & shrinks inline IC footprint by ~45%!
 * Inputs: R8 = receiver, R10 = receiver->shape, R11 = JSPropertyICSite*, ECX = atom, R12 = ctx
 * Outputs: RAX:RDX = dup'd JSValue on hit, or EDX = TJIT_MEGA_MISS_TAG on miss */
static __maybe_unused uint8_t *tjit_ensure_ic_poly_mega_get_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ic_poly_mega_get_stub)
        return jrt->ic_poly_mega_get_stub;
    uint8_t *ext_stub = tjit_ensure_ic_way_ext_stub(jrt);
    uint8_t *mg_stub = tjit_ensure_mega_get_stub(jrt);
    if (!ext_stub || !mg_stub)
        return NULL;

    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    _Static_assert(
        sizeof(JSPropertyICWay) == 40 && offsetof(JSPropertyICWay, slot) == 8 &&
            offsetof(JSPropertyICWay, kind) == 12 && offsetof(JSPropertyICWay, holder) == 16 &&
            offsetof(JSPropertyICWay, epoch) == 24 && offsetof(JSPropertyICWay, transition) == 32,
        "JSPropertyICWay layout invariant for Q1 MRU swap");
    int32_t sec_lp = tb_new_label(c);
    int32_t sec_hit = tb_new_label(c);
    int32_t sec_hit0 = tb_new_label(c);
    int32_t sec_hit1 = tb_new_label(c);
    int32_t sec_hit2 = tb_new_label(c);
    int32_t mru_chk = tb_new_label(c);
    int32_t mru_same_k = tb_new_label(c);
    int32_t way_non_own = tb_new_label(c);
    int32_t way_chk_unset = tb_new_label(c);
    int32_t go_ext = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);
    int32_t fast_mega = tb_new_label(c);
    int32_t chk_unhashed_mega = tb_new_label(c);
    int32_t do_mega = tb_new_label(c);
    int32_t probe_sec_ways = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_R9, X_RCX); /* R9d = atom across all paths */
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_NE, fast_mega);
    /* 1. Did primary.shape match (handles OWN if inline checked PROTO, plus PROTO/UNSET/GETTER)? */
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_E, sec_hit);

    /* 2. P3: Unroll secondary[0..2] with zero extra branches for 2..4-way sites, then probe O(1) homomorphic
     * own slot in RDI (preserving RSI = after_pc!) before 5..16-way sec_lp (dead 175B PM4 removed)! */
    int32_t chk_c01_mega = tb_new_label(c);
    x_mov_rr(c, X_RAX,
             X_R11); /* RAX preserves JSPropertyICSite* across secondary probe & unhashed mega! */
    x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_LE, chk_c01_mega);
    x_movzx16_rm(c, X_RDI, X_R11, TJIT_IC_HOMO_HINT_OFF);
    x_mov_rm(c, X_R11, X_R11, offsetof(JSPropertyICSite, secondary));
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, chk_unhashed_mega);

    int32_t chk_homo_unh = tb_new_label(c);
    x_cmp64_mr(c, X_R11, 0, X_R10);
    x_jcc(c, X_CC_E, sec_hit0);
    x_cmp32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_E, chk_homo_unh);

    x_cmp64_mr(c, X_R11, (int32_t)sizeof(JSPropertyICWay), X_R10);
    x_jcc(c, X_CC_E, sec_hit1);
    x_cmp32_ri(c, X_RCX, 2);
    x_jcc(c, X_CC_E, chk_homo_unh);

    x_cmp64_mr(c, X_R11, (int32_t)(2 * sizeof(JSPropertyICWay)), X_R10);
    x_jcc(c, X_CC_E, sec_hit2);
    x_sub32_ri(c, X_RCX, 3);
    x_jcc(c, X_CC_E, chk_homo_unh);
    x_add64_ri(c, X_R11, (int32_t)(3 * sizeof(JSPropertyICWay)));
    x_jmp(c, probe_sec_ways);

    tb_bind(c, chk_homo_unh);
    x_xor32_rr(c, X_RCX, X_RCX);

    tb_bind(c, probe_sec_ways);
    {
        int32_t homo_skip = tb_new_label(c);
        x_sub32_ri(c, X_RDI, 1);
        x_cmp32_ri(c, X_RDI, 254);
        x_jcc(c, X_CC_AE, homo_skip);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, homo_skip);
        x_cmp32_rm(c, X_RDI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, homo_skip);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_add64_rr(c, X_RDX, X_R10);
        x_mov_rm_idx(c, X_RDX, X_RDX, X_RDI, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, homo_skip);
        x_shr64_ri(c, X_RDX, 32);
        x_cmp32_rr(c, X_RDX, X_R9);
        x_jcc(c, X_CC_NE, homo_skip);
        x_shl64_ri(c, X_RDI, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RCX, X_RDI);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);

        tb_bind(c, homo_skip);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, chk_unhashed_mega);
    }

    tb_bind(c, sec_lp);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, shape), X_R10);
    x_jcc(c, X_CC_E, sec_hit);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, sec_lp);
    x_jmp(c, chk_unhashed_mega);

    tb_bind(c, sec_hit0);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_jmp(c, mru_chk);

    tb_bind(c, sec_hit1);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_mov_ri32(c, X_RDX, 1 << 6);
    x_jmp(c, mru_chk);

    tb_bind(c, sec_hit2);
    x_add64_ri(c, X_R11, (int32_t)(2 * sizeof(JSPropertyICWay)));
    x_mov_ri32(c, X_RDX, 2 << 6);

    /* Q1: Hysteresis-guarded (streak >= 8) MRU swap of secondary[0..2] <-> primary when
     * (slot, kind, holder) match identically; preserves R8, R9d(atom), R10, RSI(after_pc), R12! */
    tb_bind(c, mru_chk);
    x_mov_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_cmp64_mr(c, X_RAX, offsetof(JSPropertyICWay, slot), X_RCX);
    x_jcc(c, X_CC_NE, sec_hit);
    x_mov_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, holder));
    x_cmp64_mr(c, X_RAX, offsetof(JSPropertyICWay, holder), X_RCX);
    x_jcc(c, X_CC_NE, sec_hit);
    x_movzx8_rm(c, X_RCX, X_RAX, TJIT_IC_MRU_STREAK_OFF);
    x_mov32_rr(c, X_RDI, X_RCX);
    x_and32_ri(c, X_RDI, 0xc0);
    x_cmp32_rr(c, X_RDI, X_RDX);
    x_jcc(c, X_CC_E, mru_same_k);
    x_or32_ri(c, X_RDX, 1);
    x_mov8_mr(c, X_RAX, TJIT_IC_MRU_STREAK_OFF, X_RDX);
    x_jmp(c, sec_hit);

    tb_bind(c, mru_same_k);
    x_add32_ri(c, X_RCX, 1);
    x_mov8_mr(c, X_RAX, TJIT_IC_MRU_STREAK_OFF, X_RCX);
    x_and32_ri(c, X_RCX, 0x3f);
    x_cmp32_ri(c, X_RCX, 8);
    x_jcc(c, X_CC_B, sec_hit);
    x_mov8_mi(c, X_RAX, TJIT_IC_MRU_STREAK_OFF, 0);
    {
        static const int32_t swap_offs[3] = {
            (int32_t)offsetof(JSPropertyICWay, shape),
            (int32_t)offsetof(JSPropertyICWay, epoch),
            (int32_t)offsetof(JSPropertyICWay, transition),
        };
        for (int sq = 0; sq < 3; sq++) {
            int32_t qoff = swap_offs[sq];
            x_mov_rm(c, X_RCX, X_RAX, qoff);
            x_mov_rm(c, X_RDX, X_R11, qoff);
            x_mov_mr(c, X_RAX, qoff, X_RDX);
            x_mov_mr(c, X_R11, qoff, X_RCX);
        }
    }
    x_mov_rr(c, X_R11, X_RAX);

    tb_bind(c, sec_hit);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, kind));
    x_cmp32_ri(c, X_RCX, JS_IC_OWN);
    x_jcc(c, X_CC_NE, way_non_own);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    /* G4-3 + P1 + P2: Inline JS_IC_PROTO & JS_IC_UNSET (admits non-index JS_CLASS_ARRAY + direct epoch_ptr load) */
    tb_bind(c, way_non_own);
    x_cmp32_ri(c, X_RCX, JS_IC_PROTO);
    x_jcc(c, X_CC_NE, way_chk_unset);
    {
        int32_t wp_exo_ok = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, wp_exo_ok);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        tb_bind(c, wp_exo_ok);
    }
    if (jrt->prop_ic_epoch_ptr) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
        x_mov_rm(c, X_RAX, X_RAX, 0);
    } else {
        x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_R9, offsetof(JSRuntime, property_ic_epoch));
    }
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICWay, holder));
    x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_ret(c);

    tb_bind(c, way_chk_unset);
    x_cmp32_ri(c, X_RCX, JS_IC_UNSET);
    x_jcc(c, X_CC_NE, go_ext);
    {
        int32_t wu_exo_ok = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, wu_exo_ok);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        tb_bind(c, wu_exo_ok);
    }
    if (jrt->prop_ic_epoch_ptr) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->prop_ic_epoch_ptr);
        x_mov_rm(c, X_RAX, X_RAX, 0);
    } else {
        x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_R9, offsetof(JSRuntime, property_ic_epoch));
    }
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, epoch), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_ri32(c, X_RAX, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    x_ret(c);

    tb_bind(c, go_ext);
    x_jmp_stub(c, jrt, ext_stub);

    tb_bind(c, chk_c01_mega);
    /* Probe O(1) homomorphic own-slot hint on count<=1 unhashed dictionary shapes before full mega_get_stub! */
    {
        int32_t c01_skip = tb_new_label(c);
        x_movzx16_rm(c, X_RDI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_sub32_ri(c, X_RDI, 1);
        x_cmp32_ri(c, X_RDI, 254);
        x_jcc(c, X_CC_AE, c01_skip);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, c01_skip);
        x_cmp32_rm(c, X_RDI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, c01_skip);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_add64_rr(c, X_RDX, X_R10);
        x_mov_rm_idx(c, X_RDX, X_RDX, X_RDI, 3, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_mov_rr(c, X_RCX, X_RDX);
        x_shr64_ri(c, X_RCX, 32);
        x_cmp32_rr(c, X_RCX, X_R9);
        x_jcc(c, X_CC_NE, c01_skip);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, c01_skip);
        x_shl64_ri(c, X_RDI, 4);
        x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RCX, X_RDI);
        x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);
        tb_bind(c, c01_skip);
        x_mov_rr(c, X_RAX, X_R11);
    }
    /* Unhashed dictionary shapes & exotic Array/TypedArray non-index properties cannot install in JSPropertyICSite -> delegate to mega_get_stub! */
    tb_bind(c, chk_unhashed_mega);
    x_mov_rr(c, X_R11, X_RAX); /* restore R11 = JSPropertyICSite* */
    {
        int32_t chk_ta_mega = tb_new_label(c);
        x_test8_mi(c, X_R10, offsetof(JSShape, is_hashed), 1);
        x_jcc(c, X_CC_NE, chk_ta_mega);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, do_mega);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, chk_ta_mega);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        x_jmp(c, do_mega);

        tb_bind(c, chk_ta_mega);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_E, miss_lbl);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_S, miss_lbl);
        x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, do_mega);
        x_sub32_ri(c, X_RAX, JS_CLASS_UINT8C_ARRAY);
        x_cmp32_ri(c, X_RAX, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_A, miss_lbl);
    }
    int32_t mg_tail_only = tb_new_label(c);
    int32_t mg_call_learn = tb_new_label(c);
    tb_bind(c, do_mega);
    x_mov32_rr(c, X_RCX, X_R9);
    x_jmp(c, mg_call_learn);

    tb_bind(c, fast_mega);
    {
        int32_t fm_go_mg = tb_new_label(c);
        x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_sub32_ri(c, X_RSI, 1);
        x_cmp32_ri(c, X_RSI, 254);
        x_jcc(c, X_CC_AE, fm_go_mg);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, fm_go_mg);
        x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, fm_go_mg);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, X_RDI, X_RDX);
        x_mov_rm_idx(c, X_RDX, X_RDI, X_RSI, 3, 0);
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_NE, fm_go_mg);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, miss_lbl);
        x_shl64_ri(c, X_RSI, 4);
        x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_RDI, X_RSI);
        x_load_jsval(c, X_RAX, X_RDX, X_RDI, 0);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, miss_lbl);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_ret(c);
        tb_bind(c, fm_go_mg);
    }
    /* One-shot learning/poisoning state machine (0 -> slot+1 -> 0xFFFF):
     * once poisoned (0xFFFF) or exotic, zero-frame tail-jump directly to mega_get_stub! */
    tb_bind(c, mg_call_learn);
    {
        int32_t lrn_poison = tb_new_label(c), lrn_done = tb_new_label(c),
                lrn_chk_eq = tb_new_label(c);
        x_cmp64_ri(c, X_R11, (int32_t)JS_IC_TAG_MAX);
        x_jcc(c, X_CC_BE, mg_tail_only);
        x_test32_ri(c, X_R11, 3);
        x_jcc(c, X_CC_NE, mg_tail_only);
        x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_cmp32_ri(c, X_RSI, 0xFFFF);
        x_jcc(c, X_CC_E, mg_tail_only);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, mg_tail_only);
        /* Entry RSP % 16 == 8 -> sub 24 makes RSP % 16 == 0 before call so mg_stub sees RSP % 16 == 8! */
        x_sub64_ri(c, X_RSP, 24);
        x_mov_mr(c, X_RSP, 0, X_R11);
        x_mov_mr(c, X_RSP, 8, X_R8);
        x_call_stub(c, jrt, mg_stub);
        x_mov_rm(c, X_R8, X_RSP, 8);
        x_mov_rm(c, X_RSI, X_RSP, 0);
        x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
        x_jcc(c, X_CC_E, lrn_done);
        x_shr32_ri(c, X_R11, 16);
        x_cmp32_ri(c, X_R11, (int32_t)TJIT_MEGA_KIND_PROTO);
        x_jcc(c, X_CC_AE, lrn_poison);
        x_cmp32_ri(c, X_RDI, 254);
        x_jcc(c, X_CC_AE, lrn_poison);
        x_add32_ri(c, X_RDI, 1);
        x_movzx16_rm(c, X_RCX, X_RSI, TJIT_IC_HOMO_HINT_OFF);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_NE, lrn_chk_eq);
        x_mov16_mr(c, X_RSI, TJIT_IC_HOMO_HINT_OFF, X_RDI);
        x_jmp(c, lrn_done);
        tb_bind(c, lrn_chk_eq);
        x_cmp32_rr(c, X_RCX, X_RDI);
        x_jcc(c, X_CC_E, lrn_done);
        tb_bind(c, lrn_poison);
        x_mov16_mi(c, X_RSI, TJIT_IC_HOMO_HINT_OFF, 0xFFFFu);
        tb_bind(c, lrn_done);
        x_add64_ri(c, X_RSP, 24);
        x_ret(c);
    }
    tb_bind(c, mg_tail_only);
    x_jmp_stub(c, jrt, mg_stub);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ic_poly_mega_get_stub");
    tb_free(&buf);
    jrt->ic_poly_mega_get_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

/* Shared Pure-ASM Polymorphic + Transition + Runtime-Megamorphic Put Dispatcher:
 * Inputs: R8 = receiver (rc > 1), R10 = receiver->shape, R11 = JSPropertyICSite*, ECX = atom, R12 = ctx, R13 = sp
 * Outputs: EAX = 0 (hit: stored, R8->rc--, R13 -= 32), EAX = 1 (miss -> slow) */
static __maybe_unused uint8_t *tjit_ensure_ic_poly_mega_put_stub(TJitRuntime *jrt)
{
/* A64_GUARD_IC_STUBS */
#ifdef __x86_64__
    if (jrt->ic_poly_mega_put_stub)
        return jrt->ic_poly_mega_put_stub;
    uint8_t *pt_stub = tjit_ensure_put_trans_stub(jrt);
    uint8_t *mp_stub = tjit_ensure_mega_put_stub(jrt);
    if (!pt_stub || !mp_stub)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t not_prim = tb_new_label(c);
    int32_t sec_lp = tb_new_label(c);
    int32_t sec_hit = tb_new_label(c);
    int32_t old_ok = tb_new_label(c);
    int32_t go_trans = tb_new_label(c);
    int32_t try_mega = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    size_t p_eo_off = 0, p_pr_off = 0;
    uint8_t p_eo_m = 0, p_pr_m = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        p_eo_off = _bf->obj_exotic_off;
        p_eo_m = _bf->obj_exotic_mask;
        p_pr_off = _bf->obj_proto_off;
        p_pr_m = _bf->obj_proto_mask;
    }
    const int32_t p_wr_mask =
        (int32_t)((uint32_t)(JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH) << 26);
    const int32_t p_wr_expect = (int32_t)((uint32_t)JS_PROP_WRITABLE << 26);
    int32_t fast_mega_put = tb_new_label(c), homo_put_store = tb_new_label(c);
    x_arch_entry(c);
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_NE, fast_mega_put);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_E, go_trans);

    tb_bind(c, not_prim);
    x_mov32_rr(c, X_R9, X_RCX);
    x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_E, miss_lbl);
    x_jcc(c, X_CC_L, try_mega);
    x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
    x_mov_rm(c, X_R11, X_R11, offsetof(JSPropertyICSite, secondary));
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, miss_lbl);
    {
        int32_t p_sec_go = tb_new_label(c);
        x_cmp32_ri(c, X_RCX, 3);
        x_jcc(c, X_CC_BE, p_sec_go);
        x_sub32_ri(c, X_RSI, 1);
        x_cmp32_ri(c, X_RSI, 254);
        x_jcc(c, X_CC_AE, p_sec_go);
        x_test8_mi(c, X_R8, (int32_t)p_eo_off, p_eo_m);
        x_jcc(c, X_CC_NE, p_sec_go);
        x_test8_mi(c, X_R8, (int32_t)p_pr_off, p_pr_m);
        x_jcc(c, X_CC_NE, p_sec_go);
        x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, p_sec_go);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, X_RDI, X_RDX);
        x_mov_rm_idx(c, X_RDX, X_RDI, X_RSI, 3, 0);
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_rr(c, X_RAX, X_R9);
        x_jcc(c, X_CC_NE, p_sec_go);
        x_and32_ri(c, X_RDX, p_wr_mask);
        x_cmp32_ri(c, X_RDX, p_wr_expect);
        x_jcc(c, X_CC_E, homo_put_store);
        tb_bind(c, p_sec_go);
    }

    tb_bind(c, sec_lp);
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICWay, shape), X_R10);
    x_jcc(c, X_CC_E, sec_hit);
    x_add64_ri(c, X_R11, (int32_t)sizeof(JSPropertyICWay));
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, sec_lp);
    x_jmp(c, miss_lbl);

    tb_bind(c, sec_hit);
    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICWay, kind), JS_IC_REPLACE);
    x_jcc(c, X_CC_NE, go_trans);
    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICWay, slot));
    x_shl64_ri(c, X_RCX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RCX);
    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, old_ok);
    x_cmp64_rr(c, X_RAX, X_R8);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, old_ok);
    x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 32);
    x_mov_ri32(c, X_RAX, 0);
    x_ret(c);

    tb_bind(c, go_trans);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)pt_stub);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, try_mega);
    x_test8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0xff);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rr(c, X_RCX, X_R9);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mp_stub);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, fast_mega_put);
    {
        int32_t fmp_go = tb_new_label(c);
        x_movzx16_rm(c, X_RSI, X_R11, TJIT_IC_HOMO_HINT_OFF);
        x_sub32_ri(c, X_RSI, 1);
        x_cmp32_ri(c, X_RSI, 254);
        x_jcc(c, X_CC_AE, fmp_go);
        x_test8_mi(c, X_R8, (int32_t)p_eo_off, p_eo_m);
        x_jcc(c, X_CC_NE, fmp_go);
        x_test8_mi(c, X_R8, (int32_t)p_pr_off, p_pr_m);
        x_jcc(c, X_CC_NE, fmp_go);
        x_cmp32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, fmp_go);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_lea(c, X_RDI, X_R10, (int32_t)offsetof(JSShape, hash_table) + 4);
        x_add64_rr(c, X_RDI, X_RDX);
        x_mov_rm_idx(c, X_RDX, X_RDI, X_RSI, 3, 0);
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, X_CC_NE, fmp_go);
        x_and32_ri(c, X_RDX, p_wr_mask);
        x_cmp32_ri(c, X_RDX, p_wr_expect);
        x_jcc(c, X_CC_NE, miss_lbl);
        tb_bind(c, homo_put_store);
        x_shl64_ri(c, X_RSI, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RSI);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, old_ok);
        x_cmp64_rr(c, X_RAX, X_R8);
        x_jcc(c, X_CC_E, miss_lbl);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jmp(c, old_ok);
        tb_bind(c, fmp_go);
    }
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mp_stub);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "ic_poly_mega_put_stub");
    tb_free(&buf);
    jrt->ic_poly_mega_put_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}
#endif

static inline int tjit_is_non_index_ascii8(const uint8_t *s, uint32_t len)
{
    if (len == 0 || s[0] < '0' || s[0] > '9')
        return 1;
    if (len > 10 || (s[0] == '0' && len > 1))
        return 1;
    for (uint32_t i = 1; i < len; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 1;
    }
    return 0;
}

static inline uint32_t tjit_get_obj_proto_min_plen(JSRuntime *rt, TJitRuntime *jrt,
                                                   JSObject *oproto)
{
    if (unlikely(!jrt || !oproto || !rt->property_ic_epoch))
        return 0u;
    if (likely(jrt->obj_proto_min_plen_epoch == rt->property_ic_epoch &&
               jrt->obj_proto_min_plen_ptr == (void *)oproto))
        return jrt->obj_proto_min_plen;
    if (unlikely(oproto->is_exotic || !oproto->shape || oproto->shape->proto != NULL))
        return 0u;
    JSShape *osh = oproto->shape;
    const JSShapeProperty *prs = get_shape_prop(osh);
    uint32_t pcnt = (uint32_t)osh->prop_count;
    uint32_t min_len = 255u;
    for (uint32_t i = 0; i < pcnt; i++) {
        JSAtom at = prs[i].atom;
        if (__JS_AtomIsTaggedInt(at)) {
            min_len = 0u;
            break;
        }
        if ((uint32_t)at >= (uint32_t)rt->atom_size) {
            min_len = 0u;
            break;
        }
        JSAtomStruct *ap = rt->atom_array[at];
        if (atom_is_free(ap))
            continue;
        if (ap->atom_type == JS_ATOM_TYPE_STRING) {
            uint32_t al = (uint32_t)ap->len;
            if (al < min_len)
                min_len = al;
        }
    }
    if (min_len == 255u)
        min_len = 64u;
    oproto->is_prototype = true;
    jrt->obj_proto_min_plen = min_len;
    jrt->obj_proto_min_plen_ptr = oproto;
    jrt->obj_proto_min_plen_epoch = rt->property_ic_epoch;
    return min_len;
}

static inline int tjit_try_get_obj_str_key(JSContext *ctx, JSObject *p, JSString *str,
                                           JSValue *out_val)
{
    if (unlikely(str->atom_type != 0 && str->atom_type != JS_ATOM_TYPE_STRING))
        return 0;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSShape *sh = p->shape;
    /* AD4b + AH3a + AJ4b: O(1) empty `{}` short-key fast miss & pointer-keyed istr_cache probe */
    JSObject *oproto_ic = JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT])
                              ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])
                              : NULL;
    if (sh->prop_count == 0 && !p->is_exotic && oproto_ic != NULL && sh->proto == oproto_ic &&
        (uint32_t)str->len < tjit_get_obj_proto_min_plen(rt, jrt, oproto_ic)) {
        *out_val = JS_UNDEFINED;
        return 1;
    }
    JSShape *istr_ksh = (sh->prop_count == 0 && oproto_ic != NULL && sh->proto == oproto_ic)
                            ? (JSShape *)((uintptr_t)oproto_ic | 1u)
                            : sh;
    if (likely(!p->is_exotic && str->atom_type == JS_ATOM_TYPE_STRING && jrt && jrt->istr_cache)) {
        uint32_t ii = (uint32_t)((((uintptr_t)istr_ksh >> 5) ^ ((uintptr_t)str >> 4)) &
                                 (TJIT_ISTR_CACHE_SIZE - 1u));
        const TJitIStrPropEntry *ie = &((const TJitIStrPropEntry *)jrt->istr_cache)[ii];
        if (likely(ie->shape == istr_ksh && ie->str == str && ie->atom < (uint32_t)rt->atom_size &&
                   rt->atom_array[ie->atom] == str)) {
            if (likely(ie->slot < (uint32_t)sh->prop_count)) {
                const JSShapeProperty *prs = &get_shape_prop(sh)[ie->slot];
                if (likely(prs->atom == (JSAtom)ie->atom && !(prs->flags & JS_PROP_TMASK))) {
                    JSValue v = p->prop[ie->slot].u.value;
                    if (likely(!JS_IsUninitialized(v))) {
                        *out_val = JS_DupValue(ctx, v);
                        return 1;
                    }
                }
            } else if (ie->slot == TJIT_ISTR_SLOT_UNSET && rt->property_ic_mega_epoch != 0 &&
                       ie->mega_epoch == rt->property_ic_mega_epoch) {
                *out_val = JS_UNDEFINED;
                return 1;
            }
        }
    }
    const uint8_t *sbytes = NULL;
    uint32_t slen = (uint32_t)str->len;
    int non_index = 0;
    uint32_t h = 0, sk_idx = 0;
    TJitStrKeyEntry *sk_tbl = NULL;
    if (likely(!p->is_exotic && !str->is_wide_char)) {
        sbytes = str8(str);
        non_index = tjit_is_non_index_ascii8(sbytes, slen);
        sk_tbl = jrt ? tjit_ensure_sk_cache(jrt) : NULL;
        if (likely(non_index && sk_tbl && slen <= 65535u)) {
            h = str->hash;
            if (!h) {
                h = hash_string(str, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK;
                str->hash = h;
            }
            sk_idx = (uint32_t)((((uintptr_t)sh >> 5) ^ h ^ (h >> 11)) & (TJIT_SK_CACHE_SIZE - 1u));
            TJitStrKeyEntry *se = &sk_tbl[sk_idx];
            if (likely(se->shape == sh && se->hash == h && se->len == (uint16_t)slen)) {
                int key_eq = 0;
                if (likely(se->has_inline_key)) {
                    key_eq = (slen == 0) || (memcmp(se->key_bytes, sbytes, slen) == 0);
                } else if (se->atom != 0 && se->atom < (uint32_t)rt->atom_size) {
                    JSAtomStruct *ap = rt->atom_array[se->atom];
                    key_eq = !atom_is_free(ap) && ap->atom_type == JS_ATOM_TYPE_STRING &&
                             !ap->is_wide_char && (uint32_t)ap->len == slen &&
                             (ap == str || memcmp(str8(ap), sbytes, slen) == 0);
                }
                if (likely(key_eq)) {
                    if (se->slot < (uint32_t)sh->prop_count) {
                        JSShapeProperty *prs = &get_shape_prop(sh)[se->slot];
                        if (likely(prs->atom == (JSAtom)se->atom &&
                                   !(prs->flags & JS_PROP_TMASK))) {
                            JSValue v = p->prop[se->slot].u.value;
                            if (likely(!JS_IsUninitialized(v))) {
                                *out_val = JS_DupValue(ctx, v);
                                return 1;
                            }
                        }
                    } else if (se->slot == UINT32_MAX && se->epoch == rt->property_ic_epoch &&
                               se->epoch != 0 && (uint32_t)sh->prop_count == se->neg_prop_cnt &&
                               (uint32_t)sh->deleted_prop_count == se->neg_del_cnt) {
                        *out_val = JS_UNDEFINED;
                        return 1;
                    } else if ((se->slot & 0x80000000u) != 0u && se->slot != UINT32_MAX &&
                               se->epoch == rt->property_ic_mega_epoch && se->epoch != 0) {
                        JSObject *holder =
                            (JSObject *)(uintptr_t)(((uint64_t)se->neg_del_cnt << 32) |
                                                    (uint64_t)se->neg_prop_cnt);
                        uint32_t pslot = se->slot & 0x7fffffffu;
                        if (likely(holder && pslot < (uint32_t)holder->shape->prop_count)) {
                            JSValue v = holder->prop[pslot].u.value;
                            if (likely(!JS_IsUninitialized(v))) {
                                *out_val = JS_DupValue(ctx, v);
                                return 1;
                            }
                        }
                    }
                }
            }
        }
    }
    bool may_num = false;
    JSAtom atom = js_find_existing_string_atom(rt, str, &may_num);
    if (may_num) {
        if (atom == JS_ATOM_NULL && !str->is_wide_char && slen >= 1u && slen <= 9u) {
            const uint8_t *nb = sbytes ? sbytes : str8(str);
            uint32_t c0 = (uint32_t)nb[0] - (uint32_t)'0';
            if (c0 <= 9u && (slen == 1u || c0 != 0u)) {
                uint32_t pidx = c0, ok_d = 1u;
                for (uint32_t k = 1u; k < slen; k++) {
                    uint32_t d = (uint32_t)nb[k] - (uint32_t)'0';
                    if (d > 9u) {
                        ok_d = 0u;
                        break;
                    }
                    pidx = pidx * 10u + d;
                }
                if (ok_d && pidx <= JS_ATOM_MAX_INT)
                    atom = __JS_AtomFromUInt32(pidx);
            }
        }
        if (atom != JS_ATOM_NULL) {
            if (p->class_id != JS_CLASS_BIG_INT64_ARRAY &&
                p->class_id != JS_CLASS_BIG_UINT64_ARRAY &&
                js_get_fast_array_element(ctx, p, __JS_AtomToUInt32(atom), out_val)) {
                return 1;
            }
            if (p->class_id == JS_CLASS_ARRAY && !p->fast_array) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, p, atom);
                if (prs && !(prs->flags & JS_PROP_TMASK) && !JS_IsUninitialized(pr->u.value)) {
                    *out_val = JS_DupValue(ctx, pr->u.value);
                    return 1;
                }
                return 0;
            }
            if (!p->is_exotic) {
                unsigned nd = 0;
                for (JSObject *cur = p; cur; cur = cur->shape->proto) {
                    if (unlikely(cur->is_exotic || ++nd > 32u))
                        return 0;
                    JSProperty *pr = NULL;
                    JSShapeProperty *prs = find_own_property(&pr, cur, atom);
                    if (prs) {
                        if (likely(!(prs->flags & JS_PROP_TMASK) &&
                                   !JS_IsUninitialized(pr->u.value))) {
                            *out_val = JS_DupValue(ctx, pr->u.value);
                            return 1;
                        }
                        return 0;
                    }
                }
                *out_val = JS_UNDEFINED;
                return 1;
            }
        }
        return 0;
    }
    if (unlikely(p->is_exotic || __JS_AtomIsTaggedInt(atom)))
        return 0;
    int can_cache = non_index && !str->is_wide_char && sk_tbl && slen <= 65535u && !rt->in_free &&
                    rt->gc_phase == JS_GC_PHASE_NONE && !rt->malloc_state.malloc_limit;
    if (atom == JS_ATOM_NULL) {
        int can_neg = can_cache && slen <= TJIT_SK_INLINE_MAX && rt->property_ic_epoch != 0;
        unsigned depth = 0;
        for (JSObject *cur = p; cur; cur = cur->shape->proto) {
            if (cur != p) {
                if (unlikely(cur->is_exotic || rt->class_array[cur->class_id].finalizer != NULL ||
                             ++depth > 32u))
                    can_neg = 0;
                else if (can_neg)
                    cur->is_prototype = true;
            }
            if (unlikely(cur->is_exotic && cur->class_id != JS_CLASS_ARRAY))
                return 0;
        }
        if (can_neg && (sh->is_hashed & 1u)) {
            TJitStrKeyEntry *se = &sk_tbl[sk_idx];
            JSShape *old_ps = se->pinned_shape;
            se->shape = sh;
            se->pinned_shape = js_dup_shape(sh);
            se->epoch = rt->property_ic_epoch;
            se->hash = h;
            se->atom =
                (sh->prop_count > 0) ? (uint32_t)get_shape_prop(sh)[sh->prop_count - 1].atom : 0u;
            se->slot = UINT32_MAX;
            se->len = (uint16_t)slen;
            se->has_inline_key = 1;
            se->neg_prop_cnt = (uint32_t)sh->prop_count;
            se->neg_del_cnt = (uint32_t)sh->deleted_prop_count;
            if (slen > 0)
                memcpy(se->key_bytes, sbytes, slen);
            if (old_ps)
                js_free_shape(rt, old_ps);
        }
        *out_val = JS_UNDEFINED;
        return 1;
    }
    int can_neg = can_cache && rt->property_ic_epoch != 0;
    unsigned depth = 0;
    for (JSObject *cur = p; cur; cur = cur->shape->proto) {
        if (cur != p) {
            if (unlikely(cur->is_exotic || rt->class_array[cur->class_id].finalizer != NULL ||
                         ++depth > 32u))
                can_neg = 0;
            else if (can_neg)
                cur->is_prototype = true;
        }
        JSProperty *pr = NULL;
        JSShapeProperty *prs = find_own_property(&pr, cur, atom);
        if (prs) {
            if (likely(!(prs->flags & JS_PROP_TMASK) && !JS_IsUninitialized(pr->u.value))) {
                if (can_cache && cur == p) {
                    uint32_t oslot = (uint32_t)(pr - p->prop);
                    if (str->atom_type == JS_ATOM_TYPE_STRING && jrt) {
                        TJitIStrPropEntry *ic_tbl = tjit_ensure_istr_cache(jrt);
                        if (ic_tbl) {
                            uint32_t ii =
                                (uint32_t)((((uintptr_t)sh >> 5) ^ ((uintptr_t)str >> 4)) &
                                           (TJIT_ISTR_CACHE_SIZE - 1u));
                            ic_tbl[ii].shape = sh;
                            ic_tbl[ii].str = str;
                            ic_tbl[ii].atom = (uint32_t)atom;
                            ic_tbl[ii].slot = oslot;
                            ic_tbl[ii].hash_mask = (uint32_t)sh->prop_hash_mask;
                        }
                    }
                    TJitStrKeyEntry *se = &sk_tbl[sk_idx];
                    JSShape *old_ps = se->pinned_shape;
                    se->shape = sh;
                    se->pinned_shape = NULL;
                    se->epoch = 0;
                    se->hash = h;
                    se->atom = (uint32_t)atom;
                    se->slot = oslot;
                    se->len = (uint16_t)slen;
                    se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
                    if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
                        memcpy(se->key_bytes, sbytes, slen);
                    if (old_ps)
                        js_free_shape(rt, old_ps);
                } else if (can_neg && cur != p && (sh->is_hashed & 1) &&
                           rt->property_ic_mega_epoch != 0) {
                    uint32_t pslot = (uint32_t)(pr - cur->prop);
                    tjit_mega_cache_fill(ctx, sh, (uint32_t)atom, cur, pslot);
                    if (pslot < 0x7ffffffeu) {
                        TJitStrKeyEntry *se = &sk_tbl[sk_idx];
                        JSShape *old_ps = se->pinned_shape;
                        uintptr_t hp = (uintptr_t)cur;
                        se->shape = sh;
                        se->pinned_shape = js_dup_shape(sh);
                        se->epoch = rt->property_ic_mega_epoch;
                        se->hash = h;
                        se->atom = (uint32_t)atom;
                        se->slot = 0x80000000u | pslot;
                        se->len = (uint16_t)slen;
                        se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
                        se->neg_prop_cnt = (uint32_t)(hp & 0xffffffffu);
                        se->neg_del_cnt = (uint32_t)((uint64_t)hp >> 32);
                        if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
                            memcpy(se->key_bytes, sbytes, slen);
                        if (old_ps)
                            js_free_shape(rt, old_ps);
                    }
                }
                *out_val = JS_DupValue(ctx, pr->u.value);
                return 1;
            }
            return 0;
        }
        if (unlikely(cur->is_exotic && cur->class_id != JS_CLASS_ARRAY))
            return 0;
    }
    if (can_neg) {
        int norm_empty_oproto =
            (sh->prop_count == 0 && oproto_ic != NULL && sh->proto == oproto_ic &&
             !oproto_ic->is_exotic && oproto_ic->shape != NULL && oproto_ic->shape->proto == NULL);
        int can_istr_unset = ((sh->is_hashed & 1) != 0) || norm_empty_oproto;
        if (str->atom_type == JS_ATOM_TYPE_STRING && can_istr_unset && jrt) {
            (void)tjit_ensure_mega_cache(jrt);
            tjit_mega_cache_fill(ctx, sh, (uint32_t)atom, NULL, 0);
            if (rt->property_ic_mega_epoch != 0 &&
                (((sh->is_hashed & JS_IC_MEGA_CACHED) && !(sh->is_hashed & JS_IC_PROTO_WEAK)) ||
                 (istr_ksh != sh && oproto_ic != NULL && oproto_ic->is_prototype))) {
                TJitIStrPropEntry *ic_tbl = tjit_ensure_istr_cache(jrt);
                if (ic_tbl) {
                    uint32_t ii = (uint32_t)((((uintptr_t)istr_ksh >> 5) ^ ((uintptr_t)str >> 4)) &
                                             (TJIT_ISTR_CACHE_SIZE - 1u));
                    ic_tbl[ii].shape = istr_ksh;
                    ic_tbl[ii].str = str;
                    ic_tbl[ii].atom = (uint32_t)atom;
                    ic_tbl[ii].slot = TJIT_ISTR_SLOT_UNSET;
                    ic_tbl[ii].mega_epoch = rt->property_ic_mega_epoch;
                }
            }
        }
        TJitStrKeyEntry *se = &sk_tbl[sk_idx];
        JSShape *old_ps = se->pinned_shape;
        se->shape = sh;
        se->pinned_shape = sh->is_hashed ? js_dup_shape(sh) : NULL;
        se->epoch = rt->property_ic_epoch;
        se->hash = h;
        se->atom =
            (sh->prop_count > 0) ? (uint32_t)get_shape_prop(sh)[sh->prop_count - 1].atom : 0u;
        se->slot = UINT32_MAX;
        se->len = (uint16_t)slen;
        se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
        se->neg_prop_cnt = (uint32_t)sh->prop_count;
        se->neg_del_cnt = (uint32_t)sh->deleted_prop_count;
        if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
            memcpy(se->key_bytes, sbytes, slen);
        if (old_ps)
            js_free_shape(rt, old_ps);
    }
    *out_val = JS_UNDEFINED;
    return 1;
}

static __maybe_unused int tjit_slow_get_array_el(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue obj = sp[-2];
    JSValue idx_val = sp[-1];
    if (JS_VALUE_GET_TAG(idx_val) == JS_TAG_SYMBOL && JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT) {
        JSRuntime *rt = ctx->rt;
        TJitRuntime *jrt = rt->tjit_rt;
        JSString *sym_s = JS_VALUE_GET_STRING(idx_val);
        JSObject *p0 = JS_VALUE_GET_OBJ(obj);
        JSShape *sh0 = p0->shape;
        JSShape *ksh0 = sh0;
        JSObject *oproto_sym = NULL;
        int norm_empty_oproto = 0;
        if (sh0 && sh0->prop_count == 0 && JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT])) {
            JSObject *oproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
            if (sh0->proto == oproto) {
                oproto_sym = oproto;
                ksh0 = (JSShape *)((uintptr_t)oproto | 1u);
                norm_empty_oproto =
                    (!oproto->is_exotic && oproto->shape && oproto->shape->proto == NULL);
            }
        }
        TJitIStrPropEntry *ic_tbl = (!p0->is_exotic && jrt) ? tjit_ensure_istr_cache(jrt) : NULL;
        JSAtom sym_atom = JS_ATOM_NULL;
        if (ic_tbl && sh0) {
            uint32_t iidx = (uint32_t)((((uintptr_t)ksh0 >> 5) ^ ((uintptr_t)sym_s >> 4)) &
                                       (TJIT_ISTR_CACHE_SIZE - 1u));
            TJitIStrPropEntry *ie = &ic_tbl[iidx];
            if (ie->str == sym_s && ie->atom < (uint32_t)rt->atom_size &&
                rt->atom_array[ie->atom] == (JSAtomStruct *)sym_s) {
                sym_atom = (JSAtom)ie->atom;
                if (ie->shape == ksh0) {
                    if (ie->slot < (uint32_t)sh0->prop_count) {
                        JSShapeProperty *prs = &get_shape_prop(sh0)[ie->slot];
                        if (likely(prs->atom == sym_atom && !(prs->flags & JS_PROP_TMASK) &&
                                   !JS_IsUninitialized(p0->prop[ie->slot].u.value))) {
                            JSValue res = js_dup(p0->prop[ie->slot].u.value);
                            tjit_dec_or_free_val(ctx, obj);
                            tjit_dec_or_free_val(ctx, idx_val);
                            sp[-2] = res;
                            st->sp = sp - 1;
                            return 0;
                        }
                    } else if (ie->slot == TJIT_ISTR_SLOT_UNSET &&
                               rt->property_ic_mega_epoch != 0 &&
                               ie->mega_epoch == rt->property_ic_mega_epoch) {
                        tjit_dec_or_free_val(ctx, obj);
                        tjit_dec_or_free_val(ctx, idx_val);
                        sp[-2] = JS_UNDEFINED;
                        st->sp = sp - 1;
                        return 0;
                    }
                }
            }
        }
        if (sym_atom == JS_ATOM_NULL) {
            if (likely(sym_s->atom_type == JS_ATOM_TYPE_SYMBOL))
                sym_atom = (JSAtom)sym_s->hash_next;
            else
                sym_atom = js_get_atom_index(rt, (JSAtomStruct *)sym_s);
        }
        JSObject *cur = p0;
        int hops = 0;
        while (cur && (!cur->is_exotic || cur->class_id == JS_CLASS_ARRAY) && hops < 6) {
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, cur, sym_atom);
            if (prs) {
                if (likely(!(prs->flags & JS_PROP_TMASK) && !JS_IsUninitialized(pr->u.value))) {
                    uint32_t fslot = (uint32_t)(pr - cur->prop);
                    if (hops == 0 && ic_tbl && sh0) {
                        uint32_t ni = (uint32_t)((((uintptr_t)sh0 >> 5) ^ ((uintptr_t)sym_s >> 4)) &
                                                 (TJIT_ISTR_CACHE_SIZE - 1u));
                        ic_tbl[ni].shape = sh0;
                        ic_tbl[ni].str = sym_s;
                        ic_tbl[ni].atom = (uint32_t)sym_atom;
                        ic_tbl[ni].slot = fslot;
                        ic_tbl[ni].hash_mask = (uint32_t)sh0->prop_hash_mask;
                    } else if (hops > 0 && (!p0->is_exotic || p0->class_id == JS_CLASS_ARRAY)) {
                        tjit_mega_cache_fill(ctx, sh0, (uint32_t)sym_atom, cur, fslot);
                    }
                    JSValue res = js_dup(pr->u.value);
                    tjit_dec_or_free_val(ctx, obj);
                    tjit_dec_or_free_val(ctx, idx_val);
                    sp[-2] = res;
                    st->sp = sp - 1;
                    return 0;
                }
                break;
            }
            cur = cur->shape ? cur->shape->proto : NULL;
            hops++;
        }
        if (cur == NULL) {
            if (!p0->is_exotic || p0->class_id == JS_CLASS_ARRAY) {
                if (jrt)
                    (void)tjit_ensure_mega_cache(jrt);
                tjit_mega_cache_fill(ctx, sh0, (uint32_t)sym_atom, NULL, 0);
            }
            if (ic_tbl && sh0 && !p0->is_exotic && rt->property_ic_mega_epoch != 0 &&
                ((norm_empty_oproto && oproto_sym && oproto_sym->is_prototype) ||
                 ((sh0->is_hashed & JS_IC_MEGA_CACHED) && !(sh0->is_hashed & JS_IC_PROTO_WEAK)))) {
                uint32_t ni = (uint32_t)((((uintptr_t)ksh0 >> 5) ^ ((uintptr_t)sym_s >> 4)) &
                                         (TJIT_ISTR_CACHE_SIZE - 1u));
                ic_tbl[ni].shape = ksh0;
                ic_tbl[ni].str = sym_s;
                ic_tbl[ni].atom = (uint32_t)sym_atom;
                ic_tbl[ni].slot = TJIT_ISTR_SLOT_UNSET;
                ic_tbl[ni].mega_epoch = rt->property_ic_mega_epoch;
            }
            tjit_dec_or_free_val(ctx, obj);
            tjit_dec_or_free_val(ctx, idx_val);
            sp[-2] = JS_UNDEFINED;
            st->sp = sp - 1;
            return 0;
        }
    } else if (JS_VALUE_GET_TAG(idx_val) == JS_TAG_SYMBOL) {
        JSAtom sym_atom = js_get_atom_index(ctx->rt, (JSAtomStruct *)JS_VALUE_GET_PTR(idx_val));
        JSValue pval;
        if (likely(tjit_try_fast_get_prim_proto_prop(ctx, obj, sym_atom, &pval))) {
            JS_FreeValue(ctx, obj);
            JS_FreeValue(ctx, idx_val);
            sp[-2] = pval;
            st->sp = sp - 1;
            return 0;
        }
    }
    if (JS_VALUE_GET_TAG(idx_val) == JS_TAG_SHORT_BIG_INT &&
        JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT) {
        int64_t bi = JS_VALUE_GET_SHORT_BIG_INT(idx_val);
        if ((uint64_t)bi <= JS_ATOM_MAX_INT) {
            JSValue tmp_sp[2] = {obj, idx_val};
            if (tjit_asm_str_key_at0(ctx, tmp_sp + 2) == 0) {
                sp[-2] = tmp_sp[0];
                st->sp = sp - 1;
                return 0;
            }
        }
    }
    if (likely(JS_VALUE_GET_TAG(idx_val) == JS_TAG_INT)) {
        uint32_t idx = (uint32_t)JS_VALUE_GET_INT(idx_val);
        int otag = JS_VALUE_GET_TAG(obj);
        if (otag == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(obj);
            if (p->fast_array) {
                if (likely((p->class_id == JS_CLASS_ARRAY || p->class_id == JS_CLASS_ARGUMENTS) &&
                           idx < (uint32_t)p->u.array.count)) {
                    JSValue res = js_dup(p->u.array.u.values[idx]);
                    tjit_dec_or_free_val(ctx, obj);
                    sp[-2] = res;
                    st->sp = sp - 1;
                    return 0;
                }
                if (likely(p->class_id == JS_CLASS_ARRAY && p->shape == ctx->array_shape &&
                           idx >= (uint32_t)p->u.array.count &&
                           tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                    tjit_dec_or_free_val(ctx, obj);
                    sp[-2] = JS_UNDEFINED;
                    st->sp = sp - 1;
                    return 0;
                }
            } else if ((p->class_id == JS_CLASS_ARRAY || p->class_id == JS_CLASS_OBJECT) &&
                       (p->shape->proto == NULL ||
                        tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
                JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
                if ((p->class_id == JS_CLASS_ARRAY && p->shape->proto == ap) ||
                    (p->class_id == JS_CLASS_OBJECT &&
                     (p->shape->proto == op || p->shape->proto == NULL))) {
                    if ((int32_t)idx >= 0) {
                        JSProperty *pr = NULL;
                        JSShapeProperty *prs = find_own_property(&pr, p, __JS_AtomFromUInt32(idx));
                        if (!prs) {
                            JS_FreeValue(ctx, obj);
                            sp[-2] = JS_UNDEFINED;
                            st->sp = sp - 1;
                            return 0;
                        }
                        if (likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                            JSValue eval = js_dup(pr->u.value);
                            JS_FreeValue(ctx, obj);
                            sp[-2] = eval;
                            st->sp = sp - 1;
                            return 0;
                        }
                    } else if ((int32_t)idx == -1 &&
                               !tjit_shape_has_int_like_atom(ctx->rt, p->shape)) {
                        JS_FreeValue(ctx, obj);
                        sp[-2] = JS_UNDEFINED;
                        st->sp = sp - 1;
                        return 0;
                    }
                }
            }
        } else if (otag == JS_TAG_STRING) {
            JSString *s = JS_VALUE_GET_STRING(obj);
            if (likely(idx < (uint32_t)s->len)) {
                JSValue val = tjit_new_char_fast(ctx, (uint32_t)string_get(s, (int)idx));
                JS_FreeValue(ctx, obj);
                sp[-2] = val;
                st->sp = sp - 1;
                if (unlikely(JS_IsException(val))) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                return 0;
            }
            if (likely(tjit_str_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                JS_FreeValue(ctx, obj);
                sp[-2] = JS_UNDEFINED;
                st->sp = sp - 1;
                return 0;
            }
        } else if (otag == JS_TAG_STRING_ROPE) {
            JSStringRope *r = JS_VALUE_GET_STRING_ROPE(obj);
            if (likely(idx < r->len)) {
                JSString *s;
                JSValue flat = JS_UNDEFINED;
                if (JS_VALUE_GET_TAG(r->right) == JS_TAG_STRING &&
                    JS_VALUE_GET_STRING(r->right)->len == 0 &&
                    JS_VALUE_GET_TAG(r->left) == JS_TAG_STRING) {
                    s = JS_VALUE_GET_STRING(r->left);
                } else {
                    flat = js_linearize_string_rope(ctx, obj);
                    if (unlikely(JS_IsException(flat))) {
                        tjit_ensure_leaf_sf_pc(st, 1);
                        return 1;
                    }
                    s = JS_VALUE_GET_STRING(flat);
                }
                JSValue val = tjit_new_char_fast(ctx, (uint32_t)string_get(s, (int)idx));
                if (!JS_IsUndefined(flat))
                    JS_FreeValue(ctx, flat);
                JS_FreeValue(ctx, obj);
                sp[-2] = val;
                st->sp = sp - 1;
                if (unlikely(JS_IsException(val))) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                return 0;
            }
            if (likely(tjit_str_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                JS_FreeValue(ctx, obj);
                sp[-2] = JS_UNDEFINED;
                st->sp = sp - 1;
                return 0;
            }
        } else if (otag == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(obj);
            if (likely(!p->fast_array && idx <= JS_ATOM_MAX_INT &&
                       (p->class_id == JS_CLASS_ARRAY || p->class_id == JS_CLASS_OBJECT))) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, p, __JS_AtomFromUInt32(idx));
                if (likely(prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                    JSValue val = JS_DupValue(ctx, pr->u.value);
                    JS_FreeValue(ctx, obj);
                    sp[-2] = val;
                    st->sp = sp - 1;
                    return 0;
                }
            }
        }
    }
    if (JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(idx_val) == JS_TAG_STRING) {
        JSObject *p_s = JS_VALUE_GET_OBJ(obj);
        JSString *str_i = JS_VALUE_GET_STRING(idx_val);
        if ((p_s->class_id == JS_CLASS_ARRAY || p_s->class_id == JS_CLASS_ARGUMENTS) &&
            !str_i->is_wide_char && str_i->len >= 1 && str_i->len <= 9) {
            const uint8_t *sb = str8(str_i);
            uint32_t c0 = (uint32_t)sb[0] - (uint32_t)'0';
            if (c0 <= 9u && (str_i->len == 1 || c0 != 0u)) {
                uint32_t pidx = c0, ok_num = 1u;
                for (uint32_t k = 1u; k < (uint32_t)str_i->len; k++) {
                    uint32_t d = (uint32_t)sb[k] - (uint32_t)'0';
                    if (d > 9u) {
                        ok_num = 0u;
                        break;
                    }
                    pidx = pidx * 10u + d;
                }
                if (likely(ok_num)) {
                    if (p_s->fast_array) {
                        if (likely(pidx < (uint32_t)p_s->u.array.count)) {
                            JSValue eval = JS_DupValue(ctx, p_s->u.array.u.values[pidx]);
                            JS_FreeValue(ctx, idx_val);
                            JS_FreeValue(ctx, obj);
                            sp[-2] = eval;
                            st->sp = sp - 1;
                            return 0;
                        }
                        if (p_s->shape == ctx->array_shape &&
                            tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt)) {
                            JS_FreeValue(ctx, idx_val);
                            JS_FreeValue(ctx, obj);
                            sp[-2] = JS_UNDEFINED;
                            st->sp = sp - 1;
                            return 0;
                        }
                    } else if (p_s->class_id == JS_CLASS_ARRAY) {
                        JSProperty *pr = NULL;
                        JSShapeProperty *prs =
                            find_own_property(&pr, p_s, __JS_AtomFromUInt32(pidx));
                        if (prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
                            JSValue eval = JS_DupValue(ctx, pr->u.value);
                            JS_FreeValue(ctx, idx_val);
                            JS_FreeValue(ctx, obj);
                            sp[-2] = eval;
                            st->sp = sp - 1;
                            return 0;
                        }
                    }
                }
            }
        }
        JSValue sval;
        if (likely(tjit_try_get_obj_str_key(ctx, p_s, str_i, &sval))) {
            JS_FreeValue(ctx, idx_val);
            JS_FreeValue(ctx, obj);
            sp[-2] = sval;
            st->sp = sp - 1;
            return 0;
        }
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue val = JS_GetPropertyValue(ctx, obj, idx_val);
    tjit_dec_or_free_val(ctx, obj);
    sp[-2] = val;
    st->sp = sp - 1;
    return JS_IsException(val) ? 1 : 0;
}

/* R3b + R4: Dual-ISA Zero-Slow-Exit Leaf Put Element/Key Helper + Pure-ASM String-Key Put Stub!
 * Called directly from put_el_tail_stub / str_key_put_stub with (ctx, sp) where:
 *   sp[-3] = obj (JS_TAG_OBJECT), sp[-2] = idx_val, sp[-1] = val
 * On return 0: store committed, sp[-3] & sp[-2] decref'd/freed, sp[-1] consumed (caller adjusts sp -= 3)!
 * On return 1: zero side effects (caller falls back to tjit_slow_put_array_el). */
static __maybe_unused int tjit_asm_put_el_fast(JSContext *ctx, JSValue *sp)
{
    JSValue obj = sp[-3];
    if (unlikely(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
        return 1;
    JSObject *p = JS_VALUE_GET_OBJ(obj);
    JSValue idx_val = sp[-2];
    JSValue val = sp[-1];
    int ktag = JS_VALUE_GET_TAG(idx_val);
    uint32_t parsed_idx = 0;
    int has_int_idx = 0;
    int free_idx_str = 0;

    if (ktag == JS_TAG_INT) {
        parsed_idx = (uint32_t)JS_VALUE_GET_INT(idx_val);
        has_int_idx = 1;
    } else if (ktag == JS_TAG_SHORT_BIG_INT) {
        int64_t bi = JS_VALUE_GET_SHORT_BIG_INT(idx_val);
        if ((uint64_t)bi <= JS_ATOM_MAX_INT) {
            parsed_idx = (uint32_t)bi;
            has_int_idx = 1;
        } else {
            return 1;
        }
    } else if (ktag == JS_TAG_STRING && p->class_id == JS_CLASS_ARRAY) {
        JSString *si = JS_VALUE_GET_STRING(idx_val);
        if (!si->is_wide_char && si->len >= 1 && si->len <= 9) {
            const uint8_t *sb = str8(si);
            uint32_t c0 = (uint32_t)sb[0] - (uint32_t)'0';
            if (c0 <= 9u && (si->len == 1 || c0 != 0u)) {
                uint32_t pidx = c0, ok_num = 1u;
                for (uint32_t k = 1u; k < (uint32_t)si->len; k++) {
                    uint32_t d = (uint32_t)sb[k] - (uint32_t)'0';
                    if (d > 9u) {
                        ok_num = 0u;
                        break;
                    }
                    pidx = pidx * 10u + d;
                }
                if (likely(ok_num)) {
                    parsed_idx = pidx;
                    has_int_idx = 1;
                    free_idx_str = 1;
                }
            }
        }
    }

    if (has_int_idx) {
        uint32_t idx = parsed_idx;
        if (p->class_id == JS_CLASS_ARRAY && p->fast_array) {
            if (idx < (uint32_t)p->u.array.count) {
                set_value(ctx, &p->u.array.u.values[idx], val);
                if (free_idx_str)
                    tjit_dec_or_free_val(ctx, idx_val);
                tjit_dec_or_free_val(ctx, obj);
                return 0;
            }
            if (p->extensible && !p->is_prototype && idx == (uint32_t)p->u.array.count &&
                ctx->std_array_prototype && ctx->class_proto &&
                JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_ARRAY]) == JS_TAG_OBJECT &&
                p->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
                p->shape == ctx->array_shape && idx < 0x7ffffff0u &&
                JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT) {
                uint32_t cur_len = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                if (idx <= cur_len && (get_shape_prop(p->shape)[0].flags & JS_PROP_WRITABLE)) {
                    if (idx >= (uint32_t)p->u.array.u1.size) {
                        uint32_t pre_cap = (cur_len > idx + 1u && cur_len <= 4096u)
                                               ? cur_len
                                               : (idx < 8u ? 8u : (idx + (idx >> 1) + 4u));
                        if (unlikely(expand_fast_array(ctx, p, pre_cap) < 0)) {
                            JS_FreeValue(ctx, ctx->rt->current_exception);
                            ctx->rt->current_exception = JS_NULL;
                            return 1;
                        }
                    }
                    if (likely(idx < (uint32_t)p->u.array.u1.size)) {
                        p->u.array.u.values[idx] = val;
                        p->u.array.count = idx + 1u;
                        if (idx == cur_len)
                            p->prop[0].u.value = js_int32((int32_t)(idx + 1u));
                        if (free_idx_str)
                            tjit_dec_or_free_val(ctx, idx_val);
                        tjit_dec_or_free_val(ctx, obj);
                        return 0;
                    }
                }
            }
            return 1;
        }
        if (likely(!p->fast_array && !p->is_prototype && idx <= JS_ATOM_MAX_INT &&
                   (p->class_id == JS_CLASS_OBJECT || p->class_id == JS_CLASS_ARRAY))) {
            JSAtom iatom = __JS_AtomFromUInt32(idx);
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, p, iatom);
            if (prs) {
                if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                           (JS_PROP_NORMAL | JS_PROP_WRITABLE))) {
                    set_value(ctx, &pr->u.value, val);
                    if (free_idx_str)
                        tjit_dec_or_free_val(ctx, idx_val);
                    tjit_dec_or_free_val(ctx, obj);
                    return 0;
                }
                return 1;
            }
            if (p->extensible && idx < 0x7FFFFFF0u &&
                (p->shape->proto == NULL || tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
                JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
                int is_arr = (p->class_id == JS_CLASS_ARRAY);
                if ((is_arr && p->shape->proto == ap &&
                     JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT &&
                     (get_shape_prop(p->shape)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                         JS_PROP_WRITABLE) ||
                    (!is_arr && (p->shape->proto == op || p->shape->proto == NULL))) {
                    if (JS_REF_COUNT(p->shape) != 1 || p->shape->is_hashed) {
                        if (unlikely(js_shape_prepare_update(ctx, p, NULL) < 0)) {
                            JS_FreeValue(ctx, ctx->rt->current_exception);
                            ctx->rt->current_exception = JS_NULL;
                            return 1;
                        }
                    }
                    if (unlikely(p->shape->prop_count >= p->shape->prop_size)) {
                        uint32_t grow = (uint32_t)p->shape->prop_count + 4u;
                        if (unlikely(resize_properties(ctx, &p->shape, p, grow) < 0)) {
                            JS_FreeValue(ctx, ctx->rt->current_exception);
                            ctx->rt->current_exception = JS_NULL;
                            return 1;
                        }
                    }
                    if (is_arr) {
                        uint32_t clen = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                        if (idx + 1u > clen)
                            p->prop[0].u.value = js_int32((int32_t)(idx + 1u));
                    }
                    JSProperty *npr = add_property(ctx, p, iatom, JS_PROP_C_W_E);
                    if (unlikely(!npr)) {
                        JS_FreeValue(ctx, ctx->rt->current_exception);
                        ctx->rt->current_exception = JS_NULL;
                        return 1;
                    }
                    npr->u.value = val;
                    if (free_idx_str)
                        tjit_dec_or_free_val(ctx, idx_val);
                    tjit_dec_or_free_val(ctx, obj);
                    return 0;
                }
            }
        }
        return 1;
    }

    if ((ktag == JS_TAG_STRING || ktag == JS_TAG_SYMBOL) && !p->is_exotic && !p->is_prototype) {
        int is_sym = (ktag == JS_TAG_SYMBOL);
        JSString *str = (JSString *)JS_VALUE_GET_PTR(idx_val);
        JSShape *sh = p->shape;
        JSRuntime *rt = ctx->rt;
        TJitRuntime *jrt = rt->tjit_rt;
        int is_interned = is_sym || (str->atom_type == JS_ATOM_TYPE_STRING);
        if (is_sym || (!str->is_wide_char &&
                       (str->atom_type == JS_ATOM_TYPE_STRING || str->atom_type == 0))) {
            const uint8_t *sbytes = is_sym ? NULL : str8(str);
            uint32_t slen = is_sym ? 0u : (uint32_t)str->len;
            int non_index = 1;
            if (!is_sym) {
                if (str->atom_type == JS_ATOM_TYPE_STRING) {
                    if (slen > 0 && (uint32_t)(sbytes[0] - (uint8_t)'0') <= 9u) {
                        uint32_t dn = 0;
                        if (is_num_string(&dn, str) && dn <= JS_ATOM_MAX_INT)
                            return 1;
                    }
                } else {
                    non_index = tjit_is_non_index_ascii8(sbytes, slen);
                    if (!non_index)
                        return 1;
                }
            }

            JSAtom atom = JS_ATOM_NULL;
            int owned_atom = 0;
            TJitIStrPropEntry *ic_tbl = jrt ? tjit_ensure_istr_cache(jrt) : NULL;

            /* Fast Path A: Interned JS_ATOM_TYPE_STRING / JS_TAG_SYMBOL -> O(1) istr_cache + mega_trans_cache! */
            if (is_interned) {
                if (ic_tbl) {
                    uint32_t iidx = (uint32_t)((((uintptr_t)sh >> 5) ^ ((uintptr_t)str >> 4)) &
                                               (TJIT_ISTR_CACHE_SIZE - 1u));
                    TJitIStrPropEntry *ie = &ic_tbl[iidx];
                    if (ie->str == str && ie->atom < (uint32_t)rt->atom_size &&
                        rt->atom_array[ie->atom] == (JSAtomStruct *)str) {
                        atom = (JSAtom)ie->atom;
                        if (ie->shape == sh && ie->slot < (uint32_t)sh->prop_count) {
                            JSShapeProperty *prs = &get_shape_prop(sh)[ie->slot];
                            if (likely(prs->atom == atom &&
                                       (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE |
                                                      JS_PROP_LENGTH)) == JS_PROP_WRITABLE)) {
                                set_value(ctx, &p->prop[ie->slot].u.value, val);
                                tjit_dec_or_free_val(ctx, idx_val);
                                tjit_dec_or_free_val(ctx, obj);
                                return 0;
                            }
                        }
                    }
                }
                if (atom == JS_ATOM_NULL)
                    atom = js_get_atom_index(rt, str);
            }

            uint32_t h = 0, sk_idx = 0;
            TJitStrKeyEntry *sk_tbl = (!atom && jrt) ? tjit_ensure_sk_cache(jrt) : NULL;
            if (sk_tbl) {
                h = str->hash;
                if (!h) {
                    h = hash_string8(sbytes, slen, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK;
                    str->hash = h;
                }
                sk_idx =
                    (uint32_t)((((uintptr_t)sh >> 5) ^ h ^ (h >> 11)) & (TJIT_SK_CACHE_SIZE - 1u));
                TJitStrKeyEntry *se = &sk_tbl[sk_idx];
                if (se->shape == sh && se->hash == h && se->len == slen && se->has_inline_key &&
                    (slen == 0 || memcmp(se->key_bytes, sbytes, slen) == 0)) {
                    if (se->slot < (uint32_t)sh->prop_count) {
                        JSShapeProperty *prs = &get_shape_prop(sh)[se->slot];
                        if (likely(prs->atom == (JSAtom)se->atom &&
                                   (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE |
                                                  JS_PROP_LENGTH)) == JS_PROP_WRITABLE)) {
                            set_value(ctx, &p->prop[se->slot].u.value, val);
                            tjit_dec_or_free_val(ctx, idx_val);
                            tjit_dec_or_free_val(ctx, obj);
                            return 0;
                        }
                    } else if (se->slot == 0xFFFFFFFFu && se->atom > 0u &&
                               se->atom < (uint32_t)rt->atom_size) {
                        /* AK2b: ABA-verified non-atom string key -> JSAtom resolution for O(1) mega_trans_cache hit! */
                        JSAtomStruct *ap = rt->atom_array[se->atom];
                        if (likely(ap != NULL && !atom_is_free(ap) &&
                                   ap->atom_type == JS_ATOM_TYPE_STRING && !ap->is_wide_char &&
                                   ap->len == slen &&
                                   (slen == 0 || memcmp(str8(ap), sbytes, slen) == 0))) {
                            atom = (JSAtom)se->atom;
                        }
                    }
                }
            }

            /* O(1) Mega Transition Cache Probe BEFORE find_own_property / js_ic_can_transition / find_hashed_shape_prop! */
            if (atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom) && p->extensible &&
                (sh->is_hashed & 1u) && !sh->deleted_prop_count && jrt && jrt->mega_trans_cache &&
                rt->property_ic_epoch != 0) {
                TJitMegaTransEntry *mtc = (TJitMegaTransEntry *)jrt->mega_trans_cache;
                uint32_t tidx = (uint32_t)((((uintptr_t)sh >> 5) ^ ((uint32_t)atom * 0x9e3779b1u)) &
                                           (TJIT_MEGA_TRANS_SIZE - 1u));
                TJitMegaTransEntry *te = &mtc[tidx];
                if (likely(te->old_shape == (void *)sh && te->atom == (uint32_t)atom &&
                           te->epoch == rt->property_ic_epoch)) {
                    JSShape *new_sh = (JSShape *)te->new_shape;
                    int alloc_ok = 1;
                    if (te->new_size > (uint32_t)sh->prop_size) {
                        size_t need = (size_t)te->new_size * sizeof(p->prop[0]);
                        if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                            JSProperty *props = tjit_realloc_obj_prop(ctx, p, need);
                            if (unlikely(!props)) {
                                JS_FreeValue(ctx, rt->current_exception);
                                rt->current_exception = JS_NULL;
                                alloc_ok = 0;
                            } else {
                                p->prop = props;
                            }
                        }
                    }
                    if (likely(alloc_ok)) {
                        uint32_t nslot = te->slot;
                        p->shape = js_dup_shape(new_sh);
                        p->prop[nslot].u.value = val;
                        js_free_shape(rt, sh);
                        if (ic_tbl && is_interned) {
                            uint32_t oi =
                                (uint32_t)((((uintptr_t)sh >> 5) ^ ((uintptr_t)str >> 4)) &
                                           (TJIT_ISTR_CACHE_SIZE - 1u));
                            ic_tbl[oi].shape = sh;
                            ic_tbl[oi].str = str;
                            ic_tbl[oi].atom = (uint32_t)atom;
                            ic_tbl[oi].slot = 0xFFFFFFFFu;
                            ic_tbl[oi].hash_mask = (uint32_t)sh->prop_hash_mask;
                        }
                        tjit_dec_or_free_val(ctx, idx_val);
                        tjit_dec_or_free_val(ctx, obj);
                        return 0;
                    }
                }
            }

            bool may_num = false;
            if (atom == JS_ATOM_NULL) {
                atom = js_find_existing_string_atom(rt, str, &may_num);
                if (may_num && atom != JS_ATOM_NULL) {
                    JSProperty *npr = NULL;
                    JSShapeProperty *nprs = find_own_property(&npr, p, atom);
                    if (nprs && (nprs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE |
                                                JS_PROP_LENGTH)) == JS_PROP_WRITABLE) {
                        set_value(ctx, &npr->u.value, val);
                        tjit_dec_or_free_val(ctx, idx_val);
                        tjit_dec_or_free_val(ctx, obj);
                        return 0;
                    }
                    return 1;
                }
                if (atom == JS_ATOM_NULL && non_index && !may_num) {
                    if (!p->extensible || sh->deleted_prop_count)
                        return 1;
                    atom =
                        __JS_NewAtomInit(rt, (const char *)sbytes, (int)slen, JS_ATOM_TYPE_STRING);
                    if (unlikely(atom == JS_ATOM_NULL))
                        return 1;
                    owned_atom = 1;
                }
            }

            if (likely(!may_num && atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom))) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, p, atom);
                if (prs) {
                    if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                               JS_PROP_WRITABLE)) {
                        uint32_t slot = (uint32_t)(pr - p->prop);
                        if (ic_tbl && is_interned) {
                            uint32_t ni =
                                (uint32_t)((((uintptr_t)sh >> 5) ^ ((uintptr_t)str >> 4)) &
                                           (TJIT_ISTR_CACHE_SIZE - 1u));
                            ic_tbl[ni].shape = sh;
                            ic_tbl[ni].str = str;
                            ic_tbl[ni].atom = (uint32_t)atom;
                            ic_tbl[ni].slot = slot;
                            ic_tbl[ni].hash_mask = (uint32_t)sh->prop_hash_mask;
                        } else if (!is_sym && sk_tbl && slen <= 65535u && !rt->in_free &&
                                   rt->gc_phase == JS_GC_PHASE_NONE &&
                                   !rt->malloc_state.malloc_limit) {
                            TJitStrKeyEntry *se = &sk_tbl[sk_idx];
                            JSShape *old_ps = se->pinned_shape;
                            se->shape = sh;
                            se->pinned_shape = NULL;
                            se->epoch = 0;
                            se->hash = h;
                            se->atom = (uint32_t)atom;
                            se->slot = slot;
                            se->len = (uint16_t)slen;
                            se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
                            if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
                                memcpy(se->key_bytes, sbytes, slen);
                            if (old_ps)
                                js_free_shape(rt, old_ps);
                        }
                        if (owned_atom)
                            JS_FreeAtom(ctx, atom);
                        set_value(ctx, &pr->u.value, val);
                        tjit_dec_or_free_val(ctx, idx_val);
                        tjit_dec_or_free_val(ctx, obj);
                        return 0;
                    }
                } else if ((sh->is_hashed & 1u) && p->extensible && !sh->deleted_prop_count &&
                           js_ic_can_transition(ctx, p, atom)) {
                    /* Re-check mega_trans_cache in case atom came from js_find_existing_string_atom! */
                    JSShape *new_sh = NULL;
                    int hit_mtc = 0;
                    if (jrt && jrt->mega_trans_cache && rt->property_ic_epoch != 0) {
                        TJitMegaTransEntry *mtc = (TJitMegaTransEntry *)jrt->mega_trans_cache;
                        uint32_t tidx =
                            (uint32_t)((((uintptr_t)sh >> 5) ^ ((uint32_t)atom * 0x9e3779b1u)) &
                                       (TJIT_MEGA_TRANS_SIZE - 1u));
                        TJitMegaTransEntry *te = &mtc[tidx];
                        if (te->old_shape == (void *)sh && te->atom == (uint32_t)atom &&
                            te->epoch == rt->property_ic_epoch) {
                            new_sh = (JSShape *)te->new_shape;
                            hit_mtc = 1;
                        }
                    }
                    if (!new_sh)
                        new_sh = find_hashed_shape_prop(rt, sh, atom, JS_PROP_C_W_E);
                    if (likely(new_sh && new_sh->prop_count == sh->prop_count + 1)) {
                        int alloc_ok = 1;
                        if (new_sh->prop_size != sh->prop_size) {
                            size_t need = (size_t)new_sh->prop_size * sizeof(p->prop[0]);
                            if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                                JSProperty *props = tjit_realloc_obj_prop(ctx, p, need);
                                if (unlikely(!props)) {
                                    JS_FreeValue(ctx, rt->current_exception);
                                    rt->current_exception = JS_NULL;
                                    alloc_ok = 0;
                                } else {
                                    p->prop = props;
                                }
                            }
                        }
                        if (likely(alloc_ok)) {
                            uint32_t new_slot = (uint32_t)sh->prop_count;
                            if (!hit_mtc)
                                tjit_record_mega_trans(rt, jrt, sh, new_sh, (uint32_t)atom);
                            sk_tbl = jrt ? (TJitStrKeyEntry *)jrt->sk_cache : NULL;
                            if (ic_tbl && str->atom_type == JS_ATOM_TYPE_STRING) {
                                uint32_t oi =
                                    (uint32_t)((((uintptr_t)sh >> 5) ^ ((uintptr_t)str >> 4)) &
                                               (TJIT_ISTR_CACHE_SIZE - 1u));
                                ic_tbl[oi].shape = sh;
                                ic_tbl[oi].str = str;
                                ic_tbl[oi].atom = (uint32_t)atom;
                                ic_tbl[oi].slot = 0xFFFFFFFFu;
                                ic_tbl[oi].hash_mask = (uint32_t)sh->prop_hash_mask;
                            } else if (sk_tbl && slen <= 65535u && !rt->in_free &&
                                       rt->gc_phase == JS_GC_PHASE_NONE &&
                                       !rt->malloc_state.malloc_limit) {
                                if (slen <= TJIT_SK_INLINE_MAX) {
                                    TJitStrKeyEntry *tse = &sk_tbl[sk_idx];
                                    JSShape *told_ps = tse->pinned_shape;
                                    tse->shape = sh;
                                    tse->pinned_shape = NULL;
                                    tse->epoch = 0;
                                    tse->hash = h;
                                    tse->atom = (uint32_t)atom;
                                    tse->slot = 0xFFFFFFFFu;
                                    tse->len = (uint16_t)slen;
                                    tse->has_inline_key = 1u;
                                    if (slen > 0)
                                        memcpy(tse->key_bytes, sbytes, slen);
                                    if (told_ps)
                                        js_free_shape(rt, told_ps);
                                }
                                uint32_t nidx =
                                    (uint32_t)((((uintptr_t)new_sh >> 5) ^ h ^ (h >> 11)) &
                                               (TJIT_SK_CACHE_SIZE - 1u));
                                if (nidx != sk_idx || slen > TJIT_SK_INLINE_MAX) {
                                    TJitStrKeyEntry *se = &sk_tbl[nidx];
                                    JSShape *old_ps = se->pinned_shape;
                                    se->shape = new_sh;
                                    se->pinned_shape = NULL;
                                    se->epoch = 0;
                                    se->hash = h;
                                    se->atom = (uint32_t)atom;
                                    se->slot = new_slot;
                                    se->len = (uint16_t)slen;
                                    se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
                                    if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
                                        memcpy(se->key_bytes, sbytes, slen);
                                    if (old_ps)
                                        js_free_shape(rt, old_ps);
                                }
                            }
                            if (owned_atom)
                                JS_FreeAtom(ctx, atom);
                            p->shape = js_dup_shape(new_sh);
                            p->prop[new_slot].u.value = val;
                            js_free_shape(rt, sh);
                            tjit_dec_or_free_val(ctx, idx_val);
                            tjit_dec_or_free_val(ctx, obj);
                            return 0;
                        }
                    } else if (!new_sh) {
                        JSShape *old_sh = js_dup_shape(sh);
                        JSProperty *npr = add_property(ctx, p, atom, JS_PROP_C_W_E);
                        if (unlikely(!npr)) {
                            js_free_shape(rt, old_sh);
                            if (owned_atom)
                                JS_FreeAtom(ctx, atom);
                            JS_FreeValue(ctx, rt->current_exception);
                            rt->current_exception = JS_NULL;
                            return 1;
                        }
                        if (p->shape != old_sh && (p->shape->is_hashed & 1u) &&
                            p->shape->prop_count == old_sh->prop_count + 1) {
                            tjit_record_mega_trans(rt, jrt, old_sh, p->shape, (uint32_t)atom);
                            sk_tbl = jrt ? (TJitStrKeyEntry *)jrt->sk_cache : NULL;
                            if (ic_tbl && str->atom_type == JS_ATOM_TYPE_STRING) {
                                uint32_t oi =
                                    (uint32_t)((((uintptr_t)old_sh >> 5) ^ ((uintptr_t)str >> 4)) &
                                               (TJIT_ISTR_CACHE_SIZE - 1u));
                                ic_tbl[oi].shape = old_sh;
                                ic_tbl[oi].str = str;
                                ic_tbl[oi].atom = (uint32_t)atom;
                                ic_tbl[oi].slot = 0xFFFFFFFFu;
                                ic_tbl[oi].hash_mask = (uint32_t)old_sh->prop_hash_mask;
                            } else if (sk_tbl && slen <= TJIT_SK_INLINE_MAX && !rt->in_free &&
                                       rt->gc_phase == JS_GC_PHASE_NONE &&
                                       !rt->malloc_state.malloc_limit) {
                                TJitStrKeyEntry *tse = &sk_tbl[sk_idx];
                                JSShape *told_ps = tse->pinned_shape;
                                tse->shape = old_sh;
                                tse->pinned_shape = NULL;
                                tse->epoch = 0;
                                tse->hash = h;
                                tse->atom = (uint32_t)atom;
                                tse->slot = 0xFFFFFFFFu;
                                tse->len = (uint16_t)slen;
                                tse->has_inline_key = 1u;
                                if (slen > 0)
                                    memcpy(tse->key_bytes, sbytes, slen);
                                if (told_ps)
                                    js_free_shape(rt, told_ps);
                            }
                        }
                        js_free_shape(rt, old_sh);
                        if (owned_atom)
                            JS_FreeAtom(ctx, atom);
                        npr->u.value = val;
                        tjit_dec_or_free_val(ctx, idx_val);
                        tjit_dec_or_free_val(ctx, obj);
                        return 0;
                    }
                } else if (!(sh->is_hashed & 1u) && p->extensible &&
                           p->class_id == JS_CLASS_OBJECT &&
                           (sh->proto == NULL ||
                            (tjit_arr_oob_proto_intact(ctx, jrt) &&
                             sh->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) &&
                             atom != JS_ATOM___proto__ &&
                             !find_own_property(&pr, sh->proto, atom)))) {
                    if (JS_REF_COUNT(p->shape) != 1) {
                        if (unlikely(js_shape_prepare_update(ctx, p, NULL) < 0)) {
                            if (owned_atom)
                                JS_FreeAtom(ctx, atom);
                            JS_FreeValue(ctx, rt->current_exception);
                            rt->current_exception = JS_NULL;
                            return 1;
                        }
                    }
                    if (unlikely(p->shape->prop_count >= p->shape->prop_size)) {
                        if (unlikely(resize_properties(ctx, &p->shape, p,
                                                       (uint32_t)p->shape->prop_count + 4u) < 0)) {
                            if (owned_atom)
                                JS_FreeAtom(ctx, atom);
                            JS_FreeValue(ctx, rt->current_exception);
                            rt->current_exception = JS_NULL;
                            return 1;
                        }
                    }
                    JSProperty *npr = add_property(ctx, p, atom, JS_PROP_C_W_E);
                    if (owned_atom)
                        JS_FreeAtom(ctx, atom);
                    if (unlikely(!npr)) {
                        JS_FreeValue(ctx, rt->current_exception);
                        rt->current_exception = JS_NULL;
                        return 1;
                    }
                    npr->u.value = val;
                    tjit_dec_or_free_val(ctx, idx_val);
                    tjit_dec_or_free_val(ctx, obj);
                    return 0;
                }
            }
            if (owned_atom)
                JS_FreeAtom(ctx, atom);
        }
    }
    return 1;
}

static __maybe_unused uint8_t *tjit_ensure_str_key_put_stub(TJitRuntime *jrt)
{
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->str_key_put_stub)
        return jrt->str_key_put_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    TJitMegaTransEntry *tcache = tjit_ensure_mega_trans_cache(jrt);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t c_fast_lbl = tb_new_label(c), miss_lbl = tb_new_label(c);
    const int32_t istr_ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
    size_t prt_o = tjit_bf_layout()->obj_proto_off;
    uint8_t prt_m = tjit_bf_layout()->obj_proto_mask;

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    x_arch_entry(c);
    /* Inputs: R8 = JSObject *p (rc > 1), R12 = ctx, R13 = sp ([R13-48]=obj, [R13-32]=key, [R13-16]=val) */
    if (icache) {
        int32_t old_ok = tb_new_label(c);
        int32_t sym_chk_lbl = tb_new_label(c);
        int32_t probe_lbl = tb_new_label(c);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, sym_chk_lbl);
        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_test8_mi(c, X_R8, (int32_t)prt_o, prt_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSString *str */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, c_fast_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, (int32_t)at_mask);
        x_cmp32_ri(c, X_RAX, (int32_t)at_val);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_jmp(c, probe_lbl);

        tb_bind(c, sym_chk_lbl);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_test8_mi(c, X_R8, (int32_t)prt_o, prt_m);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSAtomStruct *sym */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, c_fast_lbl);

        tb_bind(c, probe_lbl);
        /* Probe istr_cache[(sh >> 5) ^ (str >> 4)] for O(1) pure-ASM writable JS_PROP_NORMAL replace! */
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_RCX, X_R10);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_rr(c, X_RDX, X_RSI);
        x_shr64_ri(c, X_RDX, 4);
        x_xor32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R10);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_cmp32_rm(c, X_R9, X_RAX, offsetof(JSRuntime, atom_size));
        x_jcc(c, X_CC_AE, c_fast_lbl);
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, atom_array));
        x_mov_rm_idx(c, X_RAX, X_RAX, X_R9, 3, 0);
        x_cmp64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        int32_t try_istr_trans = tb_new_label(c);
        x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
        if (tcache) {
            x_cmp32_ri(c, X_RDX, -2);
            x_jcc(c, X_CC_AE, try_istr_trans);
        }
        x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
        x_jcc(c, X_CC_AE, c_fast_lbl);
        x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
        x_jcc(c, X_CC_NE, c_fast_lbl);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_rr(c, X_RCX, X_RDX);
        x_add64_ri(c, X_RCX, istr_ht_off4_plus1);
        x_shl64_ri(c, X_RCX, 2);
        x_add64_rr(c, X_RCX, X_R10);
        x_cmp32_rm(c, X_R9, X_RCX, 4);
        x_jcc(c, X_CC_NE, c_fast_lbl);
        /* Verify (flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) == JS_PROP_WRITABLE */
        x_mov32_rm(c, X_RAX, X_RCX, 0);
        x_shr32_ri(c, X_RAX, 26);
        x_and32_ri(c, X_RAX, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
        x_cmp32_ri(c, X_RAX, JS_PROP_WRITABLE);
        x_jcc(c, X_CC_NE, c_fast_lbl);

        x_shl64_ri(c, X_RDX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RDX);
        x_load_jsval(c, X_RAX, X_RCX, X_R9, 0);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_NS, old_ok);
        x_cmp64_rr(c, X_RAX, X_R8);
        x_jcc(c, X_CC_E, c_fast_lbl);
        x_cmp64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_E, c_fast_lbl);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, c_fast_lbl);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, old_ok);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 48);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        if (tcache) {
            int32_t st_cap_ok = tb_new_label(c), st_chk_bsi = tb_new_label(c),
                    st_chk_c64 = tb_new_label(c);
            const TJitBitfieldLayout *_bf = tjit_bf_layout();
            int32_t bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                              (int32_t)offsetof(JSMallocBlockHeader, user_data);
            int32_t inl_prop_off =
                (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
            tb_bind(c, try_istr_trans);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_ext_off, _bf->obj_ext_mask);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_mov_rr(c, X_RAX, X_R10);
            x_shr64_ri(c, X_RAX, 5);
            x_mov_ri32(c, X_RDX, (int32_t)0x9e3779b1u);
            x_imul32_rr(c, X_RDX, X_R9);
            x_xor32_rr(c, X_RAX, X_RDX);
            x_and32_ri(c, X_RAX, (int32_t)(TJIT_MEGA_TRANS_SIZE - 1u));
            x_shl64_ri(c, X_RAX, 5);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)tcache);
            x_add64_rr(c, X_RDI, X_RAX);
            x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, old_shape), X_R10);
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_cmp32_rm(c, X_R9, X_RDI, offsetof(TJitMegaTransEntry, atom));
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_epoch));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_cmp64_mr(c, X_RDI, offsetof(TJitMegaTransEntry, epoch), X_RAX);
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_movzx16_rm(c, X_R9, X_RDI, offsetof(TJitMegaTransEntry, new_size));
            x_mov32_rm(c, X_RAX, X_R10, offsetof(JSShape, prop_size));
            x_cmp32_rr(c, X_R9, X_RAX);
            x_jcc(c, X_CC_E, st_cap_ok);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_tflags32_off, _bf->obj_tflags32_mask);
            x_jcc(c, X_CC_E, st_chk_bsi);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_tflags64_off, _bf->obj_tflags64_mask);
            x_jcc(c, X_CC_NE, c_fast_lbl);
            x_lea(c, X_RAX, X_R8, inl_prop_off);
            x_cmp64_rr(c, X_RCX, X_RAX);
            x_jcc(c, X_CC_NE, st_chk_bsi);
            x_mov32_rm(c, X_RAX, X_RCX, -4);
            x_cmp32_rr(c, X_RAX, X_R9);
            x_jcc(c, X_CC_AE, st_cap_ok);
            x_jmp(c, c_fast_lbl);

            tb_bind(c, st_chk_bsi);
            x_movzx8_rm(c, X_RDX, X_RCX, bsi_off);
            x_cmp32_ri(c, X_RDX, JS_ARENA_BLOCK_SIZE_COUNT);
            x_jcc(c, X_CC_AE, st_chk_c64);
            x_shl64_ri(c, X_RDX, 1);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)arena_block_sizes);
            x_add64_rr(c, X_RAX, X_RDX);
            x_movzx16_rm(c, X_RDX, X_RAX, 0);
            x_sub32_ri(c, X_RDX, (int32_t)sizeof(JSMallocBlockHeader));
            x_shl64_ri(c, X_R9, 4);
            x_cmp64_rr(c, X_RDX, X_R9);
            x_jcc(c, X_CC_AE, st_cap_ok);
            x_jmp(c, c_fast_lbl);

            tb_bind(c, st_chk_c64);
            x_test8_mi(c, X_R8, (int32_t)_bf->obj_tcap64_off, _bf->obj_tcap64_mask);
            x_jcc(c, X_CC_E, c_fast_lbl);
            x_cmp32_ri(c, X_R9, 32);
            x_jcc(c, X_CC_A, c_fast_lbl);

            tb_bind(c, st_cap_ok);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, c_fast_lbl);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitMegaTransEntry, new_shape));
#ifdef QJS_PROPERTY_IC
            {
                int32_t pw_ok = tb_new_label(c);
                x_test8_mi(c, X_RAX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
                x_jcc(c, X_CC_E, pw_ok);
                x_and8_mi(c, X_RAX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
                x_mov_rm(c, X_RDX, X_RAX, offsetof(JSShape, proto));
                x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
                tb_bind(c, pw_ok);
            }
#endif
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mr(c, X_R8, offsetof(JSObject, shape), X_RAX);
            x_movzx16_rm(c, X_RDX, X_RDI, offsetof(TJitMegaTransEntry, slot));
            x_shl64_ri(c, X_RDX, 4);
            x_add64_rr(c, X_RCX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_store_jsval(c, X_RCX, 0, X_RAX, X_RDX);
            x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 48);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
        }
    }

    tb_bind(c, c_fast_lbl);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING);
    {
        int32_t do_c = tb_new_label(c);
        x_jcc(c, X_CC_E, do_c);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, miss_lbl);
        tb_bind(c, do_c);
    }
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_put_el_fast);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub64_ri(c, X_R13, 48);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "str_key_put_stub");
    tb_free(&buf);
    jrt->str_key_put_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_in_fast_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#if defined(__x86_64__) && defined(QJS_PROPERTY_IC)
    if (!jrt)
        return NULL;
    if (jrt->in_fast_stub)
        return jrt->in_fast_stub;
    TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
    if (!icache)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t unset_lbl = tb_new_label(c);
    const int32_t istr_ht_off4_plus1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;

    JSString ds_mask, ds_val;
    memset(&ds_mask, 0, sizeof(ds_mask));
    ds_mask.atom_type = 3;
    memset(&ds_val, 0, sizeof(ds_val));
    ds_val.atom_type = JS_ATOM_TYPE_STRING;
    uint32_t at_mask = 0, at_val = 0;
    memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
    memcpy(&at_val, (const uint8_t *)&ds_val + 4, 4);

    x_arch_entry(c);
    /* Inputs: R12 = ctx, R13 = sp ([R13-32]=key, [R13-16]=obj) */
    x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    {
        int32_t in_try_sym = tb_new_label(c), in_key_ok = tb_new_label(c);
        int32_t in_have_ksh = tb_new_label(c);
        const int32_t in_oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
        x_mov32_rm(c, X_RAX, X_R13, -24);
        x_cmp32_ri(c, X_RAX, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, in_try_sym);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSString *str */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, (int32_t)at_mask);
        x_cmp32_ri(c, X_RAX, (int32_t)at_val);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_jmp(c, in_key_ok);
        tb_bind(c, in_try_sym);
        x_cmp32_ri(c, X_RAX, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_RSI, X_R13, -32); /* JSString *sym */
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        tb_bind(c, in_key_ok);
        x_mov_rm(c, X_R8, X_R13, -16); /* JSObject *p */
        x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);

        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_mov_rr(c, X_R11, X_R10);
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, in_have_ksh);
        x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, class_proto));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, in_have_ksh);
        x_cmp32_mi(c, X_RCX, in_oproto_off + 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, in_have_ksh);
        x_mov_rm(c, X_RCX, X_RCX, in_oproto_off);
        x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RCX);
        x_jcc(c, X_CC_NE, in_have_ksh);
        x_mov_rr(c, X_R11, X_RCX);
        x_or64_ri(c, X_R11, 1);
        tb_bind(c, in_have_ksh);

        /* Probe istr_cache[(ksh >> 5) ^ (key >> 4)] */
        x_mov_rr(c, X_RCX, X_R11);
        x_shr64_ri(c, X_RCX, 5);
        x_mov_rr(c, X_RDX, X_RSI);
        x_shr64_ri(c, X_RDX, 4);
        x_xor32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
        x_shl64_ri(c, X_RCX, 5);
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
        x_add64_rr(c, X_RDI, X_RCX);
        x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R11);
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
    x_test32_rr(c, X_R9, X_R9);
    x_jcc(c, X_CC_E, miss_lbl);
    if (jrt->owner_rt)
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_R11, X_R12, offsetof(JSContext, rt));
    x_cmp32_rm(c, X_R9, X_R11, offsetof(JSRuntime, atom_size));
    x_jcc(c, X_CC_AE, miss_lbl);
    x_mov_rm(c, X_RAX, X_R11, offsetof(JSRuntime, atom_array));
    x_mov_rm_idx(c, X_RAX, X_RAX, X_R9, 3, 0);
    x_cmp64_rr(c, X_RAX, X_RSI);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
    x_cmp32_ri(c, X_RDX, (int32_t)TJIT_ISTR_SLOT_UNSET);
    x_jcc(c, X_CC_E, unset_lbl);
    x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
    x_jcc(c, X_CC_AE, miss_lbl);
    x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
    x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
    x_jcc(c, X_CC_NE, miss_lbl);
    x_add64_rr(c, X_RCX, X_RDX);
    x_add64_rr(c, X_RCX, X_RDX);
    x_add64_ri(c, X_RCX, istr_ht_off4_plus1);
    x_shl64_ri(c, X_RCX, 2);
    x_add64_rr(c, X_RCX, X_R10);
    x_cmp32_rm(c, X_R9, X_RCX, 4);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_R13, -32, 1);
    x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
    x_sub64_ri(c, X_R13, 16);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, unset_lbl);
    x_mov_rm(c, X_RCX, X_R11, offsetof(JSRuntime, property_ic_mega_epoch));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RCX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_R13, -32, 0);
    x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
    x_sub64_ri(c, X_R13, 16);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "in_fast_stub");
    tb_free(&buf);
    jrt->in_fast_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_for_in_next_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#if defined(__x86_64__) && defined(QJS_INT_TO_STRING_FAST_AVAILABLE) && !defined(FORCE_GC_AT_MALLOC)
    if (!jrt)
        return NULL;
    if (jrt->for_in_next_stub)
        return jrt->for_in_next_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t miss_lbl = tb_new_label(c);
    int32_t done_lbl = tb_new_label(c);
    int32_t ge10_lbl = tb_new_label(c);
    int32_t have_key_lbl = tb_new_label(c);
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

    x_arch_entry(c);
    /* Inputs: R12 = ctx, R13 = sp ([R13-16] = enum_obj) */
    x_cmp32_mi(c, X_R13, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R8, X_R13, -16);
    x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_FOR_IN_ITERATOR);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.for_in_iterator));
    x_cmp8_mi(c, X_R9, (int32_t)offsetof(JSForInIterator, is_array), 0);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rm(c, X_RCX, X_R9, (int32_t)offsetof(JSForInIterator, idx));
    x_cmp32_rm(c, X_RCX, X_R9, (int32_t)offsetof(JSForInIterator, array_length));
    x_jcc(c, X_CC_AE, done_lbl);
    x_cmp32_ri(c, X_RCX, 100);
    x_jcc(c, X_CC_AE, miss_lbl);
    x_cmp32_mi(c, X_R9, (int32_t)offsetof(JSForInIterator, obj) + 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R10, X_R9, (int32_t)offsetof(JSForInIterator, obj));
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)fa_o, fa_m);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp32_rm(c, X_RCX, X_R10, offsetof(JSObject, u.array.count));
    x_jcc(c, X_CC_AE, miss_lbl);

    if (jrt->owner_rt)
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSRuntime, fast_pools));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, miss_lbl);

    x_mov32_rr(c, X_R11, X_RCX);
    x_cmp32_ri(c, X_RCX, 10);
    x_jcc(c, X_CC_AE, ge10_lbl);
    x_mov_rm_idx(
        c, X_RAX, X_RDI, X_RCX, 3,
        (int32_t)(offsetof(QJSFastValuePools, ascii_chars) + 48 * (int)sizeof(JSString *)));
    x_jmp(c, have_key_lbl);

    tb_bind(c, ge10_lbl);
    x_sub32_ri(c, X_RCX, 10);
    x_mov_rm_idx(c, X_RAX, X_RDI, X_RCX, 3,
                 (int32_t)offsetof(QJSFastValuePools, small_int_strings));

    tb_bind(c, have_key_lbl);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_add32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, (int32_t)offsetof(JSForInIterator, idx), X_R11);
    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, JS_TAG_STRING);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_mov_mr(c, X_R13, 16, X_RAX);
    x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
    x_add64_ri(c, X_R13, 32);
    x_ret(c);

    tb_bind(c, done_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, JS_TAG_UNDEFINED);
    x_mov_ri32(c, X_RDX, 1);
    x_mov_mr(c, X_R13, 16, X_RDX);
    x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
    x_add64_ri(c, X_R13, 32);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "for_in_next_stub");
    tb_free(&buf);
    jrt->for_in_next_stub = rx;
    return rx;
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused int tjit_slow_put_array_el(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (likely(tjit_asm_put_el_fast(ctx, sp) == 0)) {
        st->sp = sp - 3;
        return 0;
    }
    JSValue obj = sp[-3];
    JSValue idx_val = sp[-2];
    JSValue val = sp[-1];
    uint32_t parsed_idx = 0;
    int has_int_idx = 0;
    int free_idx_str = 0;
    if (likely(JS_VALUE_GET_TAG(idx_val) == JS_TAG_INT)) {
        parsed_idx = (uint32_t)JS_VALUE_GET_INT(idx_val);
        has_int_idx = 1;
    } else if (JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
               JS_VALUE_GET_TAG(idx_val) == JS_TAG_STRING &&
               JS_VALUE_GET_OBJ(obj)->class_id == JS_CLASS_ARRAY) {
        JSString *si = JS_VALUE_GET_STRING(idx_val);
        if (!si->is_wide_char && si->len >= 1 && si->len <= 9) {
            const uint8_t *sb = str8(si);
            uint32_t c0 = (uint32_t)sb[0] - (uint32_t)'0';
            if (c0 <= 9u && (si->len == 1 || c0 != 0u)) {
                uint32_t pidx = c0, ok_num = 1u;
                for (uint32_t k = 1u; k < (uint32_t)si->len; k++) {
                    uint32_t d = (uint32_t)sb[k] - (uint32_t)'0';
                    if (d > 9u) {
                        ok_num = 0u;
                        break;
                    }
                    pidx = pidx * 10u + d;
                }
                if (likely(ok_num)) {
                    parsed_idx = pidx;
                    has_int_idx = 1;
                    free_idx_str = 1;
                }
            }
        }
    }
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && has_int_idx)) {
        uint32_t idx = parsed_idx;
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        if (p->class_id == JS_CLASS_ARRAY && p->fast_array) {
            if (idx < (uint32_t)p->u.array.count) {
                set_value(ctx, &p->u.array.u.values[idx], val);
                if (free_idx_str)
                    JS_FreeValue(ctx, idx_val);
                JS_FreeValue(ctx, obj);
                st->sp = sp - 3;
                return 0;
            }
            if (p->extensible && !p->is_prototype && idx == (uint32_t)p->u.array.count &&
                ctx->std_array_prototype && ctx->class_proto &&
                JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_ARRAY]) == JS_TAG_OBJECT &&
                p->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY])) {
                if (likely(p->shape == ctx->array_shape && idx < 0x7ffffff0u &&
                           JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT)) {
                    uint32_t cur_len = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                    if (idx >= (uint32_t)p->u.array.u1.size && cur_len > idx + 1u) {
                        uint32_t pre_cap = (cur_len <= 4096u) ? cur_len : (idx + 64u);
                        if (unlikely(expand_fast_array(ctx, p, pre_cap) < 0)) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            return 1;
                        }
                    }
                    if (idx < (uint32_t)p->u.array.u1.size && idx <= cur_len) {
                        p->u.array.u.values[idx] = val;
                        p->u.array.count = idx + 1u;
                        if (idx == cur_len)
                            p->prop[0].u.value = js_int32((int32_t)(idx + 1u));
                        if (free_idx_str)
                            JS_FreeValue(ctx, idx_val);
                        JS_FreeValue(ctx, obj);
                        st->sp = sp - 3;
                        return 0;
                    }
                }
                int ar =
                    add_fast_array_element(ctx, p, val, st->b->is_strict_mode ? JS_PROP_THROW : 0);
                if (free_idx_str)
                    JS_FreeValue(ctx, idx_val);
                JS_FreeValue(ctx, obj);
                st->sp = sp - 3;
                if (unlikely(ar < 0)) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                return 0;
            }
            /* Out-of-order / hole-filling write on pre-sized Array(n): convert once and pre-size shape! */
            if (p->extensible && !p->is_prototype && idx < 0x7FFFFFF0u &&
                JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT &&
                (get_shape_prop(p->shape)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                    JS_PROP_WRITABLE &&
                tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt) &&
                p->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY])) {
                uint32_t cur_len = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                if (unlikely(convert_fast_array_to_array(ctx, p) < 0)) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                uint32_t want =
                    ((cur_len > idx + 1u && cur_len <= 4096u) ? cur_len
                                                              : (idx <= 4096u ? (idx + 1u) : 0u));
                if (want > 0u) {
                    want += 2u;
                    if (want > (uint32_t)p->shape->prop_size) {
                        if (unlikely(resize_properties(ctx, &p->shape, p, want) < 0)) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            return 1;
                        }
                    }
                }
            }
        }
        if (likely(!p->fast_array && !p->is_prototype && idx <= JS_ATOM_MAX_INT &&
                   (p->class_id == JS_CLASS_ARRAY || p->class_id == JS_CLASS_OBJECT))) {
            JSAtom iatom = __JS_AtomFromUInt32(idx);
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, p, iatom);
            if (likely(prs != NULL)) {
                if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                           (JS_PROP_NORMAL | JS_PROP_WRITABLE))) {
                    JSValue old = pr->u.value;
                    pr->u.value = val;
                    if (unlikely(JS_VALUE_HAS_REF_COUNT(old)))
                        JS_FreeValue(ctx, old);
                    if (free_idx_str)
                        JS_FreeValue(ctx, idx_val);
                    JS_FreeValue(ctx, obj);
                    st->sp = sp - 3;
                    return 0;
                }
            } else if (p->extensible && idx < 0x7FFFFFF0u &&
                       tjit_arr_oob_proto_intact(ctx, ctx->rt->tjit_rt)) {
                JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
                JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
                int is_arr = (p->class_id == JS_CLASS_ARRAY);
                if ((is_arr && p->shape->proto == ap &&
                     JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT &&
                     (get_shape_prop(p->shape)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                         JS_PROP_WRITABLE) ||
                    (!is_arr && p->shape->proto == op)) {
                    if (JS_REF_COUNT(p->shape) != 1 || p->shape->is_hashed) {
                        if (unlikely(js_shape_prepare_update(ctx, p, NULL) < 0)) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            return 1;
                        }
                        if (is_arr) {
                            uint32_t clen = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                            uint32_t want = (clen <= 4096u && clen > idx + 1u)
                                                ? (clen + 2u)
                                                : (idx <= 4096u ? (idx + 4u) : 0u);
                            if (want > (uint32_t)p->shape->prop_size) {
                                if (unlikely(resize_properties(ctx, &p->shape, p, want) < 0)) {
                                    tjit_ensure_leaf_sf_pc(st, 1);
                                    return 1;
                                }
                            }
                        }
                    }
                    if (unlikely(p->shape->prop_count >= p->shape->prop_size)) {
                        uint32_t grow = (uint32_t)p->shape->prop_count + 1u;
                        if (is_arr) {
                            uint32_t clen = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                            if (clen <= 4096u && clen + 2u > grow)
                                grow = clen + 2u;
                        }
                        if (unlikely(resize_properties(ctx, &p->shape, p, grow) < 0)) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            return 1;
                        }
                    }
                    if (is_arr) {
                        uint32_t clen = (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value);
                        if (idx + 1u > clen)
                            p->prop[0].u.value = js_int32((int32_t)(idx + 1u));
                    }
                    JSProperty *npr = add_property(ctx, p, iatom, JS_PROP_C_W_E);
                    if (unlikely(!npr)) {
                        tjit_ensure_leaf_sf_pc(st, 1);
                        return 1;
                    }
                    npr->u.value = val;
                    if (free_idx_str)
                        JS_FreeValue(ctx, idx_val);
                    JS_FreeValue(ctx, obj);
                    st->sp = sp - 3;
                    return 0;
                }
            }
        }
    }
    if (JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(idx_val) == JS_TAG_STRING) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSString *str = JS_VALUE_GET_STRING(idx_val);
        JSShape *sh = p->shape;
        JSRuntime *rt = ctx->rt;
        if (likely(!p->is_exotic && !p->is_prototype && sh->is_hashed && !str->is_wide_char &&
                   (str->atom_type == 0 || str->atom_type == JS_ATOM_TYPE_STRING))) {
            TJitRuntime *jrt = rt->tjit_rt;
            const uint8_t *sbytes = str8(str);
            uint32_t slen = (uint32_t)str->len;
            int non_index = tjit_is_non_index_ascii8(sbytes, slen);
            uint32_t h = 0, sk_idx = 0;
            TJitStrKeyEntry *sk_tbl = (non_index && jrt) ? tjit_ensure_sk_cache(jrt) : NULL;
            if (likely(sk_tbl != NULL)) {
                h = str->hash;
                if (!h) {
                    h = hash_string(str, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK;
                    str->hash = h;
                }
                sk_idx =
                    (uint32_t)((((uintptr_t)sh >> 5) ^ h ^ (h >> 11)) & (TJIT_SK_CACHE_SIZE - 1u));
                TJitStrKeyEntry *se = &sk_tbl[sk_idx];
                if (likely(se->shape == sh && se->hash == h && se->len == slen &&
                           se->slot < (uint32_t)sh->prop_count)) {
                    JSAtom ca = (JSAtom)se->atom;
                    JSShapeProperty *prs = &get_shape_prop(sh)[se->slot];
                    if (likely(prs->atom == ca &&
                               (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                                   JS_PROP_WRITABLE &&
                               ca > 0 && (uint32_t)ca < (uint32_t)rt->atom_size)) {
                        JSAtomStruct *ap = rt->atom_array[ca];
                        if (likely(
                                !atom_is_free(ap) && ap->atom_type == JS_ATOM_TYPE_STRING &&
                                !ap->is_wide_char && (uint32_t)ap->len == slen &&
                                (ap == str || slen == 0 || memcmp(str8(ap), sbytes, slen) == 0))) {
                            set_value(ctx, &p->prop[se->slot].u.value, val);
                            JS_FreeValue(ctx, idx_val);
                            JS_FreeValue(ctx, obj);
                            st->sp = sp - 3;
                            return 0;
                        }
                    }
                }
            }
            bool may_num = false;
            JSAtom atom = js_find_existing_string_atom(rt, str, &may_num);
            if (may_num && atom != JS_ATOM_NULL) {
                JSProperty *npr = NULL;
                JSShapeProperty *nprs = find_own_property(&npr, p, atom);
                if (nprs && (nprs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                                JS_PROP_WRITABLE) {
                    set_value(ctx, &npr->u.value, val);
                    JS_FreeValue(ctx, idx_val);
                    JS_FreeValue(ctx, obj);
                    st->sp = sp - 3;
                    return 0;
                }
            }
            int owned_atom = 0;
            if (atom == JS_ATOM_NULL && non_index && !may_num && p->extensible &&
                !sh->deleted_prop_count) {
                atom = __JS_NewAtomInit(rt, (const char *)sbytes, (int)slen, JS_ATOM_TYPE_STRING);
                if (unlikely(atom == JS_ATOM_NULL)) {
                    JS_ThrowOutOfMemory(ctx);
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                owned_atom = 1;
            }
            if (likely(!may_num && atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom))) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = owned_atom ? NULL : find_own_property(&pr, p, atom);
                if (prs) {
                    if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) ==
                               JS_PROP_WRITABLE)) {
                        uint32_t slot = (uint32_t)(pr - p->prop);
                        if (sk_tbl && slen <= 65535u && !rt->in_free &&
                            rt->gc_phase == JS_GC_PHASE_NONE && !rt->malloc_state.malloc_limit) {
                            TJitStrKeyEntry *se = &sk_tbl[sk_idx];
                            JSShape *old_ps = se->pinned_shape;
                            se->shape = sh;
                            se->pinned_shape = NULL;
                            se->epoch = 0;
                            se->hash = h;
                            se->atom = (uint32_t)atom;
                            se->slot = slot;
                            se->len = (uint16_t)slen;
                            se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
                            if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
                                memcpy(se->key_bytes, sbytes, slen);
                            if (old_ps)
                                js_free_shape(rt, old_ps);
                        }
                        set_value(ctx, &pr->u.value, val);
                        JS_FreeValue(ctx, idx_val);
                        JS_FreeValue(ctx, obj);
                        st->sp = sp - 3;
                        return 0;
                    }
                } else if (likely(p->extensible && !sh->deleted_prop_count &&
                                  js_ic_can_transition(ctx, p, atom))) {
                    JSShape *new_sh = find_hashed_shape_prop(rt, sh, atom, JS_PROP_C_W_E);
                    if (likely(new_sh && new_sh->prop_count == sh->prop_count + 1)) {
                        int alloc_ok = 1;
                        if (new_sh->prop_size != sh->prop_size) {
                            size_t need = (size_t)new_sh->prop_size * sizeof(p->prop[0]);
                            if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                                JSProperty *props = tjit_realloc_obj_prop(ctx, p, need);
                                if (unlikely(!props))
                                    alloc_ok = 0;
                                else {
                                    p->prop = props;
                                }
                            }
                        }
                        if (likely(alloc_ok)) {
                            uint32_t new_slot = (uint32_t)sh->prop_count;
                            tjit_record_mega_trans(rt, jrt, sh, new_sh, (uint32_t)atom);
                            sk_tbl = jrt ? (TJitStrKeyEntry *)jrt->sk_cache : NULL;
                            if (sk_tbl && slen <= 65535u && !rt->in_free &&
                                rt->gc_phase == JS_GC_PHASE_NONE &&
                                !rt->malloc_state.malloc_limit) {
                                uint32_t nidx =
                                    (uint32_t)((((uintptr_t)new_sh >> 5) ^ h ^ (h >> 11)) &
                                               (TJIT_SK_CACHE_SIZE - 1u));
                                TJitStrKeyEntry *se = &sk_tbl[nidx];
                                JSShape *old_ps = se->pinned_shape;
                                se->shape = new_sh;
                                se->pinned_shape = NULL;
                                se->epoch = 0;
                                se->hash = h;
                                se->atom = (uint32_t)atom;
                                se->slot = new_slot;
                                se->len = (uint16_t)slen;
                                se->has_inline_key = (slen <= TJIT_SK_INLINE_MAX) ? 1u : 0u;
                                if (slen > 0 && slen <= TJIT_SK_INLINE_MAX)
                                    memcpy(se->key_bytes, sbytes, slen);
                                if (old_ps)
                                    js_free_shape(rt, old_ps);
                            }
                            if (owned_atom)
                                JS_FreeAtom(ctx, atom);
                            p->shape = js_dup_shape(new_sh);
                            p->prop[new_slot].u.value = val;
                            js_free_shape(rt, sh);
                            JS_FreeValue(ctx, idx_val);
                            JS_FreeValue(ctx, obj);
                            st->sp = sp - 3;
                            return 0;
                        }
                    }
                }
            }
            if (owned_atom)
                JS_FreeAtom(ctx, atom);
        }
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    int ret =
        JS_SetPropertyValue(ctx, obj, idx_val, val, st->b->is_strict_mode ? JS_PROP_THROW : 0);
    JS_FreeValue(ctx, obj);
    st->sp = sp - 3;
    return (ret < 0) ? 1 : 0;
}

static __maybe_unused int tjit_slow_get_length(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue v = sp[-1];
    int tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(v);
        if (likely(p->fast_array && p->class_id == JS_CLASS_ARRAY && p->shape != NULL &&
                   p->shape->prop_count >= 1 &&
                   get_shape_prop(p->shape)[0].atom == JS_ATOM_length &&
                   !(get_shape_prop(p->shape)[0].flags & JS_PROP_TMASK) &&
                   JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT)) {
            JSValue lval = p->prop[0].u.value;
            tjit_dec_or_free_val(ctx, v);
            sp[-1] = lval;
            return 0;
        }
        JSValue ta_len;
        if (tjit_try_fast_ta_prop_get(ctx, p, JS_ATOM_length, &ta_len)) {
            tjit_dec_or_free_val(ctx, v);
            sp[-1] = ta_len;
            return 0;
        }
        /* AC3: Fast non-exotic own + prototype JS_ATOM_length lookup (functions, array-likes, AST nodes) */
        if (likely(!p->is_exotic)) {
            JSObject *cur = p;
            for (int hops = 0; cur && !cur->is_exotic && hops < 4; hops++) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, cur, JS_ATOM_length);
                if (prs) {
                    uint32_t fl = prs->flags & JS_PROP_TMASK;
                    if (likely(fl == JS_PROP_NORMAL && !JS_IsUninitialized(pr->u.value))) {
                        JSValue lval = js_dup(pr->u.value);
                        tjit_dec_or_free_val(ctx, v);
                        sp[-1] = lval;
                        return 0;
                    }
                    break;
                }
                cur = cur->shape ? cur->shape->proto : NULL;
            }
            if (cur == NULL) {
                tjit_dec_or_free_val(ctx, v);
                sp[-1] = JS_UNDEFINED;
                return 0;
            }
        }
    } else if (tag == JS_TAG_STRING_ROPE) {
        int32_t rlen = (int32_t)JS_VALUE_GET_STRING_ROPE(v)->len;
        tjit_dec_or_free_val(ctx, v);
        sp[-1] = js_int32(rlen);
        return 0;
    } else if (tag == JS_TAG_STRING) {
        int32_t slen = (int32_t)JS_VALUE_GET_STRING(v)->len;
        tjit_dec_or_free_val(ctx, v);
        sp[-1] = js_int32(slen);
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue val = JS_GetProperty(ctx, v, JS_ATOM_length);
    tjit_dec_or_free_val(ctx, v);
    sp[-1] = val;
    return JS_IsException(val) ? 1 : 0;
}

_Static_assert(sizeof(JSStackFrame) <= 96, "TJIT direct_call_stub sf slot size");
_Static_assert(sizeof(TJitState) <= 160, "TJIT direct_call_stub cst slot size");

static inline void tjit_capture_backtrace_if_needed(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(rt->hard_unwind_active)) {
        build_backtrace(ctx, rt->current_exception, JS_UNDEFINED, NULL, 0, 0, 0);
    } else if (!JS_IsUncatchableError(rt->current_exception) &&
               (needs_backtrace(rt->current_exception) || JS_IsUndefined(ctx->error_back_trace))) {
        build_backtrace(ctx, rt->current_exception, JS_UNDEFINED, NULL, 0, 0, 0);
    }
}

static __maybe_unused void tjit_unwind_stack_vals(JSContext *ctx, JSValue *cur_sp,
                                                  JSValue *stack_buf)
{
    JSRuntime *rt = ctx->rt;
    int can_close = !JS_IsUncatchableError(rt->current_exception);
    while (cur_sp > stack_buf) {
        JSValue val = *--cur_sp;
        JS_FreeValue(ctx, val);
        if (unlikely(can_close && JS_VALUE_GET_TAG(val) == JS_TAG_CATCH_OFFSET &&
                     JS_VALUE_GET_INT(val) == 0 && cur_sp - stack_buf >= 2)) {
            if (JS_VALUE_GET_TAG(cur_sp[-1]) == TJIT_TAG_FAST_ARR_ITER) {
                int32_t idx = JS_VALUE_GET_INT(cur_sp[-1]);
                cur_sp--; /* pop fast sentinel */
                if (!JS_IsUndefined(cur_sp[-1]) && !tjit_iter_proto_no_return(ctx, rt->tjit_rt)) {
                    JSValue saved_exc = rt->current_exception;
                    rt->current_exception = JS_UNINITIALIZED;
                    JSValue tmp[2] = {cur_sp[-1], JS_MKVAL(TJIT_TAG_FAST_ARR_ITER, idx)};
                    if (tjit_materialize_fast_arr_iter(ctx, tmp) == 0) {
                        JS_FreeValue(ctx, tmp[1]);
                        cur_sp[-1] = tmp[0];
                        JS_Throw(ctx, saved_exc);
                        JS_IteratorClose(ctx, cur_sp[-1], true);
                    } else {
                        JS_Throw(ctx, saved_exc);
                    }
                }
            } else {
                JS_FreeValue(ctx, cur_sp[-1]); /* drop next method */
                cur_sp--;
                if (!JS_IsUndefined(cur_sp[-1]))
                    JS_IteratorClose(ctx, cur_sp[-1], true);
            }
            can_close = !JS_IsUncatchableError(rt->current_exception);
        }
    }
}

static __maybe_unused void *tjit_unwind_to_catch(TJitState *st)
{

    if (unlikely(st->sf == NULL))
        tjit_lazy_init_leaf_sf(st);
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    JSValue *sp = st->sp;
    JSValue *stack_buf = st->stack_buf;
    tjit_capture_backtrace_if_needed(ctx);
    int can_close = !JS_IsUncatchableError(rt->current_exception);
    while (sp > stack_buf) {
        JSValue val = *--sp;
        uint32_t utag = (uint32_t)JS_VALUE_GET_TAG(val);
        if (unlikely((utag & ~0x1ffffu) == TJIT_TAG_CATCH_BASE)) {
            if (likely(!JS_IsUncatchableError(rt->current_exception))) {
                void *catch_rip = val.u.ptr;
                *sp++ = rt->current_exception;
                rt->current_exception = JS_UNINITIALIZED;
                JS_FreeValueRT(rt, ctx->error_back_trace);
                ctx->error_back_trace = JS_UNDEFINED;
                st->sp = sp;
                return catch_rip;
            }
            continue;
        }
        if (unlikely(utag == (uint32_t)JS_TAG_CATCH_OFFSET && JS_VALUE_GET_INT(val) > 0)) {
            if (likely(!JS_IsUncatchableError(rt->current_exception))) {
                uint32_t want_pc = (uint32_t)JS_VALUE_GET_INT(val);
                TJitCode *ujc = st->b ? st->b->tjit_code : NULL;
                if (likely(ujc && ujc->resume_tab)) {
                    const TJitResumeEntry *rtab = (const TJitResumeEntry *)ujc->resume_tab;
                    uint32_t lo = 0, hi = ujc->resume_cnt;
                    while (lo < hi) {
                        uint32_t mid = (lo + hi) >> 1;
                        if (rtab[mid].pc_off == want_pc) {
                            void *catch_rip = ujc->entry + rtab[mid].code_off;
                            *sp++ = rt->current_exception;
                            rt->current_exception = JS_UNINITIALIZED;
                            JS_FreeValueRT(rt, ctx->error_back_trace);
                            ctx->error_back_trace = JS_UNDEFINED;
                            st->sp = sp;
                            return catch_rip;
                        }
                        if (rtab[mid].pc_off < want_pc)
                            lo = mid + 1u;
                        else
                            hi = mid;
                    }
                }
                *sp++ = val;
                st->sp = sp;
                return NULL;
            }
            continue;
        }
        JS_FreeValue(ctx, val);
        if (unlikely(can_close && utag == (uint32_t)JS_TAG_CATCH_OFFSET &&
                     JS_VALUE_GET_INT(val) == 0 && sp - stack_buf >= 2)) {
            if (JS_VALUE_GET_TAG(sp[-1]) == TJIT_TAG_FAST_ARR_ITER) {
                int32_t idx = JS_VALUE_GET_INT(sp[-1]);
                sp--;
                if (!JS_IsUndefined(sp[-1]) && !tjit_iter_proto_no_return(ctx, rt->tjit_rt)) {
                    JSValue saved_exc = rt->current_exception;
                    rt->current_exception = JS_UNINITIALIZED;
                    JSValue tmp[2] = {sp[-1], JS_MKVAL(TJIT_TAG_FAST_ARR_ITER, idx)};
                    if (tjit_materialize_fast_arr_iter(ctx, tmp) == 0) {
                        JS_FreeValue(ctx, tmp[1]);
                        sp[-1] = tmp[0];
                        JS_Throw(ctx, saved_exc);
                        JS_IteratorClose(ctx, sp[-1], true);
                    } else {
                        JS_Throw(ctx, saved_exc);
                    }
                }
            } else {
                JS_FreeValue(ctx, sp[-1]);
                sp--;
                if (!JS_IsUndefined(sp[-1]))
                    JS_IteratorClose(ctx, sp[-1], true);
            }
            can_close = !JS_IsUncatchableError(rt->current_exception);
        }
    }
    st->sp = stack_buf;
    return NULL;
}

static __maybe_unused void tjit_asm_close_vrefs(JSContext *ctx, JSStackFrame *sf)
{
    tjit_close_var_refs_fast(ctx->rt, sf);
}
