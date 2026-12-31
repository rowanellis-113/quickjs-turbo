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
        JSValue res = tjit_fast_json_parse(ctx, call_argv[0], &jp_ok);
        if (!jp_ok)
            return -1;
        if (unlikely(JS_IsException(res)))
            return 1;
        *pret = res;
        return 0;
    }
    if (gf == TJIT_CFUNC_JSON_STRINGIFY && argc >= 1 &&
        (argc < 2 || JS_IsUndefined(call_argv[1])) && (argc < 3 || JS_IsUndefined(call_argv[2]))) {
        int js_ok = 0;
        JSValue res =
            tjit_fast_json_stringify(ctx, call_argv[0], JS_UNDEFINED, JS_UNDEFINED, &js_ok);
        if (!js_ok)
            return -1;
        if (unlikely(JS_IsException(res)))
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

static __maybe_unused int tjit_child_bc_mutates_vref_mask(const JSFunctionBytecode *ccb,
                                                          uint64_t vref_mask, int depth)
{
    if (!ccb || !vref_mask)
        return 0;
    if (depth > 4 || !ccb->byte_code_buf || ccb->byte_code_len <= 0)
        return 1;
    const uint8_t *bc = ccb->byte_code_buf;
    uint32_t bc_len = (uint32_t)ccb->byte_code_len;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            return 1;
        if (op == OP_eval || op == OP_apply_eval ||
            (op >= OP_with_get_var && op <= OP_with_get_ref_undef))
            return 1;
        if (op >= OP_put_var_ref0 && op <= OP_put_var_ref3) {
            uint32_t vi = (uint32_t)(op - OP_put_var_ref0);
            if ((vref_mask >> vi) & 1ULL)
                return 1;
        } else if (op >= OP_set_var_ref0 && op <= OP_set_var_ref3) {
            uint32_t vi = (uint32_t)(op - OP_set_var_ref0);
            if ((vref_mask >> vi) & 1ULL)
                return 1;
        } else if (op == OP_put_var_ref || op == OP_set_var_ref || op == OP_put_var_ref_check ||
                   op == OP_put_var_ref_check_init) {
            uint32_t vi = get_u16(bc + p + 1);
            if (vi >= 64u || ((vref_mask >> vi) & 1ULL))
                return 1;
        } else if (op == OP_make_var_ref_ref) {
            uint32_t vi = get_u16(bc + p + 5);
            if (vi >= 64u || ((vref_mask >> vi) & 1ULL))
                return 1;
        }
        p += (uint32_t)sz;
    }
    if (ccb->cpool) {
        for (int ci = 0; ci < ccb->cpool_count; ci++) {
            JSValue cv = ccb->cpool[ci];
            if (JS_VALUE_GET_TAG(cv) != JS_TAG_FUNCTION_BYTECODE)
                continue;
            const JSFunctionBytecode *gccb = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(cv);
            if (!gccb || gccb->closure_var_count <= 0 || !gccb->closure_var)
                continue;
            uint64_t gmask = 0;
            for (int gk = 0; gk < gccb->closure_var_count; gk++) {
                if (gccb->closure_var[gk].closure_type == JS_CLOSURE_REF) {
                    uint32_t pvi = gccb->closure_var[gk].var_idx;
                    if (pvi >= 64u || ((vref_mask >> pvi) & 1ULL)) {
                        if (gk >= 64)
                            return 1;
                        gmask |= (1ULL << gk);
                    }
                }
            }
            if (gmask && tjit_child_bc_mutates_vref_mask(gccb, gmask, depth + 1))
                return 1;
        }
    }
    return 0;
}

