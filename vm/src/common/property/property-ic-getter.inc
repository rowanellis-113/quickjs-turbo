/* Bounded frame-free getter invocation helpers shared across property IC overlays. */
#ifdef CONFIG_ATOMICS
static _Atomic unsigned char js_ic_inline_getter_mode;
static inline bool js_ic_inline_getter_enabled(void)
{
    unsigned char mode = atomic_load_explicit(&js_ic_inline_getter_mode, memory_order_relaxed);
    if (!mode) {
        mode = getenv("QJS_DISABLE_INLINE_GETTER") ? 2 : 1;
        atomic_store_explicit(&js_ic_inline_getter_mode, mode, memory_order_relaxed);
    }
    return mode == 1;
}
#else
static inline bool js_ic_inline_getter_enabled(void)
{
    return getenv("QJS_DISABLE_INLINE_GETTER") == NULL;
}
#endif

static inline bool js_ic_inline_getter_allowed(JSRuntime *rt)
{
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_use_debug_interp(rt)))
        return false;
#else
    (void)rt;
#endif
    return js_ic_inline_getter_enabled();
}

static inline bool js_ic_is_truthy_object(JSValueConst val)
{
    return JS_VALUE_GET_TAG(val) == JS_TAG_OBJECT && !JS_VALUE_GET_OBJ(val)->is_HTMLDDA;
}

static inline bool js_ic_is_get_exotic(const JSObject *p)
{
    return p->is_exotic && p->class_id != JS_CLASS_ARRAY;
}

static JSValue js_ic_invoke_c_getter(JSContext *ctx, JSObject *getter, JSValueConst this_obj)
{
    int cproto = getter->u.cfunc.cproto;
    JSStackFrame sf_c;
    JSValue gf, res;
#ifdef ENABLE_DUMPS
    if (unlikely(ctx->rt->dump_flags != 0))
        goto fallback;
#endif
    if (unlikely(ctx->interrupt_counter <= 1 || js_check_stack_overflow(ctx->rt, 512)))
        goto fallback;
    ctx->interrupt_counter--;
    memset(&sf_c, 0, sizeof(sf_c));
    sf_c.prev_frame = ctx->rt->current_stack_frame;
    sf_c.cur_func = JS_MKPTR(JS_TAG_OBJECT, getter);
    ctx->rt->current_stack_frame = &sf_c;
    gf = js_dup(JS_MKPTR(JS_TAG_OBJECT, getter));
    if (cproto == JS_CFUNC_getter)
        res = getter->u.cfunc.c_function.getter(getter->u.cfunc.realm, this_obj);
    else
        res = getter->u.cfunc.c_function.getter_magic(getter->u.cfunc.realm, this_obj,
                                                      getter->u.cfunc.magic);
    ctx->rt->current_stack_frame = sf_c.prev_frame;
    JS_FreeValue(ctx, gf);
    return res;
fallback:
    return JS_CallFree(ctx, js_dup(JS_MKPTR(JS_TAG_OBJECT, getter)), this_obj, 0, NULL);
}

static inline bool js_ic_parse_get_var_ref(const uint8_t *code, int len, int *pos,
                                           uint32_t *out_idx)
{
    int p = *pos;
    if (p >= len)
        return false;
    uint8_t op = code[p];
    if (op >= OP_get_var_ref0 && op <= OP_get_var_ref3) {
        *out_idx = (uint32_t)(op - OP_get_var_ref0);
        *pos = p + 1;
        return true;
    }
    if ((op == OP_get_var_ref || op == OP_get_var_ref_check) && p + 3 <= len) {
        *out_idx = get_u16(code + p + 1);
        *pos = p + 3;
        return true;
    }
    return false;
}

static inline bool js_ic_parse_cond_jump(const uint8_t *code, int len, int *pos, uint8_t op8,
                                         uint8_t op32, int *out_tgt)
{
    int p = *pos;
    if (p >= len)
        return false;
    if (code[p] == op8 && p + 2 <= len) {
        int tgt = p + 1 + (int8_t)code[p + 1];
        if (tgt > p + 1 && tgt < len) {
            *pos = p + 2;
            *out_tgt = tgt;
            return true;
        }
        return false;
    }
    if (code[p] == op32 && p + 5 <= len) {
        int64_t tgt64 = (int64_t)p + 1 + (int32_t)get_u32(code + p + 1);
        if (tgt64 > p + 4 && tgt64 < len) {
            *pos = p + 5;
            *out_tgt = (int)tgt64;
            return true;
        }
        return false;
    }
    return false;
}

