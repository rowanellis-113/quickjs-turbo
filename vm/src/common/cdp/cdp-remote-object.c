/* RemoteObject handle table, side-effect-free object/Proxy/Promise/Map/Set
 * inspection, Runtime.getProperties, CallArgument parsing & exceptionDetails.
 */

#include "cdp-internal.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CDP_BY_VALUE_MAX_DEPTH 32
#define CDP_PREVIEW_MAX_PROPS 5
#define CDP_PREVIEW_MAX_ENTRIES 5
#define CDP_COLLECTION_SNAPSHOT_MAX 1024u

/* --- Handle Table (strong-rooted JSValues with slot reuse) --- */

int cdp_handle_create(QJSCdpSession *s, JSContext *ctx, JSValueConst val, const char *group,
                      char *out_id, size_t out_cap)
{
    uint32_t idx;
    uint32_t free_idx = UINT32_MAX;
    uint64_t id;
    char *group_copy = NULL;

    if (!s || !ctx || !out_id || out_cap < 16)
        return -1;
    if (group && group[0]) {
        group_copy = cdp_strdup(group);
        if (!group_copy)
            return -1;
    }

    for (idx = 0; idx < s->handle_cap; idx++) {
        if (!s->handles[idx].in_use) {
            free_idx = idx;
            break;
        }
    }
    if (free_idx == UINT32_MAX) {
        uint32_t ncap = s->handle_cap ? s->handle_cap * 2 : 32;
        CdpHandleEntry *nh = (CdpHandleEntry *)realloc(s->handles, ncap * sizeof(*nh));
        if (!nh) {
            free(group_copy);
            return -1;
        }
        memset(nh + s->handle_cap, 0, (ncap - s->handle_cap) * sizeof(*nh));
        free_idx = s->handle_cap;
        s->handles = nh;
        s->handle_cap = ncap;
    }

    id = ++s->next_handle_id;
    s->handles[free_idx].id = id;
    s->handles[free_idx].group = group_copy;
    s->handles[free_idx].ctx = ctx;
    s->handles[free_idx].val = JS_DupValue(ctx, val);
    s->handles[free_idx].in_use = 1;
    s->live_handle_count++;

    snprintf(out_id, out_cap, "obj:%" PRIu64, id);
    return 0;
}

static int cdp_parse_handle_id(const char *object_id, uint64_t *out_id)
{
    const char *p;
    uint64_t v = 0;
    if (!object_id || memcmp(object_id, "obj:", 4) != 0)
        return -1;
    p = object_id + 4;
    if (!*p)
        return -1;
    while (*p) {
        uint64_t digit;
        if (*p < '0' || *p > '9')
            return -1;
        digit = (uint64_t)(*p - '0');
        if (v > (UINT64_MAX - digit) / 10u)
            return -1;
        v = v * 10u + digit;
        p++;
    }
    *out_id = v;
    return 0;
}

CdpHandleEntry *cdp_handle_find(QJSCdpSession *s, const char *object_id)
{
    uint64_t id = 0;
    uint32_t i;
    if (!s || cdp_parse_handle_id(object_id, &id) < 0)
        return NULL;
    for (i = 0; i < s->handle_cap; i++) {
        if (s->handles[i].in_use && s->handles[i].id == id)
            return &s->handles[i];
    }
    return NULL;
}

static void cdp_handle_clear_slot(QJSCdpSession *s, CdpHandleEntry *e)
{
    JSValue val;
    char *group;
    if (!e->in_use)
        return;
    val = e->val;
    group = e->group;
    e->id = 0;
    e->group = NULL;
    e->ctx = NULL;
    e->val = JS_UNDEFINED;
    e->in_use = 0;
    if (s->live_handle_count > 0)
        s->live_handle_count--;
    free(group);
    JS_FreeValueRT(s->rt, val);
}

int cdp_handle_release(QJSCdpSession *s, const char *object_id)
{
    CdpHandleEntry *e = cdp_handle_find(s, object_id);
    if (!e)
        return 0;
    cdp_handle_clear_slot(s, e);
    return 1;
}

void cdp_handle_release_group(QJSCdpSession *s, const char *group)
{
    uint32_t i;
    if (!s || !group || !group[0])
        return;
    for (i = 0; i < s->handle_cap; i++) {
        if (s->handles[i].in_use && s->handles[i].group && strcmp(s->handles[i].group, group) == 0)
            cdp_handle_clear_slot(s, &s->handles[i]);
    }
}

void cdp_handle_release_context(QJSCdpSession *s, JSContext *ctx)
{
    uint32_t i;
    if (!s || !ctx)
        return;
    for (i = 0; i < s->handle_cap; i++) {
        if (s->handles[i].in_use && s->handles[i].ctx == ctx)
            cdp_handle_clear_slot(s, &s->handles[i]);
    }
}

void cdp_handle_release_all(QJSCdpSession *s)
{
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < s->handle_cap; i++) {
        if (s->handles[i].in_use)
            cdp_handle_clear_slot(s, &s->handles[i]);
    }
}

/* --- Side-effect-free object metadata helpers --- */

static const char *cdp_typed_array_name(int ta_type)
{
    switch (ta_type) {
    case JS_TYPED_ARRAY_UINT8C:
        return "Uint8ClampedArray";
    case JS_TYPED_ARRAY_INT8:
        return "Int8Array";
    case JS_TYPED_ARRAY_UINT8:
        return "Uint8Array";
    case JS_TYPED_ARRAY_INT16:
        return "Int16Array";
    case JS_TYPED_ARRAY_UINT16:
        return "Uint16Array";
    case JS_TYPED_ARRAY_INT32:
        return "Int32Array";
    case JS_TYPED_ARRAY_UINT32:
        return "Uint32Array";
    case JS_TYPED_ARRAY_BIG_INT64:
        return "BigInt64Array";
    case JS_TYPED_ARRAY_BIG_UINT64:
        return "BigUint64Array";
    case JS_TYPED_ARRAY_FLOAT16:
        return "Float16Array";
    case JS_TYPED_ARRAY_FLOAT32:
        return "Float32Array";
    case JS_TYPED_ARRAY_FLOAT64:
        return "Float64Array";
    default:
        return "TypedArray";
    }
}

/* Read an own non-accessor data property strictly without invoking getters or traps. */
static int cdp_get_own_data_prop(JSContext *ctx, JSValueConst obj, const char *name,
                                 JSValue *out_val)
{
    JSAtom atom;
    JSPropertyDescriptor desc;
    int rc;

    *out_val = JS_UNDEFINED;
    if (!JS_IsObject(obj) || JS_IsProxy(obj))
        return 0;
    atom = JS_NewAtom(ctx, name);
    if (atom == JS_ATOM_NULL) {
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
        return 0;
    }
    memset(&desc, 0, sizeof(desc));
    rc = JS_GetOwnProperty(ctx, &desc, obj, atom);
    JS_FreeAtom(ctx, atom);
    if (rc < 0) {
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
        return 0;
    }
    if (rc == 0)
        return 0;
    if (desc.flags & JS_PROP_GETSET) {
        JS_FreeValue(ctx, desc.getter);
        JS_FreeValue(ctx, desc.setter);
        return 0;
    }
    *out_val = desc.value;
    return 1;
}

static void cdp_read_str_preview(JSContext *ctx, JSValueConst val, char *buf, size_t cap)
{
    const char *s;
    size_t slen = 0;
    buf[0] = '\0';
    if (!JS_IsString(val))
        return;
    s = JS_ToCStringLen(ctx, &slen, val);
    if (!s)
        return;
    if (slen >= cap)
        slen = cap - 1;
    memcpy(buf, s, slen);
    buf[slen] = '\0';
    JS_FreeCString(ctx, s);
}

