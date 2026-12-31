/* Unified cross-backend fast JSON.parse and JSON.stringify (Native TJIT, Native Tier-0,
 * WASM, and PORTABLE). Included via framework-fastpaths.inc. */
#if defined(QJS_TJIT_ARCH_OK)
#define QJS_JSON_STACK_MARGIN_SCALE TJIT_STACK_MARGIN_SCALE
#else
#define QJS_JSON_STACK_MARGIN_SCALE 1
#endif

/* F4.1: Batch 8-bit JSON string quoting and zero-overhead JSON.stringify fast path
 * for plain objects, dense fast arrays, and primitives when replacer and space are omitted. */
static inline bool qjs_json_str8_is_clean(const uint8_t *s, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (unlikely(c < 0x20 || c == '"' || c == '\\'))
            return false;
    }
    return true;
}

static inline int qjs_json_buf_ensure8(StringBuffer *b, uint64_t extra)
{
    uint64_t new_len = (uint64_t)(uint32_t)b->len + extra;
    if (unlikely(new_len > (uint64_t)(uint32_t)b->size)) {
        int req = new_len > (uint64_t)JS_STRING_LEN_MAX ? JS_STRING_LEN_MAX + 1 : (int)new_len;
        if (unlikely(string_buffer_realloc(b, req, 0)))
            return -1;
    }
    return 0;
}

static inline int qjs_json_putc8_fast(StringBuffer *b, uint8_t c)
{
    if (likely(!b->is_wide_char && b->len < b->size)) {
        str8(b->str)[b->len++] = c;
        return 0;
    }
    return string_buffer_putc8(b, c);
}

static no_inline int qjs_json_emit_quoted_str8_ex(StringBuffer *b, const uint8_t *s, uint32_t len,
                                                  bool with_comma, bool with_colon)
{
    static const uint8_t hex[17] = "0123456789abcdef";
    uint32_t i = 0;
    while (i < len) {
        uint8_t c = s[i];
        if (unlikely(c < 0x20 || c == '"' || c == '\\'))
            break;
        i++;
    }
    if (likely(i == len && !b->is_wide_char)) {
        uint64_t need = (uint64_t)len + 2u + (uint64_t)with_comma + (uint64_t)with_colon;
        if (unlikely(qjs_json_buf_ensure8(b, need)))
            return -1;
        uint8_t *dst = str8(b->str) + b->len;
        if (with_comma)
            *dst++ = ',';
        *dst++ = '"';
        if (len > 0)
            memcpy(dst, s, len);
        dst[len] = '"';
        if (with_colon)
            dst[len + 1] = ':';
        b->len += (int)need;
        return 0;
    }
    if (with_comma && unlikely(string_buffer_putc8(b, ',')))
        return -1;
    if (unlikely(string_buffer_putc8(b, '"')))
        return -1;
    uint32_t run = 0;
    while (i < len) {
        uint8_t c = s[i];
        if (likely(c >= 0x20 && c != '"' && c != '\\')) {
            i++;
            continue;
        }
        if (i > run && unlikely(string_buffer_write8(b, s + run, (int)(i - run))))
            return -1;
        uint8_t esc[6];
        int elen = 2;
        esc[0] = '\\';
        switch (c) {
        case '\t':
            esc[1] = 't';
            break;
        case '\r':
            esc[1] = 'r';
            break;
        case '\n':
            esc[1] = 'n';
            break;
        case '\b':
            esc[1] = 'b';
            break;
        case '\f':
            esc[1] = 'f';
            break;
        case '"':
        case '\\':
            esc[1] = c;
            break;
        default:
            esc[1] = 'u';
            esc[2] = '0';
            esc[3] = '0';
            esc[4] = hex[c >> 4];
            esc[5] = hex[c & 0xf];
            elen = 6;
            break;
        }
        if (unlikely(string_buffer_write8(b, esc, elen)))
            return -1;
        run = ++i;
    }
    if (len > run && unlikely(string_buffer_write8(b, s + run, (int)(len - run))))
        return -1;
    if (unlikely(string_buffer_putc8(b, '"')))
        return -1;
    return with_colon ? string_buffer_putc8(b, ':') : 0;
}

static inline int qjs_json_emit_quoted_str8(StringBuffer *b, const uint8_t *s, uint32_t len)
{
    return qjs_json_emit_quoted_str8_ex(b, s, len, false, false);
}

static JSValue qjs_to_quoted_string8_fast(JSContext *ctx, JSString *p)
{
    StringBuffer b_s;
    if (unlikely(string_buffer_init(ctx, &b_s, p->len + 2)))
        return JS_EXCEPTION;
    if (unlikely(qjs_json_emit_quoted_str8(&b_s, str8(p), p->len))) {
        string_buffer_free(&b_s);
        return JS_EXCEPTION;
    }
    return string_buffer_end(&b_s);
}

static inline bool qjs_json_proto_clean(JSObject *proto)
{
    unsigned depth = 0;
    while (proto) {
        if (unlikely((proto->is_exotic && proto->class_id != JS_CLASS_ARRAY) || ++depth > 4))
            return false;
        JSProperty *pr;
        if (unlikely(find_own_property(&pr, proto, JS_ATOM_toJSON) != NULL))
            return false;
        proto = proto->shape->proto;
    }
    return true;
}

static inline bool qjs_json_func_has_no_tojson(JSObject *fp)
{
    if (unlikely(fp->is_exotic))
        return false;
    JSProperty *pr;
    if (unlikely(find_own_property(&pr, fp, JS_ATOM_toJSON) != NULL))
        return false;
    return qjs_json_proto_clean(fp->shape->proto);
}

typedef struct {
    JSObject *obj_proto;        /* first verified clean non-NULL object prototype */
    JSObject *arr_proto;        /* first verified clean non-NULL array prototype */
    const JSShape *clean_shape; /* last verified clean plain-object shape */
    bool clean_shape_fast_keys; /* all slots are enumerable clean 8-bit string atoms */
    int8_t date_proto_ok;       /* 0 = unchecked, 1 = standard Date.prototype, -1 = modified */
    const JSObject *seen[64];
} QJSJsonFastState;

