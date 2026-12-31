/* QuickJS-Turbo TJIT Submodule: Shared CFunc Fast Bridge, Tier-2 Upgrade/Deopt & Value/ALU RX Stubs */

static inline void tjit_dec_or_free_val(JSContext *ctx, JSValue v)
{
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        void *ptr = JS_VALUE_GET_PTR(v);
        if (likely(JS_REF_COUNT(ptr) > 1)) {
            if (unlikely(--JS_REF_COUNT(ptr) == 1 && JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT &&
                         (((JSObject *)ptr)->turbo_obj_flags & TJIT_TURBO_SELF_VREF)))
                tjit_try_collapse_self_vref_rc1(ctx->rt, (JSObject *)ptr);
        } else {
            int32_t tag = JS_VALUE_GET_TAG(v);
            JSRuntime *rt = ctx->rt;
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
            JS_FreeValue(ctx, v);
        }
    }
}

/* AF-6: Fast pre-shaped RegExp.prototype.exec(str) for standard RegExp without named groups or /d!
 * Returns: 0 = ok (*pret set), 1 = exception, -1 = fallback */

static inline JSValue tjit_new_substr8_cached(JSContext *ctx, JSString *str, const uint8_t *ptr,
                                              int st_i, int en_i)
{
#if !defined(FORCE_GC_AT_MALLOC)
    uint32_t len = (uint32_t)(en_i - st_i);
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(len >= 2u && len <= 48u && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit)) {
        TJitSubstrEntry *sc = (TJitSubstrEntry *)jrt->substr_cache;
        if (unlikely(!sc)) {
            sc = (TJitSubstrEntry *)calloc(2048u, sizeof(TJitSubstrEntry));
            jrt->substr_cache = sc;
        }
        if (likely(sc != NULL)) {
            uint32_t h = len * 2654435761u;
            uint16_t head2, tail2;
            memcpy(&head2, ptr, 2);
            memcpy(&tail2, ptr + len - 2, 2);
            h ^= ((uint32_t)head2 << 16) ^ (uint32_t)tail2;
            if (len >= 4u) {
                uint32_t mid4;
                memcpy(&mid4, ptr + (len >> 1) - 2u, 4);
                h = (h ^ mid4) * 2246822519u;
                if (len >= 8u) {
                    uint32_t q1, q3;
                    memcpy(&q1, ptr + (len >> 2), 4);
                    memcpy(&q3, ptr + len - 4u - (len >> 2), 4);
                    h = (h ^ q1) * 3266489917u;
                    h = (h ^ q3) * 668265263u;
                }
            }
            h ^= h >> 15;
            TJitSubstrEntry *e = &sc[h & 2047u];
            JSString *es = e->s;
            if (likely(es && e->hash == h && e->len == len)) {
                const uint8_t *ep = str8(es);
                int eq;
                if (len <= 4u) {
                    uint16_t eh2, et2;
                    memcpy(&eh2, ep, 2);
                    memcpy(&et2, ep + len - 2u, 2);
                    eq = (eh2 == head2 && et2 == tail2);
                } else if (len <= 8u) {
                    uint32_t a0, a1, b0, b1;
                    memcpy(&a0, ep, 4);
                    memcpy(&a1, ep + len - 4u, 4);
                    memcpy(&b0, ptr, 4);
                    memcpy(&b1, ptr + len - 4u, 4);
                    eq = ((a0 ^ b0) | (a1 ^ b1)) == 0u;
                } else if (len <= 16u) {
                    uint64_t a0, a1, b0, b1;
                    memcpy(&a0, ep, 8);
                    memcpy(&a1, ep + len - 8u, 8);
                    memcpy(&b0, ptr, 8);
                    memcpy(&b1, ptr + len - 8u, 8);
                    eq = ((a0 ^ b0) | (a1 ^ b1)) == 0u;
                } else {
                    eq = (memcmp(ep, ptr, len) == 0);
                }
                if (likely(eq)) {
                    JS_REF_COUNT(es)++;
                    return JS_MKPTR(JS_TAG_STRING, es);
                }
            }
#if !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(QJS_DEBUGGER) && !defined(ENABLE_DUMPS)
            if (es && JS_REF_COUNT(es) == 1 && !es->atom_type &&
                es->kind == JS_STRING_KIND_NORMAL && !es->is_wide_char && !es->first_weak_ref) {
                JSMallocBlockHeader *eb = container_of(es, JSMallocBlockHeader, user_data);
                if (likely(eb->u.block_idx != JS_ARENA_FREE_NIL &&
                           eb->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT &&
                           (size_t)arena_block_sizes[eb->block_size_idx] -
                                   sizeof(JSMallocBlockHeader) >=
                               sizeof(JSString) + (size_t)len + 1u)) {
                    uint8_t *dst = (uint8_t *)&es[1];
                    memcpy(dst, ptr, len);
                    dst[len] = 0;
                    es->len = len;
                    es->hash = 0;
                    es->hash_next = 0;
                    e->hash = h;
                    e->len = len;
                    JS_REF_COUNT(es) = 2;
                    return JS_MKPTR(JS_TAG_STRING, es);
                }
            }
#endif
            JSValue cv = js_sub_string(ctx, str, st_i, en_i);
            if (likely(JS_VALUE_GET_TAG(cv) == JS_TAG_STRING)) {
                JSString *ns = JS_VALUE_GET_STRING(cv);
                sc = (TJitSubstrEntry *)jrt->substr_cache;
                if (!ns->is_wide_char && likely(sc != NULL)) {
                    e = &sc[h & 2047u];
                    es = e->s;
                    if (es) {
                        if (JS_REF_COUNT(es) > 1)
                            JS_REF_COUNT(es)--;
                        else if (!tjit_try_fast_free_str_rc1(rt, es))
                            JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, es));
                    }
                    JS_REF_COUNT(ns)++;
                    e->hash = h;
                    e->len = len;
                    e->s = ns;
                }
            }
            return cv;
        }
    }
#endif
    return js_sub_string(ctx, str, st_i, en_i);
}

static inline __attribute__((always_inline)) JSValue tjit_fast_regexp_match_dispatch(
    JSContext *ctx, JSValueConst str_val, JSValueConst rx_val, int check_sm_prop, int *p_ok)
{
    if (likely(JS_VALUE_GET_TAG(rx_val) == JS_TAG_OBJECT)) {
        JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
        if (likely(rx->class_id == JS_CLASS_REGEXP && rx->u.regexp.bytecode != NULL)) {
            if (!(lre_get_flags(str8(rx->u.regexp.bytecode)) & LRE_FLAG_GLOBAL))
                return tjit_fast_regexp_match_nonglobal(ctx, str_val, rx_val, check_sm_prop, p_ok);
        }
    }
    *p_ok = 0;
    return JS_UNDEFINED;
}

static __maybe_unused __attribute__((hot)) int tjit_fast_regexp_exec(JSContext *ctx, JSValue rx_val,
                                                                     JSValue str_val, JSValue *pret)
{
    int zbt_rc = tjit_fast_regexp_exec_zbt(ctx, rx_val, str_val, 0, pret);
    if (zbt_rc >= 0)
        return zbt_rc;
    if (unlikely(!tjit_af6_exec_enabled()))
        return -1;
    if (unlikely(JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(str_val) != JS_TAG_STRING || !ctx->regexp_result_shape))
        return -1;
    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    TJitRuntime *jrt_re = ctx->rt->tjit_rt;
    uint64_t pic_ep = ctx->rt->property_ic_epoch;
    if (likely(rx->shape == ctx->regexp_shape ||
               (jrt_re && pic_ep != 0 && rx->shape == (JSShape *)jrt_re->re_inst_clean_shape &&
                jrt_re->re_inst_clean_epoch == pic_ep && rx->class_id == JS_CLASS_REGEXP &&
                !rx->is_exotic))) {
        if (unlikely(JS_VALUE_GET_TAG(rx->prop[0].u.value) != JS_TAG_INT))
            return -1;
    } else {
        if (unlikely(JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_REGEXP]) != JS_TAG_OBJECT))
            return -1;
        JSObject *rproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
        if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic ||
                     rx->shape->proto != rproto || rx->shape->prop_count != 1 ||
                     get_shape_prop(rx->shape)[0].atom != JS_ATOM_lastIndex ||
                     (get_shape_prop(rx->shape)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) !=
                         JS_PROP_WRITABLE ||
                     JS_VALUE_GET_TAG(rx->prop[0].u.value) != JS_TAG_INT))
            return -1;
        if (jrt_re && pic_ep != 0 && (rx->shape->is_hashed & 1u)) {
            jrt_re->re_inst_clean_shape = (void *)rx->shape;
            jrt_re->re_inst_clean_epoch = pic_ep;
        }
    }
    uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    int re_flags = lre_get_flags(re_bc);
    int32_t raw_li = JS_VALUE_GET_INT(rx->prop[0].u.value);
    int last_idx = (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) ? (raw_li > 0 ? raw_li : 0) : 0;
    JSString *str = JS_VALUE_GET_STRING(str_val);
    uint8_t *str_buf = str8(str);
    int shift = str->is_wide_char;
    if (last_idx > str->len ||
        (!shift ? lre_rjit_sticky_reject8(re_bc, str_buf, last_idx, str->len) : 0)) {
        if (last_idx > str->len || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
            rx->prop[0].u.value = js_int32(0);
        *pret = JS_NULL;
        return 0;
    }
    if (unlikely((re_flags & LRE_FLAG_INDICES) != 0 || lre_get_groupnames(re_bc) != NULL))
        return -1;
    int alloc_cnt = lre_get_alloc_count(re_bc);
    int cap_cnt = lre_get_capture_count(re_bc);
    if (unlikely(alloc_cnt > 128 || cap_cnt <= 0 || cap_cnt > 64))
        return -1;
    uint8_t *small_cap[128];
    int rc_re = lre_exec(small_cap, re_bc, str_buf, last_idx, str->len, shift, ctx);
    if (unlikely(rc_re < 0))
        return -1;
    if (rc_re != 1) {
        if (rc_re == 2 || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
            rx->prop[0].u.value = js_int32(0);
        *pret = JS_NULL;
        return 0;
    }
    if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
        rx->prop[0].u.value = js_int32((int32_t)((small_cap[1] - str_buf) >> shift));
    int match_index = (int)((small_cap[0] - str_buf) >> shift);
    JS_REF_COUNT(str)++;
    JSValue obj;
    JSObject *arp = NULL;
#if !defined(FORCE_GC_AT_MALLOC)
    if (likely(cap_cnt <= 8 && jrt_re && qjs_tjit_pools_allowed(ctx->rt) &&
               jrt_re->re_res_pool_n > 0 && !ctx->rt->malloc_state.malloc_limit &&
               ctx->regexp_result_shape->prop_count == 4 && TJIT_NO_DUMP_FREE(ctx->rt))) {
        JSObject *cand = (JSObject *)jrt_re->re_res_pool[--jrt_re->re_res_pool_n];
        if (unlikely(cand->u.array.u1.size < cap_cnt)) {
            uint32_t arr_cap = (cap_cnt <= 4) ? 4u : 8u;
            JSValue *nv =
                (JSValue *)js_realloc(ctx, cand->u.array.u.values, sizeof(JSValue) * arr_cap);
            if (unlikely(!nv)) {
                jrt_re->re_res_pool[jrt_re->re_res_pool_n++] = cand;
                JS_FreeValue(ctx, str_val);
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            cand->u.array.u.values = nv;
            cand->u.array.u1.size = (int)arr_cap;
        }
        arp = cand;
        arp->class_id = JS_CLASS_ARRAY;
        arp->extensible = true;
        arp->free_mark = 0;
        arp->is_exotic = 1;
        arp->fast_array = 1;
        arp->is_constructor = 0;
        arp->is_uncatchable_error = 0;
        arp->tmp_mark = 0;
        arp->is_HTMLDDA = 0;
        arp->is_prototype = 0;
        arp->turbo_obj_flags &= 32u;
        arp->first_weak_ref = NULL;
        arp->u.array.count = 0;
        arp->shape = js_dup_shape(ctx->regexp_result_shape);
        arp->prop[0].u.value = js_int32(cap_cnt);
        arp->prop[1].u.value = js_int32(match_index);
        arp->prop[2].u.value = str_val;
        arp->prop[3].u.value = JS_UNDEFINED;
        JS_REF_COUNT(arp) = 1;
        add_gc_object(ctx->rt, &arp->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        obj = JS_MKPTR(JS_TAG_OBJECT, arp);
    }
#endif
    if (!arp) {
        JSProperty props[4];
        props[0].u.value = js_int32(cap_cnt);
        props[1].u.value = js_int32(match_index);
        props[2].u.value = str_val;
        props[3].u.value = JS_UNDEFINED;
        obj = JS_NewObjectFromShape(ctx, js_dup_shape(ctx->regexp_result_shape), JS_CLASS_ARRAY,
                                    props);
        if (unlikely(JS_IsException(obj))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        arp = JS_VALUE_GET_OBJ(obj);
        if (unlikely(expand_fast_array(ctx, arp, (uint32_t)(cap_cnt <= 4 ? 4 : cap_cnt)) < 0)) {
            JS_FreeValue(ctx, obj);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
    }
    /* Re-derive str_buf after allocations in case str is safe (str_val is rooted in obj->prop[2]) */
    str_buf = str8(str);
    JSValue *vals = arp->u.array.u.values;
    for (int i = 0; i < cap_cnt; i++) {
        uint8_t **m = &small_cap[2 * i];
        JSValue cv = JS_UNDEFINED;
        if (m[0] && m[1]) {
            int st_i = (int)((m[0] - str_buf) >> shift);
            int en_i = (int)((m[1] - str_buf) >> shift);
            if (st_i == en_i)
                cv = js_empty_string(ctx->rt);
            else if (!shift)
                cv = (en_i - st_i == 1)
                         ? tjit_new_char_fast(ctx, (uint32_t)str_buf[st_i])
                         : tjit_new_substr8_cached(ctx, str, str_buf + st_i, st_i, en_i);
            else
                cv = js_sub_string(ctx, str, st_i, en_i);
            if (unlikely(JS_IsException(cv))) {
                JS_FreeValue(ctx, obj);
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
        }
        vals[i] = cv;
        arp->u.array.count = (uint32_t)(i + 1);
    }
    *pret = obj;
    return 0;
}

static __maybe_unused int tjit_fast_string_match(JSContext *ctx, JSValue str_val, JSValue rx_val,
                                                 JSValue *pret)
{
    if (unlikely(JS_VALUE_GET_TAG(str_val) != JS_TAG_STRING ||
                 JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_REGEXP]) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_OBJECT]) != JS_TAG_OBJECT))
        return -1;
    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    JSObject *rproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (unlikely(rx->class_id != JS_CLASS_REGEXP || rx->is_exotic || rx->shape->proto != rproto ||
                 rx->shape->prop_count != 1))
        return -1;
    uint8_t *re_bc = str8(rx->u.regexp.bytecode);
    if (lre_get_flags(re_bc) & LRE_FLAG_GLOBAL)
        return -1;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || rt->property_ic_epoch == 0))
        return -1;
    if (unlikely(jrt->re_proto_clean_shape != (void *)rproto->shape ||
                 jrt->re_proto_clean_epoch != rt->property_ic_epoch ||
                 JS_VALUE_GET_TAG(rproto->prop[jrt->re_clean_sm_slot].u.value) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_OBJ(rproto->prop[jrt->re_clean_sm_slot].u.value) !=
                     (JSObject *)jrt->re_clean_sm_obj ||
                 JS_VALUE_GET_TAG(rproto->prop[jrt->re_clean_exec_slot].u.value) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_OBJ(rproto->prop[jrt->re_clean_exec_slot].u.value) !=
                     (JSObject *)jrt->re_clean_exec_obj ||
                 rproto->prop[jrt->re_clean_flags_slot].u.getset.getter !=
                     (JSObject *)jrt->re_clean_flags_obj)) {
        if (rproto->is_exotic ||
            rproto->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) ||
            rproto->shape->prop_count < 10)
            return -1;
        JSProperty *pr_m = NULL, *pr_e = NULL, *pr_f = NULL;
        JSShapeProperty *ps_m = find_own_property(&pr_m, rproto, JS_ATOM_Symbol_match);
        JSShapeProperty *ps_e = find_own_property(&pr_e, rproto, JS_ATOM_exec);
        JSShapeProperty *ps_f = find_own_property(&pr_f, rproto, JS_ATOM_flags);
        if (!ps_m || (ps_m->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            !JS_IsCFunction(ctx, pr_m->u.value, TJIT_CFUNC_REGEXP_MATCH, 0) || !ps_e ||
            (ps_e->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            !JS_IsCFunction(ctx, pr_e->u.value, js_regexp_exec, 0) || !ps_f ||
            (ps_f->flags & JS_PROP_TMASK) != JS_PROP_GETSET || !pr_f->u.getset.getter ||
            pr_f->u.getset.getter->class_id != JS_CLASS_C_FUNCTION ||
            pr_f->u.getset.getter->u.cfunc.c_function.getter != TJIT_CFUNC_REGEXP_GET_FLAGS)
            return -1;
        JSShapeProperty *all_ps = get_shape_prop(rproto->shape);
        for (int i = 0; i < rproto->shape->prop_count; i++) {
            if ((all_ps[i].flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                JSObject *go = rproto->prop[i].u.getset.getter;
                if (!go || go->class_id != JS_CLASS_C_FUNCTION)
                    return -1;
            }
        }
        rproto->is_prototype = true;
        JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])->is_prototype = true;
        jrt->re_clean_sm_slot = (uint32_t)(pr_m - rproto->prop);
        jrt->re_clean_exec_slot = (uint32_t)(pr_e - rproto->prop);
        jrt->re_clean_flags_slot = (uint32_t)(pr_f - rproto->prop);
        jrt->re_clean_sm_obj = (void *)JS_VALUE_GET_OBJ(pr_m->u.value);
        jrt->re_clean_exec_obj = (void *)JS_VALUE_GET_OBJ(pr_e->u.value);
        jrt->re_clean_flags_obj = (void *)pr_f->u.getset.getter;
        jrt->re_proto_clean_shape = (void *)rproto->shape;
        jrt->re_proto_clean_epoch = rt->property_ic_epoch;
    }
    return tjit_fast_regexp_exec(ctx, rx_val, str_val, pret);
}