static void cdp_get_object_class_name(JSContext *ctx, JSValueConst val, char *buf, size_t cap)
{
    JSValue proto;
    JSValue ctor = JS_UNDEFINED;
    JSValue cname = JS_UNDEFINED;

    buf[0] = '\0';
    if (JS_IsProxy(val)) {
        snprintf(buf, cap, "Proxy");
        return;
    }
    if (JS_IsArray(val)) {
        snprintf(buf, cap, "Array");
        return;
    }
    if (JS_IsMap(val)) {
        snprintf(buf, cap, "Map");
        return;
    }
    if (JS_IsSet(val)) {
        snprintf(buf, cap, "Set");
        return;
    }
    if (JS_IsWeakMap(val)) {
        snprintf(buf, cap, "WeakMap");
        return;
    }
    if (JS_IsWeakSet(val)) {
        snprintf(buf, cap, "WeakSet");
        return;
    }
    if (JS_IsPromise(val)) {
        snprintf(buf, cap, "Promise");
        return;
    }
    if (JS_IsRegExp(val)) {
        snprintf(buf, cap, "RegExp");
        return;
    }
    if (JS_IsDate(val)) {
        snprintf(buf, cap, "Date");
        return;
    }
    if (JS_IsArrayBuffer(val)) {
        snprintf(buf, cap, "ArrayBuffer");
        return;
    }
    if (JS_IsDataView(val)) {
        snprintf(buf, cap, "DataView");
        return;
    }
    if (JS_GetTypedArrayType(val) >= 0) {
        snprintf(buf, cap, "%s", cdp_typed_array_name(JS_GetTypedArrayType(val)));
        return;
    }
    if (JS_IsError(val)) {
        if (cdp_get_own_data_prop(ctx, val, "name", &cname)) {
            cdp_read_str_preview(ctx, cname, buf, cap);
            JS_FreeValue(ctx, cname);
            if (buf[0])
                return;
        }
        proto = JS_GetPrototype(ctx, val);
        if (JS_IsObject(proto) && !JS_IsProxy(proto)) {
            if (cdp_get_own_data_prop(ctx, proto, "name", &cname)) {
                cdp_read_str_preview(ctx, cname, buf, cap);
                JS_FreeValue(ctx, cname);
            }
        }
        JS_FreeValue(ctx, proto);
        if (!buf[0])
            snprintf(buf, cap, "Error");
        return;
    }
    if (JS_IsFunction(ctx, val)) {
        snprintf(buf, cap, "Function");
        return;
    }

    /* Check prototype.constructor.name without triggering any getters or Proxy traps. */
    proto = JS_GetPrototype(ctx, val);
    if (JS_IsObject(proto) && !JS_IsProxy(proto)) {
        if (cdp_get_own_data_prop(ctx, proto, "constructor", &ctor)) {
            if (JS_IsObject(ctor) && !JS_IsProxy(ctor) &&
                cdp_get_own_data_prop(ctx, ctor, "name", &cname)) {
                cdp_read_str_preview(ctx, cname, buf, cap);
                JS_FreeValue(ctx, cname);
            }
            JS_FreeValue(ctx, ctor);
        }
    }
    JS_FreeValue(ctx, proto);

    if (!buf[0]) {
        JSClassID cid = JS_GetClassID(val);
        if (cid != JS_INVALID_CLASS_ID) {
            JSAtom a = JS_GetClassName(JS_GetRuntime(ctx), cid);
            if (a != JS_ATOM_NULL) {
                const char *cn = JS_AtomToCString(ctx, a);
                if (cn) {
                    snprintf(buf, cap, "%s", cn);
                    JS_FreeCString(ctx, cn);
                }
                JS_FreeAtom(ctx, a);
            }
        }
    }
    if (!buf[0])
        snprintf(buf, cap, "Object");
}

static const char *cdp_get_object_subtype(JSValueConst val)
{
    if (JS_IsNull(val))
        return "null";
    if (!JS_IsObject(val))
        return NULL;
    if (JS_IsProxy(val))
        return "proxy";
    if (JS_IsArray(val))
        return "array";
    if (JS_IsMap(val))
        return "map";
    if (JS_IsSet(val))
        return "set";
    if (JS_IsWeakMap(val))
        return "weakmap";
    if (JS_IsWeakSet(val))
        return "weakset";
    if (JS_IsPromise(val))
        return "promise";
    if (JS_IsRegExp(val))
        return "regexp";
    if (JS_IsDate(val))
        return "date";
    if (JS_IsError(val))
        return "error";
    if (JS_IsArrayBuffer(val))
        return "arraybuffer";
    if (JS_IsDataView(val))
        return "dataview";
    if (JS_GetTypedArrayType(val) >= 0)
        return "typedarray";
    return NULL;
}

static void cdp_build_object_description(JSContext *ctx, JSValueConst val, const char *class_name,
                                         char *buf, size_t cap)
{
    if (JS_IsProxy(val)) {
        int is_revoked = 0;
        JSValue target = JS_UNDEFINED;
        JSValue handler = JS_UNDEFINED;
        if (QJS_DebugGetProxyInfo(ctx, val, &target, &handler, &is_revoked) == 0) {
            if (is_revoked) {
                snprintf(buf, cap, "Proxy (revoked)");
            } else if (JS_IsObject(target) && !JS_IsProxy(target)) {
                char tcls[64];
                cdp_get_object_class_name(ctx, target, tcls, sizeof(tcls));
                snprintf(buf, cap, "Proxy(%s)", tcls);
            } else {
                snprintf(buf, cap, "Proxy");
            }
            JS_FreeValue(ctx, target);
            JS_FreeValue(ctx, handler);
        } else {
            snprintf(buf, cap, "Proxy");
        }
        return;
    }
    if (JS_IsArray(val)) {
        JSValue len_v = JS_UNDEFINED;
        int64_t alen = 0;
        if (cdp_get_own_data_prop(ctx, val, "length", &len_v)) {
            if (JS_IsNumber(len_v))
                (void)JS_ToInt64(ctx, &alen, len_v);
            JS_FreeValue(ctx, len_v);
        }
        snprintf(buf, cap, "Array(%" PRId64 ")", alen);
        return;
    }
    if (JS_IsMap(val)) {
        uint32_t total = 0;
        (void)QJS_DebugGetCollectionEntries(ctx, val, NULL, 0, NULL, &total);
        snprintf(buf, cap, "Map(%" PRIu32 ")", total);
        return;
    }
    if (JS_IsSet(val)) {
        uint32_t total = 0;
        (void)QJS_DebugGetCollectionEntries(ctx, val, NULL, 0, NULL, &total);
        snprintf(buf, cap, "Set(%" PRIu32 ")", total);
        return;
    }
    if (JS_IsArrayBuffer(val)) {
        size_t sz = 0;
        (void)JS_GetArrayBuffer(ctx, &sz, val);
        snprintf(buf, cap, "ArrayBuffer(%zu)", sz);
        return;
    }
    if (JS_GetTypedArrayType(val) >= 0) {
        size_t boff = 0, blen = 0, bpe = 1;
        JSValue ab = JS_GetTypedArrayBuffer(ctx, val, &boff, &blen, &bpe);
        if (!JS_IsException(ab))
            JS_FreeValue(ctx, ab);
        else {
            JSValue e = JS_GetException(ctx);
            JS_FreeValue(ctx, e);
        }
        snprintf(buf, cap, "%s(%zu)", class_name, bpe ? (blen / bpe) : 0);
        return;
    }
    if (JS_IsError(val)) {
        JSValue msg_v = JS_UNDEFINED;
        char msg[192];
        msg[0] = '\0';
        if (cdp_get_own_data_prop(ctx, val, "message", &msg_v)) {
            cdp_read_str_preview(ctx, msg_v, msg, sizeof(msg));
            JS_FreeValue(ctx, msg_v);
        }
        if (msg[0])
            snprintf(buf, cap, "%s: %s", class_name, msg);
        else
            snprintf(buf, cap, "%s", class_name);
        return;
    }
    if (JS_IsFunction(ctx, val)) {
        JSValue fname_v = JS_UNDEFINED;
        char fname[96];
        fname[0] = '\0';
        if (cdp_get_own_data_prop(ctx, val, "name", &fname_v)) {
            cdp_read_str_preview(ctx, fname_v, fname, sizeof(fname));
            JS_FreeValue(ctx, fname_v);
        }
        if (fname[0])
            snprintf(buf, cap, "function %s() { [native/bytecode] }", fname);
        else
            snprintf(buf, cap, "function () { [native/bytecode] }");
        return;
    }
    snprintf(buf, cap, "%s", class_name);
}

/* --- Cycle-safe returnByValue JSON serialization --- */