static inline bool qjs_json_date_proto_ok(JSContext *ctx, QJSJsonFastState *st, JSObject *dp)
{
    if (unlikely(!dp || !JS_IsObject(ctx->class_proto[JS_CLASS_DATE]) ||
                 dp != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_DATE])))
        return false;
    if (st->date_proto_ok != 0)
        return st->date_proto_ok > 0;
    if (unlikely(dp->is_exotic)) {
        st->date_proto_ok = -1;
        return false;
    }
    JSProperty *pr = NULL;
    JSShapeProperty *ps;
    JSObject *fn;

    ps = find_own_property(&pr, dp, JS_ATOM_toJSON);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value)))
        goto bad;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION || fn->u.cfunc.cproto != JS_CFUNC_generic ||
                 fn->u.cfunc.c_function.generic != js_date_toJSON))
        goto bad;

    ps = find_own_property(&pr, dp, JS_ATOM_Symbol_toPrimitive);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value)))
        goto bad;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION || fn->u.cfunc.cproto != JS_CFUNC_generic ||
                 fn->u.cfunc.c_function.generic != js_date_Symbol_toPrimitive))
        goto bad;

    ps = find_own_property(&pr, dp, JS_ATOM_valueOf);
    if (unlikely(!ps || (ps->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !JS_IsObject(pr->u.value)))
        goto bad;
    fn = JS_VALUE_GET_OBJ(pr->u.value);
    if (unlikely(fn->class_id != JS_CLASS_C_FUNCTION || fn->u.cfunc.cproto != JS_CFUNC_generic ||
                 fn->u.cfunc.c_function.generic != js_date_getTime))
        goto bad;

    /* Locate own "toISOString" on Date.prototype without allocating an atom. */
    JSRuntime *rt = ctx->rt;
    JSShape *dsh = dp->shape;
    JSShapeProperty *dprs = get_shape_prop(dsh);
    bool iso_ok = false;
    for (uint32_t i = 0; i < (uint32_t)dsh->prop_count; i++) {
        JSAtom atom = dprs[i].atom;
        if (atom == JS_ATOM_NULL || __JS_AtomIsTaggedInt(atom) ||
            (uint32_t)atom >= (uint32_t)rt->atom_size)
            continue;
        JSAtomStruct *ap = rt->atom_array[atom];
        if (!ap || ap->atom_type != JS_ATOM_TYPE_STRING || ap->is_wide_char || ap->len != 11)
            continue;
        if (memcmp(str8(ap), "toISOString", 11) == 0) {
            if ((dprs[i].flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                JS_IsObject(dp->prop[i].u.value)) {
                fn = JS_VALUE_GET_OBJ(dp->prop[i].u.value);
                if (fn->class_id == JS_CLASS_C_FUNCTION &&
                    fn->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                    fn->u.cfunc.c_function.generic_magic == get_date_string &&
                    fn->u.cfunc.magic == 0x23) {
                    iso_ok = true;
                }
            }
            break;
        }
    }
    if (unlikely(!iso_ok))
        goto bad;
    st->date_proto_ok = 1;
    return true;
bad:
    st->date_proto_ok = -1;
    return false;
}

/* Direct ISO-8601 emission for unmodified Date instances (matches Date.prototype.toJSON). */
static no_inline int qjs_json_emit_date_fast(JSContext *ctx, StringBuffer *b, JSValueConst val,
                                             JSObject *p, QJSJsonFastState *st)
{
    if (unlikely(p->is_exotic || p->shape->prop_count != 0 ||
                 !qjs_json_date_proto_ok(ctx, st, p->shape->proto)))
        return 0;
    double fields[9];
    int res = get_date_fields(ctx, val, fields, 0, 0);
    if (unlikely(res < 0))
        return 0;
    if (!res)
        return string_buffer_write8(b, (const uint8_t *)"null", 4) ? -1 : 1;

    int y = (int)fields[0];
    int mon = (int)fields[1] + 1;
    int d = (int)fields[2];
    int h = (int)fields[3];
    int m = (int)fields[4];
    int s = (int)fields[5];
    int ms = (int)fields[6];
    uint8_t buf[32];
    uint8_t *q = buf;
    *q++ = '"';
    if (likely(y >= 0 && y <= 9999)) {
        *q++ = (uint8_t)('0' + (y / 1000) % 10);
        *q++ = (uint8_t)('0' + (y / 100) % 10);
        *q++ = (uint8_t)('0' + (y / 10) % 10);
        *q++ = (uint8_t)('0' + y % 10);
    } else {
        int ay = y < 0 ? -y : y;
        *q++ = y < 0 ? '-' : '+';
        *q++ = (uint8_t)('0' + (ay / 100000) % 10);
        *q++ = (uint8_t)('0' + (ay / 10000) % 10);
        *q++ = (uint8_t)('0' + (ay / 1000) % 10);
        *q++ = (uint8_t)('0' + (ay / 100) % 10);
        *q++ = (uint8_t)('0' + (ay / 10) % 10);
        *q++ = (uint8_t)('0' + ay % 10);
    }
    *q++ = '-';
    *q++ = (uint8_t)('0' + mon / 10);
    *q++ = (uint8_t)('0' + mon % 10);
    *q++ = '-';
    *q++ = (uint8_t)('0' + d / 10);
    *q++ = (uint8_t)('0' + d % 10);
    *q++ = 'T';
    *q++ = (uint8_t)('0' + h / 10);
    *q++ = (uint8_t)('0' + h % 10);
    *q++ = ':';
    *q++ = (uint8_t)('0' + m / 10);
    *q++ = (uint8_t)('0' + m % 10);
    *q++ = ':';
    *q++ = (uint8_t)('0' + s / 10);
    *q++ = (uint8_t)('0' + s % 10);
    *q++ = '.';
    *q++ = (uint8_t)('0' + (ms / 100) % 10);
    *q++ = (uint8_t)('0' + (ms / 10) % 10);
    *q++ = (uint8_t)('0' + ms % 10);
    *q++ = 'Z';
    *q++ = '"';
    int n = (int)(q - buf);
    if (likely(!b->is_wide_char)) {
        if (unlikely(qjs_json_buf_ensure8(b, (uint64_t)n)))
            return -1;
        memcpy(str8(b->str) + b->len, buf, (size_t)n);
        b->len += n;
        return 1;
    }
    return string_buffer_write8(b, buf, n) ? -1 : 1;
}

static inline bool qjs_json_proto_clean_cached(QJSJsonFastState *st, JSObject *proto, bool is_array)
{
    if (!proto)
        return true;
    JSObject **slot = is_array ? &st->arr_proto : &st->obj_proto;
    if (likely(*slot == proto))
        return true;
    if (unlikely(!qjs_json_proto_clean(proto)))
        return false;
    if (!*slot)
        *slot = proto;
    return true;
}

/* Returns: 1 = emitted, 0 = decline (0 JS side effects), -1 = OOM/error. */
static no_inline int qjs_json_emit_val(JSContext *ctx, StringBuffer *b, JSValueConst val,
                                       QJSJsonFastState *st, int depth)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(depth >= 64 || js_check_stack_overflow(rt, 0)))
        return 0;
    switch (JS_VALUE_GET_NORM_TAG(val)) {
    case JS_TAG_INT: {
        if (likely(!b->is_wide_char &&
                   (uint64_t)(uint32_t)b->len + 12u <= (uint64_t)JS_STRING_LEN_MAX)) {
            if (unlikely(qjs_json_buf_ensure8(b, 12u)))
                return -1;
            b->len += (int)i32toa((char *)(str8(b->str) + b->len), JS_VALUE_GET_INT(val));
            return 1;
        }
        char nbuf[16];
        size_t n = i32toa(nbuf, JS_VALUE_GET_INT(val));
        return string_buffer_write8(b, (const uint8_t *)nbuf, (int)n) ? -1 : 1;
    }
    case JS_TAG_BOOL:
        if (JS_VALUE_GET_BOOL(val))
            return string_buffer_write8(b, (const uint8_t *)"true", 4) ? -1 : 1;
        return string_buffer_write8(b, (const uint8_t *)"false", 5) ? -1 : 1;
    case JS_TAG_NULL:
        return string_buffer_write8(b, (const uint8_t *)"null", 4) ? -1 : 1;
    case JS_TAG_FLOAT64: {
        double d = JS_VALUE_GET_FLOAT64(val);
        if (!isfinite(d))
            return string_buffer_write8(b, (const uint8_t *)"null", 4) ? -1 : 1;
        char dbuf[64];
        JSDTOATempMem dtoa_mem;
        int dn = js_dtoa(dbuf, d, 10, 0, JS_DTOA_FORMAT_FREE, &dtoa_mem);
        return string_buffer_write8(b, (const uint8_t *)dbuf, dn) ? -1 : 1;
    }
    case JS_TAG_STRING: {
        JSString *sp = JS_VALUE_GET_STRING(val);
        if (likely(!sp->is_wide_char))
            return qjs_json_emit_quoted_str8(b, str8(sp), sp->len) ? -1 : 1;
        JSValue q = JS_ToQuotedString(ctx, val);
        if (unlikely(JS_IsException(q)))
            return -1;
        return string_buffer_concat_value_free(b, q) ? -1 : 1;
    }
    case JS_TAG_STRING_ROPE: {
        JSValue q = JS_ToQuotedString(ctx, val);
        if (unlikely(JS_IsException(q)))
            return -1;
        return string_buffer_concat_value_free(b, q) ? -1 : 1;
    }
    case JS_TAG_OBJECT: {
        JSObject *p = JS_VALUE_GET_OBJ(val);
        for (int k = 0; k < depth; k++) {
            if (unlikely(st->seen[k] == p))
                return 0;
        }
        if (qjs_json_is_dense_fast_array(p)) {
            if (unlikely(!qjs_json_proto_clean_cached(st, p->shape->proto, true)))
                return 0;
            st->seen[depth] = p;
            if (unlikely(qjs_json_putc8_fast(b, '[')))
                return -1;
            uint32_t count = p->u.array.count;
            for (uint32_t i = 0; i < count; i++) {
                JSValue elem = p->u.array.u.values[i];
                uint32_t etag = JS_VALUE_GET_NORM_TAG(elem);
                if (likely(!b->is_wide_char)) {
                    if (etag == JS_TAG_STRING) {
                        JSString *sp = JS_VALUE_GET_STRING(elem);
                        if (likely(!sp->is_wide_char &&
                                   qjs_json_str8_is_clean(str8(sp), sp->len))) {
                            uint32_t slen = sp->len;
                            uint64_t need = (uint64_t)(i > 0) + (uint64_t)slen + 2u;
                            if (unlikely(qjs_json_buf_ensure8(b, need)))
                                return -1;
                            uint8_t *dst = str8(b->str) + b->len;
                            if (i > 0)
                                *dst++ = ',';
                            *dst++ = '"';
                            if (slen > 0)
                                memcpy(dst, str8(sp), slen);
                            dst[slen] = '"';
                            b->len += (int)need;
                            continue;
                        }
                    } else if (etag == JS_TAG_INT &&
                               (uint64_t)(uint32_t)b->len + 13u <= (uint64_t)JS_STRING_LEN_MAX) {
                        if (unlikely(qjs_json_buf_ensure8(b, 13u)))
                            return -1;
                        uint8_t *dst = str8(b->str) + b->len;
                        uint8_t *p0 = dst;
                        if (i > 0)
                            *dst++ = ',';
                        dst += i32toa((char *)dst, JS_VALUE_GET_INT(elem));
                        b->len += (int)(dst - p0);
                        continue;
                    }
                }
                if (i > 0 && unlikely(qjs_json_putc8_fast(b, ',')))
                    return -1;
                if (etag == JS_TAG_UNDEFINED || etag == JS_TAG_SYMBOL) {
                    if (unlikely(string_buffer_write8(b, (const uint8_t *)"null", 4)))
                        return -1;
                } else if (etag == JS_TAG_OBJECT && JS_IsFunction(ctx, elem)) {
                    if (!qjs_json_func_has_no_tojson(JS_VALUE_GET_OBJ(elem)))
                        return 0;
                    if (unlikely(string_buffer_write8(b, (const uint8_t *)"null", 4)))
                        return -1;
                } else {
                    int r = qjs_json_emit_val(ctx, b, elem, st, depth + 1);
                    if (r <= 0)
                        return r;
                }
            }
            return qjs_json_putc8_fast(b, ']') ? -1 : 1;
        }
        if (p->class_id == JS_CLASS_OBJECT && !p->is_exotic && (p->shape->is_hashed & 1)) {
            JSShape *sh = p->shape;
            bool fast_keys;
            if (likely(sh == st->clean_shape)) {
                fast_keys = st->clean_shape_fast_keys;
            } else {
                if (unlikely(!qjs_json_proto_clean_cached(st, sh->proto, false)))
                    return 0;
                JSShapeProperty *prs = get_shape_prop(sh);
                uint32_t pc = (uint32_t)sh->prop_count;
                fast_keys = true;
                for (uint32_t i = 0; i < pc; i++) {
                    JSAtom atom = prs[i].atom;
                    if (unlikely(atom == JS_ATOM_toJSON))
                        return 0;
                    if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE)) {
                        fast_keys = false;
                        continue;
                    }
                    if (!qjs_atom_is_string_key(rt, atom)) {
                        fast_keys = false;
                        continue;
                    }
                    if (unlikely((prs[i].flags & JS_PROP_TMASK) != 0 ||
                                 qjs_atom_may_be_array_index(rt, atom)))
                        return 0;
                    JSAtomStruct *ap = rt->atom_array[atom];
                    if (unlikely(ap->is_wide_char || !qjs_json_str8_is_clean(str8(ap), ap->len)))
                        fast_keys = false;
                }
                st->clean_shape = sh;
                st->clean_shape_fast_keys = fast_keys;
            }
            st->seen[depth] = p;
            if (unlikely(qjs_json_putc8_fast(b, '{')))
                return -1;
            JSShapeProperty *prs = get_shape_prop(sh);
            uint32_t pc = (uint32_t)sh->prop_count;
            bool has = false;
            for (uint32_t i = 0; i < pc; i++) {
                JSAtom atom = prs[i].atom;
                if (!fast_keys) {
                    if (atom == JS_ATOM_NULL || !(prs[i].flags & JS_PROP_ENUMERABLE))
                        continue;
                    if (!qjs_atom_is_string_key(rt, atom))
                        continue;
                }
                JSValue v = p->prop[i].u.value;
                uint32_t vtag = JS_VALUE_GET_NORM_TAG(v);
                if (unlikely(vtag == JS_TAG_UNDEFINED || vtag == JS_TAG_SYMBOL))
                    continue;
                if (unlikely(vtag == JS_TAG_OBJECT && JS_IsFunction(ctx, v))) {
                    if (!qjs_json_func_has_no_tojson(JS_VALUE_GET_OBJ(v)))
                        return 0;
                    continue;
                }
                JSAtomStruct *ap = rt->atom_array[atom];
                if (likely(fast_keys && !b->is_wide_char)) {
                    uint32_t klen = ap->len;
                    const uint8_t *ks = str8(ap);
                    if (vtag == JS_TAG_STRING) {
                        JSString *sp = JS_VALUE_GET_STRING(v);
                        if (likely(!sp->is_wide_char &&
                                   qjs_json_str8_is_clean(str8(sp), sp->len))) {
                            uint32_t vlen = sp->len;
                            uint64_t need = (uint64_t)has + (uint64_t)klen + (uint64_t)vlen + 5u;
                            if (unlikely(qjs_json_buf_ensure8(b, need)))
                                return -1;
                            uint8_t *dst = str8(b->str) + b->len;
                            if (has)
                                *dst++ = ',';
                            *dst++ = '"';
                            if (klen > 0)
                                memcpy(dst, ks, klen);
                            dst += klen;
                            dst[0] = '"';
                            dst[1] = ':';
                            dst[2] = '"';
                            dst += 3;
                            if (vlen > 0)
                                memcpy(dst, str8(sp), vlen);
                            dst[vlen] = '"';
                            b->len += (int)need;
                            has = true;
                            continue;
                        }
                    } else if (vtag == JS_TAG_INT) {
                        uint64_t max_need = (uint64_t)has + (uint64_t)klen + 15u;
                        if (likely((uint64_t)(uint32_t)b->len + max_need <=
                                   (uint64_t)JS_STRING_LEN_MAX)) {
                            if (unlikely(qjs_json_buf_ensure8(b, max_need)))
                                return -1;
                            uint8_t *dst = str8(b->str) + b->len;
                            uint8_t *p0 = dst;
                            if (has)
                                *dst++ = ',';
                            *dst++ = '"';
                            if (klen > 0)
                                memcpy(dst, ks, klen);
                            dst += klen;
                            dst[0] = '"';
                            dst[1] = ':';
                            dst += 2;
                            dst += i32toa((char *)dst, JS_VALUE_GET_INT(v));
                            b->len += (int)(dst - p0);
                            has = true;
                            continue;
                        }
                    } else if (vtag == JS_TAG_BOOL || vtag == JS_TAG_NULL) {
                        const char *lit = vtag == JS_TAG_NULL
                                              ? "null"
                                              : (JS_VALUE_GET_BOOL(v) ? "true" : "false");
                        uint32_t llen = (vtag == JS_TAG_BOOL && !JS_VALUE_GET_BOOL(v)) ? 5u : 4u;
                        uint64_t need = (uint64_t)has + (uint64_t)klen + 3u + (uint64_t)llen;
                        if (unlikely(qjs_json_buf_ensure8(b, need)))
                            return -1;
                        uint8_t *dst = str8(b->str) + b->len;
                        if (has)
                            *dst++ = ',';
                        *dst++ = '"';
                        if (klen > 0)
                            memcpy(dst, ks, klen);
                        dst += klen;
                        dst[0] = '"';
                        dst[1] = ':';
                        memcpy(dst + 2, lit, llen);
                        b->len += (int)need;
                        has = true;
                        continue;
                    }
                    uint64_t kneed = (uint64_t)has + (uint64_t)klen + 3u;
                    if (unlikely(qjs_json_buf_ensure8(b, kneed)))
                        return -1;
                    uint8_t *dst = str8(b->str) + b->len;
                    if (has)
                        *dst++ = ',';
                    *dst++ = '"';
                    if (klen > 0)
                        memcpy(dst, ks, klen);
                    dst[klen] = '"';
                    dst[klen + 1] = ':';
                    b->len += (int)kneed;
                } else if (likely(!ap->is_wide_char)) {
                    if (unlikely(qjs_json_emit_quoted_str8_ex(b, str8(ap), ap->len, has, true)))
                        return -1;
                } else {
                    if (has && unlikely(string_buffer_putc8(b, ',')))
                        return -1;
                    JSValue qk = JS_ToQuotedString(ctx, JS_MKPTR(JS_TAG_STRING, ap));
                    if (unlikely(JS_IsException(qk)))
                        return -1;
                    if (unlikely(string_buffer_concat_value_free(b, qk)))
                        return -1;
                    if (unlikely(string_buffer_putc8(b, ':')))
                        return -1;
                }
                int r = qjs_json_emit_val(ctx, b, v, st, depth + 1);
                if (r <= 0)
                    return r;
                has = true;
            }
            return qjs_json_putc8_fast(b, '}') ? -1 : 1;
        }
        if (p->class_id == JS_CLASS_DATE)
            return qjs_json_emit_date_fast(ctx, b, val, p, st);
        return 0;
    }
    default:
        return 0;
    }
}

