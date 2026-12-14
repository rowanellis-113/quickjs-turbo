/* Pure C RFC 8259 JSON parser & writer for QuickJS-Turbo CDP layer. */

#include "cdp-json.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CDP_JSON_MAX_DEPTH 64

/* --- CdpStrBuf --- */

void cdp_sb_init(CdpStrBuf *sb)
{
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    sb->err = 0;
}

void cdp_sb_free(CdpStrBuf *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    sb->err = 0;
}

void cdp_sb_reset(CdpStrBuf *sb)
{
    sb->len = 0;
    sb->err = 0;
    if (sb->data)
        sb->data[0] = '\0';
}

int cdp_sb_reserve(CdpStrBuf *sb, size_t extra)
{
    size_t needed;
    size_t ncap;
    char *nb;
    if (sb->err)
        return -1;
    if (extra > SIZE_MAX - sb->len - 1) {
        sb->err = 1;
        return -1;
    }
    needed = sb->len + extra + 1;
    if (needed <= sb->cap)
        return 0;
    ncap = sb->cap ? sb->cap : 128;
    while (ncap < needed) {
        if (ncap > SIZE_MAX / 2) {
            ncap = needed;
            break;
        }
        ncap *= 2;
    }
    nb = (char *)realloc(sb->data, ncap);
    if (!nb) {
        sb->err = 1;
        return -1;
    }
    sb->data = nb;
    sb->cap = ncap;
    return 0;
}

void cdp_sb_put(CdpStrBuf *sb, const char *s, size_t n)
{
    if (sb->err || n == 0)
        return;
    if (cdp_sb_reserve(sb, n) < 0)
        return;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

void cdp_sb_puts(CdpStrBuf *sb, const char *s)
{
    if (!s)
        return;
    cdp_sb_put(sb, s, strlen(s));
}

void cdp_sb_putc(CdpStrBuf *sb, char c)
{
    cdp_sb_put(sb, &c, 1);
}

void cdp_sb_put_i64(CdpStrBuf *sb, int64_t v)
{
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId64, v);
    if (n > 0)
        cdp_sb_put(sb, buf, (size_t)n);
}

void cdp_sb_put_u64(CdpStrBuf *sb, uint64_t v)
{
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRIu64, v);
    if (n > 0)
        cdp_sb_put(sb, buf, (size_t)n);
}

int cdp_format_double(char *buf, size_t cap, int prec, double d)
{
    int n;
    const struct lconv *lc;
    if (!buf || cap == 0)
        return 0;
    n = (prec == 15) ? snprintf(buf, cap, "%.15g", d) : snprintf(buf, cap, "%.17g", d);
    if (n <= 0) {
        buf[0] = '\0';
        return 0;
    }
    if ((size_t)n >= cap)
        n = (int)(cap - 1u);
    lc = localeconv();
    if (lc && lc->decimal_point && lc->decimal_point[0] &&
        !(lc->decimal_point[0] == '.' && lc->decimal_point[1] == '\0')) {
        size_t dlen = strlen(lc->decimal_point);
        char *hit = strstr(buf, lc->decimal_point);
        if (hit) {
            *hit = '.';
            if (dlen > 1u) {
                size_t tail = (size_t)((buf + n) - (hit + dlen));
                memmove(hit + 1u, hit + dlen, tail + 1u);
                n -= (int)(dlen - 1u);
            }
        }
    }
    return n;
}

void cdp_sb_put_double(CdpStrBuf *sb, double d)
{
    char buf[64];
    int n;
    if (!isfinite(d)) {
        cdp_sb_puts(sb, "null");
        return;
    }
    if (d == 0.0) {
        cdp_sb_putc(sb, '0');
        return;
    }
    n = cdp_format_double(buf, sizeof(buf), 17, d);
    if (n > 0)
        cdp_sb_put(sb, buf, (size_t)n);
}

static void cdp_sb_put_u_escape(CdpStrBuf *sb, uint16_t cu)
{
    static const char hex[] = "0123456789abcdef";
    char esc[6];
    esc[0] = '\\';
    esc[1] = 'u';
    esc[2] = hex[(cu >> 12) & 0xFu];
    esc[3] = hex[(cu >> 8) & 0xFu];
    esc[4] = hex[(cu >> 4) & 0xFu];
    esc[5] = hex[cu & 0xFu];
    cdp_sb_put(sb, esc, 6);
}