static int cdp_write_by_value_rec(CdpStrBuf *sb, JSContext *ctx, JSValueConst val,
                                  const void **visited, int depth)
{
    if (depth >= CDP_BY_VALUE_MAX_DEPTH)
        return -1;
    if (JS_IsUndefined(val) || JS_IsNull(val)) {
        cdp_sb_puts(sb, "null");
        return 0;
    }
    if (JS_IsBool(val)) {
        cdp_sb_puts(sb, JS_ToBool(ctx, val) ? "true" : "false");
        return 0;
    }
    if (JS_IsNumber(val)) {
        double d = 0.0;
        (void)JS_ToFloat64(ctx, &d, val);
        if (!isfinite(d))
            cdp_sb_puts(sb, "null");
        else
            cdp_sb_put_double(sb, d);
        return 0;
    }
    if (JS_IsString(val)) {
        return cdp_sb_json_js_str(sb, ctx, val);
    }
    if (JS_IsObject(val)) {
        const void *ptr = JS_VALUE_GET_PTR(val);
        int i;
        if (JS_IsProxy(val))
            return -1; /* Cannot safely return Proxy by value without invoking traps */
        for (i = 0; i < depth; i++) {
            if (visited[i] == ptr)
                return -1; /* Circular reference */
        }
        visited[depth] = ptr;

        if (JS_IsArray(val)) {
            JSValue len_v = JS_UNDEFINED;
            int64_t alen = 0;
            int64_t k;
            if (cdp_get_own_data_prop(ctx, val, "length", &len_v)) {
                (void)JS_ToInt64(ctx, &alen, len_v);
                JS_FreeValue(ctx, len_v);
            }
            if (alen < 0 || alen > 65536)
                return -1;
            cdp_sb_putc(sb, '[');
            for (k = 0; k < alen; k++) {
                JSAtom idx_atom = JS_NewAtomUInt32(ctx, (uint32_t)k);
                JSPropertyDescriptor desc;
                int has;
                if (k > 0)
                    cdp_sb_putc(sb, ',');
                memset(&desc, 0, sizeof(desc));
                has = JS_GetOwnProperty(ctx, &desc, val, idx_atom);
                JS_FreeAtom(ctx, idx_atom);
                if (has < 0) {
                    JSValue exc = JS_GetException(ctx);
                    JS_FreeValue(ctx, exc);
                    return -1;
                }
                if (has > 0 && !(desc.flags & JS_PROP_GETSET)) {
                    if (JS_IsFunction(ctx, desc.value) || JS_IsSymbol(desc.value)) {
                        JS_FreeValue(ctx, desc.value);
                        cdp_sb_puts(sb, "null");
                    } else {
                        int rc = cdp_write_by_value_rec(sb, ctx, desc.value, visited, depth + 1);
                        JS_FreeValue(ctx, desc.value);
                        if (rc < 0)
                            return -1;
                    }
                } else {
                    if (has > 0) {
                        JS_FreeValue(ctx, desc.getter);
                        JS_FreeValue(ctx, desc.setter);
                    }
                    cdp_sb_puts(sb, "null");
                }
            }
            cdp_sb_putc(sb, ']');
            return sb->err ? -1 : 0;
        } else {
            JSPropertyEnum *tab = NULL;
            uint32_t len = 0;
            uint32_t j;
            int first = 1;
            if (JS_GetOwnPropertyNames(ctx, &tab, &len, val,
                                       JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
                return -1;
            }
            cdp_sb_putc(sb, '{');
            for (j = 0; j < len; j++) {
                JSPropertyDescriptor desc;
                int has;
                memset(&desc, 0, sizeof(desc));
                has = JS_GetOwnProperty(ctx, &desc, val, tab[j].atom);
                if (has <= 0)
                    continue;
                if (desc.flags & JS_PROP_GETSET) {
                    JS_FreeValue(ctx, desc.getter);
                    JS_FreeValue(ctx, desc.setter);
                    continue;
                }
                if (JS_IsUndefined(desc.value) || JS_IsFunction(ctx, desc.value) ||
                    JS_IsSymbol(desc.value)) {
                    JS_FreeValue(ctx, desc.value);
                    continue;
                }
                if (!first)
                    cdp_sb_putc(sb, ',');
                first = 0;
                {
                    JSValue key_s = JS_AtomToString(ctx, tab[j].atom);
                    (void)cdp_sb_json_js_str(sb, ctx, key_s);
                    JS_FreeValue(ctx, key_s);
                }
                cdp_sb_putc(sb, ':');
                {
                    int rc = cdp_write_by_value_rec(sb, ctx, desc.value, visited, depth + 1);
                    JS_FreeValue(ctx, desc.value);
                    if (rc < 0) {
                        JS_FreePropertyEnum(ctx, tab, len);
                        return -1;
                    }
                }
            }
            JS_FreePropertyEnum(ctx, tab, len);
            cdp_sb_putc(sb, '}');
            return sb->err ? -1 : 0;
        }
    }
    return -1;
}

/* --- ObjectPreview (zero side effects) --- */

static void cdp_write_preview_value_summary(CdpStrBuf *sb, JSContext *ctx, JSValueConst val,
                                            const char *prop_name)
{
    int first = 1;
    cdp_sb_putc(sb, '{');
    if (prop_name) {
        cdp_sb_key(sb, "name", &first);
        cdp_sb_json_cstr(sb, prop_name);
    }
    if (JS_IsUndefined(val)) {
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "undefined");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, "undefined");
    } else if (JS_IsNull(val)) {
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "object");
        cdp_sb_key(sb, "subtype", &first);
        cdp_sb_json_cstr(sb, "null");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, "null");
    } else if (JS_IsBool(val)) {
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "boolean");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, JS_ToBool(ctx, val) ? "true" : "false");
    } else if (JS_IsNumber(val)) {
        double d = 0.0;
        char nbuf[64];
        (void)JS_ToFloat64(ctx, &d, val);
        if (isnan(d))
            snprintf(nbuf, sizeof(nbuf), "NaN");
        else if (isinf(d))
            snprintf(nbuf, sizeof(nbuf), "%s", d < 0 ? "-Infinity" : "Infinity");
        else if (d == 0.0 && signbit(d))
            snprintf(nbuf, sizeof(nbuf), "-0");
        else
            (void)cdp_format_double(nbuf, sizeof(nbuf), 15, d);
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "number");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, nbuf);
    } else if (JS_IsString(val)) {
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "string");
        cdp_sb_key(sb, "value", &first);
        (void)cdp_sb_json_js_str(sb, ctx, val);
    } else if (JS_IsBigInt(val)) {
        JSValue bs = JS_ToString(ctx, val);
        const char *cs = NULL;
        char bbuf[96];
        if (JS_IsException(bs)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        } else {
            cs = JS_ToCString(ctx, bs);
            if (!cs) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
            }
        }
        if (cs) {
            size_t clen = strlen(cs);
            if (clen + 2u <= sizeof(bbuf)) {
                memcpy(bbuf, cs, clen);
                bbuf[clen] = 'n';
                bbuf[clen + 1u] = '\0';
            } else {
                size_t keep = sizeof(bbuf) - 5u; /* "...n\0" */
                memcpy(bbuf, cs, keep);
                memcpy(bbuf + keep, "...n", 5u);
            }
            JS_FreeCString(ctx, cs);
        } else {
            snprintf(bbuf, sizeof(bbuf), "0n");
        }
        if (!JS_IsException(bs))
            JS_FreeValue(ctx, bs);
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "bigint");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, bbuf);
    } else if (JS_IsSymbol(val)) {
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "symbol");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, "Symbol()");
    } else if (JS_IsObject(val)) {
        const char *sub = cdp_get_object_subtype(val);
        char cls[64];
        char desc[128];
        cdp_get_object_class_name(ctx, val, cls, sizeof(cls));
        cdp_build_object_description(ctx, val, cls, desc, sizeof(desc));
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, (!JS_IsProxy(val) && JS_IsFunction(ctx, val)) ? "function" : "object");
        if (sub) {
            cdp_sb_key(sb, "subtype", &first);
            cdp_sb_json_cstr(sb, sub);
        }
        cdp_sb_key(sb, "value", &first);
        cdp_sb_json_cstr(sb, desc);
    }
    cdp_sb_putc(sb, '}');
}