#if defined(QJS_TJIT_ARCH_OK)
static const char tjit_dec_pair_tab[200] = {
    '0', '0', '0', '1', '0', '2', '0', '3', '0', '4', '0', '5', '0', '6', '0', '7', '0', '8', '0',
    '9', '1', '0', '1', '1', '1', '2', '1', '3', '1', '4', '1', '5', '1', '6', '1', '7', '1', '8',
    '1', '9', '2', '0', '2', '1', '2', '2', '2', '3', '2', '4', '2', '5', '2', '6', '2', '7', '2',
    '8', '2', '9', '3', '0', '3', '1', '3', '2', '3', '3', '3', '4', '3', '5', '3', '6', '3', '7',
    '3', '8', '3', '9', '4', '0', '4', '1', '4', '2', '4', '3', '4', '4', '4', '5', '4', '6', '4',
    '7', '4', '8', '4', '9', '5', '0', '5', '1', '5', '2', '5', '3', '5', '4', '5', '5', '5', '6',
    '5', '7', '5', '8', '5', '9', '6', '0', '6', '1', '6', '2', '6', '3', '6', '4', '6', '5', '6',
    '6', '6', '7', '6', '8', '6', '9', '7', '0', '7', '1', '7', '2', '7', '3', '7', '4', '7', '5',
    '7', '6', '7', '7', '7', '8', '7', '9', '8', '0', '8', '1', '8', '2', '8', '3', '8', '4', '8',
    '5', '8', '6', '8', '7', '8', '8', '8', '9', '9', '0', '9', '1', '9', '2', '9', '3', '9', '4',
    '9', '5', '9', '6', '9', '7', '9', '8', '9', '9',
};

static inline int tjit_json_proto_has_no_tojson(JSContext *ctx, TJitRuntime *jrt)
{
    JSRuntime *rt = ctx->rt;
    if (unlikely(!JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 !JS_IsObject(ctx->function_proto)))
        return 0;
    JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    JSObject *fp = JS_VALUE_GET_OBJ(ctx->function_proto);
    uint64_t ep = rt->property_ic_epoch;
    if (likely(ep != 0 && jrt->json_proto_epoch == ep && jrt->json_op_shape == (void *)op->shape &&
               jrt->json_ap_shape == (void *)ap->shape && jrt->json_fp_shape == (void *)fp->shape))
        return 1;
    for (JSObject *cur = ap; cur != NULL; cur = cur->shape->proto) {
        if (cur->is_exotic &&
            !(cur->class_id == JS_CLASS_ARRAY && cur->fast_array && cur->u.array.count == 0))
            return 0;
        JSProperty *pr = NULL;
        if (find_own_property(&pr, cur, JS_ATOM_toJSON))
            return 0;
    }
    for (JSObject *cur = fp; cur != NULL; cur = cur->shape->proto) {
        if (cur->is_exotic)
            return 0;
        JSProperty *pr = NULL;
        if (find_own_property(&pr, cur, JS_ATOM_toJSON))
            return 0;
    }
    for (JSObject *cur = op; cur != NULL; cur = cur->shape->proto) {
        if (cur->is_exotic)
            return 0;
        JSProperty *pr = NULL;
        if (find_own_property(&pr, cur, JS_ATOM_toJSON))
            return 0;
    }
    jrt->json_op_shape = (void *)op->shape;
    jrt->json_ap_shape = (void *)ap->shape;
    jrt->json_fp_shape = (void *)fp->shape;
    jrt->json_proto_epoch = ep;
    return 1;
}

static inline int tjit_json_fn_skip_status(JSContext *ctx, JSObject *fo)
{
    uint16_t cid = fo->class_id;
    if (cid != JS_CLASS_BYTECODE_FUNCTION && cid != JS_CLASS_C_FUNCTION &&
        cid != JS_CLASS_C_FUNCTION_DATA && cid != JS_CLASS_BOUND_FUNCTION &&
        cid != JS_CLASS_GENERATOR_FUNCTION && cid != JS_CLASS_ASYNC_FUNCTION &&
        cid != JS_CLASS_ASYNC_GENERATOR_FUNCTION)
        return 0;
    if (unlikely(fo->is_exotic || !JS_IsObject(ctx->function_proto) ||
                 fo->shape->proto != JS_VALUE_GET_OBJ(ctx->function_proto)))
        return -1;
    JSProperty *pr = NULL;
    if (unlikely(find_own_property(&pr, fo, JS_ATOM_toJSON)))
        return -1;
    return 1;
}

static inline int tjit_sb_ensure8(StringBuffer *b, int extra)
{
    if (unlikely(b->len + extra > b->size)) {
        int want = b->len + extra;
        int cap = b->size ? b->size * 2 : 256;
        if (cap < want)
            cap = want + (want >> 1) + 64;
        if (string_buffer_realloc(b, cap, 0))
            return -1;
    }
    return 0;
}

QJS_FAST_INLINE int tjit_sb_write_i32(StringBuffer *b, int32_t val)
{
    char tmp[16];
    char *end = tmp + sizeof(tmp);
    char *p = end;
    uint32_t u = (val < 0) ? (uint32_t)(-(int64_t)val) : (uint32_t)val;
    while (u >= 100u) {
        uint32_t q = u / 100u;
        uint32_t r = (u - q * 100u) * 2u;
        u = q;
        p -= 2;
        p[0] = tjit_dec_pair_tab[r];
        p[1] = tjit_dec_pair_tab[r + 1];
    }
    if (u >= 10u) {
        uint32_t r = u * 2u;
        p -= 2;
        p[0] = tjit_dec_pair_tab[r];
        p[1] = tjit_dec_pair_tab[r + 1];
    } else {
        *--p = (char)('0' + u);
    }
    if (val < 0)
        *--p = '-';
    int n = (int)(end - p);
    if (likely(!b->is_wide_char && b->len + n <= b->size)) {
        memcpy(str8(b->str) + b->len, p, (size_t)n);
        b->len += n;
        return 0;
    }
    return string_buffer_write8(b, (const uint8_t *)p, n);
}

static inline int tjit_sb_write_i64(StringBuffer *b, int64_t val)
{
    char tmp[24];
    char *end = tmp + sizeof(tmp);
    char *p = end;
    uint64_t u = (val < 0) ? (uint64_t)(-(uint64_t)val) : (uint64_t)val;
    while (u >= 100u) {
        uint64_t q = u / 100u;
        uint32_t r = (uint32_t)(u - q * 100u) * 2u;
        u = q;
        p -= 2;
        p[0] = tjit_dec_pair_tab[r];
        p[1] = tjit_dec_pair_tab[r + 1];
    }
    if (u >= 10u) {
        uint32_t r = (uint32_t)u * 2u;
        p -= 2;
        p[0] = tjit_dec_pair_tab[r];
        p[1] = tjit_dec_pair_tab[r + 1];
    } else {
        *--p = (char)('0' + (uint32_t)u);
    }
    if (val < 0)
        *--p = '-';
    int n = (int)(end - p);
    if (likely(!b->is_wide_char && b->len + n <= b->size)) {
        memcpy(str8(b->str) + b->len, p, (size_t)n);
        b->len += n;
        return 0;
    }
    return string_buffer_write8(b, (const uint8_t *)p, n);
}

/* Fast quoting of an 8-bit Latin-1 JSString directly into StringBuffer b (with optional trailing ':').
 * Returns 0 on success, -1 on OOM. */
static int tjit_sb_quote_str8(StringBuffer *b, const uint8_t *src, int len, int add_colon)
{
    if (likely(!b->is_wide_char)) {
        int max_need = len + 3; /* '"' + len + '"' + optional ':' when unescaped */
        if (b->len + max_need <= b->size || tjit_sb_ensure8(b, max_need) == 0) {
            uint8_t *dst = str8(b->str) + b->len;
            uint8_t *out = dst;
            *out++ = '"';
            int i = 0;
            if (len >= 8) {
                while (i + 8 <= len) {
                    uint64_t w;
                    memcpy(&w, src + i, 8);
                    uint64_t lt20 = (w - UINT64_C(0x2020202020202020)) & ~w;
                    uint64_t xq = w ^ UINT64_C(0x2222222222222222),
                             xb = w ^ UINT64_C(0x5c5c5c5c5c5c5c5c);
                    uint64_t eq = ((xq - UINT64_C(0x0101010101010101)) & ~xq) |
                                  ((xb - UINT64_C(0x0101010101010101)) & ~xb);
                    if (likely(((lt20 | eq) & UINT64_C(0x8080808080808080)) == 0)) {
                        memcpy(out, &w, 8);
                        out += 8;
                        i += 8;
                        continue;
                    }
                    goto scalar_tail;
                }
                if (i < len) {
                    uint64_t wt;
                    memcpy(&wt, src + len - 8, 8);
                    uint64_t lt20 = (wt - UINT64_C(0x2020202020202020)) & ~wt;
                    uint64_t xq = wt ^ UINT64_C(0x2222222222222222),
                             xb = wt ^ UINT64_C(0x5c5c5c5c5c5c5c5c);
                    uint64_t eq = ((xq - UINT64_C(0x0101010101010101)) & ~xq) |
                                  ((xb - UINT64_C(0x0101010101010101)) & ~xb);
                    if (likely(((lt20 | eq) & UINT64_C(0x8080808080808080)) == 0)) {
                        memcpy(dst + 1 + len - 8, &wt, 8);
                        out = dst + 1 + len;
                        i = len;
                    }
                }
            } else if (len >= 4) {
                uint32_t w0, w1;
                memcpy(&w0, src, 4);
                memcpy(&w1, src + len - 4, 4);
                uint64_t w = ((uint64_t)w1 << 32) | (uint64_t)w0;
                uint64_t lt20 = (w - UINT64_C(0x2020202020202020)) & ~w;
                uint64_t xq = w ^ UINT64_C(0x2222222222222222),
                         xb = w ^ UINT64_C(0x5c5c5c5c5c5c5c5c);
                uint64_t eq = ((xq - UINT64_C(0x0101010101010101)) & ~xq) |
                              ((xb - UINT64_C(0x0101010101010101)) & ~xb);
                if (likely(((lt20 | eq) & UINT64_C(0x8080808080808080)) == 0)) {
                    memcpy(out, &w0, 4);
                    memcpy(out + len - 4, &w1, 4);
                    out += len;
                    i = len;
                }
            }
        scalar_tail:
            for (; i < len; i++) {
                uint8_t c = src[i];
                if (likely(c >= 0x20u && c != '"' && c != '\\')) {
                    *out++ = c;
                } else {
                    b->len = (int)(out - str8(b->str));
                    goto slow_escape;
                }
            }
            *out++ = '"';
            if (add_colon)
                *out++ = ':';
            b->len = (int)(out - str8(b->str));
            return 0;
        slow_escape:
            for (; i < len; i++) {
                uint8_t c = src[i];
                if (c >= 0x20u && c != '"' && c != '\\') {
                    if (string_buffer_putc8(b, c))
                        return -1;
                } else {
                    uint8_t esc = 0;
                    switch (c) {
                    case '\b':
                        esc = 'b';
                        break;
                    case '\t':
                        esc = 't';
                        break;
                    case '\n':
                        esc = 'n';
                        break;
                    case '\f':
                        esc = 'f';
                        break;
                    case '\r':
                        esc = 'r';
                        break;
                    case '"':
                        esc = '"';
                        break;
                    case '\\':
                        esc = '\\';
                        break;
                    default:
                        break;
                    }
                    if (esc) {
                        uint8_t pair[2] = {'\\', esc};
                        if (string_buffer_write8(b, pair, 2))
                            return -1;
                    } else {
                        static const char hex[16] = "0123456789abcdef";
                        uint8_t u6[6] = {
                            '\\', 'u', '0', '0', (uint8_t)hex[c >> 4], (uint8_t)hex[c & 15]};
                        if (string_buffer_write8(b, u6, 6))
                            return -1;
                    }
                }
            }
            if (string_buffer_putc8(b, '"'))
                return -1;
            if (add_colon && string_buffer_putc8(b, ':'))
                return -1;
            return 0;
        }
        return -1;
    }
    if (string_buffer_putc8(b, '"'))
        return -1;
    for (int i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (c >= 0x20u && c != '"' && c != '\\') {
            if (string_buffer_putc8(b, c))
                return -1;
        } else {
            uint8_t esc = 0;
            switch (c) {
            case '\b':
                esc = 'b';
                break;
            case '\t':
                esc = 't';
                break;
            case '\n':
                esc = 'n';
                break;
            case '\f':
                esc = 'f';
                break;
            case '\r':
                esc = 'r';
                break;
            case '"':
                esc = '"';
                break;
            case '\\':
                esc = '\\';
                break;
            default:
                break;
            }
            if (esc) {
                uint8_t pair[2] = {'\\', esc};
                if (string_buffer_write8(b, pair, 2))
                    return -1;
            } else {
                static const char hex[16] = "0123456789abcdef";
                uint8_t u6[6] = {'\\', 'u', '0', '0', (uint8_t)hex[c >> 4], (uint8_t)hex[c & 15]};
                if (string_buffer_write8(b, u6, 6))
                    return -1;
            }
        }
    }
    if (string_buffer_putc8(b, '"'))
        return -1;
    if (add_colon && string_buffer_putc8(b, ':'))
        return -1;
    return 0;
}