static __maybe_unused int tjit_callee_child_mutates_captured_arg(const JSFunctionBytecode *b)
{
    if (!b || b->var_ref_count <= 0 || b->arg_count <= 0 || !b->cpool)
        return 0;
    for (int ci = 0; ci < b->cpool_count; ci++) {
        JSValue cv = b->cpool[ci];
        if (JS_VALUE_GET_TAG(cv) != JS_TAG_FUNCTION_BYTECODE)
            continue;
        const JSFunctionBytecode *ccb = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(cv);
        if (!ccb || ccb->closure_var_count <= 0 || !ccb->closure_var)
            continue;
        uint64_t amask = 0;
        for (int k = 0; k < ccb->closure_var_count; k++) {
            if (ccb->closure_var[k].closure_type == JS_CLOSURE_ARG) {
                if (k >= 64)
                    return 1;
                amask |= (1ULL << k);
            }
        }
        if (amask && tjit_child_bc_mutates_vref_mask(ccb, amask, 1))
            return 1;
    }
    return 0;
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
static __maybe_unused int tc_has_lbbv_candidate_quick(JSFunctionBytecode *b)
{
    if (!b || !js_property_ic_is_ptr(b->property_ic) || b->byte_code_len > 360)
        return 0;
    const JSPropertyIC *pic = b->property_ic;
    const uint8_t *bc = b->byte_code_buf;
    uint32_t bc_len = (uint32_t)b->byte_code_len;
    for (uint32_t p = 0; p + 6u <= bc_len;) {
        int op = bc[p], sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        int rb = 0;
        uint32_t ridx = 0, rsz = 0;
        int sid = -1;
        uint32_t g0 = 0;
        if (op == OP_push_this && p + 6u <= bc_len &&
            (bc[p + 1] == OP_get_field || bc[p + 1] == OP_get_field2)) {
            sid = 12;
            g0 = p + 1u;
        } else if (tc_decode_get_slot(bc, p, &rb, &ridx, &rsz) && p + rsz + 5u <= bc_len &&
                   (bc[p + rsz] == OP_get_field || bc[p + rsz] == OP_get_field2)) {
            int is_a = (rb == X_R15);
            if (is_a ? (ridx < 4u) : (ridx < 8u)) {
                sid = (int)(is_a ? (8u + ridx) : ridx);
                g0 = p + rsz;
            }
        }
        if (sid >= 0) {
            const JSPropertyICSite *s = ((g0 >> 2) < pic->map_count) ? pic->map[g0 >> 2] : NULL;
            if (tjit_ic_is_site_ptr(s) && !s->megamorphic && s->count >= 2u && s->count <= 3u &&
                s->primary.shape && (s->primary.shape->is_hashed & 1)) {
                /* Look ahead within 84 bytes for a 2nd property access on same `sid` before calls/branches */
                uint32_t lim = (g0 + 84u < bc_len) ? (g0 + 84u) : bc_len;
                for (uint32_t q = g0 + 5u; q < lim;) {
                    int qop = bc[q], qsz = tc_opcode_size(qop);
                    if (qsz <= 0 || q + (uint32_t)qsz > lim)
                        break;
                    if (tc_branch_target(bc, q, qop) >= 0 || qop == OP_return ||
                        qop == OP_return_undef || qop == OP_call || qop == OP_call_method ||
                        (qop >= OP_call0 && qop <= OP_call3) || qop == OP_call_constructor ||
                        qop == OP_put_field || qop == OP_put_array_el || qop == OP_object ||
                        qop == OP_fclosure || qop == OP_fclosure8 || qop == OP_define_field)
                        break;
                    if (qop == OP_get_field || qop == OP_get_field2) {
                        const JSPropertyICSite *os =
                            ((q >> 2) < pic->map_count) ? pic->map[q >> 2] : NULL;
                        if (!tjit_ic_is_site_ptr(os) || os->megamorphic || os->count == 0)
                            break;
                    }
                    int qrb = 0;
                    uint32_t qidx = 0, qrsz = 0;
                    if (sid == 12 && qop == OP_push_this && q + 6u <= lim &&
                        (bc[q + 1] == OP_get_field || bc[q + 1] == OP_get_field2))
                        return 1;
                    if (sid < 12 && tc_decode_get_slot(bc, q, &qrb, &qidx, &qrsz) &&
                        ((qrb == X_R15) ? (int)(8u + qidx) : (int)qidx) == sid &&
                        q + qrsz + 5u <= lim &&
                        (bc[q + qrsz] == OP_get_field || bc[q + qrsz] == OP_get_field2))
                        return 1;
                    q += (uint32_t)qsz;
                }
            }
        }
        p += (uint32_t)sz;
    }
    return 0;
}
#endif /* __x86_64__ */
#endif /* QJS_PROPERTY_IC */

#ifdef __x86_64__
static __maybe_unused TJitCode *tjit_upgrade_to_tier2(JSContext *ctx, JSFunctionBytecode *b,
                                                      JSVarRef **var_refs)
{
    TJitCode *old_jc = b->tjit_code;
    if (!old_jc || old_jc->tier >= 2 || old_jc->disabled)
        return old_jc;
    old_jc->tier2_countdown = 0;
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    tjit_sync_code_call_entries(jrt, old_jc);
    if (!jrt || !jrt->enabled || jrt->total_bytes >= (jrt->max_bytes * 3u) / 4u) {
        old_jc->tier = 2;
        return old_jc;
    }
    /* G6-2: Trigger Tier-2 recompile when EITHER a CallIC discovered an inlineable callee
     * OR stale uninitialized Tier-1 PropertyIC sites have now matured into monomorphic/polymorphic ICs! */
    int any_gain = 0;
    int has_unwarmed_call_ic = 0, has_proto_wp_cand = 0;
    uint32_t still_uninit_pic = 0;
    const int is_dfg_deferred = ((old_jc->flags & TJIT_FLAG_DFG_DEFERRED) != 0);
    const int allow_deferred_ic = (!is_dfg_deferred || (old_jc->flags & TJIT_FLAG_HAS_LOOP) ||
                                   old_jc->call_ic_cnt >= 4u || b->byte_code_len <= 400u);
    const uint32_t proto_caller_cap =
        ((old_jc->flags & TJIT_FLAG_HAS_LOOP) || old_jc->call_ic_cnt >= 4u) ? 2560u : 320u;
    if (allow_deferred_ic && old_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
        const TJitCallICSite *pool = (const TJitCallICSite *)jrt->call_ic_pool;
        const uint8_t *bc = b->byte_code_buf;
        for (uint32_t ci = 0; ci < old_jc->call_ic_cnt; ci++) {
            const TJitCallICSite *cs = &pool[old_jc->call_ic_base + ci];
            if (!cs->megamorphic && cs->count == 0u) {
                int proto_warm = 0;
#ifdef QJS_PROPERTY_IC
                int cop0 = bc[cs->pc_off];
                if ((cop0 == OP_call_method || cop0 == OP_tail_call_method) &&
                    (uint32_t)b->byte_code_len <= proto_caller_cap &&
                    js_property_ic_is_ptr(b->property_ic)) {
                    const JSPropertyIC *mpic = b->property_ic;
                    uint32_t last_gf2 = UINT32_MAX;
                    for (uint32_t qp = 0; qp < cs->pc_off;) {
                        int qop = bc[qp], qsz = tc_opcode_size(qop);
                        if (qsz <= 0)
                            break;
                        if (qop == OP_get_field2)
                            last_gf2 = qp;
                        else if ((qop >= OP_call0 && qop <= OP_call3) || qop == OP_call ||
                                 qop == OP_call_method || qop == OP_call_constructor ||
                                 tc_branch_target(bc, qp, qop) >= 0)
                            last_gf2 = UINT32_MAX;
                        qp += (uint32_t)qsz;
                    }
                    if (last_gf2 < cs->pc_off && (last_gf2 >> 2) < mpic->map_count) {
                        const JSPropertyICSite *ms = mpic->map[last_gf2 >> 2];
                        if (tjit_ic_is_site_ptr(ms) && (ms->count > 0u || ms->megamorphic)) {
                            proto_warm = 1;
                            if (!any_gain && !ms->megamorphic && ms->count >= 1u &&
                                ms->count <= 4u && (ms->count == 1u || ms->secondary != NULL)) {
                                uint32_t m_argc = get_u16(bc + cs->pc_off + 1);
                                uint32_t m_max = (ms->count == 1u) ? 140u : 84u;
                                int m_all_ok = 1;
                                for (uint32_t mw = 0; mw < ms->count && m_all_ok; mw++) {
                                    const JSPropertyICWay *wy =
                                        (mw == 0) ? &ms->primary : &ms->secondary[mw - 1u];
                                    JSValue mv = ((wy->kind == JS_IC_PROTO ||
                                                   wy->kind == JS_IC_PROTO_WEAK) &&
                                                  wy->holder)
                                                     ? wy->holder->prop[wy->slot].u.value
                                                     : JS_UNDEFINED;
                                    uint8_t dth = 0;
                                    JSFunctionBytecode *mcb =
                                        (JS_VALUE_GET_TAG(mv) == JS_TAG_OBJECT &&
                                         JS_VALUE_GET_OBJ(mv)->class_id ==
                                             JS_CLASS_BYTECODE_FUNCTION)
                                            ? JS_VALUE_GET_OBJ(mv)->u.func.function_bytecode
                                            : NULL;
                                    if (!mcb ||
                                        (!tc_is_general_inlineable_callee_ex(
                                             b->realm, b, mcb, 1, m_argc, 0, m_max, &dth) &&
                                         !(ms->count == 1u && cop0 == OP_call_method &&
                                           tc_scan_sro_callee_quick(b->realm, b, mcb, 1, 140u))))
                                        m_all_ok = 0;
                                }
                                if (m_all_ok) {
                                    any_gain = 1;
                                } else if (cop0 == OP_call_method && m_argc <= 6u &&
                                           (uint32_t)b->byte_code_len <= proto_caller_cap &&
                                           (ms->primary.kind == JS_IC_PROTO ||
                                            ms->primary.kind == JS_IC_PROTO_WEAK) &&
                                           ms->primary.epoch != 0) {
                                    if (old_jc->t2_retries >=
                                        ((old_jc->flags & TJIT_FLAG_DFG_DEFERRED) ? 2u : 1u))
                                        any_gain = 1;
                                    else
                                        has_proto_wp_cand = 1;
                                }
                            }
                        }
                    }
                }
#endif
                if (!proto_warm)
                    has_unwarmed_call_ic = 1;
            }
            if (!any_gain && !cs->megamorphic && cs->count >= 1u && cs->count <= 4u &&
                cs->epoch == jrt->bc_free_epoch) {
                int cop = bc[cs->pc_off];
                int is_m = (cop == OP_call_method);
                int is_tail = (cop == OP_tail_call || cop == OP_tail_call_method);
                if (cop == OP_tail_call_method)
                    is_m = 1;
                uint32_t argc = (cop == OP_call || is_m || is_tail) ? get_u16(bc + cs->pc_off + 1)
                                                                    : (uint32_t)(cop - OP_call0);
                uint32_t max_len =
                    (cs->count == 1u)
                        ? (((old_jc->flags & TJIT_FLAG_HAS_LOOP) && b->closure_var_count > 0)
                               ? 180u
                               : 140u)
                        : 84u;
                int all_ok = 1;
                uint32_t best_w = 0, best_hits = 0, tot_hits = 0;
                for (uint32_t w = 0; w < cs->count; w++) {
                    tot_hits += cs->hits[w];
                    if (cs->hits[w] >= best_hits) {
                        best_hits = cs->hits[w];
                        best_w = w;
                    }
                    uint8_t dummy_th = 0;
                    JSFunctionBytecode *wcb = tjit_cic_target_bc(cs->targets[w]);
                    if (!is_m && wcb == b && argc == (uint32_t)b->arg_count && b->arg_count <= 4) {
                        any_gain = 1;
                    }
                    if (!wcb || (!tc_is_general_inlineable_callee_ex(b->realm, b, wcb, is_m, argc,
                                                                     0, max_len, &dummy_th) &&
                                 !(cs->count == 1u && !is_tail &&
                                   tc_scan_sro_callee_quick(b->realm, b, wcb, is_m, max_len)))) {
                        all_ok = 0;
                    }
                }
                if (!all_ok &&
                    (b->byte_code_len <= 96u || ((old_jc->flags & TJIT_FLAG_HAS_LOOP) &&
                                                 (uint32_t)b->byte_code_len <= 16384u)) &&
                    best_hits >= 16u && best_hits * 2u >= tot_hits) {
                    uint8_t dummy_th = 0;
                    uint32_t pmax = (cs->count == 2u) ? 84u : (cs->count == 3u) ? 64u : 48u;
                    JSFunctionBytecode *bcb = tjit_cic_target_bc(cs->targets[best_w]);
                    if (bcb && tc_is_general_inlineable_callee_ex(b->realm, b, bcb, is_m, argc, 0,
                                                                  pmax, &dummy_th))
                        all_ok = 1;
                }
                if (all_ok) {
                    any_gain = 1;
                } else if (!is_tail && argc <= 8u &&
                           ((old_jc->flags & TJIT_FLAG_HAS_LOOP)
                                ? ((uint32_t)b->byte_code_len <= 16384u)
                                : ((uint32_t)b->byte_code_len <= 2048u))) {
                    int has_lc = 0, has_cf_lc = 0;
                    for (uint32_t w = 0; w < cs->count; w++) {
                        if (tjit_cic_target_is_cfunc(cs->targets[w])) {
                            if (tjit_lookup_dcs_cfunc_slot(
                                    jrt, tjit_cic_target_cfunc(cs->targets[w])) != NULL) {
                                has_lc = 1;
                                has_cf_lc = 1;
                                break;
                            }
                            continue;
                        }
                        JSFunctionBytecode *tcb = tjit_cic_target_bc(cs->targets[w]);
                        if (tcb && tcb->realm == b->realm &&
                            tjit_code_lc_lane_idx(tcb, (const TJitCode *)tcb->tjit_code) >= 0) {
                            has_lc = 1;
                            break;
                        }
                    }
                    if (has_lc) {
                        uint32_t need_lc_hits =
                            (old_jc->flags & TJIT_FLAG_HAS_LOOP)
                                ? ((has_cf_lc && old_jc->t2_retries >= 1u) ? 24u : 48u)
                                : (((uint32_t)b->byte_code_len <= 320u) ? 32u : 96u);
                        if (tot_hits >= need_lc_hits)
                            any_gain = 1;
                        else if (tot_hits >= ((old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 4u : 16u))
                            has_proto_wp_cand = 1;
                    }
                }
#ifdef QJS_PROPERTY_IC
                if (!any_gain && cop == OP_call_method && argc <= 6u &&
                    (uint32_t)b->byte_code_len <= proto_caller_cap &&
                    js_property_ic_is_ptr(b->property_ic)) {
                    const JSPropertyIC *mpic = b->property_ic;
                    uint32_t lgf2 = UINT32_MAX;
                    for (uint32_t qp = 0; qp < cs->pc_off;) {
                        int qop = bc[qp], qsz = tc_opcode_size(qop);
                        if (qsz <= 0)
                            break;
                        if (qop == OP_get_field2)
                            lgf2 = qp;
                        else if ((qop >= OP_call0 && qop <= OP_call3) || qop == OP_call ||
                                 qop == OP_call_method || qop == OP_call_constructor ||
                                 tc_branch_target(bc, qp, qop) >= 0)
                            lgf2 = UINT32_MAX;
                        qp += (uint32_t)qsz;
                    }
                    const JSPropertyICSite *ms =
                        (lgf2 >= 1u && lgf2 < cs->pc_off && (lgf2 >> 2) < mpic->map_count)
                            ? mpic->map[lgf2 >> 2]
                            : NULL;
                    if (tjit_ic_is_site_ptr(ms) && !ms->megamorphic && ms->count >= 1u &&
                        ms->count <= 4u &&
                        (((ms->primary.kind == JS_IC_PROTO ||
                           ms->primary.kind == JS_IC_PROTO_WEAK) &&
                          ms->primary.epoch != 0) ||
                         (ms->primary.kind == JS_IC_OWN && ms->primary.shape != NULL &&
                          !cs->non_bc_seen))) {
                        uint32_t need_wp_hits =
                            (old_jc->flags & TJIT_FLAG_HAS_LOOP)
                                ? 64u
                                : ((old_jc->call_ic_cnt >= 8u)
                                       ? 16u
                                       : (((old_jc->flags & TJIT_FLAG_DFG_T2_CAND) &&
                                           (uint32_t)b->byte_code_len <= 512u)
                                              ? 64u
                                              : 256u));
                        if (tot_hits >= need_wp_hits)
                            any_gain = 1;
                        else
                            has_proto_wp_cand = 1;
                    }
                }
#endif
            }
        }
    }
    if (allow_deferred_ic && !any_gain && tjit_has_inlineable_ctor_ic(jrt, old_jc))
        any_gain = 1;
    (void)still_uninit_pic;
#ifdef QJS_PROPERTY_IC
    if (!any_gain &&
        (old_jc->uninit_pic_cnt > 0 || b->byte_code_len <= 256u ||
         ((old_jc->flags & TJIT_FLAG_HAS_LOOP) && (uint32_t)b->byte_code_len <= 16384u)) &&
        js_property_ic_is_ptr(b->property_ic)) {
        const JSPropertyIC *pic = b->property_ic;
        uint32_t still_uninit = 0, cur_warm = 0, cur_poly = 0;
        for (uint32_t mi = 0; mi < pic->site_count; mi++) {
            const JSPropertyICSite *s = &pic->sites[mi];
            if (s->count > 0 || s->megamorphic) {
                cur_warm++;
                if (!s->megamorphic && s->count >= 2 && s->count <= 15)
                    cur_poly++;
            } else {
                still_uninit++;
            }
        }
        uint32_t newly_warm = (old_jc->uninit_pic_cnt > still_uninit)
                                  ? (uint32_t)(old_jc->uninit_pic_cnt - still_uninit)
                                  : 0u;
        uint32_t need_warm =
            ((old_jc->flags & TJIT_FLAG_HAS_LOOP) || b->byte_code_len <= 16u) ? 1u : 2u;
        uint32_t poly_lim = is_dfg_deferred ? ((old_jc->call_ic_cnt >= 4u) ? 2560u : 256u) : 1024u;
        if (newly_warm >= need_warm ||
            (cur_poly > old_jc->poly_pic_init_cnt && (uint32_t)b->byte_code_len <= poly_lim) ||
            ((old_jc->flags & TJIT_FLAG_HAS_LOOP) && old_jc->uninit_pic_cnt > 0 && cur_warm >= 2u))
            any_gain = 1;
    }
#endif
    if (!any_gain && (old_jc->flags & TJIT_FLAG_DFG_T2_CAND) &&
        (b->byte_code_len <= 640u ||
         ((old_jc->flags & TJIT_FLAG_DFG_LOOP_ARITH) && (uint32_t)b->byte_code_len <= 16384u))) {
        /* Defer short initial base countdowns (6/20 calls) so lukewarm AST visitors never waste Tier-2 budget */
        if (!is_dfg_deferred && old_jc->t2_retries < 1u &&
            (old_jc->call_ic_cnt > 0 || old_jc->ctor_ic_cnt > 0 || old_jc->uninit_pic_cnt > 0)) {
            old_jc->flags |= TJIT_FLAG_DFG_DEFERRED;
            old_jc->t2_retries = 1u;
            old_jc->tier2_countdown = (old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 42u : 56u;
            tjit_sync_code_call_entries(jrt, old_jc);
            return old_jc;
        }
        uint32_t mono_own = 0, mono_proto = 0, poly_any = 0, uninit_any = 0;
#ifdef QJS_PROPERTY_IC
        if (js_property_ic_is_ptr(b->property_ic)) {
            const JSPropertyIC *pic = b->property_ic;
            for (uint32_t mi = 0; mi < pic->site_count; mi++) {
                const JSPropertyICSite *s = &pic->sites[mi];
                if (s->megamorphic || s->count >= 2u)
                    poly_any++;
                else if (s->count == 0u)
                    uninit_any++;
                else if (s->primary.kind == JS_IC_OWN && s->primary.shape)
                    mono_own++;
                else if ((s->primary.kind == JS_IC_PROTO || s->primary.kind == JS_IC_PROTO_WEAK) &&
                         s->primary.epoch != 0)
                    mono_proto++;
            }
        }
#endif
        int mono_shape_win =
            ((((mono_own >= 2u || ((mono_own + mono_proto) >= 1u && b->byte_code_len <= 192u) ||
                ((old_jc->flags & TJIT_FLAG_DFG_T2_CAND) && b->byte_code_len <= 320u &&
                 old_jc->call_ic_cnt == 0u && old_jc->ctor_ic_cnt == 0u)) &&
               poly_any == 0u) ||
              (mono_own >= 4u && poly_any == 1u && b->byte_code_len <= 200u)) &&
             uninit_any == 0u) ||
            ((mono_own + mono_proto) >= 1u && poly_any == 0u && uninit_any <= 2u &&
             b->byte_code_len <= 192u) ||
            (mono_own >= 6u && poly_any == 0u && uninit_any <= 1u && old_jc->call_ic_cnt <= 1u &&
             b->byte_code_len <= 576u);
        int lbbv_poly_win = 0;
#ifdef QJS_PROPERTY_IC
        if (!mono_shape_win && b->byte_code_len <= 320u && poly_any > 0u && uninit_any == 0u)
            lbbv_poly_win = tc_has_lbbv_candidate_quick(b);
#endif
        if (old_jc->flags & TJIT_FLAG_HAS_LOOP) {
            uint32_t max_loop_poly = 2u;
            if (((old_jc->flags & TJIT_FLAG_DFG_LOOP_ARITH) && poly_any <= max_loop_poly) ||
                mono_shape_win || lbbv_poly_win)
                any_gain = 1;
        } else if (mono_shape_win || lbbv_poly_win) {
            any_gain = 1;
        }
    }
    if (!any_gain) {
        /* G8-1: Defer Tier-2 lock when compact dual-mode combinators (<256B) have unwarmed CallIC sites! */
        uint8_t wp_max_ret = ((old_jc->flags & TJIT_FLAG_DFG_DEFERRED) ? 2u : 1u);
        if ((has_proto_wp_cand && old_jc->t2_retries < wp_max_ret) ||
            (old_jc->t2_retries < 1u && has_unwarmed_call_ic &&
             (b->byte_code_len <= 256u || b->func_kind != JS_FUNC_NORMAL ||
              ((old_jc->flags & TJIT_FLAG_HAS_LOOP) && (uint32_t)b->byte_code_len <= 16384u)))) {
            old_jc->t2_retries = has_proto_wp_cand ? wp_max_ret : 1u;
            old_jc->tier2_countdown = has_proto_wp_cand
                                          ? ((old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 64u : 420u)
                                          : ((old_jc->flags & TJIT_FLAG_HAS_LOOP) ? 24u : 16u);
            tjit_sync_code_call_entries(jrt, old_jc);
            return old_jc;
        }
        if (old_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
            TJitCallICSite *wpool = (TJitCallICSite *)jrt->call_ic_pool;
            for (uint32_t ci = 0; ci < old_jc->call_ic_cnt; ci++) {
                if (wpool[old_jc->call_ic_base + ci].count == 0u &&
                    !(b->byte_code_len <= 96 && b->var_count == 0))
                    wpool[old_jc->call_ic_base + ci].megamorphic = 2;
            }
        }
        old_jc->tier = 2;
        return old_jc;
    }
    old_jc->tier = 2;
    TJitCode *new_jc = tjit_compile_function_tiered(b->realm, b, var_refs, 2, old_jc);
    if (!new_jc)
        return old_jc;
    /* Detach old_jc from active code_list and keep on retired_code_list so active frames never dangle! */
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
    if (old_jc->coro_inst_shape) {
        new_jc->coro_fn_shape = old_jc->coro_fn_shape;
        new_jc->coro_inst_proto = old_jc->coro_inst_proto;
        new_jc->coro_inst_shape = old_jc->coro_inst_shape;
        new_jc->coro_proto_slot = old_jc->coro_proto_slot;
        old_jc->coro_inst_shape = NULL;
        old_jc->coro_fn_shape = NULL;
        old_jc->coro_inst_proto = NULL;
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
            if (cur_jc->coro_inst_shape && !ns_jc->coro_inst_shape) {
                ns_jc->coro_fn_shape = cur_jc->coro_fn_shape;
                ns_jc->coro_inst_proto = cur_jc->coro_inst_proto;
                ns_jc->coro_inst_shape = cur_jc->coro_inst_shape;
                ns_jc->coro_proto_slot = cur_jc->coro_proto_slot;
                cur_jc->coro_inst_shape = NULL;
                cur_jc->coro_fn_shape = NULL;
                cur_jc->coro_inst_proto = NULL;
            }
            cur_jc->next_retired = jrt->retired_code_list;
            jrt->retired_code_list = cur_jc;
        }
        tjit_bind_code(b, ns_jc);
    }
    const TJitResumeEntry *rtab = (const TJitResumeEntry *)ns_jc->resume_tab;
    uint32_t lo = 0, hi = ns_jc->resume_cnt;
    uint8_t *target_rip = NULL;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        if (rtab[mid].pc_off == resume_pc) {
            target_rip = ns_jc->entry + rtab[mid].code_off;
            break;
        }
        if (rtab[mid].pc_off < resume_pc)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (unlikely(!target_rip || !ns_jc->osr_entry_off)) {
        JS_ThrowInternalError(ctx, "tjit spec deopt pc %u missing", resume_pc);
        st->exit_kind = TJIT_EXIT_EXCEPTION;
        return;
    }
    st->pc = target_rip;
    tjit_invoke_entry(ns_jc->entry + ns_jc->osr_entry_off, st);
}

static __maybe_unused TJitCode *tjit_asm_tier2_upgrade(JSObject *fn_obj)
{
    JSFunctionBytecode *cb = fn_obj->u.func.function_bytecode;
    return tjit_upgrade_to_tier2(cb->realm, cb, fn_obj->u.func.var_refs);
}

/* N2: Shared Zero-Frame Pure-ASM RC==1 Leaf Plain-Object Pool Recycler Stub.
 * Inputs: RAX = JSObject *p, RDI = JSContext *ctx.
 * Preserves: RDI, RSI, RDX, RBX, RBP, R12, R13, R14, R15, XMM0..XMM15 (0 stack pushes!).
 * Returns: EAX = 1 if unlinked, decref'd & recycled into jrt->obj_pool[bkt]; EAX = 0 (0 side effects) on miss. */
/* V2: Shared Zero-Frame Pure-ASM RC==1 Non-Atom JSString (NORMAL & SLICE) Arena Recycler Stub.
 * Inputs: RAX = JSString *sv, RDI = JSContext *ctx.
 * Preserves: RDI, RSI, RDX, RBX, RBP, R12, R13, R14, R15, XMM0..XMM15 (0 stack pushes!).
 * Returns: EAX = 1 if freed directly into JSArena (and parent RC-- for SLICE); EAX = 0 (0 side effects) on miss. */
static __maybe_unused uint8_t *tjit_ensure_recycle_rc1_obj_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->recycle_rc1_obj_stub)
        return jrt->recycle_rc1_obj_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    _Static_assert(offsetof(JSShape, property_ic_refs) == offsetof(JSShape, is_hashed) + 1,
                   "JSShape is_hashed + property_ic_refs packed 32-bit layout");
    _Static_assert(sizeof(JSShapeProperty) == 8, "JSShapeProperty 8B");
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t bail_lbl = tb_new_label(c), ext_prop_lbl = tb_new_label(c),
            chk_pool_lbl = tb_new_label(c);
    int32_t b1_lbl = tb_new_label(c), b2_lbl = tb_new_label(c), b3_lbl = tb_new_label(c);
    int32_t norm_ok_lbl = tb_new_label(c), norm_miss_obj_lbl = tb_new_label(c);
    int32_t have_min_lbl = tb_new_label(c), sh_guard_ok_lbl = tb_new_label(c);
    int32_t prop_lp_lbl = tb_new_label(c), prop_nx_lbl = tb_new_label(c),
            commit_lbl = tb_new_label(c);
    int32_t no_sr2_lbl = tb_new_label(c), sh_rel_dn_lbl = tb_new_label(c);

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t ob_bidx_off = (int32_t)offsetof(JSMallocBlockHeader, u.block_idx) -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    int32_t ob_bsi_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) -
                         (int32_t)offsetof(JSMallocBlockHeader, user_data);
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    JSShapeProperty dp_tm;
    memset(&dp_tm, 0, sizeof(dp_tm));
    dp_tm.flags = JS_PROP_TMASK;
    uint32_t prop_tmask_u32 = 0;
    memcpy(&prop_tmask_u32, &dp_tm, 4);

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    int32_t inl_off =
        (int32_t)((sizeof(JSObject) + sizeof(TJitInlinePropHdr) + 15u) & ~(size_t)15u);
    int32_t inl_cap_off = inl_off - (int32_t)sizeof(TJitInlinePropHdr) +
                          (int32_t)offsetof(TJitInlinePropHdr, property_capacity);

    int32_t try_arr_lbl = tb_new_label(c), arr_ext_p_lbl = tb_new_label(c),
            arr_p_ok_lbl = tb_new_label(c);
    int32_t arr_min_lbl = tb_new_label(c), arr_sh_ok_lbl = tb_new_label(c),
            arr_lp_lbl = tb_new_label(c);
    int32_t arr_nx_lbl = tb_new_label(c), arr_commit_lbl = tb_new_label(c),
            arr_nosr_lbl = tb_new_label(c);
    int32_t arr_shdn_lbl = tb_new_label(c);
    int32_t norm_miss_arr_lbl = tb_new_label(c), arr_norm_ok_lbl = tb_new_label(c);
    int32_t prop_rc1_lbl = tb_new_label(c), arr_rc1_lbl = tb_new_label(c);
    int32_t self_entry_lbl = tb_new_label(c);

    x_arch_entry(c);
    tb_bind(c, self_entry_lbl);
    int32_t non_plain_lbl = tb_new_label(c), try_zero_obj_lbl = tb_new_label(c);
    int32_t non_plain_hdr_lbl = tb_new_label(c), plain_hdr_ok_lbl = tb_new_label(c);
    /* 1. Shared header, weakref & arena block checks (RDI=ctx, RSI=vals, EDX=rem_n preserved!) */
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_movzx16_rm(c, X_RCX, X_RAX, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_RAX, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);

    /* 2. JSRuntime & embedded constant TJitRuntime state guards (R8 = rt, R9 = jrt) */
    if (jrt->owner_rt)
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_R8, X_RDI, offsetof(JSContext, rt));
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, bail_lbl);
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, in_free), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_test8_mi(c, X_R8, (int32_t)bf->rt_gc_phase_off, bf->rt_gc_phase_mask);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, hybrid_free_active), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, hybrid_gc_report), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_cmp8_mi(c, X_R9, offsetof(TJitRuntime, enabled), 0);
    x_jcc(c, X_CC_E, bail_lbl);

    int32_t try_arr_fast_hdr_lbl = tb_new_label(c);
    /* AA2a + AF2: Fused 32-bit plain JS_CLASS_OBJECT & fast JS_CLASS_ARRAY header guards */
    if (bf->obj_hdr32_ok) {
        x_mov32_rm(c, X_R10, X_RAX, (int32_t)bf->obj_hdr32_off);
        x_mov32_rr(c, X_RCX, X_R10);
        x_and32_ri(c, X_RCX, (int32_t)bf->obj_plain_hdr32_mask);
        x_cmp32_ri(c, X_RCX, (int32_t)bf->obj_plain_hdr32_val);
        x_jcc(c, X_CC_E, plain_hdr_ok_lbl);
        tb_bind(c, non_plain_hdr_lbl);
        if (bf->obj_arr_hdr32_ok) {
            x_mov32_rr(c, X_RCX, X_R10);
            x_and32_ri(c, X_RCX, (int32_t)bf->obj_arr_hdr32_mask);
            x_cmp32_ri(c, X_RCX, (int32_t)bf->obj_arr_hdr32_val);
            x_jcc(c, X_CC_E, try_arr_fast_hdr_lbl);
        }
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_proto_off, bf->obj_proto_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
        x_jmp(c, non_plain_lbl);
        tb_bind(c, plain_hdr_ok_lbl);
    } else {
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_proto_off, bf->obj_proto_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RCX, JS_CLASS_OBJECT);
        x_jcc(c, X_CC_NE, non_plain_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags_other_off, bf->obj_tflags_other_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_exotic_off, bf->obj_exotic_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
    }

    /* 3. Classify p->prop into bucket R11d (0..4) & verify obj_pool_n[bkt] < 2048 (0-prop -> prom_obj_pool!) */
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, try_zero_obj_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
    x_jcc(c, X_CC_E, ext_prop_lbl);
    x_lea(c, X_RCX, X_RAX, inl_off);
    x_cmp64_rr(c, X_R10, X_RCX);
    x_jcc(c, X_CC_NE, ext_prop_lbl);
    int32_t b4_lbl = tb_new_label(c);
    x_mov32_rm(c, X_RCX, X_RAX, inl_cap_off);
    x_cmp32_ri(c, X_RCX, 28);
    x_jcc(c, X_CC_AE, b4_lbl);
    x_cmp32_ri(c, X_RCX, 16);
    x_jcc(c, X_CC_AE, b3_lbl);
    x_cmp32_ri(c, X_RCX, 8);
    x_jcc(c, X_CC_AE, b2_lbl);
    x_cmp32_ri(c, X_RCX, 4);
    x_jcc(c, X_CC_AE, b1_lbl);
    x_cmp32_ri(c, X_RCX, 2);
    x_jcc(c, X_CC_B, bail_lbl);
    x_xor32_rr(c, X_R11, X_R11);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b4_lbl);
    x_mov_ri32(c, X_R11, 4);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b3_lbl);
    x_mov_ri32(c, X_R11, 3);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b2_lbl);
    x_mov_ri32(c, X_R11, 2);
    x_jmp(c, chk_pool_lbl);
    tb_bind(c, b1_lbl);
    x_mov_ri32(c, X_R11, 1);
    x_jmp(c, chk_pool_lbl);

    tb_bind(c, ext_prop_lbl);
    x_movzx16_rm(c, X_RCX, X_R10, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_movzx8_rm_idx(c, X_R11, X_R9, X_RCX, 0, (int32_t)offsetof(TJitRuntime, prop_bkt_by_size_idx));
    x_cmp32_ri(c, X_R11, 4);
    x_jcc(c, X_CC_A, bail_lbl);

    tb_bind(c, chk_pool_lbl);
    x_mov32_rr(c, X_RCX, X_R11);
    x_shl64_ri(c, X_RCX, 2);
    x_lea(c, X_R10, X_R9, offsetof(TJitRuntime, obj_pool_n));
    x_add64_rr(c, X_R10, X_RCX);
    x_cmp32_mi(c, X_R10, 0, 2048);
    x_jcc(c, X_CC_AE, bail_lbl);

    /* 4. Shape checks: prop_count <= 28, 1024-way ASM-populated norm_sh_cache, sh_rc >= 2 & TJIT_CAN_FAST_REL_SHAPE */
    x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, prop_count));
    x_cmp32_ri(c, X_R10, 28);
    x_jcc(c, X_CC_A, bail_lbl);
    x_test32_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, norm_ok_lbl);
    x_mov_rr(c, X_R10, X_RCX);
    x_shr64_ri(c, X_R10, 5);
    x_and32_ri(c, X_R10, (int32_t)TJIT_NORM_SH_CACHE_MASK);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
    x_mov_rm_idx(c, X_R8, X_R8, X_R10, 3, 0);
    x_cmp64_rr(c, X_R8, X_RCX);
    x_jcc(c, X_CC_NE, norm_miss_obj_lbl);
    tb_bind(c, norm_ok_lbl);

    x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
    x_cmp32_ri(c, X_R9, 2);
    x_jcc(c, X_CC_L, bail_lbl);
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
    x_mov_ri32(c, X_R8, 1);
    x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
    x_jcc(c, X_CC_E, have_min_lbl);
    x_mov32_rr(c, X_R8, X_R10);
    x_shr32_ri(c, X_R8, 8);
    x_add32_ri(c, X_R8, 1);
    tb_bind(c, have_min_lbl);
    x_cmp32_rr(c, X_R9, X_R8);
    x_jcc(c, X_CC_L, bail_lbl);
    x_jcc(c, X_CC_G, sh_guard_ok_lbl);
    x_or32_ri(c, X_R11, 1024);
    x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_NE, sh_guard_ok_lbl);
    x_mov_rm(c, X_R10, X_RDI, offsetof(JSContext, rt));
    x_test32_mi(c, X_R10, offsetof(JSRuntime, property_ic_gc_mode),
                (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
    x_jcc(c, X_CC_NE, sh_guard_ok_lbl);
    x_mov_rm(c, X_R10, X_RCX, offsetof(JSShape, proto));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, sh_guard_ok_lbl);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, bail_lbl);
    tb_bind(c, sh_guard_ok_lbl);

    /* 5. AA2a: Unrolled 1..4 primitive-property tag-OR fast lane + progressive 2-slot loop (R11d = bkt preserved) */
    int32_t prop_one_lbl = tb_new_label(c), prop_loop_entry_lbl = tb_new_label(c);
    int32_t pf1_lbl = tb_new_label(c), pf2_lbl = tb_new_label(c), pf3_lbl = tb_new_label(c);
    x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, prop_count));
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, commit_lbl);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_cmp32_ri(c, X_R8, 4);
    x_jcc(c, X_CC_A, prop_loop_entry_lbl);
    x_cmp32_ri(c, X_R8, 2);
    x_jcc(c, X_CC_E, pf2_lbl);
    x_jcc(c, X_CC_B, pf1_lbl);
    x_cmp32_ri(c, X_R8, 3);
    x_jcc(c, X_CC_E, pf3_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_or32_rm(c, X_R9, X_R10, 40);
    x_or32_rm(c, X_R9, X_R10, 56);
    x_jcc(c, X_CC_NS, commit_lbl);
    x_jmp(c, prop_loop_entry_lbl);
    tb_bind(c, pf3_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_or32_rm(c, X_R9, X_R10, 40);
    x_jcc(c, X_CC_NS, commit_lbl);
    x_jmp(c, prop_loop_entry_lbl);
    tb_bind(c, pf2_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_jcc(c, X_CC_NS, commit_lbl);
    x_jmp(c, prop_loop_entry_lbl);
    tb_bind(c, pf1_lbl);
    x_cmp32_mi(c, X_R10, 8, 0);
    x_jcc(c, X_CC_GE, commit_lbl);
    tb_bind(c, prop_loop_entry_lbl);
    x_xor32_rr(c, X_RCX, X_RCX);
    tb_bind(c, prop_lp_lbl);
    x_lea(c, X_R9, X_RCX, 2);
    x_cmp32_rr(c, X_R9, X_R8);
    x_jcc(c, X_CC_A, prop_one_lbl);
    x_mov32_rm(c, X_R9, X_R10, 8);
    x_or32_rm(c, X_R9, X_R10, 24);
    x_jcc(c, X_CC_S, prop_one_lbl);
    x_add64_ri(c, X_R10, 32);
    x_add32_ri(c, X_RCX, 2);
    x_cmp32_rr(c, X_RCX, X_R8);
    x_jcc(c, X_CC_B, prop_lp_lbl);
    x_jmp(c, commit_lbl);
    tb_bind(c, prop_one_lbl);
    x_cmp32_mi(c, X_R10, 8, 0);
    x_jcc(c, X_CC_GE, prop_nx_lbl);
    x_mov_rm(c, X_R9, X_R10, 0);
    x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, prop_rc1_lbl);
    x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_R10, 0, 0);
    x_mov_mi32(c, X_R10, 8, JS_TAG_UNDEFINED);
    tb_bind(c, prop_nx_lbl);
    x_add64_ri(c, X_R10, 16);
    x_add32_ri(c, X_RCX, 1);
    x_cmp32_rr(c, X_RCX, X_R8);
    x_jcc(c, X_CC_B, prop_lp_lbl);

    /* 6. Commit: fast non-recursive sh_rc > min_rc path skips 25-insn reload; bit 10 triggers Y1b recheck */
    {
        int32_t commit_slow_lbl = tb_new_label(c), obj_unlink_lbl = tb_new_label(c);
        tb_bind(c, commit_lbl);
        x_test32_ri(c, X_R11, 1024);
        x_jcc(c, X_CC_NE, commit_slow_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_jmp(c, obj_unlink_lbl);

        tb_bind(c, commit_slow_lbl);
        x_and32_ri(c, X_R11, 7);
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
        x_mov32_rr(c, X_R10, X_R11);
        x_shl64_ri(c, X_R10, 2);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
        x_add64_rr(c, X_R8, X_R10);
        x_cmp32_mi(c, X_R8, 0, 2048);
        x_jcc(c, X_CC_AE, bail_lbl);

        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
        x_cmp32_ri(c, X_R9, 2);
        x_jcc(c, X_CC_L, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
        x_xor32_rr(c, X_R8, X_R8);
        x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, no_sr2_lbl);
        x_mov32_rr(c, X_R8, X_R10);
        x_shr32_ri(c, X_R8, 8);
        tb_bind(c, no_sr2_lbl);
        x_sub32_ri(c, X_R9, 1);
        x_cmp32_rr(c, X_R9, X_R8);
        x_jcc(c, X_CC_L, bail_lbl);
        x_jcc(c, X_CC_G, sh_rel_dn_lbl);
        x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
        x_jcc(c, X_CC_NE, sh_rel_dn_lbl);
        x_mov_rm(c, X_R8, X_RDI, offsetof(JSContext, rt));
        x_test32_mi(c, X_R8, offsetof(JSRuntime, property_ic_gc_mode),
                    (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
        x_jcc(c, X_CC_NE, sh_rel_dn_lbl);
        x_mov_rm(c, X_R8, X_RCX, offsetof(JSShape, proto));
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, sh_rel_dn_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_or8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        tb_bind(c, sh_rel_dn_lbl);
        x_mov32_mr(c, X_RCX, TJIT_RC_OFF, X_R9);
        tb_bind(c, obj_unlink_lbl);
    }

    x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
    x_mov_rm(c, X_R8, X_RAX, offsetof(struct list_head, prev));
    x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R8);
    x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_R10);

    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
    x_mov8_mi(c, X_RAX, (int32_t)bf->obj_ext_off, bf->obj_ext_mask);
    x_and8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);

    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_mov32_rr(c, X_R10, X_R11);
    x_shl64_ri(c, X_R10, 2);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
    x_add64_rr(c, X_R8, X_R10);
    x_mov32_rm(c, X_RCX, X_R8, 0);
    x_lea(c, X_R10, X_RCX, 1);
    x_mov32_mr(c, X_R8, 0, X_R10);
    x_shl64_ri(c, X_R11, 14);
    x_shl64_ri(c, X_RCX, 3);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool));
    x_add64_rr(c, X_R8, X_R11);
    x_add64_rr(c, X_R8, X_RCX);
    x_mov_mr(c, X_R8, 0, X_RAX);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    /* Out-of-line pure-ASM norm_sh_cache miss verifier & populator for JS_CLASS_OBJECT (R9=jrt, RCX=fsh, R10=nslot, R11=bkt) */
    tb_bind(c, norm_miss_obj_lbl);
    {
        int32_t nm_lp = tb_new_label(c), nm_fail = tb_new_label(c);
        x_push(c, X_R11);
        x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, nm_fail);
        x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, prop_hash_mask));
        x_add32_ri(c, X_R8, 1);
        x_shl64_ri(c, X_R8, 2);
        x_add64_rr(c, X_R8, X_RCX);
        x_mov32_rm(c, X_R11, X_RCX, offsetof(JSShape, prop_count));
        tb_bind(c, nm_lp);
        x_test32_mi(c, X_R8, (int32_t)offsetof(JSShape, hash_table), (int32_t)prop_tmask_u32);
        x_jcc(c, X_CC_NE, nm_fail);
        x_add64_ri(c, X_R8, (int32_t)sizeof(JSShapeProperty));
        x_sub32_ri(c, X_R11, 1);
        x_jcc(c, X_CC_NE, nm_lp);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
        x_shl64_ri(c, X_R10, 3);
        x_add64_rr(c, X_R8, X_R10);
        x_mov_mr(c, X_R8, 0, X_RCX);
        x_pop(c, X_R11);
        x_jmp(c, norm_ok_lbl);
        tb_bind(c, nm_fail);
        x_pop(c, X_R11);
        x_jmp(c, bail_lbl);
    }

    /* 7. Fast JS_CLASS_ARRAY -> jrt->arr_pool (prop_count==1) & jrt->re_res_pool (prop_count==3) ASM recycling */
    tb_bind(c, try_arr_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_fast_arr_off, bf->obj_fast_arr_mask);
    x_jcc(c, X_CC_E, bail_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_ext_off, bf->obj_ext_mask);
    x_jcc(c, X_CC_E, bail_lbl);
    tb_bind(c, try_arr_fast_hdr_lbl);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, bail_lbl);
    x_cmp32_mi(c, X_R10, 8, 0);
    x_jcc(c, X_CC_L, bail_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
    x_jcc(c, X_CC_E, arr_ext_p_lbl);
    x_lea(c, X_RCX, X_RAX, inl_off);
    x_cmp64_rr(c, X_R10, X_RCX);
    x_jcc(c, X_CC_NE, arr_ext_p_lbl);
    x_mov32_rm(c, X_R8, X_RAX, inl_cap_off);
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, bail_lbl);
    x_jmp(c, arr_p_ok_lbl);

    tb_bind(c, arr_ext_p_lbl);
    x_movzx16_rm(c, X_RCX, X_R10, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_movzx8_rm_idx(c, X_R8, X_R9, X_RCX, 0,
                    (int32_t)offsetof(TJitRuntime, prop_slots_by_size_idx));
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, bail_lbl);

    int32_t arr_empty_vals_lbl = tb_new_label(c);
    /* R8d = prop_cap_slots; now resolve R11d = val_cap_slots */
    tb_bind(c, arr_p_ok_lbl);
    x_cmp32_mi(c, X_RAX, offsetof(JSObject, u.array.count), 31);
    x_jcc(c, X_CC_A, bail_lbl);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, u.array.u.values));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, arr_empty_vals_lbl);
    x_movzx16_rm(c, X_RCX, X_R10, ob_bidx_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_FREE_NIL);
    x_jcc(c, X_CC_E, bail_lbl);
    x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
    x_cmp32_ri(c, X_RCX, JS_ARENA_BLOCK_SIZE_COUNT);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_movzx8_rm_idx(c, X_R11, X_R9, X_RCX, 0,
                    (int32_t)offsetof(TJitRuntime, val_slots_by_size_idx));

    x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, prop_count));
    x_cmp32_ri(c, X_R10, 1);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp32_mi(c, X_R9, offsetof(TJitRuntime, arr_pool_n), (int32_t)TJIT_ARR_POOL_MAX);
    x_jcc(c, X_CC_AE, bail_lbl);
    x_lea(c, X_R10, X_R11, -8);
    x_cmp32_ri(c, X_R10, 23);
    x_jcc(c, X_CC_A, bail_lbl);
    x_mov_rr(c, X_R10, X_RCX);
    x_shr64_ri(c, X_R10, 5);
    x_and32_ri(c, X_R10, (int32_t)TJIT_NORM_SH_CACHE_MASK);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
    x_mov_rm_idx(c, X_R8, X_R8, X_R10, 3, 0);
    x_cmp64_rr(c, X_R8, X_RCX);
    x_jcc(c, X_CC_NE, norm_miss_arr_lbl);
    tb_bind(c, arr_norm_ok_lbl);

    x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
    x_cmp32_ri(c, X_R9, 2);
    x_jcc(c, X_CC_L, bail_lbl);
    x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
    x_mov_ri32(c, X_R8, 1);
    x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
    x_jcc(c, X_CC_E, arr_min_lbl);
    x_mov32_rr(c, X_R8, X_R10);
    x_shr32_ri(c, X_R8, 8);
    x_add32_ri(c, X_R8, 1);
    tb_bind(c, arr_min_lbl);
    x_cmp32_rr(c, X_R9, X_R8);
    x_jcc(c, X_CC_L, bail_lbl);
    x_jcc(c, X_CC_G, arr_sh_ok_lbl);
    x_or32_ri(c, X_R11, 1024);
    x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_NE, arr_sh_ok_lbl);
    x_mov_rm(c, X_R10, X_RDI, offsetof(JSContext, rt));
    x_test32_mi(c, X_R10, offsetof(JSRuntime, property_ic_gc_mode),
                (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
    x_jcc(c, X_CC_NE, arr_sh_ok_lbl);
    x_mov_rm(c, X_R10, X_RCX, offsetof(JSShape, proto));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, arr_sh_ok_lbl);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, bail_lbl);
    tb_bind(c, arr_sh_ok_lbl);

    {
        int32_t af1_lbl = tb_new_label(c), af2_lbl = tb_new_label(c), af3_lbl = tb_new_label(c);
        int32_t arr_loop_entry = tb_new_label(c), arr_one_lbl = tb_new_label(c);
        x_mov32_rm(c, X_R8, X_RAX, offsetof(JSObject, u.array.count));
        x_test32_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, arr_commit_lbl);
        x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, u.array.u.values));
        x_cmp32_ri(c, X_R8, 4);
        x_jcc(c, X_CC_A, arr_loop_entry);
        x_cmp32_ri(c, X_R8, 2);
        x_jcc(c, X_CC_E, af2_lbl);
        x_jcc(c, X_CC_B, af1_lbl);
        x_cmp32_ri(c, X_R8, 3);
        x_jcc(c, X_CC_E, af3_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_or32_rm(c, X_R9, X_R10, 40);
        x_or32_rm(c, X_R9, X_R10, 56);
        x_jcc(c, X_CC_NS, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);
        tb_bind(c, af3_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_or32_rm(c, X_R9, X_R10, 40);
        x_jcc(c, X_CC_NS, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);
        tb_bind(c, af2_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_jcc(c, X_CC_NS, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);
        tb_bind(c, af1_lbl);
        x_cmp32_mi(c, X_R10, 8, 0);
        x_jcc(c, X_CC_GE, arr_commit_lbl);
        x_xor32_rr(c, X_RCX, X_RCX);
        x_jmp(c, arr_one_lbl);

        tb_bind(c, arr_loop_entry);
        x_xor32_rr(c, X_RCX, X_RCX);
        tb_bind(c, arr_lp_lbl);
        x_lea(c, X_R9, X_RCX, 2);
        x_cmp32_rr(c, X_R9, X_R8);
        x_jcc(c, X_CC_A, arr_one_lbl);
        x_mov32_rm(c, X_R9, X_R10, 8);
        x_or32_rm(c, X_R9, X_R10, 24);
        x_jcc(c, X_CC_S, arr_one_lbl);
        x_add64_ri(c, X_R10, 32);
        x_add32_ri(c, X_RCX, 2);
        x_cmp32_rr(c, X_RCX, X_R8);
        x_jcc(c, X_CC_B, arr_lp_lbl);
        x_jmp(c, arr_commit_lbl);

        tb_bind(c, arr_one_lbl);
        x_cmp32_mi(c, X_R10, 8, 0);
        x_jcc(c, X_CC_GE, arr_nx_lbl);
        x_mov_rm(c, X_R9, X_R10, 0);
        x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, arr_rc1_lbl);
        x_sub32_mi(c, X_R9, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_R10, 0, 0);
        x_mov_mi32(c, X_R10, 8, JS_TAG_UNDEFINED);
        tb_bind(c, arr_nx_lbl);
        x_add64_ri(c, X_R10, 16);
        x_add32_ri(c, X_RCX, 1);
        x_cmp32_rr(c, X_RCX, X_R8);
        x_jcc(c, X_CC_B, arr_lp_lbl);
    }

    {
        int32_t arr_commit_slow = tb_new_label(c), arr_unlink_lbl = tb_new_label(c);
        tb_bind(c, arr_commit_lbl);
        x_test32_ri(c, X_R11, 1024);
        x_jcc(c, X_CC_NE, arr_commit_slow);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_jmp(c, arr_unlink_lbl);

        tb_bind(c, arr_commit_slow);
        x_and32_ri(c, X_R11, 255);
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_cmp32_mi(c, X_R9, offsetof(TJitRuntime, arr_pool_n), (int32_t)TJIT_ARR_POOL_MAX);
        x_jcc(c, X_CC_AE, bail_lbl);

        x_mov32_rm(c, X_R9, X_RCX, TJIT_RC_OFF);
        x_cmp32_ri(c, X_R9, 2);
        x_jcc(c, X_CC_L, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, offsetof(JSShape, is_hashed));
        x_xor32_rr(c, X_R8, X_R8);
        x_test32_ri(c, X_R10, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, arr_nosr_lbl);
        x_mov32_rr(c, X_R8, X_R10);
        x_shr32_ri(c, X_R8, 8);
        tb_bind(c, arr_nosr_lbl);
        x_sub32_ri(c, X_R9, 1);
        x_cmp32_rr(c, X_R9, X_R8);
        x_jcc(c, X_CC_L, bail_lbl);
        x_jcc(c, X_CC_G, arr_shdn_lbl);
        x_test32_ri(c, X_R10, JS_IC_PROTO_WEAK);
        x_jcc(c, X_CC_NE, arr_shdn_lbl);
        x_mov_rm(c, X_R8, X_RDI, offsetof(JSContext, rt));
        x_test32_mi(c, X_R8, offsetof(JSRuntime, property_ic_gc_mode),
                    (int32_t)(JS_IC_GC_SCAN | JS_IC_RETAIN_ORPHANS));
        x_jcc(c, X_CC_NE, arr_shdn_lbl);
        x_mov_rm(c, X_R8, X_RCX, offsetof(JSShape, proto));
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, arr_shdn_lbl);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_or8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        tb_bind(c, arr_shdn_lbl);
        x_mov32_mr(c, X_RCX, TJIT_RC_OFF, X_R9);
        tb_bind(c, arr_unlink_lbl);
    }

    x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
    x_mov_rm(c, X_R8, X_RAX, offsetof(struct list_head, prev));
    x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R8);
    x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_R10);

    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
    x_mov32_rr(c, X_RCX, X_R11);
    x_and32_ri(c, X_RCX, 255);
    x_mov32_mr(c, X_RAX, offsetof(JSObject, u.array.u1.size), X_RCX);
    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_mov32_rm(c, X_RCX, X_R9, offsetof(TJitRuntime, arr_pool_n));
    x_lea(c, X_R10, X_RCX, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_n), X_R10);
    x_shl64_ri(c, X_RCX, 3);
    x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, arr_pool));
    x_add64_rr(c, X_R8, X_RCX);
    x_mov_mr(c, X_R8, 0, X_RAX);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    /* AA2a: Empty JS_NewArray (values == NULL, count == 0, prop_count == 1) -> recycle (p, p->prop) into obj_pool[bkt] */
    tb_bind(c, arr_empty_vals_lbl);
    {
        int32_t ae_min_lbl = tb_new_label(c);
        x_cmp32_mi(c, X_RAX, offsetof(JSObject, u.array.count), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
        x_movzx8_rm(c, X_RCX, X_R10, ob_bsi_off);
        x_movzx8_rm_idx(c, X_R11, X_R9, X_RCX, 0,
                        (int32_t)offsetof(TJitRuntime, prop_bkt_by_size_idx));
        x_cmp32_ri(c, X_R11, 4);
        x_jcc(c, X_CC_A, bail_lbl);
        x_mov32_rr(c, X_RCX, X_R11);
        x_shl64_ri(c, X_RCX, 2);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
        x_add64_rr(c, X_R8, X_RCX);
        x_cmp32_mi(c, X_R8, 0, 2048);
        x_jcc(c, X_CC_AE, bail_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 1);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov_rr(c, X_R10, X_RCX);
        x_shr64_ri(c, X_R10, 5);
        x_and32_ri(c, X_R10, (int32_t)TJIT_NORM_SH_CACHE_MASK);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
        x_mov_rm_idx(c, X_R8, X_R8, X_R10, 3, 0);
        x_cmp64_rr(c, X_R8, X_RCX);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, TJIT_RC_OFF);
        x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, is_hashed));
        x_mov_ri32(c, X_R9, 1);
        x_test32_ri(c, X_R8, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, ae_min_lbl);
        x_mov32_rr(c, X_R9, X_R8);
        x_shr32_ri(c, X_R9, 8);
        x_add32_ri(c, X_R9, 1);
        tb_bind(c, ae_min_lbl);
        x_cmp32_rr(c, X_R10, X_R9);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
        x_mov_rm(c, X_R8, X_RAX, offsetof(struct list_head, prev));
        x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R8);
        x_mov_mr(c, X_R8, offsetof(struct list_head, next), X_R10);
        x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
        x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
        x_mov16_mi(c, X_RAX, offsetof(JSObject, class_id), JS_CLASS_OBJECT);
        x_mov8_mi(c, X_RAX, (int32_t)bf->obj_ext_off, bf->obj_ext_mask);
        if (bf->obj_tflags32_off != bf->obj_ext_off)
            x_mov8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, 0);
        x_mov_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
        x_mov32_rr(c, X_R10, X_R11);
        x_shl64_ri(c, X_R10, 2);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool_n));
        x_add64_rr(c, X_R8, X_R10);
        x_mov32_rm(c, X_RCX, X_R8, 0);
        x_lea(c, X_R10, X_RCX, 1);
        x_mov32_mr(c, X_R8, 0, X_R10);
        x_shl64_ri(c, X_R11, 14);
        x_shl64_ri(c, X_RCX, 3);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, obj_pool));
        x_add64_rr(c, X_R8, X_R11);
        x_add64_rr(c, X_R8, X_RCX);
        x_mov_mr(c, X_R8, 0, X_RAX);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
    }

    tb_bind(c, norm_miss_arr_lbl);
    {
        int32_t nma_lp = tb_new_label(c), nma_fail = tb_new_label(c);
        x_push(c, X_R11);
        x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, nma_fail);
        x_mov32_rm(c, X_R8, X_RCX, offsetof(JSShape, prop_hash_mask));
        x_add32_ri(c, X_R8, 1);
        x_shl64_ri(c, X_R8, 2);
        x_add64_rr(c, X_R8, X_RCX);
        x_mov32_rm(c, X_R11, X_RCX, offsetof(JSShape, prop_count));
        tb_bind(c, nma_lp);
        x_test32_mi(c, X_R8, (int32_t)offsetof(JSShape, hash_table), (int32_t)prop_tmask_u32);
        x_jcc(c, X_CC_NE, nma_fail);
        x_add64_ri(c, X_R8, (int32_t)sizeof(JSShapeProperty));
        x_sub32_ri(c, X_R11, 1);
        x_jcc(c, X_CC_NE, nma_lp);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, norm_sh_cache));
        x_shl64_ri(c, X_R10, 3);
        x_add64_rr(c, X_R8, X_R10);
        x_mov_mr(c, X_R8, 0, X_RCX);
        x_pop(c, X_R11);
        x_jmp(c, arr_norm_ok_lbl);
        tb_bind(c, nma_fail);
        x_pop(c, X_R11);
        x_jmp(c, bail_lbl);
    }

    /* Bounded 2-level RC==1 JSObject/Array self-recursion */
    for (int which = 0; which < 2; which++) {
        int32_t entry_lbl = (which == 0) ? prop_rc1_lbl : arr_rc1_lbl;
        int32_t nx_lbl = (which == 0) ? prop_nx_lbl : arr_nx_lbl;
        int32_t obj_pop_bail = tb_new_label(c);
        tb_bind(c, entry_lbl);
        x_cmp32_mi(c, X_R10, 8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp32_mi(c, X_R9, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_push(c, X_RAX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt);
        x_cmp32_mi(c, X_RAX, offsetof(TJitRuntime, rec_obj_depth), 2);
        x_jcc(c, X_CC_AE, obj_pop_bail);
        x_add32_mi(c, X_RAX, offsetof(TJitRuntime, rec_obj_depth), 1);
        x_push(c, X_RCX);
        x_push(c, X_R8);
        x_push(c, X_R10);
        x_push(c, X_R11);
        x_mov_rr(c, X_RAX, X_R9);
        x_call_lbl(c, self_entry_lbl);
        x_mov32_rr(c, X_R9, X_RAX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt);
        x_sub32_mi(c, X_RAX, offsetof(TJitRuntime, rec_obj_depth), 1);
        x_pop(c, X_R11);
        x_or32_ri(c, X_R11, 1024);
        x_pop(c, X_R10);
        x_pop(c, X_R8);
        x_pop(c, X_RCX);
        x_pop(c, X_RAX);
        x_test32_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, bail_lbl);
        x_mov_mi32(c, X_R10, 0, 0);
        x_mov_mi32(c, X_R10, 8, JS_TAG_UNDEFINED);
        x_jmp(c, nx_lbl);
        tb_bind(c, obj_pop_bail);
        x_pop(c, X_RAX);
        x_jmp(c, bail_lbl);
    }

    int32_t try_done_iter_lbl = tb_new_label(c);
    tb_bind(c, non_plain_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags_other_off, bf->obj_tflags_other_mask);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_E, try_arr_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY_ITERATOR);
    x_jcc(c, X_CC_E, try_done_iter_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_MAP_ITERATOR);
    x_jcc(c, X_CC_E, try_done_iter_lbl);
    x_cmp32_ri(c, X_RCX, JS_CLASS_SET_ITERATOR);
    x_jcc(c, X_CC_NE, bail_lbl);
    tb_bind(c, try_done_iter_lbl);
    x_test8_mi(c, X_RAX, (int32_t)bf->obj_exotic_off, bf->obj_exotic_mask);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(JSObject, prop), 0);
    x_jcc(c, X_CC_NE, bail_lbl);
    x_jmp(c, try_zero_obj_lbl);

    /* 0-prop JS_CLASS_OBJECT (RC==1, prop==NULL, prop_count==0) -> prom_obj_pool */
    {
        int32_t dt_min_lbl = tb_new_label(c);
        tb_bind(c, try_zero_obj_lbl);
        x_test8_mi(c, X_RAX, (int32_t)bf->obj_tflags32_off, bf->obj_tflags32_mask);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp64_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp32_mi(c, X_R9, offsetof(TJitRuntime, prom_obj_pool_n), 1024);
        x_jcc(c, X_CC_AE, bail_lbl);
        x_mov_rm(c, X_RCX, X_RAX, offsetof(JSObject, shape));
        x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_size), 0);
        x_jcc(c, X_CC_NE, bail_lbl);
        x_mov32_rm(c, X_R10, X_RCX, TJIT_RC_OFF);
        x_mov32_rm(c, X_R11, X_RCX, offsetof(JSShape, is_hashed));
        x_mov_ri32(c, X_R8, 1);
        x_test32_ri(c, X_R11, JS_IC_SHAPE_REFS_VALID);
        x_jcc(c, X_CC_E, dt_min_lbl);
        x_mov32_rr(c, X_R8, X_R11);
        x_shr32_ri(c, X_R8, 8);
        x_add32_ri(c, X_R8, 1);
        tb_bind(c, dt_min_lbl);
        x_cmp32_rr(c, X_R10, X_R8);
        x_jcc(c, X_CC_LE, bail_lbl);
        x_mov_rm(c, X_R10, X_RAX, offsetof(struct list_head, next));
        x_mov_rm(c, X_R11, X_RAX, offsetof(struct list_head, prev));
        x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_R11);
        x_mov_mr(c, X_R11, offsetof(struct list_head, next), X_R10);
        x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_RAX, offsetof(JSObject, shape), 0);
        x_mov_mi32(c, X_RAX, (int32_t)offsetof(JSObject, u.object_data), 0);
        x_mov_mi32(c, X_RAX, (int32_t)offsetof(JSObject, u.object_data) + 8, JS_TAG_UNDEFINED);
        x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
        x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 0);
        x_mov32_rm(c, X_RCX, X_R9, offsetof(TJitRuntime, prom_obj_pool_n));
        x_lea(c, X_R10, X_RCX, 1);
        x_mov32_mr(c, X_R9, offsetof(TJitRuntime, prom_obj_pool_n), X_R10);
        x_shl64_ri(c, X_RCX, 3);
        x_lea(c, X_R8, X_R9, offsetof(TJitRuntime, prom_obj_pool));
        x_add64_rr(c, X_R8, X_RCX);
        x_mov_mr(c, X_R8, 0, X_RAX);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
    }

    tb_bind(c, bail_lbl);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->recycle_rc1_obj_stub = tjit_arena_publish_stub(jrt, &buf, "recycle_rc1_obj_stub");
    tb_free(&buf);
    return jrt->recycle_rc1_obj_stub;