static void cdp_write_object_preview(CdpStrBuf *sb, JSContext *ctx, JSValueConst val,
                                     const char *subtype, const char *desc)
{
    int first = 1;
    int overflow = 0;

    cdp_sb_putc(sb, '{');
    cdp_sb_key(sb, "type", &first);
    cdp_sb_json_cstr(sb, (!JS_IsProxy(val) && JS_IsFunction(ctx, val)) ? "function" : "object");
    if (subtype) {
        cdp_sb_key(sb, "subtype", &first);
        cdp_sb_json_cstr(sb, subtype);
    }
    if (desc) {
        cdp_sb_key(sb, "description", &first);
        cdp_sb_json_cstr(sb, desc);
    }

    if (JS_IsProxy(val)) {
        cdp_sb_key(sb, "overflow", &first);
        cdp_sb_puts(sb, "false");
        cdp_sb_key(sb, "properties", &first);
        cdp_sb_puts(sb, "[]");
        cdp_sb_putc(sb, '}');
        return;
    }

    if (JS_IsPromise(val)) {
        JSPromiseStateEnum st = JS_PromiseState(ctx, val);
        const char *st_str = (st == JS_PROMISE_FULFILLED)  ? "fulfilled"
                             : (st == JS_PROMISE_REJECTED) ? "rejected"
                                                           : "pending";
        cdp_sb_key(sb, "overflow", &first);
        cdp_sb_puts(sb, "false");
        cdp_sb_key(sb, "properties", &first);
        cdp_sb_puts(sb, "[{\"name\":\"[[PromiseState]]\",\"type\":\"string\",\"value\":");
        cdp_sb_json_cstr(sb, st_str);
        cdp_sb_putc(sb, '}');
        if (st != JS_PROMISE_PENDING) {
            JSValue pr = JS_PromiseResult(ctx, val);
            cdp_sb_putc(sb, ',');
            cdp_write_preview_value_summary(sb, ctx, pr, "[[PromiseResult]]");
            JS_FreeValue(ctx, pr);
        }
        cdp_sb_putc(sb, ']');
        cdp_sb_putc(sb, '}');
        return;
    }

    if (JS_IsMap(val) || JS_IsSet(val)) {
        QJSDebugCollectionEntry entries[CDP_PREVIEW_MAX_ENTRIES];
        uint32_t count = 0, total = 0, i;
        int is_map = JS_IsMap(val) ? 1 : 0;
        (void)QJS_DebugGetCollectionEntries(ctx, val, entries, CDP_PREVIEW_MAX_ENTRIES, &count,
                                            &total);
        overflow = (total > count);
        cdp_sb_key(sb, "overflow", &first);
        cdp_sb_puts(sb, overflow ? "true" : "false");
        cdp_sb_key(sb, "properties", &first);
        cdp_sb_puts(sb, "[]");
        cdp_sb_key(sb, "entries", &first);
        cdp_sb_putc(sb, '[');
        for (i = 0; i < count; i++) {
            int ef = 1;
            if (i > 0)
                cdp_sb_putc(sb, ',');
            cdp_sb_putc(sb, '{');
            if (is_map) {
                cdp_sb_key(sb, "key", &ef);
                cdp_write_preview_value_summary(sb, ctx, entries[i].key, NULL);
            }
            cdp_sb_key(sb, "value", &ef);
            cdp_write_preview_value_summary(sb, ctx, entries[i].value, NULL);
            cdp_sb_putc(sb, '}');
            JS_FreeValue(ctx, entries[i].key);
            JS_FreeValue(ctx, entries[i].value);
        }
        cdp_sb_putc(sb, ']');
        cdp_sb_putc(sb, '}');
        return;
    }

    /* Ordinary object / Array preview: up to CDP_PREVIEW_MAX_PROPS own enumerable properties. */
    {
        JSPropertyEnum *tab = NULL;
        uint32_t len = 0, i, emitted = 0;
        CdpStrBuf props_sb;
        cdp_sb_init(&props_sb);
        cdp_sb_putc(&props_sb, '[');
        if (JS_GetOwnPropertyNames(ctx, &tab, &len, val, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) ==
            0) {
            for (i = 0; i < len; i++) {
                JSPropertyDescriptor desc_p;
                int has;
                if (emitted >= CDP_PREVIEW_MAX_PROPS) {
                    overflow = 1;
                    break;
                }
                memset(&desc_p, 0, sizeof(desc_p));
                has = JS_GetOwnProperty(ctx, &desc_p, val, tab[i].atom);
                if (has <= 0)
                    continue;
                if (emitted > 0)
                    cdp_sb_putc(&props_sb, ',');
                if (desc_p.flags & JS_PROP_GETSET) {
                    int pf = 1;
                    JSValue ks = JS_AtomToString(ctx, tab[i].atom);
                    cdp_sb_putc(&props_sb, '{');
                    cdp_sb_key(&props_sb, "name", &pf);
                    (void)cdp_sb_json_js_str(&props_sb, ctx, ks);
                    cdp_sb_key(&props_sb, "type", &pf);
                    cdp_sb_json_cstr(&props_sb, "accessor");
                    cdp_sb_putc(&props_sb, '}');
                    JS_FreeValue(ctx, ks);
                    JS_FreeValue(ctx, desc_p.getter);
                    JS_FreeValue(ctx, desc_p.setter);
                } else {
                    const char *kcs = JS_AtomToCString(ctx, tab[i].atom);
                    cdp_write_preview_value_summary(&props_sb, ctx, desc_p.value, kcs ? kcs : "");
                    if (kcs)
                        JS_FreeCString(ctx, kcs);
                    JS_FreeValue(ctx, desc_p.value);
                }
                emitted++;
            }
            JS_FreePropertyEnum(ctx, tab, len);
        }
        cdp_sb_putc(&props_sb, ']');
        cdp_sb_key(sb, "overflow", &first);
        cdp_sb_puts(sb, overflow ? "true" : "false");
        cdp_sb_key(sb, "properties", &first);
        cdp_sb_put(sb, props_sb.data ? props_sb.data : "[]", props_sb.data ? props_sb.len : 2);
        cdp_sb_free(&props_sb);
    }
    cdp_sb_putc(sb, '}');
}

/* --- Main RemoteObject Serializer --- */