static inline int tjit_str8_is_array_index(const uint8_t *p, int len)
{
    if (len <= 0 || len > 10)
        return 0;
    uint32_t c0 = (uint32_t)(p[0] - '0');
    if (c0 > 9u)
        return 0;
    if (len == 1)
        return 1;
    if (c0 == 0u)
        return 0;
    uint64_t v = c0;
    for (int i = 1; i < len; i++) {
        uint32_t d = (uint32_t)(p[i] - '0');
        if (d > 9u)
            return 0;
        v = v * 10u + d;
    }
    return v < UINT32_C(0xffffffff);
}

/* Returns: 0 = serialized ok, 1 = clean bailout to upstream (zero JS side effects!), -1 = OOM exception */
static int tjit_json_stringify_rec(JSContext *ctx, StringBuffer *b, JSValueConst val,
                                   JSObject *obj_proto, JSObject **vis,
                                   TJitJsonStrShapeSlot *scache, int depth)
{
    if (unlikely(depth >= 64))
        return 1;
    int tag = JS_VALUE_GET_NORM_TAG(val);
    switch (tag) {
    case JS_TAG_INT:
        return tjit_sb_write_i32(b, JS_VALUE_GET_INT(val)) < 0 ? -1 : 0;
    case JS_TAG_BOOL:
        if (JS_VALUE_GET_BOOL(val))
            return string_buffer_write8(b, (const uint8_t *)"true", 4) < 0 ? -1 : 0;
        return string_buffer_write8(b, (const uint8_t *)"false", 5) < 0 ? -1 : 0;
    case JS_TAG_NULL:
        return string_buffer_write8(b, (const uint8_t *)"null", 4) < 0 ? -1 : 0;
    case JS_TAG_STRING: {
        JSString *s = JS_VALUE_GET_STRING(val);
        if (likely(!s->is_wide_char))
            return tjit_sb_quote_str8(b, str8(s), s->len, 0) < 0 ? -1 : 0;
        JSValue q = JS_ToQuotedString(ctx, val);
        if (JS_IsException(q))
            return -1;
        return string_buffer_concat_value_free(b, q) < 0 ? -1 : 0;
    }
    case JS_TAG_STRING_ROPE: {
        JSValue flat = JS_ToString(ctx, val);
        if (JS_IsException(flat))
            return -1;
        JSString *s = JS_VALUE_GET_STRING(flat);
        int rc;
        if (likely(!s->is_wide_char)) {
            rc = tjit_sb_quote_str8(b, str8(s), s->len, 0) < 0 ? -1 : 0;
        } else {
            JSValue q = JS_ToQuotedString(ctx, flat);
            rc = JS_IsException(q) ? -1 : (string_buffer_concat_value_free(b, q) < 0 ? -1 : 0);
        }
        JS_FreeValue(ctx, flat);
        return rc;
    }
    case JS_TAG_FLOAT64: {
        double d = JS_VALUE_GET_FLOAT64(val);
        if (unlikely(!isfinite(d)))
            return string_buffer_write8(b, (const uint8_t *)"null", 4) < 0 ? -1 : 0;
        if (d == 0.0)
            return string_buffer_putc8(b, '0') < 0 ? -1 : 0;
        if (d >= -2147483648.0 && d <= 2147483647.0) {
            int32_t iv = (int32_t)d;
            if ((double)iv == d)
                return tjit_sb_write_i32(b, iv) < 0 ? -1 : 0;
        } else if (d >= -9007199254740991.0 && d <= 9007199254740991.0) {
            int64_t iv64 = (int64_t)d;
            if ((double)iv64 == d)
                return tjit_sb_write_i64(b, iv64) < 0 ? -1 : 0;
        }
        if (string_buffer_concat_value(b, val) < 0)
            return -1;
        return 0;
    }
    case JS_TAG_OBJECT: {
        JSRuntime *rt = ctx->rt;
        if (unlikely(js_check_stack_overflow(rt, 2048 * QJS_JSON_STACK_MARGIN_SCALE)))
            return 1;
        JSObject *p = JS_VALUE_GET_OBJ(val);
        for (int k = 0; k < depth; k++) {
            if (unlikely(vis[k] == p))
                return 1; /* circular reference -> let upstream throw exact TypeError */
        }
        if (p->class_id == JS_CLASS_OBJECT && likely(!p->is_exotic)) {
            JSShape *sh = p->shape;
            if (unlikely(sh->proto != obj_proto && sh->proto != NULL))
                return 1;
            vis[depth] = p;
            if (likely(!b->is_wide_char && b->len + 2 <= b->size)) {
                str8(b->str)[b->len++] = '{';
            } else if (string_buffer_putc8(b, '{')) {
                return -1;
            }
            JSShapeProperty *prs = get_shape_prop(sh);
            uint32_t cnt = sh->prop_count;
            int has_content = 0;
            if (likely(scache != NULL && cnt <= 24u)) {
                uint32_t sidx = (uint32_t)(((uintptr_t)sh >> 5) ^ ((uintptr_t)sh >> 13)) & 63u;
                TJitJsonStrShapeSlot *sc = &scache[sidx];
                if (sc->sh != sh) {
                    TJitJsonStrShapeSlot *sc2 = &scache[(sidx + 1u) & 63u];
                    if (sc2->sh == sh)
                        sc = sc2;
                    else if (sc->sh != NULL && sc2->sh == NULL)
                        sc = sc2;
                }
                if (sc->sh == NULL && cnt > 0u && (sh->is_hashed & 1u) && !sh->deleted_prop_count) {
                    uint32_t cur_off = 0;
                    int all_clean = 1;
                    for (uint32_t i = 0; i < cnt; i++) {
                        JSAtom atom = prs[i].atom;
                        if (atom == JS_ATOM_NULL || __JS_AtomIsTaggedInt(atom) ||
                            atom == JS_ATOM_toJSON || atom >= rt->atom_size ||
                            prs[i].flags != JS_PROP_C_W_E) {
                            all_clean = 0;
                            break;
                        }
                        JSString *ks = rt->atom_array[atom];
                        if (!ks || ks->atom_type != JS_ATOM_TYPE_STRING || ks->is_wide_char ||
                            ks->len > 40) {
                            all_clean = 0;
                            break;
                        }
                        const uint8_t *kp = str8(ks);
                        int klen = ks->len;
                        if (klen > 0 && (uint32_t)(kp[0] - '0') <= 9u &&
                            tjit_str8_is_array_index(kp, klen)) {
                            all_clean = 0;
                            break;
                        }
                        for (int c_i = 0; c_i < klen; c_i++) {
                            uint8_t ch = kp[c_i];
                            if (ch < 0x20u || ch == '"' || ch == 0x5cu) {
                                all_clean = 0;
                                break;
                            }
                        }
                        if (!all_clean || cur_off + (uint32_t)klen + 3u > sizeof(sc->buf)) {
                            all_clean = 0;
                            break;
                        }
                        sc->off[i] = (uint16_t)cur_off;
                        sc->klen[i] = (uint8_t)(klen + 3);
                        sc->buf[cur_off] = '"';
                        if (klen > 0)
                            memcpy(sc->buf + cur_off + 1u, kp, (size_t)klen);
                        sc->buf[cur_off + 1u + (uint32_t)klen] = '"';
                        sc->buf[cur_off + 2u + (uint32_t)klen] = ':';
                        cur_off += (uint32_t)klen + 3u;
                    }
                    if (all_clean) {
                        sc->sh = js_dup_shape(sh);
                        sc->cnt = (uint16_t)cnt;
                    }
                }
                if (likely(sc->sh == sh)) {
                    for (uint32_t i = 0; i < cnt; i++) {
                        JSValue pv = p->prop[i].u.value;
                        int ptag = JS_VALUE_GET_NORM_TAG(pv);
                        if (ptag == JS_TAG_UNDEFINED || ptag == JS_TAG_SYMBOL)
                            continue;
                        if (ptag == JS_TAG_OBJECT) {
                            int fns = tjit_json_fn_skip_status(ctx, JS_VALUE_GET_OBJ(pv));
                            if (fns > 0)
                                continue;
                            if (unlikely(fns < 0))
                                return 1;
                        }
                        uint32_t kl = sc->klen[i];
                        if (likely(!b->is_wide_char && b->len + (int)kl + 2 <= b->size)) {
                            uint8_t *dst = str8(b->str) + b->len;
                            if (has_content)
                                *dst++ = ',';
                            memcpy(dst, sc->buf + sc->off[i], kl);
                            b->len = (int)(dst + kl - str8(b->str));
                        } else {
                            if (has_content && string_buffer_putc8(b, ','))
                                return -1;
                            if (string_buffer_write8(b, sc->buf + sc->off[i], (int)kl) < 0)
                                return -1;
                        }
                        int r =
                            tjit_json_stringify_rec(ctx, b, pv, obj_proto, vis, scache, depth + 1);
                        if (unlikely(r != 0))
                            return r;
                        has_content = 1;
                    }
                    if (likely(!b->is_wide_char && b->len + 1 <= b->size))
                        str8(b->str)[b->len++] = '}';
                    else if (string_buffer_putc8(b, '}'))
                        return -1;
                    return 0;
                }
            }
            for (uint32_t i = 0; i < cnt; i++) {
                JSAtom atom = prs[i].atom;
                if (unlikely(atom == JS_ATOM_NULL))
                    continue;
                if (unlikely(__JS_AtomIsTaggedInt(atom) || atom == JS_ATOM_toJSON ||
                             atom >= rt->atom_size))
                    return 1;
                uint32_t fl = prs[i].flags;
                if (unlikely(fl & JS_PROP_TMASK))
                    return 1;
                if (unlikely(!(fl & JS_PROP_ENUMERABLE)))
                    continue;
                JSString *ks = rt->atom_array[atom];
                if (unlikely(!ks || ks->atom_type != JS_ATOM_TYPE_STRING)) {
                    if (ks && ks->atom_type != JS_ATOM_TYPE_STRING)
                        continue; /* symbol property: ignored by JSON.stringify */
                    return 1;
                }
                if (unlikely(!ks->is_wide_char && ks->len > 0 &&
                             (uint32_t)(str8(ks)[0] - '0') <= 9u &&
                             tjit_str8_is_array_index(str8(ks), ks->len)))
                    return 1; /* numeric index key -> let upstream sort keys */
                JSValue pv = p->prop[i].u.value;
                int ptag = JS_VALUE_GET_NORM_TAG(pv);
                if (ptag == JS_TAG_UNDEFINED || ptag == JS_TAG_SYMBOL)
                    continue;
                if (ptag == JS_TAG_OBJECT) {
                    int fns = tjit_json_fn_skip_status(ctx, JS_VALUE_GET_OBJ(pv));
                    if (fns > 0)
                        continue;
                    if (unlikely(fns < 0))
                        return 1;
                }
                if (has_content) {
                    if (likely(!b->is_wide_char && b->len + 1 <= b->size))
                        str8(b->str)[b->len++] = ',';
                    else if (string_buffer_putc8(b, ','))
                        return -1;
                }
                if (likely(!ks->is_wide_char)) {
                    if (tjit_sb_quote_str8(b, str8(ks), ks->len, 1) < 0)
                        return -1;
                } else {
                    JSValue qk = JS_ToQuotedString(ctx, JS_MKPTR(JS_TAG_STRING, ks));
                    if (JS_IsException(qk))
                        return -1;
                    if (string_buffer_concat_value_free(b, qk) < 0 ||
                        string_buffer_putc8(b, ':') < 0)
                        return -1;
                }
                int r = tjit_json_stringify_rec(ctx, b, pv, obj_proto, vis, scache, depth + 1);
                if (unlikely(r != 0))
                    return r;
                has_content = 1;
            }
            if (likely(!b->is_wide_char && b->len + 1 <= b->size))
                str8(b->str)[b->len++] = '}';
            else if (string_buffer_putc8(b, '}'))
                return -1;
            return 0;
        }
        if (p->class_id == JS_CLASS_ARRAY &&
            likely(p->fast_array && p->shape == ctx->array_shape)) {
            uint32_t cnt = p->u.array.count;
            if (unlikely(JS_VALUE_GET_TAG(p->prop[0].u.value) != JS_TAG_INT ||
                         (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value) != cnt))
                return 1;
            vis[depth] = p;
            if (likely(!b->is_wide_char && b->len + 2 <= b->size))
                str8(b->str)[b->len++] = '[';
            else if (string_buffer_putc8(b, '['))
                return -1;
            JSValue *arr_vals = p->u.array.u.values;
            for (uint32_t i = 0; i < cnt; i++) {
                if (i > 0) {
                    if (likely(!b->is_wide_char && b->len + 1 <= b->size))
                        str8(b->str)[b->len++] = ',';
                    else if (string_buffer_putc8(b, ','))
                        return -1;
                }
                JSValue ev = arr_vals[i];
                int etag = JS_VALUE_GET_NORM_TAG(ev);
                if (etag == JS_TAG_UNDEFINED || etag == JS_TAG_SYMBOL) {
                    if (string_buffer_write8(b, (const uint8_t *)"null", 4) < 0)
                        return -1;
                    continue;
                }
                if (etag == JS_TAG_OBJECT) {
                    int fns = tjit_json_fn_skip_status(ctx, JS_VALUE_GET_OBJ(ev));
                    if (unlikely(fns < 0))
                        return 1;
                    if (fns > 0) {
                        if (string_buffer_write8(b, (const uint8_t *)"null", 4) < 0)
                            return -1;
                        continue;
                    }
                }
                int r = tjit_json_stringify_rec(ctx, b, ev, obj_proto, vis, scache, depth + 1);
                if (unlikely(r != 0))
                    return r;
            }
            if (likely(!b->is_wide_char && b->len + 1 <= b->size))
                str8(b->str)[b->len++] = ']';
            else if (string_buffer_putc8(b, ']'))
                return -1;
            return 0;
        }
        if (p->class_id == JS_CLASS_DATE) {
            QJSJsonFastState dst = {0};
            int dr = qjs_json_emit_date_fast(ctx, b, val, p, &dst);
            return dr > 0 ? 0 : (dr < 0 ? -1 : 1);
        }
        return 1;
    }
    default:
        return 1;
    }
}

