/* Common-C String & RegExp compile-cache fast paths (included via framework-fastpaths.inc). */

#ifdef QJS_PROPERTY_IC
typedef struct QJS_UNIFIED_CACHE_MAY_ALIAS QjsRegExpSymReplaceCache {
    uint64_t epoch;
    uint64_t mega_epoch;
    JSContext *ctx;
    JSObject *proto;
    JSShape *proto_shape;
    JSObject *fn_obj;
    JSCFunction *fn;
    uint32_t proto_prop_count;
    uint32_t slot;
} QjsRegExpSymReplaceCache;

QJS_UNIFIED_OR_FAST_TLS_VAR(QjsRegExpSymReplaceCache, qjs_regexp_sym_replace_cache, 64,
                            REGEXP_SYM_REPLACE_CACHE, "unified TLS regexp_sym_replace_cache layout")
#endif

/* Non-consuming ASCII case helpers for native fast-cfunc dispatchers and core builtins:
 * qjs_string_ascii_case_scan8 returns:
 *   len        -> already in target ASCII case (caller returns js_dup without C-frame setup)
 *   < len      -> index of first ASCII letter needing conversion (stops immediately)
 *   UINT32_MAX -> non-ASCII byte >= 0x80 found before any change (fallback to Unicode path) */
QJS_FAST_INLINE uint32_t qjs_string_ascii_case_scan8(const uint8_t *src, uint32_t len, int to_lower)
{
    uint8_t lo = to_lower ? (uint8_t)'A' : (uint8_t)'a';
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (unlikely(c >= 0x80))
            return UINT32_MAX;
        if ((uint8_t)(c - lo) <= (uint8_t)('Z' - 'A'))
            return i;
    }
    return len;
}

QJS_FAST_INLINE __maybe_unused JSValue qjs_string_ascii_case_alloc8(JSContext *ctx, JSString *p,
                                                                    int to_lower,
                                                                    uint32_t first_change)
{
    uint32_t len = p->len;
    const uint8_t *src = str8(p);
    uint8_t lo = to_lower ? (uint8_t)'A' : (uint8_t)'a';
    JSString *out = js_alloc_string(ctx, (int)len, 0);
    if (unlikely(!out))
        return JS_EXCEPTION;
    uint8_t *dst = str8(out);
    if (first_change > 0)
        memcpy(dst, src, first_change);
    for (uint32_t i = first_change; i < len; i++) {
        uint8_t c = src[i];
        if (unlikely(c >= 0x80)) {
            JS_FreeValue(ctx, JS_MKPTR(JS_TAG_STRING, out));
            return JS_UNDEFINED;
        }
        dst[i] = ((uint8_t)(c - lo) <= (uint8_t)('Z' - 'A')) ? (uint8_t)(c ^ 0x20) : c;
    }
    dst[len] = '\0';
    return JS_MKPTR(JS_TAG_STRING, out);
}

/* F1.2: Zero-alloc ASCII fast path for String.prototype.toLowerCase / toUpperCase.
 * Takes ownership of val on hit/exception; returns JS_UNDEFINED (without freeing val)
 * if val contains any non-ASCII byte >= 0x80 so caller runs the full Unicode path. */
static JSValue qjs_string_ascii_case_fast(JSContext *ctx, JSValue val, int to_lower)
{
    JSString *p = JS_VALUE_GET_STRING(val);
    if (unlikely(p->is_wide_char))
        return JS_UNDEFINED;
    uint32_t first_change = qjs_string_ascii_case_scan8(str8(p), p->len, to_lower);
    if (first_change == UINT32_MAX)
        return JS_UNDEFINED;
    if (first_change == p->len)
        return val;
    JSValue res = qjs_string_ascii_case_alloc8(ctx, p, to_lower, first_change);
    if (JS_IsUndefined(res))
        return JS_UNDEFINED;
    JS_FreeValue(ctx, val);
    return res;
}

/* F1.3: SIMD memchr + direct fast-array path for String.prototype.split(1-byte-sep).
 * Populates freshly allocated empty fast array A; returns 0 on success, -1 on exception. */
static int qjs_string_split_single_byte_fast(JSContext *ctx, JSString *sp, uint8_t sep,
                                             uint32_t lim, JSValue A)
{
    const uint8_t *buf = str8(sp);
    uint32_t s = sp->len;
    uint32_t p = 0;
    uint32_t lengthA = 0;
    JSValue stack_vals[32];
    JSValue *vals = stack_vals;
    uint32_t cap = 32;
    JSObject *ao = JS_VALUE_GET_OBJ(A);

    while (lengthA < lim) {
        const uint8_t *hit =
            (p < s) ? (const uint8_t *)memchr(buf + p, sep, (size_t)(s - p)) : NULL;
        uint32_t end = hit ? (uint32_t)(hit - buf) : s;
        JSValue seg = js_sub_string(ctx, sp, (int)p, (int)end);
        if (unlikely(JS_IsException(seg)))
            goto fail;
        if (unlikely(lengthA == cap)) {
            if (cap > UINT32_MAX / 2) {
                JS_FreeValue(ctx, seg);
                JS_ThrowOutOfMemory(ctx);
                goto fail;
            }
            uint32_t new_cap = cap * 2;
            JSValue *nv = (vals == stack_vals)
                              ? (JSValue *)js_malloc(ctx, (size_t)new_cap * sizeof(JSValue))
                              : (JSValue *)js_realloc(ctx, vals, (size_t)new_cap * sizeof(JSValue));
            if (unlikely(!nv)) {
                JS_FreeValue(ctx, seg);
                goto fail;
            }
            if (vals == stack_vals)
                memcpy(nv, stack_vals, (size_t)lengthA * sizeof(JSValue));
            vals = nv;
            cap = new_cap;
        }
        vals[lengthA++] = seg;
        if (!hit)
            break;
        p = end + 1;
    }

    if (lengthA > 0) {
        if (vals != stack_vals) {
            ao->u.array.u.values = vals;
            ao->u.array.u1.size = cap;
            ao->u.array.count = lengthA;
            ao->prop[0].u.value = JS_NewUint32(ctx, lengthA);
            vals = stack_vals;
        } else {
            if (unlikely(expand_fast_array(ctx, ao, lengthA)))
                goto fail;
            memcpy(ao->u.array.u.values, stack_vals, (size_t)lengthA * sizeof(JSValue));
            ao->u.array.count = lengthA;
            ao->prop[0].u.value = js_int32((int32_t)lengthA);
        }
    }
    return 0;

fail:
    for (uint32_t i = 0; i < lengthA; i++)
        JS_FreeValue(ctx, vals[i]);
    if (vals != stack_vals)
        js_free(ctx, vals);
    return -1;
}

