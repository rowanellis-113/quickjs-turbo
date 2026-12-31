/* QuickJS-Turbo TJIT Submodule: Opcode Slow-Path Runtime Helpers & Sync/Async Iterator Fast Lanes */
static __maybe_unused int tjit_slow_get_array_el2(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue obj = sp[-2];
    JSValue idx_val = sp[-1];
    if (JS_VALUE_GET_TAG(idx_val) == JS_TAG_SYMBOL) {
        JSAtom sym_atom = js_get_atom_index(ctx->rt, (JSAtomStruct *)JS_VALUE_GET_PTR(idx_val));
        if (JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT) {
            JSObject *p0 = JS_VALUE_GET_OBJ(obj);
            JSObject *cur = p0;
            for (int hops = 0; cur && hops < 6; hops++) {
                if (unlikely(cur->is_exotic && cur->class_id != JS_CLASS_ARRAY &&
                             !(cur->class_id == JS_CLASS_STRING &&
                               JS_VALUE_GET_TAG(cur->u.object_data) == JS_TAG_STRING &&
                               JS_VALUE_GET_STRING(cur->u.object_data)->len == 0)))
                    break;
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, cur, sym_atom);
                if (prs) {
                    if (likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                        if (hops > 0 && (!p0->is_exotic || p0->class_id == JS_CLASS_ARRAY))
                            tjit_mega_cache_fill(ctx, p0->shape, (uint32_t)sym_atom, cur,
                                                 (uint32_t)(pr - cur->prop));
                        JSValue res = js_dup(pr->u.value);
                        JS_FreeValue(ctx, idx_val);
                        sp[-1] = res;
                        return 0;
                    }
                    break;
                }
                cur = cur->shape ? cur->shape->proto : NULL;
            }
            if (cur == NULL) {
                if (!p0->is_exotic || p0->class_id == JS_CLASS_ARRAY)
                    tjit_mega_cache_fill(ctx, p0->shape, (uint32_t)sym_atom, NULL, 0);
                JS_FreeValue(ctx, idx_val);
                sp[-1] = JS_UNDEFINED;
                return 0;
            }
        } else {
            JSValue pval;
            if (likely(tjit_try_fast_get_prim_proto_prop(ctx, obj, sym_atom, &pval))) {
                JS_FreeValue(ctx, idx_val);
                sp[-1] = pval;
                return 0;
            }
        }
    }
    if (likely(JS_VALUE_GET_TAG(idx_val) == JS_TAG_INT)) {
        uint32_t idx = (uint32_t)JS_VALUE_GET_INT(idx_val);
        int otag = JS_VALUE_GET_TAG(obj);
        if (otag == JS_TAG_STRING) {
            JSString *s = JS_VALUE_GET_STRING(obj);
            if (likely(idx < (uint32_t)s->len)) {
                JSValue val = tjit_new_char_fast(ctx, (uint32_t)string_get(s, (int)idx));
                sp[-1] = val;
                if (unlikely(JS_IsException(val))) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                return 0;
            }
            if (likely(tjit_str_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                sp[-1] = JS_UNDEFINED;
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
                        tjit_capture_backtrace_if_needed(ctx);
                        return 1;
                    }
                    s = JS_VALUE_GET_STRING(flat);
                }
                JSValue val = tjit_new_char_fast(ctx, (uint32_t)string_get(s, (int)idx));
                if (!JS_IsUndefined(flat))
                    JS_FreeValue(ctx, flat);
                sp[-1] = val;
                if (unlikely(JS_IsException(val))) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                return 0;
            }
            if (likely(tjit_str_oob_proto_intact(ctx, ctx->rt->tjit_rt))) {
                sp[-1] = JS_UNDEFINED;
                return 0;
            }
        } else if (otag == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(obj);
            if (likely(!p->fast_array && idx <= JS_ATOM_MAX_INT &&
                       (p->class_id == JS_CLASS_ARRAY || p->class_id == JS_CLASS_OBJECT))) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, p, __JS_AtomFromUInt32(idx));
                if (likely(prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)) {
                    sp[-1] = JS_DupValue(ctx, pr->u.value);
                    return 0;
                }
            }
        }
    } else if (JS_VALUE_GET_TAG(idx_val) == JS_TAG_STRING &&
               JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        if (likely(!p->is_exotic)) {
            JSValue out_v;
            int r = tjit_try_get_obj_str_key(ctx, p, JS_VALUE_GET_STRING(idx_val), &out_v);
            if (likely(r > 0)) {
                tjit_dec_or_free_val(ctx, idx_val);
                sp[-1] = out_v;
                return 0;
            }
        }
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue val = JS_GetPropertyValue(ctx, obj, idx_val);
    sp[-1] = val;
    return JS_IsException(val) ? 1 : 0;
}

static __maybe_unused int tjit_slow_post_inc_dec(TJitState *st, int op)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    tjit_ensure_leaf_sf_pc(st, 1);
    if (js_post_inc_slow(ctx, sp, (OPCodeEnum)op))
        return 1;
    st->sp = sp + 1;
    return 0;
}

static __maybe_unused int tjit_slow_plus(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int t = JS_VALUE_GET_TAG(sp[-1]);
    if (t == JS_TAG_INT || JS_TAG_IS_FLOAT64(t))
        return 0;
    if (t == JS_TAG_BOOL || t == JS_TAG_NULL) {
        sp[-1] = js_int32(t == JS_TAG_BOOL ? JS_VALUE_GET_BOOL(sp[-1]) : 0);
        return 0;
    }
    if (t == JS_TAG_UNDEFINED) {
        sp[-1] = JS_NAN;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    if (js_unary_arith_slow(ctx, sp, OP_plus))
        return 1;
    return 0;
}

/* PR-1 & PR-5 compact equality and typeof helpers */
static __maybe_unused int tjit_is_callable_obj(JSContext *ctx, JSObject *p)
{
    switch (p->class_id) {
    case JS_CLASS_BYTECODE_FUNCTION:
    case JS_CLASS_C_FUNCTION:
        return 1;
    case JS_CLASS_PROXY:
        return p->u.proxy_data->is_func ? 1 : 0;
    default:
        return ctx->rt->class_array[p->class_id].call != NULL;
    }
}

/* Same-tag non-identical String or BigInt equality for Pattern 2 (no stack pop / ref drop) */
static __maybe_unused int tjit_asm_p2_str_or_bi_eq(void *pa, void *pb, int32_t tag)
{
    if (tag == JS_TAG_STRING) {
        JSString *sa = (JSString *)pa, *sb = (JSString *)pb;
        if (sa->len != sb->len)
            return 0;
        return tjit_asm_str_eq_same_len(sa, sb);
    }
    JSBigInt *ba = (JSBigInt *)pa, *bb = (JSBigInt *)pb;
    if (ba->len != bb->len)
        return 0;
    return tjit_asm_bigint_eq_same_len(ba, bb);
}

/* Release single refcounted JSValue (ptr, tag) when rc <= 1 without needing a slow stub */
static __maybe_unused void tjit_asm_release_rc1(JSContext *ctx, void *ptr, int32_t tag)
{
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
    JS_FreeValue(ctx, JS_MKPTR(tag, ptr));
}

static __maybe_unused int tjit_slow_typeof(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue op1 = sp[-1];
    JSAtom atom = js_operator_typeof(ctx, op1);
    JS_FreeValue(ctx, op1);
    sp[-1] = JS_AtomToString(ctx, atom);
    if (unlikely(JS_IsException(sp[-1]))) {
        tjit_ensure_leaf_sf_pc(st, 1);
        return 1;
    }
    return 0;
}

static __maybe_unused int tjit_slow_typeof_is(TJitState *st, int is_func)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSAtom target = is_func ? JS_ATOM_function : JS_ATOM_undefined;
    int eq = (js_operator_typeof(ctx, sp[-1]) == target);
    JS_FreeValue(ctx, sp[-1]);
    sp[-1] = JS_NewBool(ctx, eq);
    return 0;
}

static __maybe_unused int tjit_slow_throw(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    JS_Throw(st->ctx, *--st->sp);
    return 1;
}

static __maybe_unused int tjit_slow_instanceof(TJitState *st, TJitInstanceOfCache *cache)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    JSValue *sp = st->sp;
    JSValue op1 = sp[-2];
    JSValue op2 = sp[-1];
#ifdef QJS_PROPERTY_IC
    uint64_t cur_epoch = rt->property_ic_epoch;
    if (cache && cur_epoch && JS_VALUE_GET_TAG(op2) == JS_TAG_OBJECT) {
        JSObject *rhs = JS_VALUE_GET_OBJ(op2);
        /* W4b-1: Fast C hit for cached ordinary Function.prototype[Symbol.hasInstance] */
        if (cache->epoch == cur_epoch && cache->rhs_obj == rhs && cache->rhs_shape == rhs->shape &&
            rhs->class_id == cache->rhs_class_id &&
            cache->proto_slot < (uint32_t)rhs->shape->prop_count) {
            JSValue pv = rhs->prop[cache->proto_slot].u.value;
            if (likely(JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT)) {
                int res = 0, proxy_seen = 0;
                if (JS_VALUE_GET_TAG(op1) == JS_TAG_OBJECT) {
                    JSObject *target = JS_VALUE_GET_OBJ(pv);
                    JSObject *vobj = JS_VALUE_GET_OBJ(op1);
                    if (unlikely(vobj->class_id == JS_CLASS_PROXY)) {
                        proxy_seen = 1;
                    } else {
                        JSObject *w = vobj->shape->proto;
                        for (int d = 0; w && d < 64; d++) {
                            if (w == target) {
                                res = 1;
                                break;
                            }
                            if (unlikely(w->class_id == JS_CLASS_PROXY)) {
                                proxy_seen = 1;
                                break;
                            }
                            w = w->shape->proto;
                        }
                        if (unlikely(w && !res))
                            proxy_seen = 1;
                    }
                }
                if (likely(!proxy_seen)) {
                    tjit_dec_or_free_val(ctx, op1);
                    tjit_dec_or_free_val(ctx, op2);
                    sp[-2] = JS_NewBool(ctx, res);
                    st->sp = sp - 1;
                    return 0;
                }
            }
        }
        /* W4b-2: Fast C hit for custom bytecode [Symbol.hasInstance] (e.g. ArkErrors[Symbol.hasInstance]) */
        if (cache->custom_epoch == cur_epoch && cache->rhs_obj == rhs &&
            cache->rhs_shape == rhs->shape && rhs->class_id == cache->rhs_class_id &&
            cache->custom_holder != NULL && cache->custom_fn != NULL) {
            JSObject *walk = rhs;
            uint32_t cdepth = cache->custom_depth;
            for (uint32_t d = 0; walk && d < cdepth; d++)
                walk = walk->is_exotic ? NULL : walk->shape->proto;
            if (likely(walk == cache->custom_holder && walk->shape == cache->custom_holder_shape &&
                       cache->custom_slot < (uint32_t)walk->shape->prop_count)) {
                JSValue mv = walk->prop[cache->custom_slot].u.value;
                if (likely(JS_VALUE_GET_TAG(mv) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(mv) == cache->custom_fn)) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    JSValue arg0 = op1;
                    JSValue hres = JS_UNDEFINED;
                    int drc = tjit_direct_call_js(ctx, mv, op2, 1, &arg0, &hres);
                    if (likely(drc == 0)) {
                        int b = JS_ToBoolFree(ctx, hres);
                        tjit_dec_or_free_val(ctx, op1);
                        tjit_dec_or_free_val(ctx, op2);
                        sp[-2] = JS_NewBool(ctx, b);
                        st->sp = sp - 1;
                        return 0;
                    }
                    if (unlikely(drc > 0))
                        return 1;
                }
            }
        }
        if (JS_VALUE_GET_TAG(ctx->function_proto) == JS_TAG_OBJECT) {
            JSObject *fproto = JS_VALUE_GET_OBJ(ctx->function_proto);
            uint16_t rcid = rhs->class_id;
            int callable_ctor =
                (rcid == JS_CLASS_BYTECODE_FUNCTION || rcid == JS_CLASS_GENERATOR_FUNCTION ||
                 rcid == JS_CLASS_ASYNC_FUNCTION || rcid == JS_CLASS_ASYNC_GENERATOR_FUNCTION ||
                 (rcid == JS_CLASS_C_FUNCTION && rhs->is_constructor));
            if (!rhs->is_exotic && !fproto->is_exotic) {
                JSObject *chain[8];
                int n_chain = 0, chain_ok = 0;
                JSShapeProperty *custom_sp = NULL;
                JSProperty *custom_pr = NULL;
                JSObject *cp = rhs;
                while (cp && n_chain < 7) {
                    if (cp->is_exotic)
                        break;
                    if (cp == fproto) {
                        chain_ok = 1;
                        break;
                    }
                    custom_sp = find_own_property(&custom_pr, cp, JS_ATOM_Symbol_hasInstance);
                    if (custom_sp)
                        break;
                    chain[n_chain++] = cp;
                    cp = cp->shape->proto;
                }
                if (chain_ok && callable_ctor) {
                    JSProperty *pr = NULL;
                    JSShapeProperty *prs_fhi =
                        find_own_property(&pr, fproto, JS_ATOM_Symbol_hasInstance);
                    if (prs_fhi && !(prs_fhi->flags & JS_PROP_TMASK) &&
                        JS_IsCFunction(ctx, pr->u.value, js_function_hasInstance, 0)) {
                        JSShapeProperty *prs_p = find_own_property(&pr, rhs, JS_ATOM_prototype);
                        if ((rhs->shape->is_hashed & 1u) != 0 && prs_p &&
                            !(prs_p->flags & JS_PROP_TMASK) &&
                            JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT) {
                            for (int ci = 0; ci < n_chain; ci++)
                                chain[ci]->is_prototype = true;
                            fproto->is_prototype = true;
                            JSShape *old_rs = cache->rhs_shape;
                            JSShape *old_cs = cache->custom_holder_shape;
                            cache->rhs_obj = rhs;
                            cache->rhs_shape = js_dup_shape(rhs->shape);
                            cache->rhs_class_id = rcid;
                            cache->proto_slot = (uint32_t)(pr - rhs->prop);
                            cache->custom_epoch = 0;
                            cache->custom_holder = NULL;
                            cache->custom_holder_shape = NULL;
                            cache->custom_fn = NULL;
                            cache->epoch = cur_epoch;
                            if (old_rs)
                                js_free_shape(rt, old_rs);
                            if (old_cs)
                                js_free_shape(rt, old_cs);
                        }
                    }
                } else if (cp && custom_sp && !(custom_sp->flags & JS_PROP_TMASK) &&
                           JS_VALUE_GET_TAG(custom_pr->u.value) == JS_TAG_OBJECT) {
                    JSObject *cfn = JS_VALUE_GET_OBJ(custom_pr->u.value);
                    if ((rhs->shape->is_hashed & 1u) != 0 && (cp->shape->is_hashed & 1u) != 0 &&
                        cfn->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                        cfn->u.func.function_bytecode &&
                        cfn->u.func.function_bytecode->realm == ctx) {
                        for (int ci = 0; ci < n_chain; ci++)
                            chain[ci]->is_prototype = true;
                        cp->is_prototype = true;
                        JSShape *old_rs = cache->rhs_shape;
                        JSShape *old_cs = cache->custom_holder_shape;
                        cache->rhs_obj = rhs;
                        cache->rhs_shape = js_dup_shape(rhs->shape);
                        cache->rhs_class_id = rcid;
                        cache->epoch = 0;
                        cache->custom_holder = cp;
                        cache->custom_holder_shape = js_dup_shape(cp->shape);
                        cache->custom_fn = cfn;
                        cache->custom_slot = (uint32_t)(custom_pr - cp->prop);
                        cache->custom_depth = (uint32_t)n_chain;
                        cache->custom_epoch = cur_epoch;
                        if (old_rs)
                            js_free_shape(rt, old_rs);
                        if (old_cs)
                            js_free_shape(rt, old_cs);
                    }
                }
            }
        }
    }
#else
    (void)cache;
    (void)op1;
    (void)rt;
#endif
    tjit_ensure_leaf_sf_pc(st, 1);
    if (js_operator_instanceof(ctx, sp))
        return 1;
    st->sp = sp - 1;
    return 0;
}

static __maybe_unused int tjit_slow_in(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int ktag = JS_VALUE_GET_TAG(sp[-2]);
    if (likely(JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT &&
               (ktag == JS_TAG_STRING || ktag == JS_TAG_SYMBOL))) {
#ifdef QJS_PROPERTY_IC
        JSObject *p = JS_VALUE_GET_OBJ(sp[-1]);
        JSString *str = (JSString *)JS_VALUE_GET_PTR(sp[-2]);
        JSShape *sh = p->shape;
        JSRuntime *rt = ctx->rt;
        TJitRuntime *jrt = rt->tjit_rt;
        int key_ok = (ktag == JS_TAG_SYMBOL)
                         ? (str != NULL && (str->atom_type == JS_ATOM_TYPE_SYMBOL ||
                                            str->atom_type == JS_ATOM_TYPE_GLOBAL_SYMBOL))
                         : (str->atom_type == JS_ATOM_TYPE_STRING && !str->is_wide_char &&
                            !(str->len > 0 && (uint32_t)(str8(str)[0] - (uint8_t)'0') <= 9u));
        if (likely(!p->is_exotic && jrt != NULL && key_ok)) {
            {
                JSObject *oproto_ic =
                    (JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_OBJECT]) == JS_TAG_OBJECT)
                        ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])
                        : NULL;
                int norm_empty_oproto =
                    (sh->prop_count == 0 && oproto_ic != NULL && sh->proto == oproto_ic &&
                     !oproto_ic->is_exotic && oproto_ic->shape != NULL &&
                     oproto_ic->shape->proto == NULL);
                int can_istr = ((sh->is_hashed & 1u) != 0) || norm_empty_oproto;
                TJitIStrPropEntry *ic_tbl = can_istr ? tjit_ensure_istr_cache(jrt) : NULL;
                if (likely(ic_tbl != NULL)) {
                    JSShape *istr_ksh =
                        (sh->prop_count == 0 && oproto_ic != NULL && sh->proto == oproto_ic)
                            ? (JSShape *)((uintptr_t)oproto_ic | 1u)
                            : sh;
                    uint32_t ii = (uint32_t)((((uintptr_t)istr_ksh >> 5) ^ ((uintptr_t)str >> 4)) &
                                             (TJIT_ISTR_CACHE_SIZE - 1u));
                    TJitIStrPropEntry *ie = &ic_tbl[ii];
                    if (ie->shape == istr_ksh && ie->str == str && ie->atom > 0u &&
                        ie->atom < (uint32_t)rt->atom_size && rt->atom_array[ie->atom] == str) {
                        if (ie->slot < (uint32_t)sh->prop_count) {
                            const JSShapeProperty *prs = &get_shape_prop(sh)[ie->slot];
                            if (likely(prs->atom == (JSAtom)ie->atom)) {
                                JS_FreeValue(ctx, sp[-2]);
                                JS_FreeValue(ctx, sp[-1]);
                                sp[-2] = JS_TRUE;
                                st->sp = sp - 1;
                                return 0;
                            }
                        } else if (ie->slot == TJIT_ISTR_SLOT_UNSET &&
                                   rt->property_ic_mega_epoch != 0 &&
                                   ie->mega_epoch == rt->property_ic_mega_epoch) {
                            JS_FreeValue(ctx, sp[-2]);
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-2] = JS_FALSE;
                            st->sp = sp - 1;
                            return 0;
                        }
                    }
                    JSAtom atom = (ktag == JS_TAG_SYMBOL && str->atom_type == JS_ATOM_TYPE_SYMBOL)
                                      ? (JSAtom)str->hash_next
                                      : js_get_atom_index(rt, (JSAtomStruct *)str);
                    if (likely(atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom))) {
                        JSProperty *pr = NULL;
                        JSShapeProperty *prs = find_own_property(&pr, p, atom);
                        if (prs) {
                            if ((prs->flags & JS_PROP_TMASK) != JS_PROP_AUTOINIT) {
                                ie->shape = istr_ksh;
                                ie->str = str;
                                ie->atom = (uint32_t)atom;
                                ie->slot = (uint32_t)(pr - p->prop);
                                ie->hash_mask = (uint32_t)sh->prop_hash_mask;
                            }
                            JS_FreeValue(ctx, sp[-2]);
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-2] = JS_TRUE;
                            st->sp = sp - 1;
                            return 0;
                        }
                        JSObject *cur = sh->proto;
                        unsigned d = 0;
                        for (; d < 16u && cur != NULL; d++, cur = cur->shape->proto) {
                            if (unlikely(cur->is_exotic))
                                break;
                            if (find_own_property(&pr, cur, atom)) {
                                JS_FreeValue(ctx, sp[-2]);
                                JS_FreeValue(ctx, sp[-1]);
                                sp[-2] = JS_TRUE;
                                st->sp = sp - 1;
                                return 0;
                            }
                        }
                        if (cur == NULL) {
                            (void)tjit_ensure_mega_cache(jrt);
                            tjit_mega_cache_fill(ctx, sh, (uint32_t)atom, NULL, 0);
                            if (rt->property_ic_mega_epoch != 0 &&
                                (((sh->is_hashed & JS_IC_MEGA_CACHED) &&
                                  !(sh->is_hashed & JS_IC_PROTO_WEAK)) ||
                                 (istr_ksh != sh && oproto_ic != NULL &&
                                  oproto_ic->is_prototype))) {
                                ie->shape = istr_ksh;
                                ie->str = str;
                                ie->atom = (uint32_t)atom;
                                ie->slot = TJIT_ISTR_SLOT_UNSET;
                                ie->mega_epoch = rt->property_ic_mega_epoch;
                            }
                            JS_FreeValue(ctx, sp[-2]);
                            JS_FreeValue(ctx, sp[-1]);
                            sp[-2] = JS_FALSE;
                            st->sp = sp - 1;
                            return 0;
                        }
                    }
                }
            }
        }
