/* Common-C URI codec, parseInt, and Number.prototype.toString fast paths
 * (included via framework-fastpaths.inc). */

/* F5.1: Single-pass memchr/table fast paths for decodeURI/decodeURIComponent and
 * encodeURI/encodeURIComponent.
 * - Normal clean strings return js_dup without allocation.
 * - Clean JS_STRING_KIND_SLICE inputs copy compactly so a short URI return value never
 *   retains a multi-megabyte parent string (P1-01).
 * - Escaped 8-bit inputs batch-copy clean runs via string_buffer_write8 (P2-01). */
static const uint8_t qjs_uri_tbl[128] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x00..0x0f */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x10..0x1f */
    0, 1, 0, 2, 2, 0, 2, 1, 1, 1, 1, 2, 2, 1, 1, 2, /* 0x20..0x2f */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 0, 2, 0, 2, /* 0x30..0x3f */
    2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x40..0x4f */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, /* 0x50..0x5f */
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x60..0x6f */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, /* 0x70..0x7f */
};

/* Consumes owned 8-bit JS_TAG_STRING `str`. `first_pct` is the exact offset of the first '%'. */
static JSValue qjs_decode_uri_8bit_escaped(JSContext *ctx, JSValue str, int isComponent,
                                           uint32_t first_pct)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    const uint8_t *s = str8(p);
    uint32_t len = p->len;
    StringBuffer b_s, *b = &b_s;

    if (unlikely(string_buffer_init(ctx, b, 0))) {
        JS_FreeValue(ctx, str);
        return JS_EXCEPTION;
    }
    uint32_t k = first_pct;
    if (first_pct > 0 && unlikely(string_buffer_write8(b, s, (int)first_pct)))
        goto fail;
    while (k < len) {
        if (s[k] != '%') {
            const uint8_t *hit = (const uint8_t *)memchr(s + k, '%', (size_t)(len - k));
            uint32_t end = hit ? (uint32_t)(hit - s) : len;
            if (unlikely(string_buffer_write8(b, s + k, (int)(end - k))))
                goto fail;
            k = end;
            if (k >= len)
                break;
        }
        int c = hex_decode(ctx, p, (int)k);
        if (unlikely(c < 0))
            goto fail;
        k += 3;
        if (c < 0x80) {
            if (!isComponent && isURIReserved(c)) {
                c = '%';
                k -= 2;
            }
        } else {
            int n, c_min, c1;
            if (c >= 0xc0 && c <= 0xdf) {
                n = 1;
                c_min = 0x80;
                c &= 0x1f;
            } else if (c >= 0xe0 && c <= 0xef) {
                n = 2;
                c_min = 0x800;
                c &= 0xf;
            } else if (c >= 0xf0 && c <= 0xf7) {
                n = 3;
                c_min = 0x10000;
                c &= 0x7;
            } else {
                n = 0;
                c_min = 1;
                c = 0;
            }
            while (n-- > 0) {
                c1 = hex_decode(ctx, p, (int)k);
                if (unlikely(c1 < 0))
                    goto fail;
                k += 3;
                if ((c1 & 0xc0) != 0x80) {
                    c = 0;
                    break;
                }
                c = (c << 6) | (c1 & 0x3f);
            }
            if (c < c_min || c > 0x10FFFF || is_surrogate(c)) {
                js_throw_URIError(ctx, "malformed UTF-8");
                goto fail;
            }
        }
        if (unlikely(string_buffer_putc(b, (uint32_t)c)))
            goto fail;
    }
    JS_FreeValue(ctx, str);
    return string_buffer_end(b);
fail:
    JS_FreeValue(ctx, str);
    string_buffer_free(b);
    return JS_EXCEPTION;
}

/* Consumes owned JS_TAG_STRING `str` on hit/OOM; returns JS_UNDEFINED without consuming `str`
 * only for wide strings that contain '%' (handled by the original loop). */
static JSValue qjs_decode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    if (likely(!p->is_wide_char)) {
        const uint8_t *s = str8(p);
        uint32_t len = p->len;
        const uint8_t *hit = len ? (const uint8_t *)memchr(s, '%', len) : NULL;
        if (!hit) {
            if (likely(p->kind != JS_STRING_KIND_SLICE))
                return str;
            JSValue copy = js_new_string8_len(ctx, (const char *)s, (int)len);
            JS_FreeValue(ctx, str);
            return copy;
        }
        return qjs_decode_uri_8bit_escaped(ctx, str, isComponent, (uint32_t)(hit - s));
    }
    const uint16_t *s16 = str16(p);
    uint32_t len = p->len;
    for (uint32_t i = 0; i < len; i++) {
        if (s16[i] == '%')
            return JS_UNDEFINED;
    }
    if (likely(p->kind != JS_STRING_KIND_SLICE))
        return str;
    JSValue copy = js_new_string16_len(ctx, s16, (int)len);
    JS_FreeValue(ctx, str);
    return copy;
}

/* Consumes owned 8-bit JS_TAG_STRING `str`. `first_bad` is the index of the first byte
 * requiring percent-encoding (or p->len if none). */