/* F4.2: Zero-intermediate-string stack-buffer concat for 8-bit string + int32 / int32 + string
 * (plus in-place slack append when LHS has refcount == 1). Consumes operands on hit/OOM;
 * returns JS_UNDEFINED without consuming operands to fall back to generic JS_ConcatString. */
static JSValue qjs_concat_string_int_fast(JSContext *ctx, JSValue op1, JSValue op2)
{
    uint32_t t1 = JS_VALUE_GET_TAG(op1);
    uint32_t t2 = JS_VALUE_GET_TAG(op2);
    if (t1 == JS_TAG_STRING && t2 == JS_TAG_INT) {
        JSString *p1 = JS_VALUE_GET_STRING(op1);
        if (likely(!p1->is_wide_char && p1->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            int32_t v = JS_VALUE_GET_INT(op2);
            if (p1->len == 0 && (uint32_t)v < 10u) {
                JS_FreeValue(ctx, op1);
                return js_new_string_char(ctx, '0' + v);
            }
            char buf[16];
            size_t ilen = i32toa(buf, v);
            size_t nlen = (size_t)p1->len + ilen;
            if (unlikely(nlen > JS_STRING_LEN_MAX))
                return JS_UNDEFINED;
            if (JS_REF_COUNT(p1) == 1 && !p1->atom_type && p1->kind == JS_STRING_KIND_NORMAL &&
                js_malloc_usable_size(ctx, p1) >= sizeof(JSString) + nlen + 1) {
                if (unlikely(p1->hash))
                    p1->hash = 0;
                memcpy(str8(p1) + p1->len, buf, ilen);
                p1->len = (uint32_t)nlen;
                str8(p1)[nlen] = '\0';
                return op1;
            }
            JSString *res = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!res)) {
                JS_FreeValue(ctx, op1);
                return JS_EXCEPTION;
            }
            uint8_t *dst = str8(res);
            if (p1->len > 0)
                memcpy(dst, str8(p1), p1->len);
            memcpy(dst + p1->len, buf, ilen);
            dst[nlen] = '\0';
            JS_FreeValue(ctx, op1);
            return JS_MKPTR(JS_TAG_STRING, res);
        }
    } else if (t1 == JS_TAG_INT && t2 == JS_TAG_STRING) {
        JSString *p2 = JS_VALUE_GET_STRING(op2);
        if (likely(!p2->is_wide_char && p2->len <= JS_STRING_ROPE_SHORT2_LEN)) {
            int32_t v = JS_VALUE_GET_INT(op1);
            if (p2->len == 0 && (uint32_t)v < 10u) {
                JS_FreeValue(ctx, op2);
                return js_new_string_char(ctx, '0' + v);
            }
            char buf[16];
            size_t ilen = i32toa(buf, v);
            size_t nlen = ilen + (size_t)p2->len;
            if (unlikely(nlen > JS_STRING_LEN_MAX))
                return JS_UNDEFINED;
            JSString *res = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!res)) {
                JS_FreeValue(ctx, op2);
                return JS_EXCEPTION;
            }
            uint8_t *dst = str8(res);
            memcpy(dst, buf, ilen);
            if (p2->len > 0)
                memcpy(dst + ilen, str8(p2), p2->len);
            dst[nlen] = '\0';
            JS_FreeValue(ctx, op2);
            return JS_MKPTR(JS_TAG_STRING, res);
        }
    }
    return JS_UNDEFINED;
}