static inline bool js_ic_match_this_prefix(const uint8_t *code, int len, int *pos, bool *has_loc0)
{
    if (len < 3 || code[0] != OP_push_this)
        return false;
    if (code[1] == OP_put_loc0 && code[2] == OP_get_loc0) {
        *has_loc0 = true;
        *pos = 3;
        return true;
    }
    *has_loc0 = false;
    *pos = 1;
    return true;
}

static inline bool js_ic_match_private_return_tail(const uint8_t *code, int len, int p,
                                                   bool has_loc0, uint32_t vidx)
{
    uint32_t vidx2;
    if (p >= len)
        return false;
    if (code[p] == OP_push_this || (has_loc0 && code[p] == OP_get_loc0))
        p++;
    else
        return false;
    if (!js_ic_parse_get_var_ref(code, len, &p, &vidx2) || vidx2 != vidx)
        return false;
    return p + 2 == len && code[p] == OP_get_private_field && code[p + 1] == OP_return;
}

static inline bool js_ic_match_direct_private_getter(const uint8_t *code, int len,
                                                     uint32_t *out_vidx)
{
    int p = 0;
    bool has_loc0 = false;
    uint32_t vidx = 0;
    if (!js_ic_match_this_prefix(code, len, &p, &has_loc0))
        return false;
    if (!js_ic_parse_get_var_ref(code, len, &p, &vidx))
        return false;
    if (p + 2 == len && code[p] == OP_get_private_field && code[p + 1] == OP_return) {
        *out_vidx = vidx;
        return true;
    }
    return false;
}

#include "src/common/internal/rt-fast-cache.h"
#include "src/common/property/length-cache.h"

#if QJS_ENABLE_NATIVE_LENGTH_CACHE
_Static_assert(QJS_RT_FAST_CACHE_LENGTH == QJS_LENGTH_CACHE_SLOT, "QjsLengthCacheEntry slot index");
#if defined(__LP64__) || defined(_WIN64)
_Static_assert(sizeof(QjsLengthCacheEntry) == 32 && offsetof(QjsLengthCacheEntry, shape) == 0 &&
                   offsetof(QjsLengthCacheEntry, mega_epoch) == 8 &&
                   offsetof(QjsLengthCacheEntry, ctx) == 16 &&
                   offsetof(QjsLengthCacheEntry, payload) == 24 &&
                   offsetof(QjsLengthCacheEntry, kind) == 28,
               "QjsLengthCacheEntry native ABI layout");
_Static_assert(offsetof(JSRuntime, property_ic_mode) == offsetof(JSRuntime, property_ic_epoch) + 8,
               "JSRuntime property_ic_mode offset");
_Static_assert(offsetof(JSRuntime, property_ic_mega_epoch) ==
                   offsetof(JSRuntime, property_ic_epoch) + 40,
               "JSRuntime property_ic_mega_epoch offset");
_Static_assert(offsetof(JSRuntime, fast_cache_slots) == offsetof(JSRuntime, property_ic_epoch) + 48,
               "JSRuntime fast_cache_slots offset");
#if !defined(_WIN32)
_Static_assert(offsetof(JSRuntime, can_block) % 4 == 0 &&
                   offsetof(JSRuntime, shape_hash_bits) == offsetof(JSRuntime, can_block) + 4,
               "JSRuntime can_block/dump_flags 32-bit word layout");
#endif
#endif

static void js_len_cache_install(JSContext *ctx, JSObject *receiver, int32_t payload, uint32_t kind)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!rt || rt->property_ic_mode != 1 || !rt->property_ic_mega_epoch ||
                 receiver->is_exotic || receiver->class_id == JS_CLASS_ARGUMENTS ||
                 receiver->class_id == JS_CLASS_MAPPED_ARGUMENTS || !receiver->shape))
        return;
#ifdef ENABLE_DUMPS
    if (unlikely(rt->dump_flags != 0))
        return;
