#include "src/common/regexp/flag-atoms.inc"

/* MIT. Intrinsic empty-string @@replace, common native/portable C.
 * Live descriptors prove that skipped gets/conversions cannot execute JS.
 * Observable hooks, reentry, ropes and sticky expressions keep the fallback.
 */
int lre_get_alloc_count(const uint8_t *bc_buf);

/* This private ablation switch is a process-start configuration. Cache its
 * first observation with the core's atomic abstraction; object/property/realm
 * guards below are still live on every call. Toolchains without core atomics
 * retain the uncached lookup and the same JavaScript semantics.
 */
static inline bool js_regexp_empty_enabled(void)
{
#ifdef CONFIG_ATOMICS
    static _Atomic unsigned char control;
    unsigned char mode = atomic_load(&control);
    if (!mode) {
        unsigned char desired = getenv("QJS_DISABLE_REGEXP_REPLACE_EMPTY") ? 2 : 1;
        if (atomic_compare_exchange_strong(&control, &mode, desired))
            mode = desired;
    }
    return mode == 1;
#else
    return !getenv("QJS_DISABLE_REGEXP_REPLACE_EMPTY");
#endif
}

static JSShapeProperty *js_regexp_empty_property(JSProperty **property, JSObject *object,
                                                 JSAtom atom)
{
    while (object && !object->is_exotic) {
        JSShapeProperty *shape = find_own_property(property, object, atom);
        if (shape)
            return shape;
        object = object->shape->proto;
    }
    return NULL;
}

#ifdef QJS_PROPERTY_IC
#if defined(__GNUC__) || defined(__clang__)
typedef struct __attribute__((__may_alias__)) js_regexp_empty_proto_cache {
#else
typedef struct js_regexp_empty_proto_cache {
#endif
    JSContext *ctx;
    uint64_t epoch;
    uint64_t mega_epoch;
    JSObject *proto;
    JSShape *proto_shape;
    JSObject *ctor_obj;
    JSObject *exec_obj;
    JSObject *flags_getter;
    JSObject *flag_getters[8];
    uint32_t proto_prop_count;
    uint32_t ctor_slot;
    uint32_t exec_slot;
    uint32_t flags_slot;
    uint32_t flag_slots[8];
} js_regexp_empty_proto_cache_t;

#ifdef QJS_UNIFIED_TLS_HEADER
#include QJS_UNIFIED_TLS_HEADER
QJS_UNIFIED_TLS_ASSERT_SLOT(js_regexp_empty_proto_cache_t, 1, REGEXP_EMPTY_CACHE,
                            "unified TLS regexp_empty_cache layout");
static inline __attribute__((always_inline)) js_regexp_empty_proto_cache_t *
js_regexp_empty_cache_tls_ptr(void)
{
    return QJS_UNIFIED_TLS_SLOT_PTR(REGEXP_EMPTY_CACHE, js_regexp_empty_proto_cache_t);
}
#else
#ifndef QJS_FAST_TLS_VAR
#if defined(_MSC_VER)
#define QJS_FAST_TLS_VAR(type, name, bytes)                                                        \
    static __declspec(thread) type name;                                                           \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#else
#define QJS_FAST_TLS_VAR(type, name, bytes)                                                        \
    static _Thread_local type name;                                                                \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#endif
#endif

QJS_FAST_TLS_VAR(js_regexp_empty_proto_cache_t, js_regexp_empty_cache, 192)
#endif
#endif

static inline bool js_regexp_empty_intrinsic_guard(JSContext *ctx, JSValueConst receiver,
                                                   JSValueConst input, int *regexp_flags,
                                                   JSProperty **last_index)
{
    static const struct {
        char name[12];
        uint8_t length;
        uint16_t mask;
        uint32_t hash;
    } flags[] = {
        /* hash_string8(name, length, JS_ATOM_TYPE_STRING), masked. */
        {"hasIndices", 10, LRE_FLAG_INDICES, 0x019d5f70u},
        {"global", 6, LRE_FLAG_GLOBAL, 0x04fc0996u},
        {"ignoreCase", 10, LRE_FLAG_IGNORECASE, 0x013805fdu},
        {"multiline", 9, LRE_FLAG_MULTILINE, 0x0c342653u},
        {"dotAll", 6, LRE_FLAG_DOTALL, 0x0ee820b3u},
        {"unicode", 7, LRE_FLAG_UNICODE, 0x0fad343du},
        {"unicodeSets", 11, LRE_FLAG_UNICODE_SETS, 0x0c91f478u},
        {"sticky", 6, LRE_FLAG_STICKY, 0x0694e038u},
    };
    JSObject *object, *getter, *proto;
    JSProperty *property;
    JSShapeProperty *shape;
    int bits;

    if (JS_VALUE_GET_TAG(receiver) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(input) != JS_TAG_STRING ||
        !JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP]) || !JS_IsObject(ctx->regexp_ctor) ||
        ctx->rt->interrupt_handler || js_check_stack_overflow(ctx->rt, 4096) ||
        !js_regexp_empty_enabled())
        return false;
    object = JS_VALUE_GET_OBJ(receiver);
    proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    if (object->class_id != JS_CLASS_REGEXP || object->is_exotic || object->shape->proto != proto ||
        !object->u.regexp.bytecode)
        return false;
    bits = lre_get_flags(str8(object->u.regexp.bytecode));
    if (bits & LRE_FLAG_STICKY)
        return false;