/* F4.3: Direct JS_TAG_STRING + JS_TAG_INT fast paths for String.prototype.slice & substring. */
static JSValue qjs_string_slice_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING)) {
        JSValueConst a0 = argc > 0 ? argv[0] : JS_UNDEFINED;
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        uint32_t t0 = JS_VALUE_GET_TAG(a0);
        uint32_t t1 = JS_VALUE_GET_TAG(a1);
        if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                   (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
            JSString *p = JS_VALUE_GET_STRING(this_val);
            int len = p->len;
            int start = 0;
            if (t0 == JS_TAG_INT) {
                int64_t s64 = JS_VALUE_GET_INT(a0);
                start =
                    s64 < 0 ? (s64 + len > 0 ? (int)(s64 + len) : 0) : (s64 < len ? (int)s64 : len);
            }
            int end = len;
            if (t1 == JS_TAG_INT) {
                int64_t e64 = JS_VALUE_GET_INT(a1);
                end =
                    e64 < 0 ? (e64 + len > 0 ? (int)(e64 + len) : 0) : (e64 < len ? (int)e64 : len);
            }
            if (end <= start)
                return js_empty_string(ctx->rt);
            if (start == 0 && end == len)
                return js_dup(this_val);
            if (likely(!p->is_wide_char)) {
                int n = end - start;
                if (n == 1)
                    return js_new_string_char(ctx, str8(p)[start]);
                if (likely(n <= JS_STRING_SLICE_LEN_MAX))
                    return js_new_string8_len(ctx, (const char *)(str8(p) + start), n);
            }
            return js_sub_string(ctx, p, start, end);
        }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_string_substring_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                         JSValueConst *argv)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING)) {
        JSValueConst a0 = argc > 0 ? argv[0] : JS_UNDEFINED;
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        uint32_t t0 = JS_VALUE_GET_TAG(a0);
        uint32_t t1 = JS_VALUE_GET_TAG(a1);
        if (likely((t0 == JS_TAG_INT || t0 == JS_TAG_UNDEFINED) &&
                   (t1 == JS_TAG_INT || t1 == JS_TAG_UNDEFINED))) {
            JSString *p = JS_VALUE_GET_STRING(this_val);
            int len = p->len;
            int a = 0;
            if (t0 == JS_TAG_INT) {
                int v = JS_VALUE_GET_INT(a0);
                a = v < 0 ? 0 : (v > len ? len : v);
            }
            int b = len;
            if (t1 == JS_TAG_INT) {
                int v = JS_VALUE_GET_INT(a1);
                b = v < 0 ? 0 : (v > len ? len : v);
            }
            int start = a < b ? a : b;
            int end = a < b ? b : a;
            if (end <= start)
                return js_empty_string(ctx->rt);
            if (start == 0 && end == len)
                return js_dup(this_val);
            if (likely(!p->is_wide_char)) {
                int n = end - start;
                if (n == 1)
                    return js_new_string_char(ctx, str8(p)[start]);
                if (likely(n <= JS_STRING_SLICE_LEN_MAX))
                    return js_new_string8_len(ctx, (const char *)(str8(p) + start), n);
            }
            return js_sub_string(ctx, p, start, end);
        }
    }
    return JS_UNDEFINED;
}

/* F5.3: Hardware memchr/memcmp 8-bit fast paths for indexOf/lastIndexOf and
 * includes/startsWith/endsWith. Returns JS_UNDEFINED to fall back. */
static inline bool qjs_to_clamped_pos_fast(JSValueConst v, int len, int default_pos, int *out_pos,
                                           bool is_last_index_of, int max_pos)
{
    uint32_t t = JS_VALUE_GET_TAG(v);
    if (likely(t == JS_TAG_UNDEFINED)) {
        *out_pos = default_pos;
        return true;
    }
    if (likely(t == JS_TAG_INT)) {
        int n = JS_VALUE_GET_INT(v);
        int hi = is_last_index_of ? max_pos : len;
        *out_pos = n < 0 ? 0 : (n > hi ? hi : n);
        return true;
    }
    if (t == JS_TAG_FLOAT64) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (is_last_index_of) {
            if (isnan(d) || d >= (double)max_pos)
                *out_pos = max_pos;
            else if (d <= 0.0)
                *out_pos = 0;
            else
                *out_pos = (int)d;
            return true;
        }
        if (isnan(d) || d <= 0.0)
            *out_pos = 0;
        else if (d >= (double)len)
            *out_pos = len;
        else
            *out_pos = (int)d;
        return true;
    }
    return false;
}

static inline int qjs_str_find_16_8(const uint16_t *s, int len, const uint8_t *s1, int v_len,
                                    int pos)
{
    uint16_t c0 = s1[0];
    int stop = len - v_len;
    if (v_len == 1) {
        for (int i = pos; i <= stop; i++) {
            if (s[i] == c0)
                return i;
        }
        return -1;
    }
    for (int i = pos; i <= stop; i++) {
        if (s[i] == c0) {
            int j = 1;
            while (j < v_len && s[i + j] == s1[j])
                j++;
            if (j == v_len)
                return i;
        }
    }
    return -1;
}

static inline int qjs_str_find_16_16(const uint16_t *s, int len, const uint16_t *s1, int v_len,
                                     int pos)
{
    uint16_t c0 = s1[0];
    int stop = len - v_len;
    if (v_len == 1) {
        for (int i = pos; i <= stop; i++) {
            if (s[i] == c0)
                return i;
        }
        return -1;
    }
    size_t tail_bytes = (size_t)(v_len - 1) * sizeof(uint16_t);
    for (int i = pos; i <= stop; i++) {
        if (s[i] == c0 && memcmp(s + i + 1, s1 + 1, tail_bytes) == 0)
            return i;
    }
    return -1;
}

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define QJS_SWAR_ZERO_HI_MASK(x)                                                                   \
    (~((((x) & UINT64_C(0x7F7F7F7F7F7F7F7F)) + UINT64_C(0x7F7F7F7F7F7F7F7F)) | (x) |               \
       UINT64_C(0x7F7F7F7F7F7F7F7F)))
#endif