void cdp_sb_json_str(CdpStrBuf *sb, const char *s, size_t n)
{
    const uint8_t *p = (const uint8_t *)s;
    size_t i = 0;

    cdp_sb_putc(sb, '"');
    if (!p) {
        cdp_sb_putc(sb, '"');
        return;
    }
    while (i < n && !sb->err) {
        uint8_t c = p[i];
        if (c < 0x80u) {
            if (c == '"') {
                cdp_sb_put(sb, "\\\"", 2);
            } else if (c == '\\') {
                cdp_sb_put(sb, "\\\\", 2);
            } else if (c == '\b') {
                cdp_sb_put(sb, "\\b", 2);
            } else if (c == '\f') {
                cdp_sb_put(sb, "\\f", 2);
            } else if (c == '\n') {
                cdp_sb_put(sb, "\\n", 2);
            } else if (c == '\r') {
                cdp_sb_put(sb, "\\r", 2);
            } else if (c == '\t') {
                cdp_sb_put(sb, "\\t", 2);
            } else if (c < 0x20u) {
                cdp_sb_put_u_escape(sb, (uint16_t)c);
            } else {
                cdp_sb_putc(sb, (char)c);
            }
            i++;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < n && (p[i + 1] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(p[i + 1] & 0x3Fu);
            if (cp >= 0x80u) {
                cdp_sb_put(sb, (const char *)(p + i), 2);
                i += 2;
            } else {
                cdp_sb_put_u_escape(sb, 0xFFFDu);
                i++;
            }
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < n && (p[i + 1] & 0xC0u) == 0x80u &&
                   (p[i + 2] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(p[i + 1] & 0x3Fu) << 6) |
                          (uint32_t)(p[i + 2] & 0x3Fu);
            if (cp >= 0xD800u && cp <= 0xDFFFu) {
                /* CESU-8 / WTF-8 surrogate encoded in 3 bytes: emit valid ASCII \uXXXX. */
                cdp_sb_put_u_escape(sb, (uint16_t)cp);
                i += 3;
            } else if (cp >= 0x800u) {
                cdp_sb_put(sb, (const char *)(p + i), 3);
                i += 3;
            } else {
                cdp_sb_put_u_escape(sb, 0xFFFDu);
                i++;
            }
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < n && (p[i + 1] & 0xC0u) == 0x80u &&
                   (p[i + 2] & 0xC0u) == 0x80u && (p[i + 3] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(p[i + 1] & 0x3Fu) << 12) |
                          ((uint32_t)(p[i + 2] & 0x3Fu) << 6) | (uint32_t)(p[i + 3] & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                cdp_sb_put(sb, (const char *)(p + i), 4);
                i += 4;
            } else {
                cdp_sb_put_u_escape(sb, 0xFFFDu);
                i++;
            }
        } else {
            cdp_sb_put_u_escape(sb, 0xFFFDu);
            i++;
        }
    }
    cdp_sb_putc(sb, '"');
}

void cdp_sb_json_cstr(CdpStrBuf *sb, const char *s)
{
    if (!s) {
        cdp_sb_put(sb, "\"\"", 2);
        return;
    }
    cdp_sb_json_str(sb, s, strlen(s));
}

static int cdp_sb_write_cb(const char *data, size_t len, void *opaque)
{
    CdpStrBuf *sb = (CdpStrBuf *)opaque;
    cdp_sb_put(sb, data, len);
    return sb->err ? -1 : 0;
}

int cdp_sb_json_js_str(CdpStrBuf *sb, JSContext *ctx, JSValueConst val)
{
    if (!sb || !ctx)
        return -1;
    if (QJS_DebugWriteJsonString(ctx, val, cdp_sb_write_cb, sb) < 0) {
        cdp_sb_put(sb, "\"\"", 2);
        return -1;
    }
    return sb->err ? -1 : 0;
}

void cdp_sb_key(CdpStrBuf *sb, const char *key, int *first)
{
    if (!*first)
        cdp_sb_putc(sb, ',');
    *first = 0;
    cdp_sb_json_cstr(sb, key);
    cdp_sb_putc(sb, ':');
}

/* --- Pure C JSON Parser --- */

typedef struct CdpJsonParser {
    const char *src;
    size_t len;
    size_t pos;
    int depth;
} CdpJsonParser;

typedef struct CdpU16Buf {
    uint16_t *data;
    size_t len;
    size_t cap;
    int err;
} CdpU16Buf;

static void cdp_u16_push(CdpU16Buf *b, uint16_t cu)
{
    if (b->err)
        return;
    if (b->len == b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 32;
        uint16_t *nd = (uint16_t *)realloc(b->data, ncap * sizeof(uint16_t));
        if (!nd) {
            b->err = 1;
            return;
        }
        b->data = nd;
        b->cap = ncap;
    }
    b->data[b->len++] = cu;
}

static void cdp_u16_push_cp(CdpU16Buf *b, uint32_t cp)
{
    if (cp <= 0xFFFFu) {
        cdp_u16_push(b, (uint16_t)cp);
    } else {
        uint32_t v = cp - 0x10000u;
        cdp_u16_push(b, (uint16_t)(0xD800u + (v >> 10)));
        cdp_u16_push(b, (uint16_t)(0xDC00u + (v & 0x3FFu)));
    }
}

static void cdp_utf8_push_cp(CdpStrBuf *sb, uint32_t cp)
{
    char tmp[4];
    if (cp < 0x80u) {
        cdp_sb_putc(sb, (char)cp);
    } else if (cp < 0x800u) {
        tmp[0] = (char)(0xC0u | (cp >> 6));
        tmp[1] = (char)(0x80u | (cp & 0x3Fu));
        cdp_sb_put(sb, tmp, 2);
    } else if (cp < 0x10000u) {
        tmp[0] = (char)(0xE0u | (cp >> 12));
        tmp[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[2] = (char)(0x80u | (cp & 0x3Fu));
        cdp_sb_put(sb, tmp, 3);
    } else if (cp <= 0x10FFFFu) {
        tmp[0] = (char)(0xF0u | (cp >> 18));
        tmp[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        tmp[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[3] = (char)(0x80u | (cp & 0x3Fu));
        cdp_sb_put(sb, tmp, 4);
    } else {
        tmp[0] = (char)0xEFu;
        tmp[1] = (char)0xBFu;
        tmp[2] = (char)0xBDu;
        cdp_sb_put(sb, tmp, 3);
    }
}

static void cdp_jp_skip_ws(CdpJsonParser *p)
{
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            p->pos++;
        else
            break;
    }
}

static int cdp_hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9')
        return (int)(c - '0');
    if (c >= 'a' && c <= 'f')
        return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return (int)(c - 'A' + 10);
    return -1;
}

static int cdp_jp_read_hex4(CdpJsonParser *p, uint16_t *out)
{
    uint32_t v = 0;
    int i;
    if (p->pos + 4 > p->len)
        return -1;
    for (i = 0; i < 4; i++) {
        int d = cdp_hex_digit((unsigned char)p->src[p->pos + (size_t)i]);
        if (d < 0)
            return -1;
        v = (v << 4) | (uint32_t)d;
    }
    p->pos += 4;
    *out = (uint16_t)v;
    return 0;
}

static int cdp_jp_parse_string_raw(CdpJsonParser *p, char **out_str, size_t *out_len,
                                   uint16_t **out_u16, size_t *out_u16_len, uint8_t *out_has_lone)
{
    CdpStrBuf sb;
    CdpU16Buf u16 = {NULL, 0, 0, 0};
    uint8_t has_lone = 0;

    if (p->pos >= p->len || p->src[p->pos] != '"')
        return -1;
    p->pos++;
    cdp_sb_init(&sb);

    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos++];
        if (c == '"') {
            if (sb.err || u16.err) {
                cdp_sb_free(&sb);
                free(u16.data);
                return -1;
            }
            if (!sb.data) {
                sb.data = (char *)malloc(1);
                if (!sb.data) {
                    free(u16.data);
                    return -1;
                }
                sb.data[0] = '\0';
            }
            *out_str = sb.data;
            *out_len = sb.len;
            if (out_u16 && out_u16_len && out_has_lone) {
                if (has_lone) {
                    *out_u16 = u16.data;
                    *out_u16_len = u16.len;
                    *out_has_lone = 1;
                } else {
                    free(u16.data);
                    *out_u16 = NULL;
                    *out_u16_len = 0;
                    *out_has_lone = 0;
                }
            } else {
                free(u16.data);
            }
            return 0;
        }
        if (c < 0x20u) {
            cdp_sb_free(&sb);
            free(u16.data);
            return -1;
        }
        if (c == '\\') {
            unsigned char esc;
            if (p->pos >= p->len) {
                cdp_sb_free(&sb);
                free(u16.data);
                return -1;
            }
            esc = (unsigned char)p->src[p->pos++];
            switch (esc) {
            case '"':
            case '\\':
            case '/':
                cdp_sb_putc(&sb, (char)esc);
                if (out_u16)
                    cdp_u16_push(&u16, (uint16_t)esc);
                break;
            case 'b':
                cdp_sb_putc(&sb, '\b');
                if (out_u16)
                    cdp_u16_push(&u16, '\b');
                break;
            case 'f':
                cdp_sb_putc(&sb, '\f');
                if (out_u16)
                    cdp_u16_push(&u16, '\f');
                break;
            case 'n':
                cdp_sb_putc(&sb, '\n');
                if (out_u16)
                    cdp_u16_push(&u16, '\n');
                break;
            case 'r':
                cdp_sb_putc(&sb, '\r');
                if (out_u16)
                    cdp_u16_push(&u16, '\r');
                break;
            case 't':
                cdp_sb_putc(&sb, '\t');
                if (out_u16)
                    cdp_u16_push(&u16, '\t');
                break;
            case 'u': {
                uint16_t cu1 = 0;
                if (cdp_jp_read_hex4(p, &cu1) < 0) {
                    cdp_sb_free(&sb);
                    free(u16.data);
                    return -1;
                }
                if (cu1 >= 0xD800u && cu1 <= 0xDBFFu) {
                    /* Check for trailing low surrogate \uDC00..\uDFFF. */
                    if (p->pos + 6 <= p->len && p->src[p->pos] == '\\' &&
                        p->src[p->pos + 1] == 'u') {
                        size_t saved = p->pos;
                        uint16_t cu2 = 0;
                        p->pos += 2;
                        if (cdp_jp_read_hex4(p, &cu2) == 0 && cu2 >= 0xDC00u && cu2 <= 0xDFFFu) {
                            uint32_t cp =
                                0x10000u + ((((uint32_t)cu1 - 0xD800u) << 10) | (cu2 - 0xDC00u));
                            cdp_utf8_push_cp(&sb, cp);
                            if (out_u16) {
                                cdp_u16_push(&u16, cu1);
                                cdp_u16_push(&u16, cu2);
                            }
                            break;
                        }
                        p->pos = saved;
                    }
                    /* Lone high surrogate: preserve exact UTF-16 unit, emit U+FFFD in UTF-8 view. */
                    has_lone = 1;
                    cdp_utf8_push_cp(&sb, 0xFFFDu);
                    if (out_u16)
                        cdp_u16_push(&u16, cu1);
                } else if (cu1 >= 0xDC00u && cu1 <= 0xDFFFu) {
                    /* Lone low surrogate. */
                    has_lone = 1;
                    cdp_utf8_push_cp(&sb, 0xFFFDu);
                    if (out_u16)
                        cdp_u16_push(&u16, cu1);
                } else {
                    cdp_utf8_push_cp(&sb, (uint32_t)cu1);
                    if (out_u16)
                        cdp_u16_push(&u16, cu1);
                }
                break;
            }
            default:
                cdp_sb_free(&sb);
                free(u16.data);
                return -1;
            }
        } else if (c < 0x80u) {
            cdp_sb_putc(&sb, (char)c);
            if (out_u16)
                cdp_u16_push(&u16, (uint16_t)c);
        } else {
            /* Decode raw multi-byte UTF-8 sequence. */
            uint32_t cp = 0xFFFDu;
            size_t start = p->pos - 1;
            const uint8_t *raw = (const uint8_t *)p->src;
            if ((c & 0xE0u) == 0xC0u && p->pos < p->len && (raw[p->pos] & 0xC0u) == 0x80u) {
                cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(raw[p->pos] & 0x3Fu);
                if (cp < 0x80u) {
                    cdp_sb_free(&sb);
                    free(u16.data);
                    return -1;
                }
                p->pos += 1;
            } else if ((c & 0xF0u) == 0xE0u && p->pos + 1 < p->len &&
                       (raw[p->pos] & 0xC0u) == 0x80u && (raw[p->pos + 1] & 0xC0u) == 0x80u) {
                cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(raw[p->pos] & 0x3Fu) << 6) |
                     (uint32_t)(raw[p->pos + 1] & 0x3Fu);
                if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                    cdp_sb_free(&sb);
                    free(u16.data);
                    return -1;
                }
                p->pos += 2;
            } else if ((c & 0xF8u) == 0xF0u && p->pos + 2 < p->len &&
                       (raw[p->pos] & 0xC0u) == 0x80u && (raw[p->pos + 1] & 0xC0u) == 0x80u &&
                       (raw[p->pos + 2] & 0xC0u) == 0x80u) {
                cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(raw[p->pos] & 0x3Fu) << 12) |
                     ((uint32_t)(raw[p->pos + 1] & 0x3Fu) << 6) |
                     (uint32_t)(raw[p->pos + 2] & 0x3Fu);
                if (cp < 0x10000u || cp > 0x10FFFFu) {
                    cdp_sb_free(&sb);
                    free(u16.data);
                    return -1;
                }
                p->pos += 3;
            } else {
                cdp_sb_free(&sb);
                free(u16.data);
                return -1;
            }
            cdp_sb_put(&sb, p->src + start, p->pos - start);
            if (out_u16)
                cdp_u16_push_cp(&u16, cp);
        }
    }

    cdp_sb_free(&sb);
    free(u16.data);
    return -1;
}