int cdp_write_remote_object(CdpStrBuf *sb, QJSCdpSession *s, JSContext *ctx, JSValueConst val,
                            const char *group, int return_by_value, int generate_preview)
{
    int first = 1;

    if (JS_IsUndefined(val) || JS_IsUninitialized(val)) {
        cdp_sb_puts(sb, "{\"type\":\"undefined\"}");
        return sb->err ? -1 : 0;
    }
    if (JS_IsNull(val)) {
        cdp_sb_puts(sb, "{\"type\":\"object\",\"subtype\":\"null\",\"value\":null}");
        return sb->err ? -1 : 0;
    }
    if (JS_IsBool(val)) {
        cdp_sb_puts(sb, JS_ToBool(ctx, val) ? "{\"type\":\"boolean\",\"value\":true}"
                                            : "{\"type\":\"boolean\",\"value\":false}");
        return sb->err ? -1 : 0;
    }
    if (JS_IsNumber(val)) {
        double d = 0.0;
        (void)JS_ToFloat64(ctx, &d, val);
        cdp_sb_putc(sb, '{');
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "number");
        if (isnan(d)) {
            cdp_sb_key(sb, "unserializableValue", &first);
            cdp_sb_json_cstr(sb, "NaN");
            cdp_sb_key(sb, "description", &first);
            cdp_sb_json_cstr(sb, "NaN");
        } else if (isinf(d)) {
            const char *inf_s = d < 0 ? "-Infinity" : "Infinity";
            cdp_sb_key(sb, "unserializableValue", &first);
            cdp_sb_json_cstr(sb, inf_s);
            cdp_sb_key(sb, "description", &first);
            cdp_sb_json_cstr(sb, inf_s);
        } else if (d == 0.0 && signbit(d)) {
            cdp_sb_key(sb, "unserializableValue", &first);
            cdp_sb_json_cstr(sb, "-0");
            cdp_sb_key(sb, "description", &first);
            cdp_sb_json_cstr(sb, "-0");
        } else {
            char dbuf[64];
            cdp_sb_key(sb, "value", &first);
            cdp_sb_put_double(sb, d);
            (void)cdp_format_double(dbuf, sizeof(dbuf), 17, d);
            cdp_sb_key(sb, "description", &first);
            cdp_sb_json_cstr(sb, dbuf);
        }
        cdp_sb_putc(sb, '}');
        return sb->err ? -1 : 0;
    }
    if (JS_IsString(val)) {
        cdp_sb_puts(sb, "{\"type\":\"string\",\"value\":");
        (void)cdp_sb_json_js_str(sb, ctx, val);
        cdp_sb_putc(sb, '}');
        return sb->err ? -1 : 0;
    }
    if (JS_IsBigInt(val)) {
        JSValue str_v = JS_ToString(ctx, val);
        const char *cs = NULL;
        CdpStrBuf big_s;
        if (JS_IsException(str_v)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        } else {
            cs = JS_ToCString(ctx, str_v);
            if (!cs) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
            }
        }
        cdp_sb_init(&big_s);
        cdp_sb_puts(&big_s, cs ? cs : "0");
        cdp_sb_putc(&big_s, 'n');
        if (cs)
            JS_FreeCString(ctx, cs);
        if (!JS_IsException(str_v))
            JS_FreeValue(ctx, str_v);
        cdp_sb_putc(sb, '{');
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "bigint");
        cdp_sb_key(sb, "unserializableValue", &first);
        cdp_sb_json_str(sb, big_s.data, big_s.len);
        cdp_sb_key(sb, "description", &first);
        cdp_sb_json_str(sb, big_s.data, big_s.len);
        cdp_sb_putc(sb, '}');
        cdp_sb_free(&big_s);
        return sb->err ? -1 : 0;
    }
    if (JS_IsSymbol(val)) {
        JSValue str_v = JS_ToString(ctx, val);
        char oid[32];
        cdp_sb_putc(sb, '{');
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "symbol");
        cdp_sb_key(sb, "description", &first);
        if (!JS_IsException(str_v)) {
            (void)cdp_sb_json_js_str(sb, ctx, str_v);
            JS_FreeValue(ctx, str_v);
        } else {
            JSValue e = JS_GetException(ctx);
            JS_FreeValue(ctx, e);
            cdp_sb_json_cstr(sb, "Symbol()");
        }
        if (s && cdp_handle_create(s, ctx, val, group, oid, sizeof(oid)) == 0) {
            cdp_sb_key(sb, "objectId", &first);
            cdp_sb_json_cstr(sb, oid);
        }
        cdp_sb_putc(sb, '}');
        return sb->err ? -1 : 0;
    }

    /* Object or Function */
    if (return_by_value) {
        const void *visited[CDP_BY_VALUE_MAX_DEPTH];
        CdpStrBuf val_sb;
        cdp_sb_init(&val_sb);
        if (cdp_write_by_value_rec(&val_sb, ctx, val, visited, 0) < 0) {
            cdp_sb_free(&val_sb);
            return -1;
        }
        cdp_sb_putc(sb, '{');
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, "object");
        cdp_sb_key(sb, "value", &first);
        cdp_sb_put(sb, val_sb.data, val_sb.len);
        cdp_sb_putc(sb, '}');
        cdp_sb_free(&val_sb);
        return sb->err ? -1 : 0;
    }

    {
        int is_proxy = JS_IsProxy(val) ? 1 : 0;
        int is_func = 0;
        const char *subtype = cdp_get_object_subtype(val);
        char cls[64];
        char desc[256];
        char oid[32];

        if (is_proxy) {
            int is_revoked = 0;
            JSValue target = JS_UNDEFINED;
            JSValue handler = JS_UNDEFINED;
            if (QJS_DebugGetProxyInfo(ctx, val, &target, &handler, &is_revoked) == 0) {
                if (!is_revoked && !JS_IsProxy(target) && JS_IsFunction(ctx, target))
                    is_func = 1;
                JS_FreeValue(ctx, target);
                JS_FreeValue(ctx, handler);
            }
        } else {
            is_func = JS_IsFunction(ctx, val) ? 1 : 0;
        }

        cdp_get_object_class_name(ctx, val, cls, sizeof(cls));
        cdp_build_object_description(ctx, val, cls, desc, sizeof(desc));

        cdp_sb_putc(sb, '{');
        cdp_sb_key(sb, "type", &first);
        cdp_sb_json_cstr(sb, is_func ? "function" : "object");
        if (subtype) {
            cdp_sb_key(sb, "subtype", &first);
            cdp_sb_json_cstr(sb, subtype);
        }
        cdp_sb_key(sb, "className", &first);
        cdp_sb_json_cstr(sb, cls);
        cdp_sb_key(sb, "description", &first);
        cdp_sb_json_cstr(sb, desc);
        if (s && cdp_handle_create(s, ctx, val, group, oid, sizeof(oid)) == 0) {
            cdp_sb_key(sb, "objectId", &first);
            cdp_sb_json_cstr(sb, oid);
        }
        if (generate_preview) {
            cdp_sb_key(sb, "preview", &first);
            cdp_write_object_preview(sb, ctx, val, subtype, desc);
        }
        cdp_sb_putc(sb, '}');
    }
    return sb->err ? -1 : 0;
}

/* --- CallArgument Parser (used by callFunctionOn & setVariableValue) --- */

static int cdp_is_valid_bigint_digits(const char *s, size_t len)
{
    size_t i = 0;
    if (len == 0)
        return 0;
    if (s[i] == '+' || s[i] == '-') {
        i++;
        if (i >= len)
            return 0;
    }
    if (i + 2u <= len && s[i] == '0' &&
        (s[i + 1u] == 'x' || s[i + 1u] == 'X' || s[i + 1u] == 'o' || s[i + 1u] == 'O' ||
         s[i + 1u] == 'b' || s[i + 1u] == 'B')) {
        char base = s[i + 1u];
        i += 2u;
        if (i >= len)
            return 0;
        for (; i < len; i++) {
            char c = s[i];
            if (base == 'x' || base == 'X') {
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                    return 0;
            } else if (base == 'o' || base == 'O') {
                if (c < '0' || c > '7')
                    return 0;
            } else {
                if (c != '0' && c != '1')
                    return 0;
            }
        }
        return 1;
    }
    for (; i < len; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
    }
    return 1;
}

int cdp_parse_call_argument(QJSCdpSession *s, JSContext *ctx, const CdpJsonVal *arg_obj,
                            JSValue *out_val)
{
    const CdpJsonVal *v;
    const char *sval;

    *out_val = JS_UNDEFINED;
    if (!arg_obj || arg_obj->type != CDP_JSON_OBJECT)
        return 0;

    sval = cdp_json_get_str(arg_obj, "objectId", NULL);
    if (sval) {
        CdpHandleEntry *e = cdp_handle_find(s, sval);
        if (!e)
            return -1;
        *out_val = JS_DupValue(ctx, e->val);
        return 0;
    }

    sval = cdp_json_get_str(arg_obj, "unserializableValue", NULL);
    if (sval) {
        if (strcmp(sval, "NaN") == 0) {
            *out_val = JS_NewFloat64(ctx, NAN);
            return 0;
        }
        if (strcmp(sval, "Infinity") == 0) {
            *out_val = JS_NewFloat64(ctx, INFINITY);
            return 0;
        }
        if (strcmp(sval, "-Infinity") == 0) {
            *out_val = JS_NewFloat64(ctx, -INFINITY);
            return 0;
        }
        if (strcmp(sval, "-0") == 0) {
            *out_val = JS_NewFloat64(ctx, -0.0);
            return 0;
        }
        if (strcmp(sval, "undefined") == 0) {
            *out_val = JS_UNDEFINED;
            return 0;
        }
        /* BigInt literal like "12345n" or "-0xffn" (strictly parsed without eval). */
        {
            size_t slen = strlen(sval);
            if (slen > 1u && sval[slen - 1u] == 'n' &&
                cdp_is_valid_bigint_digits(sval, slen - 1u)) {
                JSValue bi = QJS_DebugParseBigInt(ctx, sval, slen - 1u);
                if (!JS_IsException(bi)) {
                    *out_val = bi;
                    return 0;
                }
            }
        }
        return -1;
    }

    v = cdp_json_obj_get(arg_obj, "value");
    if (v) {
        *out_val = cdp_json_val_to_js(ctx, v);
        if (JS_IsException(*out_val)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            *out_val = JS_UNDEFINED;
            return -1;
        }
        return 0;
    }

    *out_val = JS_UNDEFINED;
    return 0;
}