#else
    return NULL;
#endif
}

/* N3: Shared Zero-Frame C-ABI Batch Slot Free Stub `free_vals_stub(JSContext *ctx, JSValue *vals, uint32_t n)`.
 * Recycles RC==1 leaf JS_CLASS_OBJECTs in pure ASM (and decrefs surviving RC > 1 values inline),
 * tail-jumping to C `tjit_asm_free_vals(ctx, cur_vals, rem_n)` only when a non-leaf / array / closure / RC==1 string is hit. */
static __maybe_unused uint8_t *tjit_ensure_free_vals_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->free_vals_stub)
        return jrt->free_vals_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    uint8_t *rec_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (!rec_st || !tjit_ptr_in_arena_res(jrt, rec_st))
        return NULL;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t lp_lbl = tb_new_label(c), nx_lbl = tb_new_label(c), rc1_lbl = tb_new_label(c);
    int32_t ret_lbl = tb_new_label(c), tail_c_lbl = tb_new_label(c);

    x_arch_entry(c);
    /* SysV C ABI: RDI = ctx, RSI = vals, EDX = n (Entry RSP = 16k - 8) */
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, ret_lbl);

    tb_bind(c, lp_lbl);
    x_mov32_rm(c, X_RCX, X_RSI, 8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, nx_lbl);
    x_mov_rm(c, X_RAX, X_RSI, 0);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, rc1_lbl);
        x_jcc(c, X_CC_G, do_sub);
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, do_sub);
        x_test8_mi(c, X_RAX, (int32_t)bf_d->obj_tflags1_off, bf_d->obj_tflags1_mask);
        x_jcc(c, X_CC_NE, tail_c_lbl);
        tb_bind(c, do_sub);
    }
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);

    tb_bind(c, nx_lbl);
    x_add64_ri(c, X_RSI, 16);
    x_sub32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_NE, lp_lbl);

    tb_bind(c, ret_lbl);
    x_ret(c);

    tb_bind(c, rc1_lbl);
    x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, tail_c_lbl);
    x_call_stub(c, jrt, rec_st);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, nx_lbl);

    tb_bind(c, tail_c_lbl);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_tailcall_c_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->free_vals_stub = tjit_arena_publish_stub(jrt, &buf, "free_vals_stub");
    tb_free(&buf);
    return jrt->free_vals_stub;
