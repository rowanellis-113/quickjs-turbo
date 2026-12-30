"""Generate a guarded warm allocation helper outside the original core.

The source supplies the exact shape hash and object initialization. This keeps
the original object/property layouts, arena headers, accounting and GC list.
No new shape cache owner or allocation representation is introduced.
"""

# Shared source/tool/artifact addressing for the x86 backend package.
import sys as _frame_sys
from pathlib import Path as _FramePath

_frame_tools_root = str(_FramePath(__file__).resolve().parents[3])
if _frame_tools_root not in _frame_sys.path:
    _frame_sys.path.insert(0, _frame_tools_root)
from x86.common.paths_x86 import (
    activate_tools as _frame_activate_tools,
    tool_path as _frame_tool_path,
    source_file as _frame_source_file,
    source_text as _frame_source_text,
    generated_file as _frame_generated_file,
    project_root as _frame_project_root,
    build_file as _frame_build_file,
)

_frame_activate_tools()
import hashlib, json
from pathlib import Path
from native_abi import current_or_load as load_layout

sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()


def inline_header_body(source, hashes, initialize):
    """Specialize the actual 0.15 constructor while retaining its allocator/GC."""
    adapter = coff_module()
    functions = {
        match[2]: match[0]
        for match in adapter.FUNCTION.finditer(
            _frame_source_file(source, "quickjs.c").read_text(encoding="utf-8")
        )
    }
    trigger = functions["js_trigger_gc"].replace(
        "static void js_trigger_gc(", "static FRAME_NULL_INLINE void frame_null_trigger_gc(", 1
    )
    release = functions["js_free_shape"].replace(
        "static void js_free_shape(", "static FRAME_NULL_INLINE void frame_null_release_shape(", 1
    )
    assert trigger.count("frame_null_trigger_gc(") == 1
    assert release.count("js_free_shape0(") == 1
    release = release.replace("js_free_shape0(", "qjs_frame_core_js_free_shape0(")
    link = functions["add_gc_object"].replace(
        "static void add_gc_object(", "static FRAME_NULL_INLINE void frame_null_add_gc_object(", 1
    )
    assert link.count("frame_null_add_gc_object(") == 1
    return (
        """
/* Inline-header upstreams have no small-block arenas. Keep the warm null-shape
 * specialization, and fuse the ordinary-object constructor with its actual
 * malloc/GC protocol. There is no new allocation representation or free list. */
extern void qjs_frame_core_js_free_shape0(JSRuntime *, JSShape *);
_Static_assert(QJS_ABI_HAS_PREFIX_RC == 0 && QJS_ABI_REF_COUNT_OFFSET == 0,
               "inline-header object/shape ownership");
_Static_assert(offsetof(JSRuntime,module_loader_has_attr)+6<offsetof(JSRuntime,u),
               "warm allocation control uses measured runtime padding");
"""
        + hashes
        + "\n"
        + trigger
        + "\n"
        + release
        + "\n"
        + link
        + """
static FRAME_NULL_INLINE JSValue frame_null_try_arena(JSContext *ctx)
{
    (void)ctx;
    return JS_UNINITIALIZED;
}

FRAME_NULL_CODE JSValue JS_FrameNewNullObject(JSContext *ctx, JSValueConst proto_val, JSClassID class_id)
{
    JSRuntime *rt=ctx->rt;
    JSShape *sh;
    JSObject *p;
    uint32_t hash;
    if(class_id!=JS_CLASS_OBJECT || !JS_IsNull(proto_val) ||
       ((unsigned char *)rt)[offsetof(JSRuntime,module_loader_has_attr)+6] ||
       rt->in_free || rt->gc_phase!=JS_GC_PHASE_NONE)
        return JS_NewObjectProtoClass(ctx,proto_val,class_id);
    hash=frame_null_shape_initial_hash(NULL);
    for(sh=rt->shape_hash[hash>>(32-rt->shape_hash_bits)];sh;sh=sh->shape_hash_next)
        if(sh->hash==hash && sh->proto==NULL && sh->prop_count==0)
            break;
    if(!sh || sh->prop_size!=JS_PROP_INITIAL_SIZE)
        return JS_NewObjectProtoClass(ctx,proto_val,class_id);
    /* The original prototype constructor duplicates this owner BEFORE the
     * trigger or allocator can run GC/reenter. Every failure consumes it. */
    JS_REF_COUNT(sh)++;
    frame_null_trigger_gc(rt,sizeof(JSObject));
    p=js_malloc(ctx,sizeof(JSObject));
    if(unlikely(!p)) {
        frame_null_release_shape(rt,sh);
        return JS_EXCEPTION;
    }
"""
        + initialize
        + """    p->prop=js_malloc(ctx,sizeof(JSProperty)*sh->prop_size);
    if(unlikely(!p->prop)) {
        js_free(ctx,p);
        frame_null_release_shape(rt,sh);
        return JS_EXCEPTION;
    }
    /* Exact ordinary-object case: no properties are live yet. Publish the
     * complete object to the GC list only after both allocations succeed. */
    p->header.ref_count=1;
    frame_null_add_gc_object(rt,&p->header,JS_GC_OBJ_TYPE_JS_OBJECT);
    return JS_MKPTR(JS_TAG_OBJECT,p);
}
"""
    )