/* --- Runtime.getProperties --- */

static int cdp_atom_list_contains(const JSAtom *seen, uint32_t seen_len, JSAtom a)
{
    uint32_t i;
    for (i = 0; i < seen_len; i++) {
        if (seen[i] == a)
            return 1;
    }
    return 0;
}

/* Build a side-effect-free plain snapshot Array of Map ({key,value}) or Set ({value}) entries. */
static JSValue cdp_build_collection_entries_array(JSContext *ctx, JSValueConst col_obj)
{
    int is_map = JS_IsMap(col_obj) ? 1 : 0;
    uint32_t count = 0, total = 0, i;
    QJSDebugCollectionEntry *entries = NULL;
    JSValue arr;

    if (QJS_DebugGetCollectionEntries(ctx, col_obj, NULL, 0, NULL, &total) < 0)
        return JS_UNDEFINED;

    arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) {
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
        return JS_UNDEFINED;
    }
    if (total == 0)
        return arr;

    if (total > CDP_COLLECTION_SNAPSHOT_MAX)
        total = CDP_COLLECTION_SNAPSHOT_MAX;
    entries = (QJSDebugCollectionEntry *)malloc(total * sizeof(*entries));
    if (!entries) {
        JS_FreeValue(ctx, arr);
        return JS_UNDEFINED;
    }
    if (QJS_DebugGetCollectionEntries(ctx, col_obj, entries, total, &count, NULL) < 0) {
        free(entries);
        JS_FreeValue(ctx, arr);
        return JS_UNDEFINED;
    }

    for (i = 0; i < count; i++) {
        JSValue entry_obj = JS_NewObjectProto(ctx, JS_NULL);
        if (JS_IsException(entry_obj)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            JS_FreeValue(ctx, entries[i].key);
            JS_FreeValue(ctx, entries[i].value);
            continue;
        }
        if (is_map) {
            if (JS_DefinePropertyValueStr(ctx, entry_obj, "key", entries[i].key, JS_PROP_C_W_E) <
                0) {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
                JS_FreeValue(ctx, entries[i].value);
                JS_FreeValue(ctx, entry_obj);
                continue;
            }
        } else {
            JS_FreeValue(ctx, entries[i].key);
        }
        if (JS_DefinePropertyValueStr(ctx, entry_obj, "value", entries[i].value, JS_PROP_C_W_E) <
            0) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            JS_FreeValue(ctx, entry_obj);
            continue;
        }
        if (JS_DefinePropertyValueUint32(ctx, arr, i, entry_obj, JS_PROP_C_W_E) < 0) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        }
    }
    free(entries);
    return arr;
}

