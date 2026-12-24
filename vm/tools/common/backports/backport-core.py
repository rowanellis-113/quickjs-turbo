"""Compile pinned core/libc inputs with explicitly declared source overlays.

The original upstream file stays byte-identical. The compiler input and its
hash receipt live under the build tree. Keep logical source lines unchanged
because native creator-call proofs use those line tables.
"""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from paths import source_file

from bellard_backports import (
    value_header,
    mixed_numbers,
    writable_array_append,
    map_pointer_hash,
    VALUE_COMMIT,
    MIXED_COMMIT,
    ARRAY_APPEND_RELEASE,
    MAP_HASH_COMMIT,
)

SOURCE_SHA256 = "51b1d3919ffe812d0e01793f85d347bcea48c924c11262c5c5f00df1e4759d74"
UPSTREAM_FIX = "8e14a39fc5a043f44cf86394ea2b07151aed3670"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source-root", type=Path, required=True)
parser.add_argument("--build-root", type=Path, required=True)
parser.add_argument("--allocator", action="store_true")
parser.add_argument("--computed-assign", action="store_true")
parser.add_argument("--value64-init", action="store_true")
parser.add_argument("--narrow-value-readers", action="store_true")
parser.add_argument("--mixed-numbers", action="store_true")
parser.add_argument("--map-pointer-hash", action="store_true")
parser.add_argument("--property-ic", action="store_true")
parser.add_argument("--coroutine-segments", action="store_true")
parser.add_argument("--hybrid-gc", action="store_true")
parser.add_argument("--native-string-module", action="store_true")
parser.add_argument("--native-array-length-module", action="store_true")
parser.add_argument("--native-regexp-test-module", action="store_true")
parser.add_argument("--portable-regexp", action="store_true")
parser.add_argument("--external-compiler-plan", action="store_true")
parser.add_argument("--debugger", action="store_true")
parser.add_argument("--realm-isolation", action="store_true")
parser.add_argument("--baseline-jit", action="store_true")
parser.add_argument("--generate-only", action="store_true")
args, command = parser.parse_known_args()
if command and command[0] == "--":
    command = command[1:]
if not command and not args.generate_only:
    parser.error("compiler command required after --")
if command and args.generate_only:
    parser.error("--generate-only does not take a compiler command")
root = args.source_root.resolve()
build_root = args.build_root.resolve()
libc_original = source_file(root, "quickjs-libc.c").resolve()
libc_candidates = {libc_original, (build_root / "quickjs-libc.c").resolve()}
libc_matching = [
    i
    for i, value in enumerate(command)
    if value.replace("\\", "/").lower().endswith("quickjs-libc.c")
    and Path(value).resolve() in libc_candidates
]
if libc_matching:
    if len(libc_matching) != 1:
        raise ValueError("expected one pinned libc compiler input")
    from file_loader import compiler_input

    command[libc_matching[0]] = str(compiler_input(root, args.build_root, debugger=args.debugger))
    raise SystemExit(subprocess.call(command))
original = source_file(root, "quickjs.c").resolve()
core_candidates = {original, (build_root / "quickjs.c").resolve()}
matching = [
    i
    for i, value in enumerate(command)
    if (value.replace("\\", "/").lower().endswith("/quickjs.c") or value.lower() == "quickjs.c")
    and Path(value).resolve() in core_candidates
]
if not matching and not args.generate_only:
    raise SystemExit(subprocess.call(command))
if not args.generate_only and len(matching) != 1:
    raise ValueError("expected one original core compiler input")
raw_data = original.read_bytes()
data = raw_data.replace(b"\r\n", b"\n")
if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
    raise ValueError("upstream changed: review or remove the context-OOM backport")
text = data.decode("utf-8")
patched = text
# Ensure ISO C11 <stddef.h> defines standard offsetof() before cutils.h falls back
# to ((size_t)&((type *)0)->field), which triggers UBSan null/object-size traps on
# musl/WASI-libc where <stdlib.h> does not transitively include <stddef.h>.
_stddef_old = " * THE SOFTWARE.\n */\n#include <stdlib.h>"
_stddef_new = " * THE SOFTWARE. */\n#include <stddef.h>\n#include <stdlib.h>"
if patched.count(_stddef_old) != 1:
    raise ValueError("upstream changed: stddef.h header anchor missing")
patched = patched.replace(_stddef_old, _stddef_new, 1)
# Upstream quickjs.c only checks defined(__SANITIZE_ADDRESS__) and misses
# Clang's __has_feature(address_sanitizer), leaving JSArena pooling enabled
# under default Clang ASan. Detect both compilers while allowing explicit
# QJS_ASAN_POISON_ARENA=1 to opt into manually poisoned JSArena slabs.
_asan_arena_old = """#if defined(__SANITIZE_ADDRESS__) || defined(FORCE_GC_AT_MALLOC)
/* Route every allocation through the backing malloc so each block is seen
   individually: ASan can then poison a freed block, and a GC-stress build
   (FORCE_GC_AT_MALLOC) exposes prematurely-freed objects instead of the pool
   silently recycling them. */
#define JS_ARENA_LARGE_BLOCKS_ONLY 1
#else
#define JS_ARENA_LARGE_BLOCKS_ONLY 0
#endif

/* 8-byte header preceding every user allocation. It carries the allocator
   bookkeeping (block_idx/free_next + block_size_idx) and, the
   GC/refcount fields (gc_obj_type/mark/ref_count) that would otherwise sit in
   the object body. The 8-byte size keeps user_data JS_ARENA_ALIGN-aligned. */"""
_asan_arena_new = """#if defined(__SANITIZE_ADDRESS__)
#define QJS_COMPILER_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define QJS_COMPILER_HAS_ASAN 1
#endif
#endif
#if (defined(QJS_COMPILER_HAS_ASAN) && !defined(QJS_ASAN_POISON_ARENA)) || defined(FORCE_GC_AT_MALLOC)
#define JS_ARENA_LARGE_BLOCKS_ONLY 1
#else
#define JS_ARENA_LARGE_BLOCKS_ONLY 0
#endif
/* 8-byte allocator/GC header keeping user_data JS_ARENA_ALIGN-aligned. */
/* Preserves logical line count of upstream JSArena configuration block. */"""
if _asan_arena_old.count("\n") != _asan_arena_new.count("\n"):
    raise ValueError("ASan arena detection overlay changed line count")
if patched.count(_asan_arena_old) != 1:
    raise ValueError("upstream changed: JS_ARENA_LARGE_BLOCKS_ONLY anchor missing")
patched = patched.replace(_asan_arena_old, _asan_arena_new, 1)
fixes = []
if not args.native_regexp_test_module:
    from regexp_test import portable_core

    patched, test_fix = portable_core(patched, root, args.build_root)
    fixes.append(test_fix)
if not args.native_array_length_module:
    from array_length import portable_core

    patched, length_fix = portable_core(patched, root, args.build_root)
    fixes.append(length_fix)
if not args.native_string_module:
    from string_rope import portable_equality

    patched = portable_equality(patched)
    fixes.append(
        dict(
            mechanism="Flat/rope strings are one language type in loose equality",
            summary="Preserve original comparison/ToPrimitive redo/cleanup; correct the same-string-type branch",
            source="tools/common/backports/string_rope.py",
        )
    )
if args.portable_regexp:
    assert not args.native_regexp_test_module, (
        "Portable RegExp overlay is not a native builtin replacement"
    )
    from portable_regexp import portable_core

    patched, regexp_fix = portable_core(patched, root, args.build_root)
    fixes.append(regexp_fix)
append_start = patched.index("        CASE(OP_put_array_el):")
append_end = patched.index("\n        CASE(", append_start + 1)
patched = (
    patched[:append_start]
    + writable_array_append(patched[append_start:append_end])
    + patched[append_end:]
)
fixes.append(
    dict(
        release_revision=ARRAY_APPEND_RELEASE,
        summary="Respect readonly length before an in-capacity dense append; retain the original complete setter on failure",
    )
)
# Computed assignment evaluation order (#1780) and JSArenaState replaced legacy
# --computed-assign and --allocator overlays in 0.17.0.
if args.mixed_numbers:
    patched = mixed_numbers(patched)
    fixes.append(
        dict(
            commit=MIXED_COMMIT,
            summary="Keep mixed int/double add/sub/mul in the existing numeric path",
        )
    )
if args.map_pointer_hash:
    patched = map_pointer_hash(patched)
    old_float_hash = (
        "        u.d = d;\n"
        "        h = (u.u32[0] ^ u.u32[1]) * 3163;\n"
        "        tag = JS_TAG_FLOAT64;\n"
        "        break;"
    )
    new_float_hash = (
        "        u.d = (d == 0) ? 0.0 : d;\n"
        "        u.u64 = ((u.u64 ^ (u.u64 >> 33)) ^ (uint64_t)(uint32_t)JS_TAG_FLOAT64) * UINT64_C(0xff51afd7ed558ccd);\n"
        "        return ((uint32_t)((u.u64 ^ (u.u64 >> 33)) * UINT64_C(0xc4ceb9fe1a85ec53) >> 32)) ^ ctx->hash_seed;\n"
        "        /* float64 mixed */"
    )
    if patched.count(old_float_hash) != 1:
        raise ValueError("review Map/Set numeric hash anchor")
    patched = patched.replace(old_float_hash, new_float_hash, 1)
    old_add_loc_str = (
        "                    op1 = JS_ConcatString(ctx, js_dup(*pv), op1);\n"
        "                    if (JS_IsException(op1))\n"
        "                        goto exception;\n"
        "                    set_value(ctx, pv, op1);"
    )
    new_add_loc_str = (
        "                    if (JS_VALUE_GET_TAG(op1) == JS_TAG_STRING && JS_REF_COUNT(JS_VALUE_GET_STRING(*pv)) == 1 && !JS_VALUE_GET_STRING(*pv)->atom_type && JS_VALUE_GET_STRING(*pv)->kind == JS_STRING_KIND_NORMAL && JS_VALUE_GET_STRING(*pv)->is_wide_char == JS_VALUE_GET_STRING(op1)->is_wide_char && js_malloc_usable_size(ctx, JS_VALUE_GET_STRING(*pv)) >= sizeof(JSString) + (((size_t)JS_VALUE_GET_STRING(*pv)->len + (size_t)JS_VALUE_GET_STRING(op1)->len) << JS_VALUE_GET_STRING(*pv)->is_wide_char) + 1 - JS_VALUE_GET_STRING(*pv)->is_wide_char) {\n"
        "                        JSString *p1 = JS_VALUE_GET_STRING(*pv), *p2 = JS_VALUE_GET_STRING(op1);\n"
        "                        if (unlikely(p1->hash)) p1->hash = 0; if (p1->is_wide_char) { memcpy(str16(p1) + p1->len, str16(p2), (size_t)p2->len << 1); p1->len += p2->len; } else { memcpy(str8(p1) + p1->len, str8(p2), p2->len); p1->len += p2->len; str8(p1)[p1->len] = '\\0'; }\n"
        "                        JS_FreeValue(ctx, op1); } else { op1 = JS_ConcatString(ctx, js_dup(*pv), op1); if (JS_IsException(op1)) goto exception; set_value(ctx, pv, op1); }"
    )
    if patched.count(old_add_loc_str) != 1:
        raise ValueError("review OP_add_loc in-place string append anchor")
    patched = patched.replace(old_add_loc_str, new_add_loc_str, 1)
    old_concat2_empty = (
        "    /* XXX: could also check if p1 is empty */\n"
        "    if (p2->len == 0) {\n"
        "        goto ret_op1;\n"
        "    }"
    )
    new_concat2_empty = (
        "    if (p1->len == 0) { JS_FreeValue(ctx, op1); return op2; }\n"
        "    if (p2->len == 0) {\n"
        "        goto ret_op1;\n"
        "    }"
    )
    if patched.count(old_concat2_empty) != 1:
        raise ValueError("review JS_ConcatString2 empty LHS anchor")
    patched = patched.replace(old_concat2_empty, new_concat2_empty, 1)
    old_divrem_hdr = (
        "/* return the division or the remainder. 'b' must be != 0. return NULL\n"
        "   in case of exception (division by zero or memory error) */\n"
        "static JSBigInt *js_bigint_divrem(JSContext *ctx, const JSBigInt *a,"
    )
    new_divrem_hdr = (
        '#include "src/common/value/bigint-divrem-fast.inc"\n'
        "/* stack-limb and pseudo-Mersenne modulus fast paths */\n"
        "static JSBigInt *js_bigint_divrem(JSContext *ctx, const JSBigInt *a,"
    )
    if patched.count(old_divrem_hdr) != 1:
        raise ValueError("review js_bigint_divrem header anchor")
    patched = patched.replace(old_divrem_hdr, new_divrem_hdr, 1)
    old_divrem_body = (
        "    a_sign = js_bigint_sign(a);\n"
        "    b_sign = js_bigint_sign(b);\n"
        "    na = a->len;\n"
        "    nb = b->len;\n"
        "\n"
        "    r = js_bigint_new(ctx, na + 2);"
    )
    new_divrem_body = (
        "    a_sign = js_bigint_sign(a);\n"
        "    b_sign = js_bigint_sign(b);\n"
        "    na = a->len;\n"
        "    nb = b->len;\n"
        "    { JSBigInt *fast_r = NULL; if (js_bigint_try_divrem_stack(ctx, a, b, na, nb, a_sign, b_sign, is_rem, &fast_r)) return fast_r; }\n"
        "    r = js_bigint_new(ctx, na + 2);"
    )
    if patched.count(old_divrem_body) != 1:
        raise ValueError("review js_bigint_divrem body anchor")
    patched = patched.replace(old_divrem_body, new_divrem_body, 1)
    old_int_to_str = (
        "    case JS_TAG_INT:\n"
        "        len = i32toa(buf, JS_VALUE_GET_INT(val));\n"
        "        return js_new_string8_len(ctx, buf, len);"
    )
    new_int_to_str = (
        "    case JS_TAG_INT:\n"
        "        { int32_t v = JS_VALUE_GET_INT(val); if ((uint32_t)v < 10u) return js_new_string_char(ctx, '0' + v);\n"
        "        len = i32toa(buf, v); return js_new_string8_len(ctx, buf, len); }"
    )
    if patched.count(old_int_to_str) != 1:
        raise ValueError("review JS_ToStringInternal int anchor")
    patched = patched.replace(old_int_to_str, new_int_to_str, 1)
    fixes.append(
        dict(
            commit=MAP_HASH_COMMIT,
            summary="Mix pointer and numeric keys before narrowing to the existing uint32 Map hash",
            adaptation="Bellard uint64 multiply/high-word mixing; preserve SameValueZero(-0/+0), NG tables, masks, equality and ordered record list",
        )
    )
from keyed_async import core_overlay as keyed_async_overlay

patched = keyed_async_overlay(patched)
fixes.append(
    dict(
        mechanism="Unified Map/Set string-key hash with short rope flattening and capability-free ordinary async output",
        sources=["src/common/value/map-string-keys.inc", "src/common/promise/async-output.inc"],
    )
)
if args.realm_isolation:
    from realm_isolation import core_overlay as realm_isolation_overlay

    patched = realm_isolation_overlay(patched)
    fixes.append(
        dict(
            mechanism="Promise reaction jobs queue in the handler's realm; C data functions switch to their owning realm on call",
            source="src/common/call/realm-isolation.inc",
            line_count_preserved=True,
        )
    )
if args.property_ic:
    from property_ic import core_overlay

    patched = core_overlay(patched)
    from closure_templates import core_overlay as closure_overlay

    patched = closure_overlay(patched, text)
    fixes.append(
        dict(
            mechanism="Context-owned initial length/name shape for unnamed C-data and Promise resolving functions",
            private_layout="Append one ordinary owned shape edge and cached policy after closure context storage; old offsets unchanged",
            source="src/common/function/internal-function-template.inc",
            ablation="QJS_DISABLE_INTERNAL_FUNCTION_TEMPLATE presence; cached per context; named functions retain original creation",
        )
    )
    fixes.append(
        dict(
            mechanism="Interp by-id IC adapted to NG shape COW and RC/GC",
            private_layout="Append bytecode IC pointer and runtime prototype epoch/mode; all original field offsets unchanged",
            source="src/common/property/property-ic.inc",
        )
    )
if args.hybrid_gc:
    from hybrid_gc import core_overlay as hybrid_gc_overlay

    patched = hybrid_gc_overlay(patched)
    fixes.append(
        dict(
            mechanism="Hybrid RC + generational partial cycle GC + synchronous iterative fast RC",
            private_layout="Reorder JSGCObjectHeader before JSRuntime and append hybrid GC / fast-free state; all original offsets unchanged",
            source="src/common/memory/hybrid-gc.inc",
            ablation="QJS_DISABLE_HYBRID_GC / QJS_DISABLE_PARTIAL_CYCLE / QJS_DISABLE_FAST_RC",
        )
    )

# Apply after the optional hybrid threshold hook, preserving upstream line numbers.
limit_set = "void JS_SetMemoryLimit(JSRuntime *rt, size_t limit)\n{\n    rt->malloc_state.malloc_limit = limit;"
if patched.count(limit_set) != 1:
    raise ValueError("review JS_SetMemoryLimit fast pool hook")
patched = patched.replace(
    limit_set,
    "static void qjs_drain_idle_fast_pools(JSRuntime *); "
    + limit_set
    + " if (limit && rt->fast_pools) qjs_drain_idle_fast_pools(rt);",
)

# A small borrowed compiler view; all analyses compile in a separate C TU.
compiler_marker = "\n\n/* create a function object from a function definition. The function"
assert patched.count(compiler_marker) == 1
compiler_declaration = (
    "extern void JS_CompilerFunctionPlan(JSContext *, void *);"
    if args.external_compiler_plan
    else '#include "src/common/bytecode/compiler-plan-shim.inc"'
)
patched = patched.replace(
    compiler_marker,
    "\n"
    + compiler_declaration
    + "\n/* create a function object from a function definition. The function",
    1,
)
compiler_start = patched.index(
    "static JSValue js_create_function(JSContext *ctx, JSFunctionDef *fd)"
)
compiler_end = patched.index("\n}\n", compiler_start) + 3
compiler_body = patched[compiler_start:compiler_end]
compiler_resolve = "    if (resolve_labels(ctx, fd))"
assert compiler_body.count(compiler_resolve) == 1
compiler_entry = (
    "JS_CompilerFunctionPlan" if args.external_compiler_plan else "js_compiler_bytecode_plan"
)
compiler_guard = "if (!qjs_debug_script_registry(ctx->rt)) " if args.debugger else ""
compiler_body = compiler_body.replace(
    compiler_resolve,
    "    " + compiler_guard + compiler_entry + "(ctx, fd); if (resolve_labels(ctx, fd))",
    1,
)
patched = patched[:compiler_start] + compiler_body + patched[compiler_end:]
fixes.append(
    dict(
        mechanism="Independent compiler TU for bounded lexical proof and first-entry sentinel removal",
        source="src/common/bytecode/compiler-plan.c",
        retained_runtime_metadata_bytes=0,
        original_resolve_labels_body=True,
    )
)

# One isolated C helper; retain original source lines and all root inputs.
spread_marker = "\n\n/* argv[] is modified if (flags & JS_CALL_FLAG_COPY_ARGV) = 0. */\nstatic JSValue JS_CallInternal(JSContext *caller_ctx,"
assert patched.count(spread_marker) == 1
patched = patched.replace(
    spread_marker,
    '\n#include "src/common/call/core-spread-call.inc"\n/* argv[] is modified if (flags & JS_CALL_FLAG_COPY_ARGV) = 0. */\nstatic JSValue JS_CallInternal(JSContext *caller_ctx,',
    1,
)
spread_start = patched.index("        CASE(OP_array_from):")
spread_end = patched.index("\n        CASE(", spread_start + 1)
spread_body = patched[spread_start:spread_end]
spread_old = "                call_argc = get_u16(pc);"
spread_new = "                call_argc = get_u16(pc); if (call_argc <= CORE_SPREAD_ARGV_CAP && b->byte_code_buf + b->byte_code_len - pc > 2 && ((pc[2] >= OP_push_0 && pc[2] <= OP_push_i16) || pc[2] == OP_push_i32) && (i = js_core_spread_call(ctx, b, sf, pc, sp))) { call_argc = i > 0 ? i : -i; pc += call_argc & 255; sp -= (unsigned)call_argc >> 8; if (i < 0) goto exception; BREAK; }"
assert spread_body.count(spread_old) == 1
spread_body = spread_body.replace(spread_old, spread_new, 1)
patched = patched[:spread_start] + spread_body + patched[spread_end:]
fixes.append(
    dict(
        mechanism="Guarded C prefix+single dense-array spread into normal const-argv call",
        source="src/common/call/core-spread-call.inc",
        ablation="QJS_DISABLE_CORE_SPREAD_CALL presence;cached process-wide when atomics exist",
    )
)

# The persistent-frame and debugger interpreters both derive their opcode
# bodies from this loop. Install the class-method hook before either copy.
_method_old = """                ret = js_method_set_properties(ctx, sp[-1], atom, flags, obj);
                if (ret >= 0) {"""
_method_new = """                ret = !is_computed && !(flags & JS_PROP_ENUMERABLE) && op_flags == OP_DEFINE_METHOD_METHOD ? qjs_try_defer_method(ctx, obj, atom, value) : 0;
                if (!ret && (ret = js_method_set_properties(ctx, sp[-1], atom, flags, obj)) >= 0) {"""
if patched.count(_method_old) != 1:
    raise ValueError("define_method anchor changed")
patched = patched.replace(_method_old, _method_new, 1)

if args.coroutine_segments:
    from cvm_segments_c import core_overlay as coroutine_overlay

    patched = coroutine_overlay(patched, text, root, args.build_root)
    fixes.append(
        dict(
            mechanism="Derived persistent-frame interpreter input; original compiler TU unchanged",
            source="src/common/call/cvm-native-segments.inc",
        )
    )

turbo_anchor = "\n\n#undef malloc\n#undef free\n#undef realloc\n"
if patched.count(turbo_anchor) != 1:
    raise ValueError("turbo runtime API anchor changed")
patched = patched.replace(
    turbo_anchor,
    '\n#include "src/common/internal/turbo-runtime.inc"\n#undef malloc\n#undef free\n#undef realloc\n',
    1,
)
fixes.append(
    dict(
        mechanism="Explicit QuickJS-Turbo runtime configuration, IC purge and diagnostic API",
        source="src/common/internal/turbo-runtime.inc",
    )
)

# Guard empty ArrayBuffer TypedArray view updates against NULL pointer arithmetic (UBSan).
abuf_view_old = (
    "        if (ta->track_rab) {\n"
    "            if (len >= (int64_t)ta->offset + size_elem) {\n"
    "                p->u.array.count = (len - ta->offset) >> size_log2;\n"
    "                p->u.array.u.ptr = &data[ta->offset];\n"
    "            }\n"
    "        } else {\n"
    "            if (len >= (int64_t)ta->offset + ta->length) {\n"
    "                p->u.array.count = ta->length >> size_log2;\n"
    "                p->u.array.u.ptr = &data[ta->offset];\n"
    "            }\n"
    "        }"
)
abuf_view_new = (
    "        if (ta->track_rab) {\n"
    "            if (len >= (int64_t)ta->offset + size_elem) {\n"
    "                p->u.array.count = (len - ta->offset) >> size_log2;\n"
    "                p->u.array.u.ptr = data ? data + ta->offset : NULL;\n"
    "            }\n"
    "        } else {\n"
    "            if (len >= (int64_t)ta->offset + ta->length) {\n"
    "                p->u.array.count = ta->length >> size_log2;\n"
    "                p->u.array.u.ptr = data ? data + ta->offset : NULL;\n"
    "            }\n"
    "        }"
)
if patched.count(abuf_view_old) != 1:
    raise ValueError("array buffer view update anchor changed")
patched = patched.replace(abuf_view_old, abuf_view_new, 1)
fixes.append(
    dict(
        mechanism="Guard empty ArrayBuffer view updates against NULL pointer offset UB",
        source="quickjs.c:js_array_buffer_update_typed_arrays",
    )
)

# Deduplicate shared aliased ArrayBuffer backing stores in JS_ComputeMemoryUsage.
mem_usage_head_old = (
    "void JS_ComputeMemoryUsage(JSRuntime *rt, JSMemoryUsage *s)\n"
    "{\n"
    "    struct list_head *el, *el1;\n"
    "    int i;\n"
    "    JSMemoryUsage_helper mem = { 0 }, *hp = &mem;"
)
mem_usage_head_new = (
    "static bool qjs_array_buffer_is_alias(const JSArrayBuffer *abuf); static void qjs_array_buffer_compute_memory_usage(const JSArrayBuffer *abuf, JSMemoryUsage *s, bool *any_alias);\n"
    "static void qjs_array_buffer_clear_memory_usage_marks(JSRuntime *rt);\n"
    "void JS_ComputeMemoryUsage(JSRuntime *rt, JSMemoryUsage *s) { struct list_head *el, *el1;\n"
    "    int i; bool any_alias = false;\n"
    "    JSMemoryUsage_helper mem = { 0 }, *hp = &mem;"
)
assert mem_usage_head_old.count("\n") == mem_usage_head_new.count("\n")
if patched.count(mem_usage_head_old) != 1:
    raise ValueError("JS_ComputeMemoryUsage head anchor changed")
patched = patched.replace(mem_usage_head_old, mem_usage_head_new, 1)