#endif

/* Unified cross-backend JSON.stringify fast path (Native TJIT, Native Tier-0, WASM, PORTABLE).
 * Returns: 1 = handled (*out set), 0 = decline (0 JS side effects), -1 = exception. */
static no_inline int qjs_json_stringify_fast(JSContext *ctx, JSValueConst obj, JSValue *out)
{
    uint32_t tag = JS_VALUE_GET_NORM_TAG(obj);
    if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_SYMBOL) {
        *out = JS_UNDEFINED;
        return 1;
    }
#if defined(QJS_TJIT_ARCH_OK)
    {
        JSRuntime *rt = ctx->rt;
        TJitRuntime *jrt = rt->tjit_rt;
        bool is_top_date =
            (tag == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(obj)->class_id == JS_CLASS_DATE);
        if (likely(!is_top_date && jrt && jrt->enabled && tjit_is_enabled_rt(rt) &&
                   rt->fast_pool_ok &&
                   (rt->malloc_state.malloc_limit == 0 ||
                    rt->malloc_state.malloc_limit == (size_t)-1) &&
                   tjit_json_proto_has_no_tojson(ctx, jrt))) {
            StringBuffer b_s;
            int init_cap = 512;
            if (tag == JS_TAG_OBJECT) {
                JSObject *rp = JS_VALUE_GET_OBJ(obj);
                if (rp->class_id == JS_CLASS_ARRAY && rp->fast_array && rp->u.array.count > 16) {
                    uint64_t est = (uint64_t)rp->u.array.count * 64u;
                    init_cap = (est > 262144u) ? 262144 : (int)est;
                }
                if (jrt->last_json_out_len > (uint32_t)init_cap) {
                    uint64_t hint = (uint64_t)jrt->last_json_out_len +
                                    ((uint64_t)jrt->last_json_out_len >> 3) + 64u;
                    init_cap = (hint > 16777216u) ? 16777216 : (int)hint;
                }
            }
            if (string_buffer_init(ctx, &b_s, init_cap))
                return -1;
#pragma push_macro("calloc")
#undef calloc
            if (!jrt->json_str_cache)
                jrt->json_str_cache = calloc(64u, sizeof(TJitJsonStrShapeSlot));
#pragma pop_macro("calloc")
            JSObject *vis[64];
            JSObject *obj_proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
            int rc = tjit_json_stringify_rec(ctx, &b_s, obj, obj_proto, vis,
                                             (TJitJsonStrShapeSlot *)jrt->json_str_cache, 0);
            if (likely(rc == 0)) {
                if (tag == JS_TAG_OBJECT)
                    jrt->last_json_out_len = (uint32_t)b_s.len;
                JSValue res = string_buffer_end(&b_s);
                if (unlikely(JS_IsException(res)))
                    return -1;
                *out = res;
                return 1;
            }
            string_buffer_free(&b_s);
            return rc < 0 ? -1 : 0;
        }
    }
#endif
    int init_cap = 256;
    if (tag == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        if (p->class_id == JS_CLASS_OBJECT && !p->is_exotic && (p->shape->is_hashed & 1)) {
            if (ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit &&
                p->shape->prop_count >= 5)
                init_cap = 1536;
        } else if (qjs_json_is_dense_fast_array(p)) {
            if (ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit &&
                p->u.array.count >= 5)
                init_cap = 1024;
        } else if (p->class_id == JS_CLASS_DATE && !p->is_exotic && p->shape->prop_count == 0) {
            init_cap = 64;
        } else {
            return 0;
        }
    } else if (tag != JS_TAG_INT && tag != JS_TAG_FLOAT64 && tag != JS_TAG_BOOL &&
               tag != JS_TAG_NULL && tag != JS_TAG_STRING && tag != JS_TAG_STRING_ROPE) {
        return 0;
    }
    StringBuffer b_s;
    QJSJsonFastState st;
    st.obj_proto = NULL;
    st.arr_proto = NULL;
    st.clean_shape = NULL;
    st.clean_shape_fast_keys = false;
    st.date_proto_ok = 0;
    if (unlikely(string_buffer_init(ctx, &b_s, init_cap))) {
        if (init_cap <= 256)
            return -1;
        JS_FreeValue(ctx, JS_GetException(ctx));
        if (unlikely(string_buffer_init(ctx, &b_s, 256)))
            return -1;
    }
    int r = qjs_json_emit_val(ctx, &b_s, obj, &st, 0);
    if (r <= 0) {
        string_buffer_free(&b_s);
        return r;
    }
    JSValue res = string_buffer_end(&b_s);
    if (unlikely(JS_IsException(res)))
        return -1;
    *out = res;
    return 1;
}

/* ---- Fast Zero-Copy ASCII JSON.parse Engine ---- */
#define TJIT_JP_TMPL_BUCKETS 16u
#define TJIT_JP_TMPL_WAYS 4u
#define TJIT_JP_TMPL_SLOTS 64
#define TJIT_JP_MAX_TMPL_PROPS 32
#define TJIT_JP_ATOM_CACHE 256

typedef struct TJitJsonParseTmpl {
    JSShape *sh;
    const uint8_t *k0_ptr;
    uint32_t k0_len;
    uint32_t prop_count;
} TJitJsonParseTmpl;

static inline uint32_t tjit_jp_k0_bucket(const uint8_t *kp, uint32_t kl)
{
    uint32_t h = kl * 2654435761u;
    if (kl > 0)
        h ^= ((uint32_t)kp[0] << 8) ^ (uint32_t)kp[kl - 1u] ^ ((uint32_t)kp[kl >> 1] << 16);
    return ((h ^ (h >> 11)) & (TJIT_JP_TMPL_BUCKETS - 1u)) * TJIT_JP_TMPL_WAYS;
}

typedef struct TJitJsonAtomSlot {
    const uint8_t *ptr;
    uint32_t len;
    uint32_t hash;
    JSAtom atom;
} TJitJsonAtomSlot;

typedef struct TJitJsonParser {
    JSContext *ctx;
    JSRuntime *rt;
#if defined(QJS_TJIT_ARCH_OK)
    TJitRuntime *jrt;
#endif
    const uint8_t *p;
    const uint8_t *end;
    int oom;
    TJitJsonParseTmpl tmpl[TJIT_JP_TMPL_SLOTS];
    TJitJsonAtomSlot atoms[TJIT_JP_ATOM_CACHE];
} TJitJsonParser;

static inline void tjit_jp_skip_ws(TJitJsonParser *jp)
{
    const uint8_t *p = jp->p;
    const uint8_t *end = jp->end;
    while (p < end) {
        uint8_t c = *p;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
            p++;
        else
            break;
    }
    jp->p = p;
}

/* Scan an unescaped ASCII JSON string after opening '"'.
 * Sets *out_start and *out_len and advances jp->p past closing '"'.
 * Returns 1 if clean unescaped ASCII, 0 if escape or non-clean or syntax error. */
QJS_FAST_INLINE int tjit_jp_scan_unescaped_str(TJitJsonParser *jp, const uint8_t **out_start,
                                               uint32_t *out_len)
{
    const uint8_t *s = jp->p;
    const uint8_t *p = s;
    const uint8_t *end = jp->end;
#if (defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)) || defined(_WIN32)
    while (p + 8 <= end) {
        uint64_t w;
        memcpy(&w, p, 8);
        uint64_t lt20 = (w - UINT64_C(0x2020202020202020)) & ~w & UINT64_C(0x8080808080808080);
        uint64_t xq = w ^ UINT64_C(0x2222222222222222);
        uint64_t eq_q = (xq - UINT64_C(0x0101010101010101)) & ~xq & UINT64_C(0x8080808080808080);
        uint64_t xb = w ^ UINT64_C(0x5c5c5c5c5c5c5c5c);
        uint64_t eq_b = (xb - UINT64_C(0x0101010101010101)) & ~xb & UINT64_C(0x8080808080808080);
        uint64_t mask = lt20 | eq_q | eq_b;
        if (mask == 0) {
            p += 8;
            continue;
        }
        unsigned idx = (unsigned)(ctz64(mask) >> 3);
        p += idx;
        if (likely(*p == '"')) {
            *out_start = s;
            *out_len = (uint32_t)(p - s);
            jp->p = p + 1;
            return 1;
        }
        return 0;
    }
#endif
    while (p < end) {
        uint8_t c = *p;
        if (c == '"') {
            *out_start = s;
            *out_len = (uint32_t)(p - s);
            jp->p = p + 1;
            return 1;
        }
        if (c < 0x20u || c == '\\')
            return 0;
        p++;
    }
    return 0;
}