#else
    return NULL;
#endif
}

/* G4-1 + N2: Shared Free-Value Slow Stub (inline ASM leaf JS_CLASS_OBJECT & BigInt pool push!).
 * Inputs: RAX = ptr, EDX = tag, RBX = st, R12 = ctx, R13 = sp. Clobbers volatile regs. */
static __maybe_unused uint8_t *tjit_ensure_free_val_stub(TJitRuntime *jrt)
{
    if (jrt->free_val_stub)
        return jrt->free_val_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t c_with_rsi_lbl = tb_new_label(c), non_rc1_c_lbl = tb_new_label(c);
    x_arch_entry(c);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_G, non_rc1_c_lbl);
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    uint8_t *rec_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (rec_st && tjit_ptr_in_arena_res(jrt, rec_st)) {
        int32_t not_obj_lbl = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, not_obj_lbl);
        x_mov_rr(c, X_RSI, X_RAX);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, c_with_rsi_lbl);
        x_ret(c);
        tb_bind(c, not_obj_lbl);
    }
#endif
#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE)
    int32_t fr_c_lbl = tb_new_label(c);
    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSBigInt, len));
    x_lea(c, X_R8, X_RCX, -1);
    x_cmp32_ri(c, X_R8, 18);
    x_jcc(c, X_CC_AE, fr_c_lbl);
    x_mov_rm(c, X_R9, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_R10, X_R9, offsetof(JSRuntime, fast_pools));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, fr_c_lbl);
    x_cmp8_mi(c, X_R9, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, fr_c_lbl);
    x_cmp8_mi(c, X_R9, offsetof(JSRuntime, in_free), 0);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_cmp64_mi32(c, X_R9, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, fr_c_lbl);
    x_lea(c, X_R11, X_R10, (int32_t)offsetof(QJSFastValuePools, bigint_count));
    x_add64_rr(c, X_R11, X_RCX);
    x_movzx8_rm(c, X_R8, X_R11, 0);
    x_cmp32_ri(c, X_R8, 8);
    x_jcc(c, X_CC_AE, fr_c_lbl);
    x_mov_mi32(c, X_RAX, TJIT_RC_OFF, 0);
    x_lea(c, X_R9, X_R8, 1);
    x_mov8_mr(c, X_R11, 0, X_R9);
    x_shl64_ri(c, X_RCX, 6);
    x_shl64_ri(c, X_R8, 3);
    x_add64_rr(c, X_R10, X_RCX);
    x_add64_rr(c, X_R10, X_R8);
    x_mov_mr(c, X_R10, (int32_t)offsetof(QJSFastValuePools, bigint_pool), X_RAX);
    x_ret(c);
    tb_bind(c, fr_c_lbl);