static JSValue qjs_string_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv, int lastIndexOf)
{
    (void)ctx;
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) {
        JSString *p = JS_VALUE_GET_STRING(this_val);
        JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
        int len = (int)p->len;
        int v_len = (int)p1->len;
        int max_pos = len - v_len;
        int pos = lastIndexOf ? max_pos : 0;
        if (likely(argc == 1 || JS_VALUE_GET_TAG(argv[1]) == JS_TAG_UNDEFINED ||
                   qjs_to_clamped_pos_fast(argv[1], len, pos, &pos, lastIndexOf != 0, max_pos))) {
            if (!lastIndexOf) {
                if (v_len == 0)
                    return js_int32(pos);
                if (pos > max_pos)
                    return js_int32(-1);
                if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                    const uint8_t *s = str8(p);
                    const uint8_t *s1 = str8(p1);
                    uint8_t c0 = s1[0];
                    const uint8_t *cur = s + pos;
                    const uint8_t *end = s + max_pos + 1;
                    while (cur < end) {
                        const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                        if (!hit)
                            return js_int32(-1);
                        if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0)
                            return js_int32((int)(hit - s));
                        cur = hit + 1;
                    }
                    return js_int32(-1);
                }
                if (p->is_wide_char) {
                    if (!p1->is_wide_char)
                        return js_int32(qjs_str_find_16_8(str16(p), len, str8(p1), v_len, pos));
                    return js_int32(qjs_str_find_16_16(str16(p), len, str16(p1), v_len, pos));
                }
                /* 8-bit haystack, 16-bit needle */
                const uint16_t *s1 = str16(p1);
                for (int j = 0; j < v_len; j++) {
                    if (s1[j] > 0xff)
                        return js_int32(-1);
                }
                const uint8_t *s = str8(p);
                uint8_t c0 = (uint8_t)s1[0];
                const uint8_t *cur = s + pos;
                const uint8_t *end = s + max_pos + 1;
                while (cur < end) {
                    const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                    if (!hit)
                        return js_int32(-1);
                    int j = 1;
                    while (j < v_len && hit[j] == (uint8_t)s1[j])
                        j++;
                    if (j == v_len)
                        return js_int32((int)(hit - s));
                    cur = hit + 1;
                }
                return js_int32(-1);
            } else {
                if (v_len > len)
                    return js_int32(-1);
                if (v_len == 0)
                    return js_int32(pos);
                if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                    const uint8_t *s = str8(p);
                    const uint8_t *s1 = str8(p1);
                    uint8_t c0 = s1[0];
                    int i = pos;
                    if (v_len == 1) {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
                        uint64_t bc0 = UINT64_C(0x0101010101010101) * c0;
                        while (i >= 7) {
                            int base = i - 7;
                            uint64_t w0;
                            memcpy(&w0, s + base, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK(w0 ^ bc0);
                            if (m)
                                return js_int32(base + ((63 - __builtin_clzll(m)) >> 3));
                            i -= 8;
                        }
                        if (i >= 0 && len >= 8) {
                            uint64_t w0;
                            memcpy(&w0, s, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK(w0 ^ bc0) &
                                         ((UINT64_C(1) << ((i + 1) << 3)) - 1u);
                            return m ? js_int32((63 - __builtin_clzll(m)) >> 3) : js_int32(-1);
                        }
#endif
                        for (; i >= 0; i--) {
                            if (s[i] == c0)
                                return js_int32(i);
                        }
                        return js_int32(-1);
                    }
                    uint8_t clast = s1[v_len - 1];
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
                    if (i >= 7) {
                        uint64_t bc0 = UINT64_C(0x0101010101010101) * c0;
                        uint64_t bcl = UINT64_C(0x0101010101010101) * clast;
                        while (i >= 7) {
                            int base = i - 7;
                            uint64_t w0, wl;
                            memcpy(&w0, s + base, 8);
                            memcpy(&wl, s + base + v_len - 1, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK((w0 ^ bc0) | (wl ^ bcl));
                            while (m) {
                                int k = (63 - __builtin_clzll(m)) >> 3;
                                if (v_len <= 2 ||
                                    memcmp(s + base + k + 1, s1 + 1, (size_t)(v_len - 2)) == 0)
                                    return js_int32(base + k);
                                m ^= (UINT64_C(0x80) << (k << 3));
                            }
                            i -= 8;
                        }
                        if (i >= 0) {
                            uint64_t w0, wl;
                            memcpy(&w0, s, 8);
                            memcpy(&wl, s + v_len - 1, 8);
                            uint64_t m = QJS_SWAR_ZERO_HI_MASK((w0 ^ bc0) | (wl ^ bcl)) &
                                         ((UINT64_C(1) << ((i + 1) << 3)) - 1u);
                            while (m) {
                                int k = (63 - __builtin_clzll(m)) >> 3;
                                if (v_len <= 2 ||
                                    memcmp(s + k + 1, s1 + 1, (size_t)(v_len - 2)) == 0)
                                    return js_int32(k);
                                m ^= (UINT64_C(0x80) << (k << 3));
                            }
                            return js_int32(-1);
                        }
                        return js_int32(-1);
                    }
#endif
                    for (; i >= 0; i--) {
                        if (s[i + v_len - 1] == clast && s[i] == c0 &&
                            (v_len <= 2 || memcmp(s + i + 1, s1 + 1, (size_t)(v_len - 2)) == 0))
                            return js_int32(i);
                    }
                    return js_int32(-1);
                }
                if (p->is_wide_char) {
                    const uint16_t *s = str16(p);
                    if (!p1->is_wide_char) {
                        const uint8_t *s1 = str8(p1);
                        uint16_t c0 = s1[0];
                        for (int i = pos; i >= 0; i--) {
                            if (s[i] == c0) {
                                int j = 1;
                                while (j < v_len && s[i + j] == s1[j])
                                    j++;
                                if (j == v_len)
                                    return js_int32(i);
                            }
                        }
                        return js_int32(-1);
                    } else {
                        const uint16_t *s1 = str16(p1);
                        uint16_t c0 = s1[0];
                        size_t tail_bytes = (size_t)(v_len - 1) * sizeof(uint16_t);
                        for (int i = pos; i >= 0; i--) {
                            if (s[i] == c0 &&
                                (v_len == 1 || memcmp(s + i + 1, s1 + 1, tail_bytes) == 0))
                                return js_int32(i);
                        }
                        return js_int32(-1);
                    }
                }
            }
        }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_string_includes_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                        JSValueConst *argv, int magic)
{
    (void)ctx;
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) {
        JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
        JSString *p = JS_VALUE_GET_STRING(this_val);
        JSString *p1 = JS_VALUE_GET_STRING(argv[0]);
        int len = (int)p->len;
        int v_len = (int)p1->len;
        int pos = 0;
        if (likely(qjs_to_clamped_pos_fast(a1, len, (magic == 2) ? len : 0, &pos, false, len))) {
            if (v_len == 0)
                return JS_TRUE;
            if (likely(!p->is_wide_char && !p1->is_wide_char)) {
                const uint8_t *s = str8(p);
                const uint8_t *s1 = str8(p1);
                if (magic == 1) {
                    if (pos > len - v_len)
                        return JS_FALSE;
                    return js_bool(memcmp(s + pos, s1, (size_t)v_len) == 0);
                }
                if (magic == 2) {
                    if (pos < v_len)
                        return JS_FALSE;
                    return js_bool(memcmp(s + (pos - v_len), s1, (size_t)v_len) == 0);
                }
                if (pos > len - v_len)
                    return JS_FALSE;
                uint8_t c0 = s1[0];
                const uint8_t *cur = s + pos;
                const uint8_t *end = s + (len - v_len) + 1;
                while (cur < end) {
                    const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                    if (!hit)
                        return JS_FALSE;
                    if (v_len == 1 || memcmp(hit + 1, s1 + 1, (size_t)(v_len - 1)) == 0)
                        return JS_TRUE;
                    cur = hit + 1;
                }
                return JS_FALSE;
            }
            if (p->is_wide_char) {
                const uint16_t *s = str16(p);
                if (magic == 0) {
                    if (pos > len - v_len)
                        return JS_FALSE;
                    int r = !p1->is_wide_char ? qjs_str_find_16_8(s, len, str8(p1), v_len, pos)
                                              : qjs_str_find_16_16(s, len, str16(p1), v_len, pos);
                    return js_bool(r >= 0);
                }
                int start = (magic == 1) ? pos : (pos - v_len);
                if (start < 0 || start > len - v_len)
                    return JS_FALSE;
                if (!p1->is_wide_char) {
                    const uint8_t *s1 = str8(p1);
                    for (int j = 0; j < v_len; j++) {
                        if (s[start + j] != s1[j])
                            return JS_FALSE;
                    }
                    return JS_TRUE;
                }
                return js_bool(memcmp(s + start, str16(p1), (size_t)v_len * sizeof(uint16_t)) == 0);
            }
        }
    }
    return JS_UNDEFINED;
}