static inline __attribute__((always_inline)) int
tjit_fast_regexp_test(JSContext *ctx, JSValueConst rx_val, JSValueConst str_val, JSValue *pret)
{
    int zbt_rc = tjit_fast_regexp_test_zbt(ctx, rx_val, str_val, 0, pret);
    if (zbt_rc >= 0)
        return zbt_rc;
    if (JS_VALUE_GET_TAG(rx_val) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(str_val) != JS_TAG_STRING)
        return -1;
    JSObject *rx = JS_VALUE_GET_OBJ(rx_val);
    JSObject *rproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    TJitRuntime *jrt_rt = ctx->rt->tjit_rt;
    if (likely(rx->class_id == JS_CLASS_REGEXP && !rx->is_exotic && rx->shape->proto == rproto &&
               rx->shape->prop_count == 1 && !rproto->is_exotic && jrt_rt &&
               get_shape_prop(rx->shape)[0].atom == JS_ATOM_lastIndex &&
               (get_shape_prop(rx->shape)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                   JS_PROP_WRITABLE &&
               JS_VALUE_GET_TAG(rx->prop[0].u.value) == JS_TAG_INT)) {
        JSProperty *epr = NULL;
        if (likely(jrt_rt->re_proto_cached == rproto &&
                   jrt_rt->re_exec_proto_shape == rproto->shape &&
                   jrt_rt->re_exec_slot < (uint32_t)rproto->shape->prop_count &&
                   get_shape_prop(rproto->shape)[jrt_rt->re_exec_slot].atom == JS_ATOM_exec &&
                   (get_shape_prop(rproto->shape)[jrt_rt->re_exec_slot].flags & JS_PROP_TMASK) ==
                       JS_PROP_NORMAL)) {
            epr = &rproto->prop[jrt_rt->re_exec_slot];
        } else {
            JSShapeProperty *eprs = find_own_property(&epr, rproto, JS_ATOM_exec);
            if (eprs && (eprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
                rproto->is_prototype = true;
                jrt_rt->re_proto_cached = rproto;
                jrt_rt->re_exec_proto_shape = rproto->shape;
                jrt_rt->re_exec_slot = (uint32_t)(epr - rproto->prop);
            } else {
                epr = NULL;
            }
        }
        JSObject *efn = (epr && JS_VALUE_GET_TAG(epr->u.value) == JS_TAG_OBJECT)
                            ? JS_VALUE_GET_OBJ(epr->u.value)
                            : NULL;
        if (likely(efn && efn->class_id == JS_CLASS_C_FUNCTION &&
                   efn->u.cfunc.cproto == JS_CFUNC_generic &&
                   efn->u.cfunc.c_function.generic == js_regexp_exec &&
                   efn->u.cfunc.realm == ctx)) {
            uint8_t *re_bc = str8(rx->u.regexp.bytecode);
            int alloc_cnt = lre_get_alloc_count(re_bc);
            if (likely(alloc_cnt <= 64)) {
                int re_flags = lre_get_flags(re_bc);
                int32_t raw_li = JS_VALUE_GET_INT(rx->prop[0].u.value);
                int last_idx = (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
                                   ? (raw_li > 0 ? raw_li : 0)
                                   : 0;
                JSString *str = JS_VALUE_GET_STRING(str_val);
                uint8_t *str_buf = str8(str);
                int shift = str->is_wide_char;
                if (last_idx > str->len ||
                    (!shift ? lre_rjit_sticky_reject8(re_bc, str_buf, last_idx, str->len) : 0)) {
                    if (last_idx > str->len || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
                        rx->prop[0].u.value = js_int32(0);
                    *pret = JS_FALSE;
                    return 0;
                }
                uint8_t *small_cap[64];
                int rc_re = lre_exec(small_cap, re_bc, str_buf, last_idx, str->len, shift, ctx);
                if (likely(rc_re >= 0)) {
                    if (rc_re == 1) {
                        if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
                            rx->prop[0].u.value =
                                js_int32((int32_t)((small_cap[1] - str_buf) >> shift));
                        *pret = JS_TRUE;
                    } else {
                        if (rc_re == 2 || (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)))
                            rx->prop[0].u.value = js_int32(0);
                        *pret = JS_FALSE;
                    }
                    return 0;
                }
            }
        }
    }
    return -1;
}

static inline int tjit_locale_compare_latin1_ok(void)
{
    static uint8_t mode = 0;
    uint8_t m = __atomic_load_n(&mode, __ATOMIC_RELAXED);
    if (unlikely(m == 0)) {
        m = getenv("QJS_DISABLE_LOCALE_COMPARE_LATIN1") ? 2 : 1;
        __atomic_store_n(&mode, m, __ATOMIC_RELAXED);
    }
    return m == 1;
}

static inline uint32_t tjit_map_flat_str_hash(JSString *str)
{
    uint32_t hash = str->hash;
    unsigned atom_type = str->atom_type;
    if (atom_type == JS_ATOM_TYPE_STRING || (!atom_type && hash))
        return hash;
    hash = hash_string(str, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK;
    if (!atom_type)
        str->hash = hash;
    return hash;
}

static inline uint32_t tjit_map_ptr_hash(JSContext *ctx, const void *ptr, uint32_t tag)
{
    return ((uint32_t)(((uint64_t)((uintptr_t)ptr ^ tag) * UINT64_C(0x61C8864680B583EB)) >> 32)) ^
           ctx->hash_seed;
}

static inline JSMapRecord *tjit_map_find_fast(JSContext *ctx, JSMapState *s, JSValue key,
                                              int *handled)
{
    int tag = JS_VALUE_GET_TAG(key);
    uint32_t mask = s->hash_size - 1;
    struct list_head *bucket, *el;
    if (tag == JS_TAG_STRING && !s->is_weak) {
        JSString *query = JS_VALUE_GET_STRING(key);
        uint32_t sh = tjit_map_flat_str_hash(query);
        uint32_t h = sh ^ ctx->hash_seed ^ hash32((uint32_t)JS_TAG_STRING);
        bucket = &s->hash_table[h & mask];
        list_for_each(el, bucket)
        {
            JSMapRecord *record = list_entry(el, JSMapRecord, hash_link);
            int ktag = JS_VALUE_GET_TAG(record->key);
            if (likely(ktag == JS_TAG_STRING)) {
                JSString *stored = JS_VALUE_GET_STRING(record->key);
                if (stored == query ||
                    (stored->len == query->len && tjit_map_flat_str_hash(stored) == sh &&
                     js_string_memcmp(stored, query, query->len) == 0)) {
                    *handled = 1;
                    return record;
                }
            } else if (unlikely(ktag == JS_TAG_STRING_ROPE)) {
                *handled = 0;
                return NULL;
            }
        }
        *handled = 1;
        return NULL;
    }
    if (tag == JS_TAG_OBJECT) {
        JSObject *obj = JS_VALUE_GET_OBJ(key);
        uint32_t h = tjit_map_ptr_hash(ctx, obj, (uint32_t)JS_TAG_OBJECT);
        bucket = &s->hash_table[h & mask];
        list_for_each(el, bucket)
        {
            JSMapRecord *record = list_entry(el, JSMapRecord, hash_link);
            if (likely(JS_VALUE_GET_TAG(record->key) == JS_TAG_OBJECT) &&
                JS_VALUE_GET_OBJ(record->key) == obj) {
                *handled = 1;
                return record;
            }
        }
        *handled = 1;
        return NULL;
    }
    if (tag == JS_TAG_INT && !s->is_weak) {
        int32_t iv = JS_VALUE_GET_INT(key);
        JSFloat64Union mu;
        mu.d = (double)iv;
        mu.u64 = ((mu.u64 ^ (mu.u64 >> 33)) ^ (uint64_t)(uint32_t)JS_TAG_FLOAT64) *
                 UINT64_C(0xff51afd7ed558ccd);
        uint32_t h =
            ((uint32_t)(((mu.u64 ^ (mu.u64 >> 33)) * UINT64_C(0xc4ceb9fe1a85ec53)) >> 32)) ^
            ctx->hash_seed;
        bucket = &s->hash_table[h & mask];
        list_for_each(el, bucket)
        {
            JSMapRecord *record = list_entry(el, JSMapRecord, hash_link);
            int ktag = JS_VALUE_GET_TAG(record->key);
            if (likely(ktag == JS_TAG_INT)) {
                if (JS_VALUE_GET_INT(record->key) == iv) {
                    *handled = 1;
                    return record;
                }
            } else if (ktag == JS_TAG_FLOAT64) {
                if (JS_VALUE_GET_FLOAT64(record->key) == (double)iv) {
                    *handled = 1;
                    return record;
                }
            }
        }
        *handled = 1;
        return NULL;
    }
    if (tag == JS_TAG_SYMBOL && !s->is_weak) {
        void *sym = JS_VALUE_GET_PTR(key);
        uint32_t h = tjit_map_ptr_hash(ctx, sym, (uint32_t)JS_TAG_SYMBOL);
        bucket = &s->hash_table[h & mask];
        list_for_each(el, bucket)
        {
            JSMapRecord *record = list_entry(el, JSMapRecord, hash_link);
            if (likely(JS_VALUE_GET_TAG(record->key) == JS_TAG_SYMBOL) &&
                JS_VALUE_GET_PTR(record->key) == sym) {
                *handled = 1;
                return record;
            }
        }
        *handled = 1;
        return NULL;
    }
    *handled = 0;
    return NULL;
}

static __maybe_unused void tjit_asm_unwind_exc(TJitState *cst, JSValue *stack_buf)
{
    if (cst->sf == NULL)
        tjit_lazy_init_leaf_sf(cst);
    JSContext *ctx = cst->ctx;
    JSRuntime *rt = ctx->rt;
    tjit_capture_backtrace_if_needed(ctx);
    if (cst->sf != NULL) {
        if (unlikely(cst->sf->var_ref_count != 0))
            tjit_close_var_refs_fast(rt, cst->sf);
        rt->current_stack_frame = cst->sf->prev_frame;
    }
    uint32_t vc = cst->b->var_count;
    JSValue *var_buf = cst->var_buf;
    for (uint32_t i = 0; i < vc; i++) {
        if (JS_VALUE_HAS_REF_COUNT(var_buf[i]))
            JS_FreeValue(ctx, var_buf[i]);
    }
    if (cst->arg_buf != (JSValue *)cst->argv) {
        uint32_t ac = cst->b->arg_count;
        for (uint32_t i = 0; i < ac; i++) {
            if (JS_VALUE_HAS_REF_COUNT(cst->arg_buf[i]))
                JS_FreeValue(ctx, cst->arg_buf[i]);
        }
    }
    tjit_unwind_stack_vals(ctx, cst->sp, stack_buf);
}

static __maybe_unused void tjit_asm_free_vals(JSContext *ctx, JSValue *vals, uint32_t n)
{
    JSRuntime *rt = ctx->rt;
    for (uint32_t i = 0; i < n; i++) {
        JSValue v = vals[i];
        vals[i] = JS_UNDEFINED;
        if (JS_VALUE_HAS_REF_COUNT(v)) {
            void *ptr = JS_VALUE_GET_PTR(v);
            if (JS_REF_COUNT(ptr) > 1) {
                if (unlikely(--JS_REF_COUNT(ptr) == 1 && JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT &&
                             (((JSObject *)ptr)->turbo_obj_flags & TJIT_TURBO_SELF_VREF)))
                    tjit_try_collapse_self_vref_rc1(rt, (JSObject *)ptr);
                continue;
            }
            int32_t tag = JS_VALUE_GET_TAG(v);
            if (tag == JS_TAG_OBJECT) {
                if (likely(tjit_try_fast_free_leaf_obj(rt, (JSObject *)ptr)))
                    continue;
            } else if (tag == JS_TAG_STRING) {
                if (likely(tjit_try_fast_free_str_rc1(rt, (JSString *)ptr)))
                    continue;
            } else if (tag == JS_TAG_BIG_INT) {
                JS_REF_COUNT(ptr) = 0;
                qjs_bigint_pool_put(rt, (JSBigInt *)ptr);
                continue;
            }
            JS_FreeValue(ctx, v);
        }
    }
}

/* Cold fallback & exception materializer for C1a Borrowed-Args / Borrowed-Func calls!
 * Converts zero-RC borrowed stack slots into standard owned references before entering
 * slow/non-eligible callees or caller exception stack unwind. */
static __maybe_unused void tjit_materialize_borrowed_call_frame(JSValue *argv, uint32_t argc,
                                                                uint32_t mode)
{
    if (mode & 2u) {
        for (uint32_t i = 0; i < argc; i++) {
            JSValue v = argv[i];
            if (JS_VALUE_HAS_REF_COUNT(v))
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
        }
    }
    if (mode & 4u) {
        JSValue fv = argv[-1];
        if (JS_VALUE_HAS_REF_COUNT(fv))
            JS_REF_COUNT(JS_VALUE_GET_PTR(fv))++;
    }
    if (mode & 8u) {
        JSValue tv = argv[-2];
        if (JS_VALUE_HAS_REF_COUNT(tv))
            JS_REF_COUNT(JS_VALUE_GET_PTR(tv))++;
    }
}

/* Shared Pure-ASM Direct JIT-to-JIT Call Stub (emitted once in W^X arena!).
 * ABI: RBX=caller TJitState*, R12=JSContext*, R13=caller sp, ESI=argc, EDX=is_method, RCX=caller pc.
 * Preserves RBX, R12, R14, R15; updates R13; returns EAX=0 (ok) or EAX=1 (exception). */

/* Bytecode-verified Euclidean modulo fast helper:
 * Executes: b = (argc >= 2 && !JS_IsUndefined(argv[1])) ? argv[1] : var_refs[vref_obj]->(atom);
 *           res = argv[0] % b; return res >= 0n ? res : b + res;
 * Returns: 0 = ok (call_argv[-1] = result, args & func_obj released),
 *          1 = JS exception,
 *         -1 = fallback cleanly to normal direct_call_stub! */
/* F3-3a: Lazy JSStackFrame materialization for TJIT_FLAG_LEAF_PURE frames (cold slow/exception paths only).
 * In a 744B LEAF_PURE frame:
 *   [st - 96]  = reserved JSStackFrame (96B)
 *   [st + 160] = argc (704 - 544)
 *   [st + 184] = caller_st (728 - 544)
 *   [st + 192] = caller_pc (736 - 544) */
static __maybe_unused void tjit_materialize_thin_self_chain(TJitState *leaf_st)
{
    if (!leaf_st || (((uintptr_t)leaf_st & 1u) != 0u))
        return;
    const int32_t sf_bytes = (int32_t)((sizeof(JSStackFrame) + 15u) & ~(size_t)15u);
    if (unlikely(leaf_st->ctx == NULL)) {
        /* Defensive: leaf_st is normally materialized by thin_mat_lbl before calling C */
        JSObject *lfn = (JS_VALUE_GET_TAG(leaf_st->func_obj) == JS_TAG_OBJECT)
                            ? JS_VALUE_GET_OBJ(leaf_st->func_obj)
                            : NULL;
        JSFunctionBytecode *lb = (lfn && lfn->class_id == JS_CLASS_BYTECODE_FUNCTION)
                                     ? lfn->u.func.function_bytecode
                                     : NULL;
        if (lb && lb->realm) {
            uint8_t *lraw = (uint8_t *)leaf_st;
            uint16_t lcst = *(uint16_t *)(lraw + 160);
            uint16_t lstk = *(uint16_t *)(lraw + 162);
            uint8_t *lfsp = lraw - lcst;
            leaf_st->ctx = lb->realm;
            leaf_st->b = lb;
            leaf_st->var_buf = (lb->var_count > 0)
                                   ? (JSValue *)(lraw - sf_bytes - (int32_t)lb->var_count * 16)
                                   : (JSValue *)(lraw - sf_bytes);
            leaf_st->stack_buf = (JSValue *)(lfsp + lstk);
            leaf_st->sp = leaf_st->stack_buf;
            leaf_st->cpool = lb->cpool;
            leaf_st->var_refs = lfn->u.func.var_refs;
            leaf_st->this_obj = JS_UNDEFINED;
            leaf_st->new_target = JS_UNDEFINED;
            leaf_st->argv = (JSValueConst *)leaf_st->arg_buf;
            leaf_st->argc = (int32_t)lb->arg_count;
            leaf_st->exit_kind = TJIT_EXIT_RETURN;
            *(int32_t *)(lraw + 160) = leaf_st->argc;
            lraw[164] &= (uint8_t)~TJIT_CALL_MODE_THIN_SELF;
            *(uint64_t *)(lraw + TJIT_FOLDED_INV_SP_OFF) = ~(uint64_t)(uintptr_t)lfsp;
        }
    }
    TJitState *child = leaf_st;
    while (child && (((uintptr_t)child & 1u) == 0u) && child->sf == NULL) {
        uint8_t *craw = (uint8_t *)child;
        TJitState *p = *(TJitState **)(craw + 184);
        if (!p || (((uintptr_t)p & 1u) != 0u))
            break;
        if (p->ctx == NULL) {
            JSObject *pfn = (JS_VALUE_GET_TAG(p->func_obj) == JS_TAG_OBJECT)
                                ? JS_VALUE_GET_OBJ(p->func_obj)
                                : NULL;
            JSFunctionBytecode *pb = (pfn && pfn->class_id == JS_CLASS_BYTECODE_FUNCTION)
                                         ? pfn->u.func.function_bytecode
                                         : NULL;
            if (!pb || !pb->realm)
                break;
            uint8_t *praw = (uint8_t *)p;
            uint16_t cst_off = *(uint16_t *)(praw + 160);
            uint16_t stk_off = *(uint16_t *)(praw + 162);
            uint8_t *fsp = praw - cst_off;
            p->ctx = pb->realm;
            p->b = pb;
            p->var_buf =
                (pb->var_count > 0) ? *(JSValue **)(craw + 168) : (JSValue *)(praw - sf_bytes);
            p->arg_buf = *(JSValue **)(craw + 176);
            p->stack_buf = (JSValue *)(fsp + stk_off);
            p->sp = p->stack_buf;
            p->cpool = pb->cpool;
            p->var_refs = pfn->u.func.var_refs;
            p->this_obj = JS_UNDEFINED;
            p->new_target = JS_UNDEFINED;
            p->argv = (JSValueConst *)p->arg_buf;
            p->argc = (int32_t)pb->arg_count;
            p->exit_kind = TJIT_EXIT_RETURN;
            *(int32_t *)(praw + 160) = p->argc;
            praw[164] &= (uint8_t)~TJIT_CALL_MODE_THIN_SELF;
            *(uint64_t *)(praw + TJIT_FOLDED_INV_SP_OFF) = ~(uint64_t)(uintptr_t)fsp;
        }
        child = p;
    }
}

static __maybe_unused void tjit_lazy_init_leaf_sf(TJitState *st)
{
    if (st->sf != NULL)
        return;
    tjit_materialize_thin_self_chain(st);
    uint8_t *raw = (uint8_t *)st;
    TJitState *caller_st = *(TJitState **)(raw + 184);
    uint8_t *caller_pc = *(uint8_t **)(raw + 192);
    JSRuntime *rt = st->ctx->rt;
    if (unlikely(((uintptr_t)caller_st & 1u) != 0)) {
        TJitLazyHOFFrameCtx *hof = (TJitLazyHOFFrameCtx *)((uintptr_t)caller_st & ~(uintptr_t)1u);
        if (!hof->linked) {
            if (hof->caller_st) {
                if (hof->caller_st->sf == NULL)
                    tjit_lazy_init_leaf_sf(hof->caller_st);
                if (hof->caller_st->pc)
                    hof->caller_st->sf->cur_pc = hof->caller_st->pc;
            }
            memset(&hof->c_sf, 0, sizeof(hof->c_sf));
            hof->c_sf.prev_frame = rt->current_stack_frame;
            hof->c_sf.cur_func = hof->cur_func;
            hof->c_sf.arg_buf = hof->arg_buf;
            hof->c_sf.arg_count = hof->arg_count;
            rt->current_stack_frame = &hof->c_sf;
            hof->linked = 1;
        }
    } else if (caller_st && caller_pc) {
        if (caller_st->sf == NULL)
            tjit_lazy_init_leaf_sf(caller_st);
        caller_st->pc = caller_pc;
        caller_st->sf->cur_pc = caller_pc + 1;
    }
    JSStackFrame *sf = (JSStackFrame *)(raw - sizeof(JSStackFrame));
    JSFunctionBytecode *b = st->b;
    if (b && b->tjit_code && (b->tjit_code->flags & TJIT_FLAG_LAZY_VREFS) && b->var_ref_count > 0 &&
        b->var_ref_count <= 8) {
        JSVarRef **vrefs = (JSVarRef **)(raw - sizeof(JSStackFrame) - 8 * sizeof(JSVarRef *));
        memset(vrefs, 0, 8 * sizeof(JSVarRef *));
        sf->var_refs = vrefs;
        sf->var_ref_count = b->var_ref_count;
    } else {
        sf->var_refs = NULL;
        sf->var_ref_count = 0;
    }
    sf->cur_sp = NULL;
    sf->cur_gc_obj = NULL;
    sf->prev_frame = rt->current_stack_frame;
    sf->cur_func = st->func_obj;
    sf->arg_buf = st->arg_buf;
    sf->var_buf = st->var_buf;
    sf->cur_pc = st->pc ? st->pc : b->byte_code_buf;
    sf->arg_count = (uint16_t)((st->arg_buf != (JSValue *)st->argv && (int)b->arg_count > st->argc)
                                   ? b->arg_count
                                   : st->argc);
    sf->is_strict_mode = b->is_strict_mode;
    sf->is_constructor = !JS_IsUndefined(st->new_target);
    rt->current_stack_frame = sf;
    st->sf = sf;
#ifdef QJS_DEBUGGER
    tjit_dbg_record_elided_argc(rt->tjit_rt, sf, b, st->var_buf, st->arg_buf, st->argc);
#endif
}

static __maybe_unused int tjit_slow_inline_tdz(TJitState *st)
{
    tjit_ensure_leaf_sf_pc(st, 0);
    JS_ThrowReferenceError(st->ctx, "variable is not initialized");
    return 1;
}

static __maybe_unused int tjit_slow_inline_get_field(TJitState *st, JSFunctionBytecode *cb,
                                                     uint32_t ip, uint32_t call_sz)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSAtom atom = (JSAtom)get_u32(cb->byte_code_buf + ip + 1);
    JSValue pval;
    if (JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_OBJECT &&
        tjit_try_fast_get_prim_proto_prop(ctx, sp[-1], atom, &pval)) {
        tjit_dec_or_free_val(ctx, sp[-1]);
        sp[-1] = pval;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, call_sz);
#ifdef QJS_PROPERTY_IC
    JSValue val = js_property_ic_get(ctx, cb, cb->byte_code_buf + ip, sp[-1], atom);
#else
    JSValue val = JS_GetProperty(ctx, sp[-1], atom);
#endif
    if (unlikely(JS_IsException(val))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    JS_FreeValue(ctx, sp[-1]);
    sp[-1] = val;
    return 0;
}

static __maybe_unused int tjit_slow_inline_put_field(TJitState *st, JSFunctionBytecode *cb,
                                                     uint32_t ip, uint32_t call_sz)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSAtom atom = (JSAtom)get_u32(cb->byte_code_buf + ip + 1);
    JSValue obj = sp[-2];
    JSValue val = sp[-1];
    tjit_ensure_leaf_sf_pc(st, call_sz);
    bool saved_strict = st->sf->is_strict_mode;
    st->sf->is_strict_mode = cb->is_strict_mode;
#ifdef QJS_PROPERTY_IC
    int rc = js_property_ic_put(ctx, cb, cb->byte_code_buf + ip, obj, atom, val);
#else
    int rc =
        JS_SetPropertyInternal(ctx, obj, atom, val, obj, cb->is_strict_mode ? JS_PROP_THROW : 0);
#endif
    st->sf->is_strict_mode = saved_strict;
    JS_FreeValue(ctx, obj);
    st->sp = sp - 2;
    if (unlikely(rc < 0)) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    return 0;
}

static __maybe_unused void tjit_free_inline_scratch(JSContext *ctx, JSValue *slots, int count)
{
    for (int i = 0; i < count; i++) {
        JSValue v = slots[i];
        if (JS_VALUE_GET_TAG(v) != JS_TAG_UNDEFINED) {
            slots[i] = JS_UNDEFINED;
            JS_FreeValue(ctx, v);
        }
    }
}

/* F3-5: Exact ECMA-262 ToInt32(Float64) bit extraction when cvttsd2si64 overflows [INT64_MIN..INT64_MAX] */
static __maybe_unused int32_t tjit_f64_bits_to_int32(uint64_t u)
{
    int e = (int)((u >> 52) & 0x7ffu) - 1023;
    if (e < 0 || e > 83)
        return 0;
    uint64_t m = (u & UINT64_C(0x000fffffffffffff)) | UINT64_C(0x0010000000000000);
    uint32_t r = (e <= 52) ? (uint32_t)(m >> (52 - e)) : (uint32_t)(m << (e - 52));
    return (u >> 63) ? (int32_t)(0u - r) : (int32_t)r;
}

static inline int tjit_hex_nibble(uint8_t c)
{
    if ((uint32_t)(c - '0') <= 9u)
        return (int)(c - '0');
    uint8_t lc = c | 0x20u;
    if ((uint32_t)(lc - 'a') <= 5u)
        return (int)(lc - 'a' + 10);
    return -1;
}

static inline const uint8_t *tjit_str8_ptr(const JSString *s)
{
    if (s->kind == JS_STRING_KIND_NORMAL)
        return (const uint8_t *)s + sizeof(JSString);
    if (s->kind == JS_STRING_KIND_SLICE) {
        const JSStringSlice *sl = (const JSStringSlice *)((const uint8_t *)s + sizeof(JSString));
        return (const uint8_t *)sl->parent + sizeof(JSString) + sl->start;
    }
    if (s->kind == JS_STRING_KIND_INDIRECT)
        return *(const uint8_t *const *)((const uint8_t *)s + sizeof(JSString));
    return NULL;
}

/* Fast parseInt(str, 16) for 8-bit strings without C-string copy or js_atof */
static __maybe_unused int tjit_fast_parse_hex(JSContext *ctx, JSValue s_val, JSValue r_val,
                                              JSValue *out)
{
    if (JS_VALUE_GET_TAG(s_val) != JS_TAG_STRING || JS_VALUE_GET_TAG(r_val) != JS_TAG_INT ||
        JS_VALUE_GET_INT(r_val) != 16)
        return 0;
    JSString *s = JS_VALUE_GET_STRING(s_val);
    uint32_t len = (uint32_t)s->len;
    if (s->is_wide_char || len == 0 || len > 7)
        return 0;
    const uint8_t *p = tjit_str8_ptr(s);
    if (!p)
        return 0;
    if (len == 2) {
        int d0 = tjit_hex_nibble(p[0]), d1 = tjit_hex_nibble(p[1]);
        if (likely(d0 >= 0 && d1 >= 0)) {
            *out = JS_NewInt32(ctx, (d0 << 4) | d1);
            return 1;
        }
        return 0;
    }
    int32_t acc = 0;
    uint32_t i = 0;
    if (len >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        if (len == 2)
            return 0;
        i = 2;
    }
    int d0 = tjit_hex_nibble(p[i]);
    if (d0 < 0)
        return 0;
    acc = d0;
    for (i++; i < len; i++) {
        int d = tjit_hex_nibble(p[i]);
        if (d < 0)
            break;
        acc = (acc << 4) | d;
    }
    *out = JS_NewInt32(ctx, acc);
    return 1;
}

/* AF-4: Fast parseInt(str[, radix]) for 8-bit decimal & hex strings (0 C-string allocs!) */
static __maybe_unused int tjit_fast_parse_int(JSContext *ctx, int argc, JSValue *call_argv,
                                              JSValue *out)
{
    if (argc < 1)
        return 0;
    if (JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) {
        if (argc == 1 || JS_IsUndefined(call_argv[1]) ||
            (JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_INT &&
             (JS_VALUE_GET_INT(call_argv[1]) == 10 || JS_VALUE_GET_INT(call_argv[1]) == 0))) {
            *out = call_argv[0];
            return 1;
        }
        return 0;
    }
    if (JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_STRING)
        return 0;
    int32_t radix = 0;
    if (argc >= 2 && !JS_IsUndefined(call_argv[1])) {
        if (JS_VALUE_GET_TAG(call_argv[1]) != JS_TAG_INT)
            return 0;
        radix = JS_VALUE_GET_INT(call_argv[1]);
        if (radix == 16)
            return tjit_fast_parse_hex(ctx, call_argv[0], call_argv[1], out);
        if (radix != 0 && radix != 10)
            return 0;
    }
    JSString *s = JS_VALUE_GET_STRING(call_argv[0]);
    if (s->is_wide_char || s->len == 0)
        return 0;
    const uint8_t *p = tjit_str8_ptr(s);
    if (!p)
        return 0;
    uint32_t len = (uint32_t)s->len, i = 0;
    while (i < len && (p[i] == ' ' || (uint32_t)(p[i] - 9) <= 4u || p[i] == 0xa0))
        i++;
    if (i >= len)
        return 0;
    int neg = 0;
    if (p[i] == '+' || p[i] == '-') {
        neg = (p[i] == '-');
        i++;
        if (i >= len)
            return 0;
    }
    if (radix == 0 && i + 1 < len && p[i] == '0' && (p[i + 1] == 'x' || p[i + 1] == 'X'))
        return 0;
    if ((uint32_t)(p[i] - '0') > 9u) {
        *out = JS_NAN;
        return 1;
    }
    int64_t acc = 0;
    uint32_t start_d = i;
    while (i < len && (uint32_t)(p[i] - '0') <= 9u) {
        if (i - start_d >= 10u)
            return 0; /* >10 digits -> let js_atof round Float64 accurately */
        acc = acc * 10 + (p[i] - '0');
        i++;
    }
    if (neg) {
        if (acc == 0) {
            *out = js_float64(-0.0);
            return 1;
        }
        acc = -acc;
    }
    *out =
        (acc >= INT32_MIN && acc <= INT32_MAX) ? js_int32((int32_t)acc) : js_float64((double)acc);
    return 1;
}

static inline void tjit_ensure_sf_for_cfunc(TJitState *st)
{
    if (st) {
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
    }
}

/* ============================================================================
 * Per-Family O(1) Direct Builtin Fast Paths & Borrow-Aware Commit Protocol
 *
 * call_mode bit layout:
 *   bit 0 (1): is_method (call_argv[-2] holds receiver this_val)
 *   bit 1 (2): BORROW_ARGV (call_argv[0..argc-1] borrowed from caller frame)
 *   bit 2 (4): BORROW_FUNC (call_argv[-1] borrowed from caller frame)
 *   bit 3 (8): BORROW_THIS (call_argv[-2] borrowed from caller frame)
 * ============================================================================ */

static inline int tjit_cf_commit_ok(JSContext *ctx, JSObject *fn, JSValue *call_argv, int argc,
                                    int call_mode, JSValue res)
{
    if (!(call_mode & 2)) {
        if (argc == 1) {
            tjit_dec_or_free_val(ctx, call_argv[0]);
        } else if (argc == 2) {
            tjit_dec_or_free_val(ctx, call_argv[0]);
            tjit_dec_or_free_val(ctx, call_argv[1]);
        } else if (argc > 2) {
            for (int i = 0; i < argc; i++)
                tjit_dec_or_free_val(ctx, call_argv[i]);
        }
    }
    if (!(call_mode & 4)) {
        if (likely(JS_REF_COUNT(fn) > 1))
            JS_REF_COUNT(fn)--;
        else
            tjit_asm_free_obj(ctx, fn);
    }
    if (call_mode & 1) {
        if (!(call_mode & 8))
            tjit_dec_or_free_val(ctx, call_argv[-2]);
        tjit_copy_jsval_gpr(&call_argv[-2], &res);
    } else {
        tjit_copy_jsval_gpr(&call_argv[-1], &res);
    }
    return 0;
}

static __attribute__((cold, noinline)) int
tjit_cf_commit_exc(JSContext *ctx, TJitState *st, JSValue *call_argv, int argc, int call_mode)
{
    tjit_ensure_sf_for_cfunc(st);
    if ((call_mode & 14) != 0)
        tjit_materialize_borrowed_call_frame(call_argv, (uint32_t)argc, (uint32_t)call_mode);
    tjit_capture_backtrace_if_needed(ctx);
    return 1;
}

static inline JSString *tjit_cf_flat_str(JSContext *ctx, TJitState *st, JSValueConst v,
                                         JSValue *p_owned, int *p_exc)
{
    (void)st;
    int tag = JS_VALUE_GET_TAG(v);
    if (likely(tag == JS_TAG_STRING)) {
        *p_owned = JS_UNDEFINED;
        return JS_VALUE_GET_STRING(v);
    }
    if (tag == JS_TAG_STRING_ROPE) {
        JSValue flat = js_linearize_string_rope(ctx, v);
        if (unlikely(JS_IsException(flat))) {
            *p_owned = JS_UNDEFINED;
            *p_exc = 1;
            return NULL;
        }
        *p_owned = flat;
        return JS_VALUE_GET_STRING(flat);
    }
    *p_owned = JS_UNDEFINED;
    return NULL;
}

static inline int tjit_cf_to_clamped_idx(JSValueConst v, int32_t len, int32_t def_val, int32_t *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (likely(tag == JS_TAG_INT)) {
        *out = JS_VALUE_GET_INT(v);
        return 1;
    }
    if (tag == JS_TAG_UNDEFINED) {
        *out = def_val;
        return 1;
    }
    if (tag == JS_TAG_FLOAT64) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (isnan(d)) {
            *out = 0;
        } else if (d > (double)len) {
            *out = len + 1;
        } else if (d < -(double)len - 1.0) {
            *out = -len - 1;
        } else {
            *out = (int32_t)d;
        }
        return 1;
    }
    return 0;
}

/* 1. String.prototype.slice / substring / substr (with Rope & Float64 index support) */
static inline int tjit_fast_cf_string_sub(JSContext *ctx, TJitState *st, JSObject *fn,
                                          JSValueConst tval, int argc, JSValue *call_argv,
                                          JSValue *pret)
{
    JSCFunction *gf0 = fn->u.cfunc.c_function.generic;
    if (likely(JS_VALUE_GET_TAG(tval) == JS_TAG_STRING && gf0 != js_string_substr &&
               (unsigned)argc >= 1u && (unsigned)argc <= 2u &&
               JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT &&
               (argc == 1 || JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_INT))) {
        JSString *s0 = JS_VALUE_GET_STRING(tval);
        if (likely(!s0->is_wide_char)) {
            int32_t len0 = (int32_t)s0->len;
            int32_t a0 = JS_VALUE_GET_INT(call_argv[0]);
            int32_t b0 = (argc == 2) ? JS_VALUE_GET_INT(call_argv[1]) : len0;
            int32_t st_i, en_i;
            if (gf0 == js_string_slice) {
                st_i = (a0 < 0) ? ((len0 + a0 > 0) ? (len0 + a0) : 0) : ((a0 < len0) ? a0 : len0);
                en_i = (b0 < 0) ? ((len0 + b0 > 0) ? (len0 + b0) : 0) : ((b0 < len0) ? b0 : len0);
            } else {
                if (a0 < 0)
                    a0 = 0;
                else if (a0 > len0)
                    a0 = len0;
                if (b0 < 0)
                    b0 = 0;
                else if (b0 > len0)
                    b0 = len0;
                st_i = (a0 <= b0) ? a0 : b0;
                en_i = (a0 <= b0) ? b0 : a0;
            }
            int32_t slen = en_i - st_i;
            if (slen <= 0) {
                *pret = js_empty_string(ctx->rt);
                return 0;
            }
            if (slen == len0) {
                JS_REF_COUNT(s0)++;
                *pret = tval;
                return 0;
            }
            JSValue r0 =
                (slen == 1)
                    ? tjit_new_char_fast(ctx, (uint32_t)str8(s0)[st_i])
                    : ((slen <= 48) ? tjit_new_substr8_cached(ctx, s0, str8(s0) + st_i, st_i, en_i)
                                    : js_sub_string(ctx, s0, st_i, en_i));
            if (unlikely(JS_IsException(r0)))
                return 1;
            *pret = r0;
            return 0;
        }
    }
    int exc = 0;
    JSValue owned = JS_UNDEFINED;
    JSString *s = tjit_cf_flat_str(ctx, st, tval, &owned, &exc);
    if (!s)
        return exc ? 1 : -1;

    int32_t len = (int32_t)s->len;
    int32_t a = 0, b2 = len;
    JSCFunction *gf = fn->u.cfunc.c_function.generic;

    if (argc >= 1 && !tjit_cf_to_clamped_idx(call_argv[0], len, 0, &a)) {
        JS_FreeValue(ctx, owned);
        return -1;
    }
    if (gf == js_string_substr) {
        int32_t st_i = (a < 0) ? ((len + a > 0) ? (len + a) : 0) : ((a < len) ? a : len);
        int32_t rem = len - st_i;
        int32_t n = rem;
        if (argc >= 2 && !JS_IsUndefined(call_argv[1])) {
            if (!tjit_cf_to_clamped_idx(call_argv[1], len, rem, &n)) {
                JS_FreeValue(ctx, owned);
                return -1;
            }
            if (n < 0)
                n = 0;
            else if (n > rem)
                n = rem;
        }
        int32_t en_i = st_i + n;
        JSValue res;
        if (st_i >= en_i) {
            JS_FreeValue(ctx, owned);
            *pret = js_empty_string(ctx->rt);
            return 0;
        }
        if (st_i == 0 && en_i == len) {
            *pret = JS_IsUndefined(owned) ? JS_DupValue(ctx, tval) : owned;
            return 0;
        }
        if (en_i - st_i == 1 && !s->is_wide_char)
            res = tjit_new_char_fast(ctx, (uint32_t)str8(s)[st_i]);
        else if (!s->is_wide_char && (en_i - st_i) <= 48)
            res = tjit_new_substr8_cached(ctx, s, str8(s) + st_i, st_i, en_i);
        else
            res = js_sub_string(ctx, s, st_i, en_i);
        JS_FreeValue(ctx, owned);
        if (unlikely(JS_IsException(res)))
            return 1;
        *pret = res;
        return 0;
    }

    if (argc >= 2 && !tjit_cf_to_clamped_idx(call_argv[1], len, len, &b2)) {
        JS_FreeValue(ctx, owned);
        return -1;
    }

    int32_t st_i, en_i;
    if (gf == js_string_slice) {
        st_i = (a < 0) ? ((len + a > 0) ? (len + a) : 0) : ((a < len) ? a : len);
        en_i = (b2 < 0) ? ((len + b2 > 0) ? (len + b2) : 0) : ((b2 < len) ? b2 : len);
    } else {
        if (a < 0)
            a = 0;
        else if (a > len)
            a = len;
        if (b2 < 0)
            b2 = 0;
        else if (b2 > len)
            b2 = len;
        st_i = (a <= b2) ? a : b2;
        en_i = (a <= b2) ? b2 : a;
    }

    if (st_i >= en_i) {
        JS_FreeValue(ctx, owned);
        *pret = js_empty_string(ctx->rt);
        return 0;
    }
    if (st_i == 0 && en_i == len) {
        *pret = JS_IsUndefined(owned) ? JS_DupValue(ctx, tval) : owned;
        return 0;
    }
    JSValue res;
    if (en_i - st_i == 1 && !s->is_wide_char)
        res = tjit_new_char_fast(ctx, (uint32_t)str8(s)[st_i]);
    else if (!s->is_wide_char && (en_i - st_i) <= 48)
        res = tjit_new_substr8_cached(ctx, s, str8(s) + st_i, st_i, en_i);
    else
        res = js_sub_string(ctx, s, st_i, en_i);
    JS_FreeValue(ctx, owned);
    if (unlikely(JS_IsException(res)))
        return 1;
    *pret = res;
    return 0;
}

/* 2. String.prototype.toLowerCase / toUpperCase / trim / trimStart / trimEnd / toString / valueOf */
static inline int tjit_fast_cf_string_case_trim(JSContext *ctx, TJitState *st, JSObject *fn,
                                                JSValueConst tval, JSValue *pret)
{
    int exc = 0;
    JSValue owned = JS_UNDEFINED;
    JSString *s = tjit_cf_flat_str(ctx, st, tval, &owned, &exc);
    if (!s)
        return exc ? 1 : -1;

    if (fn->u.cfunc.cproto == JS_CFUNC_generic) {
        *pret = JS_IsUndefined(owned) ? JS_DupValue(ctx, tval) : owned;
        return 0;
    }

    int mg = fn->u.cfunc.magic;
    if (fn->u.cfunc.c_function.generic_magic == js_string_trim) {
        if (likely(!s->is_wide_char)) {
            int len = (int)s->len, a = 0, b = len;
            const uint8_t *buf = str8(s);
            if ((mg & 1) && len > 0 && buf[0] <= 0xa0u) {
                while (a < len && lre_is_space(buf[a]))
                    a++;
            }
            if ((mg & 2) && b > a && buf[b - 1] <= 0xa0u) {
                while (b > a && lre_is_space(buf[b - 1]))
                    b--;
            }
            if (a == 0 && b == len) {
                *pret = JS_IsUndefined(owned) ? JS_DupValue(ctx, tval) : owned;
                return 0;
            }
            if (a >= b) {
                JS_FreeValue(ctx, owned);
                *pret = js_empty_string(ctx->rt);
                return 0;
            }
            JSValue sub = js_sub_string(ctx, s, a, b);
            JS_FreeValue(ctx, owned);
            if (unlikely(JS_IsException(sub)))
                return 1;
            *pret = sub;
            return 0;
        }
        JS_FreeValue(ctx, owned);
        return -1;
    }

    /* js_string_toLowerCase (mg=1: lower, mg=0: upper) */
    if (!s->is_wide_char) {
        const uint8_t *src = str8(s);
        uint32_t len = (uint32_t)s->len;
        uint8_t lo = mg ? 'A' : 'a', hi = mg ? 'Z' : 'z';
        int needs_conv = 0, ascii_ok = 1;
        for (uint32_t i = 0; i < len; i++) {
            uint8_t ch = src[i];
            if (unlikely(ch >= 0x80u)) {
                ascii_ok = 0;
                break;
            }
            if (ch >= lo && ch <= hi)
                needs_conv = 1;
        }
        if (ascii_ok) {
            if (!needs_conv) {
                *pret = JS_IsUndefined(owned) ? JS_DupValue(ctx, tval) : owned;
                return 0;
            }
            JSString *dst = js_alloc_string(ctx, (int)len, 0);
            if (unlikely(!dst)) {
                JS_FreeValue(ctx, owned);
                return 1;
            }
            src = str8(s);
            uint8_t *out = str8(dst);
            for (uint32_t i = 0; i < len; i++) {
                uint8_t ch = src[i];
                out[i] = (uint8_t)((ch >= lo && ch <= hi) ? (ch ^ 0x20u) : ch);
            }
            out[len] = 0;
            JS_FreeValue(ctx, owned);
            *pret = JS_MKPTR(JS_TAG_STRING, dst);
            return 0;
        }
    }
    JS_FreeValue(ctx, owned);
    return -1;
}

/* 3. String.prototype.indexOf / lastIndexOf / includes / startsWith / endsWith (1..2 args + Rope) */
static inline int tjit_fast_cf_string_search(JSContext *ctx, TJitState *st, JSObject *fn,
                                             JSValueConst tval, int argc, JSValue *call_argv,
                                             JSValue *pret)
{
    /* AG3 + AH3c: Zero-overhead inline 8-bit flat indexOf / includes / startsWith / endsWith + O(1) wide-needle reject */
    if (likely(JS_VALUE_GET_TAG(tval) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_STRING)) {
        JSCFunctionType cf_u = fn->u.cfunc.c_function;
        int mg0 = fn->u.cfunc.magic;
        int is_idxof = (cf_u.generic_magic == js_string_indexOf && mg0 == 0);
        int is_incl =
            (!is_idxof && cf_u.generic_magic == js_string_includes && (unsigned)mg0 <= 2u);
        if (likely(is_idxof || is_incl)) {
            JSString *ts0 = JS_VALUE_GET_STRING(tval);
            if (likely(!ts0->is_wide_char)) {
                int hlen = (int)ts0->len;
                int a1_ok = (argc == 1);
                int pos = (is_incl && mg0 == 2) ? hlen : 0;
                if (!a1_ok) {
                    int a1_tag = JS_VALUE_GET_TAG(call_argv[1]);
                    if (likely(a1_tag == JS_TAG_INT)) {
                        pos = JS_VALUE_GET_INT(call_argv[1]);
                        a1_ok = 1;
                    } else if (a1_tag == JS_TAG_UNDEFINED) {
                        a1_ok = 1;
                    }
                }
                if (likely(a1_ok)) {
                    JSString *ns0 = JS_VALUE_GET_STRING(call_argv[0]);
                    int nlen = (int)ns0->len;
                    if (pos < 0)
                        pos = 0;
                    else if (pos > hlen)
                        pos = hlen;
                    if (likely(!ns0->is_wide_char)) {
                        if (is_idxof) {
                            if (nlen == 1) {
                                if (pos >= hlen) {
                                    *pret = JS_NewInt32(ctx, -1);
                                    return 0;
                                }
                                int rel = tjit_arch_simd_memchr8_short_first(
                                    str8(ts0) + pos, hlen - pos, str8(ns0)[0]);
                                *pret = JS_NewInt32(ctx, rel >= 0 ? (pos + rel) : -1);
                                return 0;
                            }
                            if (nlen == 0) {
                                *pret = JS_NewInt32(ctx, pos);
                                return 0;
                            }
                            if (pos + nlen > hlen) {
                                *pret = JS_NewInt32(ctx, -1);
                                return 0;
                            }
                            int rel = tjit_arch_simd_memmem8(str8(ts0) + pos, hlen - pos, str8(ns0),
                                                             nlen);
                            *pret = JS_NewInt32(ctx, rel >= 0 ? (pos + rel) : -1);
                            return 0;
                        } else if (mg0 == 0) {
                            if (nlen == 0) {
                                *pret = JS_TRUE;
                                return 0;
                            }
                            if (pos + nlen > hlen) {
                                *pret = JS_FALSE;
                                return 0;
                            }
                            int rel = (nlen == 1)
                                          ? tjit_arch_simd_memchr8_short_first(
                                                str8(ts0) + pos, hlen - pos, str8(ns0)[0])
                                          : tjit_arch_simd_memmem8(str8(ts0) + pos, hlen - pos,
                                                                   str8(ns0), nlen);
                            *pret = JS_NewBool(ctx, rel >= 0);
                            return 0;
                        } else {
                            int start = (mg0 == 2) ? (pos - nlen) : pos;
                            if (nlen == 0) {
                                *pret = JS_TRUE;
                                return 0;
                            }
                            if (start < 0 || start > hlen - nlen) {
                                *pret = JS_FALSE;
                                return 0;
                            }
                            const uint8_t *hp = str8(ts0) + start;
                            const uint8_t *np = str8(ns0);
                            *pret = JS_NewBool(
                                ctx,
                                hp[0] == np[0] && (nlen == 1 || memcmp(hp, np, (size_t)nlen) == 0));
                            return 0;
                        }
                    } else if (nlen > 0) {
                        /* AH3c: Wide needle with code unit >= 0x0100 (e.g. "﻿" in papaparse) cannot match 8-bit ts0! */
                        const uint16_t *n16 = str16(ns0);
                        if (likely(n16[0] >= 0x0100u || n16[nlen - 1] >= 0x0100u)) {
                            *pret = is_idxof ? JS_NewInt32(ctx, -1) : JS_FALSE;
                            return 0;
                        }
                    }
                }
            }
        }
    }
    if (unlikely((argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_OBJECT) ||
                 (argc >= 2 && JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_OBJECT)))
        tjit_ensure_sf_for_cfunc(st);
    int exc = 0;
    JSValue owned_t = JS_UNDEFINED;
    JSString *ts = tjit_cf_flat_str(ctx, st, tval, &owned_t, &exc);
    if (!ts)
        return exc ? 1 : -1;
    JSValue flat_t = JS_IsUndefined(owned_t) ? tval : owned_t;

    JSValue owned_a0 = JS_UNDEFINED;
    JSValue local_argv[2];
    JSValue *eff_argv = call_argv;
    if (argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_STRING_ROPE) {
        if (!tjit_cf_flat_str(ctx, st, call_argv[0], &owned_a0, &exc)) {
            JS_FreeValue(ctx, owned_t);
            return exc ? 1 : -1;
        }
        local_argv[0] = owned_a0;
        if (argc >= 2)
            local_argv[1] = call_argv[1];
        eff_argv = local_argv;
    }

    int mg = fn->u.cfunc.magic;
    int rc = -1;
    if (fn->u.cfunc.c_function.generic_magic == js_string_indexOf) {
        JSValue r = qjs_string_indexof_fast(ctx, flat_t, argc, (JSValueConst *)eff_argv, mg);
        if (likely(!JS_IsUndefined(r))) {
            *pret = r;
            rc = 0;
        }
    } else {
        JSValue r = qjs_string_includes_fast(ctx, flat_t, argc, (JSValueConst *)eff_argv, mg);
        if (likely(!JS_IsUndefined(r))) {
            *pret = r;
            rc = 0;
        }
    }
    JS_FreeValue(ctx, owned_a0);
    JS_FreeValue(ctx, owned_t);
    return rc;
}

/* 4. String.prototype.charCodeAt / charAt / codePointAt / at & String.fromCharCode / fromCodePoint */
static inline int tjit_fast_cf_string_char(JSContext *ctx, TJitState *st, JSObject *fn,
                                           JSValueConst tval, int argc, JSValue *call_argv,
                                           int allow_method, JSValue *pret)
{
    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    if (gf == js_string_fromCharCode) {
        if (argc == 0) {
            *pret = js_empty_string(ctx->rt);
            return 0;
        }
        if (argc == 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) {
            JSValue res = tjit_new_char_fast(ctx, (uint16_t)JS_VALUE_GET_INT(call_argv[0]));
            if (unlikely(JS_IsException(res)))
                return 1;
            *pret = res;
            return 0;
        }
        if (argc <= 32) {
            int is_wide = 0;
            for (int i = 0; i < argc; i++) {
                if (JS_VALUE_GET_TAG(call_argv[i]) != JS_TAG_INT)
                    return -1;
                if (((uint32_t)JS_VALUE_GET_INT(call_argv[i]) & 0xffffu) >= 0x100u)
                    is_wide = 1;
            }
            JSString *dst = js_alloc_string(ctx, argc, is_wide);
            if (unlikely(!dst))
                return 1;
            if (!is_wide) {
                uint8_t *p8 = str8(dst);
                for (int i = 0; i < argc; i++)
                    p8[i] = (uint8_t)((uint32_t)JS_VALUE_GET_INT(call_argv[i]) & 0xffu);
                p8[argc] = 0;
            } else {
                uint16_t *p16 = str16(dst);
                for (int i = 0; i < argc; i++)
                    p16[i] = (uint16_t)((uint32_t)JS_VALUE_GET_INT(call_argv[i]) & 0xffffu);
            }
            *pret = JS_MKPTR(JS_TAG_STRING, dst);
            return 0;
        }
        return -1;
    }

    if (gf == js_string_fromCodePoint) {
        if (argc == 0) {
            *pret = js_empty_string(ctx->rt);
            return 0;
        }
        if (argc == 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) {
            int32_t cp_v = JS_VALUE_GET_INT(call_argv[0]);
            if (likely((uint32_t)cp_v <= 0x10ffffu)) {
                JSValue res;
                if (likely(cp_v <= 0xffff)) {
                    res = tjit_new_char_fast(ctx, (uint16_t)cp_v);
                } else {
                    JSString *dst = js_alloc_string(ctx, 2, 1);
                    if (unlikely(!dst))
                        return 1;
                    uint32_t u = (uint32_t)cp_v - 0x10000u;
                    uint16_t *p16 = str16(dst);
                    p16[0] = (uint16_t)(0xd800u + (u >> 10));
                    p16[1] = (uint16_t)(0xdc00u + (u & 0x3ffu));
                    res = JS_MKPTR(JS_TAG_STRING, dst);
                }
                if (unlikely(JS_IsException(res)))
                    return 1;
                *pret = res;
                return 0;
            }
        }
        return -1;
    }

    if (!allow_method)
        return -1;
    if (!(argc == 0 || JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT ||
          JS_IsUndefined(call_argv[0])))
        return -1;

    int32_t idx = (argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT)
                      ? JS_VALUE_GET_INT(call_argv[0])
                      : 0;

    if (gf == js_string_charCodeAt) {
        int ttag = JS_VALUE_GET_TAG(tval);
        if (likely(ttag == JS_TAG_STRING)) {
            JSString *s = JS_VALUE_GET_STRING(tval);
            *pret = ((uint32_t)idx < (uint32_t)s->len) ? js_int32(string_get(s, idx)) : JS_NAN;
            return 0;
        }
        if (ttag == JS_TAG_STRING_ROPE) {
            JSStringRope *r = JS_VALUE_GET_STRING_ROPE(tval);
            if ((uint32_t)idx >= r->len) {
                *pret = JS_NAN;
                return 0;
            }
        }
    }

    int exc = 0;
    JSValue owned = JS_UNDEFINED;
    JSString *s = tjit_cf_flat_str(ctx, st, tval, &owned, &exc);
    if (!s)
        return exc ? 1 : -1;

    if (gf == js_string_charCodeAt) {
        *pret = ((uint32_t)idx < (uint32_t)s->len) ? js_int32(string_get(s, idx)) : JS_NAN;
        JS_FreeValue(ctx, owned);
        return 0;
    }
    if (gf == js_string_at) {
        if (idx < 0)
            idx += (int32_t)s->len;
        if ((uint32_t)idx >= (uint32_t)s->len) {
            JS_FreeValue(ctx, owned);
            *pret = JS_UNDEFINED;
            return 0;
        }
        JSValue res = tjit_new_char_fast(ctx, (uint32_t)string_get(s, idx));
        JS_FreeValue(ctx, owned);
        if (unlikely(JS_IsException(res)))
            return 1;
        *pret = res;
        return 0;
    }
    if (gf == js_string_charAt) {
        if ((uint32_t)idx >= (uint32_t)s->len) {
            JS_FreeValue(ctx, owned);
            *pret = js_empty_string(ctx->rt);
            return 0;
        }
        JSValue res = tjit_new_char_fast(ctx, (uint32_t)string_get(s, idx));
        JS_FreeValue(ctx, owned);
        if (unlikely(JS_IsException(res)))
            return 1;
        *pret = res;
        return 0;
    }
    /* js_string_codePointAt */
    if ((uint32_t)idx >= (uint32_t)s->len) {
        JS_FreeValue(ctx, owned);
        *pret = JS_UNDEFINED;
        return 0;
    }
    if (likely(!s->is_wide_char)) {
        *pret = js_int32(str8(s)[idx]);
        JS_FreeValue(ctx, owned);
        return 0;
    }
    const uint16_t *b16 = str16(s);
    uint32_t c = b16[idx];
    if (c >= 0xd800u && c < 0xdc00u && idx + 1 < (int32_t)s->len) {
        uint32_t c1 = b16[idx + 1];
        if (c1 >= 0xdc00u && c1 < 0xe000u)
            c = (((c & 0x3ffu) << 10) | (c1 & 0x3ffu)) + 0x10000u;
    }
    JS_FreeValue(ctx, owned);
    *pret = js_int32((int32_t)c);
    return 0;
}

/* 5. String.prototype.concat / padStart / padEnd / repeat / localeCompare */
static inline int tjit_fast_cf_string_concat_pad(JSContext *ctx, TJitState *st, JSObject *fn,
                                                 JSValueConst tval, int argc, JSValue *call_argv,
                                                 JSValue *pret)
{
    if (fn->u.cfunc.cproto == JS_CFUNC_generic_magic) {
        /* js_string_pad (padStart=0, padEnd=1) */
        int exc = 0;
        JSValue owned = JS_UNDEFINED;
        JSString *s = tjit_cf_flat_str(ctx, st, tval, &owned, &exc);
        if (!s)
            return exc ? 1 : -1;
        tjit_ensure_sf_for_cfunc(st);
        JSValue flat_t = JS_IsUndefined(owned) ? tval : owned;
        JSValue res =
            qjs_string_pad_fast(ctx, flat_t, argc, (JSValueConst *)call_argv, fn->u.cfunc.magic);
        JS_FreeValue(ctx, owned);
        if (JS_IsUndefined(res))
            return -1;
        if (unlikely(JS_IsException(res)))
            return 1;
        *pret = res;
        return 0;
    }

    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    if (gf == js_string_concat) {
        if (JS_VALUE_GET_TAG(tval) == JS_TAG_STRING && argc <= 512) {
            JSString *p0 = JS_VALUE_GET_STRING(tval);
            if (!p0->is_wide_char) {
                uint64_t total = p0->len;
                for (int i = 0; i < argc; i++) {
                    if (JS_VALUE_GET_TAG(call_argv[i]) != JS_TAG_STRING)
                        return -1;
                    JSString *pi = JS_VALUE_GET_STRING(call_argv[i]);
                    if (pi->is_wide_char)
                        return -1;
                    total += pi->len;
                }
                if (total == p0->len) {
                    *pret = JS_DupValue(ctx, tval);
                    return 0;
                }
                if (likely(total <= (uint64_t)JS_STRING_LEN_MAX)) {
                    JSString *dst = js_alloc_string(ctx, (int)total, 0);
                    if (unlikely(!dst))
                        return 1;
                    uint8_t *out = str8(dst);
                    if (p0->len == 1) {
                        *out++ = str8(p0)[0];
                    } else if (p0->len > 0) {
                        memcpy(out, str8(p0), p0->len);
                        out += p0->len;
                    }
                    for (int i = 0; i < argc; i++) {
                        JSString *pi = JS_VALUE_GET_STRING(call_argv[i]);
                        if (pi->len == 1) {
                            *out++ = str8(pi)[0];
                        } else if (pi->len > 0) {
                            memcpy(out, str8(pi), pi->len);
                            out += pi->len;
                        }
                    }
                    *out = 0;
                    *pret = JS_MKPTR(JS_TAG_STRING, dst);
                    return 0;
                }
            }
        }
        return -1;
    }

    if (gf == js_string_repeat) {
        if (argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) {
            int32_t cnt = JS_VALUE_GET_INT(call_argv[0]);
            if (cnt >= 0) {
                int exc = 0;
                JSValue owned = JS_UNDEFINED;
                JSString *s = tjit_cf_flat_str(ctx, st, tval, &owned, &exc);
                if (!s)
                    return exc ? 1 : -1;
                if (cnt == 0 || s->len == 0) {
                    JS_FreeValue(ctx, owned);
                    *pret = js_empty_string(ctx->rt);
                    return 0;
                }
                if (cnt == 1) {
                    *pret = JS_IsUndefined(owned) ? JS_DupValue(ctx, tval) : owned;
                    return 0;
                }
                if (!s->is_wide_char && (uint64_t)s->len * (uint64_t)cnt <= 4096u) {
                    uint32_t slen = (uint32_t)s->len;
                    uint32_t tot = slen * (uint32_t)cnt;
                    JSString *dst = js_alloc_string(ctx, (int)tot, 0);
                    if (unlikely(!dst)) {
                        JS_FreeValue(ctx, owned);
                        return 1;
                    }
                    uint8_t *out = str8(dst);
                    const uint8_t *sb = str8(s);
                    if (slen == 1) {
                        memset(out, sb[0], tot);
                    } else {
                        for (int32_t k = 0; k < cnt; k++)
                            memcpy(out + (uint32_t)k * slen, sb, slen);
                    }
                    out[tot] = 0;
                    JS_FreeValue(ctx, owned);
                    *pret = JS_MKPTR(JS_TAG_STRING, dst);
                    return 0;
                }
                JS_FreeValue(ctx, owned);
            }
        }
        return -1;
    }

    /* TJIT_CFUNC_LOCALE_COMPARE */
    if ((argc == 1 || (argc >= 2 && JS_IsUndefined(call_argv[1]) &&
                       (argc == 2 || JS_IsUndefined(call_argv[2])))) &&
        JS_VALUE_GET_TAG(tval) == JS_TAG_STRING &&
        JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_STRING && tjit_locale_compare_latin1_ok()) {
        JSString *a = JS_VALUE_GET_STRING(tval), *b = JS_VALUE_GET_STRING(call_argv[0]);
        if (!a->is_wide_char && !b->is_wide_char) {
            int cmp = 0;
            if (a != b) {
                uint32_t alen = (uint32_t)a->len, blen = (uint32_t)b->len;
                uint32_t mlen = alen < blen ? alen : blen;
                cmp = mlen ? memcmp(str8(a), str8(b), mlen) : 0;
                cmp = cmp ? ((cmp > 0) - (cmp < 0)) : ((alen > blen) - (alen < blen));
            }
            *pret = js_int32(cmp);
            return 0;
        }
    }
    return -1;
}

/* 6. String.prototype.split (String & RegExp separators) & RegExp[Symbol.split] */
static inline int tjit_fast_cf_string_split(JSContext *ctx, TJitState *st, JSObject *fn,
                                            JSValueConst tval, int argc, JSValue *call_argv,
                                            JSValue *pret)
{
    if (unlikely(fn->u.cfunc.realm != ctx))
        return -1;
    int is_sym_sp = (fn->u.cfunc.cproto == JS_CFUNC_generic &&
                     (fn->u.cfunc.c_function.generic == TJIT_CFUNC_REGEXP_SPLIT ||
                      fn->u.cfunc.c_function.generic == js_regexp_Symbol_split));
    int sep_tag = (argc >= 1) ? JS_VALUE_GET_TAG(call_argv[0]) : JS_TAG_UNDEFINED;
    if (is_sym_sp || sep_tag == JS_TAG_OBJECT) {
        JSValueConst s_arg = is_sym_sp ? (argc >= 1 ? call_argv[0] : JS_UNDEFINED) : tval;
        JSValueConst rx_arg = is_sym_sp ? tval : call_argv[0];
        int stg = JS_VALUE_GET_TAG(s_arg), exc = 0;
        if ((stg != JS_TAG_STRING && stg != JS_TAG_STRING_ROPE) ||
            JS_VALUE_GET_TAG(rx_arg) != JS_TAG_OBJECT)
            return -1;
        uint32_t lim = UINT32_MAX;
        if (argc >= 2 && !JS_IsUndefined(call_argv[1])) {
            if (JS_VALUE_GET_TAG(call_argv[1]) != JS_TAG_INT)
                return -1;
            lim = (uint32_t)JS_VALUE_GET_INT(call_argv[1]);
        }
        JSValue ow = JS_UNDEFINED;
        JSString *sp = tjit_cf_flat_str(ctx, st, s_arg, &ow, &exc);
        if (!sp)
            return exc ? 1 : -1;
        int rc = !sp->is_wide_char ? tjit_fast_regexp_split_0cap8(ctx, sp, rx_arg, lim, pret) : -1;
        JS_FreeValue(ctx, ow);
        return rc;
    }
    if (sep_tag == JS_TAG_STRING || sep_tag == JS_TAG_STRING_ROPE || sep_tag == JS_TAG_UNDEFINED) {
        uint32_t lim = UINT32_MAX;
        if (argc >= 2 && !JS_IsUndefined(call_argv[1])) {
            if (JS_VALUE_GET_TAG(call_argv[1]) != JS_TAG_INT)
                return -1;
            lim = (uint32_t)JS_VALUE_GET_INT(call_argv[1]);
        }
        int exc = 0;
        JSValue owned_s = JS_UNDEFINED;
        JSString *sp = tjit_cf_flat_str(ctx, st, tval, &owned_s, &exc);
        if (!sp)
            return exc ? 1 : -1;

        if (lim == 0) {
            JS_FreeValue(ctx, owned_s);
            JSValue arr0 = JS_NewArray(ctx);
            if (unlikely(JS_IsException(arr0)))
                return 1;
            *pret = arr0;
            return 0;
        }
        if (sep_tag == JS_TAG_UNDEFINED) {
            JSValue arr1 = JS_NewArray(ctx);
            if (unlikely(JS_IsException(arr1))) {
                JS_FreeValue(ctx, owned_s);
                return 1;
            }
            JSValue elem = JS_IsUndefined(owned_s) ? JS_DupValue(ctx, tval) : owned_s;
            if (unlikely(JS_CreateDataPropertyUint32(ctx, arr1, 0, elem, 0) < 0)) {
                JS_FreeValue(ctx, arr1);
                return 1;
            }
            *pret = arr1;
            return 0;
        }

        JSValue owned_r = JS_UNDEFINED;
        JSString *rp = tjit_cf_flat_str(ctx, st, call_argv[0], &owned_r, &exc);
        if (!rp) {
            JS_FreeValue(ctx, owned_s);
            return exc ? 1 : -1;
        }
        if (!sp->is_wide_char && !rp->is_wide_char) {
            JSValue arr = JS_NewArray(ctx);
            if (unlikely(JS_IsException(arr))) {
                JS_FreeValue(ctx, owned_r);
                JS_FreeValue(ctx, owned_s);
                return 1;
            }
            if (rp->len == 0) {
                if (unlikely(qjs_string_split_empty_fast(ctx, sp, lim, arr) < 0)) {
                    JS_FreeValue(ctx, arr);
                    JS_FreeValue(ctx, owned_r);
                    JS_FreeValue(ctx, owned_s);
                    return 1;
                }
                JS_FreeValue(ctx, owned_r);
                JS_FreeValue(ctx, owned_s);
                *pret = arr;
                return 0;
            }
            if (rp->len == 1) {
                if (unlikely(qjs_string_split_single_byte_fast(ctx, sp, str8(rp)[0], lim, arr) <
                             0)) {
                    JS_FreeValue(ctx, arr);
                    JS_FreeValue(ctx, owned_r);
                    JS_FreeValue(ctx, owned_s);
                    return 1;
                }
                JS_FreeValue(ctx, owned_r);
                JS_FreeValue(ctx, owned_s);
                *pret = arr;
                return 0;
            }
            /* Multi-byte 8-bit literal separator split */
            const uint8_t *sbuf = str8(sp);
            const uint8_t *rbuf = str8(rp);
            uint32_t slen = (uint32_t)sp->len;
            uint32_t rlen = (uint32_t)rp->len;
            uint32_t seg_start = 0, scan = 0, n_out = 0;
            uint8_t first_b = rbuf[0];
            while (scan + rlen <= slen) {
                const uint8_t *hit =
                    (const uint8_t *)memchr(sbuf + scan, first_b, (slen - rlen + 1u) - scan);
                if (!hit)
                    break;
                uint32_t hpos = (uint32_t)(hit - sbuf);
                if (memcmp(hit + 1, rbuf + 1, rlen - 1u) == 0) {
                    JSValue seg = js_sub_string(ctx, sp, (int)seg_start, (int)hpos);
                    if (unlikely(JS_IsException(seg)) ||
                        unlikely(JS_CreateDataPropertyUint32(ctx, arr, n_out++, seg, 0) < 0)) {
                        JS_FreeValue(ctx, arr);
                        JS_FreeValue(ctx, owned_r);
                        JS_FreeValue(ctx, owned_s);
                        return 1;
                    }
                    if (n_out == lim) {
                        JS_FreeValue(ctx, owned_r);
                        JS_FreeValue(ctx, owned_s);
                        *pret = arr;
                        return 0;
                    }
                    seg_start = scan = hpos + rlen;
                } else {
                    scan = hpos + 1u;
                }
            }
            JSValue tail =
                (seg_start == 0 && slen > 0)
                    ? (JS_IsUndefined(owned_s) ? JS_DupValue(ctx, tval) : js_dup(owned_s))
                    : js_sub_string(ctx, sp, (int)seg_start, (int)slen);
            if (unlikely(JS_IsException(tail)) ||
                unlikely(JS_CreateDataPropertyUint32(ctx, arr, n_out++, tail, 0) < 0)) {
                JS_FreeValue(ctx, arr);
                JS_FreeValue(ctx, owned_r);
                JS_FreeValue(ctx, owned_s);
                return 1;
            }
            JS_FreeValue(ctx, owned_r);
            JS_FreeValue(ctx, owned_s);
            *pret = arr;
            return 0;
        }
        JS_FreeValue(ctx, owned_r);
        JS_FreeValue(ctx, owned_s);
        return -1;
    }

    return -1;
}

/* 7. String.prototype.replace / replaceAll (Literal String & RegExp) & RegExp[Symbol.replace] */
static inline int tjit_fast_cf_string_replace(JSContext *ctx, TJitState *st, JSObject *fn,
                                              JSValueConst tval, int argc, JSValue *call_argv,
                                              JSValue *pret)
{
    if (argc < 2 || unlikely(fn->u.cfunc.realm != ctx))
        return -1;
    int is_sym_rp = (fn->u.cfunc.cproto == JS_CFUNC_generic &&
                     (fn->u.cfunc.c_function.generic == TJIT_CFUNC_REGEXP_REPLACE ||
                      fn->u.cfunc.c_function.generic == js_regexp_Symbol_replace));
    int is_all = is_sym_rp ? 0 : fn->u.cfunc.magic;
    if (is_all != 0 && is_all != 1)
        return -1;
    int s0_tag = JS_VALUE_GET_TAG(call_argv[0]), s1_tag = JS_VALUE_GET_TAG(call_argv[1]);
    if ((is_sym_rp || s0_tag == JS_TAG_OBJECT) &&
        (s1_tag == JS_TAG_STRING || s1_tag == JS_TAG_STRING_ROPE)) {
        JSValueConst s_arg = is_sym_rp ? call_argv[0] : tval,
                     rx_arg = is_sym_rp ? tval : call_argv[0];
        int stg = JS_VALUE_GET_TAG(s_arg), exc = 0;
        if ((stg != JS_TAG_STRING && stg != JS_TAG_STRING_ROPE) ||
            JS_VALUE_GET_TAG(rx_arg) != JS_TAG_OBJECT)
            return -1;
        JSValue ows = JS_UNDEFINED, owr = JS_UNDEFINED;
        JSString *sp = tjit_cf_flat_str(ctx, st, s_arg, &ows, &exc);
        if (!sp)
            return exc ? 1 : -1;
        JSString *rp = tjit_cf_flat_str(ctx, st, call_argv[1], &owr, &exc);
        if (!rp) {
            JS_FreeValue(ctx, ows);
            return exc ? 1 : -1;
        }
        int rc = -1;
        if (!sp->is_wide_char && !rp->is_wide_char) {
            if (rp->len == 0 || !memchr(str8(rp), '$', (size_t)rp->len))
                rc = tjit_fast_regexp_replace_plain8(ctx, sp, rx_arg, rp, is_all, !is_sym_rp, pret);
            else
                rc = tjit_fast_regexp_replace_subst8(ctx, sp, rx_arg, rp, is_all, !is_sym_rp, pret);
        } else if (sp->is_wide_char) {
            rc = tjit_fast_regexp_replace_miss16(ctx, sp, rx_arg, is_all, !is_sym_rp, pret);
        }
        JS_FreeValue(ctx, owr);
        JS_FreeValue(ctx, ows);
        return rc;
    }
    if ((is_sym_rp || s0_tag == JS_TAG_OBJECT) && s1_tag == JS_TAG_OBJECT) {
        JSValueConst s_arg = is_sym_rp ? call_argv[0] : tval,
                     rx_arg = is_sym_rp ? tval : call_argv[0];
        int stg = JS_VALUE_GET_TAG(s_arg), exc = 0;
        if ((stg != JS_TAG_STRING && stg != JS_TAG_STRING_ROPE) ||
            JS_VALUE_GET_TAG(rx_arg) != JS_TAG_OBJECT)
            return -1;
        JSValue ows = JS_UNDEFINED;
        JSString *sp = tjit_cf_flat_str(ctx, st, s_arg, &ows, &exc);
        if (!sp)
            return exc ? 1 : -1;
        int rc =
            !sp->is_wide_char
                ? tjit_fast_regexp_replace_fn8(ctx, st, sp, rx_arg, call_argv[1], is_all,
                                               !is_sym_rp, pret)
                : (JS_IsFunction(ctx, call_argv[1])
                       ? tjit_fast_regexp_replace_miss16(ctx, sp, rx_arg, is_all, !is_sym_rp, pret)
                       : -1);
        JS_FreeValue(ctx, ows);
        return rc;
    }
    if ((s0_tag == JS_TAG_STRING || s0_tag == JS_TAG_STRING_ROPE) &&
        (s1_tag == JS_TAG_STRING || s1_tag == JS_TAG_STRING_ROPE)) {
        int exc = 0;
        JSValue owned_t = JS_UNDEFINED, owned_a0 = JS_UNDEFINED, owned_a1 = JS_UNDEFINED;
        JSString *sp = tjit_cf_flat_str(ctx, st, tval, &owned_t, &exc);
        if (!sp)
            return exc ? 1 : -1;
        JSString *searchp = tjit_cf_flat_str(ctx, st, call_argv[0], &owned_a0, &exc);
        if (!searchp) {
            JS_FreeValue(ctx, owned_t);
            return exc ? 1 : -1;
        }
        JSString *repp = tjit_cf_flat_str(ctx, st, call_argv[1], &owned_a1, &exc);
        if (!repp) {
            JS_FreeValue(ctx, owned_a0);
            JS_FreeValue(ctx, owned_t);
            return exc ? 1 : -1;
        }

        if (!is_all) {
            JSValue flat_t = JS_IsUndefined(owned_t) ? tval : owned_t;
            JSValueConst fargv[2] = {JS_IsUndefined(owned_a0) ? call_argv[0] : owned_a0,
                                     JS_IsUndefined(owned_a1) ? call_argv[1] : owned_a1};
            JSValue fr = qjs_string_replace_str_fast(ctx, flat_t, 2, fargv, 0);
            JS_FreeValue(ctx, owned_a1);
            JS_FreeValue(ctx, owned_a0);
            JS_FreeValue(ctx, owned_t);
            if (!JS_IsUndefined(fr)) {
                if (unlikely(JS_IsException(fr)))
                    return 1;
                *pret = fr;
                return 0;
            }
            return -1;
        }

        /* Literal 8-bit replaceAll without '$' substitution tokens */
        if (!sp->is_wide_char && !searchp->is_wide_char && !repp->is_wide_char &&
            searchp->len > 0) {
            const uint8_t *rs = str8(repp);
            uint32_t rlen = (uint32_t)repp->len;
            if (rlen == 0 || memchr(rs, '$', rlen) == NULL) {
                const uint8_t *sb = str8(sp);
                const uint8_t *nb = str8(searchp);
                uint32_t slen = (uint32_t)sp->len;
                uint32_t nlen = (uint32_t)searchp->len;
                uint32_t hits = 0, pos = 0;
                uint8_t fb = nb[0];
                while (pos + nlen <= slen) {
                    const uint8_t *h =
                        (const uint8_t *)memchr(sb + pos, fb, (slen - nlen + 1u) - pos);
                    if (!h)
                        break;
                    uint32_t hp = (uint32_t)(h - sb);
                    if (nlen == 1u || memcmp(h + 1, nb + 1, nlen - 1u) == 0) {
                        hits++;
                        pos = hp + nlen;
                    } else {
                        pos = hp + 1u;
                    }
                }
                if (hits == 0) {
                    JS_FreeValue(ctx, owned_a1);
                    JS_FreeValue(ctx, owned_a0);
                    *pret = JS_IsUndefined(owned_t) ? JS_DupValue(ctx, tval) : owned_t;
                    return 0;
                }
                int64_t out_len64 = (int64_t)slen + (int64_t)hits * ((int64_t)rlen - (int64_t)nlen);
                if (likely(out_len64 >= 0 && out_len64 <= JS_STRING_LEN_MAX)) {
                    JSString *dst = js_alloc_string(ctx, (int)out_len64, 0);
                    if (unlikely(!dst)) {
                        JS_FreeValue(ctx, owned_a1);
                        JS_FreeValue(ctx, owned_a0);
                        JS_FreeValue(ctx, owned_t);
                        return 1;
                    }
                    uint8_t *out = str8(dst);
                    uint32_t cur = 0, scan = 0;
                    while (scan + nlen <= slen) {
                        const uint8_t *h =
                            (const uint8_t *)memchr(sb + scan, fb, (slen - nlen + 1u) - scan);
                        if (!h)
                            break;
                        uint32_t hp = (uint32_t)(h - sb);
                        if (nlen == 1u || memcmp(h + 1, nb + 1, nlen - 1u) == 0) {
                            if (hp > cur) {
                                memcpy(out, sb + cur, hp - cur);
                                out += (hp - cur);
                            }
                            if (rlen > 0) {
                                memcpy(out, rs, rlen);
                                out += rlen;
                            }
                            cur = scan = hp + nlen;
                        } else {
                            scan = hp + 1u;
                        }
                    }
                    if (slen > cur) {
                        memcpy(out, sb + cur, slen - cur);
                        out += (slen - cur);
                    }
                    *out = 0;
                    JS_FreeValue(ctx, owned_a1);
                    JS_FreeValue(ctx, owned_a0);
                    JS_FreeValue(ctx, owned_t);
                    *pret = JS_MKPTR(JS_TAG_STRING, dst);
                    return 0;
                }
            }
        }
        JS_FreeValue(ctx, owned_a1);
        JS_FreeValue(ctx, owned_a0);
        JS_FreeValue(ctx, owned_t);
        return -1;
    }

    return -1;
}

/* 8. RegExp.prototype.exec / test / [Symbol.match/matchAll/search] & String.prototype.match/matchAll/search */
static inline int tjit_fast_cf_regexp_ops(JSContext *ctx, TJitState *st, JSObject *fn,
                                          JSValueConst tval, int argc, JSValue *call_argv,
                                          int allow_method, JSValue *pret)
{
    if (!allow_method || argc < 1)
        return -1;

    if (fn->u.cfunc.cproto == JS_CFUNC_generic_magic) {
        int mg = fn->u.cfunc.magic;
        int t_tag = JS_VALUE_GET_TAG(tval);
        if (unlikely(t_tag != JS_TAG_STRING && t_tag != JS_TAG_STRING_ROPE))
            tjit_ensure_sf_for_cfunc(st);
        if (mg == JS_ATOM_Symbol_match) {
            int zmg_ok = 0;
            JSValue zmg = JS_UNDEFINED;
            if (argc == 1 && st && tjit_caller_is_bool_test(st))
                zmg = tjit_fast_regexp_match_bool_zbt(ctx, tval, call_argv[0], 1, &zmg_ok);
            if (!zmg_ok)
                zmg = tjit_fast_regexp_match_dispatch(ctx, tval, call_argv[0], 1, &zmg_ok);
            if (zmg_ok) {
                if (unlikely(JS_IsException(zmg)))
                    return 1;
                *pret = zmg;
                return 0;
            }
            if (argc == 1) {
                int mrc = tjit_fast_string_match(ctx, tval, call_argv[0], pret);
                return (mrc == 0) ? 0 : (mrc > 0 ? 1 : -1);
            }
            return -1;
        }
        if (mg == JS_ATOM_Symbol_search) {
            int zsr_ok = 0;
            JSValue zsr = tjit_fast_regexp_search(ctx, tval, call_argv[0], 1, &zsr_ok);
            if (!zsr_ok)
                return -1;
            if (unlikely(JS_IsException(zsr)))
                return 1;
            *pret = zsr;
            return 0;
        }
        return -1;
    }

    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    int a0_tag = JS_VALUE_GET_TAG(call_argv[0]);
    if (unlikely(a0_tag != JS_TAG_STRING && a0_tag != JS_TAG_STRING_ROPE))
        tjit_ensure_sf_for_cfunc(st);
    if (gf == js_regexp_exec) {
        int xrc = -1;
        if (argc == 1 && st && tjit_caller_is_bool_test(st))
            xrc = tjit_fast_regexp_test_zbt(ctx, tval, call_argv[0], 1, pret);
        if (xrc < 0)
            xrc = tjit_fast_regexp_exec(ctx, tval, call_argv[0], pret);
        return (xrc == 0) ? 0 : (xrc > 0 ? 1 : -1);
    }
    if (gf == js_regexp_test) {
        int trc = tjit_fast_regexp_test(ctx, tval, call_argv[0], pret);
        return (trc == 0) ? 0 : (trc > 0 ? 1 : -1);
    }
    if (gf == TJIT_CFUNC_REGEXP_MATCH) {
        int zmg_ok = 0;
        JSValue zmg = JS_UNDEFINED;
        if (argc == 1 && st && tjit_caller_is_bool_test(st))
            zmg = tjit_fast_regexp_match_bool_zbt(ctx, call_argv[0], tval, 0, &zmg_ok);
        if (!zmg_ok)
            zmg = tjit_fast_regexp_match_dispatch(ctx, call_argv[0], tval, 0, &zmg_ok);
        if (!zmg_ok)
            return -1;
        if (unlikely(JS_IsException(zmg)))
            return 1;
        *pret = zmg;
        return 0;
    }
    if (gf == js_regexp_Symbol_search) {
        int zsr_ok = 0;
        JSValue zsr = tjit_fast_regexp_search(ctx, call_argv[0], tval, 0, &zsr_ok);
        if (!zsr_ok)
            return -1;
        if (unlikely(JS_IsException(zsr)))
            return 1;
        *pret = zsr;
        return 0;
    }
    return -1;
}

/* 9. Array.prototype.join / slice / indexOf / includes / reverse / at & Array.from */
static inline int tjit_fast_cf_array_ops(JSContext *ctx, TJitState *st, JSObject *fn,
                                         JSValueConst tval, int argc, JSValue *call_argv,
                                         JSValue *pret)
{
    if (fn->u.cfunc.cproto == JS_CFUNC_generic_magic) {
        int mg = fn->u.cfunc.magic;
        if (fn->u.cfunc.c_function.generic_magic == js_array_join) {
            if (mg != 0)
                return -1;
            JSValue fj = qjs_array_join_fast(ctx, tval, argc, (JSValueConst *)call_argv, 0);
            if (JS_IsUndefined(fj))
                return -1;
            if (unlikely(JS_IsException(fj)))
                return 1;
            *pret = fj;
            return 0;
        }
        if (fn->u.cfunc.c_function.generic_magic == js_array_slice && mg == 0) {
            int src_rc = tjit_fast_array_slice(ctx, tval, argc, call_argv, pret);
            return (src_rc == 0) ? 0 : (src_rc > 0 ? 1 : -1);
        }
        return -1;
    }

    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    if (gf == js_array_indexOf || gf == js_array_includes) {
        JSValue fi = qjs_array_indexof_fast(ctx, tval, argc, (JSValueConst *)call_argv,
                                            gf == js_array_includes);
        if (!JS_IsUninitialized(fi)) {
            if (unlikely(JS_IsException(fi)))
                return 1;
            *pret = fi;
            return 0;
        }
        return -1;
    }
    if (gf == js_array_reverse) {
        if (JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT) {
            JSObject *ap = JS_VALUE_GET_OBJ(tval);
            if (ap->class_id == JS_CLASS_ARRAY && ap->fast_array && ap->shape->prop_count >= 1 &&
                JS_VALUE_GET_TAG(ap->prop[0].u.value) == JS_TAG_INT &&
                (uint32_t)JS_VALUE_GET_INT(ap->prop[0].u.value) == ap->u.array.count) {
                uint32_t cnt = ap->u.array.count;
                if (cnt > 1u) {
                    JSValue *vals = ap->u.array.u.values;
                    for (uint32_t lo = 0, hi = cnt - 1u; lo < hi; lo++, hi--) {
                        JSValue tmp = vals[lo];
                        vals[lo] = vals[hi];
                        vals[hi] = tmp;
                    }
                }
                *pret = JS_DupValue(ctx, tval);
                return 0;
            }
        }
        return -1;
    }
    if (gf == js_array_at) {
        if (JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT &&
            (argc == 0 || JS_IsUndefined(call_argv[0]) ||
             JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT)) {
            JSObject *ap = JS_VALUE_GET_OBJ(tval);
            if (ap->class_id == JS_CLASS_ARRAY && ap->fast_array && ap->shape->prop_count >= 1 &&
                JS_VALUE_GET_TAG(ap->prop[0].u.value) == JS_TAG_INT &&
                (uint32_t)JS_VALUE_GET_INT(ap->prop[0].u.value) == ap->u.array.count) {
                int32_t idx = (argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT)
                                  ? JS_VALUE_GET_INT(call_argv[0])
                                  : 0;
                uint32_t cnt = ap->u.array.count;
                if (idx < 0)
                    idx += (int32_t)cnt;
                if ((uint32_t)idx < cnt) {
                    JSValue ev = ap->u.array.u.values[idx];
                    if (likely(!JS_IsUninitialized(ev))) {
                        *pret = JS_DupValue(ctx, ev);
                        return 0;
                    }
                }
            }
        }
        return -1;
    }
    if (gf == js_array_from && argc >= 1)
        return tjit_try_fast_array_from_iter(ctx, tval, argc, (JSValueConst *)call_argv, pret);
    return -1;
}

/* 10. Map / Set / WeakMap / WeakSet: get / has / delete / set / add */
static inline int tjit_fast_cf_map_set_ops(JSContext *ctx, TJitState *st, JSObject *fn,
                                           JSValueConst tval, int argc, JSValue *call_argv,
                                           JSValue *pret)
{
    (void)st;
    int mg = fn->u.cfunc.magic;
    if (fn->u.cfunc.c_function.generic_magic == js_create_map_iterator) {
        int is_set = mg & 3;
        if ((uint32_t)is_set <= 1u && JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT) {
            JSObject *mobj = JS_VALUE_GET_OBJ(tval);
            if (likely(mobj->class_id == (uint16_t)(JS_CLASS_MAP + is_set) &&
                       mobj->u.opaque != NULL)) {
                JSValue enum_obj = JS_NewObjectClass(ctx, JS_CLASS_MAP_ITERATOR + is_set);
                if (unlikely(JS_IsException(enum_obj)))
                    return 1;
                TJitMapIterLayout *it =
                    (TJitMapIterLayout *)js_malloc(ctx, sizeof(TJitMapIterLayout));
                if (unlikely(!it)) {
                    JS_FreeValue(ctx, enum_obj);
                    return 1;
                }
                it->obj = JS_DupValue(ctx, tval);
                it->kind = (JSIteratorKindEnum)(mg >> 2);
                it->cur_record = NULL;
                JS_VALUE_GET_OBJ(enum_obj)->u.opaque = it;
                *pret = enum_obj;
                return 0;
            }
        }
        return -1;
    }
    if (fn->u.cfunc.c_function.generic_magic == js_map_set) {
        if ((mg == 0 || mg == 2) && argc >= 2 && JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT) {
            JSObject *mobj = JS_VALUE_GET_OBJ(tval);
            if (mobj->class_id == (uint16_t)(JS_CLASS_MAP + mg) && mobj->u.opaque) {
                JSMapState *s = (JSMapState *)mobj->u.opaque;
                JSValue key = call_argv[0];
                if (mg == 2 && unlikely(JS_VALUE_GET_TAG(key) != JS_TAG_OBJECT))
                    return -1;
                if (JS_VALUE_GET_TAG(key) == JS_TAG_FLOAT64 && JS_VALUE_GET_FLOAT64(key) == 0.0)
                    key = js_int32(0);
                int handled = 0;
                JSMapRecord *mr = tjit_map_find_fast(ctx, s, key, &handled);
                if (likely(handled)) {
                    if (mr) {
                        JS_FreeValue(ctx, mr->value);
                    } else {
                        mr = map_add_record(ctx, s, key);
                        if (unlikely(!mr))
                            return 1;
                    }
                    mr->value = JS_DupValue(ctx, call_argv[1]);
                    *pret = JS_DupValue(ctx, tval);
                    return 0;
                }
            }
        }
        return -1;
    }

    int op_k = (fn->u.cfunc.c_function.generic_magic == js_map_get)
                   ? 1
                   : ((fn->u.cfunc.c_function.generic_magic == js_map_delete) ? 2 : 0);
    if (op_k == 2)
        return -1;
    int is_get = (op_k == 1);
    if (argc == 1 && JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT &&
        (is_get ? (mg == 0 || mg == 2) : ((uint32_t)mg <= 3u))) {
        JSObject *mobj = JS_VALUE_GET_OBJ(tval);
        if (mobj->class_id == (uint16_t)(JS_CLASS_MAP + mg) && mobj->u.opaque) {
            JSMapState *s = (JSMapState *)mobj->u.opaque;
            JSValue key = call_argv[0];
            int handled = 0;
            JSMapRecord *mr = tjit_map_find_fast(ctx, s, key, &handled);
            if (likely(handled)) {
                *pret = is_get ? (mr ? JS_DupValue(ctx, mr->value) : JS_UNDEFINED)
                               : JS_NewBool(ctx, mr != NULL);
                return 0;
            }
        }
    }
    return -1;
}

/* 11. Object.{is, create, assign, keys, values, entries, fromEntries, hasOwn} & Object.prototype.hasOwnProperty */
static inline int tjit_fast_cf_object_ops(JSContext *ctx, TJitState *st, JSObject *fn,
                                          JSValueConst tval, int argc, JSValue *call_argv,
                                          int allow_method, JSValue *pret)
{
    (void)st;
    if (fn->u.cfunc.cproto == JS_CFUNC_generic_magic) {
        if (fn->u.cfunc.c_function.generic_magic == js_object_getPrototypeOf) {
            if (argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_OBJECT) {
                JSObject *po = JS_VALUE_GET_OBJ(call_argv[0]);
                if (likely(po->class_id != JS_CLASS_PROXY)) {
                    JSObject *pr = po->shape->proto;
                    *pret = pr ? JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, pr)) : JS_NULL;
                    return 0;
                }
            }
            return -1;
        }
        if (argc >= 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_OBJECT) {
            JSValue r = qjs_object_keys_fast(
                ctx, call_argv[0], JS_GPN_ENUM_ONLY | JS_GPN_STRING_MASK, fn->u.cfunc.magic);
            if (likely(!JS_IsUninitialized(r))) {
                if (unlikely(JS_IsException(r)))
                    return 1;
                *pret = r;
                return 0;
            }
        }
        return -1;
    }

    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    if (gf == js_object_is) {
        JSValueConst a0 = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
        JSValueConst a1 = (argc >= 2) ? call_argv[1] : JS_UNDEFINED;
        *pret = JS_NewBool(ctx, js_same_value(ctx, a0, a1));
        return 0;
    }

    if (gf == js_object_assign) {
        if (argc < 1 || JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_OBJECT)
            return -1;
        if (argc == 1) {
            *pret = JS_DupValue(ctx, call_argv[0]);
            return 0;
        }
        if (argc == 2) {
            if (JS_IsNull(call_argv[1]) || JS_IsUndefined(call_argv[1])) {
                *pret = JS_DupValue(ctx, call_argv[0]);
                return 0;
            }
            int cr = qjs_copy_data_properties_fast(ctx, call_argv[0], call_argv[1], true);
            if (cr > 0) {
                *pret = JS_DupValue(ctx, call_argv[0]);
                return 0;
            }
            return (cr < 0) ? 1 : -1;
        }
        return -1;
    }

    if (gf == js_object_fromEntries) {
        if (argc >= 1) {
            JSValue fe = qjs_object_from_entries_fast(ctx, call_argv[0]);
            if (!JS_IsUninitialized(fe)) {
                if (unlikely(JS_IsException(fe)))
                    return 1;
                *pret = fe;
                return 0;
            }
        }
        return -1;
    }

    if ((allow_method && gf == js_object_hasOwnProperty && argc >= 1 &&
         JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT &&
         JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_STRING) ||
        (gf == js_object_hasOwn && argc >= 2 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_OBJECT &&
         JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_STRING)) {
        int is_ho = (gf == js_object_hasOwn);
        JSObject *p = JS_VALUE_GET_OBJ(is_ho ? call_argv[0] : tval);
        if (likely(!p->is_exotic && !p->fast_array && p->class_id == JS_CLASS_OBJECT)) {
            JSString *ks = JS_VALUE_GET_STRING(is_ho ? call_argv[1] : call_argv[0]);
            bool may_num = false;
            JSAtom atom = js_find_existing_string_atom(ctx->rt, ks, &may_num);
            if (likely(!may_num)) {
                if (atom == JS_ATOM_NULL) {
                    *pret = JS_FALSE;
                    return 0;
                }
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, p, atom);
                if (likely(!prs || (prs->flags & JS_PROP_TMASK) != JS_PROP_AUTOINIT)) {
                    *pret = JS_NewBool(ctx, prs != NULL);
                    return 0;
                }
            }
        }
    }
    if (gf == js_object_create && argc >= 1 && (argc < 2 || JS_IsUndefined(call_argv[1]))) {
        int t0 = JS_VALUE_GET_TAG(call_argv[0]);
        if (t0 == JS_TAG_NULL || t0 == JS_TAG_OBJECT) {
            JSObject *po = (t0 == JS_TAG_OBJECT) ? JS_VALUE_GET_OBJ(call_argv[0]) : NULL;
            JSShape *sh = find_hashed_shape_proto(ctx->rt, po);
            if (likely(sh != NULL)) {
                if (po)
                    po->is_prototype = true;
                JSValue o =
                    tjit_alloc_object_with_cap(ctx, js_dup_shape(sh), (uint32_t)sh->prop_size);
                if (unlikely(JS_IsException(o)))
                    return 1;
                *pret = o;
                return 0;
            }
        }
        return -1;
    }
    if (allow_method && gf == js_object_toString) {
        int tt = JS_VALUE_GET_TAG(tval);
        if (tt == JS_TAG_NULL) {
            JSValue s = js_new_string8(ctx, "[object Null]");
            return unlikely(JS_IsException(s)) ? 1 : (*pret = s, 0);
        }
        if (tt == JS_TAG_UNDEFINED) {
            JSValue s = js_new_string8(ctx, "[object Undefined]");
            return unlikely(JS_IsException(s)) ? 1 : (*pret = s, 0);
        }
        const char *lit = NULL;
        JSObject *chk = NULL;
        if (tt == JS_TAG_INT || tt == JS_TAG_FLOAT64) {
            lit = "[object Number]";
            chk = JS_IsObject(ctx->class_proto[JS_CLASS_NUMBER])
                      ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_NUMBER])
                      : NULL;
        } else if (tt == JS_TAG_STRING || tt == JS_TAG_STRING_ROPE) {
            lit = "[object String]";
            chk = JS_IsObject(ctx->class_proto[JS_CLASS_STRING])
                      ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_STRING])
                      : NULL;
        } else if (tt == JS_TAG_BOOL) {
            lit = "[object Boolean]";
            chk = JS_IsObject(ctx->class_proto[JS_CLASS_BOOLEAN])
                      ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_BOOLEAN])
                      : NULL;
        } else if (tt == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(tval);
            if (unlikely(p->class_id == JS_CLASS_PROXY))
                return -1;
            chk = p;
            if (p->class_id == JS_CLASS_ARRAY)
                lit = "[object Array]";
            else if (p->class_id == JS_CLASS_OBJECT)
                lit = "[object Object]";
            else if (p->class_id == JS_CLASS_BYTECODE_FUNCTION ||
                     p->class_id == JS_CLASS_C_FUNCTION || p->class_id == JS_CLASS_BOUND_FUNCTION)
                lit = "[object Function]";
            else if (p->class_id == JS_CLASS_REGEXP)
                lit = "[object RegExp]";
            else if (p->class_id == JS_CLASS_DATE)
                lit = "[object Date]";
            else if (p->class_id == JS_CLASS_ERROR)
                lit = "[object Error]";
        }
        if (lit) {
            unsigned depth = 0;
            for (JSObject *cur = chk; cur; cur = cur->shape->proto) {
                if (unlikely((cur->is_exotic && cur->class_id != JS_CLASS_ARRAY &&
                              cur->class_id != JS_CLASS_STRING) ||
                             ++depth > 8u))
                    return -1;
                JSProperty *prt = NULL;
                JSShapeProperty *prst = find_own_property(&prt, cur, JS_ATOM_Symbol_toStringTag);
                if (unlikely(prst != NULL)) {
                    if (!(prst->flags & JS_PROP_TMASK) &&
                        JS_VALUE_GET_TAG(prt->u.value) == JS_TAG_STRING) {
                        JSValue s =
                            JS_ConcatString3(ctx, "[object ", JS_DupValue(ctx, prt->u.value), "]");
                        return unlikely(JS_IsException(s)) ? 1 : (*pret = s, 0);
                    }
                    return -1;
                }
            }
            JSValue s = js_new_string8(ctx, lit);
            return unlikely(JS_IsException(s)) ? 1 : (*pret = s, 0);
        }
        if (tt == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(tval);
            if (p->class_id != JS_CLASS_PROXY && !p->is_exotic) {
                unsigned depth = 0;
                for (JSObject *cur = p; cur; cur = cur->shape->proto) {
                    if (unlikely(cur->is_exotic || ++depth > 8u))
                        return -1;
                    JSProperty *prt = NULL;
                    JSShapeProperty *prst =
                        find_own_property(&prt, cur, JS_ATOM_Symbol_toStringTag);
                    if (prst != NULL) {
                        if (!(prst->flags & JS_PROP_TMASK) &&
                            JS_VALUE_GET_TAG(prt->u.value) == JS_TAG_STRING) {
                            JSValue s = JS_ConcatString3(ctx, "[object ",
                                                         JS_DupValue(ctx, prt->u.value), "]");
                            return unlikely(JS_IsException(s)) ? 1 : (*pret = s, 0);
                        }
                        return -1;
                    }
                }
            }
        }
    }
    return -1;
}

