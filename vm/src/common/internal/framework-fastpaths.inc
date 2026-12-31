/* Common-C hot runtime & builtin fast paths umbrella (zero per-isolate overhead).
 * Included into the overlaid core TU via turbo-runtime.inc. */
#include "src/common/internal/fast-tls.h"
#include "src/common/internal/rt-fast-cache.h"

#ifndef QJS_FAST_INLINE
#if defined(_MSC_VER)
#define QJS_FAST_INLINE static __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define QJS_FAST_INLINE static inline __attribute__((always_inline))
#else
#define QJS_FAST_INLINE static inline
#endif
#endif

static inline bool qjs_atom_is_string_key(JSRuntime *rt, JSAtom atom)
{
    if (__JS_AtomIsTaggedInt(atom))
        return true;
    if (atom == JS_ATOM_NULL || (uint32_t)atom >= (uint32_t)rt->atom_size)
        return false;
    return rt->atom_array[atom] && rt->atom_array[atom]->atom_type == JS_ATOM_TYPE_STRING;
}

static inline bool qjs_atom_may_be_array_index(JSRuntime *rt, JSAtom atom)
{
    if (__JS_AtomIsTaggedInt(atom))
        return true;
    JSAtomStruct *p = rt->atom_array[atom];
    if (!p || p->len == 0)
        return false;
    uint32_t c0 = p->is_wide_char ? str16(p)[0] : str8(p)[0];
    return c0 >= '0' && c0 <= '9';
}

static inline bool qjs_json_is_dense_fast_array(const JSObject *p)
{
    return p->class_id == JS_CLASS_ARRAY && p->fast_array && p->shape->prop_count == 1 &&
           get_shape_prop(p->shape)[0].atom == JS_ATOM_length &&
           JS_VALUE_GET_TAG(p->prop[0].u.value) == JS_TAG_INT &&
           JS_VALUE_GET_INT(p->prop[0].u.value) >= 0 &&
           (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value) == p->u.array.count;
}

#include "src/common/internal/fast-json.inc"
#include "src/common/internal/fast-promise.inc"
#include "src/common/internal/fast-uri-num.inc"
#include "src/common/internal/fast-string.inc"
#include "src/common/internal/fast-array.inc"
#include "src/common/internal/fast-object.inc"