static CdpJsonVal *cdp_jp_parse_value(CdpJsonParser *p);

static CdpJsonVal *cdp_jp_new(CdpJsonType type)
{
    CdpJsonVal *v = (CdpJsonVal *)calloc(1, sizeof(CdpJsonVal));
    if (v)
        v->type = type;
    return v;
}

static CdpJsonVal *cdp_jp_parse_number(CdpJsonParser *p)
{
    size_t start = p->pos;
    int is_float = 0;
    char tmp[128];
    size_t nlen;
    CdpJsonVal *v;
    char *endp = NULL;
    double d;

    if (p->pos < p->len && p->src[p->pos] == '-')
        p->pos++;
    if (p->pos >= p->len)
        return NULL;
    if (p->src[p->pos] == '0') {
        p->pos++;
    } else if (p->src[p->pos] >= '1' && p->src[p->pos] <= '9') {
        while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9')
            p->pos++;
    } else {
        return NULL;
    }
    if (p->pos < p->len && p->src[p->pos] == '.') {
        is_float = 1;
        p->pos++;
        if (p->pos >= p->len || p->src[p->pos] < '0' || p->src[p->pos] > '9')
            return NULL;
        while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9')
            p->pos++;
    }
    if (p->pos < p->len && (p->src[p->pos] == 'e' || p->src[p->pos] == 'E')) {
        is_float = 1;
        p->pos++;
        if (p->pos < p->len && (p->src[p->pos] == '+' || p->src[p->pos] == '-'))
            p->pos++;
        if (p->pos >= p->len || p->src[p->pos] < '0' || p->src[p->pos] > '9')
            return NULL;
        while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9')
            p->pos++;
    }

    nlen = p->pos - start;
    if (nlen == 0 || nlen >= sizeof(tmp))
        return NULL;
    memcpy(tmp, p->src + start, nlen);
    tmp[nlen] = '\0';

    errno = 0;
    {
        char loc_tmp[160];
        const char *parse_src = tmp;
        const struct lconv *lc = localeconv();
        if (is_float && lc && lc->decimal_point && lc->decimal_point[0] &&
            !(lc->decimal_point[0] == '.' && lc->decimal_point[1] == '\0')) {
            const char *dot = strchr(tmp, '.');
            if (dot) {
                size_t prefix = (size_t)(dot - tmp);
                size_t dlen = strlen(lc->decimal_point);
                size_t suffix = nlen - prefix - 1u;
                if (prefix + dlen + suffix >= sizeof(loc_tmp))
                    return NULL;
                memcpy(loc_tmp, tmp, prefix);
                memcpy(loc_tmp + prefix, lc->decimal_point, dlen);
                memcpy(loc_tmp + prefix + dlen, dot + 1u, suffix + 1u);
                parse_src = loc_tmp;
            }
        }
        d = strtod(parse_src, &endp);
        if (!endp || *endp != '\0')
            return NULL;
    }

    v = cdp_jp_new(CDP_JSON_NUMBER);
    if (!v)
        return NULL;
    v->u.number.num = d;
    if (!is_float) {
        errno = 0;
        long long ll = strtoll(tmp, &endp, 10);
        if (errno == 0 && endp && *endp == '\0' && !(tmp[0] == '-' && ll == 0)) {
            v->u.number.i64 = (int64_t)ll;
            v->u.number.is_int = 1;
        }
    }
    return v;
}