/* 12. Array.isArray, Number.{isNaN, isFinite, isInteger, isSafeInteger}, global {isNaN, isFinite} */
static inline int tjit_fast_cf_predicates(JSContext *ctx, JSObject *fn, int argc,
                                          JSValue *call_argv, JSValue *pret)
{
    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    if (gf == js_array_isArray) {
        if (argc < 1 || JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_OBJECT) {
            *pret = JS_FALSE;
            return 0;
        }
        JSObject *ao = JS_VALUE_GET_OBJ(call_argv[0]);
        if (unlikely(ao->class_id == JS_CLASS_PROXY))
            return -1;
        *pret = JS_NewBool(ctx, ao->class_id == JS_CLASS_ARRAY);
        return 0;
    }
    if (gf == js_number_isNaN) {
        if (argc < 1 || JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_FLOAT64) {
            *pret = JS_FALSE;
            return 0;
        }
        *pret = JS_NewBool(ctx, isnan(JS_VALUE_GET_FLOAT64(call_argv[0])));
        return 0;
    }
    if (gf == js_number_isFinite) {
        if (argc < 1) {
            *pret = JS_FALSE;
            return 0;
        }
        int t0 = JS_VALUE_GET_TAG(call_argv[0]);
        if (t0 == JS_TAG_INT) {
            *pret = JS_TRUE;
            return 0;
        }
        if (t0 == JS_TAG_FLOAT64) {
            *pret = JS_NewBool(ctx, isfinite(JS_VALUE_GET_FLOAT64(call_argv[0])));
            return 0;
        }
        *pret = JS_FALSE;
        return 0;
    }
    if (gf == js_number_isInteger) {
        if (argc < 1) {
            *pret = JS_FALSE;
            return 0;
        }
        int t0 = JS_VALUE_GET_TAG(call_argv[0]);
        if (t0 == JS_TAG_INT) {
            *pret = JS_TRUE;
            return 0;
        }
        if (t0 == JS_TAG_FLOAT64) {
            double d = JS_VALUE_GET_FLOAT64(call_argv[0]);
            *pret = JS_NewBool(ctx, isfinite(d) && floor(d) == d);
            return 0;
        }
        *pret = JS_FALSE;
        return 0;
    }
    if (gf == js_number_isSafeInteger) {
        if (argc < 1) {
            *pret = JS_FALSE;
            return 0;
        }
        int t0 = JS_VALUE_GET_TAG(call_argv[0]);
        if (t0 == JS_TAG_INT) {
            *pret = JS_TRUE;
            return 0;
        }
        if (t0 == JS_TAG_FLOAT64) {
            *pret = JS_NewBool(ctx, is_safe_integer(JS_VALUE_GET_FLOAT64(call_argv[0])));
            return 0;
        }
        *pret = JS_FALSE;
        return 0;
    }
    if (gf == js_global_isNaN || gf == js_global_isFinite) {
        int want_nan = (gf == js_global_isNaN);
        if (argc < 1 || JS_IsUndefined(call_argv[0])) {
            *pret = JS_NewBool(ctx, want_nan);
            return 0;
        }
        int t0 = JS_VALUE_GET_TAG(call_argv[0]);
        if (t0 == JS_TAG_INT || t0 == JS_TAG_BOOL || t0 == JS_TAG_NULL) {
            *pret = JS_NewBool(ctx, !want_nan);
            return 0;
        }
        if (t0 == JS_TAG_FLOAT64) {
            double d = JS_VALUE_GET_FLOAT64(call_argv[0]);
            *pret = JS_NewBool(ctx, want_nan ? isnan(d) : isfinite(d));
            return 0;
        }
        return -1;
    }
    return -1;
}