#endif
        int has_ret = 0;
        if (js_try_has_property_string(ctx, sp[-1], sp[-2], &has_ret)) {
            JS_FreeValue(ctx, sp[-2]);
            JS_FreeValue(ctx, sp[-1]);
            sp[-2] = js_bool(has_ret);
            st->sp = sp - 1;
            return 0;
        }
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    if (js_operator_in(ctx, sp))
        return 1;
    st->sp = sp - 1;
    return 0;
}

static __maybe_unused int tjit_slow_special_object(TJitState *st, int arg)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 2;
    JSValue v;
    switch (arg) {
    case OP_SPECIAL_OBJECT_ARGUMENTS:
        v = js_build_arguments(ctx, st->argc, st->argv);
        break;
    case OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS:
        v = js_build_mapped_arguments(ctx, st->argc, st->argv, st->sf,
                                      min_int(st->argc, st->b->arg_count));
        break;
    case OP_SPECIAL_OBJECT_THIS_FUNC:
        v = JS_DupValue(ctx, st->sf->cur_func);
        break;
    case OP_SPECIAL_OBJECT_NEW_TARGET:
        v = JS_DupValue(ctx, st->new_target);
        break;
    case OP_SPECIAL_OBJECT_HOME_OBJECT: {
        JSObject *p1 = JS_VALUE_GET_OBJ(st->func_obj)->u.func.home_object;
        v = p1 ? JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, p1)) : JS_UNDEFINED;
        break;
    }
    case OP_SPECIAL_OBJECT_VAR_OBJECT:
        v = JS_NewObjectProto(ctx, JS_NULL);
        break;
    case OP_SPECIAL_OBJECT_IMPORT_META:
        v = js_import_meta(ctx);
        break;
    case OP_SPECIAL_OBJECT_NULL_PROTO: {
        JSShape *sh = find_hashed_shape_proto(ctx->rt, NULL);
        if (likely(sh != NULL))
            v = tjit_alloc_object_with_cap(ctx, js_dup_shape(sh), 0);
        else
            v = JS_NewObjectProtoClass(ctx, JS_NULL, JS_CLASS_OBJECT);
        break;
    }
    default:
        return 1;
    }
    if (unlikely(JS_IsException(v)))
        return 1;
    *sp++ = v;
    st->sp = sp;
    return 0;
}

static __maybe_unused int tjit_slow_null_proto(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSShape *sh = find_hashed_shape_proto(ctx->rt, NULL);
    JSValue v = likely(sh != NULL) ? tjit_alloc_object_with_cap(ctx, js_dup_shape(sh), 0)
                                   : JS_NewObjectProtoClass(ctx, JS_NULL, JS_CLASS_OBJECT);
    if (unlikely(JS_IsException(v))) {
        tjit_ensure_leaf_sf_pc(st, 2);
        return 1;
    }
    *st->sp++ = v;
    return 0;
}

static __maybe_unused int tjit_slow_to_propkey2(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (unlikely(JS_IsUndefined(sp[-2]) || JS_IsNull(sp[-2]))) {
        tjit_ensure_leaf_sf_pc(st, 1);
        JS_ThrowTypeError(ctx, "value has no property");
        return 1;
    }
    int tag = JS_VALUE_GET_TAG(sp[-1]);
    if (tag == JS_TAG_INT || tag == JS_TAG_STRING || tag == JS_TAG_SYMBOL)
        return 0;
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue k = JS_ToPropertyKey(ctx, sp[-1]);
    if (unlikely(JS_IsException(k)))
        return 1;
    JS_FreeValue(ctx, sp[-1]);
    sp[-1] = k;
    return 0;
}

static __maybe_unused int tjit_slow_push_atom_value(TJitState *st, uint32_t atom)
{
    JSValue v = JS_AtomToValue(st->ctx, (JSAtom)atom);
    if (unlikely(JS_IsException(v))) {
        tjit_ensure_leaf_sf_pc(st, 5);
        return 1;
    }
    *st->sp++ = v;
    return 0;
}

static __maybe_unused int tjit_slow_push_this(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue val;
    if (st->b->is_strict_mode) {
        val = JS_DupValue(ctx, st->this_obj);
    } else if (JS_IsUndefined(st->this_obj) || JS_IsNull(st->this_obj)) {
        val = JS_DupValue(ctx, ctx->global_obj);
    } else if (JS_VALUE_GET_TAG(st->this_obj) == JS_TAG_OBJECT) {
        val = JS_DupValue(ctx, st->this_obj);
    } else {
        tjit_ensure_leaf_sf_pc(st, 1);
        val = JS_ToObject(ctx, st->this_obj);
        if (unlikely(JS_IsException(val)))
            return 1;
    }
    *st->sp++ = val;
    return 0;
}

static __maybe_unused int tjit_slow_set_name(TJitState *st, uint32_t atom)
{
    st->sf->cur_pc = st->pc + 5;
    int ret = JS_DefineObjectName(st->ctx, st->sp[-1], (JSAtom)atom, JS_PROP_CONFIGURABLE);
    return (ret < 0) ? 1 : 0;
}

/* AF-2: Ultra-light zero-capture closure pool pop (arrow & function expressions!) */
static inline JSObject *tjit_alloc_fast_clos_shell(JSContext *ctx, JSRuntime *rt, TJitRuntime *jrt,
                                                   JSShape *sh, int has_proto)
{
    if (has_proto) {
        if (unlikely(jrt->clos_proto_tmpl_shape != (void *)sh ||
                     jrt->clos_proto_tmpl_ctx != (void *)ctx)) {
            while (jrt->clos_proto_pool_n > 0) {
                JSObject *op = (JSObject *)jrt->clos_proto_pool[--jrt->clos_proto_pool_n];
                TJIT_ASAN_UNPOISON(op, sizeof(JSObject));
                js_free_rt(rt, op->prop);
                js_free_shape(rt, op->shape);
                js_free_rt(rt, op);
            }
            jrt->clos_proto_tmpl_shape = sh;
            jrt->clos_proto_tmpl_ctx = ctx;
        }
        if (likely(jrt->clos_proto_pool_n > 0)) {
            JSObject *p = (JSObject *)jrt->clos_proto_pool[--jrt->clos_proto_pool_n];
            TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
            return p;
        }
    } else {
        if (unlikely(jrt->clos_tmpl_shape != (void *)sh || jrt->clos_tmpl_ctx != (void *)ctx)) {
            while (jrt->clos_pool_n > 0) {
                JSObject *op = (JSObject *)jrt->clos_pool[--jrt->clos_pool_n];
                TJIT_ASAN_UNPOISON(op, sizeof(JSObject));
                js_free_rt(rt, op->prop);
                js_free_shape(rt, op->shape);
                js_free_rt(rt, op);
            }
            jrt->clos_tmpl_shape = sh;
            jrt->clos_tmpl_ctx = ctx;
        }
        if (likely(jrt->clos_pool_n > 0)) {
            JSObject *p = (JSObject *)jrt->clos_pool[--jrt->clos_pool_n];
            TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
            return p;
        }
    }
    const size_t tail_cap = (size_t)TJIT_CLOS_TAIL_CAP * sizeof(JSVarRef *);
    const size_t need_b =
        sizeof(JSObject) + tail_cap + sizeof(JSProperty) * (size_t)sh->prop_size + 128u;
    if (unlikely(rt->malloc_state.malloc_size + need_b > rt->malloc_gc_threshold))
        return NULL;
    JSObject *p = (JSObject *)js_malloc_rt(rt, sizeof(JSObject) + tail_cap);
    if (unlikely(!p))
        return NULL;
    p->prop = (JSProperty *)js_malloc_rt(rt, sizeof(JSProperty) * (size_t)sh->prop_size);
    if (unlikely(!p->prop)) {
        js_free_rt(rt, p);
        return NULL;
    }
    p->shape = js_dup_shape(sh);
    p->class_id = JS_CLASS_BYTECODE_FUNCTION;
    p->is_exotic = 0;
    p->fast_array = 0;
    if (!has_proto && jrt->clos_pool_n == 0 &&
        rt->malloc_state.malloc_size + need_b * 8u <= rt->malloc_gc_threshold) {
        for (uint32_t bi = 0; bi < 7u && jrt->clos_pool_n < TJIT_CLOS_POOL_MAX; bi++) {
            JSObject *bp = (JSObject *)js_malloc_rt(rt, sizeof(JSObject) + tail_cap);
            if (unlikely(!bp))
                break;
            bp->prop = (JSProperty *)js_malloc_rt(rt, sizeof(JSProperty) * (size_t)sh->prop_size);
            if (unlikely(!bp->prop)) {
                js_free_rt(rt, bp);
                break;
            }
            bp->shape = js_dup_shape(sh);
            bp->class_id = JS_CLASS_BYTECODE_FUNCTION;
            bp->is_exotic = 0;
            bp->fast_array = 0;
            bp->u.func.function_bytecode = NULL;
            JS_REF_COUNT(bp) = 0;
            TJIT_ASAN_POISON(bp, sizeof(JSObject));
            jrt->clos_pool[jrt->clos_pool_n++] = bp;
        }
    }
    return p;
}

static __maybe_unused JSObject *tjit_fast_fclosure0(JSContext *ctx, JSFunctionBytecode *cb)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    int has_proto = cb->has_prototype;
    int req_pcnt = has_proto ? 3 : 2;
    JSShape *sh = ctx->closure_template_shapes[has_proto ? 1 : 0];
    JSAtom name = cb->func_name ? cb->func_name : JS_ATOM_empty_string;
    if (likely(jrt && qjs_tjit_pools_allowed(rt) && !rt->malloc_state.malloc_limit &&
               (ctx->closure_template_mode & 5u) == 5u && sh != NULL &&
               sh->prop_count == req_pcnt &&
               JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION]) == JS_TAG_OBJECT &&
               sh->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION]) &&
               !__JS_AtomIsTaggedInt(name) &&
               rt->atom_array[name]->atom_type == JS_ATOM_TYPE_STRING)) {
        JSObject *p = tjit_alloc_fast_clos_shell(ctx, rt, jrt, sh, has_proto);
        if (unlikely(!p))
            return NULL;
        JS_REF_COUNT(p) = 1;
        p->extensible = true;
        p->free_mark = 0;
        p->is_constructor = has_proto ? 1 : 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
        p->first_weak_ref = NULL;
        p->u.func.function_bytecode = cb;
        JS_REF_COUNT(cb)++;
        p->u.func.home_object = NULL;
        p->u.func.var_refs = (JSVarRef **)(p + 1);
        p->prop[0].u.value = js_int32(cb->defined_arg_count);
        JSString *nm_s = rt->atom_array[name];
        JS_REF_COUNT(nm_s)++;
        p->prop[1].u.value = JS_MKPTR(JS_TAG_STRING, nm_s);
        if (has_proto) {
            JS_REF_COUNT(ctx)++;
            p->prop[2].u.init.realm_and_id = (uintptr_t)ctx | JS_AUTOINIT_ID_PROTOTYPE;
            p->prop[2].u.init.opaque = NULL;
        }
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        return p;
    }
    return NULL;
}

static inline int tc_is_pure_nondeopt_arg_push(int op, int *out_delta)
{
    switch (op) {
    case OP_undefined:
    case OP_null:
    case OP_push_false:
    case OP_push_true:
    case OP_push_minus1:
    case OP_push_0:
    case OP_push_1:
    case OP_push_2:
    case OP_push_3:
    case OP_push_4:
    case OP_push_5:
    case OP_push_6:
    case OP_push_7:
    case OP_push_i8:
    case OP_push_i16:
    case OP_push_i32:
    case OP_push_empty_string:
    case OP_push_atom_value:
    case OP_push_const8:
    case OP_push_const:
    case OP_get_loc0:
    case OP_get_loc1:
    case OP_get_loc2:
    case OP_get_loc3:
    case OP_get_loc8:
    case OP_get_loc:
    case OP_get_loc_check:
    case OP_get_arg0:
    case OP_get_arg1:
    case OP_get_arg2:
    case OP_get_arg3:
    case OP_get_arg:
    case OP_get_var_ref0:
    case OP_get_var_ref1:
    case OP_get_var_ref2:
    case OP_get_var_ref3:
    case OP_get_var_ref:
    case OP_get_var_ref_check:
    case OP_get_var:
    case OP_get_var_undef:
        *out_delta = 1;
        return 1;
    case OP_get_loc0_loc1:
        *out_delta = 2;
        return 1;
    case OP_get_field:
        *out_delta = 0;
        return 1;
    default:
        return 0;
    }
}

static __maybe_unused JSObject *tjit_fast_fclosure_refs(JSContext *ctx, TJitState *st,
                                                        JSFunctionBytecode *cb)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    int has_proto = cb->has_prototype;
    int req_pcnt = has_proto ? 3 : 2;
    JSShape *sh = ctx->closure_template_shapes[has_proto ? 1 : 0];
    JSAtom name = cb->func_name ? cb->func_name : JS_ATOM_empty_string;
    if (likely(jrt && qjs_tjit_pools_allowed(rt) && !rt->malloc_state.malloc_limit &&
               (ctx->closure_template_mode & 5u) == 5u && sh != NULL &&
               sh->prop_count == req_pcnt &&
               JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION]) == JS_TAG_OBJECT &&
               sh->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION]) &&
               !__JS_AtomIsTaggedInt(name) &&
               rt->atom_array[name]->atom_type == JS_ATOM_TYPE_STRING)) {
        int cvc = cb->closure_var_count;
        JSStackFrame *sf = st->sf;
        uint32_t need_vrefs = 0;
        uint16_t vri_cache[TJIT_CLOS_TAIL_CAP];
        for (int i = 0; i < cvc; i++) {
            uint8_t ct = cb->closure_var[i].closure_type;
            if (ct == JS_CLOSURE_LOCAL || ct == JS_CLOSURE_ARG) {
                if (unlikely(!sf)) {
                    tjit_lazy_init_leaf_sf(st);
                    sf = st->sf;
                }
                if (unlikely(!sf || sf->cur_gc_obj || !sf->var_refs || !st->b || !st->b->vardefs))
                    return NULL;
                bool is_arg = (ct == JS_CLOSURE_ARG);
                JSVarDef *vd = is_arg
                                   ? &st->b->vardefs[cb->closure_var[i].var_idx]
                                   : &st->b->vardefs[st->b->arg_count + cb->closure_var[i].var_idx];
                if (unlikely(!vd->is_captured))
                    return NULL;
                vri_cache[i] = (uint16_t)vd->var_ref_idx;
                if (!sf->var_refs[vri_cache[i]])
                    need_vrefs++;
            } else {
                vri_cache[i] = 0;
            }
        }
        if (unlikely(jrt->vref_pool_n < need_vrefs)) {
            uint32_t tgt_vr = need_vrefs + 15u;
            if (tgt_vr > TJIT_VREF_POOL_MAX)
                tgt_vr = TJIT_VREF_POOL_MAX;
            while (jrt->vref_pool_n < tgt_vr) {
                size_t pad_b = (jrt->vref_pool_n < need_vrefs) ? 512u : 2048u;
                if (unlikely(jrt->vref_pool_n >= TJIT_VREF_POOL_MAX ||
                             rt->malloc_state.malloc_size + pad_b > rt->malloc_gc_threshold))
                    break;
                JSVarRef *nvr = (JSVarRef *)js_malloc_rt(rt, sizeof(JSVarRef));
                if (unlikely(!nvr))
                    break;
                TJIT_ASAN_POISON(nvr, sizeof(JSVarRef));
                jrt->vref_pool[jrt->vref_pool_n++] = nvr;
            }
            if (unlikely(jrt->vref_pool_n < need_vrefs))
                return NULL;
        }
        JSObject *p = tjit_alloc_fast_clos_shell(ctx, rt, jrt, sh, has_proto);
        if (unlikely(!p))
            return NULL;
        JS_REF_COUNT(p) = 1;
        p->extensible = true;
        p->free_mark = 0;
        p->is_constructor = has_proto ? 1 : 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
        p->first_weak_ref = NULL;
        p->u.func.function_bytecode = cb;
        JS_REF_COUNT(cb)++;
        p->u.func.home_object = NULL;
        JSVarRef **var_refs = (JSVarRef **)(p + 1);
        p->u.func.var_refs = var_refs;
        p->prop[0].u.value = js_int32(cb->defined_arg_count);
        JSString *nm_s = rt->atom_array[name];
        JS_REF_COUNT(nm_s)++;
        p->prop[1].u.value = JS_MKPTR(JS_TAG_STRING, nm_s);
        if (has_proto) {
            JS_REF_COUNT(ctx)++;
            p->prop[2].u.init.realm_and_id = (uintptr_t)ctx | JS_AUTOINIT_ID_PROTOTYPE;
            p->prop[2].u.init.opaque = NULL;
        }
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        JSVarRef **src_vrefs = st->var_refs;
        for (int i = 0; i < cvc; i++) {
            JSClosureVar *cv = &cb->closure_var[i];
            JSVarRef *vr;
            if (cv->closure_type == JS_CLOSURE_REF || cv->closure_type == JS_CLOSURE_GLOBAL_REF) {
                vr = src_vrefs[cv->var_idx];
                JS_REF_COUNT(vr)++;
            } else {
                bool is_arg = (cv->closure_type == JS_CLOSURE_ARG);
                int vri = (int)vri_cache[i];
                vr = sf->var_refs[vri];
                if (vr) {
                    JS_REF_COUNT(vr)++;
                } else {
                    vr = (JSVarRef *)jrt->vref_pool[--jrt->vref_pool_n];
                    TJIT_ASAN_UNPOISON(vr, sizeof(JSVarRef));
                    JS_REF_COUNT(vr) = 1;
                    vr->is_detached = false;
                    vr->is_lexical = false;
                    vr->is_const = false;
                    vr->is_coro = false;
                    vr->var_ref_idx = vri;
                    vr->stack_frame = sf;
                    vr->pvalue = is_arg ? &sf->arg_buf[cv->var_idx] : &sf->var_buf[cv->var_idx];
                    sf->var_refs[vri] = vr;
                }
            }
            var_refs[i] = vr;
        }
        return p;
    }
    return NULL;
}