mem_usage_abuf_old = (
    "        case JS_CLASS_ARRAY_BUFFER:      /* u.array_buffer */\n"
    "        case JS_CLASS_SHARED_ARRAY_BUFFER: /* u.array_buffer */\n"
    "            {\n"
    "                JSArrayBuffer *abuf = p->u.array_buffer;\n"
    "                if (abuf) {\n"
    "                    s->memory_used_count += 1;\n"
    "                    s->memory_used_size += sizeof(*abuf);\n"
    "                    if (abuf->data) {\n"
    "                        s->memory_used_count += 1;\n"
    "                        s->memory_used_size += abuf->byte_length;\n"
    "                    }\n"
    "                }\n"
    "            }\n"
    "            break;"
)
mem_usage_abuf_new = (
    "        case JS_CLASS_ARRAY_BUFFER:      /* u.array_buffer */\n"
    "        case JS_CLASS_SHARED_ARRAY_BUFFER: /* u.array_buffer */\n"
    "            {\n"
    "                JSArrayBuffer *abuf = p->u.array_buffer;\n"
    "                if (abuf) {\n"
    "                    /* deduplicated alias accounting */\n"
    "                    qjs_array_buffer_compute_memory_usage(\n"
    "                        abuf,\n"
    "                        s,\n"
    "                        &any_alias\n"
    "                    );\n"
    "                }\n"
    "            }\n"
    "            break;"
)
assert mem_usage_abuf_old.count("\n") == mem_usage_abuf_new.count("\n")
if patched.count(mem_usage_abuf_old) != 1:
    raise ValueError("JS_ComputeMemoryUsage ArrayBuffer anchor changed")
patched = patched.replace(mem_usage_abuf_old, mem_usage_abuf_new, 1)

mem_usage_tail_old = "    s->obj_size += s->obj_count * sizeof(JSObject);"
mem_usage_tail_new = "    if (unlikely(any_alias)) qjs_array_buffer_clear_memory_usage_marks(rt); s->obj_size += s->obj_count * sizeof(JSObject);"
if patched.count(mem_usage_tail_old) != 1:
    raise ValueError("JS_ComputeMemoryUsage tail anchor changed")
patched = patched.replace(mem_usage_tail_old, mem_usage_tail_new, 1)
fixes.append(
    dict(
        mechanism="Deduplicate aliased ArrayBuffer backing store bytes in JS_ComputeMemoryUsage",
        source="quickjs.c:JS_ComputeMemoryUsage",
    )
)

# Make ArrayBuffer.prototype.transfer atomically OOM-safe across default, external, and aliased buffers.
abuf_transfer_old = (
    "    /* create an empty AB */\n"
    "    if (new_len == 0) {\n"
    "        JS_DetachArrayBuffer(ctx, this_val);\n"
    "        ret = js_array_buffer_constructor2(ctx, JS_UNDEFINED, 0, pmax_len,\n"
    "                                           JS_CLASS_ARRAY_BUFFER);\n"
    "        goto fini;\n"
    "    }\n"
    "    bs = abuf->data;\n"
    "    old_len = abuf->byte_length;\n"
    "    realloc_func = abuf->realloc_func;\n"
    "    opaque = abuf->opaque;\n"
    "    /* if length mismatch, realloc. Otherwise, use the same backing buffer. */\n"
    "    if (new_len != old_len) {\n"
    "        if (!realloc_func)\n"
    '            return JS_ThrowTypeError(ctx, "array buffer is not resizable");\n'
    "        /* XXX: we are currently limited to 2 GB; check before reallocating,\n"
    "           new_len does not necessarily fit in a size_t */\n"
    "        if (new_len > INT32_MAX)\n"
    '            return JS_ThrowRangeError(ctx, "invalid array buffer length");\n'
    "        new_bs = realloc_func(ctx->rt, opaque, bs, new_len);\n"
    "        if (!new_bs)\n"
    "            return JS_ThrowOutOfMemory(ctx);\n"
    "        bs = new_bs;\n"
    "        if (new_len > old_len)\n"
    "            memset(bs + old_len, 0, new_len - old_len);\n"
    "    }\n"
    "    /* neuter the source */\n"
    "    abuf->data = NULL;\n"
    "    abuf->byte_length = 0;\n"
    "    abuf->detached = true;\n"
    "    abuf->realloc_func = NULL;\n"
    "    abuf->opaque = NULL;\n"
    "    js_array_buffer_update_typed_arrays(abuf);\n"
    "    ret = js_array_buffer_constructor3(ctx, JS_UNDEFINED, new_len, pmax_len,\n"
    "                                       JS_CLASS_ARRAY_BUFFER, bs,\n"
    "                                       realloc_func, opaque,\n"
    "                                       /*alloc_flag*/false);"
)
abuf_transfer_new = (
    "    /* create an empty AB (detach source only after destination succeeds) */\n"
    "    if (new_len == 0) {\n"
    "        ret = js_array_buffer_constructor2(ctx, JS_UNDEFINED, 0, pmax_len,\n"
    "                                           JS_CLASS_ARRAY_BUFFER);\n"
    "        if (!JS_IsException(ret)) JS_DetachArrayBuffer(ctx, this_val);\n"
    "        goto fini;\n"
    "    }\n"
    "    bs = abuf->data;\n"
    "    old_len = abuf->byte_length;\n"
    "    realloc_func = abuf->realloc_func;\n"
    "    opaque = abuf->opaque;\n"
    "    if (qjs_array_buffer_is_alias(abuf)) { if (new_len != old_len || magic == JS_ARRAY_BUFFER_TRANSFER_TO_IMMUTABLE) { ret = js_array_buffer_constructor2(ctx, JS_UNDEFINED, new_len, pmax_len, JS_CLASS_ARRAY_BUFFER); if (JS_IsException(ret)) return ret; if (bs && old_len > 0) { JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER); memcpy(dest->data, bs, (size_t)(new_len < old_len ? new_len : old_len)); } JS_DetachArrayBuffer(ctx, this_val); } else { ret = js_array_buffer_constructor3(ctx, JS_UNDEFINED, new_len, pmax_len, JS_CLASS_ARRAY_BUFFER, bs, realloc_func, opaque, false); if (JS_IsException(ret)) return ret; abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true; abuf->realloc_func = NULL; abuf->opaque = NULL; js_array_buffer_update_typed_arrays(abuf); } goto fini; }\n"
    "    if (new_len != old_len) {\n"
    '        if (!realloc_func) return JS_ThrowTypeError(ctx, "array buffer is not resizable"); if (new_len > INT32_MAX) return JS_ThrowRangeError(ctx, "invalid array buffer length");\n'
    "        ret = js_array_buffer_constructor3(ctx, JS_UNDEFINED, new_len, pmax_len, JS_CLASS_ARRAY_BUFFER, (uint8_t *)1, realloc_func, NULL, false);\n"
    "        if (JS_IsException(ret))\n"
    "            return ret;\n"
    "        abuf->in_realloc = 1; new_bs = realloc_func(ctx->rt, opaque, bs, new_len); abuf->in_realloc = 0;\n"
    "        if (!new_bs) {\n"
    "            JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER);\n"
    "            dest->data = NULL; dest->byte_length = 0; dest->detached = true; dest->realloc_func = NULL; dest->opaque = NULL;\n"
    "            JS_FreeValue(ctx, ret);\n"
    "            return JS_ThrowOutOfMemory(ctx);\n"
    "        }\n"
    "        bs = new_bs;\n"
    "        if (new_len > old_len)\n"
    "            memset(bs + old_len, 0, new_len - old_len);\n"
    "        { JSArrayBuffer *dest = JS_GetOpaque(ret, JS_CLASS_ARRAY_BUFFER);\n"
    "          dest->data = bs; dest->opaque = opaque; }\n"
    "    } else {\n"
    "        ret = js_array_buffer_constructor3(ctx, JS_UNDEFINED, new_len, pmax_len,\n"
    "                                           JS_CLASS_ARRAY_BUFFER, bs,\n"
    "                                           realloc_func, opaque, false);\n"
    "        if (JS_IsException(ret)) return ret;\n"
    "    }\n"
    "    abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true;\n"
    "    abuf->realloc_func = NULL; abuf->opaque = NULL; js_array_buffer_update_typed_arrays(abuf);"
)
assert abuf_transfer_old.count("\n") == abuf_transfer_new.count("\n")
if patched.count(abuf_transfer_old) != 1:
    raise ValueError("array buffer transfer anchor changed")
patched = patched.replace(abuf_transfer_old, abuf_transfer_new, 1)

# Non-reentrant external ArrayBuffer callback lock & pre-callback TypedArray view invalidation
# (applies across all backends including PORTABLE and WASM32_TURBO).
for _ab_old, _ab_new, _ab_label in (
    (
        "    uint8_t shared; /* if shared, the array buffer cannot be detached */",
        "    uint8_t shared; uint8_t in_realloc; /* non-reentrant callback lock */",
        "JSArrayBuffer in_realloc field",
    ),
    (
        "    abuf->shared = (class_id == JS_CLASS_SHARED_ARRAY_BUFFER);",
        "    abuf->shared = (class_id == JS_CLASS_SHARED_ARRAY_BUFFER); abuf->in_realloc = 0;",
        "JSArrayBuffer in_realloc init",
    ),
    (
        "        if (abuf->shared && rt->sab_funcs.sab_free) {\n"
        "            rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, abuf->data);\n"
        "        } else {\n"
        "            if (abuf->realloc_func)\n"
        "                abuf->realloc_func(rt, abuf->opaque, abuf->data, 0);\n"
        "        }",
        "        { uint8_t _sh = abuf->shared, *_dt = abuf->data; JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func; void *_op = abuf->opaque;\n"
        "          p->u.array_buffer = NULL; abuf->data = NULL; abuf->byte_length = 0; abuf->detached = true; abuf->realloc_func = NULL; abuf->opaque = NULL;\n"
        "          if (_sh && rt->sab_funcs.sab_free) rt->sab_funcs.sab_free(rt->sab_funcs.sab_opaque, _dt);\n"
        "          else if (_rf) { abuf->in_realloc = 1; _rf(rt, _op, _dt, 0); abuf->in_realloc = 0; }\n"
        "          (void)0;\n"
        "        }",
        "js_array_buffer_finalizer non-reentrant free",
    ),
    (
        "    if (!abuf || abuf->detached)\n"
        "        return;\n"
        "    if (abuf->realloc_func) {\n"
        "        abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, 0);\n"
        "        /* The backing data has been released. Do not release it again when\n"
        "           the detached ArrayBuffer object is later finalized. */\n"
        "        abuf->realloc_func = NULL;\n"
        "        abuf->opaque = NULL;\n"
        "    }\n"
        "    abuf->data = NULL;\n"
        "    abuf->byte_length = 0;\n"
        "    abuf->detached = true;\n\n"
        "    list_for_each(el, &abuf->array_list) {\n"
        "        JSTypedArray *ta;\n"
        "        JSObject *p;\n\n"
        "        ta = list_entry(el, JSTypedArray, link);\n"
        "        p = ta->obj;\n"
        "        /* Note: the typed array length and offset fields are not modified */\n"
        "        if (p->class_id != JS_CLASS_DATAVIEW) {\n"
        "            p->u.array.count = 0;\n"
        "            p->u.array.u.ptr = NULL;\n"
        "        }\n"
        "    }",
        "    if (!abuf || abuf->detached || abuf->in_realloc)\n"
        "        return;\n"
        "    { JSReallocArrayBufferDataFunc *_rf = abuf->realloc_func;\n"
        "      void *_op = abuf->opaque;\n"
        "      uint8_t *_dt = abuf->data;\n"
        "      abuf->realloc_func = NULL;\n"
        "      abuf->opaque = NULL;\n"
        "      abuf->data = NULL;\n"
        "      abuf->byte_length = 0;\n"
        "      abuf->detached = true;\n"
        "      list_for_each(el, &abuf->array_list) {\n"
        "          JSTypedArray *ta = list_entry(el, JSTypedArray, link);\n"
        "          JSObject *p = ta->obj;\n"
        "          if (p->class_id != JS_CLASS_DATAVIEW) {\n"
        "              p->u.array.count = 0;\n"
        "              p->u.array.u.ptr = NULL;\n"
        "          }\n"
        "      }\n"
        "      if (_rf) {\n"
        "          JSValue _keep = JS_DupValue(ctx, obj);\n"
        "          abuf->in_realloc = 1;\n"
        "          _rf(ctx->rt, _op, _dt, 0);\n"
        "          abuf->in_realloc = 0;\n"
        "          JS_FreeValue(ctx, _keep);\n"
        "      } }",
        "JS_DetachArrayBuffer non-reentrant pre-invalidation",
    ),
    (
        "        data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data,\n"
        "                                  max_int(len, 1));\n"
        "        if (!data)\n"
        "            return JS_ThrowOutOfMemory(ctx);",
        '        if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer resize is not reentrant");\n'
        "        abuf->in_realloc = 1; data = abuf->realloc_func(ctx->rt, abuf->opaque, abuf->data, max_int(len, 1)); abuf->in_realloc = 0;\n"
        "        if (!data)\n"
        "            return JS_ThrowOutOfMemory(ctx);",
        "js_array_buffer_resize non-reentrant lock",
    ),
    (
        "    if (abuf->detached)\n"
        "        return JS_ThrowTypeErrorDetachedArrayBuffer(ctx);\n"
        "    pmax_len = NULL;",
        "    if (abuf->detached) return JS_ThrowTypeErrorDetachedArrayBuffer(ctx);\n"
        '    if (unlikely(abuf->in_realloc)) return JS_ThrowTypeError(ctx, "ArrayBuffer transfer is not reentrant");\n'
        "    pmax_len = NULL;",
        "js_array_buffer_transfer non-reentrant lock",
    ),
):
    assert _ab_old.count("\n") == _ab_new.count("\n"), _ab_label
    if patched.count(_ab_old) != 1:
        raise ValueError(f"{_ab_label} anchor changed (count={patched.count(_ab_old)})")
    patched = patched.replace(_ab_old, _ab_new, 1)
fixes.append(
    dict(
        mechanism="Atomically OOM-safe and external/aliased-safe ArrayBuffer.prototype.transfer",
        source="quickjs.c:js_array_buffer_transfer",
    )
)

# Wave F1.1: Shape-backed zero-copy for..in iterator (no JSPropertyEnum[] / enum_obj shape rebuild).
for_in_struct_old = "    uint32_t array_length;\n    uint32_t idx;\n} JSForInIterator;"
for_in_struct_new = (
    "    uint32_t array_length;\n    uint32_t idx; struct JSShape *fast_shape;\n} JSForInIterator;"
)
if patched.count(for_in_struct_old) != 1:
    raise ValueError("JSForInIterator struct anchor changed")
patched = patched.replace(for_in_struct_old, for_in_struct_new, 1)

for_in_gc_old = (
    "static void js_for_in_iterator_finalizer(JSRuntime *rt, JSValueConst val)\n"
    "{\n"
    "    JSObject *p = JS_VALUE_GET_OBJ(val);\n"
    "    JSForInIterator *it = p->u.for_in_iterator;\n"
    "    JS_FreeValueRT(rt, it->obj);\n"
    "    js_free_rt(rt, it);\n"
    "}\n"
    "\n"
    "static void js_for_in_iterator_mark(JSRuntime *rt, JSValueConst val,\n"
    "                                JS_MarkFunc *mark_func)\n"
    "{\n"
    "    JSObject *p = JS_VALUE_GET_OBJ(val);\n"
    "    JSForInIterator *it = p->u.for_in_iterator;\n"
    "    JS_MarkValue(rt, it->obj, mark_func);\n"
    "}"
)
for_in_gc_new = (
    "static void js_for_in_iterator_finalizer(JSRuntime *rt, JSValueConst val)\n"
    "{\n"
    "    JSObject *p = JS_VALUE_GET_OBJ(val);\n"
    "    JSForInIterator *it = p->u.for_in_iterator;\n"
    "    if (it->fast_shape) js_free_shape(rt, it->fast_shape); JS_FreeValueRT(rt, it->obj);\n"
    "    js_free_rt(rt, it);\n"
    "}\n"
    "\n"
    "static void js_for_in_iterator_mark(JSRuntime *rt, JSValueConst val,\n"
    "                                JS_MarkFunc *mark_func)\n"
    "{\n"
    "    JSObject *p = JS_VALUE_GET_OBJ(val);\n"
    "    JSForInIterator *it = p->u.for_in_iterator;\n"
    "    if (it->fast_shape) mark_func(rt, &it->fast_shape->header); JS_MarkValue(rt, it->obj, mark_func);\n"
    "}"
)
assert for_in_gc_old.count("\n") == for_in_gc_new.count("\n")
if patched.count(for_in_gc_old) != 1:
    raise ValueError("js_for_in_iterator finalizer/mark anchor changed")
patched = patched.replace(for_in_gc_old, for_in_gc_new, 1)

for_in_build_old = "static JSValue build_for_in_iterator(JSContext *ctx, JSValue obj)\n{\n"
for_in_build_new = (
    "static int qjs_build_for_in_fast(JSContext *ctx, JSForInIterator *it, JSValueConst obj);\n"
    "static JSValue build_for_in_iterator(JSContext *ctx, JSValue obj) {\n"
)
assert for_in_build_old.count("\n") == for_in_build_new.count("\n")
if patched.count(for_in_build_old) != 1:
    raise ValueError("build_for_in_iterator header anchor changed")
patched = patched.replace(for_in_build_old, for_in_build_new, 1)

for_in_init_old = (
    "    it->is_array = false;\n"
    "    it->obj = obj;\n"
    "    it->idx = 0;\n"
    "    p = JS_VALUE_GET_OBJ(enum_obj);\n"
    "    p->u.for_in_iterator = it;\n"
    "\n"
    "    if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED)\n"
    "        return enum_obj;"
)
for_in_init_new = (
    "    it->is_array = false;\n"
    "    it->obj = obj;\n"
    "    it->idx = 0; it->fast_shape = NULL;\n"
    "    p = JS_VALUE_GET_OBJ(enum_obj);\n"
    "    p->u.for_in_iterator = it;\n"
    "\n"
    "    if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED || qjs_build_for_in_fast(ctx, it, obj) > 0)\n"
    "        return enum_obj;"
)
assert for_in_init_old.count("\n") == for_in_init_new.count("\n")
if patched.count(for_in_init_old) != 1:
    raise ValueError("build_for_in_iterator init anchor changed")
patched = patched.replace(for_in_init_old, for_in_init_new, 1)

for_in_next_old = (
    "        } else {\n"
    "            JSShape *sh = p->shape;\n"
    "            JSShapeProperty *prs;\n"
    "            if (it->idx >= sh->prop_count)\n"
    "                goto done;\n"
    "            prs = &get_shape_prop(sh)[it->idx];\n"
    "            prop = prs->atom;\n"
    "            it->idx++;\n"
    "            if (prop == JS_ATOM_NULL || !(prs->flags & JS_PROP_ENUMERABLE))\n"
    "                continue;\n"
    "        }"
)
for_in_next_new = (
    "        } else {\n"
    "            JSShape *fast_sh = it->fast_shape; JSShape *sh = fast_sh ? fast_sh : p->shape;\n"
    "            JSShapeProperty *prs;\n"
    "            if (it->idx >= sh->prop_count)\n"
    "                goto done;\n"
    "            prs = &get_shape_prop(sh)[it->idx];\n"
    "            prop = prs->atom;\n"
    "            it->idx++;\n"
    "            if (prop == JS_ATOM_NULL || !(prs->flags & JS_PROP_ENUMERABLE) || (fast_sh && !__JS_AtomIsTaggedInt(prop) && ctx->rt->atom_array[prop]->atom_type != JS_ATOM_TYPE_STRING))\n"
    "                continue;\n"
    "            if (fast_sh && JS_VALUE_GET_TAG(it->obj) == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(it->obj)->shape == fast_sh) break; }"
)
assert for_in_next_old.count("\n") == for_in_next_new.count("\n")
if patched.count(for_in_next_old) != 1:
    raise ValueError("js_for_in_next anchor changed")
patched = patched.replace(for_in_next_old, for_in_next_new, 1)

# Wave F1.4: JS_CopyDataProperties ordinary-object shape fast path.
copy_props_old = (
    "static __exception int JS_CopyDataProperties(JSContext *ctx,\n"
    "                                             JSValue target,\n"
    "                                             JSValue source,\n"
    "                                             JSValue excluded,\n"
    "                                             bool setprop)\n"
    "{\n"
)
copy_props_new = (
    "static int qjs_copy_data_properties_fast(JSContext *ctx, JSValue target, JSValue source, bool setprop);\n"
    "static __exception int JS_CopyDataProperties(JSContext *ctx,\n"
    "                                             JSValue target,\n"
    "                                             JSValue source,\n"
    "                                             JSValue excluded,\n"
    "                                             bool setprop) {\n"
)
assert copy_props_old.count("\n") == copy_props_new.count("\n")
if patched.count(copy_props_old) != 1:
    raise ValueError("JS_CopyDataProperties header anchor changed")
patched = patched.replace(copy_props_old, copy_props_new, 1)

copy_props_body_old = "    if (JS_VALUE_GET_TAG(source) != JS_TAG_OBJECT)\n        return 0;\n"
copy_props_body_new = (
    "    if (JS_VALUE_GET_TAG(source) != JS_TAG_OBJECT) return 0;\n"
    "    if (JS_VALUE_GET_TAG(excluded) != JS_TAG_OBJECT) { int fast_r = qjs_copy_data_properties_fast(ctx, target, source, setprop); if (fast_r != 0) return fast_r < 0 ? -1 : 0; }\n"
)
assert copy_props_body_old.count("\n") == copy_props_body_new.count("\n")
if patched.count(copy_props_body_old) != 1:
    raise ValueError("JS_CopyDataProperties body anchor changed")
patched = patched.replace(copy_props_body_old, copy_props_body_new, 1)

# Wave F1.3: String.prototype.split(1-byte) memchr + direct fast-array fast path.
split_head_old = (
    "static JSValue js_string_split(JSContext *ctx, JSValueConst this_val,\n"
    "                               int argc, JSValueConst *argv)\n"
    "{\n"
)
split_head_new = (
    "static int qjs_string_split_single_byte_fast(JSContext *ctx, JSString *sp, uint8_t sep, uint32_t lim, JSValue A); static int qjs_string_split_empty_fast(JSContext *ctx, JSString *sp, uint32_t lim, JSValue A);\n"
    "static JSValue js_string_split(JSContext *ctx, JSValueConst this_val,\n"
    "                               int argc, JSValueConst *argv) {\n"
)
assert split_head_old.count("\n") == split_head_new.count("\n")
if patched.count(split_head_old) != 1:
    raise ValueError("js_string_split header anchor changed")
patched = patched.replace(split_head_old, split_head_new, 1)

split_loop_old = "    q = p;\n    for (q = p; (q += !r) <= s - r - !r; q = p = e + r) {"
split_loop_new = (
    "    if (r == 1 && !sp->is_wide_char && !rp->is_wide_char) { if (qjs_string_split_single_byte_fast(ctx, sp, str8(rp)[0], lim, A) < 0) goto exception; goto done; } if (r == 0 && !sp->is_wide_char) { if (qjs_string_split_empty_fast(ctx, sp, lim, A) < 0) goto exception; goto done; } q = p;\n"
    "    for (q = p; (q += !r) <= s - r - !r; q = p = e + r) {"
)
assert split_loop_old.count("\n") == split_loop_new.count("\n")
if patched.count(split_loop_old) != 1:
    raise ValueError("js_string_split loop anchor changed")
patched = patched.replace(split_loop_old, split_loop_new, 1)

# Wave F1.2: String.prototype.toLowerCase / toUpperCase ASCII zero-alloc fast path.
tolower_old = (
    "static JSValue js_string_toLowerCase(JSContext *ctx, JSValueConst this_val,\n"
    "                                     int argc, JSValueConst *argv, int to_lower)\n"
    "{\n"
    "    JSValue val;\n"
    "    StringBuffer b_s, *b = &b_s;\n"
    "    JSString *p;\n"
    "    int i, c, j, l;\n"
    "    uint32_t res[LRE_CC_RES_LEN_MAX];\n"
    "\n"
    "    val = JS_ToStringCheckObject(ctx, this_val);\n"
    "    if (JS_IsException(val))\n"
    "        return val;\n"
    "    p = JS_VALUE_GET_STRING(val);\n"
    "    if (p->len == 0)\n"
    "        return val;"
)
tolower_new = (
    "static JSValue qjs_string_ascii_case_fast(JSContext *ctx, JSValue val, int to_lower);\n"
    "static JSValue js_string_toLowerCase(JSContext *ctx, JSValueConst this_val,\n"
    "                                     int argc, JSValueConst *argv, int to_lower) {\n"
    "    JSValue val;\n"
    "    StringBuffer b_s, *b = &b_s;\n"
    "    JSString *p;\n"
    "    int i, c, j, l;\n"
    "    uint32_t res[LRE_CC_RES_LEN_MAX];\n"
    "\n"
    "    val = JS_ToStringCheckObject(ctx, this_val);\n"
    "    if (JS_IsException(val))\n"
    "        return val;\n"
    "    p = JS_VALUE_GET_STRING(val);\n"
    "    if (p->len == 0) return val;\n"
    "    { JSValue fast_v = qjs_string_ascii_case_fast(ctx, val, to_lower); if (!JS_IsUndefined(fast_v)) return fast_v; }"
)
assert tolower_old.count("\n") == tolower_new.count("\n")
if patched.count(tolower_old) != 1:
    raise ValueError("js_string_toLowerCase anchor changed")
patched = patched.replace(tolower_old, tolower_new, 1)