static __maybe_unused __attribute__((noinline)) int
tjit_try_fast_cfunc_ctor_func(JSContext *ctx, TJitState *st, JSObject *fn, int argc,
                              JSValue *call_argv, JSValue *pret);

/* 13. parseInt, Number.prototype.{toString, toFixed}, decodeURI/Component, encodeURI/Component, JSON.{parse, stringify} */
static inline int tjit_fast_cf_num_uri_json(JSContext *ctx, TJitState *st, JSObject *fn,
                                            JSValueConst tval, int argc, JSValue *call_argv,
                                            int allow_method, JSValue *pret)
{
    JSCFunctionEnum cp = fn->u.cfunc.cproto;
    if (cp == JS_CFUNC_constructor_or_func)
        return tjit_try_fast_cfunc_ctor_func(ctx, st, fn, argc, call_argv, pret);

    if (cp == JS_CFUNC_generic_magic) {
        int mg = fn->u.cfunc.magic;
        if (fn->u.cfunc.c_function.generic_magic == js_global_decodeURI ||
            fn->u.cfunc.c_function.generic_magic == js_global_encodeURI) {
            if (argc >= 1) {
                int is_dec = (fn->u.cfunc.c_function.generic_magic == js_global_decodeURI);
                int exc = 0;
                JSValue owned = JS_UNDEFINED;
                JSString *s = tjit_cf_flat_str(ctx, st, call_argv[0], &owned, &exc);
                if (!s)
                    return exc ? 1 : -1;
                JSValue arg_dup = JS_IsUndefined(owned) ? JS_DupValue(ctx, call_argv[0]) : owned;
                JSValue r = is_dec ? qjs_decode_uri_str_fast(ctx, arg_dup, mg)
                                   : qjs_encode_uri_str_fast(ctx, arg_dup, mg);
                if (JS_IsUndefined(r)) {
                    JS_FreeValue(ctx, arg_dup);
                    return -1;
                }
                if (unlikely(JS_IsException(r)))
                    return 1;
                *pret = r;
                return 0;
            }
            return -1;
        }
        if (allow_method && fn->u.cfunc.c_function.generic_magic == js_number_toString && mg == 0) {
            int tt = JS_VALUE_GET_TAG(tval);
            if ((tt == JS_TAG_INT || tt == JS_TAG_FLOAT64) &&
                (argc == 0 || JS_IsUndefined(call_argv[0]) ||
                 (JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT &&
                  JS_VALUE_GET_INT(call_argv[0]) == 10))) {
                if (tt != JS_TAG_INT)
                    tjit_ensure_sf_for_cfunc(st);
                JSValue res = (tt == JS_TAG_INT)
                                  ? qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(tval))
                                  : js_number_toString(ctx, tval, 0, NULL, 1);
                if (unlikely(JS_IsException(res)))
                    return 1;
                *pret = res;
                return 0;
            }
        }
        return -1;
    }

    JSCFunction *gf = fn->u.cfunc.c_function.generic;
    if (gf == js_parseInt)
        return tjit_fast_parse_int(ctx, argc, call_argv, pret) ? 0 : -1;

    if (gf == js_parseFloat) {
        if (argc >= 1) {
            int t0 = JS_VALUE_GET_TAG(call_argv[0]);
            if (t0 == JS_TAG_INT) {
                *pret = call_argv[0];
                return 0;
            }
            if (t0 == JS_TAG_FLOAT64) {
                double d = JS_VALUE_GET_FLOAT64(call_argv[0]);
                *pret = (d == 0.0) ? js_int32(0) : call_argv[0];
                return 0;
            }
            if (t0 == JS_TAG_STRING) {
                JSValue r = js_parseFloat(ctx, JS_UNDEFINED, 1, (JSValueConst *)call_argv);
                if (unlikely(JS_IsException(r)))
                    return 1;
                *pret = r;
                return 0;
            }
        }
        return -1;
    }
    if (gf == js_Date_now) {
        JSValue r = js_Date_now(ctx, JS_UNDEFINED, 0, NULL);
        if (unlikely(JS_IsException(r)))
            return 1;
        *pret = r;
        return 0;
    }
    if (allow_method &&
        (gf == js_number_toFixed || gf == js_number_toExponential || gf == js_number_toPrecision)) {
        int tt = JS_VALUE_GET_TAG(tval);
        if (tt == JS_TAG_INT || tt == JS_TAG_FLOAT64) {
            JSValueConst arg0 = argc > 0 ? call_argv[0] : JS_UNDEFINED;
            int min_digits = (gf == js_number_toPrecision) ? 1 : 0;
            int safe_arg = (JS_IsUndefined(arg0) || (JS_VALUE_GET_TAG(arg0) == JS_TAG_INT &&
                                                     JS_VALUE_GET_INT(arg0) >= min_digits &&
                                                     JS_VALUE_GET_INT(arg0) <= 100));
            if (unlikely(!safe_arg))
                return -1;
            JSValue res = gf(ctx, tval, 1, &arg0);
            if (unlikely(JS_IsException(res)))
                return 1;
            *pret = res;
            return 0;
        }
    }

    if (gf == TJIT_CFUNC_JSON_PARSE && argc >= 1 &&
        (argc < 2 || !JS_IsFunction(ctx, call_argv[1]))) {
        if (unlikely(JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_STRING))
            tjit_ensure_sf_for_cfunc(st);
        int jp_ok = 0;
        JSValue res = qjs_json_parse_fast(ctx, call_argv[0], &jp_ok);
        if (!jp_ok)
            return -1;
        if (unlikely(JS_IsException(res)))
            return 1;
        *pret = res;
        return 0;
    }
    if (gf == TJIT_CFUNC_JSON_STRINGIFY && argc >= 1 &&
        (argc < 2 || JS_IsUndefined(call_argv[1])) && (argc < 3 || JS_IsUndefined(call_argv[2]))) {
        JSValue res = JS_UNDEFINED;
        int rc = qjs_json_stringify_fast(ctx, call_argv[0], &res);
        if (unlikely(rc == 0)) {
            ctx->rt->json_fast_skip_once = 1;
            return -1;
        }
        if (unlikely(rc < 0))
            return 1;
        *pret = res;
        return 0;
    }
    return -1;
}