static __maybe_unused TJitClosSite *
tjit_alloc_clos_site(TJitRuntime *jrt, const JSFunctionBytecode *b, JSFunctionBytecode *ccb)
{
    if (!jrt || !b || !ccb || !tc_can_fast_fclosure_refs(ccb) ||
        ccb->closure_var_count > (int)TJIT_CLOS_SITE_MAX_CAPS)
        return NULL;
    JSRuntime *rt = (JSRuntime *)jrt->owner_rt;
    if (!rt)
        return NULL;
    JSAtom name = ccb->func_name ? ccb->func_name : JS_ATOM_empty_string;
    if (__JS_AtomIsTaggedInt(name) || (uint32_t)name >= (uint32_t)rt->atom_size)
        return NULL;
    JSAtomStruct *nm_s = rt->atom_array[name];
    if (!nm_s || atom_is_free(nm_s) || nm_s->atom_type != JS_ATOM_TYPE_STRING)
        return NULL;

    TJitClosSiteChunk *ch = (TJitClosSiteChunk *)jrt->clos_site_chunks;
    if (ch) {
        for (uint32_t i = 0; i < ch->used; i++) {
            TJitClosSite *ex = &ch->sites[i];
            if (ex->owner_b == (void *)b && ex->ccb == (void *)ccb)
                return ex;
        }
    }

    TJitClosCapOp tmp_caps[TJIT_CLOS_SITE_MAX_CAPS];
    uint8_t need_sf = 0;
    int cvc = ccb->closure_var_count;
    for (int i = 0; i < cvc; i++) {
        const JSClosureVar *cv = &ccb->closure_var[i];
        uint8_t ct = cv->closure_type;
        if (ct == JS_CLOSURE_REF || ct == JS_CLOSURE_GLOBAL_REF) {
            if ((int)cv->var_idx >= b->closure_var_count)
                return NULL;
            tmp_caps[i].kind = 0;
            tmp_caps[i].pad = 0;
            tmp_caps[i].src_idx = cv->var_idx;
            tmp_caps[i].vri = 0;
            tmp_caps[i].pad2 = 0;
        } else if (ct == JS_CLOSURE_LOCAL || ct == JS_CLOSURE_ARG) {
            if (!b->vardefs)
                return NULL;
            int vd_idx =
                (ct == JS_CLOSURE_ARG) ? (int)cv->var_idx : (b->arg_count + (int)cv->var_idx);
            if (vd_idx < 0 || vd_idx >= b->arg_count + b->var_count)
                return NULL;
            const JSVarDef *vd = &b->vardefs[vd_idx];
            if (!vd->is_captured || (int)vd->var_ref_idx >= b->var_ref_count)
                return NULL;
            tmp_caps[i].kind = (ct == JS_CLOSURE_ARG) ? 2 : 1;
            tmp_caps[i].pad = 0;
            tmp_caps[i].src_idx = cv->var_idx;
            tmp_caps[i].vri = (uint16_t)vd->var_ref_idx;
            tmp_caps[i].pad2 = 0;
            need_sf = 1;
        } else {
            return NULL;
        }
    }

    if (!ch || ch->used >= TJIT_CLOS_SITE_CHUNK_CAP) {
        TJitClosSiteChunk *nch = (TJitClosSiteChunk *)calloc(1u, sizeof(TJitClosSiteChunk));
        if (!nch)
            return NULL;
        nch->next = ch;
        jrt->clos_site_chunks = nch;
        ch = nch;
    }
    TJitClosSite *s = &ch->sites[ch->used++];
    s->owner_b = (void *)b;
    s->ccb = ccb;
    s->nm_s = nm_s;
    s->def_argc = ccb->defined_arg_count;
    s->has_proto = ccb->has_prototype ? 1u : 0u;
    s->cvc = (uint8_t)cvc;
    s->need_sf = need_sf;
    s->pad = 0;
    if (cvc > 0)
        memcpy(s->caps, tmp_caps, (size_t)cvc * sizeof(TJitClosCapOp));
    return s;
}

static __maybe_unused JSObject *tjit_fast_fclosure_site_cold(JSContext *ctx, TJitState *st,
                                                             const TJitClosSite *site)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    int has_proto = site->has_proto;
    int req_pcnt = has_proto ? 3 : 2;
    JSShape *sh = ctx->closure_template_shapes[has_proto];
    if (unlikely(!jrt || !qjs_tjit_pools_allowed(rt) || rt->malloc_state.malloc_limit != 0 ||
                 (ctx->closure_template_mode & 5u) != 5u || !sh || sh->prop_count != req_pcnt ||
                 JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION]) != JS_TAG_OBJECT ||
                 sh->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION])))
        return NULL;

    uint32_t cvc = site->cvc;
    JSStackFrame *sf = st->sf;
    uint32_t need_vrefs = 0;
    if (site->need_sf) {
        if (unlikely(!sf)) {
            tjit_lazy_init_leaf_sf(st);
            sf = st->sf;
        }
        if (unlikely(!sf || sf->cur_gc_obj || !sf->var_refs))
            return NULL;
        for (uint32_t i = 0; i < cvc; i++) {
            if (site->caps[i].kind != 0 && !sf->var_refs[site->caps[i].vri])
                need_vrefs++;
        }
        if (unlikely(jrt->vref_pool_n < need_vrefs)) {
            uint32_t tgt_vr = need_vrefs + 15u;
            if (tgt_vr > TJIT_VREF_POOL_MAX)
                tgt_vr = TJIT_VREF_POOL_MAX;
            while (jrt->vref_pool_n < tgt_vr) {
                size_t pad_b = (jrt->vref_pool_n < need_vrefs) ? 512u : 2048u;
                if (unlikely(jrt->vref_pool_n >= TJIT_VREF_POOL_MAX ||
                             rt->malloc_state.malloc_size + pad_b > rt->malloc_gc_threshold))
                    break;
                JSVarRef *nvr = (JSVarRef *)js_malloc_rt(rt, sizeof(JSVarRef));
                if (unlikely(!nvr))
                    break;
                TJIT_ASAN_POISON(nvr, sizeof(JSVarRef));
                jrt->vref_pool[jrt->vref_pool_n++] = nvr;
            }
            if (unlikely(jrt->vref_pool_n < need_vrefs))
                return NULL;
        }
    }

    JSObject *p = tjit_alloc_fast_clos_shell(ctx, rt, jrt, sh, has_proto);
    if (unlikely(!p))
        return NULL;
    JSFunctionBytecode *cb = (JSFunctionBytecode *)site->ccb;
    JSString *nm_s = (JSString *)site->nm_s;
    JS_REF_COUNT(p) = 1;
    p->extensible = true;
    p->free_mark = 0;
    p->is_constructor = has_proto;
    p->is_uncatchable_error = 0;
    p->tmp_mark = 0;
    p->is_HTMLDDA = 0;
    p->is_prototype = 0;
    p->turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
    p->first_weak_ref = NULL;
    p->u.func.function_bytecode = cb;
    JS_REF_COUNT(cb)++;
    p->u.func.home_object = NULL;
    JSVarRef **var_refs = (JSVarRef **)(p + 1);
    p->u.func.var_refs = var_refs;
    p->prop[0].u.value = js_int32(site->def_argc);
    JS_REF_COUNT(nm_s)++;
    p->prop[1].u.value = JS_MKPTR(JS_TAG_STRING, nm_s);
    if (has_proto) {
        JS_REF_COUNT(ctx)++;
        p->prop[2].u.init.realm_and_id = (uintptr_t)ctx | JS_AUTOINIT_ID_PROTOTYPE;
        p->prop[2].u.init.opaque = NULL;
    }
    add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);

    JSVarRef **src_vrefs = st->var_refs;
    for (uint32_t i = 0; i < cvc; i++) {
        const TJitClosCapOp *op = &site->caps[i];
        JSVarRef *vr;
        if (op->kind == 0) {
            vr = src_vrefs[op->src_idx];
            JS_REF_COUNT(vr)++;
        } else {
            uint16_t vri = op->vri;
            vr = sf->var_refs[vri];
            if (vr) {
                JS_REF_COUNT(vr)++;
            } else {
                vr = (JSVarRef *)jrt->vref_pool[--jrt->vref_pool_n];
                TJIT_ASAN_UNPOISON(vr, sizeof(JSVarRef));
                JS_REF_COUNT(vr) = 1;
                vr->is_detached = false;
                vr->is_lexical = false;
                vr->is_const = false;
                vr->is_coro = false;
                vr->var_ref_idx = vri;
                vr->stack_frame = sf;
                vr->pvalue =
                    (op->kind == 2) ? &sf->arg_buf[op->src_idx] : &sf->var_buf[op->src_idx];
                sf->var_refs[vri] = vr;
            }
        }
        var_refs[i] = vr;
    }
    return p;
}

static __maybe_unused int tjit_slow_fclosure(TJitState *st, uint32_t idx)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSValue bval = st->b->cpool[idx];
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit &&
               JS_VALUE_GET_TAG(bval) == JS_TAG_FUNCTION_BYTECODE)) {
        JSFunctionBytecode *cb = (JSFunctionBytecode *)JS_VALUE_GET_PTR(bval);
        JSAtom name = cb->func_name ? cb->func_name : JS_ATOM_empty_string;
        int has_proto = cb->has_prototype;
        int req_pcnt = has_proto ? 3 : 2;
        JSShape *sh = ctx->closure_template_shapes[has_proto ? 1 : 0];
        JSValue fproto = ctx->class_proto[JS_CLASS_BYTECODE_FUNCTION];
        if (likely((ctx->closure_template_mode & 5u) == 5u && cb->func_kind == JS_FUNC_NORMAL &&
                   cb->closure_var_count <= (int)TJIT_CLOS_TAIL_CAP && sh != NULL &&
                   sh->prop_count == req_pcnt && JS_VALUE_GET_TAG(fproto) == JS_TAG_OBJECT &&
                   sh->proto == JS_VALUE_GET_OBJ(fproto) && !__JS_AtomIsTaggedInt(name) &&
                   rt->atom_array[name]->atom_type == JS_ATOM_TYPE_STRING)) {
            if (has_proto) {
                if (unlikely(jrt->clos_proto_tmpl_shape != (void *)sh ||
                             jrt->clos_proto_tmpl_ctx != (void *)ctx)) {
                    while (jrt->clos_proto_pool_n > 0) {
                        JSObject *op = (JSObject *)jrt->clos_proto_pool[--jrt->clos_proto_pool_n];
                        TJIT_ASAN_UNPOISON(op, sizeof(JSObject));
                        js_free_rt(rt, op->prop);
                        js_free_shape(rt, op->shape);
                        js_free_rt(rt, op);
                    }
                    jrt->clos_proto_tmpl_shape = sh;
                    jrt->clos_proto_tmpl_ctx = ctx;
                }
            } else {
                if (unlikely(jrt->clos_tmpl_shape != (void *)sh ||
                             jrt->clos_tmpl_ctx != (void *)ctx)) {
                    while (jrt->clos_pool_n > 0) {
                        JSObject *op = (JSObject *)jrt->clos_pool[--jrt->clos_pool_n];
                        TJIT_ASAN_UNPOISON(op, sizeof(JSObject));
                        js_free_rt(rt, op->prop);
                        js_free_shape(rt, op->shape);
                        js_free_rt(rt, op);
                    }
                    jrt->clos_tmpl_shape = sh;
                    jrt->clos_tmpl_ctx = ctx;
                }
            }
            JSObject *p = NULL;
            if (has_proto && likely(jrt->clos_proto_pool_n > 0)) {
                p = (JSObject *)jrt->clos_proto_pool[--jrt->clos_proto_pool_n];
                TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
            } else if (!has_proto && likely(jrt->clos_pool_n > 0)) {
                p = (JSObject *)jrt->clos_pool[--jrt->clos_pool_n];
                TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
            } else {
                const size_t tail_cap = (size_t)TJIT_CLOS_TAIL_CAP * sizeof(JSVarRef *);
                js_trigger_gc(rt, sizeof(JSObject) + tail_cap);
                p = (JSObject *)js_malloc(ctx, sizeof(JSObject) + tail_cap);
                if (unlikely(!p))
                    goto fallback_clos;
                p->prop = (JSProperty *)js_malloc(ctx, sizeof(JSProperty) * sh->prop_size);
                if (unlikely(!p->prop)) {
                    js_free(ctx, p);
                    goto fallback_clos;
                }
                p->shape = js_dup_shape(sh);
                p->class_id = JS_CLASS_BYTECODE_FUNCTION;
                p->is_exotic = 0;
                p->fast_array = 0;
            }
            JS_REF_COUNT(p) = 1;
            p->extensible = true;
            p->free_mark = 0;
            p->is_constructor = has_proto ? 1 : 0;
            p->is_uncatchable_error = 0;
            p->tmp_mark = 0;
            p->is_HTMLDDA = 0;
            p->is_prototype = 0;
            p->turbo_obj_flags = TJIT_TURBO_FAST_CLOS;
            p->first_weak_ref = NULL;
            p->u.func.function_bytecode = cb;
            JS_REF_COUNT(cb)++;
            p->u.func.home_object = NULL;
            JSVarRef **var_refs = (JSVarRef **)(p + 1);
            p->u.func.var_refs = var_refs;
            p->prop[0].u.value = js_int32(cb->defined_arg_count);
            JSString *nm_s = rt->atom_array[name];
            JS_REF_COUNT(nm_s)++;
            p->prop[1].u.value = JS_MKPTR(JS_TAG_STRING, nm_s);
            if (has_proto) {
                JS_REF_COUNT(ctx)++;
                p->prop[2].u.init.realm_and_id = (uintptr_t)ctx | JS_AUTOINIT_ID_PROTOTYPE;
                p->prop[2].u.init.opaque = NULL;
            }
            add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);

            JSStackFrame *sf = st->sf;
            int cvc = cb->closure_var_count;
            for (int i = 0; i < cvc; i++) {
                JSClosureVar *cv = &cb->closure_var[i];
                JSVarRef *vr = NULL;
                if (cv->closure_type == JS_CLOSURE_REF ||
                    cv->closure_type == JS_CLOSURE_GLOBAL_REF) {
                    vr = st->var_refs[cv->var_idx];
                    JS_REF_COUNT(vr)++;
                } else {
                    if (unlikely(!sf)) {
                        tjit_lazy_init_leaf_sf(st);
                        sf = st->sf;
                    }
                    bool is_arg = (cv->closure_type == JS_CLOSURE_ARG);
                    JSVarDef *vd = st->b->vardefs
                                       ? (is_arg ? &st->b->vardefs[cv->var_idx]
                                                 : &st->b->vardefs[st->b->arg_count + cv->var_idx])
                                       : NULL;
                    if (likely(vd && vd->is_captured && !sf->cur_gc_obj)) {
                        int vri = vd->var_ref_idx;
                        vr = sf->var_refs[vri];
                        if (vr) {
                            JS_REF_COUNT(vr)++;
                        } else {
                            if (jrt->vref_pool_n > 0) {
                                vr = (JSVarRef *)jrt->vref_pool[--jrt->vref_pool_n];
                                TJIT_ASAN_UNPOISON(vr, sizeof(JSVarRef));
                            } else {
                                vr = (JSVarRef *)js_malloc(ctx, sizeof(JSVarRef));
                            }
                            if (unlikely(!vr)) {
                                for (int k = i; k < cvc; k++)
                                    var_refs[k] = NULL;
                                p->turbo_obj_flags = 64u;
                                JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, p));
                                st->sf->cur_pc = st->pc;
                                return 1;
                            }
                            JS_REF_COUNT(vr) = 1;
                            vr->is_detached = false;
                            vr->is_lexical = false;
                            vr->is_const = false;
                            vr->is_coro = false;
                            vr->var_ref_idx = vri;
                            vr->stack_frame = sf;
                            vr->pvalue =
                                is_arg ? &sf->arg_buf[cv->var_idx] : &sf->var_buf[cv->var_idx];
                            sf->var_refs[vri] = vr;
                        }
                    } else {
                        vr = get_var_ref(ctx, sf, cv->var_idx, is_arg);
                        if (unlikely(!vr)) {
                            for (int k = i; k < cvc; k++)
                                var_refs[k] = NULL;
                            p->turbo_obj_flags = 64u;
                            JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, p));
                            st->sf->cur_pc = st->pc;
                            return 1;
                        }
                    }
                }
                var_refs[i] = vr;
            }
            *st->sp++ = JS_MKPTR(JS_TAG_OBJECT, p);
            return 0;
        }
    }
fallback_clos:
    if (unlikely(!st->sf))
        tjit_lazy_init_leaf_sf(st);
    st->sf->cur_pc = st->pc;
    JSValue bfunc = JS_DupValue(ctx, bval);
    JSValue v = js_closure(ctx, bfunc, st->var_refs, st->sf);
    if (unlikely(JS_IsException(v)))
        return 1;
    *st->sp++ = v;
    return 0;
}

static __maybe_unused int tjit_slow_loc_check(TJitState *st, int idx, int mode)
{
    JSContext *ctx = st->ctx;
    if (mode == 0) { /* get_loc_check */
        if (unlikely(JS_IsUninitialized(st->var_buf[idx]))) {
            tjit_ensure_leaf_sf_pc(st, 3);
            JS_ThrowReferenceErrorUninitialized2(tjit_state_caller_ctx(st), st->b, idx, false);
            return 1;
        }
        *st->sp++ = JS_DupValue(ctx, st->var_buf[idx]);
        return 0;
    } else if (mode == 1) { /* put_loc_check */
        if (unlikely(JS_IsUninitialized(st->var_buf[idx]))) {
            tjit_ensure_leaf_sf_pc(st, 3);
            JS_ThrowReferenceErrorUninitialized2(tjit_state_caller_ctx(st), st->b, idx, false);
            return 1;
        }
        JS_FreeValue(ctx, st->var_buf[idx]);
        st->var_buf[idx] = *--st->sp;
        return 0;
    } else { /* put_loc_check_init */
        if (unlikely(!JS_IsUninitialized(st->var_buf[idx]))) {
            tjit_ensure_leaf_sf_pc(st, 3);
            JS_ThrowReferenceError(tjit_state_caller_ctx(st),
                                   "'this' can be initialized only once");
            return 1;
        }
        st->var_buf[idx] = *--st->sp;
        return 0;
    }
}