/* F5.4: Fast path for String.prototype.padStart / padEnd (zero-alloc when len >= n or
 * fill is empty; single-alloc memset+memcpy for short 8-bit 1-byte fills). */
static JSValue qjs_string_pad_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv, int padEnd)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING && argc >= 1 &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT)) {
        JSString *p = JS_VALUE_GET_STRING(this_val);
        int len = (int)p->len;
        int n = JS_VALUE_GET_INT(argv[0]);
        if (len >= n)
            return js_dup(this_val);
        if (likely(!p->is_wide_char && n <= 128)) {
            uint8_t fill_ch = ' ';
            if (argc >= 2 && !JS_IsUndefined(argv[1])) {
                if (unlikely(JS_VALUE_GET_TAG(argv[1]) != JS_TAG_STRING))
                    return JS_UNDEFINED;
                JSString *p1 = JS_VALUE_GET_STRING(argv[1]);
                if (p1->len == 0)
                    return js_dup(this_val);
                if (p1->len != 1 || p1->is_wide_char)
                    return JS_UNDEFINED;
                fill_ch = str8(p1)[0];
            }
            JSString *res = js_alloc_string(ctx, n, 0);
            if (unlikely(!res))
                return JS_EXCEPTION;
            uint8_t *dst = str8(res);
            int pad = n - len;
            if (padEnd) {
                if (len > 0)
                    memcpy(dst, str8(p), (size_t)len);
                memset(dst + len, fill_ch, (size_t)pad);
            } else {
                memset(dst, fill_ch, (size_t)pad);
                if (len > 0)
                    memcpy(dst + pad, str8(p), (size_t)len);
            }
            dst[n] = '\0';
            return JS_MKPTR(JS_TAG_STRING, res);
        }
    }
    return JS_UNDEFINED;
}

/* ============================================================================
 * Wave F8: Hot String/Array/Object builtin fast paths
 *   - F8.2: String.prototype.trim/trimStart/trimEnd & String.prototype.replace(str, str)
 *   - F8.3: Array.prototype.join, indexOf/includes, slice
 *   - F8.4: Object.fromEntries(entries)
 * ============================================================================ */