#endif
    /* Entry RSP is 16k - 8; sub rsp, 8 aligns RSP to 16 bytes for SysV C calls.
     * Pass X_R12 (JSContext *ctx) directly so THIN_SELF frames (st->ctx == NULL)
     * can free rc == 1 values without materializing the thin chain! */
    tb_bind(c, non_rc1_c_lbl);
    x_mov_rr(c, X_RSI, X_RAX);
    tb_bind(c, c_with_rsi_lbl);
    x_sub64_ri(c, X_RSP, 8);
    x_mov32_rr(c, X_RDX, X_RDX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_val_ctx);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->free_val_stub = tjit_arena_publish_stub(jrt, &buf, "free_val_stub");
    tb_free(&buf);
    return jrt->free_val_stub;
}

/* Wave-4b: Shared Zero-Frame RC-Decrement Stub (shrinks 28..36B inline+slow free sites to 5B `call rel32` in large functions!)
 * Inputs: RAX = ptr, EDX = tag, RBX = st, R12 = ctx, R13 = sp.
 * Fast paths (tag >= 0 or rc > 1): clobbers ONLY RFLAGS (ALL GPRs & XMM0..XMM15 preserved!).
 * Slow path (tag < 0 && rc <= 1): tail-jumps to free_val_stub with Entry RSP = 16k - 8! */