static __maybe_unused int tjit_slow_var_ref_tdz(TJitState *st, int idx)
{
    st->sf->cur_pc = st->pc + 3;
    JS_ThrowReferenceErrorUninitialized2(st->ctx, st->b, idx, true);
    return 1;
}

static __maybe_unused int tjit_slow_to_object(TJitState *st)
{
    JSContext *ctx = st->ctx;
    if (JS_VALUE_GET_TAG(st->sp[-1]) == JS_TAG_OBJECT)
        return 0;
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue ret = JS_ToObject(ctx, st->sp[-1]);
    if (unlikely(JS_IsException(ret)))
        return 1;
    JS_FreeValue(ctx, st->sp[-1]);
    st->sp[-1] = ret;
    return 0;
}

static __maybe_unused int tjit_slow_to_propkey(TJitState *st)
{
    JSContext *ctx = st->ctx;
    int tag = JS_VALUE_GET_TAG(st->sp[-1]);
    if (tag == JS_TAG_INT || tag == JS_TAG_STRING || tag == JS_TAG_SYMBOL)
        return 0;
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue ret = JS_ToPropertyKey(ctx, st->sp[-1]);
    if (unlikely(JS_IsException(ret)))
        return 1;
    JS_FreeValue(ctx, st->sp[-1]);
    st->sp[-1] = ret;
    return 0;
}

static __maybe_unused int tjit_slow_check_ctor(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    JS_ThrowTypeError(st->ctx, "class constructors must be invoked with 'new'");
    return 1;
}

static __maybe_unused int tjit_slow_init_ctor(TJitState *st)
{
    JSContext *ctx = st->ctx;
    st->sf->cur_pc = st->pc + 1;
    if (unlikely(JS_IsUndefined(st->new_target))) {
        JS_ThrowTypeError(ctx, "class constructors must be invoked with 'new'");
        return 1;
    }
    JSValue super = JS_GetPrototype(ctx, st->func_obj);
    if (unlikely(JS_IsException(super)))
        return 1;
    JSValue ret = JS_CallConstructor2(ctx, super, st->new_target, st->argc, st->argv);
    JS_FreeValue(ctx, super);
    if (unlikely(JS_IsException(ret)))
        return 1;
    *st->sp++ = ret;
    return 0;
}

static __maybe_unused int tjit_slow_rest(TJitState *st, int first)
{
    JSContext *ctx = st->ctx;
    st->sf->cur_pc = st->pc + 3;
    int argc = st->argc;
    int i = first < argc ? first : argc;
    int n = argc - i;
    JSValue arr = js_create_array(ctx, n, n ? &st->argv[i] : NULL);
    if (unlikely(JS_IsException(arr)))
        return 1;
    *st->sp++ = arr;
    return 0;
}

static __maybe_unused int tjit_slow_get_super(TJitState *st)
{
    JSContext *ctx = st->ctx;
    st->sf->cur_pc = st->pc + 1;
    JSValue proto = JS_GetPrototype(ctx, st->sp[-1]);
    if (unlikely(JS_IsException(proto)))
        return 1;
    JS_FreeValue(ctx, st->sp[-1]);
    st->sp[-1] = proto;
    return 0;
}

static __maybe_unused int tjit_slow_get_super_value(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 1;
    JSAtom atom = JS_ValueToAtom(ctx, sp[-1]);
    if (unlikely(atom == JS_ATOM_NULL))
        return 1;
    JSValue val = JS_GetPropertyInternal(ctx, sp[-2], atom, sp[-3], false);
    JS_FreeAtom(ctx, atom);
    if (unlikely(JS_IsException(val)))
        return 1;
    JS_FreeValue(ctx, sp[-1]);
    JS_FreeValue(ctx, sp[-2]);
    JS_FreeValue(ctx, sp[-3]);
    sp[-3] = val;
    st->sp = sp - 2;
    return 0;
}

static __maybe_unused int tjit_slow_check_ctor_ret(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    JS_ThrowTypeError(tjit_state_caller_ctx(st),
                      "derived class constructor must return an object or undefined");
    return 1;
}

static inline int tjit_is_intact_std_generator_obj(JSContext *ctx, TJitRuntime *jrt, JSObject *mo);

static __attribute__((noinline)) int tjit_drain_intact_gen_to_fast_array(JSContext *ctx,
                                                                         JSValueConst gen_val,
                                                                         JSValue arr_val,
                                                                         uint32_t *p_pos)
{
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    uint32_t pos = *p_pos;
    JSValue tmp_sp[4];
    tmp_sp[0] = JS_UNDEFINED;
    tmp_sp[1] = JS_FALSE;
    tmp_sp[2] = JS_DupValue(ctx, gen_val);
    tmp_sp[3] = JS_MKPTR(JS_TAG_OBJECT, jrt->gen_iter_next_obj);
    for (;;) {
        JSValue yv;
        int gres = tjit_for_of_next_gen_direct(ctx, tmp_sp, 2);
        if (likely(gres == 0)) {
            if (JS_VALUE_GET_BOOL(tmp_sp[1]))
                break;
            yv = tmp_sp[0];
        } else if (unlikely(gres < 0)) {
            return -1;
        } else {
            JSValueConst arg0 = JS_UNDEFINED;
            int done = 1;
            JSValue val = js_generator_next(ctx, tmp_sp[2], 0, &arg0, &done, 0);
            if (unlikely(JS_IsException(val))) {
                tjit_dec_or_free_val(ctx, tmp_sp[2]);
                return -1;
            }
            if (unlikely(done == 2)) {
                if (unlikely(JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT)) {
                    JS_FreeValue(ctx, val);
                    tjit_dec_or_free_val(ctx, tmp_sp[2]);
                    JS_ThrowTypeError(ctx, "iterator must return an object");
                    return -1;
                }
                JSObject *yp = JS_VALUE_GET_OBJ(val);
                QJSFastValuePools *fp = ctx->rt->fast_pools;
                if (likely(fp && fp->iter_result_shape && yp->shape == fp->iter_result_shape &&
                           !yp->is_exotic &&
                           JS_VALUE_GET_TAG(yp->prop[1].u.value) == JS_TAG_BOOL)) {
                    done = JS_VALUE_GET_BOOL(yp->prop[1].u.value);
                    JSValue nv = done ? JS_UNDEFINED : JS_DupValue(ctx, yp->prop[0].u.value);
                    tjit_dec_or_free_val(ctx, val);
                    val = nv;
                } else {
                    JSValue dv = JS_GetProperty(ctx, val, JS_ATOM_done);
                    if (unlikely(JS_IsException(dv))) {
                        JS_FreeValue(ctx, val);
                        tjit_dec_or_free_val(ctx, tmp_sp[2]);
                        return -1;
                    }
                    done = JS_ToBoolFree(ctx, dv);
                    JSValue nv = done ? JS_UNDEFINED : JS_GetProperty(ctx, val, JS_ATOM_value);
                    JS_FreeValue(ctx, val);
                    if (unlikely(JS_IsException(nv))) {
                        tjit_dec_or_free_val(ctx, tmp_sp[2]);
                        return -1;
                    }
                    val = nv;
                }
            }
            if (done) {
                tjit_dec_or_free_val(ctx, val);
                tjit_dec_or_free_val(ctx, tmp_sp[2]);
                break;
            }
            yv = val;
        }
        JSObject *ao = JS_VALUE_GET_OBJ(arr_val);
        if (likely(ao->fast_array && ao->extensible && ao->u.array.count == pos &&
                   pos < (uint32_t)INT32_MAX)) {
            if (unlikely(pos >= (uint32_t)ao->u.array.u1.size)) {
                if (unlikely(expand_fast_array(ctx, ao, pos + 1u) < 0)) {
                    JS_FreeValue(ctx, yv);
                    tjit_dec_or_free_val(ctx, tmp_sp[2]);
                    JS_IteratorClose(ctx, gen_val, true);
                    return -1;
                }
            }
            ao->u.array.u.values[pos++] = yv;
            ao->u.array.count = pos;
            ao->prop[0].u.value = js_int32((int32_t)pos);
        } else {
            if (unlikely(JS_DefinePropertyValueUint32(ctx, arr_val, pos, yv,
                                                      JS_PROP_C_W_E | JS_PROP_THROW) < 0)) {
                tjit_dec_or_free_val(ctx, tmp_sp[2]);
                JS_IteratorClose(ctx, gen_val, true);
                return -1;
            }
            pos++;
        }
    }
    *p_pos = pos;
    return 0;
}

static __maybe_unused int tjit_try_fast_array_from_iter(JSContext *ctx, JSValueConst this_val,
                                                        int argc, JSValueConst *argv, JSValue *pret)
{
    if (argc < 1 || (argc >= 2 && !JS_IsUndefined(argv[1])))
        return -1;
    if (JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT ||
        JS_VALUE_GET_TAG(ctx->array_ctor) != JS_TAG_OBJECT ||
        JS_VALUE_GET_OBJ(this_val) != JS_VALUE_GET_OBJ(ctx->array_ctor))
        return -1;
    JSValueConst items = argv[0];
    if (JS_VALUE_GET_TAG(items) != JS_TAG_OBJECT || !ctx->array_shape)
        return -1;
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (unlikely(!jrt || ctx->interrupt_counter <= 1))
        return -1;
    JSObject *so = JS_VALUE_GET_OBJ(items);
    if (so->class_id == JS_CLASS_GENERATOR) {
        if (!tjit_is_intact_std_generator_obj(ctx, jrt, so))
            return -1;
        JSValue r = JS_NewArray(ctx);
        if (unlikely(JS_IsException(r)))
            return 1;
        uint32_t pos = 0;
        if (unlikely(tjit_drain_intact_gen_to_fast_array(ctx, items, r, &pos) < 0)) {
            JS_FreeValue(ctx, r);
            return 1;
        }
        *pret = r;
        return 0;
    }
    if (so->class_id == JS_CLASS_ARRAY && so->fast_array &&
        (so->shape->prop_count == 1 || so->shape == ctx->regexp_result_shape) &&
        JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) &&
        so->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
        JS_VALUE_GET_TAG(so->prop[0].u.value) == JS_TAG_INT &&
        JS_VALUE_GET_INT(so->prop[0].u.value) == (int32_t)so->u.array.count &&
        tjit_array_iter_intact(ctx, jrt)) {
        uint32_t cnt = so->u.array.count;
        JSValue r = JS_NewArray(ctx);
        if (unlikely(JS_IsException(r)))
            return 1;
        if (cnt > 0) {
            JSObject *ro = JS_VALUE_GET_OBJ(r);
            if (unlikely(!ro->fast_array || expand_fast_array(ctx, ro, cnt) < 0)) {
                JS_FreeValue(ctx, r);
                return -1;
            }
            JSValue *dst = ro->u.array.u.values;
            JSValue *src = so->u.array.u.values;
            for (uint32_t i = 0; i < cnt; i++)
                dst[i] = JS_DupValue(ctx, src[i]);
            ro->u.array.count = cnt;
            ro->prop[0].u.value = js_int32((int32_t)cnt);
        }
        *pret = r;
        return 0;
    }
    return -1;
}

static __maybe_unused int tjit_slow_append(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 1;
    if (JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[-3]) == JS_TAG_OBJECT &&
        JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_INT) {
        JSObject *go = JS_VALUE_GET_OBJ(sp[-1]);
        int32_t pos_i = JS_VALUE_GET_INT(sp[-2]);
        if (go->class_id == JS_CLASS_GENERATOR && pos_i >= 0 && ctx->interrupt_counter > 1) {
            JSObject *ao = JS_VALUE_GET_OBJ(sp[-3]);
            TJitRuntime *jrt = ctx->rt->tjit_rt;
            if (likely(jrt && ao->class_id == JS_CLASS_ARRAY && ao->fast_array && ao->extensible &&
                       ao->shape == ctx->array_shape && ao->u.array.count == (uint32_t)pos_i &&
                       JS_VALUE_GET_TAG(ao->prop[0].u.value) == JS_TAG_INT &&
                       JS_VALUE_GET_INT(ao->prop[0].u.value) == pos_i &&
                       tjit_is_intact_std_generator_obj(ctx, jrt, go))) {
                uint32_t pos = (uint32_t)pos_i;
                if (unlikely(tjit_drain_intact_gen_to_fast_array(ctx, sp[-1], sp[-3], &pos) < 0))
                    return 1;
                sp[-2] = js_int32((int32_t)pos);
                tjit_dec_or_free_val(ctx, *--st->sp);
                return 0;
            }
        }
    }
    if (unlikely(js_append_enumerate(ctx, sp)))
        return 1;
    JS_FreeValue(ctx, *--st->sp);
    return 0;
}

static __maybe_unused int tjit_slow_apply(TJitState *st, int magic)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 3;
    JSValue func_val = sp[-3];
    JSValue this_arg = sp[-2];
    JSValue arr_arg = sp[-1];
    JSValue ret = JS_UNDEFINED;
    if (magic == 0 && JS_VALUE_GET_TAG(func_val) == JS_TAG_OBJECT &&
        JS_VALUE_GET_TAG(arr_arg) == JS_TAG_OBJECT) {
        JSObject *arr = JS_VALUE_GET_OBJ(arr_arg);
        if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array && arr->u.array.count <= 16 &&
                   JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT &&
                   JS_VALUE_GET_INT(arr->prop[0].u.value) == (int32_t)arr->u.array.count)) {
            uint32_t cnt = arr->u.array.count;
            JSValue tmp_argv[16];
            JSValue *vals = arr->u.array.u.values;
            for (uint32_t i = 0; i < cnt; i++)
                tmp_argv[i] = JS_DupValue(ctx, vals[i]);
            int drc = tjit_direct_call_js(ctx, func_val, this_arg, (int)cnt, tmp_argv, &ret);
            if (drc < 0)
                drc = tjit_direct_call_cfunc(ctx, func_val, this_arg, (int)cnt, tmp_argv, &ret);
            for (uint32_t i = 0; i < cnt; i++) {
                if (JS_VALUE_HAS_REF_COUNT(tmp_argv[i]))
                    JS_FreeValue(ctx, tmp_argv[i]);
            }
            if (drc == 0) {
                JS_FreeValue(ctx, func_val);
                JS_FreeValue(ctx, this_arg);
                JS_FreeValue(ctx, arr_arg);
                sp[-3] = ret;
                st->sp = sp - 2;
                return 0;
            }
            if (drc > 0)
                return 1;
        }
    }
    ret = js_function_apply(ctx, func_val, 2, (JSValueConst *)&sp[-2], magic);
    if (unlikely(JS_IsException(ret)))
        return 1;
    JS_FreeValue(ctx, sp[-3]);
    JS_FreeValue(ctx, sp[-2]);
    JS_FreeValue(ctx, sp[-1]);
    sp[-3] = ret;
    st->sp = sp - 2;
    return 0;
}

static inline int tjit_array_iter_intact(JSContext *ctx, TJitRuntime *jrt);

static __maybe_unused int tjit_ensure_heap_vrefs_for_sf(JSContext *ctx, JSStackFrame *sf,
                                                         JSFunctionBytecode *b)
{
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (!sf || sf->var_refs != NULL || !b || b->var_ref_count <= 0 || b->vardefs == NULL ||
        jrt == NULL)
        return 0;
    size_t n = (size_t)b->var_ref_count;
    TJitHeapVrefsNode *node = (TJitHeapVrefsNode *)js_mallocz(ctx, sizeof(TJitHeapVrefsNode) +
                                                                       n * sizeof(JSVarRef *));
    if (unlikely(!node))
        return -1;
    node->sf = sf;
    node->next = (TJitHeapVrefsNode *)jrt->heap_vrefs_list;
    jrt->heap_vrefs_list = node;
    sf->var_refs = node->vrefs;
    sf->var_ref_count = (uint16_t)n;
    return 1;
}

static __maybe_unused JSValue tjit_build_elided_args_obj(JSContext *ctx, TJitState *st,
                                                         int is_mapped)
{
    if (!is_mapped)
        return js_build_arguments(ctx, st->argc, st->argv);
    int mapped_cnt = min_int(st->argc, (int)st->b->arg_count);
    int alloc_vrefs = 0;
    if (mapped_cnt > 0 && st->sf && st->sf->var_refs == NULL) {
        alloc_vrefs = tjit_ensure_heap_vrefs_for_sf(ctx, st->sf, st->b);
        if (unlikely(alloc_vrefs < 0))
            return JS_EXCEPTION;
    }
    int eff_mapped = (mapped_cnt > 0 && st->sf && st->sf->var_refs != NULL &&
                      st->b->vardefs != NULL && mapped_cnt <= (int)st->sf->var_ref_count)
                         ? mapped_cnt
                         : 0;
    JSValue aobj = js_build_mapped_arguments(ctx, st->argc, st->argv, st->sf, eff_mapped);
    if (unlikely(JS_IsException(aobj)) && alloc_vrefs > 0)
        tjit_close_var_refs_fast(ctx->rt, st->sf);
    return aobj;
}