static inline bool qjs_is_ascii_space(uint8_t c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

/* F8.2a: Zero-alloc 8-bit ASCII fast path for String.prototype.trim/trimStart/trimEnd.
 * Declines with JS_UNDEFINED if any boundary byte is >= 0x80 (e.g. U+00A0 NBSP). */
static JSValue qjs_string_trim_fast(JSContext *ctx, JSValueConst this_val, int magic)
{
    if (likely(JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING)) {
        JSString *p = JS_VALUE_GET_STRING(this_val);
        if (likely(!p->is_wide_char)) {
            const uint8_t *s = str8(p);
            int len = (int)p->len;
            int a = 0;
            int b = len;
            if (magic & 1) {
                while (a < len && qjs_is_ascii_space(s[a]))
                    a++;
                if (unlikely(a < len && s[a] >= 0x80))
                    return JS_UNDEFINED;
            }
            if (magic & 2) {
                while (b > a && qjs_is_ascii_space(s[b - 1]))
                    b--;
                if (unlikely(b > a && s[b - 1] >= 0x80))
                    return JS_UNDEFINED;
            }
            if (a == 0 && b == len)
                return js_dup(this_val);
            if (a == b)
                return js_empty_string(ctx->rt);
            int n = b - a;
            if (n == 1)
                return js_new_string_char(ctx, s[a]);
            if (likely(n <= JS_STRING_SLICE_LEN_MAX))
                return js_new_string8_len(ctx, (const char *)(s + a), n);
            return js_sub_string(ctx, p, a, b);
        }
    }
    return JS_UNDEFINED;
}

/* F8.2b: Direct 8-bit literal fast path for String.prototype.replace(str, str)
 * when replaceStr contains no '$' substitution marker. Returns JS_UNDEFINED on decline. */
static no_inline JSValue qjs_string_replace_str_fast(JSContext *ctx, JSValueConst this_val,
                                                     int argc, JSValueConst *argv,
                                                     int is_replaceAll)
{
    if (likely(!is_replaceAll && argc >= 2 && JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING &&
               JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING &&
               JS_VALUE_GET_TAG(argv[1]) == JS_TAG_STRING)) {
        JSString *sp = JS_VALUE_GET_STRING(this_val);
        JSString *searchp = JS_VALUE_GET_STRING(argv[0]);
        JSString *repp = JS_VALUE_GET_STRING(argv[1]);
        if (likely(!sp->is_wide_char && !searchp->is_wide_char && !repp->is_wide_char)) {
            const uint8_t *rs = str8(repp);
            uint32_t rlen = repp->len;
            if (rlen > 0 && unlikely(memchr(rs, '$', rlen) != NULL))
                return JS_UNDEFINED;
            const uint8_t *s = str8(sp);
            uint32_t len = sp->len;
            const uint8_t *ss = str8(searchp);
            uint32_t slen = searchp->len;
            int64_t pos = -1;
            if (slen == 0) {
                pos = 0;
            } else if (slen <= len) {
                uint8_t c0 = ss[0];
                const uint8_t *cur = s;
                const uint8_t *end = s + (len - slen) + 1;
                while (cur < end) {
                    const uint8_t *hit = (const uint8_t *)memchr(cur, c0, (size_t)(end - cur));
                    if (!hit)
                        break;
                    if (slen == 1 || memcmp(hit + 1, ss + 1, (size_t)(slen - 1)) == 0) {
                        pos = (int64_t)(hit - s);
                        break;
                    }
                    cur = hit + 1;
                }
            }
            if (pos < 0)
                return js_dup(this_val);
            uint64_t nlen = (uint64_t)len - (uint64_t)slen + (uint64_t)rlen;
            if (unlikely(nlen > (uint64_t)JS_STRING_LEN_MAX))
                return JS_UNDEFINED;
            if (nlen == 0)
                return js_empty_string(ctx->rt);
            JSString *out = js_alloc_string(ctx, (int)nlen, 0);
            if (unlikely(!out))
                return JS_EXCEPTION;
            uint8_t *dst = str8(out);
            uint32_t p32 = (uint32_t)pos;
            uint32_t tail = len - p32 - slen;
            if (p32 > 0)
                memcpy(dst, s, p32);
            if (rlen > 0)
                memcpy(dst + p32, rs, rlen);
            if (tail > 0)
                memcpy(dst + p32 + rlen, s + p32 + slen, tail);
            dst[nlen] = '\0';
            return JS_MKPTR(JS_TAG_STRING, out);
        }
    }
#ifdef QJS_PROPERTY_IC
    else if (!is_replaceAll && argc >= 2 && JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING &&
             JS_VALUE_GET_TAG(argv[0]) == JS_TAG_OBJECT &&
             (JS_VALUE_GET_TAG(argv[1]) == JS_TAG_STRING || JS_IsFunction(ctx, argv[1])) &&
             !ctx->rt->interrupt_handler && !ctx->rt->dump_flags && ctx->interrupt_counter > 1 &&
             !js_check_stack_overflow(ctx->rt, 4096) &&
             JS_IsObject(ctx->class_proto[JS_CLASS_REGEXP])) {
        JSObject *ro = JS_VALUE_GET_OBJ(argv[0]);
        JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
        if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic && ro->shape->proto == proto &&
                   ro->shape->prop_count == 1 && !ro->shape->deleted_prop_count &&
                   get_shape_prop(ro->shape)[0].atom == JS_ATOM_lastIndex && !proto->is_exotic &&
                   !proto->shape->deleted_prop_count)) {
            uint64_t epoch = ctx->rt->property_ic_epoch;
            uint64_t mega_epoch = ctx->rt->property_ic_mega_epoch;
            JSShape *psh = proto->shape;
            QjsRegExpSymReplaceCache *c = qjs_regexp_sym_replace_cache_tls_ptr();
            JSCFunction *fn = NULL;
            if (likely(epoch && mega_epoch && proto->is_prototype && c->ctx == ctx &&
                       c->epoch == epoch && c->mega_epoch == mega_epoch && c->proto == proto &&
                       c->proto_shape == psh && c->proto_prop_count == (uint32_t)psh->prop_count)) {
                JSValue fv = proto->prop[c->slot].u.value;
                if (likely(JS_VALUE_GET_TAG(fv) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(fv) == c->fn_obj)) {
                    fn = c->fn;
                }
            }
            if (unlikely(!fn)) {
                JSProperty *pr;
                JSShapeProperty *prs = find_own_property(&pr, proto, JS_ATOM_Symbol_replace);
                if (prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                    JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT) {
                    JSObject *fobj = JS_VALUE_GET_OBJ(pr->u.value);
                    if (fobj->class_id == JS_CLASS_C_FUNCTION &&
                        fobj->u.cfunc.cproto == JS_CFUNC_generic && fobj->u.cfunc.realm == ctx &&
                        fobj->u.cfunc.length == 2) {
                        JSCFunction *cand = fobj->u.cfunc.c_function.generic;
                        JSCFunction *intr = js_regexp_Symbol_replace;
                        for (size_t fi = 0; fi < countof(js_regexp_proto_funcs); fi++) {
                            if (js_regexp_proto_funcs[fi].def_type == JS_DEF_CFUNC &&
                                strcmp(js_regexp_proto_funcs[fi].name, "[Symbol.replace]") == 0) {
                                intr = js_regexp_proto_funcs[fi].u.func.cfunc.generic;
                                break;
                            }
                        }
                        if (cand == js_regexp_Symbol_replace || cand == intr) {
                            fn = cand;
                            if (epoch && mega_epoch) {
                                proto->is_prototype = true;
                                c->ctx = ctx;
                                c->epoch = epoch;
                                c->mega_epoch = mega_epoch;
                                c->proto = proto;
                                c->proto_shape = psh;
                                c->fn_obj = fobj;
                                c->fn = fn;
                                c->proto_prop_count = (uint32_t)psh->prop_count;
                                c->slot = (uint32_t)(pr - proto->prop);
                            }
                        }
                    }
                }
            }
            if (likely(fn != NULL)) {
                JSValueConst rep_args[2];
                rep_args[0] = this_val;
                rep_args[1] = argv[1];
                --ctx->interrupt_counter;
                return fn(ctx, argv[0], 2, rep_args);
            }
        }
    }