static __maybe_unused uint8_t *tjit_ensure_dec_rc_rax_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->dec_rc_rax_stub)
        return jrt->dec_rc_rax_stub;
    uint8_t *fv = tjit_ensure_free_val_stub(jrt);
    if (!fv || !tjit_ptr_in_arena_res(jrt, fv))
        return NULL;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t done = tb_new_label(c), slow = tb_new_label(c), do_sub = tb_new_label(c);
    const TJitBitfieldLayout *bf_dr = tjit_bf_layout();
    x_arch_entry(c);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NS, done);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
    x_jcc(c, X_CC_L, slow);
    x_jcc(c, X_CC_G, do_sub);
    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, do_sub);
    x_test8_mi(c, X_RAX, (int32_t)bf_dr->obj_tflags1_off, bf_dr->obj_tflags1_mask);
    x_jcc(c, X_CC_NE, slow);
    tb_bind(c, do_sub);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, done);
    x_ret(c);
    tb_bind(c, slow);
    x_jmp_stub(c, jrt, fv);
    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->dec_rc_rax_stub = tjit_arena_publish_stub(jrt, &buf, "dec_rc_rax_stub");
    tb_free(&buf);
    if (!tjit_ptr_in_arena_res(jrt, jrt->dec_rc_rax_stub))
        return NULL;
    return jrt->dec_rc_rax_stub;
}

/* V3-V4: Shared Zero-Frame Pure-ASM Closure Allocation & Precompiled VarRef Capture Stub.
 * Inputs: R12 = JSContext *ctx, RBX = TJitState *st, R13 = JSValue *sp, RDX = const TJitClosSite *site.
 * Entry RSP = 16k - 8 (standard C ABI entry alignment, allowing direct JMP tail-call to C cold helper!).
 * Returns: RAX = JSObject *p (on pooled hit or cold C refill) or NULL (fallback to tjit_slow_fclosure). */