static __maybe_unused int tjit_slow_elided_args_get(TJitState *st, int packed_aloc)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    tjit_ensure_leaf_sf_pc(st, 1);
    int aloc = packed_aloc & 0xffff;
    int is_mapped = (packed_aloc >> 16) & 1;
    JSValue idx_val = sp[-1];
    int has_cached = (aloc >= 0 && aloc < st->b->var_count && st->var_buf &&
                      JS_VALUE_GET_TAG(st->var_buf[aloc]) == JS_TAG_OBJECT);
    if (!has_cached) {
        if (JS_VALUE_GET_TAG(idx_val) == JS_TAG_INT) {
            int32_t k = JS_VALUE_GET_INT(idx_val);
            if ((uint32_t)k < (uint32_t)st->argc) {
                sp[-1] = JS_DupValue(ctx, st->argv[k]);
                return 0;
            }
        }
        JSAtom atom = JS_ValueToAtom(ctx, idx_val);
        if (unlikely(atom == JS_ATOM_NULL)) {
            JS_FreeValue(ctx, idx_val);
            sp[-1] = JS_UNDEFINED;
            return 1;
        }
        if (likely(tjit_object_proto_has_no_user_accessors(ctx))) {
            JSValue res = JS_UNDEFINED;
            if (__JS_AtomIsTaggedInt(atom)) {
                uint32_t k = __JS_AtomToUInt32(atom);
                if (k < (uint32_t)st->argc) {
                    res = JS_DupValue(ctx, st->argv[k]);
                    JS_FreeAtom(ctx, atom);
                    JS_FreeValue(ctx, idx_val);
                    sp[-1] = res;
                    return 0;
                }
            } else if (atom == JS_ATOM_length) {
                JS_FreeAtom(ctx, atom);
                JS_FreeValue(ctx, idx_val);
                sp[-1] = js_int32(st->argc);
                return 0;
            } else if (atom == JS_ATOM_callee) {
                JS_FreeAtom(ctx, atom);
                JS_FreeValue(ctx, idx_val);
                if (is_mapped) {
                    sp[-1] = JS_DupValue(ctx, st->func_obj);
                    return 0;
                }
                sp[-1] = JS_UNDEFINED;
                JS_ThrowTypeError(ctx, "invalid property access");
                return 1;
            } else if (atom == JS_ATOM_Symbol_iterator) {
                JS_FreeAtom(ctx, atom);
                JS_FreeValue(ctx, idx_val);
                sp[-1] = JS_DupValue(ctx, ctx->array_proto_values);
                return 0;
            }
            JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, op, atom);
            if (prs) {
                uint8_t tm = prs->flags & JS_PROP_TMASK;
                if (tm == JS_PROP_GETSET) {
                    res = pr->u.getset.getter ? JS_DupValue(ctx, ctx->class_proto[JS_CLASS_OBJECT])
                                              : JS_UNDEFINED;
                } else if (tm == JS_PROP_AUTOINIT) {
                    res = JS_GetProperty(ctx, ctx->class_proto[JS_CLASS_OBJECT], atom);
                    JS_FreeAtom(ctx, atom);
                    JS_FreeValue(ctx, idx_val);
                    if (unlikely(JS_IsException(res))) {
                        sp[-1] = JS_UNDEFINED;
                        return 1;
                    }
                    sp[-1] = res;
                    return 0;
                } else {
                    res = JS_DupValue(ctx, pr->u.value);
                }
            }
            JS_FreeAtom(ctx, atom);
            JS_FreeValue(ctx, idx_val);
            sp[-1] = res;
            return 0;
        }
        JS_FreeValue(ctx, idx_val);
        if (JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]))
            qjs_tjit_invalidate_elided_args(ctx,
                                            JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]));
        JSValue aobj = tjit_build_elided_args_obj(ctx, st, is_mapped);
        if (unlikely(JS_IsException(aobj))) {
            JS_FreeAtom(ctx, atom);
            sp[-1] = JS_UNDEFINED;
            return 1;
        }
        int cached = 0;
        if (aloc >= 0 && aloc < st->b->var_count && st->var_buf) {
            JS_FreeValue(ctx, st->var_buf[aloc]);
            st->var_buf[aloc] = aobj;
            cached = 1;
        }
        JSValue res = JS_GetProperty(ctx, aobj, atom);
        JS_FreeAtom(ctx, atom);
        if (!cached)
            JS_FreeValue(ctx, aobj);
        if (unlikely(JS_IsException(res))) {
            sp[-1] = JS_UNDEFINED;
            return 1;
        }
        sp[-1] = res;
        return 0;
    }
    JSValue aobj = st->var_buf[aloc];
    JSValue res = JS_GetPropertyValue(ctx, aobj, idx_val);
    if (unlikely(JS_IsException(res))) {
        sp[-1] = JS_UNDEFINED;
        return 1;
    }
    sp[-1] = res;
    return 0;
}

static __maybe_unused int tjit_slow_elided_args_length(TJitState *st, int packed_aloc)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    tjit_ensure_leaf_sf_pc(st, 1);
    int aloc = packed_aloc & 0xffff;
    if (likely(aloc >= 0 && aloc < st->b->var_count && st->var_buf &&
               JS_VALUE_GET_TAG(st->var_buf[aloc]) == JS_TAG_OBJECT)) {
        JSValue res = JS_GetProperty(ctx, st->var_buf[aloc], JS_ATOM_length);
        if (unlikely(JS_IsException(res)))
            return 1;
        sp[0] = res;
        st->sp = sp + 1;
        return 0;
    }
    sp[0] = js_int32(st->argc);
    st->sp = sp + 1;
    return 0;
}

static __maybe_unused int tjit_slow_apply_elided_rest(TJitState *st, int packed)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    tjit_ensure_leaf_sf_pc(st, 3);
    int first = packed & 0xff;
    int is_method = (packed >> 8) & 1;
    JSValue func_val = sp[-1];
    JSValue this_arg = is_method ? sp[-2] : JS_UNDEFINED;
    int argc = st->argc;
    int i0 = first < argc ? first : argc;
    int r_argc = argc - i0;
    JSValue *r_argv = (r_argc > 0) ? &st->argv[i0] : sp;
    JSRuntime *rt = ctx->rt;
    if (likely(tjit_array_iter_intact(ctx, rt->tjit_rt) && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && JS_VALUE_GET_TAG(func_val) == JS_TAG_OBJECT)) {
        JSValue ret = JS_UNDEFINED;
        int drc = tjit_direct_call_js(ctx, func_val, this_arg, r_argc, r_argv, &ret);
        if (drc < 0)
            drc = tjit_direct_call_cfunc(ctx, func_val, this_arg, r_argc, r_argv, &ret);
        if (drc == 0) {
            tjit_dec_or_free_val(ctx, func_val);
            if (is_method) {
                tjit_dec_or_free_val(ctx, this_arg);
                sp[-2] = ret;
                st->sp = sp - 1;
            } else {
                sp[-1] = ret;
            }
            return 0;
        }
        if (drc > 0)
            return 1;
        ret = JS_Call(ctx, func_val, this_arg, r_argc, (JSValueConst *)r_argv);
        if (unlikely(JS_IsException(ret)))
            return 1;
        JS_FreeValue(ctx, func_val);
        if (is_method) {
            JS_FreeValue(ctx, this_arg);
            sp[-2] = ret;
            st->sp = sp - 1;
        } else {
            sp[-1] = ret;
        }
        return 0;
    }
    JSValue dst = JS_NewArray(ctx);
    if (unlikely(JS_IsException(dst)))
        return 1;
    JSValue rest = js_create_array(ctx, r_argc, r_argc ? r_argv : NULL);
    if (unlikely(JS_IsException(rest))) {
        JS_FreeValue(ctx, dst);
        return 1;
    }
    JSValue app_sp[3];
    app_sp[0] = dst;
    app_sp[1] = js_int32(0);
    app_sp[2] = rest;
    if (unlikely(js_append_enumerate(ctx, app_sp + 3))) {
        JS_FreeValue(ctx, rest);
        JS_FreeValue(ctx, dst);
        return 1;
    }
    JS_FreeValue(ctx, rest);
    JSValue apply_args[2];
    apply_args[0] = this_arg;
    apply_args[1] = dst;
    JSValue ret = js_function_apply(ctx, func_val, 2, (JSValueConst *)apply_args, 0);
    JS_FreeValue(ctx, dst);
    if (unlikely(JS_IsException(ret)))
        return 1;
    JS_FreeValue(ctx, func_val);
    if (is_method) {
        JS_FreeValue(ctx, this_arg);
        sp[-2] = ret;
        st->sp = sp - 1;
    } else {
        sp[-1] = ret;
    }
    return 0;
}

static __maybe_unused int tjit_materialize_elided_args(TJitState *st, int32_t packed_aloc,
                                                       uint32_t pc_off)
{
    JSContext *ctx = st->ctx;
    st->pc = st->b->byte_code_buf + pc_off;
    tjit_ensure_leaf_sf_pc(st, 0);
    int32_t aloc = packed_aloc & 0xffff;
    int is_mapped = (packed_aloc >> 16) & 1;
    if (unlikely(aloc < 0 || aloc >= st->b->var_count || !st->var_buf))
        return 1;
    if (JS_VALUE_GET_TAG(st->var_buf[aloc]) == JS_TAG_OBJECT)
        return 0;
    JSValue aobj = tjit_build_elided_args_obj(ctx, st, is_mapped);
    if (unlikely(JS_IsException(aobj)))
        return 1;
    JS_FreeValue(ctx, st->var_buf[aloc]);
    st->var_buf[aloc] = aobj;
    return 0;
}

static __maybe_unused int tjit_materialize_elided_rest(TJitState *st, int32_t rloc, uint32_t packed,
                                                       uint32_t pc_off)
{
    JSContext *ctx = st->ctx;
    st->pc = st->b->byte_code_buf + pc_off;
    tjit_ensure_leaf_sf_pc(st, 0);
    uint32_t rfirst = packed & 0xffffu;
    int32_t rkind = (int32_t)((packed >> 16) & 1u);
    int argc = st->argc;
    int i0 = ((int)rfirst < argc) ? (int)rfirst : argc;
    int r_argc = argc - i0;
    JSValue rest =
        js_create_array(ctx, r_argc, (r_argc > 0) ? (JSValueConst *)&st->argv[i0] : NULL);
    if (unlikely(JS_IsException(rest)))
        return 1;
    JSValue *slot = (rkind == 0) ? &st->var_buf[rloc] : &st->arg_buf[rloc];
    JS_FreeValue(ctx, *slot);
    *slot = rest;
    return 0;
}

static inline int tjit_array_iter_intact(JSContext *ctx, TJitRuntime *jrt)
{
    if (unlikely(!jrt || !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])))
        return 0;
    JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    JSObject *ip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
    uint64_t ep = ctx->rt->property_ic_epoch;
    if (likely(ep && ep == jrt->arr_iter_epoch && ap->shape == jrt->arr_proto_shape &&
               ip->shape == jrt->arr_iter_proto_shape)) {
        JSValue m1 = ap->prop[jrt->arr_iter_slot].u.value;
        JSValue m2 = ip->prop[jrt->arr_next_slot].u.value;
        return (JS_VALUE_GET_TAG(m1) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(m1) == (JSObject *)jrt->arr_iter_fn &&
                JS_VALUE_GET_TAG(m2) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(m2) == (JSObject *)jrt->arr_next_fn);
    }
    if (unlikely((ap->is_exotic && ap->class_id != JS_CLASS_ARRAY) || ip->is_exotic ||
                 ip->class_id != JS_CLASS_OBJECT))
        return 0;
    JSProperty *pr1 = NULL, *pr2 = NULL;
    JSShapeProperty *sp1 = find_own_property(&pr1, ap, JS_ATOM_Symbol_iterator);
    JSShapeProperty *sp2 = find_own_property(&pr2, ip, JS_ATOM_next);
    if (!sp1 || (sp1->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !sp2 ||
        (sp2->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
        return 0;
    uint32_t s1 = (uint32_t)(pr1 - ap->prop);
    uint32_t s2 = (uint32_t)(pr2 - ip->prop);
    JSValue m1 = ap->prop[s1].u.value;
    JSValue m2 = ip->prop[s2].u.value;
    if (unlikely(JS_VALUE_GET_TAG(m1) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(m2) != JS_TAG_OBJECT))
        return 0;
    JSObject *f1 = JS_VALUE_GET_OBJ(m1);
    JSObject *f2 = JS_VALUE_GET_OBJ(m2);
    if (!(f1->class_id == JS_CLASS_C_FUNCTION && f1->u.cfunc.cproto == JS_CFUNC_generic_magic &&
          f1->u.cfunc.magic == JS_ITERATOR_KIND_VALUE &&
          f1->u.cfunc.c_function.generic_magic == js_create_array_iterator &&
          f1->u.cfunc.realm == ctx && f2->class_id == JS_CLASS_C_FUNCTION &&
          f2->u.cfunc.cproto == JS_CFUNC_iterator_next && f2->u.cfunc.magic == 0 &&
          f2->u.cfunc.c_function.iterator_next == js_array_iterator_next))
        return 0;
    ap->is_prototype = true;
    ip->is_prototype = true;
    jrt->arr_proto_shape = ap->shape;
    jrt->arr_proto_cnt = (uint32_t)ap->shape->prop_count;
    jrt->arr_iter_slot = s1;
    jrt->arr_iter_proto_shape = ip->shape;
    jrt->arr_iter_proto_cnt = (uint32_t)ip->shape->prop_count;
    jrt->arr_next_slot = s2;
    jrt->arr_iter_fn = f1;
    jrt->arr_next_fn = f2;
    jrt->arr_iter_epoch = ctx->rt->property_ic_epoch;
    return 1;
}

static inline int tjit_iter_proto_no_return(JSContext *ctx, TJitRuntime *jrt)
{
    if (unlikely(!jrt || !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])))
        return 0;
    JSObject *ip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
    JSObject *itp = ip->shape->proto;
    JSObject *obp = itp ? itp->shape->proto : NULL;
    uint64_t ep = ctx->rt->property_ic_epoch;
    if (likely(ep && jrt->no_ret_epoch == ep && jrt->no_ret_ip_shape == ip->shape &&
               jrt->no_ret_ip_cnt == (uint32_t)ip->shape->prop_count && itp &&
               jrt->iter_proto_shape == itp->shape &&
               jrt->iter_proto_cnt == (uint32_t)itp->shape->prop_count && obp &&
               jrt->obj_proto_shape == obp->shape &&
               jrt->obj_proto_cnt == (uint32_t)obp->shape->prop_count))
        return 1;
    if (unlikely(ip->is_exotic || !itp || itp->is_exotic || !obp || obp->is_exotic ||
                 obp->shape->proto != NULL))
        return 0;
    JSProperty *rpr = NULL;
    if (find_own_property(&rpr, ip, JS_ATOM_return) ||
        find_own_property(&rpr, itp, JS_ATOM_return) ||
        find_own_property(&rpr, obp, JS_ATOM_return))
        return 0;
    ip->is_prototype = true;
    itp->is_prototype = true;
    obp->is_prototype = true;
    jrt->no_ret_ip_shape = ip->shape;
    jrt->no_ret_ip_cnt = (uint32_t)ip->shape->prop_count;
    jrt->iter_proto_shape = itp->shape;
    jrt->iter_proto_cnt = (uint32_t)itp->shape->prop_count;
    jrt->obj_proto_shape = obp->shape;
    jrt->obj_proto_cnt = (uint32_t)obp->shape->prop_count;
    jrt->no_ret_epoch = ctx->rt->property_ic_epoch;
    return 1;
}

static __maybe_unused int tjit_materialize_fast_arr_iter(JSContext *ctx, JSValue *slot)
{
    if (JS_IsUndefined(slot[0])) {
        slot[1] = JS_UNDEFINED;
        return 0;
    }
    uint32_t idx = (uint32_t)JS_VALUE_GET_INT(slot[1]);
    JSValue enum_obj = js_create_array_iterator(ctx, slot[0], 0, NULL, JS_ITERATOR_KIND_VALUE);
    if (unlikely(JS_IsException(enum_obj)))
        return -1;
    JS_FreeValue(ctx, slot[0]);
    ((TJitArrIterLayout *)JS_VALUE_GET_OBJ(enum_obj)->u.array_iterator_data)->idx = idx;
    slot[0] = enum_obj;
    slot[1] = JS_UNDEFINED;
    JSValue method = JS_GetProperty(ctx, enum_obj, JS_ATOM_next);
    if (unlikely(JS_IsException(method)))
        return -1;
    slot[1] = method;
    return 0;
}

static inline int tjit_agen_iter_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!jrt || rt->property_ic_epoch == 0 ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ASYNC_GENERATOR]) ||
                 !JS_IsObject(ctx->async_iterator_proto)))
        return 0;
    JSObject *ag_p = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ASYNC_GENERATOR]);
    JSObject *ai_p = JS_VALUE_GET_OBJ(ctx->async_iterator_proto);
    if (likely(jrt->agen_proto_epoch == rt->property_ic_epoch &&
               jrt->agen_proto_shape == (void *)ag_p->shape &&
               jrt->aiter_proto_shape == (void *)ai_p->shape && jrt->agen_next_obj != NULL &&
               ((JSObject *)jrt->agen_next_obj)->u.cfunc.realm == ctx)) {
        JSValue v_ai = ai_p->prop[jrt->aiter_slot].u.value;
        JSValue v_nx = ag_p->prop[jrt->agen_next_slot].u.value;
        return (JS_VALUE_GET_TAG(v_ai) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_ai) == (JSObject *)jrt->aiter_fn_obj &&
                JS_VALUE_GET_TAG(v_nx) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_nx) == (JSObject *)jrt->agen_next_obj);
    }
    if (ag_p->is_exotic || ai_p->is_exotic || ag_p->shape->proto != ai_p)
        return 0;
    JSProperty *pr_ai = NULL, *pr_nx = NULL;
    if (find_own_property(&pr_ai, ag_p, JS_ATOM_Symbol_asyncIterator))
        return 0;
    JSShapeProperty *sp_ai = find_own_property(&pr_ai, ai_p, JS_ATOM_Symbol_asyncIterator);
    JSShapeProperty *sp_nx = find_own_property(&pr_nx, ag_p, JS_ATOM_next);
    if (!sp_ai || (sp_ai->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !JS_IsCFunction(ctx, pr_ai->u.value, js_iterator_proto_iterator, 0) || !sp_nx ||
        (sp_nx->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr_nx->u.value))
        return 0;
    JSObject *ai_o = JS_VALUE_GET_OBJ(pr_ai->u.value);
    JSObject *nx_o = JS_VALUE_GET_OBJ(pr_nx->u.value);
    if (nx_o->class_id != JS_CLASS_C_FUNCTION || nx_o->u.cfunc.cproto != JS_CFUNC_generic_magic ||
        nx_o->u.cfunc.c_function.generic_magic != TJIT_CFUNC_ASYNC_GEN_NEXT ||
        nx_o->u.cfunc.magic != 0 || nx_o->u.cfunc.realm != ctx)
        return 0;
    jrt->aiter_slot = (uint32_t)(pr_ai - ai_p->prop);
    jrt->agen_next_slot = (uint32_t)(pr_nx - ag_p->prop);
    jrt->aiter_fn_obj = (void *)ai_o;
    jrt->agen_next_obj = (void *)nx_o;
    jrt->agen_proto_shape = (void *)ag_p->shape;
    jrt->aiter_proto_shape = (void *)ai_p->shape;
    jrt->agen_proto_epoch = rt->property_ic_epoch;
    return 1;
}