#endif
    return JS_UNDEFINED;
}

static JSValue qjs_string_from_char_code_fast(JSContext *ctx, int argc, JSValueConst *argv)
{
    if (argc == 1 && likely(JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT)) {
        uint16_t c16 = (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[0]);
        if (likely(c16 < 128u))
            return js_new_string_char(ctx, c16);
    }
    if (likely(argc >= 2 && argc <= 64)) {
        uint8_t tmp[64];
        for (int i = 0; i < argc; i++) {
            if (unlikely(JS_VALUE_GET_TAG(argv[i]) != JS_TAG_INT))
                return JS_UNINITIALIZED;
            uint16_t c16 = (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[i]);
            if (unlikely(c16 > 0xff))
                return JS_UNINITIALIZED;
            tmp[i] = (uint8_t)c16;
        }
        JSString *p = js_alloc_string(ctx, argc, 0);
        if (unlikely(!p))
            return JS_EXCEPTION;
        memcpy(str8(p), tmp, (size_t)argc);
        str8(p)[argc] = '\0';
        return JS_MKPTR(JS_TAG_STRING, p);
    }
    if (argc > 64 && argc <= 8192) {
        for (int i = 0; i < argc; i++) {
            if (unlikely(JS_VALUE_GET_TAG(argv[i]) != JS_TAG_INT))
                return JS_UNINITIALIZED;
            uint16_t c16 = (uint16_t)(uint32_t)JS_VALUE_GET_INT(argv[i]);
            if (unlikely(c16 > 0xff))
                return JS_UNINITIALIZED;
        }
        JSString *p = js_alloc_string(ctx, argc, 0);
        if (unlikely(!p))
            return JS_EXCEPTION;
        uint8_t *dst = str8(p);
        for (int i = 0; i < argc; i++)
            dst[i] = (uint8_t)(uint32_t)JS_VALUE_GET_INT(argv[i]);
        dst[argc] = '\0';
        return JS_MKPTR(JS_TAG_STRING, p);
    }
    return JS_UNINITIALIZED;
}

/* W4B: Process-shared .bss cache for lre_compile() bytecode keyed by (pattern, flags).
 * Uses 0 bytes of per-thread static TLS and a non-blocking per-slot atomic try-lock
 * so concurrent threads never spin, never leak, and stay TSan acquire/release clean. */
