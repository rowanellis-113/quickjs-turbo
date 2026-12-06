/* Short 8-bit string fast copy loop for js_string_concat. MIT. */
d = strv(q);
if (likely(!is_wide_char)) {
    n = p->len;
    if (likely(p->kind == JS_STRING_KIND_NORMAL && n == 1)) {
        *d++ = ((const char *)(p + 1))[0];
    } else {
        memcpy(d, strv(p), n);
        d += n;
    }
    for (i = 0; i < argc; i++) {
        p = JS_VALUE_GET_STRING(argv[i]);
        n = p->len;
        if (likely(p->kind == JS_STRING_KIND_NORMAL)) {
            const char *src = (const char *)(p + 1);
            if (likely(n == 1)) {
                *d++ = src[0];
            } else if (n <= 8) {
                for (uint32_t k = 0; k < n; k++)
                    d[k] = src[k];
                d += n;
            } else {
                memcpy(d, src, n);
                d += n;
            }
        } else {
            memcpy(d, strv(p), n);
            d += n;
        }
    }
} else {
    n = p->len << 1;
    memcpy(d, strv(p), n);
    d += n;
    for (i = 0; i < argc; i++) {
        p = JS_VALUE_GET_STRING(argv[i]);
        n = p->len << 1;
        memcpy(d, strv(p), n);
        d += n;
    }
}