static inline int tjit_map_iter_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!jrt || rt->property_ic_epoch == 0 ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_MAP]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_MAP_ITERATOR])))
        return 0;
    JSObject *mp = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_MAP]);
    JSObject *mip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_MAP_ITERATOR]);
    if (likely(jrt->map_proto_epoch == rt->property_ic_epoch &&
               jrt->map_proto_shape == (void *)mp->shape &&
               jrt->miter_proto_shape == (void *)mip->shape && jrt->miter_next_obj != NULL &&
               ((JSObject *)jrt->miter_next_obj)->u.cfunc.realm == ctx)) {
        JSValue v_it = mp->prop[jrt->map_iter_slot].u.value;
        JSValue v_nx = mip->prop[jrt->miter_next_slot].u.value;
        return (JS_VALUE_GET_TAG(v_it) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_it) == (JSObject *)jrt->map_iter_obj &&
                JS_VALUE_GET_TAG(v_nx) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_nx) == (JSObject *)jrt->miter_next_obj);
    }
    if (mp->is_exotic || mip->is_exotic)
        return 0;
    JSProperty *pr_it = NULL, *pr_nx = NULL;
    JSShapeProperty *sp_it = find_own_property(&pr_it, mp, JS_ATOM_Symbol_iterator);
    JSShapeProperty *sp_nx = find_own_property(&pr_nx, mip, JS_ATOM_next);
    if (!sp_it || (sp_it->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !JS_IsObject(pr_it->u.value) || !sp_nx ||
        (sp_nx->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr_nx->u.value))
        return 0;
    JSObject *it_o = JS_VALUE_GET_OBJ(pr_it->u.value);
    JSObject *nx_o = JS_VALUE_GET_OBJ(pr_nx->u.value);
    if (it_o->class_id != JS_CLASS_C_FUNCTION || it_o->u.cfunc.cproto != JS_CFUNC_generic_magic ||
        it_o->u.cfunc.c_function.generic_magic != js_create_map_iterator ||
        it_o->u.cfunc.magic != ((JS_ITERATOR_KIND_KEY_AND_VALUE << 2) | 0) ||
        it_o->u.cfunc.realm != ctx || nx_o->class_id != JS_CLASS_C_FUNCTION ||
        nx_o->u.cfunc.cproto != JS_CFUNC_iterator_next ||
        nx_o->u.cfunc.c_function.iterator_next != js_map_iterator_next ||
        nx_o->u.cfunc.magic != 0 || nx_o->u.cfunc.realm != ctx)
        return 0;
    jrt->map_iter_slot = (uint32_t)(pr_it - mp->prop);
    jrt->miter_next_slot = (uint32_t)(pr_nx - mip->prop);
    jrt->map_iter_obj = (void *)it_o;
    jrt->miter_next_obj = (void *)nx_o;
    jrt->map_proto_shape = (void *)mp->shape;
    jrt->miter_proto_shape = (void *)mip->shape;
    jrt->map_proto_epoch = rt->property_ic_epoch;
    return 1;
}

static inline int tjit_set_iter_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!jrt || rt->property_ic_epoch == 0 ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_SET]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_SET_ITERATOR])))
        return 0;
    JSObject *sp_o = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_SET]);
    JSObject *sip = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_SET_ITERATOR]);
    if (likely(jrt->set_proto_epoch == rt->property_ic_epoch &&
               jrt->set_proto_shape == (void *)sp_o->shape &&
               jrt->siter_proto_shape == (void *)sip->shape && jrt->siter_next_obj != NULL &&
               jrt->set_iter_slot < (uint32_t)sp_o->shape->prop_count &&
               jrt->siter_next_slot < (uint32_t)sip->shape->prop_count)) {
        JSValue v_it = sp_o->prop[jrt->set_iter_slot].u.value;
        JSValue v_nx = sip->prop[jrt->siter_next_slot].u.value;
        return (JS_VALUE_GET_TAG(v_it) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_it) == (JSObject *)jrt->set_iter_obj &&
                JS_VALUE_GET_TAG(v_nx) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_nx) == (JSObject *)jrt->siter_next_obj &&
                JS_VALUE_GET_OBJ(v_nx)->u.cfunc.realm == ctx);
    }
    if (sp_o->is_exotic || sip->is_exotic)
        return 0;
    JSProperty *pr_it = NULL, *pr_nx = NULL;
    JSShapeProperty *sp_it = find_own_property(&pr_it, sp_o, JS_ATOM_Symbol_iterator);
    JSShapeProperty *sp_nx = find_own_property(&pr_nx, sip, JS_ATOM_next);
    if (!sp_it || (sp_it->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !JS_IsObject(pr_it->u.value) || !sp_nx ||
        (sp_nx->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr_nx->u.value))
        return 0;
    JSObject *it_o = JS_VALUE_GET_OBJ(pr_it->u.value);
    JSObject *nx_o = JS_VALUE_GET_OBJ(pr_nx->u.value);
    if (it_o->class_id != JS_CLASS_C_FUNCTION || it_o->u.cfunc.cproto != JS_CFUNC_generic_magic ||
        it_o->u.cfunc.c_function.generic_magic != js_create_map_iterator ||
        it_o->u.cfunc.magic != ((JS_ITERATOR_KIND_KEY << 2) | 1) || it_o->u.cfunc.realm != ctx ||
        nx_o->class_id != JS_CLASS_C_FUNCTION || nx_o->u.cfunc.cproto != JS_CFUNC_iterator_next ||
        nx_o->u.cfunc.c_function.iterator_next != js_map_iterator_next ||
        nx_o->u.cfunc.magic != 1 || nx_o->u.cfunc.realm != ctx)
        return 0;
    sp_o->is_prototype = true;
    sip->is_prototype = true;
    jrt->set_iter_slot = (uint32_t)(pr_it - sp_o->prop);
    jrt->siter_next_slot = (uint32_t)(pr_nx - sip->prop);
    jrt->set_iter_obj = (void *)it_o;
    jrt->siter_next_obj = (void *)nx_o;
    jrt->set_proto_shape = (void *)sp_o->shape;
    jrt->siter_proto_shape = (void *)sip->shape;
    jrt->set_proto_epoch = rt->property_ic_epoch;
    return 1;
}

static inline int tjit_gen_iter_intact(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!jrt || rt->property_ic_epoch == 0 ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_GENERATOR]) ||
                 !JS_IsObject(ctx->iterator_proto)))
        return 0;
    JSObject *gp = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_GENERATOR]);
    JSObject *ip = JS_VALUE_GET_OBJ(ctx->iterator_proto);
    if (likely(jrt->gen_proto_epoch == rt->property_ic_epoch &&
               jrt->gen_proto_shape == (void *)gp->shape &&
               jrt->giter_proto_shape == (void *)ip->shape && jrt->gen_iter_next_obj != NULL &&
               jrt->giter_slot < (uint32_t)ip->shape->prop_count &&
               jrt->gen_iter_next_slot < (uint32_t)gp->shape->prop_count)) {
        JSValue v_it = ip->prop[jrt->giter_slot].u.value;
        JSValue v_nx = gp->prop[jrt->gen_iter_next_slot].u.value;
        return (JS_VALUE_GET_TAG(v_it) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_it) == (JSObject *)jrt->giter_fn_obj &&
                JS_VALUE_GET_TAG(v_nx) == JS_TAG_OBJECT &&
                JS_VALUE_GET_OBJ(v_nx) == (JSObject *)jrt->gen_iter_next_obj &&
                JS_VALUE_GET_OBJ(v_nx)->u.cfunc.realm == ctx);
    }
    if (gp->is_exotic || ip->is_exotic || gp->shape->proto != ip)
        return 0;
    JSProperty *pr_it = NULL, *pr_nx = NULL;
    if (find_own_property(&pr_it, gp, JS_ATOM_Symbol_iterator))
        return 0;
    JSShapeProperty *sp_it = find_own_property(&pr_it, ip, JS_ATOM_Symbol_iterator);
    JSShapeProperty *sp_nx = find_own_property(&pr_nx, gp, JS_ATOM_next);
    if (!sp_it || (sp_it->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !JS_IsCFunction(ctx, pr_it->u.value, js_iterator_proto_iterator, 0) || !sp_nx ||
        (sp_nx->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr_nx->u.value))
        return 0;
    JSObject *it_o = JS_VALUE_GET_OBJ(pr_it->u.value);
    JSObject *nx_o = JS_VALUE_GET_OBJ(pr_nx->u.value);
    if (nx_o->class_id != JS_CLASS_C_FUNCTION || nx_o->u.cfunc.cproto != JS_CFUNC_iterator_next ||
        nx_o->u.cfunc.c_function.iterator_next != js_generator_next || nx_o->u.cfunc.magic != 0 ||
        nx_o->u.cfunc.realm != ctx)
        return 0;
    gp->is_prototype = true;
    ip->is_prototype = true;
    jrt->giter_slot = (uint32_t)(pr_it - ip->prop);
    jrt->gen_iter_next_slot = (uint32_t)(pr_nx - gp->prop);
    jrt->giter_fn_obj = (void *)it_o;
    jrt->gen_iter_next_obj = (void *)nx_o;
    jrt->gen_proto_shape = (void *)gp->shape;
    jrt->giter_proto_shape = (void *)ip->shape;
    jrt->gen_proto_epoch = rt->property_ic_epoch;
    jrt->gen_next_cfunc_obj = (void *)nx_o;
    jrt->gen_next_ctx = (void *)ctx;
    return 1;
}

static inline int tjit_is_intact_std_generator_obj(JSContext *ctx, TJitRuntime *jrt, JSObject *mo)
{
    if (mo->class_id != JS_CLASS_GENERATOR || mo->is_exotic || mo->shape->prop_count != 0 ||
        mo->shape->proto == NULL || !JS_IsObject(ctx->class_proto[JS_CLASS_GENERATOR]) ||
        !tjit_gen_iter_intact(ctx, jrt))
        return 0;
    JSObject *gp = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_GENERATOR]);
    JSObject *mp = mo->shape->proto;
    if (mp == gp)
        return 1;
    JSProperty *dummy_pr = NULL;
    return (!mp->is_exotic && mp->shape != NULL && mp->shape->proto == gp &&
            (mp->shape->prop_count == 0 ||
             (!find_own_property(&dummy_pr, mp, JS_ATOM_Symbol_iterator) &&
              !find_own_property(&dummy_pr, mp, JS_ATOM_next))));
}

static __maybe_unused int tjit_slow_for_await_of_start(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue op1 = sp[-1];
    if (likely(JS_VALUE_GET_TAG(op1) == JS_TAG_OBJECT && ctx->interrupt_counter > 1)) {
        JSObject *gen = JS_VALUE_GET_OBJ(op1);
        TJitRuntime *jrt = ctx->rt->tjit_rt;
        if (likely(gen->class_id == JS_CLASS_ASYNC_GENERATOR && !gen->is_exotic &&
                   gen->shape->prop_count == 0 && gen->shape->proto != NULL &&
                   !gen->shape->proto->is_exotic && gen->shape->proto->shape->prop_count == 0 &&
                   JS_IsObject(ctx->class_proto[JS_CLASS_ASYNC_GENERATOR]) &&
                   gen->shape->proto->shape->proto ==
                       JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ASYNC_GENERATOR]) &&
                   tjit_agen_iter_intact(ctx, jrt))) {
            --ctx->interrupt_counter;
            JSObject *nx = (JSObject *)jrt->agen_next_obj;
            JS_REF_COUNT(nx)++;
            sp[0] = JS_MKPTR(JS_TAG_OBJECT, nx);
            sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
            st->sp = sp + 2;
            return 0;
        }
    }
    st->sf->cur_pc = st->pc + 1;
    if (unlikely(js_for_of_start(ctx, sp, true))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
    st->sp = sp + 2;
    return 0;
}