#endif
    QjsLengthCacheEntry *tab = (QjsLengthCacheEntry *)qjs_rt_fast_cache_get(
        rt, QJS_RT_FAST_CACHE_LENGTH, 64u * sizeof(QjsLengthCacheEntry));
    if (unlikely(!tab))
        return;
    QjsLengthCacheEntry *e = &tab[((uintptr_t)receiver->shape >> 6) & 63u];
    e->shape = receiver->shape;
    e->mega_epoch = rt->property_ic_mega_epoch;
    e->ctx = ctx;
    e->payload = payload;
    e->kind = kind;
}
#else
static inline void js_len_cache_install(JSContext *ctx, JSObject *receiver, int32_t payload,
                                        uint32_t kind)
{
    (void)ctx;
    (void)receiver;
    (void)payload;
    (void)kind;
}
#endif

static inline bool js_ic_read_closure_symbol_prop_slot(JSContext *ctx, JSObject *receiver,
                                                       JSObject *getter, JSFunctionBytecode *gb,
                                                       uint32_t vidx, JSValue *out_val,
                                                       uint32_t *out_slot)
{
    if (vidx >= gb->closure_var_count || !getter->u.func.var_refs || !getter->u.func.var_refs[vidx])
        return false;
    JSValue sym = *getter->u.func.var_refs[vidx]->pvalue;
    if (unlikely(JS_VALUE_GET_TAG(sym) != JS_TAG_SYMBOL))
        return false;
    JSAtom atom = js_symbol_to_atom(ctx, sym);
    JSProperty *pr;
    JSShapeProperty *prs = find_own_property(&pr, receiver, atom);
    if (likely(prs && !(prs->flags & JS_PROP_TMASK) && !JS_IsUninitialized(pr->u.value))) {
        *out_val = pr->u.value;
        if (out_slot)
            *out_slot = (uint32_t)(pr - receiver->prop);
        return true;
    }
    return false;
}

static inline bool js_ic_read_closure_symbol_prop(JSContext *ctx, JSObject *receiver,
                                                  JSObject *getter, JSFunctionBytecode *gb,
                                                  uint32_t vidx, JSValue *out_val)
{
    return js_ic_read_closure_symbol_prop_slot(ctx, receiver, getter, gb, vidx, out_val, NULL);
}

/* F3.2: Frame-free fast path for ES2022 #private and Symbol lazy/guarded getters:
 * - return this.#field
 * - if (#field in this) return this.#field
 * - this.#field ??= ...; return this.#field / return this.#field ??= ...
 * - this.#field ||= ...; return this.#field / return this.#field ||= ...
 * - if (this.#field) return this.#field; ...
 * - return this[kSym] ||= ... / return this[kSym] ??= ... (non-exotic receiver) */