static CdpJsonVal *cdp_jp_parse_array(CdpJsonParser *p)
{
    CdpJsonVal *arr;
    if (p->depth >= CDP_JSON_MAX_DEPTH)
        return NULL;
    p->depth++;
    p->pos++; /* '[' */
    arr = cdp_jp_new(CDP_JSON_ARRAY);
    if (!arr) {
        p->depth--;
        return NULL;
    }
    cdp_jp_skip_ws(p);
    if (p->pos < p->len && p->src[p->pos] == ']') {
        p->pos++;
        p->depth--;
        return arr;
    }
    for (;;) {
        CdpJsonVal *item;
        cdp_jp_skip_ws(p);
        item = cdp_jp_parse_value(p);
        if (!item) {
            cdp_json_free(arr);
            p->depth--;
            return NULL;
        }
        if (arr->u.array.len == arr->u.array.cap) {
            size_t ncap = arr->u.array.cap ? arr->u.array.cap * 2 : 8;
            CdpJsonVal **ni = (CdpJsonVal **)realloc(arr->u.array.items, ncap * sizeof(*ni));
            if (!ni) {
                cdp_json_free(item);
                cdp_json_free(arr);
                p->depth--;
                return NULL;
            }
            arr->u.array.items = ni;
            arr->u.array.cap = ncap;
        }
        arr->u.array.items[arr->u.array.len++] = item;
        cdp_jp_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->src[p->pos] == ']') {
            p->pos++;
            p->depth--;
            return arr;
        }
        cdp_json_free(arr);
        p->depth--;
        return NULL;
    }
}