static __maybe_unused int tjit_slow_iterator_next(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (unlikely(JS_VALUE_GET_TAG(sp[-3]) == TJIT_TAG_FAST_ARR_ITER)) {
        if (tjit_materialize_fast_arr_iter(ctx, sp - 4) < 0)
            return 1;
    }
    st->sf->cur_pc = st->pc + 1;
    if (likely(JS_VALUE_GET_TAG(sp[-3]) == JS_TAG_OBJECT &&
               !js_check_stack_overflow(ctx->rt, 512))) {
        JSObject *mp = JS_VALUE_GET_OBJ(sp[-3]);
        if (likely(mp->class_id == JS_CLASS_C_FUNCTION &&
                   mp->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                   mp->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ASYNC_GEN_NEXT &&
                   mp->u.cfunc.magic == 0 && mp->u.cfunc.realm == ctx)) {
            if (likely(ctx->interrupt_counter > 1)) {
                --ctx->interrupt_counter;
            } else if (unlikely(js_poll_interrupts(ctx))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            if (likely(st->pc[1] == OP_await && JS_IsUndefined(sp[-1]))) {
                JSValue direct_ir;
                if (tjit_fast_for_await_next_obj(ctx, sp[-4], &direct_ir)) {
                    if (unlikely(JS_IsException(direct_ir))) {
                        tjit_capture_backtrace_if_needed(ctx);
                        return 1;
                    }
                    sp[-1] = direct_ir;
                    return 0;
                }
            }
            JSValue ret = TJIT_CFUNC_ASYNC_GEN_NEXT(ctx, sp[-4], 1, (JSValueConst *)(sp - 1), 0);
            if (unlikely(JS_IsException(ret))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            tjit_dec_or_free_val(ctx, sp[-1]);
            sp[-1] = ret;
            return 0;
        }
        if (likely(mp->class_id == JS_CLASS_C_FUNCTION &&
                   mp->u.cfunc.cproto == JS_CFUNC_iterator_next &&
                   mp->u.cfunc.c_function.iterator_next == js_generator_next &&
                   mp->u.cfunc.magic == 0 && mp->u.cfunc.realm == ctx)) {
            int done = 0;
            JSValue val = js_generator_next(ctx, sp[-4], 1, (JSValueConst *)(sp - 1), &done, 0);
            if (unlikely(JS_IsException(val))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            JSValue ret;
            if (done == 2) {
                ret = val;
            } else {
                QJSFastValuePools *fp = ctx->rt->fast_pools;
                if (!(fp && fp->iter_result_shape &&
                      JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) &&
                      fp->iter_result_shape->proto ==
                          JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) &&
                      tjit_try_create_iter_result(ctx, fp->iter_result_shape, val, done != 0,
                                                  &ret))) {
                    ret = js_create_iterator_result(ctx, val, done != 0);
                }
            }
            if (unlikely(JS_IsException(ret))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            tjit_dec_or_free_val(ctx, sp[-1]);
            sp[-1] = ret;
            return 0;
        }
    }
    JSValue ret = JS_Call(ctx, sp[-3], sp[-4], 1, (JSValueConst *)(sp - 1));
    if (unlikely(JS_IsException(ret))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    JS_FreeValue(ctx, sp[-1]);
    sp[-1] = ret;
    return 0;
}

/* G8-4: Fused OP_iterator_next + OP_await + OP_iterator_get_value_done helper!
 * Returns:
 *   2 = unboxed (value, done) written to sp[-1], sp[0] (caller advances R13 += 16 and jumps past get_value_done!),
 *   0 = standard OP_iterator_next result written to sp[-1] (caller falls through to OP_await),
 *   1 = JS exception thrown. */
/* G8-4i: Fused 7-byte `for await (x of gen)` loop header:
 * `OP_dup3 + OP_drop + OP_call_method(0) + OP_await + OP_iterator_get_value_done`!
 * At OP_dup3, stack holds: sp[-3] = iter_obj, sp[-2] = next_method, sp[-1] = catch_offset.
 * Returns:
 *   2 = unboxed (value, done) written to sp[0], sp[1] (caller advances R13 += 32 and jumps to fp + 7!),
 *   3 = async Promise written to sp[0] (caller advances R13 += 16 and jumps to fp + 5 = OP_await!),
 *   0 = non-AsyncGenerator fallback (sp[0]=dup(iter_obj), sp[1]=dup(next_method), R13 += 32, jump to fp + 2 = OP_call_method!),
 *   1 = JS exception thrown. */
static __maybe_unused __attribute__((hot)) int tjit_fast_for_await_loop_step(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 5;
    if (likely(JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT &&
               !js_check_stack_overflow(ctx->rt, 512))) {
        JSObject *mp = JS_VALUE_GET_OBJ(sp[-2]);
        if (likely(mp->class_id == JS_CLASS_C_FUNCTION &&
                   mp->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                   mp->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ASYNC_GEN_NEXT &&
                   mp->u.cfunc.magic == 0 && mp->u.cfunc.realm == ctx)) {
            if (likely(ctx->interrupt_counter > 1)) {
                --ctx->interrupt_counter;
            } else if (unlikely(js_poll_interrupts(ctx))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            JSValue out_v = JS_UNDEFINED;
            int out_done = 0;
            int urc = tjit_step_async_gen_unboxed(ctx, sp[-3], &out_v, &out_done);
            if (likely(urc == 2)) {
                if (out_done) {
                    JS_FreeValue(ctx, sp[-3]);
                    sp[-3] = JS_UNDEFINED;
                }
                sp[0] = out_v;
                sp[1] = JS_NewBool(ctx, out_done);
                st->sp = sp + 2;
                return 2;
            }
            if (urc == 1) {
                if (unlikely(JS_IsException(out_v))) {
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                sp[0] = out_v;
                st->sp = sp + 1;
                return 3;
            }
        }
    }
    sp[0] = JS_DupValue(ctx, sp[-3]);
    sp[1] = JS_DupValue(ctx, sp[-2]);
    st->sp = sp + 2;
    return 0;
}

static __maybe_unused __attribute__((hot)) int tjit_fast_for_await_fused(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 1;
    if (likely(JS_IsUndefined(sp[-1]) && JS_VALUE_GET_TAG(sp[-3]) == JS_TAG_OBJECT &&
               !js_check_stack_overflow(ctx->rt, 512))) {
        JSObject *mp = JS_VALUE_GET_OBJ(sp[-3]);
        if (likely(mp->class_id == JS_CLASS_C_FUNCTION &&
                   mp->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                   mp->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ASYNC_GEN_NEXT &&
                   mp->u.cfunc.magic == 0 && mp->u.cfunc.realm == ctx)) {
            if (likely(ctx->interrupt_counter > 1)) {
                --ctx->interrupt_counter;
            } else if (unlikely(js_poll_interrupts(ctx))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            JSValue out_v = JS_UNDEFINED;
            int out_done = 0;
            int urc = tjit_step_async_gen_unboxed(ctx, sp[-4], &out_v, &out_done);
            if (likely(urc == 2)) {
                if (out_done) {
                    JS_FreeValue(ctx, sp[-4]);
                    sp[-4] = JS_UNDEFINED;
                }
                sp[-1] = out_v;
                sp[0] = JS_NewBool(ctx, out_done);
                st->sp = sp + 1;
                return 2;
            }
            if (urc == 1) {
                if (unlikely(JS_IsException(out_v))) {
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                sp[-1] = out_v;
                return 0;
            }
        }
    }
    return tjit_slow_iterator_next(st);
}

static __maybe_unused int tjit_slow_iterator_get_value_done(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    JSValue obj = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && qjs_tjit_pools_allowed(rt))) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        QJSFastValuePools *fp = rt->fast_pools;
        if (likely(fp && fp->iter_result_shape && p->shape == fp->iter_result_shape &&
                   !p->is_exotic && JS_VALUE_GET_TAG(p->prop[1].u.value) == JS_TAG_BOOL)) {
            int done = JS_VALUE_GET_BOOL(p->prop[1].u.value);
            JSValue val;
            if (likely(JS_REF_COUNT(p) == 1 && !p->first_weak_ref && !rt->in_free &&
                       !rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(rt))) {
                val = p->prop[0].u.value;
                p->prop[0].u.value = JS_UNDEFINED;
                list_del(&p->header.link);
                JS_REF_COUNT(p->shape)--;
                p->shape = NULL;
                if (unlikely(!tjit_try_recycle_plain_obj(rt, p, p->prop))) {
                    p->shape = js_dup_shape(fp->iter_result_shape);
                    list_add(&p->header.link, &rt->gc_obj_list);
                    JS_FreeValue(ctx, obj);
                }
            } else {
                val = js_dup(p->prop[0].u.value);
                JS_FreeValue(ctx, obj);
            }
            sp[-1] = val;
            sp[0] = js_bool(done);
            if (done) {
                JS_FreeValue(ctx, sp[-4]);
                sp[-4] = JS_UNDEFINED;
            }
            st->sp = sp + 1;
            return 0;
        }
    }
#endif
    st->sf->cur_pc = st->pc + 1;
    if (unlikely(js_iterator_get_value_done(ctx, sp))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    st->sp = sp + 1;
    return 0;
}

static __maybe_unused int tjit_slow_iterator_call(TJitState *st, uint32_t flags)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (unlikely(JS_VALUE_GET_TAG(sp[-3]) == TJIT_TAG_FAST_ARR_ITER)) {
        if (tjit_materialize_fast_arr_iter(ctx, sp - 4) < 0)
            return 1;
    }
    st->sf->cur_pc = st->pc + 2;
    JSValue method = JS_GetProperty(ctx, sp[-4], (flags & 1u) ? JS_ATOM_throw : JS_ATOM_return);
    if (unlikely(JS_IsException(method))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    bool ret_flag;
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        ret_flag = true;
    } else {
        JSValue ret = (flags & 2u) ? JS_CallFree(ctx, method, sp[-4], 0, NULL)
                                   : JS_CallFree(ctx, method, sp[-4], 1, (JSValueConst *)(sp - 1));
        if (unlikely(JS_IsException(ret))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        JS_FreeValue(ctx, sp[-1]);
        sp[-1] = ret;
        ret_flag = false;
    }
    sp[0] = js_bool(ret_flag);
    st->sp = sp + 1;
    return 0;
}

static __maybe_unused int tjit_slow_for_of_start(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue op1 = sp[-1];
    if (likely(JS_VALUE_GET_TAG(op1) == JS_TAG_OBJECT && st->pc[1] != OP_drop)) {
        JSObject *arr = JS_VALUE_GET_OBJ(op1);
        TJitRuntime *jrt = ctx->rt->tjit_rt;
        if (likely((ctx->rt->malloc_state.malloc_limit == 0 ||
                    ctx->rt->malloc_state.malloc_limit == (size_t)-1) &&
                   arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                   (arr->shape->prop_count == 1 || arr->shape == ctx->regexp_result_shape) &&
                   JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) &&
                   arr->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
                   JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT &&
                   JS_VALUE_GET_INT(arr->prop[0].u.value) == (int32_t)arr->u.array.count &&
                   tjit_array_iter_intact(ctx, jrt) && tjit_iter_proto_no_return(ctx, jrt))) {
            /* Keep arr in sp[-1] (ownership preserved), zero ArrayIterator allocation! */
            sp[0] = JS_MKVAL(TJIT_TAG_FAST_ARR_ITER, 0);
            sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
            st->sp = sp + 2;
            return 0;
        }
    }
    if (likely(JS_VALUE_GET_TAG(op1) == JS_TAG_OBJECT && ctx->interrupt_counter > 1)) {
        JSObject *mo = JS_VALUE_GET_OBJ(op1);
        TJitRuntime *jrt = ctx->rt->tjit_rt;
        if ((mo->class_id == JS_CLASS_MAP_ITERATOR || mo->class_id == JS_CLASS_SET_ITERATOR) &&
            !mo->is_exotic && mo->shape->prop_count == 0 && mo->u.opaque != NULL &&
            JS_IsObject(ctx->class_proto[mo->class_id]) &&
            mo->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[mo->class_id]) &&
            JS_IsObject(ctx->iterator_proto) &&
            mo->shape->proto->shape->proto == JS_VALUE_GET_OBJ(ctx->iterator_proto) &&
            tjit_gen_iter_intact(ctx, jrt) &&
            (mo->class_id == JS_CLASS_MAP_ITERATOR ? tjit_map_iter_intact(ctx, jrt)
                                                   : tjit_set_iter_intact(ctx, jrt))) {
            --ctx->interrupt_counter;
            JSObject *nx =
                (JSObject *)(mo->class_id == JS_CLASS_MAP_ITERATOR ? jrt->miter_next_obj
                                                                   : jrt->siter_next_obj);
            JS_REF_COUNT(nx)++;
            sp[0] = JS_MKPTR(JS_TAG_OBJECT, nx);
            sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
            st->sp = sp + 2;
            return 0;
        }
        if (mo->class_id == JS_CLASS_ARRAY_ITERATOR && !mo->is_exotic &&
            mo->shape->prop_count == 0 && mo->u.array_iterator_data != NULL &&
            JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]) &&
            mo->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]) &&
            JS_IsObject(ctx->iterator_proto) &&
            mo->shape->proto->shape->proto == JS_VALUE_GET_OBJ(ctx->iterator_proto) &&
            tjit_gen_iter_intact(ctx, jrt) && tjit_array_iter_intact(ctx, jrt)) {
            --ctx->interrupt_counter;
            JSObject *nx = (JSObject *)jrt->arr_next_fn;
            JS_REF_COUNT(nx)++;
            sp[0] = JS_MKPTR(JS_TAG_OBJECT, nx);
            sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
            st->sp = sp + 2;
            return 0;
        }
        if (mo->class_id == JS_CLASS_GENERATOR && !mo->is_exotic && mo->shape->prop_count == 0 &&
            mo->shape->proto != NULL && JS_IsObject(ctx->class_proto[JS_CLASS_GENERATOR]) &&
            tjit_gen_iter_intact(ctx, jrt)) {
            JSObject *gp = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_GENERATOR]);
            JSObject *mp = mo->shape->proto;
            JSProperty *dummy_pr = NULL;
            if (mp == gp || (!mp->is_exotic && mp->shape != NULL && mp->shape->proto == gp &&
                             (mp->shape->prop_count == 0 ||
                              (!find_own_property(&dummy_pr, mp, JS_ATOM_Symbol_iterator) &&
                               !find_own_property(&dummy_pr, mp, JS_ATOM_next))))) {
                --ctx->interrupt_counter;
                JSObject *nx = (JSObject *)jrt->gen_iter_next_obj;
                JS_REF_COUNT(nx)++;
                sp[0] = JS_MKPTR(JS_TAG_OBJECT, nx);
                sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
                st->sp = sp + 2;
                return 0;
            }
        }
        if (mo->class_id == JS_CLASS_MAP && !mo->is_exotic && mo->shape->prop_count == 0 &&
            mo->u.opaque != NULL && JS_IsObject(ctx->class_proto[JS_CLASS_MAP]) &&
            mo->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_MAP]) &&
            tjit_map_iter_intact(ctx, jrt)) {
            --ctx->interrupt_counter;
            JSValue it_obj = JS_NewObjectClass(ctx, JS_CLASS_MAP_ITERATOR);
            if (unlikely(JS_IsException(it_obj))) {
                tjit_ensure_leaf_sf_pc(st, 1);
                return 1;
            }
            TJitMapIterLayout *it = (TJitMapIterLayout *)js_malloc(ctx, sizeof(TJitMapIterLayout));
            if (unlikely(!it)) {
                tjit_ensure_leaf_sf_pc(st, 1);
                JS_FreeValue(ctx, it_obj);
                return 1;
            }
            it->obj = op1;
            it->kind = JS_ITERATOR_KIND_KEY_AND_VALUE;
            it->cur_record = NULL;
            JS_VALUE_GET_OBJ(it_obj)->u.opaque = it;
            JSObject *nx = (JSObject *)jrt->miter_next_obj;
            JS_REF_COUNT(nx)++;
            sp[-1] = it_obj;
            sp[0] = JS_MKPTR(JS_TAG_OBJECT, nx);
            sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
            st->sp = sp + 2;
            return 0;
        }
        if (mo->class_id == JS_CLASS_SET && !mo->is_exotic && mo->shape->prop_count == 0 &&
            mo->u.opaque != NULL && JS_IsObject(ctx->class_proto[JS_CLASS_SET]) &&
            mo->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_SET]) &&
            tjit_set_iter_intact(ctx, jrt)) {
            --ctx->interrupt_counter;
            JSValue it_obj = JS_NewObjectClass(ctx, JS_CLASS_SET_ITERATOR);
            if (unlikely(JS_IsException(it_obj))) {
                tjit_ensure_leaf_sf_pc(st, 1);
                return 1;
            }
            TJitMapIterLayout *it = (TJitMapIterLayout *)js_malloc(ctx, sizeof(TJitMapIterLayout));
            if (unlikely(!it)) {
                tjit_ensure_leaf_sf_pc(st, 1);
                JS_FreeValue(ctx, it_obj);
                return 1;
            }
            it->obj = op1;
            it->kind = JS_ITERATOR_KIND_KEY;
            it->cur_record = NULL;
            JS_VALUE_GET_OBJ(it_obj)->u.opaque = it;
            JSObject *nx = (JSObject *)jrt->siter_next_obj;
            JS_REF_COUNT(nx)++;
            sp[-1] = it_obj;
            sp[0] = JS_MKPTR(JS_TAG_OBJECT, nx);
            sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
            st->sp = sp + 2;
            return 0;
        }
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    if (unlikely(js_for_of_start(ctx, sp, false)))
        return 1;
    sp[1] = JS_MKVAL(JS_TAG_CATCH_OFFSET, 0);
    st->sp = sp + 2;
    return 0;
}

static inline JSValue tjit_for_of_alloc_pair(JSContext *ctx, TJitRuntime *jrt_fo, JSValue e0,
                                             JSValue e1)
{
#if !defined(FORCE_GC_AT_MALLOC)
    if (likely(jrt_fo && jrt_fo->enabled && qjs_tjit_pools_allowed(ctx->rt) &&
               jrt_fo->arr_pool_ctx == (void *)ctx && jrt_fo->arr_pool_n > 0 &&
               ctx->rt->malloc_state.malloc_limit == 0 && ctx->array_shape &&
               ctx->array_shape->is_hashed && ctx->array_shape->prop_count == 1)) {
        JSObject *pa = (JSObject *)jrt_fo->arr_pool[--jrt_fo->arr_pool_n];
        pa->shape = js_dup_shape(ctx->array_shape);
        pa->class_id = JS_CLASS_ARRAY;
        pa->extensible = true;
        pa->free_mark = 0;
        pa->is_exotic = 1;
        pa->fast_array = 1;
        pa->is_constructor = 0;
        pa->is_uncatchable_error = 0;
        pa->tmp_mark = 0;
        pa->is_HTMLDDA = 0;
        pa->is_prototype = 0;
        pa->turbo_obj_flags &= 32u;
        pa->first_weak_ref = NULL;
        pa->prop[0].u.value = JS_NewInt32(ctx, 2);
        pa->u.array.u1.size = 8;
        pa->u.array.count = 2;
        pa->u.array.u.values[0] = e0;
        pa->u.array.u.values[1] = e1;
        JS_REF_COUNT(pa) = 1;
        add_gc_object(ctx->rt, &pa->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        return JS_MKPTR(JS_TAG_OBJECT, pa);
    }
#endif
    JSValue pair_els[2] = {e0, e1};
    JSValue iv = tjit_json_alloc_arr_fast(ctx, 2, pair_els);
    if (unlikely(JS_IsException(iv))) {
        JS_FreeValue(ctx, pair_els[0]);
        JS_FreeValue(ctx, pair_els[1]);
    }
    return iv;
}

/* AH2: Zero-JSStackFrame direct Map/Set for-of step helper.
 * Returns: 0 = yielded (sp_out[0] = val, sp_out[1] = false),
 *          2 = done    (sp_iter[0] = undefined, sp_out[0] = undefined, sp_out[1] = true),
 *          1 = fallback to slow path, -1 = exception thrown. */
static __maybe_unused __attribute__((hot)) int
tjit_for_of_next_map_set_direct(JSContext *ctx, JSValue *sp_iter, JSValue *sp_out)
{
    if (unlikely(JS_VALUE_GET_TAG(sp_iter[0]) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(sp_iter[1]) != JS_TAG_OBJECT))
        return 1;
    JSObject *mp = JS_VALUE_GET_OBJ(sp_iter[1]);
    if (unlikely(mp->class_id != JS_CLASS_C_FUNCTION ||
                 mp->u.cfunc.cproto != JS_CFUNC_iterator_next ||
                 mp->u.cfunc.c_function.iterator_next != js_map_iterator_next ||
                 (uint32_t)mp->u.cfunc.magic > 1u))
        return 1;
    int m_magic = mp->u.cfunc.magic;
    JSObject *ito = JS_VALUE_GET_OBJ(sp_iter[0]);
    if (unlikely(ito->class_id != (uint16_t)(JS_CLASS_MAP_ITERATOR + m_magic) ||
                 ito->u.opaque == NULL))
        return 1;
    TJitMapIterLayout *it = (TJitMapIterLayout *)ito->u.opaque;
    if (JS_IsUndefined(it->obj)) {
    ms_done:
        tjit_dec_or_free_val(ctx, sp_iter[0]);
        sp_iter[0] = JS_UNDEFINED;
        sp_out[0] = JS_UNDEFINED;
        sp_out[1] = JS_TRUE;
        return 2;
    }
    if (unlikely(JS_VALUE_GET_TAG(it->obj) != JS_TAG_OBJECT))
        return 1;
    JSObject *mobj = JS_VALUE_GET_OBJ(it->obj);
    if (unlikely(mobj->class_id != (uint16_t)(JS_CLASS_MAP + m_magic) || mobj->u.opaque == NULL))
        return 1;
    JSMapState *ms = (JSMapState *)mobj->u.opaque;
    struct list_head *el;
    JSMapRecord *mr;
    if (!it->cur_record) {
        el = ms->records.next;
    } else {
        mr = it->cur_record;
        el = mr->link.next;
        map_decref_record(ctx->rt, mr);
    }
    for (;;) {
        if (el == &ms->records) {
            it->cur_record = NULL;
            tjit_dec_or_free_val(ctx, it->obj);
            it->obj = JS_UNDEFINED;
            goto ms_done;
        }
        mr = list_entry(el, JSMapRecord, link);
        if (likely(!mr->empty))
            break;
        el = mr->link.next;
    }
    mr->ref_count++;
    it->cur_record = mr;
    JSValue iv;
    if (it->kind == JS_ITERATOR_KIND_KEY) {
        iv = JS_DupValue(ctx, mr->key);
    } else if (it->kind == JS_ITERATOR_KIND_VALUE) {
        iv = JS_DupValue(ctx, mr->value);
    } else {
        iv = tjit_for_of_alloc_pair(ctx, ctx->rt->tjit_rt, JS_DupValue(ctx, mr->key),
                                    JS_DupValue(ctx, mr->value));
        if (unlikely(JS_IsException(iv))) {
            tjit_dec_or_free_val(ctx, sp_iter[0]);
            sp_iter[0] = JS_UNDEFINED;
            return -1;
        }
    }
    sp_out[0] = iv;
    sp_out[1] = JS_FALSE;
    return 0;
}

static inline __maybe_unused int tjit_std_iter_proto_has_no_return(JSContext *ctx, uint16_t cid)
{
    if (unlikely(!JS_IsObject(ctx->class_proto[cid])))
        return 0;
    JSObject *ip = JS_VALUE_GET_OBJ(ctx->class_proto[cid]);
    if (unlikely(ip->is_exotic))
        return 0;
    JSProperty *rpr = NULL;
    if (unlikely(find_own_property(&rpr, ip, JS_ATOM_return) != NULL))
        return 0;
    if (likely(tjit_iter_proto_no_return(ctx, ctx->rt->tjit_rt) &&
               JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]) &&
               ip->shape->proto ==
                   JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR])->shape->proto))
        return 1;
    JSObject *itp = ip->shape->proto;
    JSObject *obp = itp ? itp->shape->proto : NULL;
    if (unlikely(!itp || itp->is_exotic || !obp || obp->is_exotic || obp->shape->proto != NULL))
        return 0;
    return !find_own_property(&rpr, itp, JS_ATOM_return) &&
           !find_own_property(&rpr, obp, JS_ATOM_return);
}

static __maybe_unused int tjit_slow_for_of_next(TJitState *st, uint32_t depth)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int offset = -3 - (int)depth;
    if (JS_VALUE_GET_TAG(sp[offset + 1]) == TJIT_TAG_FAST_ARR_ITER) {
        if (JS_IsUndefined(sp[offset])) {
            sp[0] = JS_UNDEFINED;
            sp[1] = JS_TRUE;
            st->sp = sp + 2;
            return 0;
        }
        JSObject *arr = JS_VALUE_GET_OBJ(sp[offset]);
        uint32_t idx = (uint32_t)JS_VALUE_GET_INT(sp[offset + 1]);
        if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                   (arr->shape->prop_count == 1 || arr->shape == ctx->regexp_result_shape) &&
                   JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) &&
                   arr->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
                   JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT &&
                   JS_VALUE_GET_INT(arr->prop[0].u.value) == (int32_t)arr->u.array.count &&
                   tjit_array_iter_intact(ctx, ctx->rt->tjit_rt))) {
            if (idx < arr->u.array.count) {
                sp[offset + 1] = JS_MKVAL(TJIT_TAG_FAST_ARR_ITER, (int32_t)(idx + 1u));
                sp[0] = JS_DupValue(ctx, arr->u.array.u.values[idx]);
                sp[1] = JS_FALSE;
                st->sp = sp + 2;
                return 0;
            }
            tjit_dec_or_free_val(ctx, sp[offset]);
            sp[offset] = JS_UNDEFINED;
            sp[0] = JS_UNDEFINED;
            sp[1] = JS_TRUE;
            st->sp = sp + 2;
            return 0;
        }
        if (unlikely(tjit_materialize_fast_arr_iter(ctx, &sp[offset]) < 0)) {
            tjit_ensure_leaf_sf_pc(st, 2);
            return 1;
        }
    }
    /* AH2: Zero-JSStackFrame Map/Set & Array iterator steps before tjit_ensure_leaf_sf_pc! */
    if (likely(JS_VALUE_GET_TAG(sp[offset]) == JS_TAG_OBJECT &&
               JS_VALUE_GET_TAG(sp[offset + 1]) == JS_TAG_OBJECT)) {
        JSObject *mp0 = JS_VALUE_GET_OBJ(sp[offset + 1]);
        if (mp0->class_id == JS_CLASS_C_FUNCTION && mp0->u.cfunc.cproto == JS_CFUNC_iterator_next) {
            if (mp0->u.cfunc.c_function.iterator_next == js_map_iterator_next &&
                (uint32_t)mp0->u.cfunc.magic <= 1u) {
                int mrc = tjit_for_of_next_map_set_direct(ctx, &sp[offset], sp);
                if (likely(mrc == 0 || mrc == 2)) {
                    st->sp = sp + 2;
                    return 0;
                }
                if (unlikely(mrc < 0)) {
                    tjit_ensure_leaf_sf_pc(st, 2);
                    return 1;
                }
            } else if (mp0->u.cfunc.c_function.iterator_next == js_array_iterator_next &&
                       mp0->u.cfunc.magic == 0) {
                JSObject *ito = JS_VALUE_GET_OBJ(sp[offset]);
                if (likely(ito->class_id == JS_CLASS_ARRAY_ITERATOR &&
                           ito->u.array_iterator_data != NULL)) {
                    TJitArrIterLayout *it = (TJitArrIterLayout *)ito->u.array_iterator_data;
                    if (JS_IsUndefined(it->obj)) {
                    arr_fo_done:
                        tjit_dec_or_free_val(ctx, sp[offset]);
                        sp[offset] = JS_UNDEFINED;
                        sp[0] = JS_UNDEFINED;
                        sp[1] = JS_TRUE;
                        st->sp = sp + 2;
                        return 0;
                    }
                    if (likely(JS_VALUE_GET_TAG(it->obj) == JS_TAG_OBJECT)) {
                        JSObject *ao = JS_VALUE_GET_OBJ(it->obj);
                        if (likely(ao->class_id == JS_CLASS_ARRAY && ao->fast_array &&
                                   JS_VALUE_GET_TAG(ao->prop[0].u.value) == JS_TAG_INT &&
                                   (uint32_t)JS_VALUE_GET_INT(ao->prop[0].u.value) ==
                                       ao->u.array.count)) {
                            uint32_t idx = it->idx;
                            uint32_t len = ao->u.array.count;
                            if (idx >= len) {
                                tjit_dec_or_free_val(ctx, it->obj);
                                it->obj = JS_UNDEFINED;
                                goto arr_fo_done;
                            }
                            it->idx = idx + 1u;
                            JSValue iv;
                            if (it->kind == JS_ITERATOR_KIND_VALUE) {
                                iv = JS_DupValue(ctx, ao->u.array.u.values[idx]);
                            } else if (it->kind == JS_ITERATOR_KIND_KEY) {
                                iv = (idx <= (uint32_t)INT32_MAX) ? JS_NewInt32(ctx, (int32_t)idx)
                                                                  : JS_NewUint32(ctx, idx);
                            } else {
                                JSValue k0 = (idx <= (uint32_t)INT32_MAX)
                                                 ? JS_NewInt32(ctx, (int32_t)idx)
                                                 : JS_NewUint32(ctx, idx);
                                iv = tjit_for_of_alloc_pair(
                                    ctx, ctx->rt->tjit_rt, k0,
                                    JS_DupValue(ctx, ao->u.array.u.values[idx]));
                                if (unlikely(JS_IsException(iv))) {
                                    tjit_ensure_leaf_sf_pc(st, 2);
                                    JS_FreeValue(ctx, sp[offset]);
                                    sp[offset] = JS_UNDEFINED;
                                    return 1;
                                }
                            }
                            sp[0] = iv;
                            sp[1] = JS_FALSE;
                            st->sp = sp + 2;
                            return 0;
                        }
                    }
                }
            }
        }
    }
    tjit_ensure_leaf_sf_pc(st, 2);
    if (likely(JS_VALUE_GET_TAG(sp[offset]) == JS_TAG_OBJECT &&
               JS_VALUE_GET_TAG(sp[offset + 1]) == JS_TAG_OBJECT)) {
        JSObject *mp = JS_VALUE_GET_OBJ(sp[offset + 1]);
        TJitRuntime *jrt_fo = ctx->rt->tjit_rt;
        if ((jrt_fo && mp == (JSObject *)jrt_fo->gen_next_cfunc_obj) ||
            (mp->class_id == JS_CLASS_C_FUNCTION && mp->u.cfunc.cproto == JS_CFUNC_iterator_next &&
             mp->u.cfunc.c_function.iterator_next == js_generator_next && mp->u.cfunc.magic == 0)) {
            int gres = tjit_for_of_next_gen_direct(ctx, sp, offset);
            if (likely(gres == 0)) {
                st->sp = sp + 2;
                return 0;
            }
            if (unlikely(gres < 0))
                return 1;
        }
    }
    if (unlikely(js_for_of_next(ctx, sp, offset)))
        return 1;
    st->sp = sp + 2;
    return 0;
}