int cdp_build_get_properties_result(CdpStrBuf *sb, QJSCdpSession *s, const CdpJsonVal *params,
                                    char *err_buf, size_t err_cap)
{
    const char *object_id = cdp_json_get_str(params, "objectId", NULL);
    int own_only = cdp_json_get_bool(params, "ownProperties", 0);
    int accessor_only = cdp_json_get_bool(params, "accessorPropertiesOnly", 0);
    int gen_preview = cdp_json_get_bool(params, "generatePreview", 0);
    CdpHandleEntry *entry;
    JSContext *ctx;
    JSValue obj;
    char *group_copy = NULL;
    int first_top = 1;

    if (!object_id) {
        snprintf(err_buf, err_cap, "Missing objectId");
        return -1;
    }
    entry = cdp_handle_find(s, object_id);
    if (!entry) {
        snprintf(err_buf, err_cap, "Could not find object with given id");
        return -1;
    }
    ctx = entry->ctx;
    obj = JS_DupValue(ctx, entry->val);
    if (entry->group)
        group_copy = cdp_strdup(entry->group);

    cdp_sb_putc(sb, '{');

    /* Proxy: inspect strictly via QJS_DebugGetProxyInfo (ZERO trap invocations!). */
    if (JS_IsProxy(obj)) {
        JSValue target = JS_UNDEFINED;
        JSValue handler = JS_UNDEFINED;
        int is_revoked = 0;
        (void)QJS_DebugGetProxyInfo(ctx, obj, &target, &handler, &is_revoked);

        cdp_sb_key(sb, "result", &first_top);
        cdp_sb_puts(sb, "[]");
        cdp_sb_key(sb, "internalProperties", &first_top);
        cdp_sb_puts(sb, "[{\"name\":\"[[Handler]]\",\"value\":");
        (void)cdp_write_remote_object(sb, s, ctx, handler, group_copy, 0, gen_preview);
        cdp_sb_puts(sb, "},{\"name\":\"[[Target]]\",\"value\":");
        (void)cdp_write_remote_object(sb, s, ctx, target, group_copy, 0, gen_preview);
        cdp_sb_puts(sb, "},{\"name\":\"[[IsRevoked]]\",\"value\":{\"type\":\"boolean\",\"value\":");
        cdp_sb_puts(sb, is_revoked ? "true" : "false");
        cdp_sb_puts(sb, "}}]");
        cdp_sb_putc(sb, '}');

        JS_FreeValue(ctx, target);
        JS_FreeValue(ctx, handler);
        JS_FreeValue(ctx, obj);
        free(group_copy);
        return sb->err ? -1 : 0;
    }

    /* Non-Proxy: enumerate own (+ optional prototype chain) descriptors without calling getters. */
    cdp_sb_key(sb, "result", &first_top);
    cdp_sb_putc(sb, '[');
    if (JS_IsObject(obj)) {
        JSValue cur = JS_DupValue(ctx, obj);
        JSAtom *seen = NULL;
        uint32_t seen_len = 0, seen_cap = 0;
        int depth = 0;
        int first_prop = 1;

        while (JS_IsObject(cur) && !JS_IsProxy(cur) && depth < 16) {
            JSPropertyEnum *tab = NULL;
            uint32_t len = 0, i;
            int is_own = (depth == 0);
            if (JS_GetOwnPropertyNames(ctx, &tab, &len, cur,
                                       JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) == 0) {
                for (i = 0; i < len; i++) {
                    JSAtom atom = tab[i].atom;
                    JSPropertyDescriptor desc;
                    int has;
                    int is_getset;
                    JSValue key_val;
                    int is_sym;

                    if (cdp_atom_list_contains(seen, seen_len, atom))
                        continue;
                    memset(&desc, 0, sizeof(desc));
                    has = JS_GetOwnProperty(ctx, &desc, cur, atom);
                    if (has <= 0) {
                        if (has < 0) {
                            JSValue exc = JS_GetException(ctx);
                            JS_FreeValue(ctx, exc);
                        }
                        continue;
                    }

                    /* Record atom before accessorPropertiesOnly filtering so closer own/proto
                     * data properties shadow inherited prototype accessors of the same name. */
                    if (seen_len == seen_cap && seen_cap <= UINT32_MAX / 2u) {
                        uint32_t ncap = seen_cap ? seen_cap * 2u : 32u;
                        JSAtom *ns = (JSAtom *)realloc(seen, (size_t)ncap * sizeof(*ns));
                        if (ns) {
                            seen = ns;
                            seen_cap = ncap;
                        }
                    }
                    if (seen_len < seen_cap)
                        seen[seen_len++] = JS_DupAtom(ctx, atom);

                    is_getset = (desc.flags & JS_PROP_GETSET) != 0;
                    if (accessor_only && !is_getset) {
                        JS_FreeValue(ctx, desc.value);
                        continue;
                    }

                    key_val = JS_AtomToValue(ctx, atom);
                    is_sym = JS_IsSymbol(key_val);

                    if (!first_prop)
                        cdp_sb_putc(sb, ',');
                    first_prop = 0;
                    {
                        int pf = 1;
                        cdp_sb_putc(sb, '{');
                        cdp_sb_key(sb, "name", &pf);
                        if (is_sym) {
                            JSValue sym_s = JS_ToString(ctx, key_val);
                            (void)cdp_sb_json_js_str(sb, ctx, sym_s);
                            JS_FreeValue(ctx, sym_s);
                        } else {
                            (void)cdp_sb_json_js_str(sb, ctx, key_val);
                        }
                        if (is_getset) {
                            if (!JS_IsUndefined(desc.getter)) {
                                cdp_sb_key(sb, "get", &pf);
                                (void)cdp_write_remote_object(sb, s, ctx, desc.getter, group_copy,
                                                              0, 0);
                            }
                            if (!JS_IsUndefined(desc.setter)) {
                                cdp_sb_key(sb, "set", &pf);
                                (void)cdp_write_remote_object(sb, s, ctx, desc.setter, group_copy,
                                                              0, 0);
                            }
                            JS_FreeValue(ctx, desc.getter);
                            JS_FreeValue(ctx, desc.setter);
                        } else {
                            cdp_sb_key(sb, "value", &pf);
                            (void)cdp_write_remote_object(sb, s, ctx, desc.value, group_copy, 0,
                                                          gen_preview);
                            cdp_sb_key(sb, "writable", &pf);
                            cdp_sb_puts(sb, (desc.flags & JS_PROP_WRITABLE) ? "true" : "false");
                            JS_FreeValue(ctx, desc.value);
                        }
                        cdp_sb_key(sb, "configurable", &pf);
                        cdp_sb_puts(sb, (desc.flags & JS_PROP_CONFIGURABLE) ? "true" : "false");
                        cdp_sb_key(sb, "enumerable", &pf);
                        cdp_sb_puts(sb, (desc.flags & JS_PROP_ENUMERABLE) ? "true" : "false");
                        cdp_sb_key(sb, "isOwn", &pf);
                        cdp_sb_puts(sb, is_own ? "true" : "false");
                        if (is_sym) {
                            cdp_sb_key(sb, "symbol", &pf);
                            (void)cdp_write_remote_object(sb, s, ctx, key_val, group_copy, 0, 0);
                        }
                        cdp_sb_putc(sb, '}');
                    }
                    JS_FreeValue(ctx, key_val);
                }
                JS_FreePropertyEnum(ctx, tab, len);
            }
            if (own_only)
                break;
            {
                JSValue next = JS_GetPrototype(ctx, cur);
                JS_FreeValue(ctx, cur);
                if (JS_IsException(next)) {
                    JSValue exc = JS_GetException(ctx);
                    JS_FreeValue(ctx, exc);
                    cur = JS_NULL;
                    break;
                }
                cur = next;
                depth++;
            }
        }
        JS_FreeValue(ctx, cur);
        {
            uint32_t k;
            for (k = 0; k < seen_len; k++)
                JS_FreeAtom(ctx, seen[k]);
            free(seen);
        }
    }
    cdp_sb_putc(sb, ']');

    /* Internal properties: [[Prototype]], Promise state/result (pending-guarded), Map/Set [[Entries]]. */
    if (JS_IsObject(obj)) {
        int first_ip = 1;
        cdp_sb_key(sb, "internalProperties", &first_top);
        cdp_sb_putc(sb, '[');

        /* [[Prototype]] */
        {
            JSValue proto = JS_GetPrototype(ctx, obj);
            if (!JS_IsException(proto)) {
                if (!first_ip)
                    cdp_sb_putc(sb, ',');
                first_ip = 0;
                cdp_sb_puts(sb, "{\"name\":\"[[Prototype]]\",\"value\":");
                (void)cdp_write_remote_object(sb, s, ctx, proto, group_copy, 0, 0);
                cdp_sb_putc(sb, '}');
                JS_FreeValue(ctx, proto);
            } else {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
            }
        }

        /* Promise: NEVER call JS_PromiseResult when state == JS_PROMISE_PENDING! */
        if (JS_IsPromise(obj)) {
            JSPromiseStateEnum st = JS_PromiseState(ctx, obj);
            const char *st_str = (st == JS_PROMISE_FULFILLED)  ? "fulfilled"
                                 : (st == JS_PROMISE_REJECTED) ? "rejected"
                                                               : "pending";
            if (!first_ip)
                cdp_sb_putc(sb, ',');
            first_ip = 0;
            cdp_sb_puts(sb,
                        "{\"name\":\"[[PromiseState]]\",\"value\":{\"type\":\"string\",\"value\":");
            cdp_sb_json_cstr(sb, st_str);
            cdp_sb_puts(sb, "}}");

            cdp_sb_puts(sb, ",{\"name\":\"[[PromiseResult]]\",\"value\":");
            if (st != JS_PROMISE_PENDING) {
                JSValue pr = JS_PromiseResult(ctx, obj);
                (void)cdp_write_remote_object(sb, s, ctx, pr, group_copy, 0, gen_preview);
                JS_FreeValue(ctx, pr);
            } else {
                cdp_sb_puts(sb, "{\"type\":\"undefined\"}");
            }
            cdp_sb_putc(sb, '}');
        }

        /* Map / Set: read-only [[Entries]] via Layer 1 QJS_DebugGetCollectionEntries. */
        if (JS_IsMap(obj) || JS_IsSet(obj)) {
            JSValue entries_arr = cdp_build_collection_entries_array(ctx, obj);
            if (!JS_IsUndefined(entries_arr)) {
                if (!first_ip)
                    cdp_sb_putc(sb, ',');
                first_ip = 0;
                cdp_sb_puts(sb, "{\"name\":\"[[Entries]]\",\"value\":");
                (void)cdp_write_remote_object(sb, s, ctx, entries_arr, group_copy, 0, 1);
                cdp_sb_putc(sb, '}');
                JS_FreeValue(ctx, entries_arr);
            }
        }

        cdp_sb_putc(sb, ']');
    }

    cdp_sb_putc(sb, '}');
    JS_FreeValue(ctx, obj);
    free(group_copy);
    return sb->err ? -1 : 0;
}

/* --- StackTrace & exceptionDetails --- */

void cdp_write_async_stack_trace(CdpStrBuf *sb, QJSCdpSession *s, uint64_t async_id,
                                 uint32_t max_depth)
{
    uint32_t i;
    const CdpAsyncEntry *e = NULL;
    int first = 1;

    if (!s || async_id == 0 || max_depth == 0)
        return;

    for (i = 0; i < CDP_ASYNC_RING_CAP; i++) {
        if (s->async_ring[i].async_id == async_id) {
            e = &s->async_ring[i];
            break;
        }
    }
    if (!e)
        return;

    cdp_sb_putc(sb, '{');
    cdp_sb_key(sb, "description", &first);
    cdp_sb_json_cstr(sb, e->description ? e->description : "Promise.then");
    cdp_sb_key(sb, "callFrames", &first);
    cdp_sb_putc(sb, '[');
    for (i = 0; i < e->frame_count; i++) {
        char sid_buf[24];
        int ff = 1;
        if (i > 0)
            cdp_sb_putc(sb, ',');
        cdp_sb_putc(sb, '{');
        cdp_sb_key(sb, "functionName", &ff);
        cdp_sb_json_cstr(sb, e->frames[i].function_name ? e->frames[i].function_name : "");
        cdp_sb_key(sb, "scriptId", &ff);
        snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, e->frames[i].script_id);
        cdp_sb_json_cstr(sb, sid_buf);
        cdp_sb_key(sb, "url", &ff);
        cdp_sb_json_cstr(sb, e->frames[i].url ? e->frames[i].url : "");
        cdp_sb_key(sb, "lineNumber", &ff);
        cdp_sb_put_i64(sb, e->frames[i].line);
        cdp_sb_key(sb, "columnNumber", &ff);
        cdp_sb_put_i64(sb, e->frames[i].col);
        cdp_sb_putc(sb, '}');
    }
    cdp_sb_putc(sb, ']');

    if (e->parent_async_id != 0 && max_depth > 1) {
        /* Verify parent still exists in ring before emitting "parent" key. */
        uint32_t j;
        int has_parent = 0;
        for (j = 0; j < CDP_ASYNC_RING_CAP; j++) {
            if (s->async_ring[j].async_id == e->parent_async_id) {
                has_parent = 1;
                break;
            }
        }
        if (has_parent) {
            cdp_sb_key(sb, "parent", &first);
            cdp_write_async_stack_trace(sb, s, e->parent_async_id, max_depth - 1);
        }
    }
    cdp_sb_putc(sb, '}');
}