def generate_body(source):
    text = _frame_source_file(source, "quickjs.c").read_text(encoding="utf-8")
    start = text.index("static uint32_t shape_hash(uint32_t h, uint32_t val)")
    end = text.index("\nstatic int resize_shape_hash", start)
    hashes = text[start:end]
    assert hashes.count("shape_initial_hash(JSObject *proto)") == 1
    hashes = (
        hashes.replace("shape_hash", "frame_null_shape_hash")
        .replace("shape_initial_hash(", "frame_null_shape_initial_hash(")
        .replace("static uint32_t", "static FRAME_NULL_INLINE uint32_t")
    )
    constructor = text.index(
        "static JSValue JS_NewObjectFromShape(JSContext *ctx, JSShape *sh, JSClassID class_id,\n                                     JSProperty *props)\n{"
    )
    begin = text.index("    p->class_id = class_id;", constructor)
    end = text.index("    p->prop = js_malloc(", begin)
    initialize = text[begin:end]
    assert (
        initialize.count("p->shape = sh;") == 1
        and initialize.count("p->first_weak_ref = NULL;") == 1
    )
    if load_layout(source)["reference_count_model"] == "inline-header":
        return inline_header_body(source, hashes, initialize)
    return (
        """
/* Only the native NULL_PROTO opcode calls this helper. Its compiler ABI is
   identical to JS_NewObjectProtoClass (including Win64 hidden JSValue result).
   Runtime byte1366 is unused original padding: zero enables this fast path.
   Never commit an allocation before every guard succeeds. */
_Static_assert(offsetof(JSRuntime,module_loader_has_attr)+6<offsetof(JSRuntime,u), "null arena switch remains original padding");
_Static_assert(JS_ARENA_ALIGN==8 && sizeof(JSMallocBlockHeader)==8, "original arena prefix");
_Static_assert(sizeof(JSObject)>=16 && sizeof(JSObject)+8<=128, "object stays in exact eight-byte size classes");
_Static_assert(sizeof(JSProperty)*JS_PROP_INITIAL_SIZE>=16 && sizeof(JSProperty)*JS_PROP_INITIAL_SIZE+8<=128, "properties stay in exact eight-byte size classes");
"""
        + hashes
        + """
static FRAME_NULL_INLINE void *frame_null_take(JSArena *ar, unsigned block_size)
{
    unsigned index=ar->first_free_block;
    JSMallocBlockHeader *b=(JSMallocBlockHeader *)(ar->blocks+(size_t)index*block_size);
    ar->first_free_block=b->u.free_next;
    b->u.block_idx=index;
    ar->n_used_blocks++;
#ifdef QJS_ASAN_UNPOISON_REGION
    QJS_ASAN_UNPOISON_REGION(b->user_data, (size_t)block_size - sizeof(JSMallocBlockHeader));
#endif
    return b->user_data;
}

static FRAME_NULL_INLINE JSValue frame_null_try_arena(JSContext *ctx)
{
#if !JS_ARENA_LARGE_BLOCKS_ONLY
    const JSClassID class_id=JS_CLASS_OBJECT;
    JSRuntime *rt=ctx->rt;
    JSShape *sh;
    JSObject *p;
    size_t used,limit,budget;
    uint32_t hash;
    if (((unsigned char *)rt)[offsetof(JSRuntime,module_loader_has_attr)+6] || rt->gc_phase!=JS_GC_PHASE_NONE)
        return JS_UNINITIALIZED;
    hash=frame_null_shape_hash(frame_null_shape_hash(1,0),0);
    for (sh=rt->shape_hash[hash>>(32-rt->shape_hash_bits)];sh;sh=sh->shape_hash_next) {
        if (sh->hash==hash && sh->proto==NULL && sh->prop_count==0)
            break;
    }
    if (!sh || sh->prop_size!=JS_PROP_INITIAL_SIZE)
        return JS_UNINITIALIZED;
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
    enum { INLINE_OFF = ((sizeof(JSObject)+sizeof(QJSInlinePropertyHeader)+15)&~15),
           INLINE_BYTES = INLINE_OFF + sizeof(JSProperty)*JS_PROP_INITIAL_SIZE,
           IB = ((INLINE_BYTES+7)&~7)+8,
           II = IB/8-2 };
    if (IB <= 128) {
        JSArena *oa;
        struct list_head *oh;
        used=rt->malloc_state.malloc_size;
        if (used>rt->malloc_gc_threshold ||
            INLINE_BYTES>rt->malloc_gc_threshold-used)
            return JS_UNINITIALIZED;
        budget=(IB-8)+MALLOC_OVERHEAD;
        limit=rt->malloc_state.malloc_limit-1;
        if (used>limit || budget>limit-used)
            return JS_UNINITIALIZED;
        oh=&rt->arena_state.free_arena_list[II];
        if (oh->next==oh)
            return JS_UNINITIALIZED;
        oa=list_entry(oh->next,JSArena,free_link);
        if ((unsigned)oa->n_used_blocks+1>=oa->n_blocks)
            return JS_UNINITIALIZED;
        JS_REF_COUNT(sh)++;
        p=frame_null_take(oa,IB);
        rt->malloc_state.malloc_count+=1;
        rt->malloc_state.malloc_size+=budget;
"""
        + initialize
        + """    p->turbo_obj_flags=0;
#ifdef QJS_HYBRID_GC
    JS_HYBRID_YOUNG(p)=0;
#endif
    p->prop=qjs_inline_property_initialize(p,sh,0,INLINE_BYTES);
    JS_REF_COUNT(p)=1;
    JS_GC_MARK(p)=0;
    JS_GC_TYPE(p)=JS_GC_OBJ_TYPE_JS_OBJECT;
    list_add_tail(&p->header.link,&rt->gc_obj_list);
    return JS_MKPTR(JS_TAG_OBJECT,p);
    }
#endif
    {
    enum { OB=((sizeof(JSObject)+7)&~7)+8,
           PB=((sizeof(JSProperty)*JS_PROP_INITIAL_SIZE+7)&~7)+8,
           OI=OB/8-2, PI=PB/8-2 };
    JSProperty *props;
    JSArena *oa,*pa;
    struct list_head *oh,*ph;
    used=rt->malloc_state.malloc_size;
    if (used>rt->malloc_gc_threshold ||
        sizeof(JSObject)>rt->malloc_gc_threshold-used)
        return JS_UNINITIALIZED;
    budget=(OB-8)+(PB-8)+2*MALLOC_OVERHEAD;
    limit=rt->malloc_state.malloc_limit-1;
    if (used>limit || budget>limit-used)
        return JS_UNINITIALIZED;
    oh=&rt->arena_state.free_arena_list[OI];
    ph=&rt->arena_state.free_arena_list[PI];
    if (oh->next==oh || ph->next==ph)
        return JS_UNINITIALIZED;
    oa=list_entry(oh->next,JSArena,free_link);
    pa=list_entry(ph->next,JSArena,free_link);
    if (oa==pa) {
        if ((unsigned)oa->n_used_blocks+2>=oa->n_blocks)
            return JS_UNINITIALIZED;
    } else if ((unsigned)oa->n_used_blocks+1>=oa->n_blocks ||
               (unsigned)pa->n_used_blocks+1>=pa->n_blocks) {
        return JS_UNINITIALIZED;
    }
    JS_REF_COUNT(sh)++;
    p=frame_null_take(oa,OB);
    props=frame_null_take(pa,PB);
    rt->malloc_state.malloc_count+=2;
    rt->malloc_state.malloc_size+=budget;
"""
        + initialize
        + """#if defined(QJS_PROPERTY_IC) || defined(QJS_HYBRID_INLINE_PROPERTIES)
    p->turbo_obj_flags=0;
#endif
#ifdef QJS_HYBRID_GC
    JS_HYBRID_YOUNG(p)=0;
#endif
    p->prop=props;
    JS_REF_COUNT(p)=1;
    JS_GC_MARK(p)=0;
    JS_GC_TYPE(p)=JS_GC_OBJ_TYPE_JS_OBJECT;
    list_add_tail(&p->header.link,&rt->gc_obj_list);
    return JS_MKPTR(JS_TAG_OBJECT,p);
    }
#else
    (void)ctx;
    return JS_UNINITIALIZED;
#endif
}

FRAME_NULL_CODE JSValue JS_FrameNewNullObject(JSContext *ctx, JSValueConst proto_val, JSClassID class_id)
{
    if (likely(class_id==JS_CLASS_OBJECT && JS_IsNull(proto_val))) {
        JSValue fast=frame_null_try_arena(ctx);
        if (likely(!JS_IsUninitialized(fast)))
            return fast;
    }
    /* GC, sanitizer/stress allocation, arena refill/full, memory limit, cold
       shape and unsupported class/prototype retain the complete old path. */
    return JS_NewObjectProtoClass(ctx,proto_val,class_id);
}
"""
    )


