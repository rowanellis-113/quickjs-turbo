/* Bounded native JSON paths. MIT. Private types/helpers are generated from
 * the selected upstream source. Caches own references for one parse only. */
#include "qjs-json-simd.h"
#include <stdatomic.h>
#ifdef _MSC_VER
/* @QJS_MSC_INTRIN@ */
#define JSON_CODE __declspec(code_seg(".qjs$zzjson")) __declspec(noinline)
#define JSON_INLINE static __forceinline
#else
#define JSON_CODE __attribute__((section(".qjsjson"), noipa))
#define JSON_INLINE static inline __attribute__((always_inline))
#endif
enum {
    JSON_NO_NUMBER = 1,
    JSON_NO_BUILD = 2,
    JSON_NO_CACHE = 4,
    JSON_NO_STRINGIFY = 8,
    JSON_NO_DIRECT = 16,
    JSON_NO_SIMD = 32,
    JSON_NO_CALLBACK = 64
};
#ifdef _MSC_VER
/* The generator appends this byte to the retained register control section.
 * It never introduces an earlier CPP data contribution into that group. */
extern _Atomic unsigned char JS_FrameJSONControl;
/* Generated native leaf helpers implement an indivisible byte read and locked
 * CAS. Their owned late code/unwind entries avoid adding volatile metadata
 * before the inherited dispatch table or retaining unused CRT COMDAT copies. */
extern unsigned char JS_FrameJSONLoad8(const unsigned char *);
extern _Bool JS_FrameJSONCAS8(unsigned char *, unsigned char *, unsigned char);
#define FRAME_JSON_CONTROL (&JS_FrameJSONControl)
#else
_Atomic unsigned char JS_FrameJSONControl __attribute__((section(".qjscbmt$zzjson")));
JSON_INLINE _Atomic unsigned char *frame_json_control_slot(void)
{
    _Atomic unsigned char *p;
    QJS_CONTROL_SLOT_ADDR(p, JS_FrameJSONControl);
    return p;
}
#define FRAME_JSON_CONTROL (frame_json_control_slot())
#endif
#ifdef _MSC_VER
JSON_INLINE unsigned frame_json_mode(void)
{
    _Atomic unsigned char *control = FRAME_JSON_CONTROL;
    unsigned char state;
    const char *s;
    unsigned result = 0;
#ifdef _MSC_VER
    state = JS_FrameJSONLoad8((const unsigned char *)control);
#else
    state = atomic_load_explicit(control, memory_order_relaxed);
#endif
    if (state)
        return state - 1;
    s = getenv("QJS_JSON_MODE");
    if (s)
        while (*s >= '0' && *s <= '9' && result < 64)
            result = result * 10 + (unsigned)(*s++ - '0');
    result &= 63;
#ifdef _MSC_VER
    {
        unsigned char expected = 0;
        if (!JS_FrameJSONCAS8((unsigned char *)control, &expected, (unsigned char)(result + 1)))
            return expected - 1;
    }
#else
    {
        unsigned char expected = 0;
        if (!atomic_compare_exchange_strong_explicit(control, &expected,
                                                     (unsigned char)(result + 1),
                                                     memory_order_relaxed, memory_order_relaxed))
            return expected - 1;
    }
#endif
    return result;
}
#else
JSON_INLINE unsigned frame_json_mode(void)
{
    _Atomic unsigned char *control = FRAME_JSON_CONTROL;
    unsigned char state;
    const char *s;
    unsigned result = 0;
#ifdef _MSC_VER
    state = JS_FrameJSONLoad8((const unsigned char *)control);
#else
    state = atomic_load_explicit(control, memory_order_relaxed);
#endif
    if (state)
        return state - 1;
    s = getenv("QJS_JSON_MODE");
    if (s)
        while (*s >= '0' && *s <= '9' && result < 128)
            result = result * 10 + (unsigned)(*s++ - '0');
    result &= 127;
#ifdef _MSC_VER
    {
        unsigned char expected = 0;
        if (!JS_FrameJSONCAS8((unsigned char *)control, &expected, (unsigned char)(result + 1)))
            return expected - 1;
    }
#else
    {
        unsigned char expected = 0;
        if (!atomic_compare_exchange_strong_explicit(control, &expected,
                                                     (unsigned char)(result + 1),
                                                     memory_order_relaxed, memory_order_relaxed))
            return expected - 1;
    }
#endif
    return result;
}
#endif

typedef struct FrameJSONText {
    const uint8_t *p8;
    const uint16_t *p16;
    size_t length, pos;
    unsigned wide;
} FrameJSONText;
typedef struct FrameJSONName {
    size_t start;
    unsigned len, hash;
    JSAtom atom;
} FrameJSONName;
typedef struct FrameJSONString {
    size_t start;
    unsigned len, hash;
    JSValue value;
} FrameJSONString;
typedef struct FrameJSONTransition {
    JSShape *from, *to;
    JSAtom atom;
} FrameJSONTransition;
typedef struct FrameJSONParser {
    JSContext *ctx;
    FrameJSONText text;
    unsigned mode, depth, error, names_used, strings_used, transitions_used;
    FrameJSONName names[16];
    FrameJSONString strings[16];
    FrameJSONTransition transitions[16];
} FrameJSONParser;
/* error=1 means unsupported/invalid: release all partial values and use the
 * original parser for its diagnostics. error=2 preserves an allocation error. */