fixes.append(
    dict(
        mechanism="Wave F1 common-C fast paths (shape for..in, ASCII case, 1-byte split, ordinary CopyDataProperties)",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Wave F3.1: ES2022 #private field TLS slot cache and hashed-shape define transition.
priv_old = (
    "static int JS_DefinePrivateField(JSContext *ctx, JSValueConst obj,\n"
    "                                 JSValue name, JSValue val)\n"
    "{\n"
    "    JSObject *p;\n"
    "    JSShapeProperty *prs;\n"
    "    JSProperty *pr;\n"
    "    JSAtom prop;\n"
    "\n"
    "    if (unlikely(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)) {\n"
    "        JS_ThrowTypeErrorNotAnObject(ctx);\n"
    "        goto fail;\n"
    "    }\n"
    "    /* safety check */\n"
    "    if (unlikely(JS_VALUE_GET_TAG(name) != JS_TAG_SYMBOL)) {\n"
    "        JS_ThrowTypeErrorNotASymbol(ctx);\n"
    "        goto fail;\n"
    "    }\n"
    "    prop = js_symbol_to_atom(ctx, name);\n"
    "    p = JS_VALUE_GET_OBJ(obj);\n"
    "    if (unlikely(!p->extensible)) {\n"
    '        JS_ThrowTypeError(ctx, "object is not extensible");\n'
    "        goto fail;\n"
    "    }\n"
    "    prs = find_own_property(&pr, p, prop);"
)
priv_new = (
    "static int qjs_priv_field_define_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue val); static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out); static bool qjs_priv_field_set_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue val);\n"
    "static int JS_DefinePrivateField(JSContext *ctx, JSValueConst obj,\n"
    "                                 JSValue name, JSValue val) {\n"
    "    JSObject *p;\n"
    "    JSShapeProperty *prs;\n"
    "    JSProperty *pr;\n"
    "    JSAtom prop;\n"
    "\n"
    "    if (unlikely(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT)) {\n"
    "        JS_ThrowTypeErrorNotAnObject(ctx);\n"
    "        goto fail;\n"
    "    }\n"
    "    /* safety check */\n"
    "    if (unlikely(JS_VALUE_GET_TAG(name) != JS_TAG_SYMBOL)) {\n"
    "        JS_ThrowTypeErrorNotASymbol(ctx);\n"
    "        goto fail;\n"
    "    }\n"
    "    prop = js_symbol_to_atom(ctx, name);\n"
    "    p = JS_VALUE_GET_OBJ(obj);\n"
    "    if (unlikely(!p->extensible)) {\n"
    '        JS_ThrowTypeError(ctx, "object is not extensible");\n'
    "        goto fail;\n"
    "    }\n"
    "    { int fast_r = qjs_priv_field_define_fast(ctx, p, prop, val); if (fast_r != 0) return fast_r < 0 ? -1 : 0; } prs = find_own_property(&pr, p, prop);"
)
assert priv_old.count("\n") == priv_new.count("\n")
if patched.count(priv_old) != 1:
    raise ValueError("JS_DefinePrivateField anchor changed")
patched = patched.replace(priv_old, priv_new, 1)

priv_get_old = (
    "    prop = js_symbol_to_atom(ctx, name);\n"
    "    p = JS_VALUE_GET_OBJ(obj);\n"
    "    prs = find_own_property(&pr, p, prop);\n"
    "    if (!prs) {\n"
    "        JS_ThrowTypeErrorPrivateNotFound(ctx, prop);\n"
    "        return JS_EXCEPTION;\n"
    "    }"
)
priv_get_new = (
    "    prop = js_symbol_to_atom(ctx, name);\n"
    "    p = JS_VALUE_GET_OBJ(obj);\n"
    "    { JSValue out; if (likely(qjs_priv_field_get_fast(ctx, p, prop, &out))) return out; } prs = find_own_property(&pr, p, prop);\n"
    "    if (!prs) {\n"
    "        JS_ThrowTypeErrorPrivateNotFound(ctx, prop);\n"
    "        return JS_EXCEPTION;\n"
    "    }"
)
assert priv_get_old.count("\n") == priv_get_new.count("\n")
if patched.count(priv_get_old) != 1:
    raise ValueError("JS_GetPrivateField anchor changed")
patched = patched.replace(priv_get_old, priv_get_new, 1)

priv_set_old = (
    "    prop = js_symbol_to_atom(ctx, name);\n"
    "    p = JS_VALUE_GET_OBJ(obj);\n"
    "    prs = find_own_property(&pr, p, prop);\n"
    "    if (!prs) {\n"
    "        JS_ThrowTypeErrorPrivateNotFound(ctx, prop);\n"
    "    fail:"
)
priv_set_new = (
    "    prop = js_symbol_to_atom(ctx, name);\n"
    "    p = JS_VALUE_GET_OBJ(obj);\n"
    "    if (likely(qjs_priv_field_set_fast(ctx, p, prop, val))) return 0; prs = find_own_property(&pr, p, prop);\n"
    "    if (!prs) {\n"
    "        JS_ThrowTypeErrorPrivateNotFound(ctx, prop);\n"
    "    fail:"
)
assert priv_set_old.count("\n") == priv_set_new.count("\n")
if patched.count(priv_set_old) != 1:
    raise ValueError("JS_SetPrivateField anchor changed")
patched = patched.replace(priv_set_old, priv_set_new, 1)

# Wave F3.3: Zero-bound-arg direct dispatch in js_call_bound_function.
bound_old = (
    "    p = JS_VALUE_GET_OBJ(func_obj);\n"
    "    bf = p->u.bound_function;\n"
    "    arg_count = bf->argc + argc;"
)
bound_new = (
    "    p = JS_VALUE_GET_OBJ(func_obj);\n"
    "    bf = p->u.bound_function;\n"
    "    if (bf->argc == 0) { if (unlikely(js_check_stack_overflow(ctx->rt, 0))) return JS_ThrowStackOverflow(ctx); if (!(flags & JS_CALL_FLAG_CONSTRUCTOR)) return JS_Call(ctx, bf->func_obj, bf->this_val, argc, argv); new_target = js_same_value(ctx, func_obj, this_obj) ? bf->func_obj : this_obj; return JS_CallConstructor2(ctx, bf->func_obj, new_target, argc, argv); } arg_count = bf->argc + argc;"
)
assert bound_old.count("\n") == bound_new.count("\n")
if patched.count(bound_old) != 1:
    raise ValueError("js_call_bound_function anchor changed")
patched = patched.replace(bound_old, bound_new, 1)

# Wave F3.3: Proxy plain-handler trap lookup and non-exotic target invariant fast-skip.
proxy_method_old = (
    "static JSProxyData *get_proxy_method(JSContext *ctx, JSValue *pmethod,\n"
    "                                     JSValueConst obj, JSAtom name)\n"
    "{\n"
    "    JSProxyData *s = JS_GetOpaque(obj, JS_CLASS_PROXY);\n"
    "    JSValue method;\n"
    "\n"
    "    /* safer to test recursion in all proxy methods */\n"
    "    if (js_check_stack_overflow(ctx->rt, 0)) {\n"
    "        JS_ThrowStackOverflow(ctx);\n"
    "        return NULL;\n"
    "    }\n"
    "\n"
    "    /* 's' should never be NULL */\n"
    "    if (s->is_revoked) {\n"
    "        JS_ThrowTypeErrorRevokedProxy(ctx);\n"
    "        return NULL;\n"
    "    }\n"
    "    method = JS_GetProperty(ctx, s->handler, name);"
)
proxy_method_new = (
    "static bool qjs_proxy_get_method_fast(JSValueConst handler, JSAtom name, JSValue *out); static bool qjs_proxy_invariant_fast_ok(JSValueConst target, JSAtom atom);\n"
    "static JSProxyData *get_proxy_method(JSContext *ctx, JSValue *pmethod,\n"
    "                                     JSValueConst obj, JSAtom name) {\n"
    "    JSProxyData *s = JS_GetOpaque(obj, JS_CLASS_PROXY);\n"
    "    JSValue method;\n"
    "\n"
    "    /* safer to test recursion in all proxy methods */\n"
    "    if (js_check_stack_overflow(ctx->rt, 0)) {\n"
    "        JS_ThrowStackOverflow(ctx);\n"
    "        return NULL;\n"
    "    }\n"
    "\n"
    "    /* 's' should never be NULL */\n"
    "    if (s->is_revoked) {\n"
    "        JS_ThrowTypeErrorRevokedProxy(ctx);\n"
    "        return NULL;\n"
    "    }\n"
    "    if (!qjs_proxy_get_method_fast(s->handler, name, &method)) method = JS_GetProperty(ctx, s->handler, name);"
)
assert proxy_method_old.count("\n") == proxy_method_new.count("\n")
if patched.count(proxy_method_old) != 1:
    raise ValueError("get_proxy_method anchor changed")
patched = patched.replace(proxy_method_old, proxy_method_new, 1)

proxy_get_old = (
    "    if (JS_IsException(ret))\n"
    "        return JS_EXCEPTION;\n"
    "    res = JS_GetOwnPropertyInternal(ctx, &desc, JS_VALUE_GET_OBJ(s->target), atom);"
)
proxy_get_new = (
    "    if (JS_IsException(ret))\n"
    "        return JS_EXCEPTION;\n"
    "    if (likely(qjs_proxy_invariant_fast_ok(s->target, atom))) return ret; res = JS_GetOwnPropertyInternal(ctx, &desc, JS_VALUE_GET_OBJ(s->target), atom);"
)
assert proxy_get_old.count("\n") == proxy_get_new.count("\n")
if patched.count(proxy_get_old) != 1:
    raise ValueError("js_proxy_get invariant anchor changed")
patched = patched.replace(proxy_get_old, proxy_get_new, 1)

proxy_set_old = (
    "    if (ret) {\n"
    "        JSPropertyDescriptor desc;\n"
    "        res = JS_GetOwnPropertyInternal(ctx, &desc, JS_VALUE_GET_OBJ(s->target), atom);"
)
proxy_set_new = (
    "    if (ret) {\n"
    "        JSPropertyDescriptor desc;\n"
    "        if (likely(qjs_proxy_invariant_fast_ok(s->target, atom))) return true; res = JS_GetOwnPropertyInternal(ctx, &desc, JS_VALUE_GET_OBJ(s->target), atom);"
)
assert proxy_set_old.count("\n") == proxy_set_new.count("\n")
if patched.count(proxy_set_old) != 1:
    raise ValueError("js_proxy_set invariant anchor changed")
patched = patched.replace(proxy_set_old, proxy_set_new, 1)

fixes.append(
    dict(
        mechanism="Wave F3 common-C fast paths (#private field cache/define, Proxy trap/invariant fast-skip, zero-arg bound call)",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Wave F4.2: Stack-buffer string+int32 / int32+string concat fast path in JS_ConcatString.
concat_int_old = (
    "static JSValue JS_ConcatString(JSContext *ctx, JSValue op1, JSValue op2)\n"
    "{\n"
    "    JSString *p1, *p2;"
)
concat_int_new = (
    "static JSValue qjs_concat_string_int_fast(JSContext *ctx, JSValue op1, JSValue op2);\n"
    "static JSValue JS_ConcatString(JSContext *ctx, JSValue op1, JSValue op2) {\n"
    "    JSString *p1, *p2; { JSValue fast_s = qjs_concat_string_int_fast(ctx, op1, op2); if (!JS_IsUndefined(fast_s)) return fast_s; }"
)
assert concat_int_old.count("\n") == concat_int_new.count("\n")
if patched.count(concat_int_old) != 1:
    raise ValueError("JS_ConcatString anchor changed")
patched = patched.replace(concat_int_old, concat_int_new, 1)

# Wave F4.1a: Batch 8-bit quoting in JS_ToQuotedString.
quote_old = (
    "static JSValue JS_ToQuotedString(JSContext *ctx, JSValueConst val1)\n{\n    JSValue val;"
)
quote_new = (
    "static JSValue qjs_to_quoted_string8_fast(JSContext *ctx, JSString *p);\n"
    "static JSValue JS_ToQuotedString(JSContext *ctx, JSValueConst val1) {\n"
    "    JSValue val; if (likely(JS_VALUE_GET_TAG(val1) == JS_TAG_STRING && !JS_VALUE_GET_STRING(val1)->is_wide_char)) return qjs_to_quoted_string8_fast(ctx, JS_VALUE_GET_STRING(val1));"
)
assert quote_old.count("\n") == quote_new.count("\n")
if patched.count(quote_old) != 1:
    raise ValueError("JS_ToQuotedString anchor changed")
patched = patched.replace(quote_old, quote_new, 1)

# Wave F4.3: Direct JS_TAG_STRING + JS_TAG_INT fast paths in js_string_substring & js_string_slice.
substr_old = (
    "static JSValue js_string_substring(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue str, ret;"
)
substr_new = (
    "static JSValue qjs_string_substring_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);\n"
    "static JSValue js_string_substring(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv) {\n"
    "    JSValue str, ret; { JSValue fast_r = qjs_string_substring_fast(ctx, this_val, argc, argv); if (!JS_IsUndefined(fast_r)) return fast_r; }"
)
assert substr_old.count("\n") == substr_new.count("\n")
if patched.count(substr_old) != 1:
    raise ValueError("js_string_substring anchor changed")
patched = patched.replace(substr_old, substr_new, 1)

slice_old = (
    "static JSValue js_string_slice(JSContext *ctx, JSValueConst this_val,\n"
    "                               int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue str, ret;"
)
slice_new = (
    "static JSValue qjs_string_slice_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);\n"
    "static JSValue js_string_slice(JSContext *ctx, JSValueConst this_val,\n"
    "                               int argc, JSValueConst *argv) {\n"
    "    JSValue str, ret; { JSValue fast_r = qjs_string_slice_fast(ctx, this_val, argc, argv); if (!JS_IsUndefined(fast_r)) return fast_r; }"
)
assert slice_old.count("\n") == slice_new.count("\n")
if patched.count(slice_old) != 1:
    raise ValueError("js_string_slice anchor changed")
patched = patched.replace(slice_old, slice_new, 1)

# Wave F4.1b: Zero-overhead fast path in JS_JSONStringify when replacer and space are omitted.
json_old = (
    "JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj,\n"
    "                         JSValueConst replacer, JSValueConst space0)\n"
    "{\n"
    "    StringBuffer b_s;"
)
json_new = (
    "static int qjs_json_stringify_fast(JSContext *ctx, JSValueConst obj, JSValue *out); static inline bool qjs_json_decline_consume(JSContext *ctx, JSValueConst obj);\n"
    "JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj,\n"
    "                         JSValueConst replacer, JSValueConst space0) {\n"
    "    StringBuffer b_s; if (JS_IsUndefined(replacer) && JS_IsUndefined(space0) && !qjs_json_decline_consume(ctx, obj)) { JSValue fast_ret; int fast_r = qjs_json_stringify_fast(ctx, obj, &fast_ret); if (fast_r != 0) return fast_r < 0 ? JS_EXCEPTION : fast_ret; }"
)
assert json_old.count("\n") == json_new.count("\n")
if patched.count(json_old) != 1:
    raise ValueError("JS_JSONStringify anchor changed")
patched = patched.replace(json_old, json_new, 1)

fixes.append(
    dict(
        mechanism="Wave F4 common-C fast paths (JSON.stringify fast path + batch 8-bit quoting, string+int32 concat, String.slice/substring)",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Wave F5.1: Single-pass memchr/table fast paths in decodeURI/decodeURIComponent & encodeURI/encodeURIComponent
# (post-JS_ToString so wrapped String objects & ropes also hit batch 8-bit decoding, and clean slices copy compactly).
dec_uri_old = (
    "static JSValue js_global_decodeURI(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv, int isComponent)\n"
    "{\n"
    "    JSValue str;\n"
    "    StringBuffer b_s, *b = &b_s;\n"
    "    JSString *p;\n"
    "    int k, c, c1, n, c_min;\n"
    "\n"
    "    str = JS_ToString(ctx, argv[0]);\n"
    "    if (JS_IsException(str))\n"
    "        return str;"
)
dec_uri_new = (
    "static JSValue qjs_decode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent);\n"
    "static JSValue js_global_decodeURI(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv, int isComponent) {\n"
    "    JSValue str;\n"
    "    StringBuffer b_s, *b = &b_s;\n"
    "    JSString *p;\n"
    "    int k, c, c1, n, c_min;\n"
    "\n"
    "    str = JS_ToString(ctx, argv[0]);\n"
    "    if (JS_IsException(str))\n"
    "        return str; { JSValue fast_u = qjs_decode_uri_str_fast(ctx, str, isComponent); if (!JS_IsUndefined(fast_u)) return fast_u; }"
)
assert dec_uri_old.count("\n") == dec_uri_new.count("\n")
if patched.count(dec_uri_old) != 1:
    raise ValueError("js_global_decodeURI anchor changed")
patched = patched.replace(dec_uri_old, dec_uri_new, 1)

enc_uri_old = (
    "static JSValue js_global_encodeURI(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv,\n"
    "                                   int isComponent)\n"
    "{\n"
    "    JSValue str;\n"
    "    StringBuffer b_s, *b = &b_s;\n"
    "    JSString *p;\n"
    "    int k, c, c1;\n"
    "\n"
    "    str = JS_ToString(ctx, argv[0]);\n"
    "    if (JS_IsException(str))\n"
    "        return str;"
)
enc_uri_new = (
    "static JSValue qjs_encode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent);\n"
    "static JSValue js_global_encodeURI(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv,\n"
    "                                   int isComponent) {\n"
    "    JSValue str;\n"
    "    StringBuffer b_s, *b = &b_s;\n"
    "    JSString *p;\n"
    "    int k, c, c1;\n"
    "\n"
    "    str = JS_ToString(ctx, argv[0]);\n"
    "    if (JS_IsException(str))\n"
    "        return str; { JSValue fast_e = qjs_encode_uri_str_fast(ctx, str, isComponent); if (!JS_IsUndefined(fast_e)) return fast_e; }"
)
assert enc_uri_old.count("\n") == enc_uri_new.count("\n")
if patched.count(enc_uri_old) != 1:
    raise ValueError("js_global_encodeURI anchor changed")
patched = patched.replace(enc_uri_old, enc_uri_new, 1)

# Wave F5.2: Zero-alloc 8-bit decimal parseInt fast path.
pint_old = (
    "static JSValue js_parseInt(JSContext *ctx, JSValueConst this_val,\n"
    "                           int argc, JSValueConst *argv)\n"
    "{\n"
    "    const char *str, *p;"
)
pint_new = (
    "static JSValue qjs_parse_int_fast(JSContext *ctx, int argc, JSValueConst *argv);\n"
    "static JSValue js_parseInt(JSContext *ctx, JSValueConst this_val,\n"
    "                           int argc, JSValueConst *argv) {\n"
    "    const char *str, *p; { JSValue fast_i = qjs_parse_int_fast(ctx, argc, argv); if (!JS_IsUndefined(fast_i)) return fast_i; }"
)
assert pint_old.count("\n") == pint_new.count("\n")
if patched.count(pint_old) != 1:
    raise ValueError("js_parseInt anchor changed")
patched = patched.replace(pint_old, pint_new, 1)

# Wave F5.3: memchr/memcmp fast paths for indexOf/lastIndexOf and includes/startsWith/endsWith.
idxof_old = (
    "static JSValue js_string_indexOf(JSContext *ctx, JSValueConst this_val,\n"
    "                                 int argc, JSValueConst *argv, int lastIndexOf)\n"
    "{\n"
    "    JSValue str, v;"
)
idxof_new = (
    "static JSValue qjs_string_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int lastIndexOf);\n"
    "static JSValue js_string_indexOf(JSContext *ctx, JSValueConst this_val,\n"
    "                                 int argc, JSValueConst *argv, int lastIndexOf) {\n"
    "    JSValue str, v; { JSValue fast_ix = qjs_string_indexof_fast(ctx, this_val, argc, argv, lastIndexOf); if (!JS_IsUndefined(fast_ix)) return fast_ix; }"
)
assert idxof_old.count("\n") == idxof_new.count("\n")
if patched.count(idxof_old) != 1:
    raise ValueError("js_string_indexOf anchor changed")
patched = patched.replace(idxof_old, idxof_new, 1)

incl_old = (
    "static JSValue js_string_includes(JSContext *ctx, JSValueConst this_val,\n"
    "                                  int argc, JSValueConst *argv, int magic)\n"
    "{\n"
    "    JSValue str, v = JS_UNDEFINED;"
)
incl_new = (
    "static JSValue qjs_string_includes_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int magic);\n"
    "static JSValue js_string_includes(JSContext *ctx, JSValueConst this_val,\n"
    "                                  int argc, JSValueConst *argv, int magic) {\n"
    "    JSValue str, v = JS_UNDEFINED; { JSValue fast_inc = qjs_string_includes_fast(ctx, this_val, argc, argv, magic); if (!JS_IsUndefined(fast_inc)) return fast_inc; }"
)
assert incl_old.count("\n") == incl_new.count("\n")
if patched.count(incl_old) != 1:
    raise ValueError("js_string_includes anchor changed")
patched = patched.replace(incl_old, incl_new, 1)

# Wave F5.4: Fast path for String.prototype.padStart / padEnd.
pad_old = (
    "static JSValue js_string_pad(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv, int padEnd)\n"
    "{\n"
    "    JSValue str, v = JS_UNDEFINED;"
)
pad_new = (
    "static JSValue qjs_string_pad_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int padEnd);\n"
    "static JSValue js_string_pad(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv, int padEnd) {\n"
    "    JSValue str, v = JS_UNDEFINED; { JSValue fast_p = qjs_string_pad_fast(ctx, this_val, argc, argv, padEnd); if (!JS_IsUndefined(fast_p)) return fast_p; }"
)
assert pad_old.count("\n") == pad_new.count("\n")
if patched.count(pad_old) != 1:
    raise ValueError("js_string_pad anchor changed")
patched = patched.replace(pad_old, pad_new, 1)

fixes.append(
    dict(
        mechanism="Wave F5 common-C fast paths (decodeURI/encodeURI, parseInt decimal, indexOf/includes/startsWith/endsWith, padStart/padEnd)",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Wave F6.1: Direct shape-backed builder for Object.keys / Object.values / Object.entries.
gpn2_old = (
    "static JSValue JS_GetOwnPropertyNames2(JSContext *ctx, JSValueConst obj1,\n"
    "                                       int flags, int kind)\n"
    "{\n"
    "    JSValue obj, r, val, key, value;"
)
gpn2_new = (
    "static JSValue qjs_object_keys_fast(JSContext *ctx, JSValueConst obj1, int flags, int kind);\n"
    "static JSValue JS_GetOwnPropertyNames2(JSContext *ctx, JSValueConst obj1,\n"
    "                                       int flags, int kind) {\n"
    "    JSValue obj, r, val, key, value; { JSValue fast_k = qjs_object_keys_fast(ctx, obj1, flags, kind); if (!JS_IsUninitialized(fast_k)) return fast_k; }"
)
assert gpn2_old.count("\n") == gpn2_new.count("\n")
if patched.count(gpn2_old) != 1:
    raise ValueError("JS_GetOwnPropertyNames2 anchor changed")
patched = patched.replace(gpn2_old, gpn2_new, 1)

# Wave F6.3a: Standard-Array fast path in js_for_of_start.
for_of_start_old = (
    "static __exception int js_for_of_start(JSContext *ctx, JSValue *sp,\n"
    "                                       bool is_async)\n"
    "{\n"
    "    JSValue op1, obj, method;"
)
for_of_start_new = (
    "static int qjs_for_of_start_array_fast(JSContext *ctx, JSValue *sp, bool is_async);\n"
    "static __exception int js_for_of_start(JSContext *ctx, JSValue *sp,\n"
    "                                       bool is_async) {\n"
    "    JSValue op1, obj, method; { int fast_fo = qjs_for_of_start_array_fast(ctx, sp, is_async); if (fast_fo != 0) return fast_fo < 0 ? -1 : 0; }"
)
assert for_of_start_old.count("\n") == for_of_start_new.count("\n")
if patched.count(for_of_start_old) != 1:
    raise ValueError("js_for_of_start anchor changed")
patched = patched.replace(for_of_start_old, for_of_start_new, 1)

# Wave F6.3b: Side-effect-free no-op fast path in JS_IteratorClose.
iter_close_old = (
    "static int JS_IteratorClose(JSContext *ctx, JSValueConst enum_obj,\n"
    "                            bool is_exception_pending)\n"
    "{"
)
iter_close_new = (
    "static bool qjs_iterator_close_noop_fast(JSValueConst enum_obj);\n"
    "static int JS_IteratorClose(JSContext *ctx, JSValueConst enum_obj,\n"
    "                            bool is_exception_pending) { if (likely(qjs_iterator_close_noop_fast(enum_obj))) return is_exception_pending ? -1 : 0;"
)
assert iter_close_old.count("\n") == iter_close_new.count("\n")
if patched.count(iter_close_old) != 1:
    raise ValueError("JS_IteratorClose anchor changed")
patched = patched.replace(iter_close_old, iter_close_new, 1)

# Wave F6.4a: Direct own-prototype lookup in js_create_from_ctor.
ctor_proto_old = (
    "    if (JS_IsUndefined(ctor)) {\n"
    "        proto = js_dup(ctx->class_proto[class_id]);\n"
    "    } else {"
)
ctor_proto_new = (
    "    if (JS_IsUndefined(ctor)) {\n"
    "        proto = js_dup(ctx->class_proto[class_id]);\n"
    "    } else { if (likely(JS_VALUE_GET_TAG(ctor) == JS_TAG_OBJECT)) { JSObject *_cp = JS_VALUE_GET_OBJ(ctor); if (likely(!_cp->is_exotic)) { JSProperty *_cpr = NULL; JSShapeProperty *_cprs = find_own_property(&_cpr, _cp, JS_ATOM_prototype); if (likely(_cprs && (_cprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL && JS_IsObject(_cpr->u.value))) return JS_NewObjectProtoClass(ctx, _cpr->u.value, class_id); } }"
)
assert ctor_proto_old.count("\n") == ctor_proto_new.count("\n")
if patched.count(ctor_proto_old) != 1:
    raise ValueError("js_create_from_ctor anchor changed")
patched = patched.replace(ctor_proto_old, ctor_proto_new, 1)

# Wave F6.4b: Fast new Array(len) for small non-negative integer length.
arr_ctor_old = (
    "static JSValue js_array_constructor(JSContext *ctx, JSValueConst new_target,\n"
    "                                    int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue obj;"
)
arr_ctor_new = (
    "static JSValue qjs_array_new_len_fast(JSContext *ctx, JSValueConst new_target, int len);\n"
    "static JSValue js_array_constructor(JSContext *ctx, JSValueConst new_target,\n"
    "                                    int argc, JSValueConst *argv) {\n"
    "    JSValue obj; if (argc == 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT) { int _alen = JS_VALUE_GET_INT(argv[0]); if (_alen >= 0 && _alen <= 1024 && (JS_IsUndefined(new_target) || (JS_IsObject(new_target) && JS_VALUE_GET_OBJ(new_target)->class_id == JS_CLASS_C_FUNCTION && JS_VALUE_GET_OBJ(new_target)->u.cfunc.cproto == JS_CFUNC_constructor_or_func && JS_VALUE_GET_OBJ(new_target)->u.cfunc.c_function.constructor == js_array_constructor && JS_VALUE_GET_OBJ(new_target)->u.cfunc.realm == ctx))) return qjs_array_new_len_fast(ctx, new_target, _alen); }"
)
assert arr_ctor_old.count("\n") == arr_ctor_new.count("\n")
if patched.count(arr_ctor_old) != 1:
    raise ValueError("js_array_constructor anchor changed")
patched = patched.replace(arr_ctor_old, arr_ctor_new, 1)

# Wave F6.4c: Fast empty new Map() / new Set() when new_target is the intrinsic constructor.
map_ctor_old = (
    "static JSValue js_map_constructor(JSContext *ctx, JSValueConst new_target,\n"
    "                                  int argc, JSValueConst *argv, int magic)\n"
    "{\n"
    "    JSMapState *s;"
)
map_ctor_new = (
    "static JSValue qjs_map_new_empty_fast(JSContext *ctx, JSValueConst new_target, int class_id, bool is_weak);\n"
    "static JSValue js_map_constructor(JSContext *ctx, JSValueConst new_target,\n"
    "                                  int argc, JSValueConst *argv, int magic) {\n"
    "    JSMapState *s; if ((argc == 0 || JS_IsUndefined(argv[0]) || JS_IsNull(argv[0])) && (JS_IsUndefined(new_target) || (JS_IsObject(new_target) && JS_VALUE_GET_OBJ(new_target)->class_id == JS_CLASS_C_FUNCTION && JS_VALUE_GET_OBJ(new_target)->u.cfunc.cproto == JS_CFUNC_constructor_magic && JS_VALUE_GET_OBJ(new_target)->u.cfunc.c_function.constructor_magic == js_map_constructor && JS_VALUE_GET_OBJ(new_target)->u.cfunc.magic == magic && JS_VALUE_GET_OBJ(new_target)->u.cfunc.realm == ctx))) return qjs_map_new_empty_fast(ctx, new_target, JS_CLASS_MAP + magic, (magic & MAGIC_WEAK) != 0);"
)
assert map_ctor_old.count("\n") == map_ctor_new.count("\n")
if patched.count(map_ctor_old) != 1:
    raise ValueError("js_map_constructor anchor changed")
patched = patched.replace(map_ctor_old, map_ctor_new, 1)

# Wave F6.4d: Zero-overhead String(str) identity fast path.
str_ctor_old = (
    "static JSValue js_string_constructor(JSContext *ctx, JSValueConst new_target,\n"
    "                                     int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue val, obj;"
)
str_ctor_new = (
    "static JSValue js_string_constructor(JSContext *ctx, JSValueConst new_target,\n"
    "                                     int argc, JSValueConst *argv) {\n"
    "    JSValue val, obj;\n"
    "    if (likely(JS_IsUndefined(new_target) && argc >= 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)) return js_dup(argv[0]);"
)
assert str_ctor_old.count("\n") == str_ctor_new.count("\n")
if patched.count(str_ctor_old) != 1:
    raise ValueError("js_string_constructor anchor changed")
patched = patched.replace(str_ctor_old, str_ctor_new, 1)

# Wave F6.4e: Exact int64 float64 radix formatting in Number.prototype.toString(radix).
num_tostr_old = (
    "static JSValue js_number_toString(JSContext *ctx, JSValueConst this_val,\n"
    "                                  int argc, JSValueConst *argv, int magic)\n"
    "{\n"
    "    JSValue val;"
)
num_tostr_new = (
    "static JSValue qjs_number_to_string_int64_fast(JSContext *ctx, double d, int base);\n"
    "static JSValue js_number_toString(JSContext *ctx, JSValueConst this_val,\n"
    "                                  int argc, JSValueConst *argv, int magic) {\n"
    "    JSValue val;"
)
assert num_tostr_old.count("\n") == num_tostr_new.count("\n")
if patched.count(num_tostr_old) != 1:
    raise ValueError("js_number_toString header anchor changed")
patched = patched.replace(num_tostr_old, num_tostr_new, 1)

num_tostr_body_old = (
    "    if (JS_ToFloat64Free(ctx, &d, val))\n"
    "        return JS_EXCEPTION;\n"
    "    flags = JS_DTOA_FORMAT_FREE;"
)
num_tostr_body_new = (
    "    if (JS_ToFloat64Free(ctx, &d, val))\n"
    "        return JS_EXCEPTION;\n"
    "    { JSValue _nt = qjs_number_to_string_int64_fast(ctx, d, base); if (!JS_IsUndefined(_nt)) return _nt; } flags = JS_DTOA_FORMAT_FREE;"
)
assert num_tostr_body_old.count("\n") == num_tostr_body_new.count("\n")
if patched.count(num_tostr_body_old) != 1:
    raise ValueError("js_number_toString body anchor changed")
patched = patched.replace(num_tostr_body_old, num_tostr_body_new, 1)

fixes.append(
    dict(
        mechanism="Wave F6 common-C fast paths (Object.keys/values/entries direct builder, array for..of start + IteratorClose noop, builtin constructors, int64 Number.toString)",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Wave F8.2a: Zero-alloc 8-bit ASCII fast path in js_string_trim.
trim_old = (
    "static JSValue js_string_trim(JSContext *ctx, JSValueConst this_val,\n"
    "                              int argc, JSValueConst *argv, int magic)\n"
    "{\n"
    "    JSValue str, ret;"
)
trim_new = (
    "static JSValue qjs_string_trim_fast(JSContext *ctx, JSValueConst this_val, int magic);\n"
    "static JSValue js_string_trim(JSContext *ctx, JSValueConst this_val,\n"
    "                              int argc, JSValueConst *argv, int magic) {\n"
    "    JSValue str, ret; { JSValue _ft = qjs_string_trim_fast(ctx, this_val, magic); if (!JS_IsUndefined(_ft)) return _ft; }"
)
assert trim_old.count("\n") == trim_new.count("\n")
if patched.count(trim_old) != 1:
    raise ValueError("js_string_trim anchor changed")
patched = patched.replace(trim_old, trim_new, 1)

# Wave F8.2b: Direct 8-bit literal fast path in js_string_replace.
replace_old = (
    "static JSValue js_string_replace(JSContext *ctx, JSValueConst this_val,\n"
    "                                 int argc, JSValueConst *argv,\n"
    "                                 int is_replaceAll)\n"
    "{\n"
    "    // replace(rx, rep)"
)
replace_new = (
    "static JSValue qjs_string_replace_str_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int is_replaceAll);\n"
    "static JSValue js_string_replace(JSContext *ctx, JSValueConst this_val,\n"
    "                                 int argc, JSValueConst *argv,\n"
    "                                 int is_replaceAll) {\n"
    "    { JSValue _fr = qjs_string_replace_str_fast(ctx, this_val, argc, argv, is_replaceAll); if (!JS_IsUndefined(_fr)) return _fr; }"
)
assert replace_old.count("\n") == replace_new.count("\n")
if patched.count(replace_old) != 1:
    raise ValueError("js_string_replace anchor changed")
patched = patched.replace(replace_old, replace_new, 1)

# Wave F8.3a: Single-alloc 8-bit fast path in js_array_join.
join_old = (
    "static JSValue js_array_join(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv, int toLocaleString)\n"
    "{\n"
    "    JSValue obj, sep = JS_UNDEFINED, el;"
)
join_new = (
    "static JSValue qjs_array_join_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int toLocaleString);\n"
    "static JSValue js_array_join(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv, int toLocaleString) {\n"
    "    JSValue obj, sep = JS_UNDEFINED, el; { JSValue _fj = qjs_array_join_fast(ctx, this_val, argc, argv, toLocaleString); if (!JS_IsUndefined(_fj)) return _fj; }"
)
assert join_old.count("\n") == join_new.count("\n")
if patched.count(join_old) != 1:
    raise ValueError("js_array_join anchor changed")
patched = patched.replace(join_old, join_new, 1)

# Wave F8.3b: Direct dense fast-array scan in js_array_includes and js_array_indexOf.
arr_inc_old = (
    "static JSValue js_array_includes(JSContext *ctx, JSValueConst this_val,\n"
    "                                 int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue obj, val;"
)
arr_inc_new = (
    "static JSValue qjs_array_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, bool is_includes);\n"
    "static JSValue js_array_includes(JSContext *ctx, JSValueConst this_val,\n"
    "                                 int argc, JSValueConst *argv) {\n"
    "    JSValue obj, val; { JSValue _fi = qjs_array_indexof_fast(ctx, this_val, argc, argv, true); if (!JS_IsUninitialized(_fi)) return _fi; }"
)
assert arr_inc_old.count("\n") == arr_inc_new.count("\n")
if patched.count(arr_inc_old) != 1:
    raise ValueError("js_array_includes anchor changed")
patched = patched.replace(arr_inc_old, arr_inc_new, 1)

arr_idx_old = (
    "static JSValue js_array_indexOf(JSContext *ctx, JSValueConst this_val,\n"
    "                                int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue obj, val;"
)
arr_idx_new = (
    "static JSValue js_array_indexOf(JSContext *ctx, JSValueConst this_val,\n"
    "                                int argc, JSValueConst *argv) {\n"
    "    JSValue obj, val;\n"
    "    { JSValue _fx = qjs_array_indexof_fast(ctx, this_val, argc, argv, false); if (!JS_IsUninitialized(_fx)) return _fx; }"
)
assert arr_idx_old.count("\n") == arr_idx_new.count("\n")
if patched.count(arr_idx_old) != 1:
    raise ValueError("js_array_indexOf anchor changed")
patched = patched.replace(arr_idx_old, arr_idx_new, 1)

# Wave F8.3c: Bulk fast-array slice in js_array_slice.
arr_slice_old = (
    "static JSValue js_array_slice(JSContext *ctx, JSValueConst this_val,\n"
    "                              int argc, JSValueConst *argv, int splice)\n"
    "{\n"
    "    JSValue obj, arr, val, len_val;"
)
arr_slice_new = (
    "static JSValue qjs_array_slice_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int splice);\n"
    "static JSValue js_array_slice(JSContext *ctx, JSValueConst this_val,\n"
    "                              int argc, JSValueConst *argv, int splice) {\n"
    "    JSValue obj, arr, val, len_val; { JSValue _fs = qjs_array_slice_fast(ctx, this_val, argc, argv, splice); if (!JS_IsUninitialized(_fs)) return _fs; }"
)
assert arr_slice_old.count("\n") == arr_slice_new.count("\n")
if patched.count(arr_slice_old) != 1:
    raise ValueError("js_array_slice anchor changed")
patched = patched.replace(arr_slice_old, arr_slice_new, 1)

# Dense fast-array HOF fast path in js_array_every (every/some/forEach/map/filter).
arr_every_old = (
    "static JSValue js_array_every(JSContext *ctx, JSValueConst this_val,\n"
    "                              int argc, JSValueConst *argv, int special)\n"
    "{\n"
    "    JSValue obj, val, index_val, res, ret;"
)
arr_every_new = (
    "static JSValue qjs_array_every_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int special);\n"
    "static JSValue js_array_every(JSContext *ctx, JSValueConst this_val,\n"
    "                              int argc, JSValueConst *argv, int special) {\n"
    "    JSValue obj, val, index_val, res, ret; { JSValue _fh = qjs_array_every_fast(ctx, this_val, argc, argv, special); if (!JS_IsUninitialized(_fh)) return _fh; }"
)
assert arr_every_old.count("\n") == arr_every_new.count("\n")
if patched.count(arr_every_old) != 1:
    raise ValueError("js_array_every anchor changed")
patched = patched.replace(arr_every_old, arr_every_new, 1)

# Dense fast-array HOF fast path in js_array_find (find/findIndex/findLast/findLastIndex).
arr_find_old = (
    "static JSValue js_array_find(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv, int mode)\n"
    "{\n"
    "    JSValueConst func, this_arg;"
)
arr_find_new = (
    "static JSValue qjs_array_find_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int mode);\n"
    "static JSValue js_array_find(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv, int mode) {\n"
    "    JSValueConst func, this_arg; { JSValue _fh = qjs_array_find_fast(ctx, this_val, argc, argv, mode); if (!JS_IsUninitialized(_fh)) return _fh; }"
)
assert arr_find_old.count("\n") == arr_find_new.count("\n")
if patched.count(arr_find_old) != 1:
    raise ValueError("js_array_find anchor changed")
patched = patched.replace(arr_find_old, arr_find_new, 1)

# Cut B: O(1) Object.prototype.hasOwnProperty fast path for ordinary objects + string keys.
has_own_old = (
    "static JSValue js_object_hasOwnProperty(JSContext *ctx, JSValueConst this_val,\n"
    "                                        int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue obj;"
)
has_own_new = (
    "static JSValue qjs_object_has_own_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);\n"
    "static JSValue js_object_hasOwnProperty(JSContext *ctx, JSValueConst this_val,\n"
    "                                        int argc, JSValueConst *argv) {\n"
    "    JSValue obj; { JSValue _ho = qjs_object_has_own_fast(ctx, this_val, argc, argv); if (!JS_IsUninitialized(_ho)) return _ho; }"
)
assert has_own_old.count("\n") == has_own_new.count("\n")
if patched.count(has_own_old) != 1:
    raise ValueError("js_object_hasOwnProperty anchor changed")
patched = patched.replace(has_own_old, has_own_new, 1)

# Wave F8.4: Direct dense-array builder in js_object_fromEntries.
from_entries_old = (
    "static JSValue js_object_fromEntries(JSContext *ctx, JSValueConst this_val,\n"
    "                                     int argc, JSValueConst *argv)\n"
    "{\n"
    "    JSValue obj, iter, next_method = JS_UNDEFINED;"
)
from_entries_new = (
    "static JSValue qjs_object_from_entries_fast(JSContext *ctx, JSValueConst iterable);\n"
    "static JSValue js_object_fromEntries(JSContext *ctx, JSValueConst this_val,\n"
    "                                     int argc, JSValueConst *argv) {\n"
    "    JSValue obj, iter, next_method = JS_UNDEFINED; if (argc >= 1) { JSValue _fe = qjs_object_from_entries_fast(ctx, argv[0]); if (!JS_IsUninitialized(_fe)) return _fe; }"
)
assert from_entries_old.count("\n") == from_entries_new.count("\n")
if patched.count(from_entries_old) != 1:
    raise ValueError("js_object_fromEntries anchor changed")
patched = patched.replace(from_entries_old, from_entries_new, 1)

fixes.append(
    dict(
        mechanism="Wave F8 common-C fast paths (String.trim/replace, Array.join/indexOf/includes/slice, Object.fromEntries)",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Runtime-owned OOM-proof zero-callback hard unwind (available in both QJS_DEBUGGER=ON and OFF).
import re as _re_hu

_hu_rt_re = _re_hu.compile(r"(    JSRuntimeFinalizerState \*finalizers;[^\n]*)\n(\};)")
if len(list(_hu_rt_re.finditer(patched))) != 1:
    raise ValueError("JSRuntime finalizers anchor changed for hard-unwind fields")
patched = _hu_rt_re.sub(
    r"\1 JSValue oom_interrupt_error; JSValue oom_module_interrupt_error; uint8_t hard_unwind_active; uint8_t suppress_debug_throw_depth; uint32_t hard_unwind_deferred_modules; "
    r"struct { int has_frame; int has_line_info; int pc_captured; uint32_t script_id; int line_num; int col_num; JSAtom filename; } last_hard_unwind_loc; const char *ro_source_base; const char *ro_source_end; struct { const char *base; const char *end; } ro_source_spans[4]; uint32_t ro_source_span_count; uint32_t ro_source_extra_cap; struct { const char *base; const char *end; } *ro_source_extra;\n\2",
    patched,
    count=1,
)

hu_moddef_old = "    JSValue private_value; /* private value for C modules */\n};"
hu_moddef_new = (
    "    JSValue private_value; /* private value for C modules */ uint8_t hard_unwind_deferred;\n};"
)
assert hu_moddef_old.count("\n") == hu_moddef_new.count("\n")
if patched.count(hu_moddef_old) != 1:
    raise ValueError("JSModuleDef private_value anchor changed")
patched = patched.replace(hu_moddef_old, hu_moddef_new, 1)

hu_modfree_old = (
    "static void js_free_module_def(JSContext *ctx, JSModuleDef *m)\n"
    "{\n"
    "    int i;\n"
    "\n"
    "    JS_FreeAtom(ctx, m->module_name);"
)
hu_modfree_new = (
    "static void js_free_module_def(JSContext *ctx, JSModuleDef *m)\n"
    "{\n"
    "    int i;\n"
    "    if (m->hard_unwind_deferred) { m->hard_unwind_deferred = 0; if (ctx->rt->hard_unwind_deferred_modules > 0) ctx->rt->hard_unwind_deferred_modules--; }\n"
    "    JS_FreeAtom(ctx, m->module_name);"
)
assert hu_modfree_old.count("\n") == hu_modfree_new.count("\n")
if patched.count(hu_modfree_old) != 1:
    raise ValueError("js_free_module_def anchor changed")
patched = patched.replace(hu_modfree_old, hu_modfree_new, 1)

mod_rc_free_old = "    list_del(&m->link);\n    js_free(ctx, m);"
mod_rc_free_new = (
    "    list_del(&m->link); m->link.prev = NULL; m->link.next = NULL;\n"
    "    if (--JS_REF_COUNT(m) <= 0) js_free_rt(ctx->rt, m);"
)
assert mod_rc_free_old.count("\n") == mod_rc_free_new.count("\n")
if patched.count(mod_rc_free_old) != 1:
    raise ValueError("js_free_module_def list_del anchor changed")
patched = patched.replace(mod_rc_free_old, mod_rc_free_new, 1)

mod_rc_tag_old = "    case JS_TAG_MODULE:\n        abort(); /* never freed here */\n        break;"
mod_rc_tag_new = (
    "    case JS_TAG_MODULE:\n"
    "        { JSModuleDef *m_ = JS_VALUE_GET_PTR(v); if (m_->link.prev == NULL) js_free_rt(rt, m_); else JS_REF_COUNT(m_) = 1; }\n"
    "        break;"
)
assert mod_rc_tag_old.count("\n") == mod_rc_tag_new.count("\n")
if patched.count(mod_rc_tag_old) != 1:
    raise ValueError("js_free_value_rt JS_TAG_MODULE anchor changed")
patched = patched.replace(mod_rc_tag_old, mod_rc_tag_new, 1)

atom_null_old = (
    "            JS_REF_COUNT(p) = 1;  /* not refcounted */\n"
    "            p->atom_type = JS_ATOM_TYPE_SYMBOL;"
)
atom_null_new = (
    "            JS_REF_COUNT(p) = 1;  /* not refcounted */\n"
    "            p->atom_type = JS_ATOM_TYPE_SYMBOL; p->is_wide_char = 1;"
)
assert atom_null_old.count("\n") == atom_null_new.count("\n")
if patched.count(atom_null_old) != 1:
    raise ValueError("__JS_NewAtom JS_ATOM_NULL sentinel anchor changed")
patched = patched.replace(atom_null_old, atom_null_new, 1)

atom_slice_old = (
    "    if (str) {\n"
    "        if (str->atom_type == 0) {\n"
    "            p = str;\n"
    "            p->atom_type = atom_type;\n"
    "        } else {\n"
    "            p = js_malloc_rt(rt, sizeof(JSString) +\n"
    "                             (str->len << str->is_wide_char) +\n"
    "                             1 - str->is_wide_char);\n"
    "            if (unlikely(!p))\n"
    "                goto fail;\n"
    "            JS_REF_COUNT(p) = 1;\n"
    "            p->is_wide_char = str->is_wide_char;\n"
    "            p->len = str->len;\n"
    "            p->kind = JS_STRING_KIND_NORMAL;\n"
    "#ifdef ENABLE_DUMPS // JS_DUMP_LEAKS\n"
    "            list_add_tail(&p->link, &rt->string_list);\n"
    "#endif\n"
    "            memcpy(str8(p), str8(str), (str->len << str->is_wide_char) +\n"
    "                   1 - str->is_wide_char);\n"
    "            js_free_string(rt, str);\n"
    "        }"
)
atom_slice_new = (
    "    if (str) {\n"
    "        if (str->atom_type == 0 && str->kind == JS_STRING_KIND_NORMAL) {\n"
    "            p = str;\n"
    "            p->atom_type = atom_type;\n"
    "        } else {\n"
    "            p = js_malloc_rt(rt, sizeof(JSString) +\n"
    "                             (str->len << str->is_wide_char) +\n"
    "                             1 - str->is_wide_char);\n"
    "            if (unlikely(!p))\n"
    "                goto fail;\n"
    "            JS_REF_COUNT(p) = 1;\n"
    "            p->is_wide_char = str->is_wide_char;\n"
    "            p->len = str->len;\n"
    "            p->kind = JS_STRING_KIND_NORMAL;\n"
    "#ifdef ENABLE_DUMPS // JS_DUMP_LEAKS\n"
    "            list_add_tail(&p->link, &rt->string_list);\n"
    "#endif\n"
    "            memcpy(str8(p), str8(str), (str->len << str->is_wide_char));\n"
    "            if (!p->is_wide_char) str8(p)[p->len] = '\\0';\n"
    "            js_free_string(rt, str);\n"
    "        }"
)
assert atom_slice_old.count("\n") == atom_slice_new.count("\n")
if patched.count(atom_slice_old) != 1:
    raise ValueError("__JS_NewAtom JS_STRING_KIND_SLICE guard anchor changed")
patched = patched.replace(atom_slice_old, atom_slice_new, 1)

if not args.portable_regexp:
    read_mod_replacements = [
        (
            "            if (__JS_AtomIsConst(atom)) {\n"
            "                obj = JS_AtomToValue(s->ctx, atom);\n"
            "            } else {\n"
            "                JSAtomStruct *p = s->ctx->rt->atom_array[atom];\n"
            "                obj = JS_NewSymbolFromAtom(s->ctx, atom, p->atom_type);\n"
            "            }",
            '            if (unlikely(__JS_AtomIsTaggedInt(atom))) { return JS_ThrowSyntaxError(ctx, "invalid symbol atom"); } if (__JS_AtomIsConst(atom)) {\n'
            '                if (unlikely(atom < JS_ATOM_Symbol_toPrimitive || atom >= JS_ATOM_END)) { return JS_ThrowSyntaxError(ctx, "invalid const symbol atom"); } obj = JS_AtomToValue(s->ctx, atom);\n'
            "            } else {\n"
            '                JSAtomStruct *p = s->ctx->rt->atom_array[atom]; if (unlikely(!p || (p->atom_type != JS_ATOM_TYPE_SYMBOL && p->atom_type != JS_ATOM_TYPE_GLOBAL_SYMBOL))) { JS_FreeAtom(s->ctx, atom); return JS_ThrowSyntaxError(ctx, "invalid symbol atom"); }\n'
            "                obj = JS_NewSymbolFromAtom(s->ctx, atom, p->atom_type); JS_FreeAtom(s->ctx, atom);\n"
            "            }",
            "JS_ReadObjectRec BC_TAG_SYMBOL atom type validation",
        ),
        (
            "    b->byte_code_buf = bc_buf;\n\n"
            "    pos = 0;\n"
            "    while (pos < bc_len) {\n"
            "        op = bc_buf[pos];\n"
            "        len = short_opcode_info(op).size;",
            "    b->byte_code_buf = bc_buf;\n\n"
            "    pos = 0;\n"
            "    while ((uint32_t)pos < bc_len) {\n"
            '        op = bc_buf[pos]; if (unlikely(op == 0 || op >= OP_COUNT)) { b->byte_code_len = pos; JS_ThrowSyntaxError(s->ctx, "invalid bytecode opcode (%d)", op); return -1; }\n'
            '        len = short_opcode_info(op).size; if (unlikely(len <= 0 || (uint32_t)len > bc_len - (uint32_t)pos)) { b->byte_code_len = pos; JS_ThrowSyntaxError(s->ctx, "truncated bytecode instruction (op=%d)", op); return -1; }',
            "JS_ReadFunctionBytecode opcode bounds",
        ),
        (
            "static JSValue JS_ReadModule(BCReaderState *s)\n"
            "{\n"
            "    JSContext *ctx = s->ctx;\n"
            "    JSValue obj;\n"
            "    JSModuleDef *m = NULL;",
            "static JSValue JS_ReadModule(BCReaderState *s)\n"
            "{\n"
            "    JSContext *ctx = s->ctx;\n"
            "    int count;\n"
            "    JSModuleDef *m = NULL;",
            "JS_ReadModule header",
        ),
        (
            "    obj = js_dup(JS_MKPTR(JS_TAG_MODULE, m));\n"
            "    if (bc_get_leb128_int(s, &m->req_module_entries_count))\n"
            "        goto fail;\n"
            "    obj = JS_NewModuleValue(ctx, m);\n"
            "    if (m->req_module_entries_count != 0) {\n"
            "        m->req_module_entries_size = m->req_module_entries_count;\n"
            "        m->req_module_entries = js_mallocz(ctx, sizeof(m->req_module_entries[0]) * m->req_module_entries_size);\n"
            "        if (!m->req_module_entries)\n"
            "            goto fail;",
            "    if (bc_get_leb128_int(s, &count))\n"
            "        goto fail;\n"
            "    if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->req_module_entries[0]))\n"
            "        goto fail;\n"
            "    if (count != 0) {\n"
            "        m->req_module_entries = js_mallocz(ctx, sizeof(m->req_module_entries[0]) * (size_t)count);\n"
            "        if (!m->req_module_entries)\n"
            "            goto fail;\n"
            "        m->req_module_entries_size = count; m->req_module_entries_count = count;",
            "JS_ReadModule req_module_entries",
        ),
        (
            "    if (bc_get_leb128_int(s, &m->export_entries_count))\n"
            "        goto fail;\n"
            "    if (m->export_entries_count != 0) {\n"
            "        m->export_entries_size = m->export_entries_count;\n"
            "        m->export_entries = js_mallocz(ctx, sizeof(m->export_entries[0]) * m->export_entries_size);\n"
            "        if (!m->export_entries)\n"
            "            goto fail;",
            "    if (bc_get_leb128_int(s, &count))\n"
            "        goto fail;\n"
            "    if (count != 0) {\n"
            "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->export_entries[0])) goto fail;\n"
            "        m->export_entries = js_mallocz(ctx, sizeof(m->export_entries[0]) * (size_t)count);\n"
            "        if (!m->export_entries) goto fail;\n"
            "        m->export_entries_size = count; m->export_entries_count = count;",
            "JS_ReadModule export_entries",
        ),
        (
            "    if (bc_get_leb128_int(s, &m->star_export_entries_count))\n"
            "        goto fail;\n"
            "    if (m->star_export_entries_count != 0) {\n"
            "        m->star_export_entries_size = m->star_export_entries_count;\n"
            "        m->star_export_entries = js_mallocz(ctx, sizeof(m->star_export_entries[0]) * m->star_export_entries_size);\n"
            "        if (!m->star_export_entries)\n"
            "            goto fail;",
            "    if (bc_get_leb128_int(s, &count))\n"
            "        goto fail;\n"
            "    if (count != 0) {\n"
            "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->star_export_entries[0])) goto fail;\n"
            "        m->star_export_entries = js_mallocz(ctx, sizeof(m->star_export_entries[0]) * (size_t)count);\n"
            "        if (!m->star_export_entries) goto fail;\n"
            "        m->star_export_entries_size = count; m->star_export_entries_count = count;",
            "JS_ReadModule star_export_entries",
        ),
        (
            "    if (bc_get_leb128_int(s, &m->import_entries_count))\n"
            "        goto fail;\n"
            "    if (m->import_entries_count != 0) {\n"
            "        m->import_entries_size = m->import_entries_count;\n"
            "        m->import_entries = js_mallocz(ctx, sizeof(m->import_entries[0]) * m->import_entries_size);\n"
            "        if (!m->import_entries)\n"
            "            goto fail;",
            "    if (bc_get_leb128_int(s, &count))\n"
            "        goto fail;\n"
            "    if (count != 0) {\n"
            "        if (count < 0 || (size_t)count > (size_t)INT32_MAX / sizeof(m->import_entries[0])) goto fail;\n"
            "        m->import_entries = js_mallocz(ctx, sizeof(m->import_entries[0]) * (size_t)count);\n"
            "        if (!m->import_entries) goto fail;\n"
            "        m->import_entries_size = count; m->import_entries_count = count;",
            "JS_ReadModule import_entries",
        ),
        (
            "    m->func_obj = JS_ReadObjectRec(s);\n"
            "    if (JS_IsException(m->func_obj))\n"
            "        goto fail;\n"
            "    return obj;",
            "    m->func_obj = JS_ReadObjectRec(s);\n"
            "    if (JS_IsException(m->func_obj))\n"
            "        goto fail;\n"
            "    return JS_NewModuleValue(ctx, m);",
            "JS_ReadModule return",
        ),
    ]
    for old_s, new_s, label in read_mod_replacements:
        assert old_s.count("\n") == new_s.count("\n"), label
        if patched.count(old_s) != 1:
            raise ValueError(f"{label} anchor changed")
        patched = patched.replace(old_s, new_s, 1)

hu_modrej_old = (
    "    module->eval_has_exception = true;\n"
    "    module->eval_exception = js_dup(error);\n"
    "    module->status = JS_MODULE_STATUS_EVALUATED;"
)
hu_modrej_new = (
    "    module->eval_has_exception = true;\n"
    "    module->eval_exception = js_dup(error);\n"
    "    module->async_evaluation = false; module->status = JS_MODULE_STATUS_EVALUATED; if (module->hard_unwind_deferred) { module->hard_unwind_deferred = 0; if (ctx->rt->hard_unwind_deferred_modules > 0) ctx->rt->hard_unwind_deferred_modules--; JS_FreeContext(ctx); }"
)
assert hu_modrej_old.count("\n") == hu_modrej_new.count("\n")
if patched.count(hu_modrej_old) != 1:
    raise ValueError("js_async_module_execution_rejected anchor changed")
patched = patched.replace(hu_modrej_old, hu_modrej_new, 1)

hu_seteval_old = (
    "static void js_set_module_evaluated(JSContext *ctx, JSModuleDef *m)\n"
    "{\n"
    "    m->status = JS_MODULE_STATUS_EVALUATED;"
)
hu_seteval_new = (
    "static void js_set_module_evaluated(JSContext *ctx, JSModuleDef *m)\n"
    "{\n"
    "    m->async_evaluation = false; m->status = JS_MODULE_STATUS_EVALUATED;"
    " set_value(ctx, &m->func_obj, JS_UNDEFINED);"
)
assert hu_seteval_old.count("\n") == hu_seteval_new.count("\n")
if patched.count(hu_seteval_old) != 1:
    raise ValueError("js_set_module_evaluated anchor changed")
patched = patched.replace(hu_seteval_old, hu_seteval_new, 1)

# Linked exports and escaping closures own their var_refs. Drop the entry and
# its constant pool after success, including synchronous members of a cycle.
module_sync_done = (
    "            if (!m1->async_evaluation) {\n"
    "                m1->status = JS_MODULE_STATUS_EVALUATED;"
)
if patched.count(module_sync_done) != 1:
    raise ValueError("synchronous module completion anchor changed")
patched = patched.replace(
    module_sync_done, module_sync_done + " set_value(ctx, &m1->func_obj, JS_UNDEFINED);", 1
)

hu_jobpend_old = (
    "bool JS_IsJobPending(JSRuntime *rt)\n"
    "{\n"
    "    return !list_empty(&rt->job_list);\n"
    "}\n"
    "\n"
    "JSContext *JS_GetPendingJobContext(JSRuntime *rt)\n"
    "{\n"
    "    if (JS_IsJobPending(rt)) {\n"
    "        return list_entry(rt->job_list.next, JSJobEntry, link)->ctx;\n"
    "    }\n"
    "    return NULL;\n"
    "}"
)
hu_jobpend_new = (
    "static JSModuleDef *qjs_find_next_deferred_module(JSRuntime *rt, JSContext **out_ctx); static JSValue qjs_async_module_resume_deferred(JSContext *ctx, JSModuleDef *m); static void qjs_free_context_internal(JSContext *ctx); bool JS_IsJobPending(JSRuntime *rt)\n"
    "{\n"
    "    return !list_empty(&rt->job_list) || (unlikely(rt->hard_unwind_deferred_modules != 0) && qjs_find_next_deferred_module(rt, NULL) != NULL);\n"
    "}\n"
    "\n"
    "JSContext *JS_GetPendingJobContext(JSRuntime *rt)\n"
    "{\n"
    "    { JSContext *dctx = NULL; if (unlikely(rt->hard_unwind_deferred_modules != 0) && qjs_find_next_deferred_module(rt, &dctx) != NULL) return dctx; } if (!list_empty(&rt->job_list)) {\n"
    "        return list_entry(rt->job_list.next, JSJobEntry, link)->ctx;\n"
    "    }\n"
    "    return NULL;\n"
    "}"
)
assert hu_jobpend_old.count("\n") == hu_jobpend_new.count("\n")
if patched.count(hu_jobpend_old) != 1:
    raise ValueError("JS_IsJobPending/JS_GetPendingJobContext anchor changed")
patched = patched.replace(hu_jobpend_old, hu_jobpend_new, 1)

hu_execjob_old = (
    "    if (list_empty(&rt->job_list)) {\n        *pctx = NULL;\n        return 0;\n    }"
)
hu_execjob_new = (
    "    if (unlikely(rt->hard_unwind_deferred_modules != 0)) { JSContext *dctx = NULL; JSModuleDef *dm = qjs_find_next_deferred_module(rt, &dctx); if (dm) { dm->hard_unwind_deferred = 0; if (rt->hard_unwind_deferred_modules > 0) rt->hard_unwind_deferred_modules--; res = qjs_async_module_resume_deferred(dctx, dm); ret = JS_IsException(res) ? -1 : 1; JS_FreeValue(dctx, res); *pctx = dctx; qjs_free_context_internal(dctx); return ret; } }\n"
    "    if (list_empty(&rt->job_list)) {\n"
    "        *pctx = NULL; return 0;\n"
    "    }"
)
assert hu_execjob_old.count("\n") == hu_execjob_new.count("\n")
if patched.count(hu_execjob_old) != 1:
    raise ValueError("JS_ExecutePendingJob deferred module anchor changed")
patched = patched.replace(hu_execjob_old, hu_execjob_new, 1)

hu_decl_old = "JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque)\n{"
hu_decl_new = (
    "static int qjs_hard_unwind_ensure_resident(JSContext *ctx); "
    "static void qjs_hard_unwind_free_runtime(JSRuntime *rt); "
    "static void qjs_hard_unwind_throw(JSContext *ctx); "
    "static void qjs_hard_unwind_on_backtrace(JSContext *ctx); "
    "static void qjs_hard_unwind_on_get_exception(JSRuntime *rt); "
    "static bool qjs_hard_unwind_is_sentinel(JSRuntime *rt, JSValueConst val); "
    "static bool qjs_hard_unwind_is_module_error(JSRuntime *rt, JSValueConst val); "
    "JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque)\n{"
)
assert hu_decl_old.count("\n") == hu_decl_new.count("\n")
if patched.count(hu_decl_old) != 1:
    raise ValueError("JS_NewRuntime2 declaration anchor changed")
patched = patched.replace(hu_decl_old, hu_decl_new, 1)

hu_init_old = (
    "    init_list_head(&rt->gc_zero_ref_count_list);\n    rt->gc_phase = JS_GC_PHASE_NONE;"
)
hu_init_new = (
    "    init_list_head(&rt->gc_zero_ref_count_list);\n"
    "    rt->gc_phase = JS_GC_PHASE_NONE; rt->oom_interrupt_error = JS_UNINITIALIZED; rt->oom_module_interrupt_error = JS_UNINITIALIZED; "
    "rt->last_hard_unwind_loc.line_num = -1; rt->last_hard_unwind_loc.col_num = -1;"
)
assert hu_init_old.count("\n") == hu_init_new.count("\n")
if patched.count(hu_init_old) != 1:
    raise ValueError("JS_NewRuntime2 gc_phase anchor changed")
patched = patched.replace(hu_init_old, hu_init_new, 1)

hu_ctx_old = (
    "    if (JS_AddIntrinsicBasicObjects(ctx)) {\n"
    "        JS_FreeContext(ctx);\n"
    "        return NULL;\n"
    "    }\n"
    "    return ctx;"
)
hu_ctx_new = (
    "    if (JS_AddIntrinsicBasicObjects(ctx) || qjs_hard_unwind_ensure_resident(ctx) < 0) {\n"
    "        JS_FreeContext(ctx);\n"
    "        return NULL;\n"
    "    }\n"
    "    return ctx;"
)
assert hu_ctx_old.count("\n") == hu_ctx_new.count("\n")
if patched.count(hu_ctx_old) != 1:
    raise ValueError("JS_NewContextRaw basic objects anchor changed")
patched = patched.replace(hu_ctx_old, hu_ctx_new, 1)

hu_free_old = "    JS_FreeValueRT(rt, rt->current_exception);"
hu_free_new = "    qjs_hard_unwind_free_runtime(rt); JS_FreeValueRT(rt, rt->current_exception);"
if patched.count(hu_free_old) != 1:
    raise ValueError("JS_FreeRuntime current_exception anchor changed")
patched = patched.replace(hu_free_old, hu_free_new, 1)

hu_bt_old = "    if (rt->in_build_stack_trace)\n        return;"
hu_bt_new = (
    "    if (qjs_hard_unwind_is_sentinel(rt, error_val) || (rt->hard_unwind_active && JS_IsNull(error_val))) { qjs_hard_unwind_on_backtrace(ctx); return; }\n"
    "    if (rt->in_build_stack_trace) return;"
)
assert hu_bt_old.count("\n") == hu_bt_new.count("\n")
if patched.count(hu_bt_old) != 1:
    raise ValueError("build_backtrace entry anchor changed")
patched = patched.replace(hu_bt_old, hu_bt_new, 1)

hu_getexc_old = (
    "JSValue JS_GetException(JSContext *ctx)\n"
    "{\n"
    "    JSValue val;\n"
    "    JSRuntime *rt = ctx->rt;\n"
    "    val = rt->current_exception;\n"
    "    rt->current_exception = JS_UNINITIALIZED;\n"
    "    return val;\n"
    "}"
)
hu_getexc_new = (
    "JSValue JS_GetException(JSContext *ctx)\n"
    "{\n"
    "    JSValue val;\n"
    "    JSRuntime *rt = ctx->rt;\n"
    "    val = rt->current_exception;\n"
    "    rt->current_exception = JS_UNINITIALIZED; qjs_hard_unwind_on_get_exception(rt);\n"
    "    return val;\n"
    "}"
)
assert hu_getexc_old.count("\n") == hu_getexc_new.count("\n")
if patched.count(hu_getexc_old) != 1:
    raise ValueError("JS_GetException anchor changed")
patched = patched.replace(hu_getexc_old, hu_getexc_new, 1)

hu_pctor_old = (
    "    if (JS_IsException(ret)) {\n"
    "        JSValue ret2, error;\n"
    "        error = JS_GetException(ctx);"
)
hu_pctor_new = (
    "    if (JS_IsException(ret)) {\n"
    "        JSValue ret2, error; if (unlikely(ctx->rt->hard_unwind_active)) goto fail;\n"
    "        error = JS_GetException(ctx);"
)
assert hu_pctor_old.count("\n") == hu_pctor_new.count("\n")
if patched.count(hu_pctor_old) != 1:
    raise ValueError("js_promise_constructor hard unwind anchor changed")
patched = patched.replace(hu_pctor_old, hu_pctor_new, 1)

hu_psettle_old = "    if (JS_IsException(then)) { JSValue error; fail_reject: error = JS_GetException(ctx); fulfill_or_reject_promise(ctx, promise, error, true); JS_FreeValue(ctx, error); }"
hu_psettle_new = "    if (JS_IsException(then)) { JSValue error; fail_reject: if (unlikely(ctx->rt->hard_unwind_active)) return JS_EXCEPTION; error = JS_GetException(ctx); fulfill_or_reject_promise(ctx, promise, error, true); JS_FreeValue(ctx, error); }"
assert hu_psettle_old.count("\n") == hu_psettle_new.count("\n")
if patched.count(hu_psettle_old) != 1:
    raise ValueError("js_promise_settle hard unwind anchor changed")
patched = patched.replace(hu_psettle_old, hu_psettle_new, 1)

hu_pthenjob_old = (
    "    if (JS_IsException(res)) {\n"
    "        JSValue error = JS_GetException(ctx);\n"
    "        res = JS_Call(ctx, args[1], JS_UNDEFINED, 1, vc(&error));\n"
    "        JS_FreeValue(ctx, error);\n"
    "    }"
)
hu_pthenjob_new = (
    "    if (JS_IsException(res)) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, args[0]); JS_FreeValue(ctx, args[1]); return JS_EXCEPTION; }\n"
    "        JSValue error = JS_GetException(ctx);\n"
    "        res = JS_Call(ctx, args[1], JS_UNDEFINED, 1, vc(&error)); JS_FreeValue(ctx, error);\n"
    "    }"
)
assert hu_pthenjob_old.count("\n") == hu_pthenjob_new.count("\n")
if patched.count(hu_pthenjob_old) != 1:
    raise ValueError("js_promise_resolve_thenable_job hard unwind anchor changed")
patched = patched.replace(hu_pthenjob_old, hu_pthenjob_new, 1)

hu_ptry_old = (
    "    if (JS_IsException(ret)) {\n"
    "        is_reject = 1;\n"
    "        ret = JS_GetException(ctx);\n"
    "    }"
)
hu_ptry_new = (
    "    if (JS_IsException(ret)) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, resolving_funcs[0]); JS_FreeValue(ctx, resolving_funcs[1]); JS_FreeValue(ctx, result_promise); return JS_EXCEPTION; }\n"
    "        is_reject = 1; ret = JS_GetException(ctx);\n"
    "    }"
)
assert hu_ptry_old.count("\n") == hu_ptry_new.count("\n")
if patched.count(hu_ptry_old) != 1:
    raise ValueError("js_promise_try hard unwind anchor changed")
patched = patched.replace(hu_ptry_old, hu_ptry_new, 1)

hu_pall_race_old = (
    "    if (JS_IsException(iter)) {\n"
    "        JSValue error;\n"
    "    fail_reject:\n"
    "        error = JS_GetException(ctx);"
)
hu_pall_race_new = (
    "    if (JS_IsException(iter)) {\n"
    "        JSValue error;\n"
    "    fail_reject:\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) goto fail; error = JS_GetException(ctx);"
)
assert hu_pall_race_old.count("\n") == hu_pall_race_new.count("\n")
if patched.count(hu_pall_race_old) != 2:
    raise ValueError("js_promise_all/race hard unwind anchor changed")
patched = patched.replace(hu_pall_race_old, hu_pall_race_new)

hu_iterclose_old = (
    "    if (is_exception_pending) {\n"
    "        ex_obj = ctx->rt->current_exception;\n"
    "        ctx->rt->current_exception = JS_UNINITIALIZED;\n"
    "        res = -1;\n"
    "    }"
)
hu_iterclose_new = (
    "    if (is_exception_pending) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) return -1;\n"
    "        ex_obj = ctx->rt->current_exception; ctx->rt->current_exception = JS_UNINITIALIZED;\n"
    "        res = -1;\n"
    "    }"
)
assert hu_iterclose_old.count("\n") == hu_iterclose_new.count("\n")
if patched.count(hu_iterclose_old) != 1:
    raise ValueError("JS_IteratorClose hard unwind anchor changed")
patched = patched.replace(hu_iterclose_old, hu_iterclose_new, 1)

hu_iterdone_old = " done:\n    if (is_exception_pending) {\n        JS_Throw(ctx, ex_obj);\n    }\n    return res;"
hu_iterdone_new = (
    " done:\n"
    "    if (is_exception_pending) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) JS_FreeValue(ctx, ex_obj); else JS_Throw(ctx, ex_obj);\n"
    "    }\n"
    "    return res;"
)
assert hu_iterdone_old.count("\n") == hu_iterdone_new.count("\n")
if patched.count(hu_iterdone_old) != 1:
    raise ValueError("JS_IteratorClose done anchor changed")
patched = patched.replace(hu_iterdone_old, hu_iterdone_new, 1)

hu_using_old = (
    "                ret = JS_Call(ctx, method, val, 0, NULL);\n"
    "                if (JS_IsException(ret)) {\n"
    "                    JSValue new_error = JS_GetException(ctx);"
)
hu_using_new = (
    "                ret = JS_Call(ctx, method, val, 0, NULL);\n"
    "                if (JS_IsException(ret)) {\n"
    "                    if (unlikely(rt->hard_unwind_active)) goto exception; JSValue new_error = JS_GetException(ctx);"
)
assert hu_using_old.count("\n") == hu_using_new.count("\n")
if patched.count(hu_using_old) != 1:
    raise ValueError("OP_using_dispose_sync hard unwind anchor changed")
patched = patched.replace(hu_using_old, hu_using_new, 1)

hu_dstack_old = (
    "        if (JS_IsException(ret)) {\n"
    "            JSValue new_error = JS_GetException(ctx);\n"
    "            if (has_error) {"
)
hu_dstack_new = (
    "        if (JS_IsException(ret)) {\n"
    "            if (unlikely(ctx->rt->hard_unwind_active)) { if (has_error) JS_FreeValue(ctx, error); while (i-- > 0) { JS_FreeValue(ctx, ds->resources[i].value); JS_FreeValue(ctx, ds->resources[i].method); } ds->resource_count = 0; return -1; }\n"
    "            JSValue new_error = JS_GetException(ctx); if (has_error) {"
)
assert hu_dstack_old.count("\n") == hu_dstack_new.count("\n")
if patched.count(hu_dstack_old) != 1:
    raise ValueError("js_disposable_stack_dispose hard unwind anchor changed")
patched = patched.replace(hu_dstack_old, hu_dstack_new, 1)

hu_adstep_old = (
    "    if (JS_IsException(ret)) {\n"
    "        JSValue new_err = JS_GetException(ctx);\n"
    "        if (has_prev_err) {"
)
hu_adstep_new = (
    "    if (JS_IsException(ret)) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) return JS_EXCEPTION;\n"
    "        JSValue new_err = JS_GetException(ctx); if (has_prev_err) {"
)
assert hu_adstep_old.count("\n") == hu_adstep_new.count("\n")
if patched.count(hu_adstep_old) != 1:
    raise ValueError("js_async_dispose_step hard unwind anchor changed")
patched = patched.replace(hu_adstep_old, hu_adstep_new, 1)

hu_adfirst_old = (
    "                if (JS_IsException(ret)) {\n"
    "                    JSValue err = JS_GetException(ctx);\n"
    "                    chain = js_promise_resolve(ctx, ctx->promise_ctor, 1,\n"
    "                                               vc(&err), /*is_reject*/1);\n"
    "                    JS_FreeValue(ctx, err);\n"
    "                } else {"
)
hu_adfirst_new = (
    "                if (JS_IsException(ret)) {\n"
    "                    if (unlikely(ctx->rt->hard_unwind_active)) { chain = JS_EXCEPTION; } else {\n"
    "                    JSValue err = JS_GetException(ctx);\n"
    "                    chain = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&err), /*is_reject*/1);\n"
    "                    JS_FreeValue(ctx, err); }\n"
    "                } else {"
)
assert hu_adfirst_old.count("\n") == hu_adfirst_new.count("\n")
if patched.count(hu_adfirst_old) != 1:
    raise ValueError("js_disposable_stack_dispose async first hard unwind anchor changed")
patched = patched.replace(hu_adfirst_old, hu_adfirst_new, 1)

hu_aiter_disp1_old = (
    "    if (JS_IsException(method)) {\n"
    "        JSValue exc = JS_GetException(ctx);\n"
    "        JSValue p = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&exc), 1);\n"
    "        JS_FreeValue(ctx, exc);\n"
    "        return p;\n"
    "    }"
)
hu_aiter_disp1_new = (
    "    if (JS_IsException(method)) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) return JS_EXCEPTION;\n"
    "        JSValue exc = JS_GetException(ctx);\n"
    "        JSValue p = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&exc), 1);\n"
    "        JS_FreeValue(ctx, exc); return p;\n"
    "    }"
)
assert hu_aiter_disp1_old.count("\n") == hu_aiter_disp1_new.count("\n")
if patched.count(hu_aiter_disp1_old) != 1:
    raise ValueError("js_async_iterator_proto_dispose method hard unwind anchor changed")
patched = patched.replace(hu_aiter_disp1_old, hu_aiter_disp1_new, 1)

hu_aiter_disp2_old = (
    "    if (JS_IsException(ret)) {\n"
    "        JSValue exc = JS_GetException(ctx);\n"
    "        JSValue p = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&exc), 1);\n"
    "        JS_FreeValue(ctx, exc);\n"
    "        return p;\n"
    "    }"
)
hu_aiter_disp2_new = (
    "    if (JS_IsException(ret)) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) return JS_EXCEPTION;\n"
    "        JSValue exc = JS_GetException(ctx);\n"
    "        JSValue p = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&exc), 1);\n"
    "        JS_FreeValue(ctx, exc); return p;\n"
    "    }"
)
assert hu_aiter_disp2_old.count("\n") == hu_aiter_disp2_new.count("\n")
if patched.count(hu_aiter_disp2_old) != 1:
    raise ValueError("js_async_iterator_proto_dispose ret hard unwind anchor changed")
patched = patched.replace(hu_aiter_disp2_old, hu_aiter_disp2_new, 1)

hu_afsi1_old = (
    "            } else if (JS_IteratorClose(ctx, s->sync_iter, false)) {\n"
    "                err = JS_GetException(ctx);\n"
    "                is_reject = 1;"
)
hu_afsi1_new = (
    "            } else if (JS_IteratorClose(ctx, s->sync_iter, false)) {\n"
    "                if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, resolving_funcs[0]); JS_FreeValue(ctx, resolving_funcs[1]); JS_FreeValue(ctx, promise); return JS_EXCEPTION; }\n"
    "                err = JS_GetException(ctx); is_reject = 1;"
)
assert hu_afsi1_old.count("\n") == hu_afsi1_new.count("\n")
if patched.count(hu_afsi1_old) != 1:
    raise ValueError("js_async_from_sync_iterator_next close hard unwind anchor changed")
patched = patched.replace(hu_afsi1_old, hu_afsi1_new, 1)

hu_afsi2_old = "    reject:\n        err = JS_GetException(ctx);\n        is_reject = 1;"
hu_afsi2_new = (
    "    reject:\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, resolving_funcs[0]); JS_FreeValue(ctx, resolving_funcs[1]); JS_FreeValue(ctx, promise); return JS_EXCEPTION; }\n"
    "        err = JS_GetException(ctx); is_reject = 1;"
)
assert hu_afsi2_old.count("\n") == hu_afsi2_new.count("\n")
if patched.count(hu_afsi2_old) != 1:
    raise ValueError("js_async_from_sync_iterator_next reject hard unwind anchor changed")
patched = patched.replace(hu_afsi2_old, hu_afsi2_new, 1)

hu_tacvt_old = (
    "                if (flags & JS_PROP_REFLECT_DEFINE_PROPERTY) {\n"
    "                    JS_FreeValue(ctx, JS_GetException(ctx));\n"
    "                    return false;\n"
    "                }"
)
hu_tacvt_new = (
    "                if (flags & JS_PROP_REFLECT_DEFINE_PROPERTY) {\n"
    "                    if (unlikely(ctx->rt->hard_unwind_active)) return -1;\n"
    "                    JS_FreeValue(ctx, JS_GetException(ctx)); return false;\n"
    "                }"
)
assert hu_tacvt_old.count("\n") == hu_tacvt_new.count("\n")
if patched.count(hu_tacvt_old) != 1:
    raise ValueError("ta_cvt_fail hard unwind anchor changed")
patched = patched.replace(hu_tacvt_old, hu_tacvt_new, 1)

hu_loadmod_old = (
    "    fail:\n"
    "        err = JS_GetException(ctx);\n"
    "        ret = JS_Call(ctx, resolving_funcs[1], JS_UNDEFINED, 1, vc(&err));"
)
hu_loadmod_new = (
    "    fail:\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) return; err = JS_GetException(ctx);\n"
    "        ret = JS_Call(ctx, resolving_funcs[1], JS_UNDEFINED, 1, vc(&err));"
)
assert hu_loadmod_old.count("\n") == hu_loadmod_new.count("\n")
if patched.count(hu_loadmod_old) != 1:
    raise ValueError("JS_LoadModuleInternal hard unwind anchor changed")
patched = patched.replace(hu_loadmod_old, hu_loadmod_new, 1)

hu_loadmod_ret_old = (
    "    JS_LoadModuleInternal(ctx, basename, filename, vc(resolving_funcs),\n"
    "                          attributes);\n"
    "    JS_FreeValue(ctx, resolving_funcs[0]);\n"
    "    JS_FreeValue(ctx, resolving_funcs[1]);\n"
    "    return promise;"
)
hu_loadmod_ret_new = (
    "    JS_LoadModuleInternal(ctx, basename, filename, vc(resolving_funcs),\n"
    "                          attributes);\n"
    "    JS_FreeValue(ctx, resolving_funcs[0]);\n"
    "    JS_FreeValue(ctx, resolving_funcs[1]);\n"
    "    if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, promise); return JS_EXCEPTION; } return promise;"
)
assert hu_loadmod_ret_old.count("\n") == hu_loadmod_ret_new.count("\n")
if patched.count(hu_loadmod_ret_old) != 1:
    raise ValueError("JS_LoadModule hard unwind anchor changed")
patched = patched.replace(hu_loadmod_ret_old, hu_loadmod_ret_new, 1)

hu_dynimp_job_old = (
    "    JS_FreeCString(ctx, filename);\n"
    "    JS_FreeCString(ctx, basename);\n"
    "    return JS_UNDEFINED;\n"
    " exception:\n"
    "    err = JS_GetException(ctx);"
)
hu_dynimp_job_new = (
    "    JS_FreeCString(ctx, filename);\n"
    "    JS_FreeCString(ctx, basename);\n"
    "    return unlikely(ctx->rt->hard_unwind_active) ? JS_EXCEPTION : JS_UNDEFINED;\n"
    " exception:\n"
    "    if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, token); JS_FreeCString(ctx, basename); JS_FreeCString(ctx, filename); return JS_EXCEPTION; } err = JS_GetException(ctx);"
)
assert hu_dynimp_job_old.count("\n") == hu_dynimp_job_new.count("\n")
if patched.count(hu_dynimp_job_old) != 1:
    raise ValueError("js_dynamic_import_job hard unwind anchor changed")
patched = patched.replace(hu_dynimp_job_old, hu_dynimp_job_new, 1)

hu_dynimp_old = (
    " exception:\n    JS_FreeValue(ctx, attributes_obj);\n    err = JS_GetException(ctx);"
)
hu_dynimp_new = (
    " exception:\n"
    "    JS_FreeValue(ctx, attributes_obj);\n"
    "    if (unlikely(ctx->rt->hard_unwind_active)) { JS_FreeValue(ctx, promise); promise = JS_EXCEPTION; goto done; } err = JS_GetException(ctx);"
)
assert hu_dynimp_old.count("\n") == hu_dynimp_new.count("\n")
if patched.count(hu_dynimp_old) != 1:
    raise ValueError("js_dynamic_import hard unwind anchor changed")
patched = patched.replace(hu_dynimp_old, hu_dynimp_new, 1)

hu_syncmod_old = (
    "        fail:\n            *pvalue = JS_GetException(ctx);\n            return -1;"
)
hu_syncmod_new = (
    "        fail:\n"
    "            if (unlikely(ctx->rt->hard_unwind_active)) { *pvalue = JS_UNDEFINED; return -1; } *pvalue = JS_GetException(ctx);\n"
    "            return -1;"
)
assert hu_syncmod_old.count("\n") == hu_syncmod_new.count("\n")
if patched.count(hu_syncmod_old) != 1:
    raise ValueError("js_execute_sync_module hard unwind anchor changed")
patched = patched.replace(hu_syncmod_old, hu_syncmod_new, 1)

hu_tlamod_old = (
    "            ctx->rt->module_async_evaluation_next_timestamp++;\n"
    "        js_execute_async_module(ctx, m);"
)
hu_tlamod_new = (
    "            ctx->rt->module_async_evaluation_next_timestamp++;\n"
    "        if (js_execute_async_module(ctx, m) < 0 && unlikely(ctx->rt->hard_unwind_active)) { *pvalue = JS_UNDEFINED; return -1; }"
)
assert hu_tlamod_old.count("\n") == hu_tlamod_new.count("\n")
if patched.count(hu_tlamod_old) != 1:
    raise ValueError("js_inner_module_evaluation tla hard unwind anchor changed")
patched = patched.replace(hu_tlamod_old, hu_tlamod_new, 1)

hu_prejsil_old = "static JSValue promise_reaction_job(JSContext *ctx, int argc,"
hu_prejsil_new = (
    "static void qjs_promise_reject_silent(JSContext *ctx, JSValueConst promise, JSValueConst value) { JSPromiseData *s = JS_GetOpaque(promise, JS_CLASS_PROMISE); struct list_head *el, *el1; int i; if (!s || s->promise_state != JS_PROMISE_PENDING) return; set_value(ctx, &s->promise_result, js_dup(value)); s->promise_state = JS_PROMISE_REJECTED; s->is_handled = true; for (i = 0; i < 2; i++) { list_for_each_safe(el, el1, &s->promise_reactions[i]) { JSPromiseReactionData *rd = list_entry(el, JSPromiseReactionData, link); list_del(&rd->link); promise_reaction_data_free(ctx->rt, rd); } } } "
    "static JSValue promise_reaction_job(JSContext *ctx, int argc,"
)
assert hu_prejsil_old.count("\n") == hu_prejsil_new.count("\n")
if patched.count(hu_prejsil_old) != 1:
    raise ValueError("promise_reaction_job hard unwind anchor changed")
patched = patched.replace(hu_prejsil_old, hu_prejsil_new, 1)

hu_modhelp_old = "static void js_promise_set_handled(JSContext *ctx, JSValueConst promise);"
hu_modhelp_new = (
    "static void js_promise_set_handled(JSContext *ctx, JSValueConst promise); "
    "static void qjs_promise_reject_silent(JSContext *ctx, JSValueConst promise, JSValueConst value); "
    'static JSValue qjs_module_hard_unwind_error(JSContext *ctx) { JSRuntime *rt = ctx->rt; JSValue saved_exc = rt->current_exception; uint8_t saved_hu = rt->hard_unwind_active; JSValue err; rt->current_exception = JS_UNINITIALIZED; rt->hard_unwind_active = 0; rt->suppress_debug_throw_depth++; err = JS_MakeError2(ctx, JS_INTERNAL_ERROR, false, "interrupted"); if (JS_IsException(err)) { JS_FreeValue(ctx, rt->current_exception); rt->current_exception = JS_UNINITIALIZED; err = !JS_IsUninitialized(rt->oom_module_interrupt_error) ? js_dup(rt->oom_module_interrupt_error) : JS_UNDEFINED; } rt->suppress_debug_throw_depth--; rt->current_exception = saved_exc; rt->hard_unwind_active = saved_hu; return err; } '
    "static void qjs_module_fail_hard_unwind_async_rec(JSContext *ctx, JSModuleDef *module, JSValueConst error) { int i; if (!module || module->status == JS_MODULE_STATUS_EVALUATED) return; if (module->hard_unwind_deferred) { module->hard_unwind_deferred = 0; if (ctx->rt->hard_unwind_deferred_modules > 0) ctx->rt->hard_unwind_deferred_modules--; JS_FreeContext(ctx); } module->async_evaluation = false; module->eval_has_exception = true; module->eval_exception = js_dup(error); module->status = JS_MODULE_STATUS_EVALUATED; for (i = 0; i < module->async_parent_modules_count; i++) qjs_module_fail_hard_unwind_async_rec(ctx, module->async_parent_modules[i], error); if (module->cycle_root && module->cycle_root != module && module->cycle_root->status != JS_MODULE_STATUS_EVALUATED) qjs_module_fail_hard_unwind_async_rec(ctx, module->cycle_root, error); if (!JS_IsUndefined(module->promise)) qjs_promise_reject_silent(ctx, module->promise, error); } "
    "static void qjs_module_fail_hard_unwind_async_func(JSContext *ctx, JSValueConst cur_func) { struct list_head *el; if (JS_VALUE_GET_TAG(cur_func) != JS_TAG_OBJECT) return; list_for_each(el, &ctx->loaded_modules) { JSModuleDef *m = list_entry(el, JSModuleDef, link); if (m->status == JS_MODULE_STATUS_EVALUATING_ASYNC && JS_VALUE_GET_TAG(m->func_obj) == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(m->func_obj) == JS_VALUE_GET_OBJ(cur_func)) { JSValue fail_err = qjs_module_hard_unwind_error(ctx); qjs_module_fail_hard_unwind_async_rec(ctx, m, fail_err); JS_FreeValue(ctx, fail_err); break; } } }"
)
assert hu_modhelp_old.count("\n") == hu_modhelp_new.count("\n")
if patched.count(hu_modhelp_old) != 1:
    raise ValueError("module hard unwind helpers anchor changed")
patched = patched.replace(hu_modhelp_old, hu_modhelp_new, 1)

hu_sibjob_old = (
    "static JSValue js_async_module_execution_fulfilled(JSContext *ctx, JSValueConst this_val,"
)
hu_sibjob_new = (
    "static JSModuleDef *qjs_find_next_deferred_module(JSRuntime *rt, JSContext **out_ctx) { struct list_head *cel, *cel1, *mel; JSModuleDef *best = NULL; JSContext *best_ctx = NULL; if (rt->hard_unwind_deferred_modules == 0) return NULL; list_for_each_safe(cel, cel1, &rt->context_list) { JSContext *c = list_entry(cel, JSContext, link); uint32_t stale = 0; list_for_each(mel, &c->loaded_modules) { JSModuleDef *m = list_entry(mel, JSModuleDef, link); if (!m->hard_unwind_deferred) continue; if (m->status != JS_MODULE_STATUS_EVALUATING_ASYNC) { m->hard_unwind_deferred = 0; if (rt->hard_unwind_deferred_modules > 0) rt->hard_unwind_deferred_modules--; stale++; continue; } if (!best || m->async_evaluation_timestamp < best->async_evaluation_timestamp) { best = m; best_ctx = c; } } while (stale-- > 0) JS_FreeContext(c); } if (out_ctx) *out_ctx = best_ctx; return best; } "
    "static JSValue qjs_async_module_resume_deferred(JSContext *ctx, JSModuleDef *m) { if (!m || m->status != JS_MODULE_STATUS_EVALUATING_ASYNC) return JS_UNDEFINED; if (m->has_tla) { if (js_execute_async_module(ctx, m) < 0 && unlikely(ctx->rt->hard_unwind_active)) { JSValue fail_err = qjs_module_hard_unwind_error(ctx); qjs_module_fail_hard_unwind_async_rec(ctx, m, fail_err); JS_FreeValue(ctx, fail_err); return JS_EXCEPTION; } return JS_UNDEFINED; } else { JSValue error; if (js_execute_sync_module(ctx, m, &error) < 0) { if (unlikely(ctx->rt->hard_unwind_active)) { JSValue fail_err = qjs_module_hard_unwind_error(ctx); JS_FreeValue(ctx, error); qjs_module_fail_hard_unwind_async_rec(ctx, m, fail_err); JS_FreeValue(ctx, fail_err); return JS_EXCEPTION; } JSValue m_obj = JS_NewModuleValue(ctx, m); js_async_module_execution_rejected(ctx, JS_UNDEFINED, 1, vc(&error), 0, vc(&m_obj)); JS_FreeValue(ctx, m_obj); JS_FreeValue(ctx, error); } else { js_set_module_evaluated(ctx, m); } return unlikely(ctx->rt->hard_unwind_active) ? JS_EXCEPTION : JS_UNDEFINED; } } "
    "static void qjs_module_defer_siblings_hard_unwind(JSContext *ctx, ExecModuleList *exec_list, int start) { int j; for (j = start; j < exec_list->count; j++) { JSModuleDef *rem = exec_list->tab[j]; if (rem->status != JS_MODULE_STATUS_EVALUATED && !rem->hard_unwind_deferred) { rem->hard_unwind_deferred = 1; ctx->rt->hard_unwind_deferred_modules++; JS_DupContext(ctx); } } } "
    "static JSValue js_async_module_execution_fulfilled(JSContext *ctx, JSValueConst this_val,"
)
assert hu_sibjob_old.count("\n") == hu_sibjob_new.count("\n")
if patched.count(hu_sibjob_old) != 1:
    raise ValueError("js_async_module_execution_fulfilled decl anchor changed")
patched = patched.replace(hu_sibjob_old, hu_sibjob_new, 1)

hu_afres_old = (
    "static bool js_async_function_resume(JSContext *ctx, JSAsyncFunctionData *s)\n"
    "{\n"
    "    bool is_success = true;\n"
    "    JSValue func_ret, ret2;\n"
    "\n"
    "    func_ret = async_func_resume(ctx, &s->func_state);\n"
    "    if (JS_IsException(func_ret)) {\n"
    "    fail:\n"
    "        if (unlikely(JS_IsUncatchableError(ctx->rt->current_exception))) {\n"
    "            is_success = false;"
)
hu_afres_new = (
    "static void qjs_module_fail_hard_unwind_async_func(JSContext *ctx, JSValueConst cur_func); static bool js_async_function_resume(JSContext *ctx, JSAsyncFunctionData *s)\n"
    "{\n"
    "    bool is_success = true;\n"
    "    JSValue func_ret, ret2;\n"
    "\n"
    "    func_ret = async_func_resume(ctx, &s->func_state);\n"
    "    if (JS_IsException(func_ret)) {\n"
    "    fail:\n"
    "        if (unlikely(JS_IsUncatchableError(ctx->rt->current_exception))) {\n"
    "            is_success = false; if (unlikely(ctx->rt->hard_unwind_active)) qjs_module_fail_hard_unwind_async_func(ctx, s->func_state.frame.cur_func);"
)
assert hu_afres_old.count("\n") == hu_afres_new.count("\n")
if patched.count(hu_afres_old) != 1:
    raise ValueError("js_async_function_resume hard unwind anchor changed")
patched = patched.replace(hu_afres_old, hu_afres_new, 1)

hu_amodful_old = (
    "        } else if (m->has_tla) {\n"
    "            js_execute_async_module(ctx, m);\n"
    "        } else {\n"
    "            JSValue error;\n"
    "            if (js_execute_sync_module(ctx, m, &error) < 0) {\n"
    "                JSValue m_obj = JS_NewModuleValue(ctx, m);\n"
    "                js_async_module_execution_rejected(ctx, JS_UNDEFINED,\n"
    "                                                   1, vc(&error),\n"
    "                                                   0, vc(&m_obj));\n"
    "                JS_FreeValue(ctx, m_obj);\n"
    "                JS_FreeValue(ctx, error);\n"
    "            } else {\n"
    "                js_set_module_evaluated(ctx, m);\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "    js_free(ctx, exec_list->tab);\n"
    "    return JS_UNDEFINED;"
)
hu_amodful_new = (
    "        } else if (m->has_tla) {\n"
    "            if (js_execute_async_module(ctx, m) < 0 && unlikely(ctx->rt->hard_unwind_active)) { JSValue fail_err = qjs_module_hard_unwind_error(ctx); qjs_module_fail_hard_unwind_async_rec(ctx, m, fail_err); qjs_module_defer_siblings_hard_unwind(ctx, exec_list, i + 1); JS_FreeValue(ctx, fail_err); js_free(ctx, exec_list->tab); return JS_EXCEPTION; }\n"
    "        } else {\n"
    "            JSValue error;\n"
    "            if (js_execute_sync_module(ctx, m, &error) < 0) {\n"
    "                if (unlikely(ctx->rt->hard_unwind_active)) { JSValue fail_err = qjs_module_hard_unwind_error(ctx); JS_FreeValue(ctx, error); qjs_module_fail_hard_unwind_async_rec(ctx, m, fail_err); qjs_module_defer_siblings_hard_unwind(ctx, exec_list, i + 1); JS_FreeValue(ctx, fail_err); js_free(ctx, exec_list->tab); return JS_EXCEPTION; } JSValue m_obj = JS_NewModuleValue(ctx, m);\n"
    "                js_async_module_execution_rejected(ctx, JS_UNDEFINED,\n"
    "                                                   1, vc(&error),\n"
    "                                                   0, vc(&m_obj));\n"
    "                JS_FreeValue(ctx, m_obj);\n"
    "                JS_FreeValue(ctx, error);\n"
    "            } else {\n"
    "                js_set_module_evaluated(ctx, m);\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "    js_free(ctx, exec_list->tab);\n"
    "    return unlikely(ctx->rt->hard_unwind_active) ? JS_EXCEPTION : JS_UNDEFINED;"
)
assert hu_amodful_old.count("\n") == hu_amodful_new.count("\n")
if patched.count(hu_amodful_old) != 1:
    raise ValueError("js_async_module_execution_fulfilled hard unwind anchor changed")
patched = patched.replace(hu_amodful_old, hu_amodful_new, 1)

hu_evalmod_old = (
    "    if (js_inner_module_evaluation(ctx, m, 0, &stack_top, &result) < 0) {\n"
    "        while (stack_top != NULL) {"
)
hu_evalmod_new = (
    "    if (js_inner_module_evaluation(ctx, m, 0, &stack_top, &result) < 0) {\n"
    "        if (unlikely(ctx->rt->hard_unwind_active)) { JSValue fail_err = qjs_module_hard_unwind_error(ctx); while (stack_top != NULL) { m1 = stack_top; m1->status = JS_MODULE_STATUS_EVALUATED; m1->async_evaluation = false; m1->eval_has_exception = true; m1->eval_exception = js_dup(fail_err); m1->cycle_root = m; stack_top = m1->stack_prev; } if (!m->eval_has_exception) { m->status = JS_MODULE_STATUS_EVALUATED; m->async_evaluation = false; m->eval_has_exception = true; m->eval_exception = js_dup(fail_err); m->cycle_root = m; } qjs_promise_reject_silent(ctx, m->promise, fail_err); JS_FreeValue(ctx, fail_err); return JS_EXCEPTION; } while (stack_top != NULL) {"
)
assert hu_evalmod_old.count("\n") == hu_evalmod_new.count("\n")
if patched.count(hu_evalmod_old) != 1:
    raise ValueError("js_evaluate_module hard unwind anchor changed")
patched = patched.replace(hu_evalmod_old, hu_evalmod_new, 1)

hu_catch_iter_old = (
    "                    JS_IteratorClose(ctx, sp[-1], true);\n                } else {"
)
hu_catch_iter_new = (
    "                    JS_IteratorClose(ctx, sp[-1], true); if (unlikely(JS_IsUncatchableError(rt->current_exception))) break;\n"
    "                } else {"
)
assert hu_catch_iter_old.count("\n") == hu_catch_iter_new.count("\n")
if patched.count(hu_catch_iter_old) != 1:
    raise ValueError("JS_CallInternal iterator close break anchor changed")
patched = patched.replace(hu_catch_iter_old, hu_catch_iter_new, 1)

hu_prim_old = (
    "    JSValue method, ret;\n    if (JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT)\n        return val;"
)
hu_prim_new = (
    "    JSValue method, ret;\n"
    "    if (JS_VALUE_GET_TAG(val) != JS_TAG_OBJECT) return val;\n"
    '    if (unlikely(qjs_hard_unwind_is_sentinel(ctx->rt, val) || qjs_hard_unwind_is_module_error(ctx->rt, val))) { JS_FreeValue(ctx, val); return JS_NewStringLen(ctx, "InternalError: interrupted", 26); }'
)
assert hu_prim_old.count("\n") == hu_prim_new.count("\n")
if patched.count(hu_prim_old) != 1:
    raise ValueError("JS_ToPrimitiveFree anchor changed")
patched = patched.replace(hu_prim_old, hu_prim_new, 1)

hu_thr_old = (
    "static void JS_ThrowInterrupted(JSContext *ctx)\n"
    "{\n"
    '    JS_ThrowInternalError(ctx, "interrupted");\n'
    "    JS_SetUncatchableError(ctx, ctx->rt->current_exception);\n"
    "}"
)
hu_thr_new = (
    "static void JS_ThrowInterrupted(JSContext *ctx)\n{\n    qjs_hard_unwind_throw(ctx);\n\n}"
)
assert hu_thr_old.count("\n") == hu_thr_new.count("\n")
if patched.count(hu_thr_old) != 1:
    raise ValueError("JS_ThrowInterrupted anchor changed")
patched = patched.replace(hu_thr_old, hu_thr_new, 1)

fixes.append(
    dict(
        mechanism="Runtime-owned OOM-proof zero-callback hard unwind and diagnostics",
        source="src/common/internal/hard-unwind.inc",
    )
)

# Guard upstream js_parse_class & resolve_labels DynBuf OOM writes (same-line, 0 line drift).
oom_guards = (
    (
        "    put_u32(fd->byte_code.buf + ctor_cpool_offset, ctor_fd->parent_cpool_idx);",
        "    if (dbuf_error(&fd->byte_code)) goto fail; put_u32(fd->byte_code.buf + ctor_cpool_offset, ctor_fd->parent_cpool_idx);",
        "js_parse_class ctor_cpool_offset OOM guard",
    ),
    (
        "            cf->fields_init_fd->byte_code.buf[cf->brand_push_pos] = OP_push_true;",
        "            if (dbuf_error(&cf->fields_init_fd->byte_code)) goto fail; cf->fields_init_fd->byte_code.buf[cf->brand_push_pos] = OP_push_true;",
        "js_parse_class brand_push_pos OOM guard",
    ),
    (
        "                    re_next = re->next;\n                    switch (re->size) {",
        "                    re_next = re->next;\n                    if (!dbuf_error(&bc_out) && (size_t)re->addr + (size_t)re->size <= bc_out.size) switch (re->size) {",
        "resolve_labels bc_out OOM relocation guard",
    ),
    (
        "    /* recompute scope linkage */\n    for (scope = 0; scope < fd->scope_count; scope++) {",
        "    /* recompute scope linkage */\n    if (dbuf_error(&fd->byte_code) || dbuf_error(&fd->pc2line)) { JS_ThrowOutOfMemory(ctx); goto fail; } for (scope = 0; scope < fd->scope_count; scope++) {",
        "js_create_function truncated byte_code OOM guard",
    ),
    (
        "    for (i = 0, jp = s->jump_slots; i < s->jump_count; i++, jp++) {",
        "    for (i = 0, jp = s->jump_slots; !dbuf_error(&bc_out) && i < s->jump_count; i++, jp++) {",
        "resolve_labels jump_slots shrink OOM guard",
    ),
    (
        " fail:\n    /* XXX: not safe */\n    dbuf_free(&bc_out);",
        " fail:\n    for (i = 0; i < s->label_count; i++) { for (re = label_slots[i].first_reloc; re != NULL; re = re_next) { re_next = re->next; js_free(ctx, re); } label_slots[i].first_reloc = NULL; }\n    dbuf_free(&bc_out);",
        "resolve_labels fail path RelocEntry leak fix",
    ),
    (
        "        if (dbuf_claim(bc, chunk_size))\n            return -1;\n        dbuf_put(bc, bc->buf + pos_next, chunk_size);",
        "        if (dbuf_error(bc) || !bc->buf || dbuf_claim(bc, chunk_size))\n            return -1;\n        dbuf_put(bc, bc->buf + pos_next, chunk_size);",
        "js_parse_for_in_of bc->buf OOM guard",
    ),
    (
        "                if (dbuf_claim(bc, chunk_size))\n                    return -1;\n                dbuf_put(bc, bc->buf + pos_cont, chunk_size);",
        "                if (dbuf_error(bc) || !bc->buf || dbuf_claim(bc, chunk_size))\n                    return -1;\n                dbuf_put(bc, bc->buf + pos_cont, chunk_size);",
        "js_parse_for bc->buf OOM guard",
    ),
    (
        "    if (js_resize_array(s->ctx, (void *)&fd->cpool, sizeof(fd->cpool[0]),\n"
        "                        &fd->cpool_size, fd->cpool_count + 1))\n"
        "        return -1;",
        "    if (js_resize_array(s->ctx, (void *)&fd->cpool, sizeof(fd->cpool[0]),\n"
        "                        &fd->cpool_size, fd->cpool_count + 1))\n"
        "        { JS_FreeValue(s->ctx, val); return -1; }",
        "cpool_add OOM val leak fix",
    ),
    (
        "    s->token.u.num.val = js_float64(strtod((const char *)p_start, NULL));",
        "    { JSATODTempMem _json_atod_mem; s->token.u.num.val = js_float64("
        "js_atod((const char *)p_start, NULL, 10, 0, &_json_atod_mem)); }",
        "json_parse_number locale-independent js_atod fix",
    ),
)
for oom_old, oom_new, oom_desc in oom_guards:
    assert oom_old.count("\n") == oom_new.count("\n")
    if patched.count(oom_old) != 1:
        raise ValueError(f"{oom_desc} anchor changed")
    patched = patched.replace(oom_old, oom_new, 1)
fixes.append(
    dict(
        mechanism="Parser class-init & label-relocation DynBuf OOM write guards",
        source="tools/common/backports/backport-core.py",
    )
)

# Single-slot per-thread cache for pure Gregorian calendar decomposition in get_date_fields.
# Local timezone offset tz = -getTimezoneOffset(d) is ALWAYS computed fresh before cache lookup,
# so mid-process TZ / tzset() switches take effect immediately on the very next call.
date_cache_old = "    /* result is >= 0, we can use % */\n    h = math_mod(d, 86400000);"
date_cache_new = (
    "    /* result is >= 0, we can use % */ QjsDateFieldsCache *qjs_dc = qjs_date_fields_cache_tls_ptr(); if (likely(qjs_dc->valid && qjs_dc->d == d)) { memcpy(fields, qjs_dc->fields, 8 * sizeof(double)); fields[8] = tz; return true; }\n"
    "    h = math_mod(d, 86400000);"
)
date_store_old = "    fields[8] = tz;\n    return true;"
date_store_new = (
    "    fields[8] = tz;\n"
    "    qjs_dc->d = d; memcpy(qjs_dc->fields, fields, 8 * sizeof(double)); qjs_dc->valid = 1; return true;"
)
if patched.count(date_cache_old) != 1 or patched.count(date_store_old) != 1:
    raise ValueError("get_date_fields cache anchor changed")
patched = patched.replace(date_cache_old, date_cache_new, 1).replace(
    date_store_old, date_store_new, 1
)
fixes.append(
    dict(
        mechanism="Single-slot get_date_fields pure calendar decomposition cache (fresh TZ offset)",
        source="tools/common/backports/backport-core.py",
    )
)

# Win32 tick-guarded getTimezoneOffset cache: avoids ~300 ns GetTimeZoneInformation() on every
# Date getter call within the same ~15.6 ms timer tick while staying 100% KERNEL32.dll-only and
# observing dynamic OS timezone/DST updates across ticks. Exact line-count preserved.
win_tz_old = (
    "    DWORD r;\n"
    "    TIME_ZONE_INFORMATION t;\n"
    "    r = GetTimeZoneInformation(&t);\n"
    "    if (r == TIME_ZONE_ID_INVALID)\n"
    "        return 0;\n"
    "    if (r == TIME_ZONE_ID_DAYLIGHT)\n"
    "         return (int)(t.Bias + t.DaylightBias);\n"
    "    return (int)t.Bias;"
)
win_tz_new = (
    "    DWORD r; TIME_ZONE_INFORMATION t; uint64_t qjs_nt = GetTickCount64(); typedef struct { uint64_t t; int b; uint8_t ok; } qjs_wtz_t_;\n"
    "#ifdef _MSC_VER\n"
    "    static __declspec(thread) qjs_wtz_t_ qjs_wtz_c; qjs_wtz_t_ *qjs_wtz = &qjs_wtz_c;\n"
    "#else\n"
    "    static _Thread_local qjs_wtz_t_ qjs_wtz_c; qjs_wtz_t_ *qjs_wtz = &qjs_wtz_c;\n"
    "#endif\n"
    "    if (likely(qjs_wtz->ok && qjs_nt == qjs_wtz->t)) return qjs_wtz->b;\n"
    "    r = GetTimeZoneInformation(&t); qjs_wtz->b = (r == TIME_ZONE_ID_INVALID) ? 0 : (r == TIME_ZONE_ID_DAYLIGHT ? (int)(t.Bias + t.DaylightBias) : (int)t.Bias); qjs_wtz->t = qjs_nt; qjs_wtz->ok = 1; return qjs_wtz->b;"
)
if patched.count(win_tz_old) != 1:
    raise ValueError("Win32 getTimezoneOffset anchor changed")
patched = patched.replace(win_tz_old, win_tz_new, 1)
fixes.append(
    dict(
        mechanism="Win32 GetTickCount64-guarded getTimezoneOffset bias cache (KERNEL32.dll only)",
        source="tools/common/backports/backport-core.py",
    )
)

# W4B: Route js_compile_regexp through TLS compiled-bytecode cache.
re_compile_decl_old = (
    "static JSValue js_compile_regexp(JSContext *ctx, JSValueConst pattern,\n"
    "                                 JSValueConst flags)\n{"
)
re_compile_decl_new = (
    "static uint8_t *qjs_lre_compile_cached(int *, char *, int, const char *, size_t, int, JSContext *); static JSValue js_compile_regexp(JSContext *ctx, JSValueConst pattern,\n"
    "                                 JSValueConst flags)\n{"
)
re_compile_old = (
    "    re_bytecode_buf = lre_compile(&re_bytecode_len, error_msg,\n"
    "                                  sizeof(error_msg), str, len, re_flags, ctx);"
)
re_compile_new = (
    "    re_bytecode_buf = qjs_lre_compile_cached(&re_bytecode_len, error_msg,\n"
    "                                  sizeof(error_msg), str, len, re_flags, ctx);"
)
if patched.count(re_compile_decl_old) != 1 or patched.count(re_compile_old) != 1:
    raise ValueError("js_compile_regexp cache anchor changed")
patched = patched.replace(re_compile_decl_old, re_compile_decl_new, 1).replace(
    re_compile_old, re_compile_new, 1
)
fixes.append(
    dict(
        mechanism="TLS compiled-RegExp bytecode cache in js_compile_regexp",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# W5B: Fast multi-arg 8-bit String.fromCharCode avoiding StringBuffer/realloc.
from_cc_old = (
    "static JSValue js_string_fromCharCode(JSContext *ctx, JSValueConst this_val,\n"
    "                                      int argc, JSValueConst *argv)\n"
    "{\n"
    "    int i;\n"
    "    StringBuffer b_s, *b = &b_s;"
)
from_cc_new = (
    "static JSValue qjs_string_from_char_code_fast(JSContext *ctx, int argc, JSValueConst *argv); static JSValue js_string_fromCharCode(JSContext *ctx, JSValueConst this_val,\n"
    "                                      int argc, JSValueConst *argv)\n"
    "{\n"
    "    int i; { JSValue fast_fc = qjs_string_from_char_code_fast(ctx, argc, argv); if (!JS_IsUninitialized(fast_fc)) return fast_fc; }\n"
    "    StringBuffer b_s, *b = &b_s;"
)
if patched.count(from_cc_old) != 1:
    raise ValueError("js_string_fromCharCode fast-path anchor changed")
patched = patched.replace(from_cc_old, from_cc_new, 1)
fixes.append(
    dict(
        mechanism="Multi-arg 8-bit String.fromCharCode fast path",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# W6A-3: Fast {value, done} / {done, value} unpack in JS_IteratorNext.
iter_unpack_old = (
    "    } else {\n"
    "        done_val = JS_GetProperty(ctx, obj, JS_ATOM_done);\n"
    "        if (JS_IsException(done_val))\n"
    "            goto fail;\n"
    "        *pdone = JS_ToBoolFree(ctx, done_val);\n"
    "        value = JS_UNDEFINED;\n"
    "        if (!*pdone) {\n"
    "            value = JS_GetProperty(ctx, obj, JS_ATOM_value);\n"
    "        }\n"
    "        JS_FreeValue(ctx, obj);\n"
    "        return value;\n"
    "    }"
)
iter_unpack_new = (
    "    } else { if (likely(qjs_iterator_unpack_fast(obj, &value, pdone))) { JS_FreeValue(ctx, obj); return value; }\n"
    "        done_val = JS_GetProperty(ctx, obj, JS_ATOM_done);\n"
    "        if (JS_IsException(done_val))\n"
    "            goto fail;\n"
    "        *pdone = JS_ToBoolFree(ctx, done_val);\n"
    "        value = JS_UNDEFINED;\n"
    "        if (!*pdone) {\n"
    "            value = JS_GetProperty(ctx, obj, JS_ATOM_value);\n"
    "        }\n"
    "        JS_FreeValue(ctx, obj);\n"
    "        return value;\n"
    "    }"
)
iter_decl_old = (
    "static JSValue JS_IteratorNext(JSContext *ctx, JSValueConst enum_obj,\n"
    "                               JSValueConst method,"
)
iter_decl_new = (
    "static bool qjs_iterator_unpack_fast(JSValueConst obj, JSValue *out_val, int *pdone); static JSValue JS_IteratorNext(JSContext *ctx, JSValueConst enum_obj,\n"
    "                               JSValueConst method,"
)
if patched.count(iter_unpack_old) != 1 or patched.count(iter_decl_old) != 1:
    raise ValueError("JS_IteratorNext fast-path anchor changed")
patched = patched.replace(iter_decl_old, iter_decl_new, 1).replace(
    iter_unpack_old, iter_unpack_new, 1
)
fixes.append(
    dict(
        mechanism="Fast {value,done} unpack in JS_IteratorNext",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

# Tier 1 Cuts F & G: normalize() ASCII fastpath, direct C RegExp test/replace/match/split,
# dense fast-array reduce/reduceRight, and Proxy.has invariant fast-skip.
norm_old = (
    "static JSValue js_string_normalize(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv)\n"
    "{\n"
)
norm_new = (
    "static JSValue qjs_string_normalize_ascii_fast(JSContext *ctx, JSValueConst val, int argc, JSValueConst *argv);\n"
    "static JSValue js_string_normalize(JSContext *ctx, JSValueConst this_val,\n"
    "                                   int argc, JSValueConst *argv) {\n"
)
norm_body_old = (
    "    val = JS_ToStringCheckObject(ctx, this_val);\n"
    "    if (JS_IsException(val))\n"
    "        return val;\n"
    "    buf = NULL; // appease bogus -Wmaybe-uninitialized warning"
)
norm_body_new = (
    "    val = JS_ToStringCheckObject(ctx, this_val);\n"
    "    if (JS_IsException(val))\n"
    "        return val;\n"
    "    { JSValue _nf = qjs_string_normalize_ascii_fast(ctx, val, argc, argv); if (!JS_IsUninitialized(_nf)) return _nf; } buf = NULL;"
)
assert norm_old.count("\n") == norm_new.count("\n")
assert norm_body_old.count("\n") == norm_body_new.count("\n")
if patched.count(norm_old) != 1 or patched.count(norm_body_old) != 1:
    raise ValueError("js_string_normalize anchor changed")
patched = patched.replace(norm_old, norm_new, 1).replace(norm_body_old, norm_body_new, 1)

arr_red_old = (
    "static JSValue js_array_reduce(JSContext *ctx, JSValueConst this_val,\n"
    "                               int argc, JSValueConst *argv, int special)\n"
    "{\n"
)
arr_red_new = (
    "static JSValue qjs_array_reduce_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int special);\n"
    "static JSValue js_array_reduce(JSContext *ctx, JSValueConst this_val,\n"
    "                               int argc, JSValueConst *argv, int special) {\n"
)
arr_red_body_old = "    acc = JS_UNDEFINED;\n    val = JS_UNDEFINED;"
arr_red_body_new = (
    "    { JSValue _ar = qjs_array_reduce_fast(ctx, this_val, argc, argv, special); if (!JS_IsUninitialized(_ar)) return _ar; }\n"
    "    acc = JS_UNDEFINED; val = JS_UNDEFINED;"
)
assert arr_red_old.count("\n") == arr_red_new.count("\n")
assert arr_red_body_old.count("\n") == arr_red_body_new.count("\n")
if patched.count(arr_red_old) != 1 or patched.count(arr_red_body_old) != 1:
    raise ValueError("js_array_reduce anchor changed")
patched = patched.replace(arr_red_old, arr_red_new, 1).replace(
    arr_red_body_old, arr_red_body_new, 1
)

fixes.append(
    dict(
        mechanism="Tier 1 Cuts E-G & OP_append spread: ASCII char cache, split(''), normalize ASCII, direct C RegExp test/replace/match/split, dense reduce, dense OP_append",
        source="src/common/internal/framework-fastpaths.inc",
    )
)

append_old = (
    "static __exception int js_append_enumerate(JSContext *ctx, JSValue *sp)\n"
    "{\n"
    "    JSValue iterator, enumobj, method, value;\n"
)
append_new = (
    "static int qjs_append_fast_array(JSContext *ctx, JSValue *sp);\n"
    "static __exception int js_append_enumerate(JSContext *ctx, JSValue *sp) {\n"
    "    JSValue iterator, enumobj, method, value; { int _fa = qjs_append_fast_array(ctx, sp); if (likely(_fa != 0)) return _fa > 0 ? 0 : -1; }\n"
)
assert append_old.count("\n") == append_new.count("\n")
if patched.count(append_old) != 1:
    raise ValueError("js_append_enumerate anchor changed")
patched = patched.replace(append_old, append_new, 1)

arr_from_old = (
    "static JSValue js_array_from(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv)\n"
    "{\n"
)
arr_from_new = (
    "static JSValue qjs_array_from_fast(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);\n"
    "static JSValue js_array_from(JSContext *ctx, JSValueConst this_val,\n"
    "                             int argc, JSValueConst *argv) { { JSValue _af = qjs_array_from_fast(ctx, this_val, argc, argv); if (!JS_IsUninitialized(_af)) return _af; }\n"
)
assert arr_from_old.count("\n") == arr_from_new.count("\n")
if patched.count(arr_from_old) != 1:
    raise ValueError("js_array_from anchor changed")
patched = patched.replace(arr_from_old, arr_from_new, 1)

# Unified QBC v2 (lazy mmap .qbc) overlay hooks: tail fields (ABI-neutral) + materialize/free hooks.
# Must run BEFORE debugger_overlay so JS_CallInternalDebug inherits qjs_lazy_materialize_func!
_lazy_hooks = [
    (
        "\n\nstatic void js_autoinit_free(JSRuntime *rt, JSProperty *pr)",
        '\n#include "src/common/property/lazy-init.h"\nstatic void js_autoinit_free(JSRuntime *rt, JSProperty *pr)',
        "deferred property declarations",
    ),
    (
        "    JS_FreeContext(js_autoinit_get_realm(pr));",
        "    QJSPropertyInit *init = qjs_deferred_init(pr); if (init) qjs_free_deferred_init(rt, init); JS_FreeContext(js_autoinit_get_realm(pr));",
        "deferred property release",
    ),
    (
        "    mark_func(rt, &js_autoinit_get_realm(pr)->header);",
        "    QJSPropertyInit *init = qjs_deferred_init(pr); if (init && init->kind == QJS_INIT_GLOBAL && init->u.loader) mark_func(rt, &init->u.loader->header); mark_func(rt, &js_autoinit_get_realm(pr)->header);",
        "deferred loader GC traversal",
    ),
    (
        "    switch ((uintptr_t)opaque) {\n    default:\n        abort();\n    case JS_BUILTIN_ARRAY_FROMASYNC:",
        "    switch (((const QJSPropertyInit *)opaque)->kind) {\n    default:\n        abort();\n    case JS_BUILTIN_ARRAY_FROMASYNC:",
        "typed bytecode initializer",
    ),
    (
        "    JSAutoInitFunc *func;\n\n    if (js_shape_prepare_update(ctx, p, &prs))",
        "    JSAutoInitFunc *func;\n    QJSPropertyInit *init = qjs_deferred_init(pr); if (init) return qjs_resolve_deferred_init(ctx, p, prop, pr, prs, init);\n    if (js_shape_prepare_update(ctx, p, &prs))",
        "deferred property dispatch",
    ),
    # Intercept only writes made while the global's loader is running. Keep
    # ordinary AUTOINIT reads (including recursive reads) on the original path.
    (
        "            /* Instantiate property and retry (potentially useless) */\n"
        "            if (JS_AutoInitProperty(ctx, p, prop, pr, prs))",
        "            if (qjs_global_is_loading(pr)) { if (!(prs->flags & JS_PROP_WRITABLE)) goto read_only_prop; "
        "return qjs_publish_deferred_value(ctx, p, pr, prs, val, false) ? -1 : true; }\n"
        "            if (JS_AutoInitProperty(ctx, p, prop, pr, prs))",
        "assign to a loading global",
    ),
    (
        "                /* Instantiate property and retry (potentially useless) */\n"
        "                if (JS_AutoInitProperty(ctx, p1, prop, pr, prs))",
        "                if (qjs_global_is_loading(pr)) { if (!(prs->flags & JS_PROP_WRITABLE)) goto read_only_prop; break; }\n"
        "                if (JS_AutoInitProperty(ctx, p1, prop, pr, prs))",
        "assign through a loading global on the prototype",
    ),
    # check_define_prop_flags already ran. Attribute-only updates preserve the
    # pending value. For a replacement, retry the normal descriptor update on
    # a plain slot so the engine owns accessor conversion and flag changes.
    (
        "            /* Instantiate property and retry */\n"
        "            if (JS_AutoInitProperty(ctx, p, prop, pr, prs))\n"
        "                return -1;\n"
        "            goto redo_prop_update;",
        "            if (qjs_global_is_loading(pr)) {\n"
        "                if (!(flags & (JS_PROP_HAS_VALUE | JS_PROP_HAS_GET | JS_PROP_HAS_SET))) "
        "return js_update_property_flags(ctx, p, &prs, get_prop_flags(flags, prs->flags)) ? -1 : true;\n"
        "                if (!(prs->flags & (JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE))) { goto not_configurable; } "
        "if (qjs_publish_deferred_value(ctx, p, pr, prs, JS_UNDEFINED, false)) return -1;\n"
        "            } else if (JS_AutoInitProperty(ctx, p, prop, pr, prs)) { return -1; } goto redo_prop_update;",
        "redefine a loading global",
    ),
    (
        "(void *)(uintptr_t)JS_BUILTIN_ARRAY_FROMASYNC,",
        "&qjs_array_from_async_init,",
        "typed builtin ARRAY_FROMASYNC",
    ),
    (
        "(void *)(uintptr_t)JS_BUILTIN_ITERATOR_ZIP,",
        "&qjs_iterator_zip_init,",
        "typed builtin ITERATOR_ZIP",
    ),
    (
        "(void *)(uintptr_t)JS_BUILTIN_ITERATOR_ZIP_KEYED,",
        "&qjs_iterator_zip_keyed_init,",
        "typed builtin ITERATOR_ZIP_KEYED",
    ),
    (
        "} JSFunctionBytecode;",
        "struct QJSLazyFuncState *lazy_state; } JSFunctionBytecode;",
        "JSFunctionBytecode lazy_state tail field",
    ),
    (
        "    JSRuntimeFinalizerState *finalizers;",
        "    JSRuntimeFinalizerState *finalizers; uint32_t lazy_funcs_total, lazy_funcs_materialized, lazy_atoms_total, lazy_atoms_interned;",
        "JSRuntime lazy stats fields",
    ),
    (
        "int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx)",
        "static __maybe_unused int qjs_lazy_materialize_func(JSContext *ctx, JSFunctionBytecode *b); static __maybe_unused void qjs_lazy_free_func(JSRuntime *rt, JSFunctionBytecode *b); static __maybe_unused int qjs_lazy_pc2line_is_borrowed(const JSFunctionBytecode *b); static __maybe_unused void qjs_lazy_account_bytecode_memory(const JSFunctionBytecode *b, int *pmemory_used_count, int *pjs_func_size); static __maybe_unused bool qjs_qbc_can_write_lazy_obj(JSValueConst obj); static __maybe_unused uint8_t *qjs_qbc_write_lazy(JSContext *ctx, size_t *psize, JSValueConst obj, int flags); static __maybe_unused JSValue qjs_qbc_read_owned(JSContext *ctx, const uint8_t *buf, size_t buf_len, int flags); int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx)",
        "lazy forward declarations",
    ),
    (
        "    b = p->u.func.function_bytecode;\n\n    if (unlikely(argc < b->arg_count",
        "    b = p->u.func.function_bytecode; if (unlikely(!b->byte_code_buf && b->lazy_state)) { if (unlikely(qjs_lazy_materialize_func(caller_ctx, b) < 0)) return JS_EXCEPTION; }\n\n    if (unlikely(argc < b->arg_count",
        "JS_CallInternal lazy materialization hook",
    ),
    (
        "    b = p->u.func.function_bytecode;\n    sf->is_strict_mode = b->is_strict_mode;",
        "    b = p->u.func.function_bytecode; if (unlikely(!b->byte_code_buf && b->lazy_state)) { if (unlikely(qjs_lazy_materialize_func(ctx, b) < 0)) return -1; }\n    sf->is_strict_mode = b->is_strict_mode;",
        "async_func_init lazy materialization hook",
    ),
    (
        "    if (b->pc2line_buf && !(b->byte_code_buf && b->pc2line_buf + b->pc2line_len == b->byte_code_buf)) js_free_rt(rt, b->pc2line_buf);",
        "    qjs_lazy_free_func(rt, b); if (b->pc2line_buf && !(b->byte_code_buf && b->pc2line_buf + b->pc2line_len == b->byte_code_buf)) js_free_rt(rt, b->pc2line_buf);",
        "free_function_bytecode lazy cleanup hook",
    ),
]
for _lo, _ln, _ld in _lazy_hooks:
    assert _lo.count("\n") == _ln.count("\n"), _ld
    if patched.count(_lo) != 1:
        raise ValueError(f"expected 1 {_ld} site, got {patched.count(_lo)}")
    patched = patched.replace(_lo, _ln, 1)

# Pure-C fast fmod and 2-bucket inline JSMapState + embedded JSWeakRefRecord with O(1) weak_pprev
# (0 net line delta, shared across all backends including WIN_X86_64, WASM32_*, and PORTABLE).
_pure_c_fast_hooks = [
    (
        "#define MALLOC_OVERHEAD  8\n#endif\n\n#if defined(__NEWLIB__)",
        "#define MALLOC_OVERHEAD  8\n#endif\n"
        "static inline double qjs_fast_fmod(double d1, double d2) { double ad2 = fabs(d2); if (likely(ad2 > 0.0 && ad2 < 4503599627370496.0 && d1 > -4503599627370496.0 && d1 < 4503599627370496.0)) { int64_t i1 = (int64_t)d1, i2 = (int64_t)ad2; if (likely((double)i1 == d1 && (double)i2 == ad2)) { int64_t r = i1 % i2; return (r == 0 && signbit(d1)) ? -0.0 : (double)r; } if (fabs(d1) < ad2) return d1; if (ad2 == 1.0) { double r = d1 - trunc(d1); return (r == 0.0 && signbit(d1)) ? -0.0 : r; } } return fmod(d1, d2); }\n"
        "#if defined(__NEWLIB__)",
        "qjs_fast_fmod helper definition",
    ),
    (
        "                sp[-2] = js_number(fmod(v1, v2));",
        "                sp[-2] = js_number(qjs_fast_fmod((double)v1, (double)v2));",
        "OP_mod int-fallback qjs_fast_fmod",
    ),
    (
        "            dr = fmod(d1, d2);",
        "            dr = qjs_fast_fmod(d1, d2);",
        "OP_mod double qjs_fast_fmod",
    ),
    (
        "    mn = fmod(m, 12);",
        "    mn = qjs_fast_fmod(m, 12.0);",
        "Date MakeDay qjs_fast_fmod",
    ),
    (
        "    JSValue key;\n    JSValue value;\n} JSMapRecord;",
        "    JSValue key;\n"
        "    JSValue value; JSWeakRefRecord weak_rec; struct JSWeakRefRecord **weak_pprev;\n"
        "} JSMapRecord;",
        "JSMapRecord embedded weak_rec",
    ),
    (
        "    uint32_t record_count_threshold; /* count at which a hash table\n"
        "                                        resize is needed */\n"
        "} JSMapState;",
        "    uint32_t record_count_threshold;\n"
        "    struct list_head inline_buckets[2];\n"
        "} JSMapState;",
        "JSMapState inline_buckets[2]",
    ),
    (
        "    s->hash_size = 1;\n"
        "    s->hash_table = js_malloc(ctx, sizeof(s->hash_table[0]) * s->hash_size);\n"
        "    if (!s->hash_table)\n"
        "        goto fail;\n"
        "    init_list_head(&s->hash_table[0]);\n"
        "    s->record_count_threshold = 4;",
        "    s->hash_size = 2;\n"
        "    s->hash_table = s->inline_buckets;\n"
        "    init_list_head(&s->inline_buckets[0]);\n"
        "    init_list_head(&s->inline_buckets[1]);\n"
        "    /* inline 2-bucket fast init */\n"
        "    s->record_count_threshold = 4;",
        "js_map_constructor inline 2-bucket init",
    ),
    (
        "    new_hash_size = (s->hash_size == 1) ? 8 : (s->hash_size * 2);\n\n\n\n"
        "    new_hash_table = js_realloc(ctx, s->hash_table,\n"
        "                                sizeof(new_hash_table[0]) * new_hash_size);",
        "    if (s->hash_table == s->inline_buckets) {\n"
        "        new_hash_size = 8;\n"
        "        new_hash_table = js_malloc(ctx, sizeof(new_hash_table[0]) * new_hash_size);\n"
        "    } else {\n"
        "        new_hash_size = (s->hash_size == 1) ? 8 : (s->hash_size * 2);\n"
        "        new_hash_table = js_realloc(ctx, s->hash_table, sizeof(new_hash_table[0]) * new_hash_size); }",
        "map_hash_resize inline_buckets promotion",
    ),
    (
        "        JSWeakRefRecord *wr = js_malloc(ctx, sizeof(*wr));\n"
        "        if (unlikely(!wr)) { js_free(ctx, mr); return NULL; }\n"
        "        wr->kind = JS_WEAK_REF_KIND_MAP; wr->u.map_record = mr; insert_weakref_record(key, wr); mr->key = unsafe_unconst(key);",
        "        JSWeakRefRecord *wr = &mr->weak_rec;\n"
        "        /* embedded weak_rec: zero malloc */\n"
        "        wr->kind = JS_WEAK_REF_KIND_MAP; wr->u.map_record = mr; insert_weakref_record(key, wr); mr->key = unsafe_unconst(key);",
        "map_add_record_hashed embedded weak_rec",
    ),
    (
        "static void delete_map_weak_ref(JSRuntime *rt, JSMapRecord *mr)\n"
        "{\n"
        "    JSWeakRefRecord **pwr, *wr;\n"
        "\n"
        "    pwr = get_first_weak_ref(mr->key);\n"
        "    for(;;) {\n"
        "        wr = *pwr;\n"
        "        assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_MAP && wr->u.map_record == mr)\n"
        "            break;\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;\n"
        "    js_free_rt(rt, wr);\n"
        "}",
        "static void delete_map_weak_ref(JSRuntime *rt, JSMapRecord *mr)\n"
        "{\n"
        "    (void)rt; JSWeakRefRecord *wr = &mr->weak_rec, *next = wr->next_weak_ref, **pwr = mr->weak_pprev;\n"
        "    if (likely(pwr && *pwr == wr)) {\n"
        "        *pwr = next; if (next && next->kind == JS_WEAK_REF_KIND_MAP) next->u.map_record->weak_pprev = pwr; return;\n"
        "    }\n"
        "    pwr = get_first_weak_ref(mr->key); bool owned = true;\n"
        "    for(;;) {\n"
        "        JSWeakRefRecord *cur = *pwr; assert(cur != NULL);\n"
        "        if (cur == wr) break;\n"
        "        owned = ((unsigned)cur->kind <= (unsigned)JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY);\n"
        "        pwr = &cur->next_weak_ref;\n"
        "    }\n"
        "    *pwr = next; if (next && next->kind == JS_WEAK_REF_KIND_MAP) next->u.map_record->weak_pprev = owned ? pwr : NULL;\n"
        "}",
        "delete_map_weak_ref O(1) weak_pprev",
    ),
    (
        "        js_free_rt(rt, s->hash_table);\n        js_free_rt(rt, s);",
        "        if (s->hash_table != s->inline_buckets) js_free_rt(rt, s->hash_table);\n"
        "        js_free_rt(rt, s);",
        "js_map_finalizer inline_buckets guard",
    ),
    (
        "    pwr = get_first_weak_ref(wrd->target);\n"
        "    for(;;) {\n"
        "        wr = *pwr;\n"
        "        assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_WEAK_REF && wr->u.weak_ref_data == wrd)\n"
        "            break;\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;",
        "    pwr = get_first_weak_ref(wrd->target); bool owned = true;\n"
        "    for(;;) {\n"
        "        wr = *pwr; assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_WEAK_REF && wr->u.weak_ref_data == wrd) break;\n"
        "        owned = ((unsigned)wr->kind <= (unsigned)JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY);\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;\n"
        "    if (wr->next_weak_ref && wr->next_weak_ref->kind == JS_WEAK_REF_KIND_MAP) wr->next_weak_ref->u.map_record->weak_pprev = owned ? pwr : NULL;",
        "WeakRef unlink weak_pprev sync",
    ),
    (
        "    pwr = get_first_weak_ref(fre->target);\n"
        "    for(;;) {\n"
        "        wr = *pwr;\n"
        "        assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY && wr->u.fin_rec_entry == fre)\n"
        "            break;\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;",
        "    pwr = get_first_weak_ref(fre->target); bool owned = true;\n"
        "    for(;;) {\n"
        "        wr = *pwr; assert(wr != NULL);\n"
        "        if (wr->kind == JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY && wr->u.fin_rec_entry == fre) break;\n"
        "        owned = ((unsigned)wr->kind <= (unsigned)JS_WEAK_REF_KIND_FINALIZATION_REGISTRY_ENTRY);\n"
        "        pwr = &wr->next_weak_ref;\n"
        "    }\n"
        "    *pwr = wr->next_weak_ref;\n"
        "    if (wr->next_weak_ref && wr->next_weak_ref->kind == JS_WEAK_REF_KIND_MAP) wr->next_weak_ref->u.map_record->weak_pprev = owned ? pwr : NULL;",
        "FinalizationRegistry unlink weak_pprev sync",
    ),
    (
        "    for(wr = *first_weak_ref; wr != NULL; wr = wr_next) {\n"
        "        wr_next = wr->next_weak_ref;\n"
        "        switch(wr->kind) {",
        "    for(wr = *first_weak_ref; wr != NULL; wr = wr_next) {\n"
        "        JSWeakRefKindEnum wr_kind = wr->kind; wr_next = wr->next_weak_ref;\n"
        "        switch(wr_kind) {",
        "free_weak_refs save wr_kind",
    ),
    (
        "        default:\n"
        "            abort();\n"
        "        }\n"
        "        js_free_rt(rt, wr);\n"
        "    }\n"
        "\n"
        "    *first_weak_ref = NULL; /* fail safe */",
        "        default:\n"
        "            abort();\n"
        "        }\n"
        "        if (wr_kind != JS_WEAK_REF_KIND_MAP) js_free_rt(rt, wr);\n"
        "    }\n"
        "\n"
        "    *first_weak_ref = NULL; /* fail safe */",
        "free_weak_refs skip embedded map weak_rec free",
    ),
    (
        "static void insert_weakref_record(JSValueConst target,\n"
        "                                  struct JSWeakRefRecord *wr)\n"
        "{\n"
        "    JSWeakRefRecord **pwr = get_first_weak_ref(target);\n"
        "    /* Add the weak reference */\n"
        "    wr->next_weak_ref = *pwr;\n"
        "    *pwr = wr;\n"
        "}",
        "static void insert_weakref_record(JSValueConst target,\n"
        "                                  struct JSWeakRefRecord *wr)\n"
        "{\n"
        "    JSWeakRefRecord **pwr = get_first_weak_ref(target), *first = *pwr; wr->next_weak_ref = first;\n"
        "    if (wr->kind == JS_WEAK_REF_KIND_MAP) wr->u.map_record->weak_pprev = pwr;\n"
        "    if (first && first->kind == JS_WEAK_REF_KIND_MAP) first->u.map_record->weak_pprev = &wr->next_weak_ref;\n"
        "    *pwr = wr;\n"
        "}",
        "insert_weakref_record weak_pprev init",
    ),
    (
        "        list_del(&sh->header.link);\n"
        "        sh_alloc = js_realloc(ctx, get_alloc_from_shape(sh),\n"
        "                              get_shape_size(new_hash_size, new_size));\n"
        "        if (unlikely(!sh_alloc)) {\n"
        "            /* insert again in the GC list */\n"
        "            list_add_tail(&sh->header.link, &ctx->rt->gc_obj_list);\n"
        "            return -1;\n"
        "        }",
        "        list_del(&sh->header.link);\n"
        "        sh_alloc = js_realloc_rt(ctx->rt, get_alloc_from_shape(sh),\n"
        "                                 get_shape_size(new_hash_size, new_size));\n"
        "        if (unlikely(!sh_alloc)) {\n"
        "            list_add_tail(&sh->header.link, &ctx->rt->gc_obj_list);\n"
        "            JS_ThrowOutOfMemory(ctx);\n"
        "            return -1;\n"
        "        }",
        "resize_properties relink shape before OOM throw GC",
    ),
]
for _po, _pn, _pd in _pure_c_fast_hooks:
    assert _po.count("\n") == _pn.count("\n"), _pd
    if patched.count(_po) != 1:
        raise ValueError(f"expected 1 {_pd} site, got {patched.count(_po)}")
    patched = patched.replace(_po, _pn, 1)

if args.baseline_jit:
    from baseline_jit import core_overlay as baseline_jit_overlay

    patched = baseline_jit_overlay(patched)
    fixes.append(
        dict(
            mechanism="Optional Linux 64-bit Baseline JIT (TJIT)",
            source="src/common/jit/tjit.inc",
        )
    )

if args.debugger:
    from debugger import core_overlay as debugger_overlay

    patched = debugger_overlay(patched, text, root, args.build_root)
    fixes.append(
        dict(
            mechanism="Opt-in zero-detached-overhead Layer 1 engine debugger core and isolated debug loop",
            sources=[
                "src/common/debug/debug-hooks.h",
                "src/common/debug/debug-core.inc",
                "src/common/debug/debug-heap.inc",
            ],
        )
    )

if args.baseline_jit:
    from baseline_jit import post_debugger_overlay as baseline_jit_post_debugger

    patched = baseline_jit_post_debugger(patched)

# Fix js_array_find double-free when js_poll_interrupts fires on a subsequent iteration.
_af_old = """        JS_FreeValue(ctx, val);
        JS_FreeValue(ctx, index_val);
    }
    JS_FreeValue(ctx, obj);
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)"""
_af_new = """        JS_FreeValue(ctx, val); val = JS_UNDEFINED;
        JS_FreeValue(ctx, index_val); index_val = JS_UNDEFINED;
    }
    JS_FreeValue(ctx, obj);
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)"""
if patched.count(_af_old) != 1:
    raise ValueError(f"expected 1 js_array_find cleanup site, got {patched.count(_af_old)}")
patched = patched.replace(_af_old, _af_new, 1)

# Capsid density & embedder absorption: inline JSArrayIteratorData, QJS_SetAllowDynamicCode,
# and QJS_GetErrorSourceLocation (zero JSObject/JSContext existing-offset shifts).
_density_hooks = [
    (
        "const char *filename, int line, int flags, int scope_idx);\n    void *user_opaque;",
        "const char *filename, int line, int flags, int scope_idx);\n    void *user_opaque; uint8_t disallow_dynamic_code; uint32_t ext_ref_count;",
        "JSContext disallow_dynamic_code and ext_ref_count tail fields",
    ),
    (
        "} JSIteratorKindEnum;",
        "} JSIteratorKindEnum; typedef struct JSArrayIteratorData { JSValue obj; JSIteratorKindEnum kind; uint32_t idx; } JSArrayIteratorData;",
        "hoist JSArrayIteratorData",
    ),
    (
        "        JSValue object_data;    /* for JS_SetObjectData(): 8/16/16 bytes */",
        "        JSValue object_data; struct { JSValue stack; struct JSErrorSourceLocation *source; } error_data; /* 8/16/24 bytes */",
        "JSObject error_data union member",
    ),
    (
        "typedef struct JSCallSiteData {",
        "typedef struct JSErrorSourceLocation { JSAtom filename; int line; int column; } JSErrorSourceLocation; typedef struct JSCallSiteData {",
        "JSErrorSourceLocation typedef",
    ),
    (
        "static JSClassShortDef const js_std_class_def[] = {",
        "static __maybe_unused void js_error_finalizer(JSRuntime *rt, JSValueConst val); "
        "static __maybe_unused void qjs_store_error_source(JSContext *ctx, JSValueConst error, JSAtom filename, int line, int column); "
        "static __maybe_unused void qjs_store_error_source_cstr(JSContext *ctx, JSValueConst error, const char *filename, int line, int column); "
        "static __maybe_unused void qjs_capture_error_source_fallback(JSContext *ctx, JSValueConst error_obj, JSStackFrame *sf_start, JSValueConst filter_func, int backtrace_flags); "
        "static __maybe_unused JSValue JS_PRINTF_FORMAT_ATTR(2, 3) qjs_throw_eval_error(JSContext *ctx, JS_PRINTF_FORMAT const char *fmt, ...); "
        "static __maybe_unused JSValue qjs_new_array_iterator_object(JSContext *ctx, JSClassID class_id, JSArrayIteratorData **pit); "
        "static __maybe_unused void js_immutable_source_free_rt(JSRuntime *rt); "
        "static JSClassShortDef const js_std_class_def[] = {",
        "density helper forward declarations",
    ),
    (
        "    { JS_ATOM_Error, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_ERROR */",
        "    { JS_ATOM_Error, js_error_finalizer, js_object_data_mark }, /* JS_CLASS_ERROR */",
        "JS_CLASS_ERROR finalizer",
    ),
    (
        "    case JS_CLASS_ERROR:\n    case JS_CLASS_NUMBER:",
        "    case JS_CLASS_ERROR: p->u.error_data.stack = JS_UNDEFINED; p->u.error_data.source = NULL; goto set_exotic;\n    case JS_CLASS_NUMBER:",
        "JS_NewObjectFromShape error_data init",
    ),
    (
        "        case JS_CLASS_ERROR:             /* u.object_data */\n        case JS_CLASS_NUMBER:            /* u.object_data */",
        "        case JS_CLASS_ERROR: compute_value_size(p->u.object_data, hp); if (p->u.error_data.source) { s->memory_used_count += 1; s->memory_used_size += sizeof(*p->u.error_data.source); } break;\n        case JS_CLASS_NUMBER:            /* u.object_data */",
        "JS_ComputeMemoryUsage error_data",
    ),
    (
        "        case JS_CLASS_FOR_IN_ITERATOR:   /* u.for_in_iterator */",
        "        case JS_CLASS_ARRAY_ITERATOR: case JS_CLASS_STRING_ITERATOR: if (p->u.array_iterator_data) { if ((void *)p->u.array_iterator_data == (void *)(p + 1)) s->obj_size += sizeof(JSArrayIteratorData); else s->memory_used_count += 1; } break; case JS_CLASS_FOR_IN_ITERATOR:   /* u.for_in_iterator */",
        "JS_ComputeMemoryUsage inline array iterator",
    ),
    (
        "        case JS_CLASS_ARRAY_ITERATOR:    /* u.array_iterator_data */\n        case JS_CLASS_STRING_ITERATOR:   /* u.array_iterator_data */",
        "        /* JS_CLASS_ARRAY_ITERATOR handled inline above */\n        /* JS_CLASS_STRING_ITERATOR handled inline above */",
        "JS_ComputeMemoryUsage remove old iterator fallthrough",
    ),
    (
        "    if (filename && (backtrace_flags & JS_BACKTRACE_FLAG_SINGLE_LEVEL))",
        "    if (filename && line_num > 0) qjs_store_error_source_cstr(ctx, error_obj, filename, line_num, col_num); if (filename && (backtrace_flags & JS_BACKTRACE_FLAG_SINGLE_LEVEL))",
        "build_backtrace syntax error source capture",
    ),
    (
        "    assert(list_empty(&rt->gc_obj_list));",
        "    assert(list_empty(&rt->gc_obj_list)); js_immutable_source_free_rt(rt);",
        "JS_FreeRuntime immutable source span cleanup",
    ),
    (
        "        if (has_prepare) {\n            js_new_callsite_data(ctx, &csd[i], sf);",
        "        if (b && sf->cur_pc) { int _qjs_sc; uint32_t _qjs_pc = sf->cur_pc > b->byte_code_buf ? (uint32_t)(sf->cur_pc - b->byte_code_buf - 1) : 0u; int _qjs_sl = find_line_num(ctx, b, _qjs_pc, &_qjs_sc); if (_qjs_sl > 0) qjs_store_error_source(ctx, error_obj, b->filename, _qjs_sl, _qjs_sc); } if (has_prepare) {\n            js_new_callsite_data(ctx, &csd[i], sf);",
        "build_backtrace runtime frame source capture",
    ),
    (
        "    has_filter_func = backtrace_flags & JS_BACKTRACE_FLAG_FILTER_FUNC;",
        "    int _qjs_orig_bt_flags = backtrace_flags; has_filter_func = backtrace_flags & JS_BACKTRACE_FLAG_FILTER_FUNC;",
        "build_backtrace save original flags",
    ),
    (
        " done:\n    if (has_prepare) {",
        " done:\n    if (filename && line_num > 0) qjs_store_error_source_cstr(ctx, error_obj, filename, line_num, col_num); if (!(filename && (_qjs_orig_bt_flags & JS_BACKTRACE_FLAG_SINGLE_LEVEL))) qjs_capture_error_source_fallback(ctx, error_obj, rt->current_stack_frame, filter_func, _qjs_orig_bt_flags); if (has_prepare) {",
        "build_backtrace source capture fallback at done",
    ),
    (
        "static JSValue js_function_proto_fileName(JSContext *ctx,\n"
        "                                          JSValueConst this_val)\n"
        "{\n"
        "    JSFunctionBytecode *b = JS_GetFunctionBytecode(this_val);\n"
        "    if (b) {\n"
        "        return JS_AtomToString(ctx, b->filename);\n"
        "    }\n"
        "    return JS_UNDEFINED;\n"
        "}",
        "static JSValue js_function_proto_fileName(JSContext *ctx,\n"
        "                                          JSValueConst this_val)\n"
        "{\n"
        "    JSFunctionBytecode *b = JS_GetFunctionBytecode(this_val);\n"
        "    if (b) {\n"
        "        if (unlikely(!b->byte_code_buf && b->lazy_state && qjs_lazy_materialize_func(ctx, b) < 0)) return JS_EXCEPTION; return JS_AtomToString(ctx, b->filename);\n"
        "    }\n"
        "    return JS_UNDEFINED;\n"
        "}",
        "js_function_proto_fileName lazy materialize",
    ),
    (
        "static JSValue js_function_proto_int32(JSContext *ctx,\n"
        "                                       JSValueConst this_val,\n"
        "                                       int magic)\n"
        "{\n"
        "    JSFunctionBytecode *b = JS_GetFunctionBytecode(this_val);\n"
        "    if (b) {\n"
        "        int *field = (int *) ((char *)b + magic);\n"
        "        return js_int32(*field);\n"
        "    }\n"
        "    return JS_UNDEFINED;\n"
        "}",
        "static JSValue js_function_proto_int32(JSContext *ctx,\n"
        "                                       JSValueConst this_val,\n"
        "                                       int magic)\n"
        "{\n"
        "    JSFunctionBytecode *b = JS_GetFunctionBytecode(this_val);\n"
        "    if (b) {\n"
        "        if (unlikely(!b->byte_code_buf && b->lazy_state && qjs_lazy_materialize_func(ctx, b) < 0)) return JS_EXCEPTION; int *field = (int *) ((char *)b + magic);\n"
        "        return js_int32(*field);\n"
        "    }\n"
        "    return JS_UNDEFINED;\n"
        "}",
        "js_function_proto_int32 lazy materialize",
    ),
    (
        "    sh = p->shape;\n    if (sh->is_hashed) {\n        /* try to find an existing shape */",
        "    sh = p->shape; if (unlikely(!p->prop && sh->prop_size > 0)) { assert(sh->prop_count == 0); p->prop = js_malloc(ctx, sizeof(*p->prop) * sh->prop_size); if (!p->prop) return NULL; }\n    if (sh->is_hashed) {\n        /* try to find an existing shape */",
        "add_property lazy p->prop alloc",
    ),
    (
        "    if (!JS_IsString(val))\n        return js_dup(val);",
        '    if (!JS_IsString(val))\n        return js_dup(val); if (unlikely(ctx->disallow_dynamic_code)) return qjs_throw_eval_error(ctx, "Code generation from strings disallowed for this context");',
        "JS_EvalObject disallow_dynamic_code",
    ),
    (
        "    string_buffer_init(ctx, b, 0);\n    string_buffer_putc8(b, '(');",
        "    if (unlikely(ctx->disallow_dynamic_code)) return qjs_throw_eval_error(ctx, \"Code generation from strings disallowed for this context\"); string_buffer_init(ctx, b, 0);\n    string_buffer_putc8(b, '(');",
        "js_function_constructor disallow_dynamic_code",
    ),
    (
        "typedef struct JSArrayIteratorData {\n    JSValue obj;\n    JSIteratorKindEnum kind;\n    uint32_t idx;\n} JSArrayIteratorData;",
        "/* JSArrayIteratorData hoisted above */\n\n\n\n",
        "remove duplicate JSArrayIteratorData",
    ),
    (
        "    if (it) {\n        JS_FreeValueRT(rt, it->obj);\n        js_free_rt(rt, it);\n    }",
        "    if (it) {\n        JS_FreeValueRT(rt, it->obj);\n        if ((void *)it != (void *)(p + 1)) js_free_rt(rt, it);\n    }",
        "js_array_iterator_finalizer inline guard",
    ),
    (
        "    enum_obj = JS_NewObjectClass(ctx, class_id);\n"
        "    if (JS_IsException(enum_obj))\n"
        "        goto fail;\n"
        "    it = js_malloc(ctx, sizeof(*it));\n"
        "    if (!it)\n"
        "        goto fail1;\n"
        "    it->obj = arr;\n"
        "    it->kind = kind;\n"
        "    it->idx = 0;\n"
        "    JS_SetOpaqueInternal(enum_obj, it);\n"
        "    return enum_obj;\n"
        " fail1:\n"
        "    JS_FreeValue(ctx, enum_obj);",
        "    enum_obj = qjs_new_array_iterator_object(ctx, class_id, &it);\n"
        "    if (JS_IsException(enum_obj))\n"
        "        goto fail;\n"
        "\n"
        "\n"
        "\n"
        "    it->obj = arr;\n"
        "    it->kind = kind;\n"
        "    it->idx = 0;\n"
        "    JS_SetOpaqueInternal(enum_obj, it);\n"
        "    return enum_obj;\n"
        "\n",
        "js_create_array_iterator inline object",
    ),
]
for _do, _dn, _dd in _density_hooks:
    assert _do.count("\n") == _dn.count("\n"), _dd
    if patched.count(_do) != 1:
        raise ValueError(f"expected 1 {_dd} site, got {patched.count(_do)}")
    patched = patched.replace(_do, _dn, 1)

if not args.portable_regexp:
    from portable_regexp import apply_wire_source_offsets_and_inline_pc2line

    patched = apply_wire_source_offsets_and_inline_pc2line(patched, preserve_lines=True)
    _wire_lazy_hooks = [
        (
            "    JSFunctionBytecode *b = JS_VALUE_GET_PTR(obj);\n    uint32_t flags;",
            "    JSFunctionBytecode *b = JS_VALUE_GET_PTR(obj); if (unlikely(!b->byte_code_buf && b->lazy_state && qjs_lazy_materialize_func(s->ctx, b) < 0)) return -1;\n    uint32_t flags;",
            "JS_WriteFunctionTag lazy hook",
        ),
        (
            "    memset(s, 0, sizeof(*s));\n    s->ctx = ctx;\n    s->allow_bytecode = ((flags & JS_WRITE_OBJ_BYTECODE) != 0);",
            "    if (unlikely((flags & (JS_WRITE_OBJ_BYTECODE | (1 << 16))) == (JS_WRITE_OBJ_BYTECODE | (1 << 16)) && qjs_qbc_can_write_lazy_obj(obj))) { if (psab_tab) { psab_tab->tab = NULL; psab_tab->len = 0; } return qjs_qbc_write_lazy(ctx, psize, obj, flags & ~(1 << 16)); } memset(s, 0, sizeof(*s));\n    s->ctx = ctx;\n    s->allow_bytecode = ((flags & JS_WRITE_OBJ_BYTECODE) != 0);",
            "JS_WriteObject2 QBC v2 hook",
        ),
        (
            "    ctx->binary_object_count += 1;\n    ctx->binary_object_size += buf_len;",
            "    ctx->binary_object_count += 1;\n    ctx->binary_object_size += buf_len; if (unlikely((flags & JS_READ_OBJ_BYTECODE) && buf && buf_len >= 4u && buf[0] == 'Q' && buf[1] == 'B' && buf[2] == 'C' && buf[3] == '\\0')) { if (psab_tab) { psab_tab->tab = NULL; psab_tab->len = 0; } return qjs_qbc_read_owned(ctx, buf, buf_len, flags); }",
            "JS_ReadObject2 QBC v2 hook",
        ),
    ]
    for _wo, _wn, _wd in _wire_lazy_hooks:
        assert _wo.count("\n") == _wn.count("\n"), _wd
        if patched.count(_wo) != 1:
            raise ValueError(f"expected 1 {_wd} site, got {patched.count(_wo)}")
        patched = patched.replace(_wo, _wn, 1)

if text.count("\n") != patched.count("\n"):
    raise ValueError("logical line numbers changed")
output = args.build_root.resolve() / "generated/backports"
output.mkdir(parents=True, exist_ok=True)
header = output / "quickjs.h"
header_receipt = None
if args.value64_init:
    header_content = value_header(
        source_file(root, "quickjs.h"), narrow_readers=args.narrow_value_readers
    ).encode("utf-8")
    if not header.exists() or header.read_bytes() != header_content:
        header.write_bytes(header_content)
    header_receipt = dict(
        path=str(header),
        sha256=hashlib.sha256(header_content).hexdigest(),
        integer_readers="int32" if args.narrow_value_readers else "uint64_then_int32",
        scope="private core compilation; public header and ABI unchanged; big-endian uses original",
    )
    fixes.append(
        dict(commit=VALUE_COMMIT, summary="Initialize the entire non-NaN-boxed integer payload")
    )
elif header.exists():
    # A reconfigured build must not retain a previously enabled header overlay.
    header.unlink()
target = output / "quickjs.c"
content = ('#line 1 "' + original.as_posix() + '"\n' + patched).encode("utf-8")
if not target.exists() or target.read_bytes() != content:
    target.write_bytes(content)
receipt = dict(
    schema=1,
    upstream_source=str(original),
    upstream_source_sha256=SOURCE_SHA256,
    upstream_checkout_sha256=hashlib.sha256(raw_data).hexdigest(),
    fixes=fixes,
    compiler_input=str(target),
    compiler_input_sha256=hashlib.sha256(content).hexdigest(),
    line_count_preserved=True,
    original_file_modified=False,
    experimental_allocator=args.allocator,
    value64_header=header_receipt,
    mixed_numbers=args.mixed_numbers,
    map_pointer_hash=args.map_pointer_hash,
    property_ic=args.property_ic,
    hybrid_gc=args.hybrid_gc,
    debugger=args.debugger,
    realm_isolation=args.realm_isolation,
    baseline_jit=args.baseline_jit,
)
(output / "BACKPORTS.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
if args.generate_only:
    from file_loader import compiler_input
    from qjsc_cli import compiler_input as qjsc_compiler_input

    compiler_input(root, args.build_root, debugger=args.debugger)
    qjsc_compiler_input(root, args.build_root)
    if args.debugger:
        from qjs_cli import compiler_input as cli_compiler_input

        cli_compiler_input(root, args.build_root)
    raise SystemExit(0)
command[matching[0]] = str(target)
raise SystemExit(subprocess.call(command))