static bool js_ic_try_closure_getter(JSContext *ctx, JSObject *receiver, JSObject *getter,
                                     JSFunctionBytecode *gb, JSValue *out, bool cache_length)
{
    const uint8_t *code = gb->byte_code_buf;
    int len = gb->byte_code_len;
    int pos = 0;
    bool has_loc0 = false;
    uint32_t vidx = 0;
    JSValue val;

    if (!js_ic_match_this_prefix(code, len, &pos, &has_loc0))
        return false;

    /* Pattern 1: Lazy #private ??= or ||= getter (Hono Context.req / Context.res). */
    if (pos < len && code[pos] == OP_dup) {
        int p = pos + 1;
        if (js_ic_parse_get_var_ref(code, len, &p, &vidx) && p + 2 < len &&
            code[p] == OP_get_private_field && code[p + 1] == OP_dup) {
            bool is_nullish = false;
            int tgt = 0;
            p += 2;
            if (p < len && code[p] == OP_is_undefined_or_null) {
                is_nullish = true;
                p++;
                if (!js_ic_parse_cond_jump(code, len, &p, OP_if_false8, OP_if_false, &tgt))
                    return false;
            } else {
                if (!js_ic_parse_cond_jump(code, len, &p, OP_if_true8, OP_if_true, &tgt))
                    return false;
            }
            bool matched = false;
            if (code[tgt] == OP_nip && tgt + 2 == len && code[tgt + 1] == OP_return) {
                matched = true;
            } else if (tgt + 2 < len && (code[tgt] == OP_nip || code[tgt] == OP_drop) &&
                       code[tgt + 1] == OP_drop &&
                       js_ic_match_private_return_tail(code, len, tgt + 2, has_loc0, vidx)) {
                matched = true;
            }
            if (matched && js_ic_read_closure_symbol_prop(ctx, receiver, getter, gb, vidx, &val)) {
                if (is_nullish ? (!JS_IsUndefined(val) && !JS_IsNull(val))
                               : js_ic_is_truthy_object(val)) {
                    ctx->interrupt_counter--;
                    *out = js_dup(val);
                    return true;
                }
            }
        }
        return false;
    }

    int p = pos;
    if (!js_ic_parse_get_var_ref(code, len, &p, &vidx))
        return false;

    /* Pattern 2: Direct #private getter or guarded `if (this.#field) return this.#field`. */
    if (p < len && code[p] == OP_get_private_field) {
        p++;
        if (p + 1 == len && code[p] == OP_return) {
            uint32_t slot = 0;
            if (js_ic_read_closure_symbol_prop_slot(ctx, receiver, getter, gb, vidx, &val, &slot)) {
                if (unlikely(cache_length) && gb->closure_var && gb->closure_var[vidx].is_const &&
                    (JS_VALUE_GET_TAG(val) == JS_TAG_INT ||
                     JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(val)))) {
                    js_len_cache_install(ctx, receiver, (int32_t)(slot * sizeof(JSProperty)), 2u);
                }
                ctx->interrupt_counter--;
                *out = js_dup(val);
                return true;
            }
            return false;
        }
        int else_tgt = 0;
        if (js_ic_parse_cond_jump(code, len, &p, OP_if_false8, OP_if_false, &else_tgt) &&
            js_ic_match_private_return_tail(code, else_tgt, p, has_loc0, vidx)) {
            if (js_ic_read_closure_symbol_prop(ctx, receiver, getter, gb, vidx, &val) &&
                js_ic_is_truthy_object(val)) {
                ctx->interrupt_counter--;
                *out = js_dup(val);
                return true;
            }
        }
        return false;
    }

    /* Pattern 2b: Guarded private-in getter: if (#field in this) return this.#field */
    if (p < len && code[p] == OP_private_in) {
        int else_tgt = 0;
        p++;
        if (js_ic_parse_cond_jump(code, len, &p, OP_if_false8, OP_if_false, &else_tgt) &&
            js_ic_match_private_return_tail(code, else_tgt, p, has_loc0, vidx)) {
            uint32_t slot = 0;
            if (js_ic_read_closure_symbol_prop_slot(ctx, receiver, getter, gb, vidx, &val, &slot)) {
                if (unlikely(cache_length) && gb->closure_var && gb->closure_var[vidx].is_const &&
                    (JS_VALUE_GET_TAG(val) == JS_TAG_INT ||
                     JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(val)))) {
                    js_len_cache_install(ctx, receiver, (int32_t)(slot * sizeof(JSProperty)), 2u);
                }
                ctx->interrupt_counter--;
                *out = js_dup(val);
                return true;
            }
        }
        return false;
    }

    /* Pattern 3: Lazy Symbol-keyed ||= / ??= getter (H3 H3Event.res). */
    if (!receiver->is_exotic && p + 4 < len && code[p] == OP_to_propkey2 &&
        code[p + 1] == OP_dup2 && code[p + 2] == OP_get_array_el && code[p + 3] == OP_dup) {
        bool is_nullish = false;
        int tgt = 0;
        p += 4;
        if (p < len && code[p] == OP_is_undefined_or_null) {
            is_nullish = true;
            p++;
            if (!js_ic_parse_cond_jump(code, len, &p, OP_if_false8, OP_if_false, &tgt))
                return false;
        } else {
            if (!js_ic_parse_cond_jump(code, len, &p, OP_if_true8, OP_if_true, &tgt))
                return false;
        }
        if (tgt + 3 == len && code[tgt] == OP_nip && code[tgt + 1] == OP_nip &&
            code[tgt + 2] == OP_return) {
            if (js_ic_read_closure_symbol_prop(ctx, receiver, getter, gb, vidx, &val)) {
                if (is_nullish ? (!JS_IsUndefined(val) && !JS_IsNull(val))
                               : js_ic_is_truthy_object(val)) {
                    ctx->interrupt_counter--;
                    *out = js_dup(val);
                    return true;
                }
            }
        }
    }
    return false;
}

