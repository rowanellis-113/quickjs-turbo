"""Own accepted array/sort C algorithms using actual Linux types and calls."""

import hashlib
import json
import re
from c_workers import module, replace_one

DENSE_ARRAY_POP_BACKEND = r"""
/* The host pop selects contiguous storage; retain the checked C frame
   here and reduce only the no-callback dense-array semantic body. The moved
   tail cell is no longer owned/rooted by the array after count decreases.
   No cached object, shape, value, realm or native target. MIT. */
_Static_assert(sizeof(JSCFunctionListEntry)==32 &&
    offsetof(JSCFunctionListEntry,magic)==10 &&
    offsetof(JSCFunctionListEntry,u.func.cfunc)==24,
    "typed pop descriptor: name0/flags8/def9/magic10/formal16/proto17/target24");
#ifdef _MSC_VER
#define DENSE_POP_CODE __declspec(code_seg(".qjssrc$C")) __declspec(noinline)
extern unsigned char JS_FrameDenseArrayPopControl;
extern unsigned char JS_FrameDensePopLeafControl;
extern uint64_t JS_FrameDensePopLeafHits;
extern uintptr_t JS_FrameJSONSlotLoad64(const uintptr_t *);
extern unsigned char JS_FrameJSONLoad8(const unsigned char *);
extern _Bool JS_FrameJSONCAS8(unsigned char *,unsigned char *,unsigned char);
#define POP_LOAD() JS_FrameJSONLoad8(&JS_FrameDenseArrayPopControl)
#define POP_CAS(e,v) JS_FrameJSONCAS8(&JS_FrameDenseArrayPopControl,e,v)
#define LEAF_CAS(e,v) JS_FrameJSONCAS8(&JS_FrameDensePopLeafControl,e,v)
#define LEAF_LOAD() JS_FrameJSONLoad8(&JS_FrameDensePopLeafControl)
#else
#include <stdatomic.h>
#define DENSE_POP_CODE __attribute__((section(".qjssrc$C"),noipa))
static _Atomic unsigned char dense_pop_control __attribute__((section(".qjssrm")));
static _Atomic unsigned char dense_pop_leaf_control __attribute__((section(".qjssrm")));
_Atomic uint64_t JS_FrameDensePopLeafHits __attribute__((section(".qjssrm")));
#define POP_LOAD() atomic_load_explicit(&dense_pop_control,memory_order_relaxed)
#define POP_CAS(e,v) atomic_compare_exchange_strong_explicit(&dense_pop_control,e,v,memory_order_relaxed,memory_order_relaxed)
#define LEAF_CAS(e,v) atomic_compare_exchange_strong_explicit(&dense_pop_leaf_control,e,v,memory_order_relaxed,memory_order_relaxed)
#define LEAF_LOAD() atomic_load_explicit(&dense_pop_leaf_control,memory_order_relaxed)
#endif
DENSE_POP_CODE static unsigned char dense_pop_initialize(void)
{
    unsigned char expected=0,leaf_expected=0;
    unsigned char value=getenv("QJS_DISABLE_DENSE_ARRAY_POP")?2:1;
    unsigned char leaf=getenv("QJS_DISABLE_DENSE_ARRAY_POP_LEAF")?2:1;
    LEAF_CAS(&leaf_expected,leaf);
    if(!POP_CAS(&expected,value))return expected;
    return value;
}
DENSE_POP_CODE unsigned JS_FrameDenseArrayPopState(void)
{
    return POP_LOAD();
}
DENSE_POP_CODE unsigned JS_FrameDensePopLeafState(void){return LEAF_LOAD();}
DENSE_POP_CODE uint64_t JS_FrameDensePopLeafCount(void)
{
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
#ifdef _MSC_VER
    return (uint64_t)JS_FrameJSONSlotLoad64((const uintptr_t *)&JS_FrameDensePopLeafHits);
#else
    return atomic_load_explicit(&JS_FrameDensePopLeafHits,memory_order_relaxed);
#endif
#else
    return 0;
#endif
}
DENSE_POP_CODE JSValue JS_FrameDenseArrayPop(JSContext *ctx,JSValueConst this_val,
    int argc,JSValueConst *argv,int shift)
{
    JSObject *p;JSShapeProperty *length;JSValue result;uint32_t n;
    unsigned char control;
    if(shift || JS_VALUE_GET_TAG(this_val)!=JS_TAG_OBJECT)goto original;
    p=JS_VALUE_GET_OBJ(this_val);
    if(p->class_id!=JS_CLASS_ARRAY || !p->fast_array || !p->extensible)goto original;
    /* Count==length proves every indexed cell is an own present element;
       prototype methods/getters and altered prototypes cannot be observed.
       Nonextensible, frozen, sealed, readonly and sparse arrays use core. */
    length=&get_shape_prop(p->shape)[0];
    if(length->atom!=JS_ATOM_length ||
       length->flags!=(JS_PROP_WRITABLE|JS_PROP_LENGTH) ||
       JS_VALUE_GET_TAG(p->prop[0].u.value)!=JS_TAG_INT)goto original;
    n=p->u.array.count;
    if((uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value)!=n)goto original;
    control=POP_LOAD();
    if((control?control:dense_pop_initialize())!=1)goto original;
    if(!n)return JS_UNDEFINED;
    --n;result=p->u.array.u.values[n];
    p->u.array.count=n;p->prop[0].u.value=js_int32(n);
    return result;
original:
    return js_array_pop(ctx,this_val,argc,argv,shift);
}
"""


