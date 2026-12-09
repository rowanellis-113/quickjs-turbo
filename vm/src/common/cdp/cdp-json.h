/* Pure C RFC 8259 JSON parser & writer for QuickJS-Turbo CDP layer.
 * Preserves unpaired UTF-16 surrogates (\uD800..\uDFFF) losslessly across
 * JSON <-> JSValue round-trips while emitting 100% legal UTF-8 JSON.
 */
#ifndef QJS_CDP_JSON_H
#define QJS_CDP_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "quickjs-turbo-debug.h"

/* --- Dynamic String / JSON Builder --- */

typedef struct CdpStrBuf {
    char *data;
    size_t len;
    size_t cap;
    int err;
} CdpStrBuf;

void cdp_sb_init(CdpStrBuf *sb);
void cdp_sb_free(CdpStrBuf *sb);
void cdp_sb_reset(CdpStrBuf *sb);
int cdp_sb_reserve(CdpStrBuf *sb, size_t extra);
void cdp_sb_put(CdpStrBuf *sb, const char *s, size_t n);
void cdp_sb_puts(CdpStrBuf *sb, const char *s);
void cdp_sb_putc(CdpStrBuf *sb, char c);
void cdp_sb_put_i64(CdpStrBuf *sb, int64_t v);
void cdp_sb_put_u64(CdpStrBuf *sb, uint64_t v);
void cdp_sb_put_double(CdpStrBuf *sb, double d);

/* Locale-independent double formatting (always uses '.' decimal separator). */
int cdp_format_double(char *buf, size_t cap, int prec, double d);

/* Emit a valid RFC 8259 UTF-8 JSON quoted string from raw UTF-8 bytes. */
void cdp_sb_json_str(CdpStrBuf *sb, const char *s, size_t n);
void cdp_sb_json_cstr(CdpStrBuf *sb, const char *s);

/* Emit a valid RFC 8259 UTF-8 JSON quoted string directly from a JSValue string
 * (escapes lone UTF-16 surrogates as \uXXXX via Layer 1 QJS_DebugWriteJsonString). */
int cdp_sb_json_js_str(CdpStrBuf *sb, JSContext *ctx, JSValueConst val);

/* Emit comma separator (unless *first) followed by "key": */
void cdp_sb_key(CdpStrBuf *sb, const char *key, int *first);

/* --- Pure C Heap JSON DOM Parser --- */

typedef enum CdpJsonType {
    CDP_JSON_NULL = 0,
    CDP_JSON_BOOL = 1,
    CDP_JSON_NUMBER = 2,
    CDP_JSON_STRING = 3,
    CDP_JSON_ARRAY = 4,
    CDP_JSON_OBJECT = 5,
} CdpJsonType;

typedef struct CdpJsonVal CdpJsonVal;

typedef struct CdpJsonMember {
    char *key;
    size_t key_len;
    uint16_t *key_u16;
    size_t key_u16_len;
    uint8_t key_has_lone_surrogate;
    CdpJsonVal *val;
} CdpJsonMember;

struct CdpJsonVal {
    CdpJsonType type;
    union {
        int boolean;
        struct {
            double num;
            int64_t i64;
            int is_int;
        } number;
        struct {
            char *str;
            size_t len;
            uint16_t *u16; /* populated when has_lone_surrogate != 0 for exact JS round-trip */
            size_t u16_len;
            uint8_t has_lone_surrogate;
        } string;
        struct {
            CdpJsonVal **items;
            size_t len;
            size_t cap;
        } array;
        struct {
            CdpJsonMember *members;
            size_t len;
            size_t cap;
        } object;
    } u;
};

CdpJsonVal *cdp_json_parse(const char *input, size_t len);
void cdp_json_free(CdpJsonVal *val);

const CdpJsonVal *cdp_json_obj_get(const CdpJsonVal *obj, const char *key);
const char *cdp_json_get_str(const CdpJsonVal *obj, const char *key, size_t *out_len);
int cdp_json_get_bool(const CdpJsonVal *obj, const char *key, int default_val);
int64_t cdp_json_get_i64(const CdpJsonVal *obj, const char *key, int64_t default_val, int *found);
int cdp_json_get_int(const CdpJsonVal *obj, const char *key, int default_val, int *found);

/* Convert a parsed JSON value (string with optional lone UTF-16 surrogates, number,
 * bool, null, array, object) into a JSValue. */
JSValue cdp_json_str_to_js(JSContext *ctx, const CdpJsonVal *v);
JSValue cdp_json_val_to_js(JSContext *ctx, const CdpJsonVal *v);

/* Emit a parsed JSON value's raw JSON representation (used to echo JSON-RPC id). */
void cdp_sb_put_json_val(CdpStrBuf *sb, const CdpJsonVal *v);

/* Fast, allocation-free top-level "method" extractor safe to call on I/O thread.
 * Properly skips nested objects/arrays/strings. Returns 1 if found, 0 otherwise. */
int cdp_json_extract_top_method(const char *json, size_t len, char *out_buf, size_t out_cap);

#endif /* QJS_CDP_JSON_H */