void cdp_write_stack_trace_current(CdpStrBuf *sb, QJSCdpSession *s, int skip_native_top)
{
    uint32_t depth = 0;
    uint32_t i;
    int first_top = 1;
    int first_frame = 1;

    cdp_sb_putc(sb, '{');
    cdp_sb_key(sb, "callFrames", &first_top);
    cdp_sb_putc(sb, '[');
    if (s && s->attached) {
        depth = QJS_DebugGetStackDepth(s->rt);
        for (i = 0; i < depth; i++) {
            QJSDebugFrameInfo fi;
            QJSDebugScriptInfo si;
            const char *url = "";
            char sid_buf[24];
            int ff = 1;

            if (QJS_DebugGetFrameInfo(s->rt, i, &fi) < 0)
                continue;
            if (skip_native_top && i == 0 && !fi.is_bytecode)
                continue;
            if (fi.script_id != 0 && QJS_DebugGetScriptInfo(s->rt, fi.script_id, &si) == 0)
                url = si.url ? si.url : "";

            if (!first_frame)
                cdp_sb_putc(sb, ',');
            first_frame = 0;
            cdp_sb_putc(sb, '{');
            cdp_sb_key(sb, "functionName", &ff);
            cdp_sb_json_cstr(sb, fi.function_name ? fi.function_name : "");
            cdp_sb_key(sb, "scriptId", &ff);
            snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, fi.script_id);
            cdp_sb_json_cstr(sb, sid_buf);
            cdp_sb_key(sb, "url", &ff);
            cdp_sb_json_cstr(sb, url);
            cdp_sb_key(sb, "lineNumber", &ff);
            cdp_sb_put_i64(sb, fi.line > 0 ? fi.line - 1 : 0);
            cdp_sb_key(sb, "columnNumber", &ff);
            cdp_sb_put_i64(sb, fi.col > 0 ? fi.col - 1 : 0);
            cdp_sb_putc(sb, '}');
        }
    }
    cdp_sb_putc(sb, ']');

    if (s && s->async_stack_depth > 0 && s->active_async_depth > 0) {
        uint64_t aid = s->active_async_stack[s->active_async_depth - 1];
        if (aid != 0) {
            uint32_t j;
            for (j = 0; j < CDP_ASYNC_RING_CAP; j++) {
                if (s->async_ring[j].async_id == aid) {
                    cdp_sb_key(sb, "parent", &first_top);
                    cdp_write_async_stack_trace(sb, s, aid, s->async_stack_depth);
                    break;
                }
            }
        }
    }
    cdp_sb_putc(sb, '}');
}

void cdp_write_exception_details(CdpStrBuf *sb, QJSCdpSession *s, JSContext *ctx, JSValueConst exc,
                                 const char *text_prefix, const QJSDebugLocation *opt_loc)
{
    int first = 1;
    int line_num = 0;
    int col_num = 0;
    uint32_t script_id = 0;
    const char *url = NULL;
    char text_buf[256];

    text_buf[0] = '\0';
    if (JS_IsError(exc)) {
        char cls[64];
        char desc[200];
        cdp_get_object_class_name(ctx, exc, cls, sizeof(cls));
        cdp_build_object_description(ctx, exc, cls, desc, sizeof(desc));
        snprintf(text_buf, sizeof(text_buf), "%s %s", text_prefix ? text_prefix : "Uncaught", desc);
    } else {
        snprintf(text_buf, sizeof(text_buf), "%s", text_prefix ? text_prefix : "Uncaught");
    }

    if (opt_loc && opt_loc->line > 0) {
        script_id = opt_loc->script_id;
        line_num = opt_loc->line - 1;
        col_num = opt_loc->col > 0 ? opt_loc->col - 1 : 0;
    } else if (JS_IsError(exc)) {
        JSValue lv = JS_UNDEFINED;
        JSValue cv = JS_UNDEFINED;
        if (cdp_get_own_data_prop(ctx, exc, "lineNumber", &lv)) {
            int32_t ln = 0;
            if (JS_ToInt32(ctx, &ln, lv) == 0 && ln > 0)
                line_num = ln - 1;
            JS_FreeValue(ctx, lv);
        }
        if (cdp_get_own_data_prop(ctx, exc, "columnNumber", &cv)) {
            int32_t cn = 0;
            if (JS_ToInt32(ctx, &cn, cv) == 0 && cn > 0)
                col_num = cn - 1;
            JS_FreeValue(ctx, cv);
        }
    }
    if (script_id != 0 && s && s->attached) {
        QJSDebugScriptInfo si;
        if (QJS_DebugGetScriptInfo(s->rt, script_id, &si) == 0)
            url = si.url;
    }

    cdp_sb_putc(sb, '{');
    cdp_sb_key(sb, "exceptionId", &first);
    cdp_sb_put_u64(sb, s ? ++s->next_exception_id : 1u);
    cdp_sb_key(sb, "text", &first);
    cdp_sb_json_cstr(sb, text_buf);
    cdp_sb_key(sb, "lineNumber", &first);
    cdp_sb_put_i64(sb, line_num);
    cdp_sb_key(sb, "columnNumber", &first);
    cdp_sb_put_i64(sb, col_num);
    if (script_id != 0) {
        char sid_buf[24];
        snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, script_id);
        cdp_sb_key(sb, "scriptId", &first);
        cdp_sb_json_cstr(sb, sid_buf);
    }
    if (url && url[0]) {
        cdp_sb_key(sb, "url", &first);
        cdp_sb_json_cstr(sb, url);
    }
    cdp_sb_key(sb, "executionContextId", &first);
    cdp_sb_put_u64(sb, s ? cdp_find_context_id(s, ctx) : 1u);
    cdp_sb_key(sb, "exception", &first);
    (void)cdp_write_remote_object(sb, s, ctx, exc, "console", 0, 0);
    if (s && s->attached) {
        cdp_sb_key(sb, "stackTrace", &first);
        cdp_write_stack_trace_current(sb, s, 0);
    }
    cdp_sb_putc(sb, '}');
}

void cdp_format_console_arg_text(CdpStrBuf *sb, JSContext *ctx, JSValueConst val)
{
    if (!sb || !ctx)
        return;
    if (JS_IsUndefined(val)) {
        cdp_sb_puts(sb, "undefined");
    } else if (JS_IsNull(val)) {
        cdp_sb_puts(sb, "null");
    } else if (JS_IsBool(val)) {
        cdp_sb_puts(sb, JS_ToBool(ctx, val) ? "true" : "false");
    } else if (JS_IsNumber(val)) {
        double d = 0.0;
        char nbuf[64];
        (void)JS_ToFloat64(ctx, &d, val);
        if (isnan(d))
            snprintf(nbuf, sizeof(nbuf), "NaN");
        else if (isinf(d))
            snprintf(nbuf, sizeof(nbuf), "%s", d < 0 ? "-Infinity" : "Infinity");
        else if (d == 0.0 && signbit(d))
            snprintf(nbuf, sizeof(nbuf), "-0");
        else
            (void)cdp_format_double(nbuf, sizeof(nbuf), 15, d);
        cdp_sb_puts(sb, nbuf);
    } else if (JS_IsString(val)) {
        size_t slen = 0;
        const char *cs = JS_ToCStringLen(ctx, &slen, val);
        if (cs) {
            cdp_sb_put(sb, cs, slen);
            JS_FreeCString(ctx, cs);
        } else {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        }
    } else if (JS_IsBigInt(val)) {
        JSValue bs = JS_ToString(ctx, val);
        if (JS_IsException(bs)) {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            cdp_sb_puts(sb, "0n");
        } else {
            size_t blen = 0;
            const char *cs = JS_ToCStringLen(ctx, &blen, bs);
            if (cs) {
                cdp_sb_put(sb, cs, blen);
                cdp_sb_putc(sb, 'n');
                JS_FreeCString(ctx, cs);
            } else {
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
                cdp_sb_puts(sb, "0n");
            }
            JS_FreeValue(ctx, bs);
        }
    } else if (JS_IsSymbol(val)) {
        cdp_sb_puts(sb, "Symbol()");
    } else if (JS_IsObject(val)) {
        char cls[64];
        char desc[128];
        cdp_get_object_class_name(ctx, val, cls, sizeof(cls));
        cdp_build_object_description(ctx, val, cls, desc, sizeof(desc));
        cdp_sb_puts(sb, desc);
    }
}