static JSValue tjit_jp_make_unescaped_str(TJitJsonParser *jp, const uint8_t *s, uint32_t len)
{
    JSContext *ctx = jp->ctx;
    if (len == 0)
        return js_empty_string(jp->rt);
    if (len == 1) {
#if defined(QJS_TJIT_ARCH_OK)
        JSValue r =
            jp->jrt ? tjit_new_char_fast(ctx, s[0]) : js_new_string8_len(ctx, (const char *)s, 1);
#else
        JSValue r = js_new_string8_len(ctx, (const char *)s, 1);
#endif
        if (unlikely(JS_IsException(r)))
            jp->oom = 1;
        return r;
    }
#if defined(QJS_TJIT_ARCH_OK) && !defined(FORCE_GC_AT_MALLOC)
#pragma push_macro("calloc")
#undef calloc
    if (len <= 48u && jp->jrt && qjs_tjit_pools_allowed(jp->rt) &&
        !jp->rt->malloc_state.malloc_limit) {
        TJitSubstrEntry *sc = (TJitSubstrEntry *)jp->jrt->substr_cache;
        if (unlikely(!sc)) {
            sc = (TJitSubstrEntry *)calloc(2048u, sizeof(TJitSubstrEntry));
            jp->jrt->substr_cache = sc;
        }
        if (likely(sc != NULL)) {
            uint32_t h = len * 2654435761u;
            uint16_t head2, tail2;
            memcpy(&head2, s, 2);
            memcpy(&tail2, s + len - 2, 2);
            h ^= ((uint32_t)head2 << 16) ^ (uint32_t)tail2;
            if (len >= 4u) {
                uint32_t mid4;
                memcpy(&mid4, s + (len >> 1) - 2u, 4);
                h = (h ^ mid4) * 2246822519u;
            }
            h ^= h >> 15;
            TJitSubstrEntry *e = &sc[h & 2047u];
            if (likely(e->s && e->hash == h && e->len == len && memcmp(str8(e->s), s, len) == 0)) {
                JS_REF_COUNT(e->s)++;
                return JS_MKPTR(JS_TAG_STRING, e->s);
            }
            JSValue cv = js_new_string8_len(ctx, (const char *)s, (int)len);
            if (unlikely(JS_IsException(cv))) {
                jp->oom = 1;
                return JS_EXCEPTION;
            }
            JSString *ns = JS_VALUE_GET_STRING(cv);
            sc = (TJitSubstrEntry *)jp->jrt->substr_cache;
            if (!ns->is_wide_char && likely(sc != NULL)) {
                e = &sc[h & 2047u];
                if (e->s)
                    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, e->s));
                JS_REF_COUNT(ns)++;
                e->s = ns;
                e->len = len;
                e->hash = h;
            }
            return cv;
        }
    }
#pragma pop_macro("calloc")
#endif
    JSValue r = js_new_string8_len(ctx, (const char *)s, (int)len);
    if (unlikely(JS_IsException(r)))
        jp->oom = 1;
    return r;
}

/* Parse a JSON string after opening '"' when escape characters are present.
 * Returns JS_UNINITIALIZED on syntax error (so caller falls back cleanly to JS_ParseJSON_internal). */
static JSValue tjit_jp_parse_escaped_str(TJitJsonParser *jp)
{
    JSContext *ctx = jp->ctx;
    const uint8_t *p = jp->p;
    const uint8_t *end = jp->end;
    StringBuffer b_s;
    if (string_buffer_init(ctx, &b_s, 32)) {
        jp->oom = 1;
        return JS_EXCEPTION;
    }
    while (p < end) {
        uint8_t c = *p++;
        if (c == '"') {
            jp->p = p;
            JSValue r = string_buffer_end(&b_s);
            if (JS_IsException(r))
                jp->oom = 1;
            return r;
        }
        if (unlikely(c < 0x20u)) {
            string_buffer_free(&b_s);
            return JS_UNINITIALIZED;
        }
        if (c != '\\') {
            if (string_buffer_putc8(&b_s, c)) {
                string_buffer_free(&b_s);
                jp->oom = 1;
                return JS_EXCEPTION;
            }
            continue;
        }
        if (unlikely(p >= end)) {
            string_buffer_free(&b_s);
            return JS_UNINITIALIZED;
        }
        uint8_t esc = *p++;
        uint32_t ch;
        switch (esc) {
        case '"':
            ch = '"';
            break;
        case '\\':
            ch = '\\';
            break;
        case '/':
            ch = '/';
            break;
        case 'b':
            ch = '\b';
            break;
        case 'f':
            ch = '\f';
            break;
        case 'n':
            ch = '\n';
            break;
        case 'r':
            ch = '\r';
            break;
        case 't':
            ch = '\t';
            break;
        case 'u': {
            if (unlikely(end - p < 4)) {
                string_buffer_free(&b_s);
                return JS_UNINITIALIZED;
            }
            uint32_t u = 0;
            for (int k = 0; k < 4; k++) {
                int h = from_hex(p[k]);
                if (unlikely(h < 0)) {
                    string_buffer_free(&b_s);
                    return JS_UNINITIALIZED;
                }
                u = (u << 4) | (uint32_t)h;
            }
            p += 4;
            /* Note: StringBuffer stores UTF-16 code units, so pushing high + low surrogate separately
             * via string_buffer_putc16 preserves exact ECMAScript UTF-16 string representation! */
            if (string_buffer_putc16(&b_s, u)) {
                string_buffer_free(&b_s);
                jp->oom = 1;
                return JS_EXCEPTION;
            }
            continue;
        }
        default:
            string_buffer_free(&b_s);
            return JS_UNINITIALIZED;
        }
        if (string_buffer_putc8(&b_s, ch)) {
            string_buffer_free(&b_s);
            jp->oom = 1;
            return JS_EXCEPTION;
        }
    }
    string_buffer_free(&b_s);
    return JS_UNINITIALIZED;
}

static inline JSAtom tjit_jp_intern_key(TJitJsonParser *jp, const uint8_t *kptr, uint32_t klen)
{
    uint32_t h = klen * 2654435761u;
    if (klen >= 4u) {
        uint32_t w0, w1;
        memcpy(&w0, kptr, 4);
        memcpy(&w1, kptr + klen - 4, 4);
        h ^= w0 ^ (w1 * 2246822519u);
    } else if (klen > 0u) {
        h ^= ((uint32_t)kptr[0] << 16) ^ ((uint32_t)kptr[klen >> 1] << 8) ^ kptr[klen - 1];
    }
    h ^= h >> 13;
    TJitJsonAtomSlot *s = &jp->atoms[h & (TJIT_JP_ATOM_CACHE - 1)];
    if (s->atom != JS_ATOM_NULL && s->hash == h && s->len == klen &&
        memcmp(s->ptr, kptr, klen) == 0) {
        return JS_DupAtom(jp->ctx, s->atom);
    }
    JSAtom a = JS_NewAtomLen(jp->ctx, (const char *)kptr, klen);
    if (unlikely(a == JS_ATOM_NULL)) {
        jp->oom = 1;
        return JS_ATOM_NULL;
    }
    if (!__JS_AtomIsTaggedInt(a)) {
        if (s->atom != JS_ATOM_NULL)
            JS_FreeAtom(jp->ctx, s->atom);
        s->ptr = kptr;
        s->len = klen;
        s->hash = h;
        s->atom = JS_DupAtom(jp->ctx, a);
    }
    return a;
}

static inline void tjit_jp_record_tmpl(TJitJsonParser *jp, JSShape *sh)
{
    uint32_t cnt = sh->prop_count;
    if (!(sh->is_hashed & 1u) || sh->deleted_prop_count || cnt == 0 || cnt > TJIT_JP_MAX_TMPL_PROPS)
        return;
    JSShapeProperty *prs = get_shape_prop(sh);
    JSRuntime *rt = jp->rt;
    const uint8_t *kp[TJIT_JP_MAX_TMPL_PROPS];
    uint32_t kl[TJIT_JP_MAX_TMPL_PROPS];
    for (uint32_t i = 0; i < cnt; i++) {
        JSAtom a = prs[i].atom;
        if (a == JS_ATOM_NULL || __JS_AtomIsTaggedInt(a) || a >= rt->atom_size)
            return;
        if (prs[i].flags != JS_PROP_C_W_E)
            return;
        JSString *ks = rt->atom_array[a];
        if (!ks || ks->atom_type != JS_ATOM_TYPE_STRING || ks->is_wide_char)
            return;
        kp[i] = str8(ks);
        kl[i] = (uint32_t)ks->len;
    }
    (void)kp;
    uint32_t base = tjit_jp_k0_bucket(kp[0], kl[0]);
    for (uint32_t w = 0; w < TJIT_JP_TMPL_WAYS; w++) {
        if (jp->tmpl[base + w].sh == sh)
            return;
    }
    if (jp->tmpl[base + TJIT_JP_TMPL_WAYS - 1u].sh)
        js_free_shape(rt, jp->tmpl[base + TJIT_JP_TMPL_WAYS - 1u].sh);
    for (uint32_t w = TJIT_JP_TMPL_WAYS - 1u; w > 0; w--)
        jp->tmpl[base + w] = jp->tmpl[base + w - 1u];
    jp->tmpl[base].sh = js_dup_shape(sh);
    jp->tmpl[base].k0_ptr = kp[0];
    jp->tmpl[base].k0_len = kl[0];
    jp->tmpl[base].prop_count = cnt;
}

static JSValue tjit_jp_parse_val(TJitJsonParser *jp, int depth);

static JSValue tjit_jp_parse_number(TJitJsonParser *jp)
{
    const uint8_t *start = jp->p;
    const uint8_t *p = start;
    const uint8_t *end = jp->end;
    int neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
        if (unlikely(p >= end))
            return JS_UNINITIALIZED;
    }
    uint32_t d0 = (uint32_t)(*p - '0');
    if (unlikely(d0 > 9u))
        return JS_UNINITIALIZED;
    p++;
    if (d0 == 0u) {
        if (unlikely(p < end && (uint32_t)(*p - '0') <= 9u))
            return JS_UNINITIALIZED; /* leading zero */
        if (likely(p >= end || (*p != '.' && *p != 'e' && *p != 'E'))) {
            jp->p = p;
            return neg ? JS_NewFloat64(jp->ctx, -0.0) : js_int32(0);
        }
    } else {
        uint64_t v = d0;
        int ndig = 1;
        while (p < end) {
            uint32_t d = (uint32_t)(*p - '0');
            if (d > 9u)
                break;
            if (ndig < 10) {
                v = v * 10u + d;
            }
            ndig++;
            p++;
        }
        if (likely(ndig <= 9 && (p >= end || (*p != '.' && *p != 'e' && *p != 'E')))) {
            jp->p = p;
            int32_t iv = neg ? -(int32_t)v : (int32_t)v;
            return js_int32(iv);
        }
        if (ndig == 10 && (p >= end || (*p != '.' && *p != 'e' && *p != 'E'))) {
            int64_t sv = neg ? -(int64_t)v : (int64_t)v;
            jp->p = p;
            if (sv >= INT32_MIN && sv <= INT32_MAX)
                return js_int32((int32_t)sv);
            return JS_NewFloat64(jp->ctx, (double)sv);
        }
    }
    /* Fractional, exponent, or >10-digit number: validate strict JSON number grammar then call js_atod */
    if (p < end && *p == '.') {
        p++;
        if (unlikely(p >= end || (uint32_t)(*p - '0') > 9u))
            return JS_UNINITIALIZED;
        while (p < end && (uint32_t)(*p - '0') <= 9u)
            p++;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-'))
            p++;
        if (unlikely(p >= end || (uint32_t)(*p - '0') > 9u))
            return JS_UNINITIALIZED;
        while (p < end && (uint32_t)(*p - '0') <= 9u)
            p++;
    }
    const char *atod_next = NULL;
    JSATODTempMem tmp_mem;
    double dval = js_atod((const char *)start, &atod_next, 10, 0, &tmp_mem);
    if (unlikely((const uint8_t *)atod_next != p))
        return JS_UNINITIALIZED;
    jp->p = p;
    return JS_NewFloat64(jp->ctx, dval);
}