def generate(
    source,
    output,
    core,
    adapter,
    *,
    include_dense=True,
    include_append=True,
    stack_pointer_stmt="QJS_STACK_POINTER(sp);",
):
    del stack_pointer_stmt
    from common.paths import source_file, source_text

    raw = source_file(source, "quickjs.c").read_text()
    original = {m[2]: m[0] for m in adapter.FUNCTION.finditer(raw)}
    contract = json.loads(source_text(source, "default-string-sort-abi.json"))
    for name, expected in contract["bodies"].items():
        if hashlib.sha256(original[name].encode()).hexdigest() != expected:
            raise ValueError("Review source-owned sort semantics: " + name)
    copy = source_text(source, "array-copy-grow.inc").replace(".qjsacm", ".bss.qjs_array")
    copy = copy.replace(
        "int JS_FrameArrayCopySubArray(", "LINUX_ARRAY_CODE int JS_FrameArrayCopySubArray(", 1
    )
    functions = {m[2]: m[0] for m in adapter.FUNCTION.finditer(core)}
    splice = functions["js_array_slice"]
    routed = replace_one(
        splice, "JS_CopySubArray(", "JS_FrameArrayCopySubArray(", "single splice copy call"
    )
    core = replace_one(
        core,
        splice,
        "int JS_FrameArrayCopySubArray(JSContext *, JSValue, int64_t, int64_t, int64_t, int);\n"
        + routed,
        "original splice builtin and typed copy route",
    )

    default = source_text(source, "default-string-sort.inc")
    boundary = "#ifdef _MSC_VER\nextern void qjs_default_string_sort_original"
    if default.count(boundary) != 1:
        raise ValueError("Review shared radix algorithm versus private Windows ABI")
    default = default[: default.index(boundary)]
    default = replace_one(
        default,
        "static unsigned char js_default_string_sort_mode;",
        'static unsigned char js_default_string_sort_mode __attribute__((section(".bss.qjs_array")));',
        "ELF sort control",
    )
    default += """
LINUX_ARRAY_CODE void JS_ArrayDefaultStringSortDispatch(
    void *base, size_t count, size_t size, cmp_f compare, void *opaque)
{
    if (size != sizeof(ValueSlot) || !js_default_string_sort_try(base, count, opaque))
        rqsort(base, count, size, compare, opaque);
}
"""
    sort = functions["js_array_sort"]
    sort = replace_one(
        sort,
        "rqsort(array, pos, sizeof(*array), js_array_cmp_generic, &asc);",
        "JS_ArrayDefaultStringSortDispatch(array, pos, sizeof(*array), js_array_cmp_generic, &asc);",
        "actual five-argument source sorter",
    )
    core = replace_one(
        core,
        functions["js_array_sort"],
        "void JS_ArrayDefaultStringSortDispatch(void *, size_t, size_t, cmp_f, void *);\n" + sort,
        "original collection and commit",
    )

    preface = """
#define LINUX_ARRAY_CODE __attribute__((section(".text.qjs_array"), noipa))
"""
    dense = DENSE_ARRAY_POP_BACKEND
    dense = dense.replace(".qjssrc$C", ".text.qjs_dense_pop").replace(
        ".qjssrm", ".bss.qjs_dense_pop"
    )
    for old, new in (
        ("dense_pop_control", "JS_LinuxDensePopControl"),
        ("dense_pop_leaf_control", "JS_LinuxDensePopLeafControl"),
    ):
        dense = re.sub(r"\b" + old + r"\b", new, dense)
        dense = replace_one(
            dense,
            "static _Atomic unsigned char " + new,
            "_Atomic unsigned char " + new,
            "owned Linux leaf control",
        )
    append_module = module(source, "array-append-c")
    append = append_module.DECLARATION + append_module.GATEWAY + append_module.CONFIGURE
    append = append.replace("FRAME_CODE", "LINUX_ARRAY_CODE").replace(
        "FRAME_INLINE", "inline __attribute__((always_inline))"
    )
    append = append.replace(".qjslcm$zzzzarrayappend", ".data.qjs_array_append")
    append = replace_one(
        append,
        "    uint64_t hits;",
        "    _Atomic uint64_t hits;",
        "race-free optional native append observation",
    )
    append = re.sub(r"\bJS_FrameVarargsSlowSelect\b", "JS_FrameLinuxStringSlow", append)
    append = re.sub(r"\bJS_FrameVarargsArraySlowSelect\b", "JS_FrameLinuxArraySlow", append)
    if not include_dense:
        dense = ""
    if not include_append:
        append = ""
    worker = preface + copy + "\n" + default + "\n" + dense + "\n" + append + "\n"
    path = output / "quickjs-linux-arrays.h"
    path.write_text(worker)
    if include_dense:
        core = replace_one(
            core,
            'JS_CFUNC_MAGIC_DEF("pop", 0, js_array_pop, 0 )',
            'JS_CFUNC_MAGIC_DEF("pop", 0, JS_FrameDenseArrayPop, 0 )',
            'explicit array method JS_CFUNC_MAGIC_DEF("pop", 0, js_array_pop, 0 )',
        )
        anchor = "static const JSCFunctionListEntry js_array_proto_funcs[] = {"
        core = replace_one(
            core,
            anchor,
            "\nJSValue JS_FrameDenseArrayPop(JSContext *, JSValueConst, int, JSValueConst *, int);\n"
            + anchor,
            "array method prototypes",
        )
    entries = [
        "JS_FrameArrayCopySubArray",
        "JS_ArrayDefaultStringSortDispatch",
    ]
    if include_dense:
        entries.append("JS_FrameDenseArrayPop")
    if include_append:
        entries.append("JS_FrameLinuxArraySlow")
    record = dict(
        status="generated-array-sort-kernels-not-qualified",
        generated_sha256=hashlib.sha256(worker.encode()).hexdigest(),
        entries=entries,
        method_routes=["Array.prototype.pop"] if include_dense else [],
        algorithm="Accepted complete dense-copy, default radix sort and dense-pop C bodies",
        sorter_abi="Actual five-argument source rqsort;no private compiler clone",
        source_sha256={
            name: hashlib.sha256(source_text(source, name).encode()).hexdigest()
            for name in (
                "array-copy-grow.inc",
                "default-string-sort.inc",
            )
        },
        existing_dense_owner=not include_dense,
        native_append_generated=include_append,
    )
    (output / "ARRAY-WORKERS.json").write_text(json.dumps(record, indent=2) + "\n")
    return core + '\n#include "quickjs-linux-arrays.h"\n', record