JSON_INLINE unsigned frame_json_char(FrameJSONText *t, size_t i)
{
    return i < t->length ? (t->wide ? t->p16[i] : t->p8[i]) : UINT_MAX;
}
JSON_INLINE void frame_json_space(FrameJSONText *t)
{
    unsigned c;
    while ((c = frame_json_char(t, t->pos)) == ' ' || c == '\t' || c == '\n' || c == '\r')
        t->pos++;
}
JSON_INLINE unsigned frame_json_first_lane(unsigned mask)
{
    /* Only called for a nonzero mask from a fully bounded SSE2 load. */
#ifdef _MSC_VER
    unsigned long lane;
    _BitScanForward(&lane, mask);
    return (unsigned)lane;
#else
    return (unsigned)__builtin_ctz(mask);
#endif
}
/* Internal eight-bit parser strings are Latin-1. Unsigned saturation
 * rejects controls without rejecting high bytes. Each vector load is bounded;
 * JS_ParseJSON keeps its existing UTF-8 guard before reaching this path. */
JSON_INLINE size_t frame_json_scan8(const uint8_t *p, size_t n, unsigned simd)
{
    size_t i = 0;
    if (simd) {
        qjs_vec128_t q = qjs_vec_set1_epi8('"'), b = qjs_vec_set1_epi8('\\'),
                     limit = qjs_vec_set1_epi8(0x1f), zero = qjs_vec_setzero_si128();
        while (n - i >= 16) {
            qjs_vec128_t v = qjs_vec_loadu_si128((const qjs_vec128_t *)(p + i));
            qjs_vec128_t bad = qjs_vec_or_si128(
                qjs_vec_or_si128(qjs_vec_cmpeq_epi8(v, q), qjs_vec_cmpeq_epi8(v, b)),
                qjs_vec_cmpeq_epi8(qjs_vec_subs_epu8(v, limit), zero));
            unsigned mask = (unsigned)qjs_vec_movemask_epi8(bad);
            if (mask)
                return i + frame_json_first_lane(mask);
            i += 16;
        }
    }
    while (i < n && p[i] >= 0x20 && p[i] != '"' && p[i] != '\\')
        i++;
    return i;
}
JSON_INLINE size_t frame_json_scan16(const uint16_t *p, size_t n, unsigned simd, unsigned quote)
{
    size_t i = 0;
    if (simd) {
        qjs_vec128_t q = qjs_vec_set1_epi16('"'), b = qjs_vec_set1_epi16('\\'),
                     low = qjs_vec_set1_epi16(0x20);
        while (n - i >= 8) {
            qjs_vec128_t v = qjs_vec_loadu_si128((const qjs_vec128_t *)(p + i));
            qjs_vec128_t bad = qjs_vec_or_si128(
                qjs_vec_or_si128(qjs_vec_cmpeq_epi16(v, q), qjs_vec_cmpeq_epi16(v, b)),
                qjs_vec_cmpeq_epi16(
                    qjs_vec_subs_epu16(v, qjs_vec_sub_epi16(low, qjs_vec_set1_epi16(1))),
                    qjs_vec_setzero_si128()));
            if (quote)
                bad = qjs_vec_or_si128(
                    bad, qjs_vec_cmpeq_epi16(qjs_vec_and_si128(v, qjs_vec_set1_epi16(0xf800)),
                                             qjs_vec_set1_epi16(0xd800)));
            unsigned mask = (unsigned)qjs_vec_movemask_epi8(bad);
            if (mask)
                return i + (frame_json_first_lane(mask) >> 1);
            i += 8;
        }
    }
    while (i < n && p[i] >= 0x20 && p[i] != '"' && p[i] != '\\' &&
           !(quote && p[i] >= 0xd800 && p[i] <= 0xdfff))
        i++;
    return i;
}
#include "src/common/json/json_values.inc"
JSON_INLINE int frame_json_parser_stack_overflow(FrameJSONParser *p)
{
    QJS_JSON_STACK_CHECK(p->ctx->rt->stack_limit, p->ctx->rt);
}
#include "src/common/json/json_parser.inc"
extern JSValue JS_LegacyJSONStringify(JSContext *, JSValueConst, JSValueConst, JSValueConst);
JSON_CODE JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj, JSValueConst replacer,
                                   JSValueConst space)
{
    unsigned mode = frame_json_mode();
    if ((mode & JSON_NO_STRINGIFY) || !JS_IsUndefined(replacer) || !JS_IsUndefined(space))
        goto original;
original:
    return JS_LegacyJSONStringify(ctx, obj, replacer, space);
}
JSON_CODE JSValue JS_FrameJSONStringify(JSContext *ctx, JSValueConst this_val, int argc,
                                        JSValueConst *argv)
{
    /* Retain the exact old native entry as the real unsupported/control path.
     * Its original function-table reference is replaced by this wrapper. */
    if (frame_json_mode() & JSON_NO_STRINGIFY)
        return js_json_stringify(ctx, this_val, argc, argv);
    return JS_JSONStringify(ctx, argc > 0 ? argv[0] : JS_UNDEFINED,
                            argc > 1 ? argv[1] : JS_UNDEFINED, argc > 2 ? argv[2] : JS_UNDEFINED);
}