/* 14. Math.{imul, clz32, min, max, floor, ceil, round, trunc, abs, sqrt, pow, atan2, ...} */
static inline int tjit_cf_to_u32_prim(JSValueConst v, uint32_t *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (likely(tag == JS_TAG_INT)) {
        *out = (uint32_t)JS_VALUE_GET_INT(v);
        return 1;
    }
    if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_NULL) {
        *out = 0u;
        return 1;
    }
    if (tag == JS_TAG_BOOL) {
        *out = (uint32_t)JS_VALUE_GET_BOOL(v);
        return 1;
    }
    if (tag == JS_TAG_FLOAT64) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (!isfinite(d) || d == 0.0) {
            *out = 0u;
            return 1;
        }
        if (d >= -2147483648.0 && d <= 4294967295.0) {
            int64_t i64 = (int64_t)d;
            *out = (uint32_t)i64;
            return 1;
        }
    }
    return 0;
}

static inline int tjit_fast_cf_math_num(JSContext *ctx, JSObject *fn, JSValueConst tval, int argc,
                                        JSValue *call_argv, JSValue *pret)
{
    JSCFunctionEnum cp = fn->u.cfunc.cproto;
    if (cp == JS_CFUNC_f_f) {
        double d1;
        if (argc < 1) {
            d1 = NAN;
        } else if (JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) {
            double (*ff)(double) = fn->u.cfunc.c_function.f_f;
            if (ff == js_math_floor || ff == js_math_ceil || ff == js_math_round ||
                ff == js_math_trunc) {
                *pret = call_argv[0];
                return 0;
            }
            if (ff == js_math_fabs) {
                int32_t iv = JS_VALUE_GET_INT(call_argv[0]);
                if (likely(iv != INT32_MIN)) {
                    *pret = js_int32(iv < 0 ? -iv : iv);
                    return 0;
                }
            }
            d1 = (double)JS_VALUE_GET_INT(call_argv[0]);
        } else if (JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_FLOAT64) {
            d1 = JS_VALUE_GET_FLOAT64(call_argv[0]);
        } else {
            return -1;
        }
        *pret = js_number(fn->u.cfunc.c_function.f_f(d1));
        return 0;
    }
    if (cp == JS_CFUNC_f_f_f) {
        if (argc >= 2) {
            int t0 = JS_VALUE_GET_TAG(call_argv[0]), t1 = JS_VALUE_GET_TAG(call_argv[1]);
            if (t1 == JS_TAG_INT && fn->u.cfunc.c_function.f_f_f == js_math_pow &&
                ((t0 == JS_TAG_INT && JS_VALUE_GET_INT(call_argv[0]) == 2) ||
                 (t0 == JS_TAG_FLOAT64 && JS_VALUE_GET_FLOAT64(call_argv[0]) == 2.0))) {
                int32_t exp_i = JS_VALUE_GET_INT(call_argv[1]);
                if ((uint32_t)exp_i <= 30u) {
                    *pret = js_int32((int32_t)(1u << (uint32_t)exp_i));
                    return 0;
                }
                if ((uint32_t)(exp_i + 1022) <= 2045u) {
                    union {
                        uint64_t u;
                        double d;
                    } u2;
                    u2.u = (uint64_t)(uint32_t)(exp_i + 1023) << 52;
                    *pret = js_float64(u2.d);
                    return 0;
                }
                if (exp_i >= -1074 && exp_i < -1022) {
                    union {
                        uint64_t u;
                        double d;
                    } u2;
                    u2.u = 1ULL << (uint32_t)(exp_i + 1074);
                    *pret = js_float64(u2.d);
                    return 0;
                }
                *pret = (exp_i > 1023) ? js_float64(INFINITY) : js_int32(0);
                return 0;
            }
            if ((t0 == JS_TAG_INT || t0 == JS_TAG_FLOAT64) &&
                (t1 == JS_TAG_INT || t1 == JS_TAG_FLOAT64)) {
                double d1 = (t0 == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(call_argv[0])
                                               : JS_VALUE_GET_FLOAT64(call_argv[0]);
                double d2 = (t1 == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(call_argv[1])
                                               : JS_VALUE_GET_FLOAT64(call_argv[1]);
                *pret = js_number(fn->u.cfunc.c_function.f_f_f(d1, d2));
                return 0;
            }
        }
        return -1;
    }
    if (cp == JS_CFUNC_generic_magic && fn->u.cfunc.c_function.generic_magic == js_math_min_max) {
        int mg = fn->u.cfunc.magic;
        if (argc == 2) {
            int t0 = JS_VALUE_GET_TAG(call_argv[0]), t1 = JS_VALUE_GET_TAG(call_argv[1]);
            if (t0 == JS_TAG_INT && t1 == JS_TAG_INT) {
                int32_t a = JS_VALUE_GET_INT(call_argv[0]), b = JS_VALUE_GET_INT(call_argv[1]);
                *pret = js_int32(mg ? (a > b ? a : b) : (a < b ? a : b));
                return 0;
            }
            if ((t0 == JS_TAG_INT || t0 == JS_TAG_FLOAT64) &&
                (t1 == JS_TAG_INT || t1 == JS_TAG_FLOAT64)) {
                *pret = js_math_min_max(ctx, tval, 2, (JSValueConst *)call_argv, mg);
                return 0;
            }
        } else if (argc <= 8) {
            for (int i = 0; i < argc; i++) {
                int ti = JS_VALUE_GET_TAG(call_argv[i]);
                if (ti != JS_TAG_INT && ti != JS_TAG_FLOAT64)
                    return -1;
            }
            *pret = js_math_min_max(ctx, tval, argc, (JSValueConst *)call_argv, mg);
            return 0;
        }
        return -1;
    }
    if (cp == JS_CFUNC_generic) {
        if (fn->u.cfunc.c_function.generic == js_math_imul) {
            uint32_t a = 0, b = 0;
            if (argc >= 1 && !tjit_cf_to_u32_prim(call_argv[0], &a))
                return -1;
            if (argc >= 2 && !tjit_cf_to_u32_prim(call_argv[1], &b))
                return -1;
            *pret = js_int32((int32_t)(a * b));
            return 0;
        }
        if (fn->u.cfunc.c_function.generic == js_math_clz32) {
            uint32_t a = 0;
            if (argc >= 1 && !tjit_cf_to_u32_prim(call_argv[0], &a))
                return -1;
            *pret = js_int32(a == 0u ? 32 : clz32(a));
            return 0;
        }
        if (fn->u.cfunc.c_function.generic == js_math_random) {
            JSValue r = js_math_random(ctx, JS_UNDEFINED, 0, NULL);
            if (unlikely(JS_IsException(r)))
                return 1;
            *pret = r;
            return 0;
        }
    }
    return -1;
}

/* ---- Direct Stub-Callable Per-Family Leaf Handlers (O(1) dcs_cfunc_tab targets!) ---- */

#define TJIT_DEF_CF_METHOD_LEAF(name, helper_expr)                                                 \
    static __maybe_unused __attribute__((noinline, hot)) int name(                                 \
        TJitState *st, JSValue *call_argv, int argc, int call_mode)                                \
    {                                                                                              \
        if (unlikely(!(call_mode & 1)))                                                            \
            return -1;                                                                             \
        JSContext *ctx = st->ctx;                                                                  \
        JSObject *fn = JS_VALUE_GET_OBJ(call_argv[-1]);                                            \
        JSValue tval = call_argv[-2];                                                              \
        JSValue res = JS_UNDEFINED;                                                                \
        int rc = (helper_expr);                                                                    \
        if (likely(rc == 0))                                                                       \
            return tjit_cf_commit_ok(ctx, fn, call_argv, argc, call_mode, res);                    \
        return unlikely(rc > 0) ? tjit_cf_commit_exc(ctx, st, call_argv, argc, call_mode) : -1;    \
    }

#define TJIT_DEF_CF_ANY_LEAF(name, helper_expr)                                                    \
    static __maybe_unused __attribute__((noinline, hot)) int name(                                 \
        TJitState *st, JSValue *call_argv, int argc, int call_mode)                                \
    {                                                                                              \
        JSContext *ctx = st->ctx;                                                                  \
        JSObject *fn = JS_VALUE_GET_OBJ(call_argv[-1]);                                            \
        JSValue tval = (call_mode & 1) ? call_argv[-2] : JS_UNDEFINED;                             \
        JSValue res = JS_UNDEFINED;                                                                \
        int rc = (helper_expr);                                                                    \
        if (likely(rc == 0))                                                                       \
            return tjit_cf_commit_ok(ctx, fn, call_argv, argc, call_mode, res);                    \
        return unlikely(rc > 0) ? tjit_cf_commit_exc(ctx, st, call_argv, argc, call_mode) : -1;    \
    }

TJIT_DEF_CF_METHOD_LEAF(tjit_cf_string_sub,
                        tjit_fast_cf_string_sub(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_string_case_trim,
                        tjit_fast_cf_string_case_trim(ctx, st, fn, tval, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_string_search,
                        tjit_fast_cf_string_search(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_ANY_LEAF(tjit_cf_string_char, tjit_fast_cf_string_char(ctx, st, fn, tval, argc,
                                                                   call_argv, call_mode & 1, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_string_concat_pad,
                        tjit_fast_cf_string_concat_pad(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_string_split,
                        tjit_fast_cf_string_split(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_string_replace,
                        tjit_fast_cf_string_replace(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_regexp_ops,
                        tjit_fast_cf_regexp_ops(ctx, st, fn, tval, argc, call_argv, 1, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_array_ops,
                        tjit_fast_cf_array_ops(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_map_set_ops,
                        tjit_fast_cf_map_set_ops(ctx, st, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_ANY_LEAF(tjit_cf_object_ops, tjit_fast_cf_object_ops(ctx, st, fn, tval, argc, call_argv,
                                                                 call_mode & 1, &res))
TJIT_DEF_CF_ANY_LEAF(tjit_cf_predicates,
                     ((void)tval, tjit_fast_cf_predicates(ctx, fn, argc, call_argv, &res)))
TJIT_DEF_CF_ANY_LEAF(tjit_cf_num_uri_json,
                     (!((call_mode & 1) == 0 || fn->u.cfunc.cproto != JS_CFUNC_constructor_or_func)
                          ? -1
                          : tjit_fast_cf_num_uri_json(ctx, st, fn, tval, argc, call_argv,
                                                      call_mode & 1, &res)))
TJIT_DEF_CF_ANY_LEAF(tjit_cf_math_num, tjit_fast_cf_math_num(ctx, fn, tval, argc, call_argv, &res))
TJIT_DEF_CF_METHOD_LEAF(tjit_cf_promise_ops,
                        tjit_fast_promise_then_catch(ctx, fn, tval, argc, call_argv, &res))

#undef TJIT_DEF_CF_METHOD_LEAF
#undef TJIT_DEF_CF_ANY_LEAF

/* Reentrant HOF / Sort / Iterator-Next Leaf Handler (invoked via cf_h_reentrant_c with borrowed slots materialized) */
static inline int tjit_caller_is_void_hof(const TJitState *st)
{
    if (!st || !st->b || !st->pc)
        return 0;
    TJitRuntime *jrt_v = st->ctx ? st->ctx->rt->tjit_rt : NULL;
    if (likely(jrt_v && jrt_v->last_void_hof_pc == (const void *)st->pc))
        return (int)jrt_v->last_void_hof_res;
    const uint8_t *bc = st->b->byte_code_buf;
    uint32_t bc_len = (uint32_t)st->b->byte_code_len;
    if (!bc || st->pc < bc || st->pc >= bc + bc_len)
        return 0;
    uint32_t pos = (uint32_t)(st->pc - bc);
    if (pos + 4u <= bc_len && bc[pos] == OP_call_method) {
        uint32_t cur = pos + 3u;
        for (int hop = 0; hop < 4 && cur < bc_len; hop++) {
            uint8_t next_op = bc[cur];
            if (next_op == OP_drop || next_op == OP_return_undef) {
                if (jrt_v) {
                    jrt_v->last_void_hof_pc = (const void *)st->pc;
                    jrt_v->last_void_hof_res = 1u;
                }
                return 1;
            }
            if (next_op == OP_goto8 && cur + 2u <= bc_len) {
                int32_t tgt = (int32_t)cur + 1 + (int8_t)bc[cur + 1u];
                if (tgt < 0 || (uint32_t)tgt >= bc_len)
                    break;
                cur = (uint32_t)tgt;
                continue;
            }
            if (next_op == OP_goto16 && cur + 3u <= bc_len) {
                int32_t tgt = (int32_t)cur + 1 + (int16_t)get_u16(bc + cur + 1u);
                if (tgt < 0 || (uint32_t)tgt >= bc_len)
                    break;
                cur = (uint32_t)tgt;
                continue;
            }
            if (next_op == OP_goto && cur + 5u <= bc_len) {
                int32_t tgt = (int32_t)cur + 1 + (int32_t)get_u32(bc + cur + 1u);
                if (tgt < 0 || (uint32_t)tgt >= bc_len)
                    break;
                cur = (uint32_t)tgt;
                continue;
            }
            break;
        }
    }
    if (jrt_v) {
        jrt_v->last_void_hof_pc = (const void *)st->pc;
        jrt_v->last_void_hof_res = 0u;
    }
    return 0;
}

static __maybe_unused __attribute__((noinline, hot)) int
tjit_cf_reentrant_hof(TJitState *st, JSValue *call_argv, int argc, int is_method)
{
    if (unlikely(!(is_method & 1)))
        return -1;
    JSContext *ctx = st->ctx;
    JSObject *fn = JS_VALUE_GET_OBJ(call_argv[-1]);
    JSCFunctionEnum cp = fn->u.cfunc.cproto;
    JSValue tval = call_argv[-2];
    JSValue res = JS_UNDEFINED;
    int rc = -1;

    if (cp == JS_CFUNC_generic_magic) {
        if (fn->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ARRAY_EVERY ||
            fn->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ARRAY_REDUCE ||
            fn->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ARRAY_FIND) {
            int is_red = (fn->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ARRAY_REDUCE);
            int hrc = tjit_fast_array_hof_ex(ctx, st, fn, tval, argc, call_argv, is_red,
                                             !is_red && tjit_caller_is_void_hof(st), &res);
            rc = (hrc == 0) ? 0 : (hrc > 0 ? 1 : -1);
        } else if (argc <= 1 && fn->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ASYNC_GEN_NEXT &&
                   fn->u.cfunc.magic == 0) {
            tjit_ensure_sf_for_cfunc(st);
            JSValueConst arg0 = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
            res = TJIT_CFUNC_ASYNC_GEN_NEXT(ctx, tval, argc, &arg0, 0);
            rc = unlikely(JS_IsException(res)) ? 1 : 0;
        }
    } else if (cp == JS_CFUNC_generic) {
        if (fn->u.cfunc.c_function.generic == TJIT_CFUNC_ARRAY_SORT ||
            fn->u.cfunc.c_function.generic == js_array_sort) {
            int srt_rc = tjit_fast_array_sort(ctx, fn, tval, argc, call_argv, &res);
            if (unlikely(srt_rc < 0))
                tjit_ensure_sf_for_cfunc(st);
            rc = (srt_rc == 0) ? 0 : (srt_rc > 0 ? 1 : -1);
        }
    } else if (cp == JS_CFUNC_iterator_next && argc <= 1) {
        int mg = fn->u.cfunc.magic;
        if ((fn->u.cfunc.c_function.iterator_next == js_regexp_string_iterator_next && mg == 0) ||
            (fn->u.cfunc.c_function.iterator_next == js_generator_next && (uint32_t)mg <= 2u) ||
            fn->u.cfunc.c_function.iterator_next == js_map_iterator_next) {
            if (fn->u.cfunc.c_function.iterator_next == js_generator_next)
                tjit_ensure_sf_for_cfunc(st);
            JSValueConst arg0 = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
            int done = 0;
            JSValue val = fn->u.cfunc.c_function.iterator_next(ctx, tval, argc, &arg0, &done, mg);
            if (unlikely(JS_IsException(val))) {
                rc = 1;
            } else {
                if (done == 2) {
                    res = val;
                } else if (fn->u.cfunc.c_function.iterator_next != js_regexp_string_iterator_next) {
                    QJSFastValuePools *fp = ctx->rt->fast_pools;
                    JSValue po;
                    if (likely(fp && fp->iter_result_shape &&
                               JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) &&
                               fp->iter_result_shape->proto ==
                                   JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) &&
                               tjit_try_create_iter_result(ctx, fp->iter_result_shape, val,
                                                           done != 0, &po))) {
                        res = po;
                    } else {
                        res = js_create_iterator_result(ctx, val, done != 0);
                    }
                } else {
                    res = js_create_iterator_result(ctx, val, done != 0);
                }
                rc = unlikely(JS_IsException(res)) ? 1 : 0;
            }
        }
    }

    if (likely(rc == 0))
        return tjit_cf_commit_ok(ctx, fn, call_argv, argc, is_method & 1, res);
    if (unlikely(rc > 0)) {
        tjit_ensure_sf_for_cfunc(st);
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    return -1;
}

static inline int tjit_call_generic_cfunc_frame(JSContext *ctx, TJitState *st, JSValue fn_val,
                                                JSObject *fn, JSValueConst tval, int argc,
                                                JSValue *argv, JSValue *pret)
{
    JSCFunctionEnum cp = fn->u.cfunc.cproto;
    if ((cp == JS_CFUNC_generic || cp == JS_CFUNC_generic_magic ||
         cp == JS_CFUNC_constructor_or_func) &&
        !(cp == JS_CFUNC_generic && fn->u.cfunc.c_function.generic == js_function_call)) {
        int arg_len = fn->u.cfunc.length;
        JSRuntime *rt = ctx->rt;
        if (unlikely(arg_len > 8 || js_check_stack_overflow(rt, 512)))
            return -1;
        if (unlikely(--ctx->interrupt_counter <= 0 && __js_poll_interrupts(ctx))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        tjit_ensure_sf_for_cfunc(st);
        JSValue c_pad[8];
        JSValueConst *arg_buf = (JSValueConst *)argv;
        int sf_argc = argc;
        if (argc < arg_len) {
            for (int i = 0; i < argc; i++)
                c_pad[i] = argv[i];
            for (int i = argc; i < arg_len; i++)
                c_pad[i] = JS_UNDEFINED;
            arg_buf = (JSValueConst *)c_pad;
            sf_argc = arg_len;
        }
        JSStackFrame c_sf = {
            .prev_frame = rt->current_stack_frame,
            .cur_func = fn_val,
            .arg_buf = (JSValue *)arg_buf,
            .arg_count = (uint16_t)sf_argc,
            .is_strict_mode = true,
        };
        rt->current_stack_frame = &c_sf;
        JSValue res =
            (cp == JS_CFUNC_constructor_or_func)
                ? fn->u.cfunc.c_function.constructor_or_func(ctx, JS_UNDEFINED, argc, arg_buf)
                : ((cp == JS_CFUNC_generic)
                       ? fn->u.cfunc.c_function.generic(ctx, tval, argc, arg_buf)
                       : fn->u.cfunc.c_function.generic_magic(ctx, tval, argc, arg_buf,
                                                              fn->u.cfunc.magic));
        rt->current_stack_frame = c_sf.prev_frame;
        if (unlikely(JS_IsException(res))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        *pret = res;
        return 0;
    }
    return -1;
}

/* Compact Zero-Scan Generic C-Builtin Bridge (for unregistered dcs_cfunc_tab misses) */
static __maybe_unused __attribute__((noinline)) int
tjit_cf_generic_bridge(TJitState *st, JSValue *call_argv, int argc, int is_method)
{
    JSContext *ctx = st->ctx;
    JSObject *fn = JS_VALUE_GET_OBJ(call_argv[-1]);
    if (unlikely(fn->u.cfunc.realm != ctx))
        return -1;
    JSCFunctionEnum cp = fn->u.cfunc.cproto;
    JSValue tval = (is_method & 1) ? call_argv[-2] : JS_UNDEFINED;
    JSValue res = JS_UNDEFINED;

    if (cp == JS_CFUNC_f_f || cp == JS_CFUNC_f_f_f) {
        return (tjit_fast_cf_math_num(ctx, fn, tval, argc, call_argv, &res) == 0)
                   ? tjit_cf_commit_ok(ctx, fn, call_argv, argc, is_method & 1, res)
                   : -1;
    }
    int grc =
        tjit_call_generic_cfunc_frame(ctx, st, call_argv[-1], fn, tval, argc, call_argv, &res);
    return (grc == 0) ? tjit_cf_commit_ok(ctx, fn, call_argv, argc, is_method & 1, res) : grc;
}

static __maybe_unused void tjit_dcs_cfunc_tab_insert_ex(TJitRuntime *jrt, uint64_t cfunc,
                                                        uint8_t *target, void *c_handler)
{
    if (!jrt || !cfunc || !target)
        return;
    uint32_t idx = (uint32_t)(((cfunc >> 4) ^ (cfunc >> 12)) & TJIT_DCS_CFUNC_TAB_MASK);
    for (uint32_t step = 0; step < TJIT_DCS_CFUNC_TAB_SIZE; step++) {
        uint64_t cur = jrt->dcs_cfunc_tab[idx].cfunc;
        if (cur == cfunc)
            return;
        if (cur == 0) {
            jrt->dcs_cfunc_tab[idx].cfunc = cfunc;
            jrt->dcs_cfunc_tab[idx].target = target;
            jrt->dcs_cfunc_tab[idx].c_handler = c_handler;
            jrt->dcs_cfunc_tab[idx].flags = 0;
            return;
        }
        idx = (idx + 1u) & TJIT_DCS_CFUNC_TAB_MASK;
    }
}

static inline TJitT2DynCallSite *tjit_alloc_dyn_call_site(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (!jrt->dyn_call_pool) {
        jrt->dyn_call_pool = calloc(TJIT_DYN_CALL_POOL_MAX, sizeof(TJitT2DynCallSite));
        jrt->dyn_call_pool_next = 0;
    }
    if (!jrt->dyn_call_pool || jrt->dyn_call_pool_next >= TJIT_DYN_CALL_POOL_MAX)
        return NULL;
    return &((TJitT2DynCallSite *)jrt->dyn_call_pool)[jrt->dyn_call_pool_next++];
}

/* Shared 256-slot O(1) C-Builtin Table Initializer used identically by both native backends */
static __maybe_unused void tjit_populate_dcs_cfunc_tab(
    TJitRuntime *jrt, uint8_t *t_direct_c, uint8_t *t_reentrant_c, uint8_t *t_pop, uint8_t *t_push,
    uint8_t *t_imul, uint8_t *t_clz32, uint8_t *t_minmax, uint8_t *t_is_array, uint8_t *t_pow2,
    uint8_t *t_math_i32, uint8_t *t_math_abs, uint8_t *t_math_sqrt, uint8_t *t_charcodeat,
    uint8_t *t_fromcharcode, uint8_t *t_num_pred, uint8_t *t_charat, uint8_t *t_fncall)
{
    memset(jrt->dcs_cfunc_tab, 0, sizeof(jrt->dcs_cfunc_tab));
    jrt->dcs_cf_direct_c = t_direct_c;
    jrt->dcs_cf_reentrant_c = t_reentrant_c;
#define REG_ASM(sym, asm_tgt, fb_c)                                                                \
    tjit_dcs_cfunc_tab_insert_ex(jrt, (uint64_t)(uintptr_t)(sym), (asm_tgt),                       \
                                 (void *)(uintptr_t)(fb_c))
#define REG_DIR(sym, fn_c)                                                                         \
    tjit_dcs_cfunc_tab_insert_ex(jrt, (uint64_t)(uintptr_t)(sym), t_direct_c,                      \
                                 (void *)(uintptr_t)(fn_c))
#define REG_REE(sym, fn_c)                                                                         \
    tjit_dcs_cfunc_tab_insert_ex(jrt, (uint64_t)(uintptr_t)(sym), t_reentrant_c,                   \
                                 (void *)(uintptr_t)(fn_c))

    /* Pure-ASM Zero-Frame Lanes (with specialized C fallback handler in slot->c_handler) */
    REG_ASM(TJIT_CFUNC_ARRAY_POP, t_pop, NULL);
    REG_ASM(js_array_push, t_push, NULL);
    REG_ASM(js_math_imul, t_imul, tjit_cf_math_num);
    REG_ASM(js_math_clz32, t_clz32, tjit_cf_math_num);
    REG_ASM(js_math_min_max, t_minmax, tjit_cf_math_num);
    REG_ASM(js_array_isArray, t_is_array, tjit_cf_predicates);
    if (t_fncall)
        REG_ASM(js_function_call, t_fncall, tjit_cf_generic_bridge);

    /* String Family (Borrow-Aware Direct Leaf Handlers) */
    REG_DIR(js_string_slice, tjit_cf_string_sub);
    REG_DIR(js_string_substring, tjit_cf_string_sub);
    REG_DIR(js_string_substr, tjit_cf_string_sub);
    REG_DIR(js_string_toLowerCase, tjit_cf_string_case_trim);
    REG_DIR(js_string_trim, tjit_cf_string_case_trim);
    REG_DIR(js_string_toString, tjit_cf_string_case_trim);
    REG_DIR(js_string_indexOf, tjit_cf_string_search);
    REG_DIR(js_string_includes, tjit_cf_string_search);
    REG_ASM(js_string_charCodeAt, t_charcodeat ? t_charcodeat : t_direct_c, tjit_cf_string_char);
    REG_ASM(js_string_charAt, t_charat ? t_charat : t_direct_c, tjit_cf_string_char);
    REG_DIR(js_string_codePointAt, tjit_cf_string_char);
    REG_DIR(js_string_at, tjit_cf_string_char);
    REG_ASM(js_string_fromCharCode, t_fromcharcode ? t_fromcharcode : t_direct_c,
            tjit_cf_string_char);
    REG_DIR(js_string_fromCodePoint, tjit_cf_string_char);
    REG_DIR(js_string_concat, tjit_cf_string_concat_pad);
    REG_DIR(js_string_pad, tjit_cf_string_concat_pad);
    REG_DIR(js_string_repeat, tjit_cf_string_concat_pad);
    REG_DIR(TJIT_CFUNC_LOCALE_COMPARE, tjit_cf_string_concat_pad);
    REG_DIR(js_string_split, tjit_cf_string_split);
    REG_DIR(TJIT_CFUNC_REGEXP_SPLIT, tjit_cf_string_split);
    REG_DIR(js_string_replace, tjit_cf_string_replace);
    REG_DIR(TJIT_CFUNC_REGEXP_REPLACE, tjit_cf_string_replace);

    /* RegExp Family */
    REG_DIR(js_regexp_exec, tjit_cf_regexp_ops);
    REG_DIR(js_regexp_test, tjit_cf_regexp_ops);
    REG_DIR(js_string_match, tjit_cf_regexp_ops);
    REG_DIR(TJIT_CFUNC_REGEXP_MATCH, tjit_cf_regexp_ops);
    REG_DIR(js_regexp_Symbol_search, tjit_cf_regexp_ops);

    /* Array & Collection Family */
    REG_DIR(js_array_join, tjit_cf_array_ops);
    REG_DIR(js_array_slice, tjit_cf_array_ops);
    REG_DIR(js_array_indexOf, tjit_cf_array_ops);
    REG_DIR(js_array_includes, tjit_cf_array_ops);
    REG_DIR(js_array_reverse, tjit_cf_array_ops);
    REG_DIR(js_array_at, tjit_cf_array_ops);
    REG_DIR(js_array_from, tjit_cf_array_ops);
    REG_DIR(js_map_get, tjit_cf_map_set_ops);
    REG_DIR(js_map_has, tjit_cf_map_set_ops);
    REG_DIR(js_map_delete, tjit_cf_map_set_ops);
    REG_DIR(js_map_set, tjit_cf_map_set_ops);
    REG_DIR(js_create_map_iterator, tjit_cf_map_set_ops);

    /* Object Family */
    REG_DIR(js_object_is, tjit_cf_object_ops);
    REG_DIR(js_object_assign, tjit_cf_object_ops);
    REG_DIR(js_object_keys, tjit_cf_object_ops);
    REG_DIR(js_object_fromEntries, tjit_cf_object_ops);
    REG_DIR(js_object_hasOwnProperty, tjit_cf_object_ops);
    REG_DIR(js_object_hasOwn, tjit_cf_object_ops);
    REG_DIR(js_object_create, tjit_cf_object_ops);
    REG_DIR(js_object_getPrototypeOf, tjit_cf_object_ops);
    REG_DIR(js_object_toString, tjit_cf_object_ops);
    REG_DIR(js_promise_then, tjit_cf_promise_ops);
    REG_DIR(js_promise_catch, tjit_cf_promise_ops);

    /* Predicates, Number, URI, JSON, Math & DataView */
    REG_ASM(js_number_isNaN, t_num_pred ? t_num_pred : t_direct_c, tjit_cf_predicates);
    REG_ASM(js_number_isFinite, t_num_pred ? t_num_pred : t_direct_c, tjit_cf_predicates);
    REG_ASM(js_number_isInteger, t_num_pred ? t_num_pred : t_direct_c, tjit_cf_predicates);
    REG_DIR(js_number_isSafeInteger, tjit_cf_predicates);
    REG_DIR(js_global_isNaN, tjit_cf_predicates);
    REG_DIR(js_global_isFinite, tjit_cf_predicates);
    REG_DIR(js_parseInt, tjit_cf_num_uri_json);
    REG_DIR(js_parseFloat, tjit_cf_num_uri_json);
    REG_DIR(js_Date_now, tjit_cf_num_uri_json);
    REG_DIR(js_global_decodeURI, tjit_cf_num_uri_json);
    REG_DIR(js_global_encodeURI, tjit_cf_num_uri_json);
    REG_DIR(TJIT_CFUNC_JSON_PARSE, tjit_cf_num_uri_json);
    REG_DIR(TJIT_CFUNC_JSON_STRINGIFY, tjit_cf_num_uri_json);
    REG_DIR(js_number_toString, tjit_cf_num_uri_json);
    REG_DIR(js_number_toFixed, tjit_cf_num_uri_json);
    REG_DIR(js_number_toExponential, tjit_cf_num_uri_json);
    REG_DIR(js_number_toPrecision, tjit_cf_num_uri_json);
    REG_DIR(js_string_constructor, tjit_cf_num_uri_json);
    REG_DIR(js_boolean_constructor, tjit_cf_num_uri_json);
    REG_DIR(js_number_constructor, tjit_cf_num_uri_json);
    REG_DIR(js_bigint_constructor, tjit_cf_num_uri_json);
    REG_ASM(js_math_floor, t_math_i32 ? t_math_i32 : t_direct_c, tjit_cf_math_num);
    REG_ASM(js_math_ceil, t_math_i32 ? t_math_i32 : t_direct_c, tjit_cf_math_num);
    REG_ASM(js_math_round, t_math_i32 ? t_math_i32 : t_direct_c, tjit_cf_math_num);
    REG_ASM(js_math_trunc, t_math_i32 ? t_math_i32 : t_direct_c, tjit_cf_math_num);
    REG_ASM(js_math_fabs, t_math_abs ? t_math_abs : t_direct_c, tjit_cf_math_num);
    REG_ASM(js_math_sqrt, t_math_sqrt ? t_math_sqrt : t_direct_c, tjit_cf_math_num);
    REG_ASM(js_math_pow, t_pow2 ? t_pow2 : t_direct_c, tjit_cf_math_num);
    REG_DIR(js_math_atan2, tjit_cf_math_num);
    REG_DIR(js_math_random, tjit_cf_math_num);
    REG_DIR(js_math_sin, tjit_cf_math_num);
    REG_DIR(js_math_cos, tjit_cf_math_num);
    REG_DIR(js_math_tan, tjit_cf_math_num);
    REG_DIR(js_math_asin, tjit_cf_math_num);
    REG_DIR(js_math_acos, tjit_cf_math_num);
    REG_DIR(js_math_atan, tjit_cf_math_num);
    REG_DIR(js_math_log, tjit_cf_math_num);
    REG_DIR(js_math_log2, tjit_cf_math_num);
    REG_DIR(js_math_log10, tjit_cf_math_num);
    REG_DIR(js_math_exp, tjit_cf_math_num);
    REG_DIR(js_math_sign, tjit_cf_math_num);
    REG_DIR(js_math_fround, tjit_cf_math_num);

    /* Reentrant HOF / Sort / Iterator-Next Family (materialized upfront in ASM) */
    REG_REE(TJIT_CFUNC_ARRAY_EVERY, tjit_cf_reentrant_hof);
    REG_REE(TJIT_CFUNC_ARRAY_REDUCE, tjit_cf_reentrant_hof);
    REG_REE(TJIT_CFUNC_ARRAY_FIND, tjit_cf_reentrant_hof);
    REG_REE(TJIT_CFUNC_ARRAY_SORT, tjit_cf_reentrant_hof);
    REG_REE(js_generator_next, tjit_cf_reentrant_hof);
    REG_REE(js_regexp_string_iterator_next, tjit_cf_reentrant_hof);
    REG_REE(js_map_iterator_next, tjit_cf_reentrant_hof);
    REG_REE(TJIT_CFUNC_ASYNC_GEN_NEXT, tjit_cf_reentrant_hof);

#undef REG_ASM
#undef REG_DIR
#undef REG_REE
}

static __maybe_unused __attribute__((noinline)) int
tjit_try_fast_cfunc_ctor_func(JSContext *ctx, TJitState *st, JSObject *fn, int argc,
                              JSValue *call_argv, JSValue *pret)
{
    if (fn->u.cfunc.c_function.constructor_or_func == js_bigint_constructor && argc == 1) {
        int at = JS_VALUE_GET_TAG(call_argv[0]);
        if (at == JS_TAG_INT) {
            *pret = __JS_NewShortBigInt(ctx, JS_VALUE_GET_INT(call_argv[0]));
            return 0;
        }
        if (at == JS_TAG_SHORT_BIG_INT || at == JS_TAG_BIG_INT) {
            *pret = JS_DupValue(ctx, call_argv[0]);
            return 0;
        }
        if (at == JS_TAG_FLOAT64) {
            double d = JS_VALUE_GET_FLOAT64(call_argv[0]);
            if (likely(isfinite(d) && d >= -9007199254740991.0 && d <= 9007199254740991.0)) {
                int64_t iv = (int64_t)d;
                if (likely((double)iv == d)) {
                    if (iv >= INT32_MIN && iv <= INT32_MAX) {
                        *pret = __JS_NewShortBigInt(ctx, (js_slimb_t)iv);
                    } else {
                        (void)st;
                        JSBigInt *rb = qjs_bigint_alloc_fast(ctx, 2);
                        if (unlikely(!rb))
                            return 1;
                        rb->tab[0] = (js_limb_t)(uint64_t)iv;
                        rb->tab[1] = (js_limb_t)((uint64_t)iv >> 32);
                        *pret = JS_MKPTR(JS_TAG_BIG_INT, rb);
                    }
                    return 0;
                }
            }
        }
        if (at == JS_TAG_STRING) {
            JSString *hs = JS_VALUE_GET_STRING(call_argv[0]);
            if (!hs->is_wide_char && hs->len >= 3 && hs->len <= 66) {
                const uint8_t *hp = str8(hs);
                if (hp[0] == '0' && (hp[1] == 'x' || hp[1] == 'X')) {
                    uint32_t limbs[9];
                    memset(limbs, 0, sizeof(limbs));
                    int hex_ok = 1;
                    uint32_t bit_pos = 0;
                    for (int32_t idx = (int32_t)hs->len - 1; idx >= 2; idx--) {
                        int hv = from_hex(hp[idx]);
                        if (unlikely(hv < 0)) {
                            hex_ok = 0;
                            break;
                        }
                        limbs[bit_pos >> 5] |= ((uint32_t)hv << (bit_pos & 31u));
                        bit_pos += 4u;
                    }
                    if (likely(hex_ok)) {
                        uint32_t nl = 9u;
                        while (nl > 1u && limbs[nl - 1u] == 0u)
                            nl--;
                        if ((limbs[nl - 1u] >> 31) != 0u)
                            nl++;
                        if (nl == 1u) {
                            *pret = __JS_NewShortBigInt(ctx, (js_slimb_t)limbs[0]);
                        } else {
                            JSBigInt *rb = qjs_bigint_alloc_fast(ctx, (int)nl);
                            if (unlikely(!rb))
                                return 1;
                            memcpy(rb->tab, limbs, nl * sizeof(js_limb_t));
                            *pret = JS_MKPTR(JS_TAG_BIG_INT, rb);
                        }
                        return 0;
                    }
                }
            }
        }
        return -1;
    }
    if (fn->u.cfunc.c_function.constructor_or_func == js_string_constructor) {
        if (argc == 0) {
            *pret = JS_AtomToString(ctx, JS_ATOM_empty_string);
            return unlikely(JS_IsException(*pret)) ? 1 : 0;
        }
        int at = JS_VALUE_GET_TAG(call_argv[0]);
        if (likely(at == JS_TAG_STRING)) {
            *pret = JS_DupValue(ctx, call_argv[0]);
            return 0;
        }
        if (at == JS_TAG_INT) {
            *pret = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(call_argv[0]));
            return unlikely(JS_IsException(*pret)) ? 1 : 0;
        }
        if (at == JS_TAG_BOOL) {
            *pret = JS_AtomToString(ctx,
                                    JS_VALUE_GET_BOOL(call_argv[0]) ? JS_ATOM_true : JS_ATOM_false);
            return unlikely(JS_IsException(*pret)) ? 1 : 0;
        }
        if (at == JS_TAG_UNDEFINED) {
            *pret = JS_AtomToString(ctx, JS_ATOM_undefined);
            return unlikely(JS_IsException(*pret)) ? 1 : 0;
        }
        if (at == JS_TAG_NULL) {
            *pret = JS_AtomToString(ctx, JS_ATOM_null);
            return unlikely(JS_IsException(*pret)) ? 1 : 0;
        }
        return -1;
    }
    if (fn->u.cfunc.c_function.constructor_or_func == js_boolean_constructor) {
        if (argc == 0) {
            *pret = JS_FALSE;
            return 0;
        }
        int at = JS_VALUE_GET_TAG(call_argv[0]);
        switch (at) {
        case JS_TAG_BOOL:
        case JS_TAG_INT:
            *pret = JS_NewBool(ctx, JS_VALUE_GET_INT(call_argv[0]) != 0);
            return 0;
        case JS_TAG_NULL:
        case JS_TAG_UNDEFINED:
            *pret = JS_FALSE;
            return 0;
        case JS_TAG_FLOAT64: {
            double d = JS_VALUE_GET_FLOAT64(call_argv[0]);
            *pret = JS_NewBool(ctx, !(d != d) && d != 0.0);
            return 0;
        }
        case JS_TAG_STRING:
            *pret = JS_NewBool(ctx, JS_VALUE_GET_STRING(call_argv[0])->len != 0);
            return 0;
        case JS_TAG_SHORT_BIG_INT:
            *pret = JS_NewBool(ctx, JS_VALUE_GET_SHORT_BIG_INT(call_argv[0]) != 0);
            return 0;
        case JS_TAG_OBJECT:
            *pret = JS_NewBool(ctx, !JS_VALUE_GET_OBJ(call_argv[0])->is_HTMLDDA);
            return 0;
        default:
            return -1;
        }
    }
    if (fn->u.cfunc.c_function.constructor_or_func == js_number_constructor) {
        if (argc == 0) {
            *pret = js_int32(0);
            return 0;
        }
        int at = JS_VALUE_GET_TAG(call_argv[0]);
        if (at == JS_TAG_INT || at == JS_TAG_FLOAT64) {
            *pret = call_argv[0];
            return 0;
        }
        if (at == JS_TAG_SHORT_BIG_INT) {
            *pret = js_int32(JS_VALUE_GET_SHORT_BIG_INT(call_argv[0]));
            return 0;
        }
        if (at == JS_TAG_BOOL) {
            *pret = js_int32(JS_VALUE_GET_BOOL(call_argv[0]));
            return 0;
        }
        if (at == JS_TAG_BIG_INT) {
            JSBigInt *bp = (JSBigInt *)JS_VALUE_GET_PTR(call_argv[0]);
            if (bp->len == 2) {
                int64_t iv = (int64_t)((uint64_t)bp->tab[0] | ((uint64_t)bp->tab[1] << 32));
                *pret = js_number((double)iv);
                return 0;
            }
        }
        if (at == JS_TAG_STRING) {
            JSString *ns = JS_VALUE_GET_STRING(call_argv[0]);
            if (!ns->is_wide_char) {
                const uint8_t *sp8 = tjit_str8_ptr(ns);
                double fd;
                if (sp8 && qjs_fast_atod_str8(sp8, ns->len, false, &fd)) {
                    *pret = js_number(fd);
                    return 0;
                }
            }
        }
        return -1;
    }
    return -1;
}

/* Shared fast-path dispatcher used by HOF callbacks (tjit_direct_call_js) & Function.prototype.call/bind */
static __maybe_unused __attribute__((noinline)) int
tjit_try_fast_cfunc_shared(JSContext *ctx, TJitState *st, JSObject *fn, JSValueConst tval, int argc,
                           JSValue *call_argv, int mode, JSValue *pret)
{
    if (unlikely(fn->u.cfunc.realm != ctx))
        return -1;
    JSCFunctionEnum cp = fn->u.cfunc.cproto;
    const int allow_method = (mode != 0);
    const int allow_free = (mode <= 0);
    int rc = -1;

    if (cp == JS_CFUNC_f_f || cp == JS_CFUNC_f_f_f) {
        return tjit_fast_cf_math_num(ctx, fn, tval, argc, call_argv, pret);
    }
    if (cp == JS_CFUNC_constructor_or_func) {
        if (!allow_free)
            return -1;
        rc = tjit_try_fast_cfunc_ctor_func(ctx, st, fn, argc, call_argv, pret);
        if (unlikely(rc > 0) && st) {
            tjit_ensure_sf_for_cfunc(st);
            tjit_capture_backtrace_if_needed(ctx);
        }
        return rc;
    }
    if (cp == JS_CFUNC_generic_magic) {
        JSCFunctionMagic *gm = fn->u.cfunc.c_function.generic_magic;
        if (gm == js_math_min_max)
            return tjit_fast_cf_math_num(ctx, fn, tval, argc, call_argv, pret);
        if (gm == js_object_keys || gm == js_object_getPrototypeOf) {
            rc = tjit_fast_cf_object_ops(ctx, st, fn, tval, argc, call_argv, allow_method, pret);
        } else if (gm == js_global_decodeURI || gm == js_global_encodeURI ||
                   gm == js_number_toString) {
            rc = tjit_fast_cf_num_uri_json(ctx, st, fn, tval, argc, call_argv, allow_method, pret);
        } else if (!allow_method) {
            return -1;
        } else if (gm == js_string_toLowerCase || gm == js_string_trim) {
            rc = tjit_fast_cf_string_case_trim(ctx, st, fn, tval, pret);
        } else if (gm == js_string_indexOf || gm == js_string_includes) {
            rc = tjit_fast_cf_string_search(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gm == js_string_replace) {
            rc = tjit_fast_cf_string_replace(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gm == js_string_pad) {
            rc = tjit_fast_cf_string_concat_pad(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gm == js_string_match) {
            rc = tjit_fast_cf_regexp_ops(ctx, st, fn, tval, argc, call_argv, 1, pret);
        } else if (gm == js_array_join || gm == js_array_slice) {
            rc = tjit_fast_cf_array_ops(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gm == js_map_get || gm == js_map_has || gm == js_map_delete ||
                   gm == js_map_set || gm == js_create_map_iterator) {
            rc = tjit_fast_cf_map_set_ops(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gm == TJIT_CFUNC_ARRAY_EVERY || gm == TJIT_CFUNC_ARRAY_REDUCE ||
                   gm == TJIT_CFUNC_ARRAY_FIND) {
            int is_red = (gm == TJIT_CFUNC_ARRAY_REDUCE);
            int hrc = tjit_fast_array_hof_ex(ctx, st, fn, tval, argc, call_argv, is_red,
                                             !is_red && tjit_caller_is_void_hof(st), pret);
            if (unlikely(hrc > 0) && st) {
                tjit_ensure_sf_for_cfunc(st);
                tjit_capture_backtrace_if_needed(ctx);
            }
            return (hrc == 0) ? 0 : (hrc > 0 ? 1 : -1);
        }
        if (unlikely(rc > 0) && st) {
            tjit_ensure_sf_for_cfunc(st);
            tjit_capture_backtrace_if_needed(ctx);
        }
        return rc;
    }
    if (cp == JS_CFUNC_generic) {
        JSCFunction *gf = fn->u.cfunc.c_function.generic;
        if (gf == js_math_imul || gf == js_math_clz32 || gf == js_math_random)
            return tjit_fast_cf_math_num(ctx, fn, tval, argc, call_argv, pret);
        if (allow_method && gf == js_function_hasInstance) {
            if (JS_VALUE_GET_TAG(tval) == JS_TAG_OBJECT) {
                JSObject *fo = JS_VALUE_GET_OBJ(tval);
                if (!fo->is_exotic && fo->class_id != JS_CLASS_BOUND_FUNCTION) {
                    JSProperty *pr_p = NULL;
                    JSShapeProperty *sp_p = find_own_property(&pr_p, fo, JS_ATOM_prototype);
                    if (sp_p && !(sp_p->flags & JS_PROP_TMASK) &&
                        JS_VALUE_GET_TAG(pr_p->u.value) == JS_TAG_OBJECT) {
                        if (argc < 1 || JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_OBJECT) {
                            *pret = JS_FALSE;
                            return 0;
                        }
                        JSObject *target = JS_VALUE_GET_OBJ(pr_p->u.value);
                        JSObject *vobj = JS_VALUE_GET_OBJ(call_argv[0]);
                        if (likely(vobj->class_id != JS_CLASS_PROXY)) {
                            JSObject *w = vobj->shape->proto;
                            int hit = 0, proxy_seen = 0;
                            for (int d = 0; w && d < 32; d++) {
                                if (w == target) {
                                    hit = 1;
                                    break;
                                }
                                if (unlikely(w->class_id == JS_CLASS_PROXY)) {
                                    proxy_seen = 1;
                                    break;
                                }
                                w = w->shape->proto;
                            }
                            if (likely(!proxy_seen && (hit || !w))) {
                                *pret = JS_NewBool(ctx, hit);
                                return 0;
                            }
                        }
                    }
                }
            }
            return -1;
        }
        if (gf == js_array_isArray || gf == js_number_isNaN || gf == js_number_isFinite ||
            gf == js_number_isInteger || gf == js_number_isSafeInteger || gf == js_global_isNaN ||
            gf == js_global_isFinite)
            return tjit_fast_cf_predicates(ctx, fn, argc, call_argv, pret);
        if (gf == js_object_is || gf == js_object_assign || gf == js_object_create ||
            gf == js_object_fromEntries || gf == js_object_hasOwn ||
            gf == js_object_hasOwnProperty || gf == js_object_toString) {
            rc = tjit_fast_cf_object_ops(ctx, st, fn, tval, argc, call_argv, allow_method, pret);
        } else if (gf == js_parseInt || gf == js_parseFloat || gf == js_Date_now ||
                   gf == TJIT_CFUNC_JSON_PARSE || gf == TJIT_CFUNC_JSON_STRINGIFY) {
            rc = tjit_fast_cf_num_uri_json(ctx, st, fn, tval, argc, call_argv, allow_method, pret);
        } else if (gf == js_string_fromCharCode || gf == js_string_fromCodePoint ||
                   gf == js_string_charCodeAt || gf == js_string_charAt ||
                   gf == js_string_codePointAt || gf == js_string_at) {
            rc = tjit_fast_cf_string_char(ctx, st, fn, tval, argc, call_argv, allow_method, pret);
        } else if (!allow_method) {
            return -1;
        } else if (gf == js_string_slice || gf == js_string_substring || gf == js_string_substr) {
            rc = tjit_fast_cf_string_sub(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gf == js_string_toString) {
            rc = tjit_fast_cf_string_case_trim(ctx, st, fn, tval, pret);
        } else if (gf == js_string_concat || gf == js_string_repeat ||
                   gf == TJIT_CFUNC_LOCALE_COMPARE) {
            rc = tjit_fast_cf_string_concat_pad(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gf == js_string_split || gf == TJIT_CFUNC_REGEXP_SPLIT) {
            rc = tjit_fast_cf_string_split(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gf == TJIT_CFUNC_REGEXP_REPLACE) {
            rc = tjit_fast_cf_string_replace(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gf == js_regexp_exec || gf == js_regexp_test || gf == TJIT_CFUNC_REGEXP_MATCH ||
                   gf == js_regexp_Symbol_search) {
            rc = tjit_fast_cf_regexp_ops(ctx, st, fn, tval, argc, call_argv, 1, pret);
        } else if (gf == js_array_indexOf || gf == js_array_includes || gf == js_array_reverse ||
                   gf == js_array_at || gf == js_array_from) {
            rc = tjit_fast_cf_array_ops(ctx, st, fn, tval, argc, call_argv, pret);
        } else if (gf == TJIT_CFUNC_ARRAY_SORT || gf == js_array_sort) {
            tjit_ensure_sf_for_cfunc(st);
            int srt_rc = tjit_fast_array_sort(ctx, fn, tval, argc, call_argv, pret);
            return (srt_rc == 0) ? 0 : (srt_rc > 0 ? 1 : -1);
        } else if (gf == js_promise_then || gf == js_promise_catch) {
            rc = tjit_fast_promise_then_catch(ctx, fn, tval, argc, call_argv, pret);
        }
        if (unlikely(rc > 0) && st) {
            tjit_ensure_sf_for_cfunc(st);
            tjit_capture_backtrace_if_needed(ctx);
        }
        return rc;
    }
    return -1;
}

static __maybe_unused int tjit_invoke_cfunc_unwrapped(JSContext *ctx, TJitState *st, JSValue fn_val,
                                                      JSObject *fn, JSValueConst tval, int argc,
                                                      JSValue *argv, JSValue *pret)
{
    int frc = tjit_try_fast_cfunc_shared(ctx, st, fn, tval, argc, argv, -1, pret);
    if (frc >= 0)
        return frc;
    return tjit_call_generic_cfunc_frame(ctx, st, fn_val, fn, tval, argc, argv, pret);
}

static __maybe_unused __attribute__((hot)) int
tjit_asm_bound_call(TJitState *st, JSValue *call_argv, int argc, int is_method)
{
    JSContext *ctx = st->ctx;
    JSObject *bobj = JS_VALUE_GET_OBJ(call_argv[-1]);
    JSBoundFunction *bf = bobj->u.bound_function;
    if (unlikely(!bf || JS_VALUE_GET_TAG(bf->func_obj) != JS_TAG_OBJECT))
        return -1;
    JSObject *fo = JS_VALUE_GET_OBJ(bf->func_obj);
    JSValue res = JS_UNDEFINED;
    int rc = -1;

    if (likely(bf->argc == 0)) {
        if (fo->class_id == JS_CLASS_C_FUNCTION && fo->u.cfunc.realm == ctx) {
            if (fo->u.cfunc.cproto == JS_CFUNC_generic &&
                fo->u.cfunc.c_function.generic == js_function_call && argc >= 1 &&
                JS_VALUE_GET_TAG(bf->this_val) == JS_TAG_OBJECT) {
                /* call-bind / callBound("Proto.method") zero-frame peeling! */
                JSObject *tgt = JS_VALUE_GET_OBJ(bf->this_val);
                if (tgt->class_id == JS_CLASS_C_FUNCTION && tgt->u.cfunc.realm == ctx) {
                    rc = tjit_invoke_cfunc_unwrapped(ctx, st, bf->this_val, tgt, call_argv[0],
                                                     argc - 1, call_argv + 1, &res);
                } else if (tgt->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                           tgt->u.func.function_bytecode->realm == ctx) {
                    tjit_ensure_sf_for_cfunc(st);
                    rc = tjit_direct_call_js(ctx, bf->this_val, call_argv[0], argc - 1,
                                             call_argv + 1, &res);
                }
            } else {
                rc = tjit_invoke_cfunc_unwrapped(ctx, st, bf->func_obj, fo, bf->this_val, argc,
                                                 call_argv, &res);
            }
        } else if (fo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                   fo->u.func.function_bytecode->realm == ctx) {
            tjit_ensure_sf_for_cfunc(st);
            rc = tjit_direct_call_js(ctx, bf->func_obj, bf->this_val, argc, call_argv, &res);
        }
    } else if (bf->argc > 0 && bf->argc + argc <= 8) {
        JSValue merged[8];
        int tot = bf->argc + argc;
        for (int i = 0; i < bf->argc; i++)
            merged[i] = bf->argv[i];
        for (int i = 0; i < argc; i++)
            merged[bf->argc + i] = call_argv[i];
        if (fo->class_id == JS_CLASS_C_FUNCTION && fo->u.cfunc.realm == ctx) {
            rc = tjit_invoke_cfunc_unwrapped(ctx, st, bf->func_obj, fo, bf->this_val, tot, merged,
                                             &res);
        } else if (fo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                   fo->u.func.function_bytecode->realm == ctx) {
            tjit_ensure_sf_for_cfunc(st);
            rc = tjit_direct_call_js(ctx, bf->func_obj, bf->this_val, tot, merged, &res);
        }
    }

    if (rc < 0)
        return -1;
    if (unlikely(rc > 0))
        return 1;

    for (int i = 0; i < argc; i++)
        tjit_dec_or_free_val(ctx, call_argv[i]);
    if (likely(JS_REF_COUNT(bobj) > 1))
        JS_REF_COUNT(bobj)--;
    else
        JS_FreeValue(ctx, call_argv[-1]);
    if (is_method) {
        tjit_dec_or_free_val(ctx, call_argv[-2]);
        tjit_copy_jsval_gpr(&call_argv[-2], &res);
    } else {
        tjit_copy_jsval_gpr(&call_argv[-1], &res);
    }
    return 0;
}

#ifdef QJS_PROPERTY_IC
static __maybe_unused int tc_lbbv_resolve_shape_get(JSShape *sh, uint32_t atom, uint32_t *out_slot,
                                                    JSObject **out_holder)
{
    if (!sh || !(sh->is_hashed & 1) || __JS_AtomIsTaggedInt((JSAtom)atom))
        return TJIT_LBBV_NONE;
    JSShapeProperty *prs = get_shape_prop(sh);
    for (int i = 0; i < sh->prop_count; i++) {
        if (prs[i].atom == (JSAtom)atom) {
            if ((prs[i].flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
                return TJIT_LBBV_NONE;
            if (out_slot)
                *out_slot = (uint32_t)i;
            if (out_holder)
                *out_holder = NULL;
            return TJIT_LBBV_OWN;
        }
    }
    JSObject *cur = sh->proto;
    for (int hop = 0; hop < 6 && cur; hop++) {
        if (cur->is_exotic || !cur->shape || !(cur->shape->is_hashed & 1))
            return TJIT_LBBV_NONE;
        JSShapeProperty *pprs = get_shape_prop(cur->shape);
        for (int i = 0; i < cur->shape->prop_count; i++) {
            if (pprs[i].atom == (JSAtom)atom) {
                if ((pprs[i].flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !cur->is_prototype)
                    return TJIT_LBBV_NONE;
                if (out_slot)
                    *out_slot = (uint32_t)i;
                if (out_holder)
                    *out_holder = cur;
                return TJIT_LBBV_PROTO;
            }
        }
        cur = cur->shape->proto;
    }
    if (cur != NULL)
        return TJIT_LBBV_NONE;
    return TJIT_LBBV_UNSET;
}

static __maybe_unused int tc_lbbv_resolve_shape_put(JSShape *sh, uint32_t atom, uint32_t *out_slot)
{
    if (!sh || !(sh->is_hashed & 1) || __JS_AtomIsTaggedInt((JSAtom)atom))
        return TJIT_LBBV_NONE;
    JSShapeProperty *prs = get_shape_prop(sh);
    for (int i = 0; i < sh->prop_count; i++) {
        if (prs[i].atom == (JSAtom)atom) {
            if ((prs[i].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) !=
                JS_PROP_WRITABLE)
                return TJIT_LBBV_NONE;
            if (out_slot)
                *out_slot = (uint32_t)i;
            return TJIT_LBBV_REPLACE;
        }
    }
    return TJIT_LBBV_NONE;
}

static __maybe_unused int tc_lbbv_str_can_fold(JSContext *ctx, uint32_t atom)
{
    if (atom == JS_ATOM_length)
        return 1;
    if (!ctx || __JS_AtomIsTaggedInt((JSAtom)atom) ||
        !JS_IsObject(ctx->class_proto[JS_CLASS_STRING]))
        return 0;
    JSObject *sp = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_STRING]);
    for (int hop = 0; hop < 4 && sp; hop++) {
        if ((sp->is_exotic && sp->class_id != JS_CLASS_STRING) || !sp->shape || !sp->is_prototype)
            return 0;
        if (sp->class_id == JS_CLASS_STRING &&
            JS_VALUE_GET_TAG(sp->u.object_data) == JS_TAG_STRING &&
            JS_VALUE_GET_STRING(sp->u.object_data)->len != 0)
            return 0;
        JSProperty *pr = NULL;
        if (find_own_property(&pr, sp, (JSAtom)atom))
            return 0;
        sp = sp->shape->proto;
    }
    return sp == NULL;
}

/* Quick Tier-1 -> Tier-2 check: does `b` have at least one 2..3-morphic multi-access basic block for LBBV-Lite? */

/* A64_GUARD_TIER2_BRIDGE */
#ifdef __x86_64__
#include "jit/tjit_x86_lbbv_probe.inc"
#endif /* __x86_64__ */
#endif /* QJS_PROPERTY_IC */

#ifdef __x86_64__
#include "jit/tjit_x86_cfunc_stubs.inc"
#else
static inline int tjit_tier2_env_disabled(void)
{
    static uint8_t cached = 0;
    uint8_t v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(v == 0)) {
        const char *e = getenv("QJS_DISABLE_TIER2");
        v = (e && e[0] == '1') ? 2u : 1u;
        __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
    }
    return v == 2u;
}

static __maybe_unused TJitCode *tjit_upgrade_to_tier2(JSContext *ctx, JSFunctionBytecode *b,
                                                      JSVarRef **var_refs)
{
    TJitCode *old_jc = b ? b->tjit_code : NULL;
    if (!old_jc || old_jc->tier >= 2 || old_jc->disabled)
        return old_jc;
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (!jrt || !jrt->enabled) {
        old_jc->tier2_countdown = 1;
        return old_jc;
    }
    old_jc->tier2_countdown = 0;
    tjit_sync_code_call_entries(jrt, old_jc);
    if (tjit_tier2_env_disabled() || jrt->total_bytes >= (jrt->max_bytes * 3u) / 4u) {
        old_jc->tier = 2;
        return old_jc;
    }
    if (old_jc->t2_retries == 0 && old_jc->call_ic_cnt > 0 && jrt->call_ic_pool &&
        (uint32_t)b->byte_code_len <= 2560u) {
        const TJitCallICSite *pool = (const TJitCallICSite *)jrt->call_ic_pool;
        uint32_t warm_cic = 0;
        for (uint32_t ci = 0; ci < old_jc->call_ic_cnt; ci++) {
            const TJitCallICSite *cs = &pool[old_jc->call_ic_base + ci];
            if (cs->count > 0u || cs->megamorphic)
                warm_cic++;
        }
        if (warm_cic == 0u) {
            old_jc->t2_retries = 1u;
            old_jc->tier2_countdown = (old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 8u : 20u;
            tjit_sync_code_call_entries(jrt, old_jc);
            return old_jc;
        }
    }
#ifdef QJS_PROPERTY_IC
    if (old_jc->t2_retries == 0 && old_jc->uninit_pic_cnt > 0 &&
        js_property_ic_is_ptr(b->property_ic)) {
        const JSPropertyIC *pic = b->property_ic;
        uint32_t warm_cnt = 0;
        for (uint32_t mi = 0; mi < pic->site_count; mi++) {
            const JSPropertyICSite *s = &pic->sites[mi];
            if (s->count > 0 || s->megamorphic)
                warm_cnt++;
        }
        if (warm_cnt == 0) {
            old_jc->t2_retries = 1u;
            old_jc->tier2_countdown = (old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 8u : 20u;
            tjit_sync_code_call_entries(jrt, old_jc);
            return old_jc;
        }
    }
#endif
    old_jc->tier = 2;
    TJitCode *new_jc = tjit_compile_function_tiered(b->realm, b, var_refs, 2, old_jc);
    if (!new_jc)
        return old_jc;
    if (old_jc->coro_inst_shape && !new_jc->coro_inst_shape) {
        new_jc->coro_inst_shape = old_jc->coro_inst_shape;
        new_jc->coro_fn_shape = old_jc->coro_fn_shape;
        new_jc->coro_inst_proto = old_jc->coro_inst_proto;
        old_jc->coro_inst_shape = NULL;
        old_jc->coro_fn_shape = NULL;
        old_jc->coro_inst_proto = NULL;
    }
    if (old_jc->prev_code || old_jc->next_code || jrt->code_list == old_jc) {
        if (old_jc->prev_code)
            old_jc->prev_code->next_code = old_jc->next_code;
        else
            jrt->code_list = old_jc->next_code;
        if (old_jc->next_code)
            old_jc->next_code->prev_code = old_jc->prev_code;
        old_jc->prev_code = old_jc->next_code = NULL;
    }
    old_jc->next_retired = jrt->retired_code_list;
    jrt->retired_code_list = old_jc;
    tjit_bind_code(b, new_jc);
    return new_jc;
}

static __maybe_unused void tjit_spec_deopt_continue(TJitState *st, uint32_t resume_pc)
{
    tjit_materialize_thin_self_chain(st);
    JSContext *ctx = st->ctx;
    if (st->stack_buf && st->sp > st->stack_buf) {
        for (JSValue *svp = st->stack_buf; svp < st->sp; svp++) {
            if (unlikely(JS_VALUE_GET_TAG(*svp) == TJIT_TAG_BORROWED_SELF))
                *svp = JS_DupValue(ctx, st->func_obj);
        }
    }
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSFunctionBytecode *b = st->b;
    TJitCode *cur_jc = b->tjit_code;
    TJitCode *ns_jc = (cur_jc && (cur_jc->flags & TJIT_FLAG_NO_SPEC) && cur_jc->osr_entry_off > 0 &&
                       cur_jc->resume_tab)
                          ? cur_jc
                          : NULL;
    if (!ns_jc) {
        size_t saved_max = jrt->max_bytes;
        if (jrt->total_bytes + (size_t)TJIT_CHUNK_SIZE * 2u > jrt->max_bytes)
            jrt->max_bytes = jrt->total_bytes + (size_t)TJIT_CHUNK_SIZE * 2u;
        ns_jc = tjit_compile_function_tiered(b->realm, b, st->var_refs, 3, cur_jc);
        jrt->max_bytes = saved_max;
        if (!ns_jc) {
            if (cur_jc) {
                cur_jc->disabled = 1;
                tjit_unbind_code_frame_kind(b, cur_jc);
                tjit_sync_code_call_entries(jrt, cur_jc);
            }
            if (jrt->top_bailout_st == (void *)st) {
                st->pc = b->byte_code_buf + resume_pc;
                st->exit_kind = TJIT_EXIT_BAILOUT;
                return;
            }
            JS_ThrowOutOfMemory(ctx);
            st->exit_kind = TJIT_EXIT_EXCEPTION;
            return;
        }
        if (cur_jc && cur_jc != ns_jc) {
            if (cur_jc->prev_code || cur_jc->next_code || jrt->code_list == cur_jc) {
                if (cur_jc->prev_code)
                    cur_jc->prev_code->next_code = cur_jc->next_code;
                else
                    jrt->code_list = cur_jc->next_code;
                if (cur_jc->next_code)
                    cur_jc->next_code->prev_code = cur_jc->prev_code;
                cur_jc->prev_code = cur_jc->next_code = NULL;
            }
            cur_jc->next_retired = jrt->retired_code_list;
            jrt->retired_code_list = cur_jc;
        }
        tjit_bind_code(b, ns_jc);
    }
    const TJitResumeEntry *rtab = (const TJitResumeEntry *)ns_jc->resume_tab;
    uint32_t lo = 0, hi = ns_jc->resume_cnt;
    uint8_t *target_pc = NULL;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        if (rtab[mid].pc_off == resume_pc) {
            target_pc = ns_jc->entry + rtab[mid].code_off;
            break;
        }
        if (rtab[mid].pc_off < resume_pc)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (unlikely(!target_pc || !ns_jc->osr_entry_off)) {
        JS_ThrowInternalError(ctx, "tjit spec deopt pc %u missing", resume_pc);
        st->exit_kind = TJIT_EXIT_EXCEPTION;
        return;
    }
    st->pc = target_pc;
    tjit_invoke_entry(ns_jc->entry + ns_jc->osr_entry_off, st);
}

static __maybe_unused TJitCode *tjit_asm_tier2_upgrade(JSObject *fn_obj)
{
    JSFunctionBytecode *cb = fn_obj->u.func.function_bytecode;
    return tjit_upgrade_to_tier2(cb->realm, cb, fn_obj->u.func.var_refs);
}

static __maybe_unused int tjit_slow_interrupt_tier1_osr(TJitState *st)
{
    int rc = tjit_slow_interrupt(st);
    if (unlikely(rc != 0))
        return rc;
    JSFunctionBytecode *b = st->b;
    TJitCode *jc = b ? b->tjit_code : NULL;
    if (jc && jc->tier == 1 && jc->tier2_countdown > 0 && b->func_kind == JS_FUNC_NORMAL &&
        st->sp == st->stack_buf && st->pc >= b->byte_code_buf &&
        st->pc < b->byte_code_buf + b->byte_code_len) {
        uint32_t resume_pc = (uint32_t)(st->pc - b->byte_code_buf);
        /* Force immediate upgrade on hot in-loop backedge poll once ICs have warmed */
        jc->t2_retries = 1u;
        TJitCode *t2 = tjit_upgrade_to_tier2(st->ctx, b, st->var_refs);
        if (t2 && t2 != jc && t2->tier == 2 && t2->osr_entry_off > 0 && t2->resume_tab) {
            const TJitResumeEntry *rtab = (const TJitResumeEntry *)t2->resume_tab;
            uint32_t lo = 0, hi = t2->resume_cnt;
            uint8_t *target_pc = NULL;
            while (lo < hi) {
                uint32_t mid = (lo + hi) >> 1;
                if (rtab[mid].pc_off == resume_pc) {
                    target_pc = t2->entry + rtab[mid].code_off;
                    break;
                }
                if (rtab[mid].pc_off < resume_pc)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if (target_pc) {
                st->pc = target_pc;
                tjit_invoke_entry(t2->entry + t2->osr_entry_off, st);
                return 2;
            }
        }
    }
    return 0;
}
#endif /* __x86_64__ */