static CdpJsonVal *cdp_jp_parse_object(CdpJsonParser *p)
{
    CdpJsonVal *obj;
    if (p->depth >= CDP_JSON_MAX_DEPTH)
        return NULL;
    p->depth++;
    p->pos++; /* '{' */
    obj = cdp_jp_new(CDP_JSON_OBJECT);
    if (!obj) {
        p->depth--;
        return NULL;
    }
    cdp_jp_skip_ws(p);
    if (p->pos < p->len && p->src[p->pos] == '}') {
        p->pos++;
        p->depth--;
        return obj;
    }
    for (;;) {
        char *key = NULL;
        size_t key_len = 0;
        uint16_t *key_u16 = NULL;
        size_t key_u16_len = 0;
        uint8_t key_has_lone = 0;
        CdpJsonVal *val;

        cdp_jp_skip_ws(p);
        if (cdp_jp_parse_string_raw(p, &key, &key_len, &key_u16, &key_u16_len, &key_has_lone) < 0) {
            cdp_json_free(obj);
            p->depth--;
            return NULL;
        }
        cdp_jp_skip_ws(p);
        if (p->pos >= p->len || p->src[p->pos] != ':') {
            free(key);
            free(key_u16);
            cdp_json_free(obj);
            p->depth--;
            return NULL;
        }
        p->pos++;
        cdp_jp_skip_ws(p);
        val = cdp_jp_parse_value(p);
        if (!val) {
            free(key);
            free(key_u16);
            cdp_json_free(obj);
            p->depth--;
            return NULL;
        }
        if (obj->u.object.len == obj->u.object.cap) {
            size_t ncap = obj->u.object.cap ? obj->u.object.cap * 2 : 8;
            CdpJsonMember *nm = (CdpJsonMember *)realloc(obj->u.object.members, ncap * sizeof(*nm));
            if (!nm) {
                free(key);
                free(key_u16);
                cdp_json_free(val);
                cdp_json_free(obj);
                p->depth--;
                return NULL;
            }
            obj->u.object.members = nm;
            obj->u.object.cap = ncap;
        }
        obj->u.object.members[obj->u.object.len].key = key;
        obj->u.object.members[obj->u.object.len].key_len = key_len;
        obj->u.object.members[obj->u.object.len].key_u16 = key_u16;
        obj->u.object.members[obj->u.object.len].key_u16_len = key_u16_len;
        obj->u.object.members[obj->u.object.len].key_has_lone_surrogate = key_has_lone;
        obj->u.object.members[obj->u.object.len].val = val;
        obj->u.object.len++;

        cdp_jp_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->src[p->pos] == '}') {
            p->pos++;
            p->depth--;
            return obj;
        }
        cdp_json_free(obj);
        p->depth--;
        return NULL;
    }
}