static JSValue tjit_jp_parse_obj(TJitJsonParser *jp, int depth)
{
    JSContext *ctx = jp->ctx;
    jp->p++; /* skip '{' */
    tjit_jp_skip_ws(jp);
    if (unlikely(jp->p >= jp->end))
        return JS_UNINITIALIZED;
    if (*jp->p == '}') {
        jp->p++;
        JSValue eo = JS_NewObject(ctx);
        if (unlikely(JS_IsException(eo)))
            jp->oom = 1;
        return eo;
    }
    if (unlikely(*jp->p != '"'))
        return JS_UNINITIALIZED;

    /* Speculative Template Shape Fast Path */
    const uint8_t *saved_p = jp->p;
    jp->p++;
    const uint8_t *k0_ptr = NULL;
    uint32_t k0_len = 0;
    if (likely(tjit_jp_scan_unescaped_str(jp, &k0_ptr, &k0_len))) {
        uint32_t bbase = tjit_jp_k0_bucket(k0_ptr, k0_len);
        TJitJsonParseTmpl *t = NULL;
        uint32_t cur_w = 0;
        for (uint32_t w = 0; w < TJIT_JP_TMPL_WAYS; w++) {
            TJitJsonParseTmpl *cand = &jp->tmpl[bbase + w];
            if (cand->sh && cand->k0_len == k0_len &&
                (k0_len == 0 || memcmp(cand->k0_ptr, k0_ptr, k0_len) == 0)) {
                t = cand;
                cur_w = w;
                break;
            }
        }
        if (t != NULL) {
            JSShape *tsh =
                js_dup_shape(t->sh); /* pin template shape across nested recursive parses! */
            uint32_t n = t->prop_count;
            JSShapeProperty *tprs = get_shape_prop(tsh);
            JSValue vals[TJIT_JP_MAX_TMPL_PROPS];
            uint32_t matched = 0;
            tjit_jp_skip_ws(jp);
            if (likely(jp->p < jp->end && *jp->p == ':')) {
                jp->p++;
                JSValue v0 = tjit_jp_parse_val(jp, depth + 1);
                if (unlikely(JS_IsException(v0) || JS_IsUninitialized(v0))) {
                    js_free_shape(jp->rt, tsh);
                    return v0;
                }
                vals[0] = v0;
                matched = 1;
                int exact_hit = 0;
                for (;;) {
                    tjit_jp_skip_ws(jp);
                    if (unlikely(jp->p >= jp->end)) {
                        for (uint32_t j = 0; j < matched; j++)
                            JS_FreeValue(ctx, vals[j]);
                        js_free_shape(jp->rt, tsh);
                        return JS_UNINITIALIZED;
                    }
                    if (*jp->p == '}') {
                        if (matched != n) {
                            for (uint32_t w = 0; w < TJIT_JP_TMPL_WAYS; w++) {
                                if (w == cur_w)
                                    continue;
                                TJitJsonParseTmpl *alt = &jp->tmpl[bbase + w];
                                if (alt->sh && alt->prop_count == matched) {
                                    JSShapeProperty *aprs = get_shape_prop(alt->sh);
                                    uint32_t m = 0;
                                    for (; m < matched; m++)
                                        if (aprs[m].atom != tprs[m].atom)
                                            break;
                                    if (m == matched) {
                                        js_free_shape(jp->rt, tsh);
                                        tsh = js_dup_shape(alt->sh);
                                        tprs = get_shape_prop(tsh);
                                        n = matched;
                                        cur_w = w;
                                        break;
                                    }
                                }
                            }
                        }
                        if (matched == n) {
                            jp->p++;
                            exact_hit = 1;
                        }
                        break;
                    }
                    if (unlikely(*jp->p != ',')) {
                        for (uint32_t j = 0; j < matched; j++)
                            JS_FreeValue(ctx, vals[j]);
                        js_free_shape(jp->rt, tsh);
                        return JS_UNINITIALIZED;
                    }
                    const uint8_t *comma_p = jp->p;
                    jp->p++;
                    tjit_jp_skip_ws(jp);
                    if (unlikely(jp->p >= jp->end || *jp->p != '"')) {
                        for (uint32_t j = 0; j < matched; j++)
                            JS_FreeValue(ctx, vals[j]);
                        js_free_shape(jp->rt, tsh);
                        return JS_UNINITIALIZED;
                    }
                    jp->p++;
                    const uint8_t *ki_ptr = NULL;
                    uint32_t ki_len = 0;
                    if (!tjit_jp_scan_unescaped_str(jp, &ki_ptr, &ki_len)) {
                        jp->p = comma_p;
                        break;
                    }
                    int key_ok = 0;
                    if (matched < n) {
                        JSString *exp_ks = jp->rt->atom_array[tprs[matched].atom];
                        if ((uint32_t)exp_ks->len == ki_len &&
                            (ki_len == 0 || memcmp(str8(exp_ks), ki_ptr, ki_len) == 0))
                            key_ok = 1;
                    }
                    if (!key_ok) {
                        for (uint32_t w = 0; w < TJIT_JP_TMPL_WAYS; w++) {
                            if (w == cur_w)
                                continue;
                            TJitJsonParseTmpl *alt = &jp->tmpl[bbase + w];
                            if (alt->sh && alt->prop_count > matched) {
                                JSShapeProperty *aprs = get_shape_prop(alt->sh);
                                uint32_t m = 0;
                                for (; m < matched; m++)
                                    if (aprs[m].atom != tprs[m].atom)
                                        break;
                                if (m == matched) {
                                    JSString *aks = jp->rt->atom_array[aprs[matched].atom];
                                    if ((uint32_t)aks->len == ki_len &&
                                        (ki_len == 0 || memcmp(str8(aks), ki_ptr, ki_len) == 0)) {
                                        js_free_shape(jp->rt, tsh);
                                        tsh = js_dup_shape(alt->sh);
                                        tprs = get_shape_prop(tsh);
                                        n = alt->prop_count;
                                        cur_w = w;
                                        key_ok = 1;
                                        break;
                                    }
                                }
                            }
                        }
                        if (!key_ok) {
                            jp->p = comma_p;
                            break;
                        }
                    }
                    tjit_jp_skip_ws(jp);
                    if (unlikely(jp->p >= jp->end || *jp->p != ':')) {
                        for (uint32_t j = 0; j < matched; j++)
                            JS_FreeValue(ctx, vals[j]);
                        js_free_shape(jp->rt, tsh);
                        return JS_UNINITIALIZED;
                    }
                    jp->p++;
                    JSValue vi = tjit_jp_parse_val(jp, depth + 1);
                    if (unlikely(JS_IsException(vi) || JS_IsUninitialized(vi))) {
                        for (uint32_t j = 0; j < matched; j++)
                            JS_FreeValue(ctx, vals[j]);
                        js_free_shape(jp->rt, tsh);
                        return vi;
                    }
                    vals[matched++] = vi;
                }
                if (likely(exact_hit)) {
                    /* Transfer ownership of tsh directly to JS_NewObjectFromShape! */
                    JSValue obj = JS_NewObjectFromShape(ctx, tsh, JS_CLASS_OBJECT, NULL);
                    if (unlikely(JS_IsException(obj))) {
                        for (uint32_t j = 0; j < n; j++)
                            JS_FreeValue(ctx, vals[j]);
                        jp->oom = 1;
                        return JS_EXCEPTION;
                    }
                    JSObject *op = JS_VALUE_GET_OBJ(obj);
                    for (uint32_t j = 0; j < n; j++)
                        op->prop[j].u.value = vals[j];
                    return obj;
                }
                /* Partial template prefix match: build object with matched[0..matched-1] and continue! */
                JSValue obj = JS_NewObject(ctx);
                if (unlikely(JS_IsException(obj))) {
                    for (uint32_t j = 0; j < matched; j++)
                        JS_FreeValue(ctx, vals[j]);
                    js_free_shape(jp->rt, tsh);
                    jp->oom = 1;
                    return JS_EXCEPTION;
                }
                for (uint32_t j = 0; j < matched; j++) {
                    if (unlikely(JS_DefinePropertyValue(ctx, obj, tprs[j].atom, vals[j],
                                                        JS_PROP_C_W_E) < 0)) {
                        for (uint32_t r = j + 1; r < matched; r++)
                            JS_FreeValue(ctx, vals[r]);
                        js_free_shape(jp->rt, tsh);
                        JS_FreeValue(ctx, obj);
                        jp->oom = 1;
                        return JS_EXCEPTION;
                    }
                }
                js_free_shape(jp->rt, tsh);
                if (*jp->p == '}') {
                    jp->p++;
                    JSObject *op = JS_VALUE_GET_OBJ(obj);
                    if (likely(!op->is_exotic &&
                               op->shape->proto ==
                                   JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])))
                        tjit_jp_record_tmpl(jp, op->shape);
                    return obj;
                }
                jp->p++; /* skip ',' */
                tjit_jp_skip_ws(jp);
                goto general_obj_next_prop_have_obj;
            general_obj_next_prop_have_obj:
                for (;;) {
                    if (unlikely(jp->p >= jp->end || *jp->p != '"')) {
                        JS_FreeValue(ctx, obj);
                        return JS_UNINITIALIZED;
                    }
                    jp->p++;
                    JSAtom prop_atom;
                    const uint8_t *kp = NULL;
                    uint32_t kl = 0;
                    if (likely(tjit_jp_scan_unescaped_str(jp, &kp, &kl))) {
                        prop_atom = tjit_jp_intern_key(jp, kp, kl);
                        if (unlikely(prop_atom == JS_ATOM_NULL)) {
                            JS_FreeValue(ctx, obj);
                            return JS_EXCEPTION;
                        }
                    } else {
                        jp->p =
                            kp ? kp
                               : (jp->p); /* Note: scan_unescaped_str leaves jp->p unchanged on 0! */
                        JSValue ks = tjit_jp_parse_escaped_str(jp);
                        if (unlikely(JS_IsException(ks) || JS_IsUninitialized(ks))) {
                            JS_FreeValue(ctx, obj);
                            return ks;
                        }
                        prop_atom = JS_ValueToAtom(ctx, ks);
                        JS_FreeValue(ctx, ks);
                        if (unlikely(prop_atom == JS_ATOM_NULL)) {
                            jp->oom = 1;
                            JS_FreeValue(ctx, obj);
                            return JS_EXCEPTION;
                        }
                    }
                    tjit_jp_skip_ws(jp);
                    if (unlikely(jp->p >= jp->end || *jp->p != ':')) {
                        JS_FreeAtom(ctx, prop_atom);
                        JS_FreeValue(ctx, obj);
                        return JS_UNINITIALIZED;
                    }
                    jp->p++;
                    JSValue pv = tjit_jp_parse_val(jp, depth + 1);
                    if (unlikely(JS_IsException(pv) || JS_IsUninitialized(pv))) {
                        JS_FreeAtom(ctx, prop_atom);
                        JS_FreeValue(ctx, obj);
                        return pv;
                    }
                    int drc = JS_DefinePropertyValue(ctx, obj, prop_atom, pv, JS_PROP_C_W_E);
                    JS_FreeAtom(ctx, prop_atom);
                    if (unlikely(drc < 0)) {
                        jp->oom = 1;
                        JS_FreeValue(ctx, obj);
                        return JS_EXCEPTION;
                    }
                    tjit_jp_skip_ws(jp);
                    if (unlikely(jp->p >= jp->end)) {
                        JS_FreeValue(ctx, obj);
                        return JS_UNINITIALIZED;
                    }
                    if (*jp->p == '}') {
                        jp->p++;
                        JSObject *op = JS_VALUE_GET_OBJ(obj);
                        if (likely(!op->is_exotic &&
                                   op->shape->proto ==
                                       JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])))
                            tjit_jp_record_tmpl(jp, op->shape);
                        return obj;
                    }
                    if (unlikely(*jp->p != ',')) {
                        JS_FreeValue(ctx, obj);
                        return JS_UNINITIALIZED;
                    }
                    jp->p++;
                    tjit_jp_skip_ws(jp);
                }
            }
            js_free_shape(jp->rt, tsh);
        }
    }

    /* General Object Loop (rewind to saved_p at first '"') */
    jp->p = saved_p;
    JSValue obj = JS_NewObject(ctx);
    if (unlikely(JS_IsException(obj))) {
        jp->oom = 1;
        return JS_EXCEPTION;
    }
    for (;;) {
        if (unlikely(jp->p >= jp->end || *jp->p != '"')) {
            JS_FreeValue(ctx, obj);
            return JS_UNINITIALIZED;
        }
        jp->p++;
        const uint8_t *after_q = jp->p;
        JSAtom prop_atom;
        const uint8_t *kp = NULL;
        uint32_t kl = 0;
        if (likely(tjit_jp_scan_unescaped_str(jp, &kp, &kl))) {
            prop_atom = tjit_jp_intern_key(jp, kp, kl);
            if (unlikely(prop_atom == JS_ATOM_NULL)) {
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        } else {
            jp->p = after_q;
            JSValue ks = tjit_jp_parse_escaped_str(jp);
            if (unlikely(JS_IsException(ks) || JS_IsUninitialized(ks))) {
                JS_FreeValue(ctx, obj);
                return ks;
            }
            prop_atom = JS_ValueToAtom(ctx, ks);
            JS_FreeValue(ctx, ks);
            if (unlikely(prop_atom == JS_ATOM_NULL)) {
                jp->oom = 1;
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        tjit_jp_skip_ws(jp);
        if (unlikely(jp->p >= jp->end || *jp->p != ':')) {
            JS_FreeAtom(ctx, prop_atom);
            JS_FreeValue(ctx, obj);
            return JS_UNINITIALIZED;
        }
        jp->p++;
        JSValue pv = tjit_jp_parse_val(jp, depth + 1);
        if (unlikely(JS_IsException(pv) || JS_IsUninitialized(pv))) {
            JS_FreeAtom(ctx, prop_atom);
            JS_FreeValue(ctx, obj);
            return pv;
        }
        int drc = JS_DefinePropertyValue(ctx, obj, prop_atom, pv, JS_PROP_C_W_E);
        JS_FreeAtom(ctx, prop_atom);
        if (unlikely(drc < 0)) {
            jp->oom = 1;
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        tjit_jp_skip_ws(jp);
        if (unlikely(jp->p >= jp->end)) {
            JS_FreeValue(ctx, obj);
            return JS_UNINITIALIZED;
        }
        if (*jp->p == '}') {
            jp->p++;
            JSObject *op = JS_VALUE_GET_OBJ(obj);
            if (likely(!op->is_exotic &&
                       op->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])))
                tjit_jp_record_tmpl(jp, op->shape);
            return obj;
        }
        if (unlikely(*jp->p != ',')) {
            JS_FreeValue(ctx, obj);
            return JS_UNINITIALIZED;
        }
        jp->p++;
        tjit_jp_skip_ws(jp);
    }
}

static inline JSValue qjs_json_alloc_arr_fast(JSContext *ctx, uint32_t cnt, JSValue *els)
{
#if defined(QJS_TJIT_ARCH_OK)
    return tjit_json_alloc_arr_fast(ctx, cnt, els);
#else
    JSValue arr = JS_NewArray(ctx);
    if (unlikely(JS_IsException(arr)) || cnt == 0)
        return arr;
    JSValue *vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * cnt);
    if (unlikely(!vbuf)) {
        JS_FreeValue(ctx, arr);
        return JS_EXCEPTION;
    }
    memcpy(vbuf, els, sizeof(JSValue) * cnt);
    JSObject *ao = JS_VALUE_GET_OBJ(arr);
    ao->u.array.u.values = vbuf;
    ao->u.array.count = cnt;
    ao->u.array.u1.size = cnt;
    ao->prop[0].u.value = js_int32((int32_t)cnt);
    return arr;
#endif
}