static uint8_t *qjs_lre_compile_cached(int *plen, char *error_msg, int error_msg_size,
                                       const char *buf, size_t buf_len, int re_flags,
                                       JSContext *ctx)
{
#if defined(__wasi__) && !defined(_REENTRANT) && !defined(__wasm_atomics__)
    if (likely(buf_len <= 512 && ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit)) {
        typedef struct {
            uint64_t hash;
            int re_flags;
            uint16_t pat_len;
            uint16_t bc_len;
            uint8_t valid;
            char pat[512];
            uint8_t bc[1024];
        } QjsReCompileSlot;
        static QjsReCompileSlot cache[16];
        uint64_t h = 14695981039346656037ULL ^ (uint64_t)(uint32_t)re_flags;
        for (size_t i = 0; i < buf_len; i++) {
            h ^= (uint8_t)buf[i];
            h *= 1099511628211ULL;
        }
        QjsReCompileSlot *slot = &cache[h & 15u];
        if (likely(slot->valid && slot->hash == h && slot->re_flags == re_flags &&
                   slot->pat_len == (uint16_t)buf_len &&
                   (buf_len == 0 || memcmp(slot->pat, buf, buf_len) == 0))) {
            uint16_t copy_len = slot->bc_len;
            uint8_t *copy = (uint8_t *)js_malloc(ctx, copy_len);
            if (unlikely(!copy)) {
                if (error_msg_size > 0) {
                    snprintf(error_msg, (size_t)error_msg_size, "out of memory");
                }
                return NULL;
            }
            memcpy(copy, slot->bc, copy_len);
            *plen = (int)copy_len;
            return copy;
        }
        uint8_t *bc = lre_compile(plen, error_msg, error_msg_size, buf, buf_len, re_flags, ctx);
        if (likely(bc != NULL && *plen > 0 && *plen <= 1024)) {
            slot->hash = h;
            slot->re_flags = re_flags;
            slot->pat_len = (uint16_t)buf_len;
            slot->bc_len = (uint16_t)*plen;
            if (buf_len > 0)
                memcpy(slot->pat, buf, buf_len);
            memcpy(slot->bc, bc, (size_t)*plen);
            slot->valid = 1;
        }
        return bc;
    }
#elif defined(CONFIG_ATOMICS) &&                                                                   \
    (!defined(__wasi__) || defined(_REENTRANT) || defined(__wasm_atomics__))
    if (likely(buf_len <= 512 && ctx->rt->fast_pool_ok && !ctx->rt->malloc_state.malloc_limit)) {
        typedef struct {
            _Atomic uint32_t lock;
            uint64_t hash;
            int re_flags;
            uint16_t pat_len;
            uint16_t bc_len;
            uint8_t valid;
            char pat[512];
            uint8_t bc[1024];
        } QjsReCompileSlot;
        static QjsReCompileSlot cache[16];
        uint64_t h = 14695981039346656037ULL ^ (uint64_t)(uint32_t)re_flags;
        for (size_t i = 0; i < buf_len; i++) {
            h ^= (uint8_t)buf[i];
            h *= 1099511628211ULL;
        }
        QjsReCompileSlot *slot = &cache[h & 15u];
        if (likely(atomic_exchange_explicit(&slot->lock, 1u, memory_order_acquire) == 0u)) {
            if (likely(slot->valid && slot->hash == h && slot->re_flags == re_flags &&
                       slot->pat_len == (uint16_t)buf_len &&
                       (buf_len == 0 || memcmp(slot->pat, buf, buf_len) == 0))) {
                uint16_t copy_len = slot->bc_len;
                uint8_t tmp_bc[1024];
                memcpy(tmp_bc, slot->bc, copy_len);
                atomic_store_explicit(&slot->lock, 0u, memory_order_release);
                uint8_t *copy = (uint8_t *)js_malloc(ctx, copy_len);
                if (unlikely(!copy)) {
                    if (error_msg_size > 0) {
                        snprintf(error_msg, (size_t)error_msg_size, "out of memory");
                    }
                    return NULL;
                }
                memcpy(copy, tmp_bc, copy_len);
                *plen = (int)copy_len;
                return copy;
            }
            atomic_store_explicit(&slot->lock, 0u, memory_order_release);
        }
        uint8_t *bc = lre_compile(plen, error_msg, error_msg_size, buf, buf_len, re_flags, ctx);
        if (likely(bc != NULL && *plen > 0 && *plen <= 1024)) {
            if (likely(atomic_exchange_explicit(&slot->lock, 1u, memory_order_acquire) == 0u)) {
                slot->hash = h;
                slot->re_flags = re_flags;
                slot->pat_len = (uint16_t)buf_len;
                slot->bc_len = (uint16_t)*plen;
                if (buf_len > 0)
                    memcpy(slot->pat, buf, buf_len);
                memcpy(slot->bc, bc, (size_t)*plen);
                slot->valid = 1;
                atomic_store_explicit(&slot->lock, 0u, memory_order_release);
            }
        }
        return bc;
    }
#endif
    return lre_compile(plen, error_msg, error_msg_size, buf, buf_len, re_flags, ctx);
}

/* Verify unmodified Array.prototype[Symbol.iterator] and ArrayIterator.prototype.next
 * with O(1) prototype-epoch caching. */

/* ============================================================================
 * Tier 1 (Cuts E, F, G): split(""), normalize() ASCII fastpath, direct C
 * RegExp test/replace/match/split without intermediate match JSArrays or
 * 8-getter flags strings, and dense fast-array Array.prototype.reduce.
 * ============================================================================ */

static no_inline int qjs_string_split_empty_fast(JSContext *ctx, JSString *sp, uint32_t lim,
                                                 JSValue A)
{
    uint32_t count = sp->len < lim ? sp->len : lim;
    JSObject *ao = JS_VALUE_GET_OBJ(A);
    const uint8_t *buf = str8(sp);
    if (unlikely(expand_fast_array(ctx, ao, count) < 0))
        return -1;
    ao->u.array.count = 0;
    for (uint32_t i = 0; i < count; i++) {
        JSValue ch = js_new_string_char(ctx, buf[i]);
        if (unlikely(JS_IsException(ch)))
            return -1;
        ao->u.array.u.values[i] = ch;
        ao->u.array.count = i + 1;
    }
    ao->prop[0].u.value = js_int32((int32_t)count);
    return 0;
}

static no_inline JSValue qjs_string_normalize_ascii_fast(JSContext *ctx, JSValueConst val, int argc,
                                                         JSValueConst *argv)
{
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (unlikely(JS_VALUE_GET_TAG(argv[0]) != JS_TAG_STRING))
            return JS_UNINITIALIZED;
        JSString *fp = JS_VALUE_GET_STRING(argv[0]);
        if (unlikely(fp->is_wide_char || (fp->len != 3 && fp->len != 4)))
            return JS_UNINITIALIZED;
        const uint8_t *fs = str8(fp);
        if (unlikely(fs[0] != 'N' || fs[1] != 'F'))
            return JS_UNINITIALIZED;
        if (fp->len == 3) {
            if (unlikely(fs[2] != 'C' && fs[2] != 'D'))
                return JS_UNINITIALIZED;
        } else {
            if (unlikely(fs[2] != 'K' || (fs[3] != 'C' && fs[3] != 'D')))
                return JS_UNINITIALIZED;
        }
    }
    JSString *p = JS_VALUE_GET_STRING(val);
    if (unlikely(p->is_wide_char))
        return JS_UNINITIALIZED;
    const uint8_t *src = str8(p);
    uint32_t len = p->len, i = 0;
    while (i + 8u <= len) {
        uint64_t w;
        memcpy(&w, src + i, 8);
        if (unlikely(w & UINT64_C(0x8080808080808080)))
            return JS_UNINITIALIZED;
        i += 8u;
    }
    for (; i < len; i++) {
        if (unlikely(src[i] & 0x80u))
            return JS_UNINITIALIZED;
    }
    return unsafe_unconst(val);
}