static CdpJsonVal *cdp_jp_parse_value(CdpJsonParser *p)
{
    unsigned char c;
    cdp_jp_skip_ws(p);
    if (p->pos >= p->len)
        return NULL;
    c = (unsigned char)p->src[p->pos];
    if (c == '{')
        return cdp_jp_parse_object(p);
    if (c == '[')
        return cdp_jp_parse_array(p);
    if (c == '"') {
        CdpJsonVal *v = cdp_jp_new(CDP_JSON_STRING);
        if (!v)
            return NULL;
        if (cdp_jp_parse_string_raw(p, &v->u.string.str, &v->u.string.len, &v->u.string.u16,
                                    &v->u.string.u16_len, &v->u.string.has_lone_surrogate) < 0) {
            free(v);
            return NULL;
        }
        return v;
    }
    if (c == 't' && p->pos + 4 <= p->len && memcmp(p->src + p->pos, "true", 4) == 0) {
        CdpJsonVal *v = cdp_jp_new(CDP_JSON_BOOL);
        if (v)
            v->u.boolean = 1;
        p->pos += 4;
        return v;
    }
    if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->src + p->pos, "false", 5) == 0) {
        CdpJsonVal *v = cdp_jp_new(CDP_JSON_BOOL);
        if (v)
            v->u.boolean = 0;
        p->pos += 5;
        return v;
    }
    if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->src + p->pos, "null", 4) == 0) {
        p->pos += 4;
        return cdp_jp_new(CDP_JSON_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9'))
        return cdp_jp_parse_number(p);
    return NULL;
}

CdpJsonVal *cdp_json_parse(const char *input, size_t len)
{
    CdpJsonParser p;
    CdpJsonVal *root;

    if (!input)
        return NULL;
    p.src = input;
    p.len = len;
    p.pos = 0;
    p.depth = 0;
    root = cdp_jp_parse_value(&p);
    if (!root)
        return NULL;
    cdp_jp_skip_ws(&p);
    if (p.pos != p.len) {
        cdp_json_free(root);
        return NULL;
    }
    return root;
}

void cdp_json_free(CdpJsonVal *val)
{
    size_t i;
    if (!val)
        return;
    switch (val->type) {
    case CDP_JSON_STRING:
        free(val->u.string.str);
        free(val->u.string.u16);
        break;
    case CDP_JSON_ARRAY:
        for (i = 0; i < val->u.array.len; i++)
            cdp_json_free(val->u.array.items[i]);
        free(val->u.array.items);
        break;
    case CDP_JSON_OBJECT:
        for (i = 0; i < val->u.object.len; i++) {
            free(val->u.object.members[i].key);
            free(val->u.object.members[i].key_u16);
            cdp_json_free(val->u.object.members[i].val);
        }
        free(val->u.object.members);
        break;
    default:
        break;
    }
    free(val);
}

const CdpJsonVal *cdp_json_obj_get(const CdpJsonVal *obj, const char *key)
{
    size_t i;
    size_t klen;
    if (!obj || obj->type != CDP_JSON_OBJECT || !key)
        return NULL;
    klen = strlen(key);
    for (i = 0; i < obj->u.object.len; i++) {
        if (obj->u.object.members[i].key_len == klen &&
            memcmp(obj->u.object.members[i].key, key, klen) == 0) {
            return obj->u.object.members[i].val;
        }
    }
    return NULL;
}

const char *cdp_json_get_str(const CdpJsonVal *obj, const char *key, size_t *out_len)
{
    const CdpJsonVal *v = cdp_json_obj_get(obj, key);
    if (!v || v->type != CDP_JSON_STRING)
        return NULL;
    if (out_len)
        *out_len = v->u.string.len;
    return v->u.string.str;
}

int cdp_json_get_bool(const CdpJsonVal *obj, const char *key, int default_val)
{
    const CdpJsonVal *v = cdp_json_obj_get(obj, key);
    if (!v || v->type != CDP_JSON_BOOL)
        return default_val;
    return v->u.boolean ? 1 : 0;
}

int64_t cdp_json_get_i64(const CdpJsonVal *obj, const char *key, int64_t default_val, int *found)
{
    const CdpJsonVal *v = cdp_json_obj_get(obj, key);
    if (!v || v->type != CDP_JSON_NUMBER) {
        if (found)
            *found = 0;
        return default_val;
    }
    if (found)
        *found = 1;
    if (v->u.number.is_int)
        return v->u.number.i64;
    {
        double d = v->u.number.num;
        if (isnan(d)) {
            if (found)
                *found = 0;
            return default_val;
        }
        if (d >= 9223372036854775808.0) /* 2^63 */
            return INT64_MAX;
        if (d <= -9223372036854775808.0) /* -2^63 */
            return INT64_MIN;
        return (int64_t)d;
    }
}

int cdp_json_get_int(const CdpJsonVal *obj, const char *key, int default_val, int *found)
{
    int ok = 0;
    int64_t v = cdp_json_get_i64(obj, key, (int64_t)default_val, &ok);
    if (found)
        *found = ok;
    if (!ok)
        return default_val;
    if (v < INT_MIN)
        return INT_MIN;
    if (v > INT_MAX)
        return INT_MAX;
    return (int)v;
}

JSValue cdp_json_str_to_js(JSContext *ctx, const CdpJsonVal *v)
{
    if (!ctx || !v || v->type != CDP_JSON_STRING)
        return JS_UNDEFINED;
    if (v->u.string.has_lone_surrogate && v->u.string.u16)
        return JS_NewStringUTF16(ctx, v->u.string.u16, v->u.string.u16_len);
    return JS_NewStringLen(ctx, v->u.string.str ? v->u.string.str : "", v->u.string.len);
}

JSValue cdp_json_val_to_js(JSContext *ctx, const CdpJsonVal *v)
{
    size_t i;
    if (!ctx || !v)
        return JS_UNDEFINED;
    switch (v->type) {
    case CDP_JSON_NULL:
        return JS_NULL;
    case CDP_JSON_BOOL:
        return JS_NewBool(ctx, v->u.boolean != 0);
    case CDP_JSON_NUMBER:
        if (v->u.number.is_int && v->u.number.i64 >= INT32_MIN && v->u.number.i64 <= INT32_MAX)
            return JS_NewInt32(ctx, (int32_t)v->u.number.i64);
        return JS_NewFloat64(ctx, v->u.number.num);
    case CDP_JSON_STRING:
        return cdp_json_str_to_js(ctx, v);
    case CDP_JSON_ARRAY: {
        JSValue arr = JS_NewArray(ctx);
        if (JS_IsException(arr))
            return arr;
        for (i = 0; i < v->u.array.len; i++) {
            JSValue el = cdp_json_val_to_js(ctx, v->u.array.items[i]);
            if (JS_IsException(el)) {
                JS_FreeValue(ctx, arr);
                return JS_EXCEPTION;
            }
            if (JS_DefinePropertyValueUint32(ctx, arr, (uint32_t)i, el, JS_PROP_C_W_E) < 0) {
                JS_FreeValue(ctx, arr);
                return JS_EXCEPTION;
            }
        }
        return arr;
    }
    case CDP_JSON_OBJECT: {
        JSValue obj = JS_NewObject(ctx);
        if (JS_IsException(obj))
            return obj;
        for (i = 0; i < v->u.object.len; i++) {
            const CdpJsonMember *m = &v->u.object.members[i];
            JSValue prop_v = cdp_json_val_to_js(ctx, m->val);
            JSAtom atom;
            if (JS_IsException(prop_v)) {
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            if (m->key_has_lone_surrogate && m->key_u16) {
                JSValue kstr = JS_NewStringUTF16(ctx, m->key_u16, m->key_u16_len);
                if (JS_IsException(kstr)) {
                    JS_FreeValue(ctx, prop_v);
                    JS_FreeValue(ctx, obj);
                    return JS_EXCEPTION;
                }
                atom = JS_ValueToAtom(ctx, kstr);
                JS_FreeValue(ctx, kstr);
            } else {
                atom = JS_NewAtomLen(ctx, m->key, m->key_len);
            }
            if (atom == JS_ATOM_NULL) {
                JS_FreeValue(ctx, prop_v);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            if (JS_DefinePropertyValue(ctx, obj, atom, prop_v, JS_PROP_C_W_E) < 0) {
                JS_FreeAtom(ctx, atom);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            JS_FreeAtom(ctx, atom);
        }
        return obj;
    }
    default:
        return JS_UNDEFINED;
    }
}

void cdp_sb_put_json_val(CdpStrBuf *sb, const CdpJsonVal *v)
{
    if (!v) {
        cdp_sb_puts(sb, "null");
        return;
    }
    switch (v->type) {
    case CDP_JSON_NULL:
        cdp_sb_puts(sb, "null");
        break;
    case CDP_JSON_BOOL:
        cdp_sb_puts(sb, v->u.boolean ? "true" : "false");
        break;
    case CDP_JSON_NUMBER:
        if (v->u.number.is_int)
            cdp_sb_put_i64(sb, v->u.number.i64);
        else
            cdp_sb_put_double(sb, v->u.number.num);
        break;
    case CDP_JSON_STRING:
        cdp_sb_json_str(sb, v->u.string.str, v->u.string.len);
        break;
    default:
        cdp_sb_puts(sb, "null");
        break;
    }
}

/* --- Fast top-level "method" scanner (safe on I/O thread, zero JS touch) --- */

static int cdp_skip_json_string(const char *s, size_t len, size_t *pos)
{
    if (*pos >= len || s[*pos] != '"')
        return -1;
    (*pos)++;
    while (*pos < len) {
        unsigned char c = (unsigned char)s[(*pos)++];
        if (c == '"')
            return 0;
        if (c == '\\') {
            if (*pos >= len)
                return -1;
            (*pos)++;
        }
    }
    return -1;
}

static void cdp_skip_ws_raw(const char *s, size_t len, size_t *pos)
{
    while (*pos < len) {
        unsigned char c = (unsigned char)s[*pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            (*pos)++;
        else
            break;
    }
}

static int cdp_skip_json_value(const char *s, size_t len, size_t *pos, int depth)
{
    unsigned char c;
    if (depth > CDP_JSON_MAX_DEPTH)
        return -1;
    cdp_skip_ws_raw(s, len, pos);
    if (*pos >= len)
        return -1;
    c = (unsigned char)s[*pos];
    if (c == '"')
        return cdp_skip_json_string(s, len, pos);
    if (c == '{' || c == '[') {
        char close_ch = (c == '{') ? '}' : ']';
        (*pos)++;
        cdp_skip_ws_raw(s, len, pos);
        if (*pos < len && s[*pos] == close_ch) {
            (*pos)++;
            return 0;
        }
        for (;;) {
            if (close_ch == '}') {
                cdp_skip_ws_raw(s, len, pos);
                if (cdp_skip_json_string(s, len, pos) < 0)
                    return -1;
                cdp_skip_ws_raw(s, len, pos);
                if (*pos >= len || s[*pos] != ':')
                    return -1;
                (*pos)++;
            }
            if (cdp_skip_json_value(s, len, pos, depth + 1) < 0)
                return -1;
            cdp_skip_ws_raw(s, len, pos);
            if (*pos < len && s[*pos] == ',') {
                (*pos)++;
                continue;
            }
            if (*pos < len && s[*pos] == close_ch) {
                (*pos)++;
                return 0;
            }
            return -1;
        }
    }
    /* Primitive literal (number / true / false / null). */
    while (*pos < len) {
        unsigned char ch = (unsigned char)s[*pos];
        if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\r' ||
            ch == '\n')
            break;
        (*pos)++;
    }
    return 0;
}

int cdp_json_extract_top_method(const char *json, size_t len, char *out_buf, size_t out_cap)
{
    size_t pos = 0;
    if (!json || !out_buf || out_cap == 0)
        return 0;
    out_buf[0] = '\0';
    cdp_skip_ws_raw(json, len, &pos);
    if (pos >= len || json[pos] != '{')
        return 0;
    pos++;
    cdp_skip_ws_raw(json, len, &pos);
    if (pos < len && json[pos] == '}')
        return 0;

    for (;;) {
        size_t kstart;
        size_t kend;
        int is_method;

        cdp_skip_ws_raw(json, len, &pos);
        kstart = pos;
        if (cdp_skip_json_string(json, len, &pos) < 0)
            return 0;
        kend = pos;
        is_method = (kend - kstart == 8 && memcmp(json + kstart, "\"method\"", 8) == 0);

        cdp_skip_ws_raw(json, len, &pos);
        if (pos >= len || json[pos] != ':')
            return 0;
        pos++;
        cdp_skip_ws_raw(json, len, &pos);

        if (is_method && pos < len && json[pos] == '"') {
            size_t out_n = 0;
            pos++;
            while (pos < len) {
                unsigned char c = (unsigned char)json[pos++];
                if (c == '"') {
                    out_buf[out_n] = '\0';
                    return 1;
                }
                if (c == '\\') {
                    unsigned char esc;
                    if (pos >= len) {
                        out_buf[0] = '\0';
                        return 0;
                    }
                    esc = (unsigned char)json[pos++];
                    if (esc == '"' || esc == '\\' || esc == '/') {
                        c = esc;
                    } else if (esc == 'u') {
                        uint32_t cp = 0;
                        int hi;
                        if (pos + 4 > len) {
                            out_buf[0] = '\0';
                            return 0;
                        }
                        for (hi = 0; hi < 4; hi++) {
                            int hv = cdp_hex_digit((unsigned char)json[pos + (size_t)hi]);
                            if (hv < 0) {
                                out_buf[0] = '\0';
                                return 0;
                            }
                            cp = (cp << 4) | (uint32_t)hv;
                        }
                        pos += 4;
                        /* Fast-interrupt method names are printable ASCII; bail out to
                         * the full JSON parser on control chars / non-ASCII / surrogates. */
                        if (cp < 0x20u || cp > 0x7Eu) {
                            out_buf[0] = '\0';
                            return 0;
                        }
                        c = (unsigned char)cp;
                    } else {
                        out_buf[0] = '\0';
                        return 0;
                    }
                } else if (c < 0x20u || c > 0x7Eu) {
                    out_buf[0] = '\0';
                    return 0;
                }
                if (out_n + 1 >= out_cap) {
                    out_buf[0] = '\0';
                    return 0;
                }
                out_buf[out_n++] = (char)c;
            }
            out_buf[0] = '\0';
            return 0;
        }
        if (cdp_skip_json_value(json, len, &pos, 1) < 0)
            return 0;
        cdp_skip_ws_raw(json, len, &pos);
        if (pos < len && json[pos] == ',') {
            pos++;
            continue;
        }
        break;
    }
    return 0;
}