static __maybe_unused int tjit_slow_iterator_close(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (JS_VALUE_GET_TAG(sp[-2]) == TJIT_TAG_FAST_ARR_ITER) {
        if (likely(JS_IsUndefined(sp[-3]) || tjit_iter_proto_no_return(ctx, ctx->rt->tjit_rt))) {
            tjit_dec_or_free_val(ctx, sp[-3]);
            st->sp = sp - 3;
            return 0;
        }
        if (unlikely(tjit_materialize_fast_arr_iter(ctx, &sp[-3]) < 0)) {
            tjit_ensure_leaf_sf_pc(st, 1);
            st->sp = sp - 2;
            return 1;
        }
    }
    sp--;                              /* drop catch_offset */
    tjit_dec_or_free_val(ctx, sp[-1]); /* drop next_method */
    sp--;
    if (!JS_IsUndefined(sp[-1])) {
        if (JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT) {
            JSObject *co = JS_VALUE_GET_OBJ(sp[-1]);
            uint16_t cid = co->class_id;
            if ((cid == JS_CLASS_MAP_ITERATOR || cid == JS_CLASS_SET_ITERATOR ||
                 cid == JS_CLASS_ARRAY_ITERATOR) &&
                !co->is_exotic && co->shape->prop_count == 0 &&
                JS_IsObject(ctx->class_proto[cid]) &&
                co->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[cid]) &&
                tjit_std_iter_proto_has_no_return(ctx, cid)) {
                tjit_dec_or_free_val(ctx, sp[-1]);
                st->sp = sp - 1;
                return 0;
            }
            if (tjit_close_gen_fast(ctx, sp[-1])) {
                st->sp = sp - 1;
                return 0;
            }
        }
        tjit_ensure_leaf_sf_pc(st, 1);
        if (unlikely(JS_IteratorClose(ctx, sp[-1], false))) {
            st->sp = sp;
            return 1;
        }
        tjit_dec_or_free_val(ctx, sp[-1]);
    }
    st->sp = sp - 1;
    return 0;
}

static __maybe_unused int tjit_slow_nip_catch(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue ret_val = *--sp;
    while (JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_CATCH_OFFSET &&
           ((uint32_t)JS_VALUE_GET_TAG(sp[-1]) & ~0x1ffffu) != TJIT_TAG_CATCH_BASE) {
        JS_FreeValue(ctx, *--sp);
    }
    sp[-1] = ret_val;
    st->sp = sp;
    return 0;
}

static __maybe_unused int tjit_slow_define_array_el(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 1;
    int ret = JS_DefinePropertyValueValue(ctx, sp[-3], JS_DupValue(ctx, sp[-2]), sp[-1],
                                          JS_PROP_C_W_E | JS_PROP_THROW);
    st->sp = sp - 1;
    return (ret < 0) ? 1 : 0;
}

static __maybe_unused int tjit_slow_check_object(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    JS_ThrowTypeErrorNotAnObject(st->ctx);
    return 1;
}

static __maybe_unused int tjit_slow_copy_data_props(TJitState *st, uint32_t mask)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue target = sp[-1 - (int)(mask & 3u)];
    JSValue source = sp[-1 - (int)((mask >> 2) & 7u)];
    JSValue excluded = sp[-1 - (int)((mask >> 5) & 7u)];
    if (JS_VALUE_GET_TAG(source) != JS_TAG_OBJECT)
        return 0;
    if (JS_VALUE_GET_TAG(excluded) != JS_TAG_OBJECT) {
        int cr = qjs_copy_data_properties_fast(ctx, target, source, false);
        if (likely(cr > 0))
            return 0;
        if (unlikely(cr < 0)) {
            st->sf->cur_pc = st->pc + 2;
            return 1;
        }
    }
    st->sf->cur_pc = st->pc + 2;
    return JS_CopyDataProperties(ctx, target, source, excluded, 0) ? 1 : 0;
}

static __maybe_unused int tjit_slow_define_method(TJitState *st, uint32_t atom_raw,
                                                  uint32_t packed_flags)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    int is_computed = (int)(packed_flags >> 8);
    int raw_op_flags = (int)(packed_flags & 0xffu);
    int op_flags = raw_op_flags;
    st->sf->cur_pc = st->pc + (is_computed ? 2 : 6);
    JSAtom atom;
    if (is_computed) {
        atom = JS_ValueToAtom(ctx, sp[-2]);
        if (unlikely(atom == JS_ATOM_NULL))
            return 1;
    } else {
        atom = (JSAtom)atom_raw;
    }
    JSValue obj = sp[-2 - is_computed];
    int flags =
        JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE | JS_PROP_THROW;
    if (op_flags & 4)
        flags |= JS_PROP_ENUMERABLE;
    op_flags &= 3;
    JSValue value = JS_UNDEFINED, getter = JS_UNDEFINED, setter = JS_UNDEFINED;
    if (op_flags == 0) {
        value = sp[-1];
        flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE;
    } else if (op_flags == 1) {
        getter = sp[-1];
        flags |= JS_PROP_HAS_GET;
    } else {
        setter = sp[-1];
        flags |= JS_PROP_HAS_SET;
    }
    int ret = 0;
#ifndef QJS_TURBO_NO_CORE_OVERLAY
    if (!is_computed && raw_op_flags == 0)
        ret = qjs_try_defer_method(ctx, obj, atom, value);
#endif
    if (ret == 0) {
        ret = js_method_set_properties(ctx, sp[-1], atom, flags, obj);
        if (ret >= 0)
            ret = JS_DefineProperty(ctx, obj, atom, value, getter, setter, flags);
    }
    JS_FreeValue(ctx, sp[-1]);
    if (is_computed) {
        JS_FreeAtom(ctx, atom);
        JS_FreeValue(ctx, sp[-2]);
    }
    st->sp = sp - (1 + is_computed);
    return (ret < 0) ? 1 : 0;
}

static __maybe_unused int tjit_slow_define_class(TJitState *st, uint32_t atom_raw,
                                                 uint32_t packed_flags)
{
    int is_computed = (int)(packed_flags >> 8);
    int class_flags = (int)(packed_flags & 0xffu);
    st->sf->cur_pc = st->pc + 6;
    return (js_op_define_class(st->ctx, st->sp, (JSAtom)atom_raw, class_flags, st->var_refs, st->sf,
                               is_computed) < 0)
               ? 1
               : 0;
}

static __maybe_unused int tjit_slow_close_loc(TJitState *st, uint32_t idx)
{
    close_lexical_var(st->ctx, st->b, st->sf, (int)idx);
    return 0;
}

static __maybe_unused int tjit_slow_for_in_start(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    return js_for_in_start(st->ctx, st->sp) ? 1 : 0;
}

static __maybe_unused int tjit_slow_for_in_next(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue enum_obj = sp[-1];
    if (likely(JS_VALUE_GET_TAG(enum_obj) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(enum_obj);
        if (likely(p->class_id == JS_CLASS_FOR_IN_ITERATOR)) {
            JSForInIterator *it = p->u.for_in_iterator;
            if (it->is_array) {
                if (unlikely(it->idx >= it->array_length)) {
                    sp[0] = JS_UNDEFINED;
                    sp[1] = JS_TRUE;
                    st->sp = sp + 2;
                    return 0;
                }
                if (likely(JS_VALUE_GET_TAG(it->obj) == JS_TAG_OBJECT)) {
                    JSObject *arr = JS_VALUE_GET_OBJ(it->obj);
                    if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array &&
                               it->idx < arr->u.array.count)) {
                        uint32_t idx = it->idx;
                        JSValue key;
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
                        if (likely(idx < 100u && ctx->rt->fast_pools != NULL &&
                                   (idx < 10u ||
                                    ctx->rt->fast_pools->small_int_strings[idx - 10u] != NULL))) {
                            key = qjs_int_to_string_fast(ctx, (int32_t)idx);
                        } else if (likely(idx <= (uint32_t)INT32_MAX)) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            key = qjs_int_to_string_fast(ctx, (int32_t)idx);
                        } else
#endif
                        {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            key = JS_AtomToValue(ctx, __JS_AtomFromUInt32(idx));
                        }
                        if (unlikely(JS_IsException(key))) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            return 1;
                        }
                        it->idx = idx + 1;
                        sp[0] = key;
                        sp[1] = JS_FALSE;
                        st->sp = sp + 2;
                        return 0;
                    }
                }
            } else if (it->fast_shape && JS_VALUE_GET_TAG(it->obj) == JS_TAG_OBJECT) {
                JSObject *target = JS_VALUE_GET_OBJ(it->obj);
                JSShape *fast_sh = it->fast_shape;
                if (likely(!target->is_exotic && target->shape == fast_sh)) {
                    JSShapeProperty *props = get_shape_prop(fast_sh);
                    for (;;) {
                        if (it->idx >= fast_sh->prop_count) {
                            sp[0] = JS_UNDEFINED;
                            sp[1] = JS_TRUE;
                            st->sp = sp + 2;
                            return 0;
                        }
                        JSShapeProperty *prs = &props[it->idx++];
                        JSAtom cand = prs->atom;
                        if (cand == JS_ATOM_NULL || !(prs->flags & JS_PROP_ENUMERABLE))
                            continue;
                        if (!__JS_AtomIsTaggedInt(cand) &&
                            ctx->rt->atom_array[cand]->atom_type != JS_ATOM_TYPE_STRING)
                            continue;
                        JSValue key;
                        if (__JS_AtomIsTaggedInt(cand)) {
                            uint32_t idx = __JS_AtomToUInt32(cand);
#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE
                            if (likely(idx <= (uint32_t)INT32_MAX))
                                key = qjs_int_to_string_fast(ctx, (int32_t)idx);
                            else
#endif
                                key = JS_AtomToValue(ctx, cand);
                        } else {
                            key = JS_AtomToValue(ctx, cand);
                        }
                        if (unlikely(JS_IsException(key))) {
                            tjit_ensure_leaf_sf_pc(st, 1);
                            return 1;
                        }
                        sp[0] = key;
                        sp[1] = JS_FALSE;
                        st->sp = sp + 2;
                        return 0;
                    }
                }
            }
        }
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    if (unlikely(js_for_in_next(ctx, sp)))
        return 1;
    st->sp = sp + 2;
    return 0;
}

static __maybe_unused int tjit_slow_delete(TJitState *st)
{
    st->sf->cur_pc = st->pc + 1;
    if (unlikely(js_operator_delete(st->ctx, st->sp)))
        return 1;
    st->sp--;
    return 0;
}

static __maybe_unused int tjit_slow_throw_error(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSAtom atom = (JSAtom)get_u32(st->pc + 1);
    int type = st->pc[5];
    st->sf->cur_pc = st->pc + 6;
    if (type == 0)
        JS_ThrowTypeErrorReadOnly(ctx, JS_PROP_THROW, atom);
    else if (type == 1)
        JS_ThrowSyntaxErrorVarRedeclaration(ctx, atom);
    else if (type == 2)
        JS_ThrowReferenceErrorUninitialized(ctx, atom);
    else if (type == 3)
        JS_ThrowReferenceError(ctx, "unsupported reference to 'super'");
    else if (type == 4)
        JS_ThrowTypeError(ctx, "iterator does not have a throw method");
    else
        JS_ThrowInternalError(ctx, "invalid throw var type %d", type);
    tjit_capture_backtrace_if_needed(ctx);
    return 1;
}

static __maybe_unused int tjit_slow_private_op(TJitState *st, uint32_t sub_op, uint32_t atom)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    switch (sub_op) {
    case OP_private_symbol: {
        JSValue sym = JS_NewSymbolFromAtom(ctx, (JSAtom)atom, JS_ATOM_TYPE_PRIVATE);
        if (unlikely(JS_IsException(sym))) {
            if (unlikely(st->sf == NULL))
                tjit_lazy_init_leaf_sf(st);
            st->sf->cur_pc = st->pc + 5;
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        *sp = sym;
        st->sp = sp + 1;
        return 0;
    }
    case OP_get_private_field: {
        JSValue obj = sp[-2], name = sp[-1];
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        JSValue val = JS_GetPrivateField(ctx, obj, name);
        st->sp = sp - 2;
        JS_FreeValue(ctx, name);
        JS_FreeValue(ctx, obj);
        if (unlikely(JS_IsException(val))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        sp[-2] = val;
        st->sp = sp - 1;
        return 0;
    }
    case OP_put_private_field: {
        JSValue obj = sp[-3], val = sp[-2], name = sp[-1];
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        int ret = JS_SetPrivateField(ctx, obj, name, val);
        st->sp = sp - 3;
        JS_FreeValue(ctx, name);
        JS_FreeValue(ctx, obj);
        if (unlikely(ret < 0)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        return 0;
    }
    case OP_define_private_field: {
        JSValue obj = sp[-3], name = sp[-2], val = sp[-1];
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        int ret = JS_DefinePrivateField(ctx, obj, name, val);
        st->sp = sp - 2;
        JS_FreeValue(ctx, name);
        if (unlikely(ret < 0)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        return 0;
    }
    case OP_private_in: {
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        if (unlikely(js_operator_private_in(ctx, sp))) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        st->sp = sp - 1;
        return 0;
    }
    case OP_check_brand: {
        int ret = JS_CheckBrand(ctx, sp[-2], sp[-1]);
        if (unlikely(ret <= 0)) {
            if (unlikely(st->sf == NULL))
                tjit_lazy_init_leaf_sf(st);
            st->sf->cur_pc = st->pc + 1;
            if (ret == 0)
                JS_ThrowTypeError(ctx, "invalid brand on object");
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        return 0;
    }
    case OP_add_brand: {
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        if (unlikely(JS_AddBrand(ctx, sp[-2], sp[-1]) < 0)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        JSValue v0 = sp[-2], v1 = sp[-1];
        st->sp = sp - 2;
        JS_FreeValue(ctx, v0);
        JS_FreeValue(ctx, v1);
        return 0;
    }
    case OP_set_proto: {
        JSValue proto = sp[-1];
        if (JS_IsObject(proto) || JS_IsNull(proto)) {
            if (unlikely(st->sf == NULL))
                tjit_lazy_init_leaf_sf(st);
            st->sf->cur_pc = st->pc + 1;
            if (unlikely(JS_SetPrototypeInternal(ctx, sp[-2], proto, true) < 0)) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
        }
        st->sp = sp - 1;
        JS_FreeValue(ctx, proto);
        return 0;
    }
    case OP_set_name_computed: {
        if (unlikely(st->sf == NULL))
            tjit_lazy_init_leaf_sf(st);
        st->sf->cur_pc = st->pc + 1;
        if (unlikely(JS_DefineObjectNameComputed(ctx, sp[-1], sp[-2], JS_PROP_CONFIGURABLE) < 0)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        return 0;
    }
    case OP_set_home_object:
        js_method_set_home_object(ctx, sp[-1], sp[-2]);
        return 0;
    default:
        return 1;
    }
}

static inline int tjit_is_leaf_sf_safe_helper(const void *fn_ptr)
{
    return fn_ptr == (const void *)(uintptr_t)tjit_slow_free_val ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_typeof ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_typeof_is ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_lnot ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_to_bool ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_get_var_ref ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_put_var_ref ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_push_atom_value ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_push_this ||
           fn_ptr == (const void *)(uintptr_t)tjit_fast_objlit_alloc ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_object ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_null_proto ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_for_in_next ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_define_field ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_array_from ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_fclosure ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_loc_check ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_in ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_get_length ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_get_array_el ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_get_array_el2 ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_put_array_el ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_get_field ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_put_field ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_add ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_sub ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_mul ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_mod ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_binop ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_private_op ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_for_of_next ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_regexp ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_get_var ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_put_var ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_inc_dec_loc ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_add_loc ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_post_inc_dec ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_plus ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_to_object ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_to_propkey ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_to_propkey2 ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_instanceof ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_for_of_start ||
           fn_ptr == (const void *)(uintptr_t)tjit_slow_iterator_close;
}