static __maybe_unused uint8_t *tjit_ensure_fclosure_fast_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->fclosure_fast_stub)
        return jrt->fclosure_fast_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    _Static_assert(sizeof(JSGCObjectHeader) == 16 && offsetof(JSObject, shape) == 24,
                   "JSObject packed flags + class_id at +16");
    _Static_assert(offsetof(JSVarRef, is_coro) == offsetof(JSVarRef, is_detached) + 3,
                   "JSVarRef 4-byte packed flags");

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    JSObject d_np, d_hp;
    memset(&d_np, 0, sizeof(d_np));
    d_np.extensible = 1;
    d_np.turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
    d_np.class_id = JS_CLASS_BYTECODE_FUNCTION;
    d_hp = d_np;
    d_hp.is_constructor = 1;
    uint32_t clos_flags_np = 0, clos_flags_hp = 0;
    memcpy(&clos_flags_np, (const uint8_t *)&d_np + 16, 4);
    memcpy(&clos_flags_hp, (const uint8_t *)&d_hp + 16, 4);

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const TJitBitfieldLayout *bf = tjit_bf_layout();
    int32_t cold_lbl = tb_new_label(c), sf_ok_lbl = tb_new_label(c);
    int32_t lazy_sf_lbl = tb_new_label(c), sf_have_lbl = tb_new_label(c);
    int32_t hp_lbl = tb_new_label(c), popped_lbl = tb_new_label(c);
    int32_t cap_lp = tb_new_label(c), loc_cap = tb_new_label(c);
    int32_t alloc_vr = tb_new_label(c), store_vr = tb_new_label(c), done_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_movzx8_rm(c, X_RCX, X_R12, offsetof(JSContext, closure_template_mode));
    x_and32_ri(c, X_RCX, 5);
    x_cmp32_ri(c, X_RCX, 5);
    x_jcc(c, X_CC_NE, cold_lbl);

    x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, cold_lbl);
    x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSRuntime, tjit_rt));
    x_test64_rr(c, X_R9, X_R9);
    x_jcc(c, X_CC_E, cold_lbl);

    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, class_proto));
    x_cmp32_mi(c, X_RAX, (int32_t)(JS_CLASS_BYTECODE_FUNCTION * sizeof(JSValue) + 8),
               JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov_rm(c, X_RAX, X_RAX, (int32_t)(JS_CLASS_BYTECODE_FUNCTION * sizeof(JSValue)));

    x_cmp8_mi(c, X_RDX, offsetof(TJitClosSite, need_sf), 0);
    x_jcc(c, X_CC_E, sf_ok_lbl);
    x_mov_rm(c, X_RSI, X_RBX, offsetof(TJitState, sf));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, lazy_sf_lbl);
    x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, cur_gc_obj), 0);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, var_refs), 0);
    x_jcc(c, X_CC_E, cold_lbl);
    tb_bind(c, sf_have_lbl);
    x_movzx8_rm(c, X_R10, X_RDX, offsetof(TJitClosSite, cvc));
    x_cmp32_rm(c, X_R10, X_R9, offsetof(TJitRuntime, vref_pool_n));
    x_jcc(c, X_CC_A, cold_lbl);
    tb_bind(c, sf_ok_lbl);

    x_cmp8_mi(c, X_RDX, offsetof(TJitClosSite, has_proto), 0);
    x_jcc(c, X_CC_NE, hp_lbl);

    /* Non-prototype closure -> jrt->clos_pool */
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, closure_template_shapes));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, cold_lbl);
    x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 2);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_RCX, offsetof(JSShape, proto), X_RAX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_tmpl_shape), X_RCX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_tmpl_ctx), X_R12);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov32_rm(c, X_R11, X_R9, offsetof(TJitRuntime, clos_pool_n));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, cold_lbl);
    x_sub32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, clos_pool_n), X_R11);
    x_lea(c, X_R10, X_R9, offsetof(TJitRuntime, clos_pool));
    x_mov_rm_idx(c, X_RAX, X_R10, X_R11, 3, 0);
    x_mov32_mi32(c, X_RAX, 16, (int32_t)clos_flags_np);
    x_jmp(c, popped_lbl);

    /* Prototype closure -> jrt->clos_proto_pool */
    tb_bind(c, hp_lbl);
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, closure_template_shapes) + 8);
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, cold_lbl);
    x_cmp32_mi(c, X_RCX, offsetof(JSShape, prop_count), 3);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_RCX, offsetof(JSShape, proto), X_RAX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_proto_tmpl_shape), X_RCX);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, clos_proto_tmpl_ctx), X_R12);
    x_jcc(c, X_CC_NE, cold_lbl);
    x_mov32_rm(c, X_R11, X_R9, offsetof(TJitRuntime, clos_proto_pool_n));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, cold_lbl);
    x_sub32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, clos_proto_pool_n), X_R11);
    x_lea(c, X_R10, X_R9, offsetof(TJitRuntime, clos_proto_pool));
    x_mov_rm_idx(c, X_RAX, X_R10, X_R11, 3, 0);
    x_mov32_mi32(c, X_RAX, 16, (int32_t)clos_flags_hp);
    x_add32_mi(c, X_R12, TJIT_RC_OFF, 1);
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_mov_rr(c, X_R11, X_R12);
    x_or64_ri(c, X_R11, JS_AUTOINIT_ID_PROTOTYPE);
    x_mov_mr(c, X_R10, 32, X_R11);
    x_mov_mi32(c, X_R10, 40, 0);

    tb_bind(c, popped_lbl);
    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
    x_mov_rm(c, X_RCX, X_RDX, offsetof(TJitClosSite, ccb));
    x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RAX, offsetof(JSObject, u.func.function_bytecode), X_RCX);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, u.func.home_object), 0);
    x_lea(c, X_RDI, X_RAX, (int32_t)sizeof(JSObject));
    x_mov_mr(c, X_RAX, offsetof(JSObject, u.func.var_refs), X_RDI);

    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_RDX, offsetof(TJitClosSite, def_argc));
    x_store_u32_payload_consume(c, X_R10, 0, X_RCX);
    x_mov_mi32(c, X_R10, 8, JS_TAG_INT);
    x_mov_rm(c, X_RCX, X_RDX, offsetof(TJitClosSite, nm_s));
    x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_R10, 16, X_RCX);
    x_mov_mi32(c, X_R10, 24, JS_TAG_STRING);

    x_lea(c, X_R10, X_R8, offsetof(JSRuntime, gc_obj_list));
    x_mov_rm(c, X_R11, X_R10, offsetof(struct list_head, prev));
    x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_R10);
    x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_R11);
    x_mov_mr(c, X_R11, offsetof(struct list_head, next), X_RAX);
    x_mov_mr(c, X_R10, offsetof(struct list_head, prev), X_RAX);

    x_movzx8_rm(c, X_R8, X_RDX, offsetof(TJitClosSite, cvc));
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, done_lbl);
    x_lea(c, X_RDX, X_RDX, (int32_t)offsetof(TJitClosSite, caps));

    tb_bind(c, cap_lp);
    x_movzx8_rm(c, X_RCX, X_RDX, offsetof(TJitClosCapOp, kind));
    x_movzx16_rm(c, X_R10, X_RDX, offsetof(TJitClosCapOp, src_idx));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NE, loc_cap);

    /* OUTER_REF: vr = st->var_refs[src_idx], vr->ref_count++ */
    x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_refs));
    x_mov_rm_idx(c, X_R11, X_R11, X_R10, 3, 0);
    x_add32_mi(c, X_R11, TJIT_RC_OFF, 1);
    x_jmp(c, store_vr);

    /* LOCAL (1) or ARG (2): sf->var_refs[vri] */
    tb_bind(c, loc_cap);
    x_mov_rm(c, X_RSI, X_RBX, offsetof(TJitState, sf));
    x_movzx16_rm(c, X_R11, X_RDX, offsetof(TJitClosCapOp, vri));
    x_mov_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, var_refs));
    x_mov_rm_idx(c, X_R11, X_RCX, X_R11, 3, 0);
    x_test64_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, alloc_vr);
    x_add32_mi(c, X_R11, TJIT_RC_OFF, 1);
    x_jmp(c, store_vr);

    tb_bind(c, alloc_vr);
    x_mov32_rm(c, X_R11, X_R9, offsetof(TJitRuntime, vref_pool_n));
    x_sub32_ri(c, X_R11, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, vref_pool_n), X_R11);
    x_shl64_ri(c, X_R11, 3);
    x_add64_rr(c, X_R11, X_R9);
    x_mov_rm(c, X_R11, X_R11, (int32_t)offsetof(TJitRuntime, vref_pool));
    x_mov32_mi32(c, X_R11, TJIT_RC_OFF, 1);
    x_mov32_mi32(c, X_R11, offsetof(JSVarRef, is_detached), 0);
    x_movzx16_rm(c, X_RCX, X_RDX, offsetof(TJitClosCapOp, vri));
    x_mov16_mr(c, X_R11, offsetof(JSVarRef, var_ref_idx), X_RCX);
    x_mov_mr(c, X_R11, offsetof(JSVarRef, stack_frame), X_RSI);
    {
        int32_t is_a = tb_new_label(c), pv_ok = tb_new_label(c);
        x_shl64_ri(c, X_R10, 4);
        x_cmp8_mi(c, X_RDX, offsetof(TJitClosCapOp, kind), 2);
        x_jcc(c, X_CC_E, is_a);
        x_push(c, X_RCX);
        x_mov_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, var_buf));
        x_add64_rr(c, X_R10, X_RCX);
        x_pop(c, X_RCX);
        x_jmp(c, pv_ok);
        tb_bind(c, is_a);
        x_push(c, X_RCX);
        x_mov_rm(c, X_RCX, X_RSI, offsetof(JSStackFrame, arg_buf));
        x_add64_rr(c, X_R10, X_RCX);
        x_pop(c, X_RCX);
        tb_bind(c, pv_ok);
        x_mov_mr(c, X_R11, offsetof(JSVarRef, pvalue), X_R10);
        x_mov_rm(c, X_R10, X_RSI, offsetof(JSStackFrame, var_refs));
        x_shl64_ri(c, X_RCX, 3);
        x_add64_rr(c, X_R10, X_RCX);
        x_mov_mr(c, X_R10, 0, X_R11);
    }

    tb_bind(c, store_vr);
    x_mov_mr(c, X_RDI, 0, X_R11);
    x_add64_ri(c, X_RDI, 8);
    x_add64_ri(c, X_RDX, (int32_t)sizeof(TJitClosCapOp));
    x_sub32_ri(c, X_R8, 1);
    x_jcc(c, X_CC_NE, cap_lp);

    tb_bind(c, done_lbl);
    x_ret(c);

    /* Pure-ASM zero-C JSStackFrame + vrefs[0..7] materialization for TJIT_FLAG_LAZY_VREFS frames
     * Preserves: X_RAX (func_proto), X_RDX (site), X_R8 (rt), X_R9 (jrt), X_RBX (st), X_R12 (ctx), X_R13 (sp). */
    tb_bind(c, lazy_sf_lbl);
    {
        int32_t no_caller_lbl = tb_new_label(c), pc_ok_lbl = tb_new_label(c);
        int32_t ac_ok_lbl = tb_new_label(c), call_c_sf_lbl = tb_new_label(c);
        x_mov_rm(c, X_R10, X_RBX, 184);
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, no_caller_lbl);
        x_test32_ri(c, X_R10, 1);
        x_jcc(c, X_CC_NE, call_c_sf_lbl);
        x_mov_rm(c, X_R11, X_RBX, 192);
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_E, no_caller_lbl);
        x_mov_rm(c, X_RDI, X_R10, offsetof(TJitState, sf));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, call_c_sf_lbl);
        x_mov_mr(c, X_R10, offsetof(TJitState, pc), X_R11);
        x_lea(c, X_R11, X_R11, 1);
        x_mov_mr(c, X_RDI, offsetof(JSStackFrame, cur_pc), X_R11);
        tb_bind(c, no_caller_lbl);

        x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, b));
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, cold_lbl);
        x_mov_rm(c, X_R10, X_RCX, offsetof(JSFunctionBytecode, tjit_code));
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, cold_lbl);
        x_test32_mi(c, X_R10, offsetof(TJitCode, flags), TJIT_FLAG_LAZY_VREFS);
        x_jcc(c, X_CC_E, cold_lbl);
        x_movzx16_rm(c, X_R10, X_RCX, offsetof(JSFunctionBytecode, var_ref_count));
        x_test32_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, cold_lbl);
        x_cmp32_ri(c, X_R10, 8);
        x_jcc(c, X_CC_A, cold_lbl);

        x_lea(c, X_RSI, X_RBX, -(int32_t)sizeof(JSStackFrame));
        x_lea(c, X_RDI, X_RBX, -(int32_t)(sizeof(JSStackFrame) + 8 * sizeof(JSVarRef *)));
        for (int vi = 0; vi < 8; vi++)
            x_mov_mi32(c, X_RDI, vi * 8, 0);

        x_mov_rm(c, X_R11, X_R8, offsetof(JSRuntime, current_stack_frame));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, prev_frame), X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, func_obj));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, cur_func), X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, func_obj) + 8);
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, cur_func) + 8, X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, arg_buf));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, arg_buf), X_R11);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_buf));
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, var_buf), X_R11);
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, var_refs), X_RDI);

        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, pc));
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_NE, pc_ok_lbl);
        x_mov_rm(c, X_R11, X_RCX, offsetof(JSFunctionBytecode, byte_code_buf));
        tb_bind(c, pc_ok_lbl);
        x_mov_mr(c, X_RSI, offsetof(JSStackFrame, cur_pc), X_R11);

        x_mov16_mr(c, X_RSI, offsetof(JSStackFrame, var_ref_count), X_R10);
        x_mov32_rm(c, X_R10, X_RBX, offsetof(TJitState, argc));
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, arg_buf));
        x_cmp64_mr(c, X_RBX, offsetof(TJitState, argv), X_R11);
        x_jcc(c, X_CC_E, ac_ok_lbl);
        x_movzx16_rm(c, X_R11, X_RCX, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_R11, X_R10);
        x_jcc(c, X_CC_LE, ac_ok_lbl);
        x_mov32_rr(c, X_R10, X_R11);
        tb_bind(c, ac_ok_lbl);
        x_mov16_mr(c, X_RSI, offsetof(JSStackFrame, arg_count), X_R10);

        x_test8_mi(c, X_RCX, (int32_t)bf->fb_strict_off, bf->fb_strict_mask);
        x_setcc(c, X_CC_NE, X_R10);
        x_mov8_mr(c, X_RSI, offsetof(JSStackFrame, is_strict_mode), X_R10);
        x_cmp32_mi(c, X_RBX, offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
        x_setcc(c, X_CC_NE, X_R10);
        x_mov8_mr(c, X_RSI, offsetof(JSStackFrame, is_constructor), X_R10);
        x_mov_mi32(c, X_RSI, offsetof(JSStackFrame, cur_sp), 0);
        x_mov_mi32(c, X_RSI, offsetof(JSStackFrame, cur_gc_obj), 0);

        x_mov_mr(c, X_R8, offsetof(JSRuntime, current_stack_frame), X_RSI);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sf), X_RSI);
        x_jmp(c, sf_have_lbl);

        /* AF4: Materialize multi-level lazy caller/HOF chain via tjit_lazy_init_leaf_sf(st) and stay in ASM clos_pool! */
        tb_bind(c, call_c_sf_lbl);
        x_push(c, X_RAX);
        x_push(c, X_RDX);
        x_push(c, X_R8);
        x_push(c, X_R9);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_pop(c, X_R9);
        x_pop(c, X_R8);
        x_pop(c, X_RDX);
        x_pop(c, X_RAX);
        x_mov_rm(c, X_RSI, X_RBX, offsetof(TJitState, sf));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, cold_lbl);
        x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, cur_gc_obj), 0);
        x_jcc(c, X_CC_NE, cold_lbl);
        x_cmp64_mi32(c, X_RSI, offsetof(JSStackFrame, var_refs), 0);
        x_jcc(c, X_CC_E, cold_lbl);
        x_jmp(c, sf_have_lbl);
    }

    tb_bind(c, cold_lbl);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_fclosure_site_cold);
    x_tailcall_c_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->fclosure_fast_stub = tjit_arena_publish_stub(jrt, &buf, "fclosure_fast_stub");
    tb_free(&buf);
    if (!tjit_ptr_in_arena_res(jrt, jrt->fclosure_fast_stub))
        return NULL;
    return jrt->fclosure_fast_stub;