static JSValue js_ic_invoke_getter_ex(JSContext *ctx, JSObject *receiver, JSObject *getter,
                                      JSValueConst this_obj, bool cache_length)
{
    bool allow = js_ic_inline_getter_allowed(ctx->rt) && ctx->interrupt_counter > 2;
#ifdef ENABLE_DUMPS
    if (unlikely(ctx->rt->dump_flags != 0))
        allow = false;
#endif
    if (likely(allow)) {
        if (getter->class_id == JS_CLASS_C_FUNCTION) {
            int cproto = getter->u.cfunc.cproto;
            if (cproto == JS_CFUNC_getter || cproto == JS_CFUNC_getter_magic)
                return js_ic_invoke_c_getter(ctx, getter, this_obj);
        } else if (getter->class_id == JS_CLASS_BYTECODE_FUNCTION) {
            JSFunctionBytecode *gb = getter->u.func.function_bytecode;
            if (gb->func_kind == JS_FUNC_NORMAL && !gb->is_derived_class_constructor &&
                gb->arg_count == 0 && gb->var_ref_count == 0 && gb->realm == ctx) {
                if (gb->closure_var_count > 0) {
                    JSValue fast_res;
                    if (js_ic_try_closure_getter(ctx, receiver, getter, gb, &fast_res,
                                                 cache_length))
                        return fast_res;
                } else {
                    const uint8_t *code = gb->byte_code_buf;
                    int len = gb->byte_code_len;
                    if (gb->var_count == 1 && len == 9 && code[0] == OP_push_this &&
                        code[1] == OP_put_loc0 && code[2] == OP_get_loc0 &&
                        code[3] == OP_get_field && code[8] == OP_return && !receiver->is_exotic) {
                        JSProperty *pr2;
                        JSShapeProperty *prs2 =
                            find_own_property(&pr2, receiver, get_u32(code + 4));
                        if (prs2 && !(prs2->flags & JS_PROP_TMASK) &&
                            !JS_IsUninitialized(pr2->u.value)) {
                            if (unlikely(cache_length) &&
                                (JS_VALUE_GET_TAG(pr2->u.value) == JS_TAG_INT ||
                                 JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(pr2->u.value)))) {
                                uint32_t slot2 = (uint32_t)(pr2 - receiver->prop);
                                js_len_cache_install(ctx, receiver,
                                                     (int32_t)(slot2 * sizeof(JSProperty)), 2u);
                            }
                            ctx->interrupt_counter--;
                            return js_dup(pr2->u.value);
                        }
                    } else if (gb->var_count == 1 && len == 14 && code[0] == OP_push_this &&
                               code[1] == OP_put_loc0 && code[2] == OP_get_loc0 &&
                               code[3] == OP_get_field && code[8] == OP_get_field &&
                               code[13] == OP_return && !receiver->is_exotic) {
                        JSProperty *pr2;
                        JSShapeProperty *prs2 =
                            find_own_property(&pr2, receiver, get_u32(code + 4));
                        if (prs2 && !(prs2->flags & JS_PROP_TMASK) &&
                            JS_VALUE_GET_TAG(pr2->u.value) == JS_TAG_OBJECT) {
                            JSObject *inner = JS_VALUE_GET_OBJ(pr2->u.value);
                            JSAtom atom2 = get_u32(code + 9);
                            if (inner->class_id == JS_CLASS_ARRAY && inner->fast_array &&
                                atom2 == JS_ATOM_length && inner->shape->prop_count >= 1) {
                                JSShapeProperty *lprop = &get_shape_prop(inner->shape)[0];
                                if (lprop->atom == JS_ATOM_length &&
                                    !(lprop->flags & JS_PROP_TMASK)) {
                                    ctx->interrupt_counter--;
                                    return js_dup(inner->prop[0].u.value);
                                }
                            } else if (!inner->is_exotic) {
                                JSObject *ip = inner;
                                for (unsigned d = 0; d <= 8 && ip; d++, ip = ip->shape->proto) {
                                    if (ip->is_exotic)
                                        break;
                                    JSProperty *pr3;
                                    JSShapeProperty *prs3 = find_own_property(&pr3, ip, atom2);
                                    if (prs3) {
                                        uint32_t tm = prs3->flags & JS_PROP_TMASK;
                                        if (!tm && !JS_IsUninitialized(pr3->u.value)) {
                                            ctx->interrupt_counter--;
                                            return js_dup(pr3->u.value);
                                        }
                                        if (tm == JS_PROP_GETSET && pr3->u.getset.getter &&
                                            pr3->u.getset.getter->class_id == JS_CLASS_C_FUNCTION &&
                                            (pr3->u.getset.getter->u.cfunc.cproto ==
                                                 JS_CFUNC_getter ||
                                             pr3->u.getset.getter->u.cfunc.cproto ==
                                                 JS_CFUNC_getter_magic)) {
                                            JSStackFrame sf_outer;
                                            JSValue ogf = js_dup(JS_MKPTR(JS_TAG_OBJECT, getter));
                                            JSValue iv = js_dup(pr2->u.value);
                                            JSValue r;
                                            memset(&sf_outer, 0, sizeof(sf_outer));
                                            sf_outer.prev_frame = ctx->rt->current_stack_frame;
                                            sf_outer.cur_func = ogf;
                                            sf_outer.cur_pc = gb->byte_code_buf + 13;
                                            ctx->rt->current_stack_frame = &sf_outer;
                                            ctx->interrupt_counter--;
                                            r = js_ic_invoke_c_getter(ctx, pr3->u.getset.getter,
                                                                      iv);
                                            ctx->rt->current_stack_frame = sf_outer.prev_frame;
                                            JS_FreeValue(ctx, iv);
                                            JS_FreeValue(ctx, ogf);
                                            return r;
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                    } else {
                        int off = -1;
                        if (gb->var_count == 1 && len >= 3 && code[0] == OP_push_this &&
                            code[1] == OP_put_loc0)
                            off = 2;
                        else if (gb->var_count == 0)
                            off = 0;
                        if (off >= 0) {
                            int rem = len - off;
                            if (rem == 1 && code[off] == OP_return_undef) {
                                ctx->interrupt_counter--;
                                return JS_UNDEFINED;
                            }
                            if (rem == 2 && code[off + 1] == OP_return) {
                                uint8_t op = code[off];
                                if (op == OP_undefined) {
                                    ctx->interrupt_counter--;
                                    return JS_UNDEFINED;
                                }
                                if (op == OP_null) {
                                    ctx->interrupt_counter--;
                                    return JS_NULL;
                                }
                                if (op == OP_push_true || op == OP_push_false) {
                                    ctx->interrupt_counter--;
                                    return JS_NewBool(ctx, op == OP_push_true);
                                }
                                if (op >= OP_push_minus1 && op <= OP_push_7) {
                                    int32_t cv = (int)op - OP_push_0;
                                    if (unlikely(cache_length))
                                        js_len_cache_install(ctx, receiver, cv, 3u);
                                    ctx->interrupt_counter--;
                                    return js_int32(cv);
                                }
                            } else if (rem == 3 && code[off] == OP_push_i8 &&
                                       code[off + 2] == OP_return) {
                                int32_t cv = (int8_t)code[off + 1];
                                if (unlikely(cache_length))
                                    js_len_cache_install(ctx, receiver, cv, 3u);
                                ctx->interrupt_counter--;
                                return js_int32(cv);
                            } else if (rem == 4 && code[off] == OP_push_i16 &&
                                       code[off + 3] == OP_return) {
                                int32_t cv = (int16_t)get_u16(code + off + 1);
                                if (unlikely(cache_length))
                                    js_len_cache_install(ctx, receiver, cv, 3u);
                                ctx->interrupt_counter--;
                                return js_int32(cv);
                            } else if (rem == 6 && code[off] == OP_push_i32 &&
                                       code[off + 5] == OP_return) {
                                int32_t cv = (int32_t)get_u32(code + off + 1);
                                if (unlikely(cache_length))
                                    js_len_cache_install(ctx, receiver, cv, 3u);
                                ctx->interrupt_counter--;
                                return js_int32(cv);
                            }
                        }
                    }
                }
            }
        }
    }
    return JS_CallFree(ctx, js_dup(JS_MKPTR(JS_TAG_OBJECT, getter)), this_obj, 0, NULL);
}

static inline JSValue js_ic_invoke_getter(JSContext *ctx, JSObject *receiver, JSObject *getter,
                                          JSValueConst this_obj)
{
    return js_ic_invoke_getter_ex(ctx, receiver, getter, this_obj, false);
}

static bool js_ic_classify_getter(JSContext *ctx, JSFunctionBytecode *b, JSObject *receiver,
                                  JSObject *holder, JSObject *getter, uint32_t holder_slot,
                                  JSPropertyICWay *fresh)
{
    if (receiver->is_exotic || !ctx->rt->property_ic_epoch)
        return false;
    if (holder != receiver && receiver != JS_VALUE_GET_OBJ(ctx->global_obj) && b->realm == ctx &&
        js_ic_inline_getter_allowed(ctx->rt) && getter->class_id == JS_CLASS_BYTECODE_FUNCTION) {
        JSFunctionBytecode *gb = getter->u.func.function_bytecode;
        if (gb->func_kind == JS_FUNC_NORMAL && !gb->is_derived_class_constructor &&
            gb->arg_count == 0 && gb->var_ref_count == 0 && gb->realm == ctx) {
            const uint8_t *code = gb->byte_code_buf;
            int len = gb->byte_code_len;
            if (gb->closure_var_count > 0) {
                uint32_t vidx = 0;
                if (gb->closure_var && getter->u.func.var_refs &&
                    js_ic_match_direct_private_getter(code, len, &vidx) &&
                    vidx < gb->closure_var_count && gb->closure_var[vidx].is_const &&
                    gb->closure_var[vidx].var_kind == JS_VAR_PRIVATE_FIELD &&
                    getter->u.func.var_refs[vidx]) {
                    JSValue sym = *getter->u.func.var_refs[vidx]->pvalue;
                    if (JS_VALUE_GET_TAG(sym) == JS_TAG_SYMBOL) {
                        JSProperty *pr2;
                        JSShapeProperty *prs2 =
                            find_own_property(&pr2, receiver, js_symbol_to_atom(ctx, sym));
                        if (prs2 && !(prs2->flags & JS_PROP_TMASK) &&
                            !JS_IsUninitialized(pr2->u.value)) {
                            fresh->shape = receiver->shape;
                            fresh->slot = (uint32_t)(pr2 - receiver->prop);
                            fresh->kind = JS_IC_GETTER_FIELD;
                            fresh->holder = holder;
                            fresh->epoch = ctx->rt->property_ic_epoch;
                            return true;
                        }
                    }
                }
            } else if (gb->var_count == 1 && len == 9 && code[0] == OP_push_this &&
                       code[1] == OP_put_loc0 && code[2] == OP_get_loc0 &&
                       code[3] == OP_get_field && code[8] == OP_return) {
                JSProperty *pr2;
                JSShapeProperty *prs2 = find_own_property(&pr2, receiver, get_u32(code + 4));
                if (prs2 && !(prs2->flags & JS_PROP_TMASK) && !JS_IsUninitialized(pr2->u.value)) {
                    fresh->shape = receiver->shape;
                    fresh->slot = (uint32_t)(pr2 - receiver->prop);
                    fresh->kind = JS_IC_GETTER_FIELD;
                    fresh->holder = holder;
                    fresh->epoch = ctx->rt->property_ic_epoch;
                    return true;
                }
            } else {
                int off = -1;
                if (gb->var_count == 1 && len == 5 && code[0] == OP_push_this &&
                    code[1] == OP_put_loc0)
                    off = 2;
                else if (gb->var_count == 0 && len == 2)
                    off = 0;
                if (off >= 0 && (code[off] == OP_push_true || code[off] == OP_push_false) &&
                    code[off + 1] == OP_return) {
                    fresh->shape = receiver->shape;
                    fresh->slot = (code[off] == OP_push_true) ? 1u : 0u;
                    fresh->kind = JS_IC_GETTER_BOOL;
                    fresh->holder = holder;
                    fresh->epoch = ctx->rt->property_ic_epoch;
                    return true;
                }
            }
        }
    }
    fresh->shape = receiver->shape;
    fresh->slot = holder_slot;
    fresh->kind = JS_IC_GETTER;
    fresh->holder = holder == receiver ? NULL : holder;
    fresh->epoch = ctx->rt->property_ic_epoch;
    return true;
}