static JSValue qjs_encode_uri_8bit_from(JSContext *ctx, JSValue str, int isComponent,
                                        uint32_t first_bad)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    const uint8_t *s = str8(p);
    uint32_t len = p->len;
    if (first_bad == len) {
        if (likely(p->kind != JS_STRING_KIND_SLICE))
            return str;
        JSValue copy = js_new_string8_len(ctx, (const char *)s, (int)len);
        JS_FreeValue(ctx, str);
        return copy;
    }
    StringBuffer b_s, *b = &b_s;
    if (unlikely(string_buffer_init(ctx, b, (int)len))) {
        JS_FreeValue(ctx, str);
        return JS_EXCEPTION;
    }
    uint8_t mask = isComponent ? 1u : 3u;
    uint32_t run = 0;
    uint32_t k = first_bad;
    for (;;) {
        if (k > run && unlikely(string_buffer_write8(b, s + run, (int)(k - run))))
            goto fail;
        if (k >= len)
            break;
        uint8_t c = s[k++];
        if (c < 0x80) {
            if (unlikely(encodeURI_hex(b, c)))
                goto fail;
        } else {
            if (unlikely(encodeURI_hex(b, (c >> 6) | 0xc0) || encodeURI_hex(b, (c & 0x3f) | 0x80)))
                goto fail;
        }
        run = k;
        while (k < len && s[k] < 128u && (qjs_uri_tbl[s[k]] & mask))
            k++;
    }
    JS_FreeValue(ctx, str);
    return string_buffer_end(b);
fail:
    JS_FreeValue(ctx, str);
    string_buffer_free(b);
    return JS_EXCEPTION;
}

static inline uint32_t qjs_encode_uri_scan8(const uint8_t *s, uint32_t len, int isComponent)
{
    uint8_t mask = isComponent ? 1u : 3u;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (unlikely(c >= 128u || !(qjs_uri_tbl[c] & mask)))
            return i;
    }
    return len;
}

static JSValue qjs_encode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent)
{
    JSString *p = JS_VALUE_GET_STRING(str);
    if (likely(!p->is_wide_char)) {
        uint32_t first_bad = qjs_encode_uri_scan8(str8(p), p->len, isComponent);
        return qjs_encode_uri_8bit_from(ctx, str, isComponent, first_bad);
    }
    return JS_UNDEFINED;
}

/* F5.2: Zero-allocation 8-bit decimal fast path for parseInt(str[, radix]).
 * Bails with JS_UNDEFINED on non-ASCII whitespace, hex prefix (radix==0), -0,
 * >9 significant digits, or non-10/0 radix so generic js_parseInt preserves full spec. */
static JSValue qjs_parse_int_fast(JSContext *ctx, int argc, JSValueConst *argv)
{
    (void)ctx;
    if (unlikely(argc < 1))
        return JS_UNDEFINED;
    int32_t radix = 0;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        if (unlikely(JS_VALUE_GET_TAG(argv[1]) != JS_TAG_INT))
            return JS_UNDEFINED;
        radix = JS_VALUE_GET_INT(argv[1]);
        if (radix != 10 && radix != 0)
            return JS_UNDEFINED;
    }
    uint32_t t0 = JS_VALUE_GET_TAG(argv[0]);
    if (t0 == JS_TAG_INT)
        return argv[0];
    if (likely(t0 == JS_TAG_STRING)) {
        JSString *p = JS_VALUE_GET_STRING(argv[0]);
        if (likely(!p->is_wide_char)) {
            const uint8_t *s = str8(p);
            uint32_t len = p->len;
            uint32_t i = 0;
            while (i < len && (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r')))
                i++;
            if (i < len && unlikely(s[i] >= 0x80))
                return JS_UNDEFINED;
            bool neg = false;
            if (i < len && (s[i] == '-' || s[i] == '+')) {
                neg = (s[i] == '-');
                i++;
            }
            if (radix == 0 && i + 1 < len && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X'))
                return JS_UNDEFINED;
            if (i >= len || s[i] < '0' || s[i] > '9')
                return JS_NAN;
            while (i < len && s[i] == '0')
                i++;
            uint32_t acc = 0;
            uint32_t ndigits = 0;
            while (i < len && (unsigned)(s[i] - '0') < 10u) {
                if (unlikely(++ndigits > 9))
                    return JS_UNDEFINED;
                acc = acc * 10u + (uint32_t)(s[i] - '0');
                i++;
            }
            if (neg) {
                if (unlikely(acc == 0))
                    return JS_UNDEFINED; /* preserve -0 via generic path */
                return js_int32(-(int32_t)acc);
            }
            return js_int32((int32_t)acc);
        }
    }
    return JS_UNDEFINED;
}

/* F6.4c: Exact int64 float64 radix formatting for Number.prototype.toString(radix).
 * Every exact integer double in [-(2^53 - 1), 2^53 - 1] formats identically to
 * i64toa_radix for all radices 2..36 (including -0.0 -> "0", never scientific notation). */
static JSValue qjs_number_to_string_int64_fast(JSContext *ctx, double d, int base)
{
    if (likely(isfinite(d) && d >= -9007199254740991.0 && d <= 9007199254740991.0)) {
        int64_t iv = (int64_t)d;
        if (likely((double)iv == d)) {
            char buf1[70];
            int len = (int)i64toa_radix(buf1, iv, base);
            return js_new_string8_len(ctx, buf1, len);
        }
    }
    return JS_UNDEFINED;
}