static JSValue tjit_jp_parse_arr(TJitJsonParser *jp, int depth)
{
    JSContext *ctx = jp->ctx;
    jp->p++; /* skip '[' */
    tjit_jp_skip_ws(jp);
    if (unlikely(jp->p >= jp->end))
        return JS_UNINITIALIZED;
    if (*jp->p == ']') {
        jp->p++;
        JSValue ea = qjs_json_alloc_arr_fast(ctx, 0, NULL);
        if (unlikely(JS_IsException(ea)))
            jp->oom = 1;
        return ea;
    }
    JSValue stk_els[16];
    JSValue *els = stk_els;
    uint32_t cnt = 0, cap = 16;
    for (;;) {
        JSValue el = tjit_jp_parse_val(jp, depth + 1);
        if (unlikely(JS_IsException(el) || JS_IsUninitialized(el))) {
            for (uint32_t i = 0; i < cnt; i++)
                JS_FreeValue(ctx, els[i]);
            if (els != stk_els)
                js_free(ctx, els);
            return el;
        }
        if (unlikely(cnt == cap)) {
            if (unlikely(cap > (1u << 28))) {
                JS_FreeValue(ctx, el);
                for (uint32_t i = 0; i < cnt; i++)
                    JS_FreeValue(ctx, els[i]);
                if (els != stk_els)
                    js_free(ctx, els);
                jp->oom = 1;
                return JS_ThrowOutOfMemory(ctx);
            }
            uint32_t ncap = cap * 2u;
            JSValue *nels;
            if (els == stk_els) {
                nels = (JSValue *)js_malloc(ctx, sizeof(JSValue) * ncap);
                if (likely(nels != NULL))
                    memcpy(nels, stk_els, sizeof(JSValue) * cnt);
            } else {
                nels = (JSValue *)js_realloc(ctx, els, sizeof(JSValue) * ncap);
            }
            if (unlikely(!nels)) {
                JS_FreeValue(ctx, el);
                for (uint32_t i = 0; i < cnt; i++)
                    JS_FreeValue(ctx, els[i]);
                if (els != stk_els)
                    js_free(ctx, els);
                jp->oom = 1;
                return JS_EXCEPTION;
            }
            els = nels;
            cap = ncap;
        }
        els[cnt++] = el;
        tjit_jp_skip_ws(jp);
        if (unlikely(jp->p >= jp->end)) {
            for (uint32_t i = 0; i < cnt; i++)
                JS_FreeValue(ctx, els[i]);
            if (els != stk_els)
                js_free(ctx, els);
            return JS_UNINITIALIZED;
        }
        if (*jp->p == ']') {
            jp->p++;
            break;
        }
        if (unlikely(*jp->p != ',')) {
            for (uint32_t i = 0; i < cnt; i++)
                JS_FreeValue(ctx, els[i]);
            if (els != stk_els)
                js_free(ctx, els);
            return JS_UNINITIALIZED;
        }
        jp->p++;
    }

    if (els == stk_els && cnt <= 8u) {
        JSValue arr8 = qjs_json_alloc_arr_fast(ctx, cnt, stk_els);
        if (unlikely(JS_IsException(arr8))) {
            for (uint32_t i = 0; i < cnt; i++)
                JS_FreeValue(ctx, stk_els[i]);
            jp->oom = 1;
            return JS_EXCEPTION;
        }
        return arr8;
    }
    JSValue arr = JS_NewArray(ctx);
    if (unlikely(JS_IsException(arr))) {
        for (uint32_t i = 0; i < cnt; i++)
            JS_FreeValue(ctx, els[i]);
        if (els != stk_els)
            js_free(ctx, els);
        jp->oom = 1;
        return JS_EXCEPTION;
    }
    JSObject *ap = JS_VALUE_GET_OBJ(arr);
    JSValue *vbuf;
    if (els == stk_els) {
        vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * cnt);
        if (unlikely(!vbuf)) {
            for (uint32_t i = 0; i < cnt; i++)
                JS_FreeValue(ctx, els[i]);
            JS_FreeValue(ctx, arr);
            jp->oom = 1;
            return JS_EXCEPTION;
        }
        memcpy(vbuf, stk_els, sizeof(JSValue) * cnt);
    } else {
        vbuf = els;
    }
    ap->u.array.u.values = vbuf;
    ap->u.array.u1.size = (els == stk_els) ? (int)cnt : (int)cap;
    ap->u.array.count = (int)cnt;
    ap->prop[0].u.value = js_int32((int32_t)cnt);
    return arr;
}

static JSValue tjit_jp_parse_val(TJitJsonParser *jp, int depth)
{
    if (unlikely(depth >= 96 ||
                 js_check_stack_overflow(jp->rt, 4096 * QJS_JSON_STACK_MARGIN_SCALE)))
        return JS_UNINITIALIZED;
    tjit_jp_skip_ws(jp);
    if (unlikely(jp->p >= jp->end))
        return JS_UNINITIALIZED;
    uint8_t c = *jp->p;
    switch (c) {
    case '{':
        return tjit_jp_parse_obj(jp, depth);
    case '[':
        return tjit_jp_parse_arr(jp, depth);
    case '"': {
        const uint8_t *after_q = ++jp->p;
        const uint8_t *sp = NULL;
        uint32_t sl = 0;
        if (likely(tjit_jp_scan_unescaped_str(jp, &sp, &sl)))
            return tjit_jp_make_unescaped_str(jp, sp, sl);
        jp->p = after_q;
        return tjit_jp_parse_escaped_str(jp);
    }
    case 't':
        if (likely(jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0)) {
            jp->p += 4;
            return JS_TRUE;
        }
        return JS_UNINITIALIZED;
    case 'f':
        if (likely(jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0)) {
            jp->p += 5;
            return JS_FALSE;
        }
        return JS_UNINITIALIZED;
    case 'n':
        if (likely(jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0)) {
            jp->p += 4;
            return JS_NULL;
        }
        return JS_UNINITIALIZED;
    case '-':
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9':
        return tjit_jp_parse_number(jp);
    default:
        return JS_UNINITIALIZED;
    }
}

static JSValue qjs_json_parse_fast(JSContext *ctx, JSValueConst text_val, int *p_ok)
{
    *p_ok = 0;
    JSRuntime *rt = ctx->rt;
    int ttag = JS_VALUE_GET_NORM_TAG(text_val);
    JSValue flat_rope = JS_UNDEFINED;
    JSString *str_p;
    if (ttag == JS_TAG_STRING) {
        str_p = JS_VALUE_GET_STRING(text_val);
    } else if (ttag == JS_TAG_STRING_ROPE) {
        flat_rope = JS_ToString(ctx, text_val);
        if (unlikely(JS_IsException(flat_rope))) {
            *p_ok = 1;
            return JS_EXCEPTION;
        }
        str_p = JS_VALUE_GET_STRING(flat_rope);
    } else {
        return JS_UNDEFINED;
    }
    if (unlikely(str_p->is_wide_char)) {
        JS_FreeValue(ctx, flat_rope);
        return JS_UNDEFINED;
    }
    const uint8_t *buf = str8(str_p);
    size_t len = (size_t)str_p->len;
    /* Verify pure 7-bit ASCII in 8-byte SWAR chunks so zero UTF-8 transcoding is needed! */
    size_t idx = 0;
    while (idx + 8 <= len) {
        uint64_t w;
        memcpy(&w, buf + idx, 8);
        if (unlikely((w & UINT64_C(0x8080808080808080)) != 0)) {
            JS_FreeValue(ctx, flat_rope);
            return JS_UNDEFINED;
        }
        idx += 8;
    }
    for (; idx < len; idx++) {
        if (unlikely(buf[idx] >= 0x80u)) {
            JS_FreeValue(ctx, flat_rope);
            return JS_UNDEFINED;
        }
    }

    TJitJsonParser jp;
    jp.ctx = ctx;
    jp.rt = rt;
#if defined(QJS_TJIT_ARCH_OK)
    jp.jrt = tjit_is_enabled_rt(rt) ? rt->tjit_rt : NULL;
#endif
    jp.p = buf;
    jp.end = buf + len;
    jp.oom = 0;
    memset(jp.tmpl, 0, sizeof(jp.tmpl));
    memset(jp.atoms, 0, sizeof(jp.atoms));

    JSValue res = tjit_jp_parse_val(&jp, 0);
    if (likely(!JS_IsException(res) && !JS_IsUninitialized(res))) {
        tjit_jp_skip_ws(&jp);
        if (unlikely(jp.p != jp.end)) {
            JS_FreeValue(ctx, res);
            res = JS_UNINITIALIZED;
        }
    }

    for (int i = 0; i < TJIT_JP_TMPL_SLOTS; i++) {
        if (jp.tmpl[i].sh)
            js_free_shape(rt, jp.tmpl[i].sh);
    }
    for (int i = 0; i < TJIT_JP_ATOM_CACHE; i++) {
        if (jp.atoms[i].atom != JS_ATOM_NULL)
            JS_FreeAtom(ctx, jp.atoms[i].atom);
    }
    JS_FreeValue(ctx, flat_rope);

    if (likely(!JS_IsUninitialized(res))) {
        *p_ok = 1;
        return res;
    }
    return JS_UNDEFINED;
}
