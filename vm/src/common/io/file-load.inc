/* File input keeps its allocator, streaming reads and NUL terminator. Reserve
 * geometrically instead of reallocating the complete prefix every 8 KiB.
 * The legacy function is emitted from the pinned upstream body by the overlay.
 * Presence of QJS_DISABLE_FILE_LOAD_GROWTH selects that body for diagnostics. */
uint8_t *js_load_file(JSContext *ctx, size_t *pbuf_len, const char *filename)
{
    FILE *f;
    size_t n, len = 0, capacity = 0, need, next_capacity;
    uint8_t *p, *buf = NULL, tmp[8192];

    if (getenv("QJS_DISABLE_FILE_LOAD_GROWTH"))
        return js_load_file_legacy(ctx, pbuf_len, filename);
    f = fopen(filename, "rb");
    if (!f)
        return NULL;
#if !defined(_WIN32)
    {
        struct stat st;
        if (fstat(fileno(f), &st) == 0 && S_ISDIR(st.st_mode)) {
            fclose(f);
            errno = EISDIR;
            return NULL;
        }
    }
#endif
    do {
        n = fread(tmp, 1, sizeof(tmp), f);
        if (n > SIZE_MAX - len - 1) {
            if (ctx)
                JS_ThrowOutOfMemory(ctx);
            goto fail;
        }
        need = len + n + 1;
        if (need > capacity) {
            next_capacity = capacity ? capacity : need;
            while (next_capacity < need) {
                if (next_capacity > SIZE_MAX / 2) {
                    next_capacity = need;
                    break;
                }
                next_capacity *= 2;
            }
            /* Speculative growth must not leave a pending OOM on a successful retry. */
            p = ctx ? js_realloc_rt(JS_GetRuntime(ctx), buf, next_capacity)
                    : realloc(buf, next_capacity);
            if (!p && next_capacity > need) {
                next_capacity = need;
                p = ctx ? js_realloc_rt(JS_GetRuntime(ctx), buf, need) : realloc(buf, need);
            }
            if (!p) {
                if (ctx)
                    JS_ThrowOutOfMemory(ctx);
                goto fail;
            }
            buf = p;
            capacity = next_capacity;
        }
        memcpy(buf + len, tmp, n);
        len += n;
        buf[len] = '\0';
    } while (n == sizeof(tmp));
    if (ferror(f))
        goto fail;
    /* The file is complete. A failed shrink leaves the original buffer valid. */
    if (capacity > len + 1 && !getenv("QJS_DISABLE_FILE_LOAD_COMPACT")) {
        p = ctx ? js_realloc_rt(JS_GetRuntime(ctx), buf, len + 1) : realloc(buf, len + 1);
        if (p)
            buf = p;
    }
    fclose(f);
    *pbuf_len = len;
    return buf;
fail: {
    int saved_errno = errno;
    if (ctx)
        js_free(ctx, buf);
    else
        free(buf);
    fclose(f);
    if (saved_errno != 0)
        errno = saved_errno;
}
    return NULL;
}