import argparse, importlib.util, struct, subprocess

HERE = Path(__file__).resolve().parent


def null_module():
    sp = importlib.util.spec_from_file_location("null_common", _frame_tool_path("null-proto"))
    m = importlib.util.module_from_spec(sp)
    sp.loader.exec_module(m)
    return m


def win_argv(command):
    return null_module().win_argv(command)


def generate(source, out):
    # No allocation or atom initialization in this TU uses js_atom_init.
    # Exclude exactly that unreferenced definition, retaining every type,
    # inline helper, enum, declaration and the source-derived layout.
    original_header = out.parent / "quickjs-interpreter-private.h"
    private_header = out.parent / "quickjs-interpreter-null-private.h"
    original = original_header.read_text(encoding="utf-8")
    atom_table = 'static const char js_atom_init[] =\n#define DEF(name, str) str "\\0"\n#include "quickjs-atom.h"\n#undef DEF\n;'
    assert original.count(atom_table) == 1 and original.count("js_atom_init") == 1
    trimmed = original.replace(
        atom_table, "/* Unused atom initialization data omitted only for the null allocator TU. */"
    )
    assert "js_atom_init" not in trimmed
    private_header.write_text(trimmed, encoding="utf-8")
    private_header.with_suffix(".header.json").write_text(
        json.dumps(
            dict(
                original_header_sha256=sha(original_header),
                generated_header_sha256=sha(private_header),
                excluded_definition="js_atom_init",
                excluded_occurrences=1,
                limit="No original TU includes this private copy; linked machine code and relocation checks remain required.",
            ),
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    code = """#include "quickjs-interpreter-null-private.h"
#if defined(_MSC_VER)
#define FRAME_NULL_CODE __declspec(code_seg(".qjscold$zznullfast")) no_inline
#define FRAME_NULL_INLINE __forceinline
#else
#define FRAME_NULL_CODE __attribute__((section(".qjsleaf$zznullfast"), noipa))
#define FRAME_NULL_INLINE __attribute__((always_inline)) inline
#endif
""" + generate_body(source)
    out.write_text(code, encoding="utf-8")
    layout = load_layout(source)
    out.with_suffix(".source.json").write_text(
        json.dumps(
            dict(
                source_sha256=sha(_frame_source_file(source, "quickjs.c")),
                generator_sha256=sha(Path(__file__)),
                generated_sha256=sha(out),
                control_byte=layout["offsets"]["JSRuntime.module_loader_has_attr"] + 6,
                allocator_model=layout["reference_count_model"],
                guard_policy=(
                    "Warm null shape; exact source-derived normal-object initialization, GC trigger, original malloc and shape-failure ownership"
                    if layout["reference_count_model"] == "inline-header"
                    else "Existing shape and nonfull small arenas; GC/limit/ASan/stress/unsupported guards fallback before any mutation"
                ),
            ),
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