#ifdef QJS_PROPERTY_IC
    {
        uint64_t epoch = ctx->rt->property_ic_epoch;
        uint64_t mega_epoch = ctx->rt->property_ic_mega_epoch;
        JSShape *osh = object->shape;
        JSShape *psh = proto->shape;
        js_regexp_empty_proto_cache_t *c = js_regexp_empty_cache_tls_ptr();
        if (likely(epoch && mega_epoch && osh->prop_count == 1 && !osh->deleted_prop_count &&
                   !proto->is_exotic && proto->is_prototype && c->ctx == ctx && c->epoch == epoch &&
                   c->mega_epoch == mega_epoch && c->proto == proto && c->proto_shape == psh &&
                   c->proto_prop_count == (uint32_t)psh->prop_count && !psh->deleted_prop_count)) {
            JSShapeProperty *own0 = get_shape_prop(osh);
            if (likely(own0->atom == JS_ATOM_lastIndex &&
                       (own0->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                       JS_VALUE_GET_TAG(object->prop[0].u.value) == JS_TAG_INT &&
                       (!(bits & LRE_FLAG_GLOBAL) || (own0->flags & JS_PROP_WRITABLE)))) {
                JSProperty *pprop = proto->prop;
                JSValue ctor_v = pprop[c->ctor_slot].u.value;
                JSValue exec_v = pprop[c->exec_slot].u.value;
                if (likely(JS_VALUE_GET_TAG(ctor_v) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(ctor_v) == c->ctor_obj &&
                           JS_VALUE_GET_OBJ(ctx->regexp_ctor) == c->ctor_obj &&
                           JS_VALUE_GET_TAG(exec_v) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(exec_v) == c->exec_obj &&
                           pprop[c->flags_slot].u.getset.getter == c->flags_getter &&
                           pprop[c->flag_slots[0]].u.getset.getter == c->flag_getters[0] &&
                           pprop[c->flag_slots[1]].u.getset.getter == c->flag_getters[1] &&
                           pprop[c->flag_slots[2]].u.getset.getter == c->flag_getters[2] &&
                           pprop[c->flag_slots[3]].u.getset.getter == c->flag_getters[3] &&
                           pprop[c->flag_slots[4]].u.getset.getter == c->flag_getters[4] &&
                           pprop[c->flag_slots[5]].u.getset.getter == c->flag_getters[5] &&
                           pprop[c->flag_slots[6]].u.getset.getter == c->flag_getters[6] &&
                           pprop[c->flag_slots[7]].u.getset.getter == c->flag_getters[7])) {
                    *last_index = &object->prop[0];
                    *regexp_flags = bits;
                    return true;
                }
            }
        }
    }
#endif

    /* Even nonglobal native exec performs ToLength(lastIndex) before ignoring
     * it. Admit only an own integer data value; coercible objects must run JS.
     * A global reset must be writable and must not release an object value.
     */
    shape = find_own_property(last_index, object, JS_ATOM_lastIndex);
    if (!shape || (shape->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        JS_VALUE_GET_TAG((*last_index)->u.value) != JS_TAG_INT ||
        ((bits & LRE_FLAG_GLOBAL) && !(shape->flags & JS_PROP_WRITABLE)))
        return false;
    /* The inherited global-empty path also reads constructor. Preserve its
     * fallback behavior when that read can be observable or changes identity.
     */
    shape = js_regexp_empty_property(&property, object, JS_ATOM_constructor);
    if (!shape || (shape->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !js_same_value(ctx, property->u.value, ctx->regexp_ctor))
        return false;
    shape = js_regexp_empty_property(&property, object, JS_ATOM_exec);
    if (!shape || (shape->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        !JS_IsCFunction(ctx, property->u.value,
#ifdef QJS_REGEXP_EMPTY_NATIVE
                        JS_FrameRegExpExec,
#else
                        js_regexp_exec,
#endif
                        0) ||
        JS_VALUE_GET_OBJ(property->u.value)->u.cfunc.realm != ctx)
        return false;
    shape = js_regexp_empty_property(&property, object, JS_ATOM_flags);
    if (!shape || (shape->flags & JS_PROP_TMASK) != JS_PROP_GETSET ||
        !(getter = property->u.getset.getter) || getter->class_id != JS_CLASS_C_FUNCTION ||
        getter->u.cfunc.cproto != JS_CFUNC_getter || getter->u.cfunc.realm != ctx)
        return false;
    if (getter->u.cfunc.c_function.getter != js_regexp_get_flags
#ifdef QJS_REGEXP_EMPTY_NATIVE
        && getter->u.cfunc.c_function.getter != JS_RegExpOwnedFlags
#endif
    )
        return false;
    for (unsigned i = 0; i < countof(flags); i++) {
        JSAtom atom =
            js_regexp_borrow_flag_atom(ctx->rt, flags[i].name, flags[i].length, flags[i].hash);
        if (atom == JS_ATOM_NULL)
            return false;
        shape = js_regexp_empty_property(&property, object, atom);
        if (!shape || (shape->flags & JS_PROP_TMASK) != JS_PROP_GETSET ||
            !(getter = property->u.getset.getter) || getter->class_id != JS_CLASS_C_FUNCTION ||
            getter->u.cfunc.cproto != JS_CFUNC_getter_magic || getter->u.cfunc.realm != ctx ||
            getter->u.cfunc.c_function.getter_magic != js_regexp_get_flag ||
            getter->u.cfunc.magic != flags[i].mask)
            return false;
    }
#ifdef QJS_PROPERTY_IC
    if (ctx->rt->property_ic_epoch && ctx->rt->property_ic_mega_epoch && !proto->is_exotic &&
        !proto->shape->deleted_prop_count) {
        JSProperty *p_ctor, *p_exec, *p_flags;
        JSShapeProperty *s_ctor = find_own_property(&p_ctor, proto, JS_ATOM_constructor);
        JSShapeProperty *s_exec = find_own_property(&p_exec, proto, JS_ATOM_exec);
        JSShapeProperty *s_flags = find_own_property(&p_flags, proto, JS_ATOM_flags);
        if (s_ctor && s_exec && s_flags && (s_ctor->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
            (s_exec->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
            (s_flags->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
            uint32_t fslots[8];
            JSObject *fgetters[8];
            bool all_on_proto = true;
            for (unsigned i = 0; i < countof(flags); i++) {
                JSProperty *pf;
                JSAtom atom = js_regexp_borrow_flag_atom(ctx->rt, flags[i].name, flags[i].length,
                                                         flags[i].hash);
                JSShapeProperty *sf =
                    atom != JS_ATOM_NULL ? find_own_property(&pf, proto, atom) : NULL;
                if (!sf || (sf->flags & JS_PROP_TMASK) != JS_PROP_GETSET) {
                    all_on_proto = false;
                    break;
                }
                fslots[i] = (uint32_t)(pf - proto->prop);
                fgetters[i] = pf->u.getset.getter;
            }
            if (all_on_proto && JS_VALUE_GET_TAG(p_ctor->u.value) == JS_TAG_OBJECT &&
                JS_VALUE_GET_TAG(p_exec->u.value) == JS_TAG_OBJECT) {
                js_regexp_empty_proto_cache_t *c = js_regexp_empty_cache_tls_ptr();
                proto->is_prototype = true;
                c->ctx = ctx;
                c->epoch = ctx->rt->property_ic_epoch;
                c->mega_epoch = ctx->rt->property_ic_mega_epoch;
                c->proto = proto;
                c->proto_shape = proto->shape;
                c->ctor_obj = JS_VALUE_GET_OBJ(p_ctor->u.value);
                c->exec_obj = JS_VALUE_GET_OBJ(p_exec->u.value);
                c->flags_getter = p_flags->u.getset.getter;
                memcpy(c->flag_getters, fgetters, sizeof(fgetters));
                c->proto_prop_count = (uint32_t)proto->shape->prop_count;
                c->ctor_slot = (uint32_t)(p_ctor - proto->prop);
                c->exec_slot = (uint32_t)(p_exec - proto->prop);
                c->flags_slot = (uint32_t)(p_flags - proto->prop);
                memcpy(c->flag_slots, fslots, sizeof(fslots));
            }
        }
    }
#endif
    *regexp_flags = bits;
    return true;
}

static bool js_regexp_empty_guard(JSContext *ctx, JSValueConst receiver, JSValueConst input,
                                  JSValueConst replacement, int *regexp_flags,
                                  JSProperty **last_index)
{
    if (JS_VALUE_GET_TAG(replacement) != JS_TAG_STRING || JS_VALUE_GET_STRING(replacement)->len)
        return false;
    return js_regexp_empty_intrinsic_guard(ctx, receiver, input, regexp_flags, last_index);
}

static void js_regexp_empty_throw_lre(JSContext *ctx, int status)
{
    if (status == LRE_RET_TIMEOUT)
        JS_ThrowInterrupted(ctx);
    else if (status == LRE_RET_BYTECODE_ERROR)
        JS_ThrowInternalError(ctx, "corrupted bytecode in regexp execution");
    else
        JS_ThrowOutOfMemory(ctx);
}

static JSValue js_regexp_empty_replace_core(JSContext *ctx, JSValueConst receiver,
                                            JSValueConst input, JSString *rp, int flags,
                                            JSProperty *last_index)
{
    uint8_t *small_capture[64], **capture = small_capture;
    JSString *string = JS_VALUE_GET_STRING(input);
    const uint8_t *bytecode = str8(JS_VALUE_GET_OBJ(receiver)->u.regexp.bytecode);
    int slots = lre_get_alloc_count(bytecode), shift = string->is_wide_char;
    uint32_t size = string->len, search = 0, next = 0;
    bool global = (flags & LRE_FLAG_GLOBAL) != 0;
    bool unicode = (flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    bool matched = false;
    StringBuffer buffer, *b = &buffer;
    JSValue result;

    string_buffer_init(ctx, b, 0);
    /* Guarded own integer: no reference release, setter, allocation or reentry. */
    if (global)
        last_index->u.value = js_int32(0);
    if (slots > (int)countof(small_capture)) {
        capture = js_malloc(ctx, (size_t)slots * sizeof(*capture));
        if (!capture)
            goto exception;
    }
    do {
        int status = lre_exec(capture, bytecode, str8(string), (int)search, (int)size, shift, ctx);
        uint32_t start, end;
        if (status < 0) {
            js_regexp_empty_throw_lre(ctx, status);
            goto exception;
        }
        if (status != 1)
            break;
        start = (uint32_t)((capture[0] - str8(string)) >> shift);
        end = (uint32_t)((capture[1] - str8(string)) >> shift);
        if (!rp && start == end) {
            if (!global)
                break;
            search = (uint32_t)string_advance_index(string, (int)end, unicode);
            continue;
        }
        matched = true;
        if (next < start && string_buffer_concat(b, string, next, start))
            goto exception;
        if (rp && string_buffer_concat(b, rp, 0, rp->len))
            goto exception;
        next = end;
        if (!global)
            break;
        search = end == start ? (uint32_t)string_advance_index(string, (int)end, unicode) : end;
    } while (search <= size);
    if (!matched) {
        string_buffer_free(b);
        result = JS_DupValue(ctx, input);
    } else {
        if (next < size && string_buffer_concat(b, string, next, size))
            goto exception;
        result = string_buffer_end(b);
    }
    goto done;
exception:
    string_buffer_free(b);
    result = JS_EXCEPTION;
done:
    if (capture != small_capture)
        js_free(ctx, capture);
    return result;
}

static JSValue js_regexp_empty_search(JSContext *ctx, JSValueConst receiver, JSValueConst input,
                                      int flags, JSProperty *last_index)
{
    return js_regexp_empty_replace_core(ctx, receiver, input, NULL, flags, last_index);
}

static int js_regexp_empty_append_subst(StringBuffer *b, JSString *string, JSString *rp,
                                        uint8_t **capture, int ncap, uint32_t start, uint32_t end,
                                        int shift)
{
    uint32_t rlen = rp->len, i = 0;
    const uint8_t *sbase = str8(string);
    uint32_t size = string->len;
    while (i < rlen) {
        uint32_t dollar;
        if (!rp->is_wide_char) {
            const uint8_t *r8 = str8(rp);
            const uint8_t *hit = (const uint8_t *)memchr(r8 + i, '$', rlen - i);
            dollar = hit ? (uint32_t)(hit - r8) : rlen;
        } else {
            const uint16_t *r16 = str16(rp);
            dollar = i;
            while (dollar < rlen && r16[dollar] != '$')
                dollar++;
        }
        if (dollar > i && string_buffer_concat(b, rp, i, dollar))
            return -1;
        if (dollar >= rlen)
            break;
        if (dollar + 1 >= rlen) {
            if (string_buffer_putc8(b, '$'))
                return -1;
            break;
        }
        uint32_t c1 = rp->is_wide_char ? str16(rp)[dollar + 1] : str8(rp)[dollar + 1];
        if (c1 == '$') {
            if (string_buffer_putc8(b, '$'))
                return -1;
            i = dollar + 2;
        } else if (c1 == '&') {
            if (end > start && string_buffer_concat(b, string, start, end))
                return -1;
            i = dollar + 2;
        } else if (c1 == '`') {
            if (start > 0 && string_buffer_concat(b, string, 0, start))
                return -1;
            i = dollar + 2;
        } else if (c1 == '\'') {
            if (end < size && string_buffer_concat(b, string, end, size))
                return -1;
            i = dollar + 2;
        } else if (c1 >= '0' && c1 <= '9') {
            int d1 = (int)(c1 - '0');
            int cap_idx = 0;
            uint32_t adv = 1;
            if (dollar + 2 < rlen) {
                uint32_t c2 = rp->is_wide_char ? str16(rp)[dollar + 2] : str8(rp)[dollar + 2];
                if (c2 >= '0' && c2 <= '9') {
                    int nn = d1 * 10 + (int)(c2 - '0');
                    if (nn >= 1 && nn < ncap) {
                        cap_idx = nn;
                        adv = 3;
                    }
                }
            }
            if (!cap_idx && d1 >= 1 && d1 < ncap) {
                cap_idx = d1;
                adv = 2;
            }
            if (cap_idx > 0) {
                uint8_t *cs = capture[2 * cap_idx];
                uint8_t *ce = capture[2 * cap_idx + 1];
                if (cs && ce && ce > cs) {
                    uint32_t gs = (uint32_t)((cs - sbase) >> shift);
                    uint32_t ge = (uint32_t)((ce - sbase) >> shift);
                    if (string_buffer_concat(b, string, gs, ge))
                        return -1;
                }
                i = dollar + adv;
            } else {
                if (string_buffer_putc8(b, '$'))
                    return -1;
                i = dollar + 1;
            }
        } else {
            if (string_buffer_putc8(b, '$'))
                return -1;
            i = dollar + 1;
        }
    }
    return 0;
}

static JSValue js_regexp_empty_subst_replace_core(JSContext *ctx, JSValueConst receiver,
                                                  JSValueConst input, JSString *rp, int flags,
                                                  JSProperty *last_index)
{
    uint8_t *small_capture[64], **capture = small_capture;
    JSString *string = JS_VALUE_GET_STRING(input);
    const uint8_t *bytecode = str8(JS_VALUE_GET_OBJ(receiver)->u.regexp.bytecode);
    int slots = lre_get_alloc_count(bytecode), shift = string->is_wide_char;
    int ncap = lre_get_capture_count(bytecode);
    uint32_t size = string->len, search = 0, next = 0;
    bool global = (flags & LRE_FLAG_GLOBAL) != 0;
    bool unicode = (flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    bool matched = false;
    StringBuffer buffer, *b = &buffer;
    JSValue result;

    string_buffer_init(ctx, b, 0);
    if (global)
        last_index->u.value = js_int32(0);
    if (slots > (int)countof(small_capture)) {
        capture = js_malloc(ctx, (size_t)slots * sizeof(*capture));
        if (!capture)
            goto exception;
    }
    do {
        int status = lre_exec(capture, bytecode, str8(string), (int)search, (int)size, shift, ctx);
        uint32_t start, end;
        if (status < 0) {
            js_regexp_empty_throw_lre(ctx, status);
            goto exception;
        }
        if (status != 1)
            break;
        start = (uint32_t)((capture[0] - str8(string)) >> shift);
        end = (uint32_t)((capture[1] - str8(string)) >> shift);
        matched = true;
        if (next < start && string_buffer_concat(b, string, next, start))
            goto exception;
        if (js_regexp_empty_append_subst(b, string, rp, capture, ncap, start, end, shift))
            goto exception;
        next = end;
        if (!global)
            break;
        search = end == start ? (uint32_t)string_advance_index(string, (int)end, unicode) : end;
    } while (search <= size);
    if (!matched) {
        string_buffer_free(b);
        result = JS_DupValue(ctx, input);
    } else {
        if (next < size && string_buffer_concat(b, string, next, size))
            goto exception;
        result = string_buffer_end(b);
    }
    goto done;
exception:
    string_buffer_free(b);
    result = JS_EXCEPTION;
done:
    if (capture != small_capture)
        js_free(ctx, capture);
    return result;
}

static JSValue js_regexp_empty_fn_replace_core(JSContext *ctx, JSValueConst receiver,
                                               JSValueConst input, JSValueConst func, int flags,
                                               JSProperty *last_index)
{
    uint8_t *small_capture[64], **capture = small_capture;
    int32_t stack_caps[256], *caps = stack_caps;
    size_t caps_cap = countof(stack_caps), n_matches = 0;
    JSString *string = JS_VALUE_GET_STRING(input);
    const uint8_t *sbase = str8(string);
    const uint8_t *bytecode = str8(JS_VALUE_GET_OBJ(receiver)->u.regexp.bytecode);
    int slots = lre_get_alloc_count(bytecode), shift = string->is_wide_char;
    int ncap = lre_get_capture_count(bytecode);
    size_t stride = (size_t)ncap * 2u;
    uint32_t size = string->len, search = 0, next = 0;
    bool global = (flags & LRE_FLAG_GLOBAL) != 0;
    bool unicode = (flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    StringBuffer buffer, *b = &buffer;
    bool b_inited = false;
    JSValue result = JS_EXCEPTION;

    if (global)
        last_index->u.value = js_int32(0);
    if (slots > (int)countof(small_capture)) {
        capture = js_malloc(ctx, (size_t)slots * sizeof(*capture));
        if (!capture)
            goto done;
    }
    do {
        int status = lre_exec(capture, bytecode, sbase, (int)search, (int)size, shift, ctx);
        uint32_t start, end;
        if (status < 0) {
            js_regexp_empty_throw_lre(ctx, status);
            goto done;
        }
        if (status != 1)
            break;
        start = (uint32_t)((capture[0] - sbase) >> shift);
        end = (uint32_t)((capture[1] - sbase) >> shift);
        if ((n_matches + 1u) * stride > caps_cap) {
            size_t new_cap = caps_cap * 2u;
            if (new_cap < (n_matches + 1u) * stride)
                new_cap = (n_matches + 1u) * stride;
            int32_t *nc = (caps == stack_caps) ? js_malloc(ctx, new_cap * sizeof(int32_t))
                                               : js_realloc(ctx, caps, new_cap * sizeof(int32_t));
            if (!nc)
                goto done;
            if (caps == stack_caps)
                memcpy(nc, stack_caps, n_matches * stride * sizeof(int32_t));
            caps = nc;
            caps_cap = new_cap;
        }
        int32_t *dst = caps + n_matches * stride;
        dst[0] = (int32_t)start;
        dst[1] = (int32_t)end;
        for (int g = 1; g < ncap; g++) {
            if (capture[2 * g] && capture[2 * g + 1]) {
                dst[2 * g] = (int32_t)((capture[2 * g] - sbase) >> shift);
                dst[2 * g + 1] = (int32_t)((capture[2 * g + 1] - sbase) >> shift);
            } else {
                dst[2 * g] = -1;
                dst[2 * g + 1] = -1;
            }
        }
        n_matches++;
        if (!global)
            break;
        search = end == start ? (uint32_t)string_advance_index(string, (int)end, unicode) : end;
    } while (search <= size);

    if (n_matches == 0) {
        result = JS_DupValue(ctx, input);
        goto done;
    }

    if (unlikely(string_buffer_init(ctx, b, size)))
        goto done;
    b_inited = true;
    for (size_t m = 0; m < n_matches; m++) {
        int32_t *src = caps + m * stride;
        uint32_t ms = (uint32_t)src[0], me = (uint32_t)src[1];
        JSValue call_argv[18];
        int argc = ncap + 2;
        int built = 0;
        for (int g = 0; g < ncap; g++) {
            int32_t gs = src[2 * g], ge = src[2 * g + 1];
            if (gs < 0) {
                call_argv[g] = JS_UNDEFINED;
            } else {
                call_argv[g] = js_sub_string(ctx, string, gs, ge);
                if (JS_IsException(call_argv[g])) {
                    for (int k = 0; k < built; k++)
                        JS_FreeValue(ctx, call_argv[k]);
                    goto done;
                }
            }
            built++;
        }
        call_argv[ncap] = JS_NewInt32(ctx, (int32_t)ms);
        call_argv[ncap + 1] = JS_DupValue(ctx, input);
        JSValue rep_val = JS_Call(ctx, func, JS_UNDEFINED, argc, (JSValueConst *)call_argv);
        for (int k = 0; k < argc; k++)
            JS_FreeValue(ctx, call_argv[k]);
        if (JS_IsException(rep_val))
            goto done;
        JSValue rep_str_val = JS_ToString(ctx, rep_val);
        JS_FreeValue(ctx, rep_val);
        if (JS_IsException(rep_str_val))
            goto done;
        if (ms >= next) {
            if (ms > next && string_buffer_concat(b, string, next, ms)) {
                JS_FreeValue(ctx, rep_str_val);
                goto done;
            }
            JSString *rs = JS_VALUE_GET_STRING(rep_str_val);
            if (rs->len > 0 && string_buffer_concat(b, rs, 0, rs->len)) {
                JS_FreeValue(ctx, rep_str_val);
                goto done;
            }
            next = me;
        }
        JS_FreeValue(ctx, rep_str_val);
    }
    if (next < size && string_buffer_concat(b, string, next, size))
        goto done;
    result = string_buffer_end(b);
    b_inited = false;
done:
    if (b_inited)
        string_buffer_free(b);
    if (caps != stack_caps)
        js_free(ctx, caps);
    if (capture != small_capture)
        js_free(ctx, capture);
    return result;
}

static JSValue js_regexp_empty_literal_replace(JSContext *ctx, JSValueConst receiver,
                                               JSValueConst input, JSValueConst replacement)
{
    int flags;
    JSProperty *last_index;
    if (JS_VALUE_GET_TAG(replacement) == JS_TAG_STRING) {
        JSString *rp = JS_VALUE_GET_STRING(replacement);
        bool has_dollar = false;
        if (rp->len == 0)
            return JS_UNINITIALIZED;
        if (!rp->is_wide_char) {
            has_dollar = (memchr(str8(rp), '$', rp->len) != NULL);
        } else {
            const uint16_t *r16 = str16(rp);
            for (uint32_t i = 0; i < rp->len; i++) {
                if (r16[i] == '$') {
                    has_dollar = true;
                    break;
                }
            }
        }
        if (!js_regexp_empty_intrinsic_guard(ctx, receiver, input, &flags, &last_index))
            return JS_UNINITIALIZED;
        if (!has_dollar)
            return js_regexp_empty_replace_core(ctx, receiver, input, rp, flags, last_index);
        if (flags & LRE_FLAG_NAMED_GROUPS)
            return JS_UNINITIALIZED;
        return js_regexp_empty_subst_replace_core(ctx, receiver, input, rp, flags, last_index);
    }
    if (JS_IsFunction(ctx, replacement)) {
        if (!js_regexp_empty_intrinsic_guard(ctx, receiver, input, &flags, &last_index))
            return JS_UNINITIALIZED;
        if (flags & LRE_FLAG_NAMED_GROUPS)
            return JS_UNINITIALIZED;
        const uint8_t *bc = str8(JS_VALUE_GET_OBJ(receiver)->u.regexp.bytecode);
        if (lre_get_capture_count(bc) > 16)
            return JS_UNINITIALIZED;
        return js_regexp_empty_fn_replace_core(ctx, receiver, input, replacement, flags,
                                               last_index);
    }
    return JS_UNINITIALIZED;
}

static JSValue js_regexp_empty_global_match(JSContext *ctx, JSValueConst receiver,
                                            JSValueConst input)
{
    int flags;
    JSProperty *last_index;
    if (JS_VALUE_GET_TAG(receiver) != JS_TAG_OBJECT)
        return JS_UNINITIALIZED;
    JSObject *ro = JS_VALUE_GET_OBJ(receiver);
    if (ro->class_id != JS_CLASS_REGEXP || !ro->u.regexp.bytecode ||
        !(lre_get_flags(str8(ro->u.regexp.bytecode)) & LRE_FLAG_GLOBAL))
        return JS_UNINITIALIZED;
    if (!js_regexp_empty_intrinsic_guard(ctx, receiver, input, &flags, &last_index))
        return JS_UNINITIALIZED;
    if (!(flags & LRE_FLAG_GLOBAL))
        return JS_UNINITIALIZED;

    uint8_t *small_capture[64], **capture = small_capture;
    JSString *string = JS_VALUE_GET_STRING(input);
    const uint8_t *bytecode = str8(JS_VALUE_GET_OBJ(receiver)->u.regexp.bytecode);
    int slots = lre_get_alloc_count(bytecode), shift = string->is_wide_char;
    uint32_t size = string->len, search = 0, n = 0;
    bool unicode = (flags & (LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS)) != 0;
    JSValue array = JS_NULL;

    last_index->u.value = js_int32(0);
    if (slots > (int)countof(small_capture)) {
        capture = js_malloc(ctx, (size_t)slots * sizeof(*capture));
        if (!capture)
            return JS_EXCEPTION;
    }
    do {
        int status = lre_exec(capture, bytecode, str8(string), (int)search, (int)size, shift, ctx);
        uint32_t start, end;
        JSValue seg;
        if (status < 0) {
            js_regexp_empty_throw_lre(ctx, status);
            goto exception;
        }
        if (status != 1)
            break;
        start = (uint32_t)((capture[0] - str8(string)) >> shift);
        end = (uint32_t)((capture[1] - str8(string)) >> shift);
        if (n == 0) {
            array = JS_NewArray(ctx);
            if (JS_IsException(array))
                goto exception;
        }
        seg = js_sub_string(ctx, string, (int)start, (int)end);
        if (JS_IsException(seg) ||
            JS_DefinePropertyValueUint32(ctx, array, n++, seg, JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            goto exception;
        search = end == start ? (uint32_t)string_advance_index(string, (int)end, unicode) : end;
    } while (search <= size);
    goto done;
exception:
    JS_FreeValue(ctx, array);
    array = JS_EXCEPTION;
done:
    if (capture != small_capture)
        js_free(ctx, capture);
    return array;
}