#else
    return NULL;
#endif
}

/* General Shared Numeric SSE2 Stub for Inlined OP_add(0) / OP_sub(1) / OP_mul(2) / OP_div(3).
 * Operands at [R13 - 32] (lhs) and [R13 - 16] (rhs), each Int32 or Float64.
 * On numeric hit: computes IEEE-754 double result into [R13 - 32], R13 -= 16, returns EAX = 0.
 * On non-numeric tag (String, BigInt, Object, Symbol, etc.): leaves stack intact, returns EAX = 1. */
/* Shared Fast BigInt ALU Stub for OP_add(0) / OP_sub(1) / OP_mul(2) / OP_mod(3):
 * Skips st->pc / st->sp / st->sf->cur_pc / R14 / R15 reloads on BigInt pairs!
 * Returns: EAX = 1 (handled: result at [entry_R13 - 32], R13 -= 16), EAX = 0 (miss), EAX = -1 (OOM). */
static __maybe_unused uint8_t *tjit_ensure_bi_alu_stub(TJitRuntime *jrt, int kind)
{
    if (!jrt || kind < 0 || kind > 3)
        return NULL;
    if (jrt->bi_alu_stub[kind])
        return jrt->bi_alu_stub[kind];
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t do_bi = tb_new_label(c), miss = tb_new_label(c), non_hit = tb_new_label(c);
    x_arch_entry(c);
    x_mov32_rm(c, X_RDX, X_R13, -24);
    x_mov32_rm(c, X_R8, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
    x_jcc(c, X_CC_E, do_bi);
    x_cmp32_ri(c, X_R8, JS_TAG_BIG_INT);
    x_jcc(c, X_CC_E, do_bi);
    x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
    x_jcc(c, X_CC_NE, miss);
    x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
    x_jcc(c, X_CC_NE, miss);

    tb_bind(c, do_bi);
    x_sub64_ri(c, X_RSP, 8);
    void *bi_cfn = (kind == 0)   ? (void *)tjit_bi_stub_add
                   : (kind == 1) ? (void *)tjit_bi_stub_sub
                   : (kind == 2) ? (void *)tjit_bi_stub_mul
                                 : (void *)tjit_bi_stub_mod;
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)bi_cfn);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_LE, non_hit);
    x_sub64_ri(c, X_R13, 16);
    x_ret(c);

    tb_bind(c, miss);
    x_xor32_rr(c, X_RAX, X_RAX);
    tb_bind(c, non_hit);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->bi_alu_stub[kind] = tjit_arena_publish_stub(jrt, &buf, "bi_alu_stub");
    tb_free(&buf);
    return jrt->bi_alu_stub[kind];
}

static __maybe_unused uint8_t *tjit_ensure_num_binop_stub(TJitRuntime *jrt, int kind)
{
    if (!jrt || kind < 0 || kind > 3)
        return NULL;
    if (jrt->num_binop_stubs[kind])
        return jrt->num_binop_stubs[kind];
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t a_f64 = tb_new_label(c), a_ok = tb_new_label(c);
    int32_t b_f64 = tb_new_label(c), b_ok = tb_new_label(c);
    int32_t miss = tb_new_label(c);
    x_arch_entry(c);
    x_mov32_rm(c, X_RDX, X_R13, -24);
    x_mov32_rm(c, X_R8, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_E, a_f64);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_NE, miss);
    x_mov32_rm(c, X_RAX, X_R13, -32);
    x_cvtsi2sd(c, 1, X_RAX);
    x_jmp(c, a_ok);
    tb_bind(c, a_f64);
    x_mov_rm(c, X_RAX, X_R13, -32);
    x_movq_xr(c, 1, X_RAX);
    tb_bind(c, a_ok);

    x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_E, b_f64);
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_NE, miss);
    x_mov32_rm(c, X_RCX, X_R13, -16);
    x_cvtsi2sd(c, 2, X_RCX);
    x_jmp(c, b_ok);
    tb_bind(c, b_f64);
    x_mov_rm(c, X_RCX, X_R13, -16);
    x_movq_xr(c, 2, X_RCX);
    tb_bind(c, b_ok);

    if (kind == 0)
        x_addsd(c, 1, 2);
    else if (kind == 1)
        x_subsd(c, 1, 2);
    else if (kind == 2)
        x_mulsd(c, 1, 2);
    else
        x_divsd(c, 1, 2);

    {
        /* Canonicalize exact non-(-0.0) int32 doubles back to JS_TAG_INT (100% __JS_NewFloat64 parity!) */
        int32_t st_f64 = tb_new_label(c), st_i32 = tb_new_label(c);
        x_cvttsd2si(c, X_RAX, 1);
        x_cvtsi2sd(c, 2, X_RAX);
        x_ucomisd(c, 1, 2);
        x_jcc(c, X_CC_NE, st_f64);
        x_jcc(c, TJIT_CC_FP_NAN, st_f64);
        x_movq_rx(c, X_RCX, 1);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, st_i32);
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, st_f64);
        tb_bind(c, st_i32);
        x_mov32_mr(c, X_R13, -32, X_RAX);
        x_mov_mi32(c, X_R13, -24, JS_TAG_INT);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, st_f64);
        x_movq_rx(c, X_RAX, 1);
        x_mov_mr(c, X_R13, -32, X_RAX);
        x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    }

    tb_bind(c, miss);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);
    if (tb_link(c) != 0) {
        tb_free(&buf);
        return NULL;
    }
    jrt->num_binop_stubs[kind] = tjit_arena_publish_stub(jrt, &buf, "num_binop_stub");
    tb_free(&buf);
    return jrt->num_binop_stubs[kind];
}

/* G7-1: Shared Pure-ASM ToBoolean Pop Stub (preserves XMM4..XMM15!):
 * Inputs: [R13 - 16] = JSValue. Outputs: EAX = 0 (falsy, popped), 1 (truthy, popped), -1 (slow C fallback, unpopped) */
static __maybe_unused uint8_t *tjit_ensure_to_bool_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->to_bool_stub)
        return jrt->to_bool_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t chk_f64 = tb_new_label(c), chk_str = tb_new_label(c), chk_obj = tb_new_label(c);
    int32_t chk_sbi = tb_new_label(c), ret_false = tb_new_label(c), ret_true = tb_new_label(c),
            miss = tb_new_label(c);
    size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
    uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;

    x_arch_entry(c);
    x_mov32_rm(c, X_RDX, X_R13, -8);
    x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
    x_jcc(c, X_CC_E, ret_false);
    x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
    x_jcc(c, X_CC_E, ret_false);
    x_mov32_rr(c, X_RCX, X_RDX);
    x_and32_ri(c, X_RCX, ~1);
    x_jcc(c, X_CC_NE, chk_f64);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_sub64_ri(c, X_R13, 16);
    x_test32_rr(c, X_RAX, X_RAX);
    x_setcc(c, X_CC_NE, X_RAX);
    x_movzx8_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, chk_f64);
    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
    x_jcc(c, X_CC_NE, chk_obj);
    x_mov_rm(c, X_RAX, X_R13, -16);
    x_sub64_ri(c, X_R13, 16);
    x_movq_xr(c, 1, X_RAX);
    x_pxor(c, 2, 2);
    x_ucomisd(c, 1, 2);
    x_jcc(c, TJIT_CC_FP_NAN, ret_false + 0); /* wait: R13 already popped -> bind pop-free ret_f0 */
    {
        int32_t f_false = tb_new_label(c);
        /* redo cleanly without double-pop: */
        (void)f_false;
    }
    tb_free(&buf);
    tb_init(&buf);
    chk_f64 = tb_new_label(c);
    chk_str = tb_new_label(c);
    chk_obj = tb_new_label(c);
    chk_sbi = tb_new_label(c);
    ret_false = tb_new_label(c);
    ret_true = tb_new_label(c);
    miss = tb_new_label(c);
    {
        int32_t f64_false = tb_new_label(c);
        x_arch_entry(c);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
        x_jcc(c, X_CC_E, ret_false);
        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
        x_jcc(c, X_CC_E, ret_false);
        x_mov32_rr(c, X_RCX, X_RDX);
        x_and32_ri(c, X_RCX, ~1);
        x_jcc(c, X_CC_NE, chk_f64);
        x_mov32_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_test32_rr(c, X_RAX, X_RAX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, chk_f64);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_NE, chk_obj);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_movq_xr(c, 1, X_RAX);
        x_pxor(c, 2, 2);
        x_ucomisd(c, 1, 2);
        x_jcc(c, TJIT_CC_FP_NAN, f64_false);
        x_jcc(c, X_CC_E, f64_false);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
        tb_bind(c, f64_false);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, chk_obj);
        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, chk_str);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
        x_jcc(c, X_CC_NE, miss);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jmp(c, ret_true);

        tb_bind(c, chk_str);
        x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, chk_sbi);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss);
        x_mov32_rm(c, X_RCX, X_RAX, 0);
        x_and32_ri(c, X_RCX, 0x7fffffff);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 16);
        x_test32_rr(c, X_RCX, X_RCX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, chk_sbi);
        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, miss);
        x_mov32_rm(c, X_RAX, X_R13, -16);
        x_sub64_ri(c, X_R13, 16);
        x_test32_rr(c, X_RAX, X_RAX);
        x_setcc(c, X_CC_NE, X_RAX);
        x_movzx8_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, ret_false);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, ret_true);
        x_sub64_ri(c, X_R13, 16);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);

        tb_bind(c, miss);
        x_mov_ri32(c, X_RAX, -1);
        x_ret(c);
    }
    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "to_bool_stub");
    tb_free(&buf);
    jrt->to_bool_stub = rx;
    return rx;
}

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
