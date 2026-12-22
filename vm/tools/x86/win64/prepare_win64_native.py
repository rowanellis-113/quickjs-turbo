"""Prepare source-level Windows x86-64 native ASM VM inputs (MSVC & clang-cl).

Zero GNU binutils dependency. Measures actual MSVC/clang-cl struct layout via
COFF probe, generates slow-op host header, generates Win64 ABI register VM
assembly in both MASM (.asm) and GAS/Clang Intel (.S) formats with complete
SEH .pdata/.xdata unwind records, optionally wires native Property IC handlers,
verifies Win64 ABI invariants (32-byte shadow space, callee-saved GPRs, zero
XMM6-XMM15 clobbers), and emits quickjs-win64-foundation.c.
"""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import sys

_TOOLS_ROOT = Path(__file__).resolve().parents[2]
if str(_TOOLS_ROOT) not in sys.path:
    sys.path.insert(0, str(_TOOLS_ROOT))

from x86.common.paths_x86 import activate_tools as _act_x86

_act_x86()

from bellard_backports import replace_once
from x86.win64.measure_layout_win64 import measure as measure_win64
from x86.win64.win64_asm_inject import (
    _inject_fast_ops_win64,
    _inject_property_ic_win64,
    _verify_win64_abi,
)
from x86.win64.win64_workers import (
    _prepare_win64_admission,
    _prepare_win64_array_copy,
    _prepare_win64_json,
    _prepare_win64_locale,
    _prepare_win64_regexp,
    _prepare_win64_slow_host,
    _prepare_win64_small_char,
    _prepare_win64_sort,
)


def _sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def _load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _wire_win64_inline_properties(text):
    text = replace_once(
        text,
        "static no_inline int resize_properties(JSContext *ctx, JSShape **psh,",
        '#include "src/common/property/inline-properties.h"\n'
        "#define QJS_HYBRID_INLINE_PROPERTIES 1\n\n"
        "static no_inline int resize_properties(JSContext *ctx, JSShape **psh,",
        "Win64 property storage helper types",
    )
    if "turbo_obj_flags" not in text:
        text = replace_once(
            text,
            "    uint8_t is_HTMLDDA : 1; /* specific annex B IsHtmlDDA behavior */",
            "    uint8_t is_HTMLDDA : 1; uint8_t turbo_obj_flags : 7; /* specific annex B IsHtmlDDA behavior */",
            "Win64 private object flags",
        )
    text = replace_once(
        text,
        "    js_trigger_gc(ctx->rt, sizeof(JSObject) + sizeof(JSProperty) * sh->prop_size);\n"
        "    p = js_malloc(ctx, sizeof(JSObject));",
        "    size_t inline_bytes = (class_id == JS_CLASS_OBJECT || (props && class_id == JS_CLASS_ARRAY))\n"
        "        ? qjs_inline_property_plan(sh, 0, props ? 4u : 0u) : 0;\n"
        "    size_t object_bytes = inline_bytes ? inline_bytes : sizeof(JSObject);\n"
        "    js_trigger_gc(ctx->rt, object_bytes + (inline_bytes ? 0 : sizeof(JSProperty) * sh->prop_size));\n"
        "    p = js_malloc(ctx, object_bytes);",
        "Win64 plain-object allocation",
    )
    if "p->turbo_obj_flags = 0;" not in text:
        text = replace_once(
            text,
            "    p->is_prototype = 0;\n    p->first_weak_ref = NULL;",
            "    p->is_prototype = 0; p->turbo_obj_flags = 0;\n    p->first_weak_ref = NULL;",
            "Win64 initialize inline bit before installing GC header",
        )
    text = replace_once(
        text,
        "    p->prop = js_malloc(ctx, sizeof(JSProperty) * sh->prop_size);",
        "    p->prop = inline_bytes ? qjs_inline_property_initialize(p, sh, 0, inline_bytes)\n"
        "                           : js_malloc(ctx, sizeof(JSProperty) * sh->prop_size);",
        "Win64 ordinary property storage owner",
    )
    old_realloc = "js_realloc(ctx, p->prop, sizeof(new_prop[0]) * new_size)"
    if text.count(old_realloc) != 2:
        raise ValueError("Review Win64 property growth and compaction anchors")
    text = text.replace(
        old_realloc,
        old_realloc.replace("js_realloc(ctx, p->prop,", "qjs_inline_property_realloc(ctx, p,"),
    )
    text = replace_once(
        text,
        "js_realloc(ctx, p->prop, sizeof(p->prop[0]) *",
        "qjs_inline_property_realloc(ctx, p, sizeof(p->prop[0]) *",
        "Win64 resized hashed property transition",
    )
    text = replace_once(
        text,
        "    js_free_rt(rt, p->prop);",
        "    if (!qjs_inline_property_current(p))\n        js_free_rt(rt, p->prop);",
        "Win64 ordinary destruction property guard",
    )
    text = replace_once(
        text,
        "            s->prop_count += sh->prop_count;",
        "            s->prop_count += sh->prop_count;\n            qjs_inline_property_account(s, p);",
        "Win64 memory usage inline property accounting",
    )
    return text


def _build_foundation_c(core_path, output_dir, layout, source):
    c_match = _load_module(
        "qjs_win64_fnd_match", source / "tools/common/backports/c_source_match.py"
    )
    _prepare_win64_admission(source, output_dir, layout)
    _prepare_win64_json(source, output_dir)
    _prepare_win64_locale(source, output_dir)
    _prepare_win64_sort(source, output_dir)
    _prepare_win64_array_copy(source, output_dir)
    _prepare_win64_regexp(source, output_dir, core_path.parent)
    _prepare_win64_small_char(source, output_dir)
    _prepare_win64_slow_host(source, output_dir)
    original = _wire_win64_inline_properties(core_path.read_text(encoding="utf-8"))
    orig_char_fn = c_match.extract_function(
        original, "static JSValue js_new_string_char(JSContext *ctx, uint16_t c)"
    )
    char_marker = "/* WIN64_OWNED_ORIGINAL_CHAR_CONSTRUCTOR */"
    original = replace_once(
        original, orig_char_fn, char_marker, "Win64 retain original js_new_string_char"
    )
    if len(re.findall(r"\bjs_new_string_char\(", original)) < 7:
        raise ValueError("Review Win64 single-character call routes")
    original = re.sub(r"\bjs_new_string_char\b", "JS_FrameSmallCharNew", original)
    original = replace_once(
        original,
        char_marker,
        "JSValue JS_FrameSmallCharNew(JSContext *, uint16_t);\n" + orig_char_fn,
        "Win64 small-char declaration and retained constructor",
    )
    free_rt_fn = c_match.extract_function(original, "void JS_FreeRuntime(JSRuntime *rt)")
    free_rt_clean = replace_once(
        free_rt_fn,
        "JS_RunGC(rt);",
        "JS_FrameSmallCharCleanupGC(rt);",
        "Win64 small-char runtime cleanup hook",
    )
    original = replace_once(
        original,
        free_rt_fn,
        "void JS_FrameSmallCharCleanupGC(JSRuntime *);\n" + free_rt_clean,
        "Win64 small-char runtime cleanup declaration",
    )
    original = replace_once(
        original,
        "    rqsort(array, pos, sizeof(*array), js_array_cmp_generic, &asc);",
        "    JS_ArrayDefaultStringSortDispatch(array, pos, sizeof(*array), js_array_cmp_generic, &asc);",
        "Win64 default string radix sort dispatch",
    )
    original = replace_once(
        original,
        "static JSValue js_array_sort(JSContext *ctx, JSValueConst this_val,",
        '#include "quickjs-win64-sort.h"\n'
        "static JSValue js_array_sort(JSContext *ctx, JSValueConst this_val,",
        "Win64 default string radix sort include",
    )
    orig_slice_fn = c_match.extract_function(
        original, "static JSValue js_array_slice(JSContext *ctx, JSValueConst this_val,"
    )
    routed_slice_fn = replace_once(
        orig_slice_fn,
        "JS_CopySubArray(",
        "JS_FrameArrayCopySubArray(",
        "Win64 array splice CopySubArray fast route",
    )
    original = replace_once(
        original,
        orig_slice_fn,
        "int JS_FrameArrayCopySubArray(JSContext *, JSValue, int64_t, int64_t, int64_t, int);\n"
        + routed_slice_fn,
        "Win64 array splice copy-grow declaration",
    )
    original = replace_once(
        original,
        '#include "quickjs-portable-js_regexp_Symbol_replace.h"',
        "JSValue JS_RegExpOwnedFlags(JSContext *, JSValueConst);\n"
        "JSValue JS_RegExpOwnedReplace(JSContext *, JSValueConst, int, JSValueConst *);\n"
        "#define JS_FrameRegExpExec js_regexp_exec\n"
        "#define QJS_REGEXP_EMPTY_NATIVE 1\n"
        "#define QJS_REGEXP_SPLIT_NATIVE 1\n"
        '#include "quickjs-portable-js_regexp_Symbol_replace.h"',
        "Win64 RegExp owned flags/replace declarations and native guard macros",
    )
    original = replace_once(
        original,
        '#include "quickjs-portable-js_regexp_Symbol_split.h"',
        '#include "quickjs-win64-split.h"',
        "Win64 cached regexp split guard include",
    )
    re_proto_anchor = "static const JSCFunctionListEntry js_regexp_proto_funcs[] = {"
    re_a = original.index(re_proto_anchor)
    re_b = original.index("\n};", re_a) + 3
    re_tbl = original[re_a:re_b]
    for old_re, new_re in (
        ("js_regexp_get_flags", "JS_RegExpOwnedFlags"),
        ("js_regexp_Symbol_replace", "JS_RegExpOwnedReplace"),
    ):
        re_tbl, cnt = re.subn(r"\b" + re.escape(old_re) + r"\b", new_re, re_tbl)
        if cnt != 1:
            raise ValueError("Win64 RegExp builtin table route changed: " + old_re)
    original = (
        original[:re_a] + re_tbl + "\n#undef QJS_REGEXP_SPLIT_NATIVE\n"
        "#undef QJS_REGEXP_EMPTY_NATIVE\n"
        "#undef JS_FrameRegExpExec\n" + original[re_b:]
    )
    for old_api, new_api in (
        ("JS_ParseJSON", "JS_LegacyParseJSON"),
        ("JS_JSONStringify", "JS_LegacyJSONStringify"),
    ):
        original = re.sub(r"\b" + old_api + r"\b", new_api, original)
    for old_fn, new_fn in (
        ("js_json_parse", "JS_FrameJSONParse"),
        ("js_json_stringify", "JS_FrameJSONStringify"),
    ):
        pattern = r'(JS_CFUNC_DEF\("(?:parse|stringify)",\s*\d+,\s*)' + old_fn + r"(\s*\))"
        original, count = re.subn(pattern, lambda m: m[1] + new_fn + m[2], original)
        if count != 1:
            raise ValueError("Win64 JSON builtin table route changed: " + old_fn)
    original = replace_once(
        original,
        "static const JSCFunctionListEntry js_json_funcs[] = {",
        "JSValue JS_FrameJSONParse(JSContext *, JSValueConst, int, JSValueConst *);\n"
        "JSValue JS_FrameJSONStringify(JSContext *, JSValueConst, int, JSValueConst *);\n"
        "static const JSCFunctionListEntry js_json_funcs[] = {",
        "Win64 JSON builtin declarations",
    )
    old_locale = 'JS_CFUNC_DEF("localeCompare", 1, js_string_localeCompare )'
    if original.count(old_locale) != 1:
        raise ValueError("Win64 localeCompare builtin table route changed")
    original = original.replace(
        old_locale, old_locale.replace("js_string_localeCompare", "JS_FrameLocaleCompare"), 1
    )
    original = replace_once(
        original,
        "static const JSCFunctionListEntry js_string_proto_funcs[] = {",
        "JSValue JS_FrameLocaleCompare(JSContext *, JSValueConst, int, JSValueConst *);\n"
        "static const JSCFunctionListEntry js_string_proto_funcs[] = {",
        "Win64 localeCompare declaration",
    )

    # Wire shared async-generator capability fast path (generator-capability.inc) into Win64 core.
    original = replace_once(
        original,
        "static int js_async_generator_await(JSContext *ctx,",
        "static unsigned char js_generator_capability_get_mode(void);\n"
        "static int js_ready_generator_direct_try(JSContext *ctx, JSAsyncGeneratorData *s, JSValueConst value);\n"
        "static int js_ready_generator_await_try(JSContext *ctx, JSAsyncGeneratorData *s, JSValueConst promise);\n"
        "static JSValue js_generator_capability_settle(JSContext *ctx, JSValueConst promise, JSValueConst resolution, bool is_reject);\n"
        "static JSValue js_promise_new(JSContext *ctx, JSValueConst new_target, JSValue *resolving_funcs);\n"
        "static int js_async_generator_await(JSContext *ctx,",
        "Win64 generator-capability forward declarations",
    )
    original = replace_once(
        original,
        "    promise = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&value), 0);\n\n\n\n"
        "    if (JS_IsException(promise))\n"
        "        goto fail;",
        "    promise = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&value), 0);\n"
        "    if (JS_IsException(promise))\n"
        "        goto fail;\n"
        "    {\n"
        "        unsigned char gc_mode = js_generator_capability_get_mode();\n"
        "        if (!(gc_mode & 128) && (gc_mode & 2)) {\n"
        "            int ready = js_ready_generator_await_try(ctx, s, promise);\n"
        "            if (ready) {\n"
        "                JS_FreeValue(ctx, promise);\n"
        "                return ready < 0 ? -1 : 0;\n"
        "            }\n"
        "        }\n"
        "    }",
        "Win64 generator-capability await hooks",
    )
    original = replace_once(
        original,
        "    ret = JS_Call(ctx, next->resolving_funcs[is_reject], JS_UNDEFINED, 1,\n"
        "                  &result);",
        "    if (JS_IsUndefined(next->resolving_funcs[0]) && JS_IsUndefined(next->resolving_funcs[1]))\n"
        "        ret = js_generator_capability_settle(ctx, next->promise, result, is_reject);\n"
        "    else\n"
        "        ret = JS_Call(ctx, next->resolving_funcs[is_reject], JS_UNDEFINED, 1,\n"
        "                      &result);",
        "Win64 generator-capability resolve_or_reject hook",
    )
    original = replace_once(
        original,
        "    JSAsyncGeneratorRequest *req;\n\n"
        "    promise = JS_NewPromiseCapability(ctx, resolving_funcs);",
        "    JSAsyncGeneratorRequest *req;\n\n"
        "    if ((js_generator_capability_get_mode() & (128 | 4)) == 4 && s &&\n"
        "        JS_IsObject(ctx->promise_ctor) && !ctx->rt->promise_hook &&\n"
        "        !js_check_stack_overflow(ctx->rt, 4096)) {\n"
        "        resolving_funcs[0] = resolving_funcs[1] = JS_UNDEFINED;\n"
        "        promise = js_promise_new(ctx, JS_UNDEFINED, NULL);\n"
        "    } else\n"
        "        promise = JS_NewPromiseCapability(ctx, resolving_funcs);",
        "Win64 generator-capability next hook",
    )
    original = replace_once(
        original,
        "JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs)",
        "#ifdef _MSC_VER\n"
        "#include <stdatomic.h>\n"
        "unsigned char JS_FrameCallMetaLoadByte(unsigned char *p)\n"
        "{\n"
        "    return atomic_load_explicit((_Atomic unsigned char *)p, memory_order_relaxed);\n"
        "}\n"
        "unsigned char JS_FrameCallMetaInitByte(unsigned char *p, unsigned char desired)\n"
        "{\n"
        "    unsigned char expected = 0;\n"
        "    atomic_compare_exchange_strong_explicit((_Atomic unsigned char *)p, &expected, desired,\n"
        "                                            memory_order_relaxed, memory_order_relaxed);\n"
        "    return expected;\n"
        "}\n"
        "#endif\n"
        "void JS_GeneratorCapabilityResume(JSContext *ctx, JSAsyncGeneratorData *s);\n"
        '#include "src/common/promise/generator-capability.inc"\n'
        "void JS_GeneratorCapabilityResume(JSContext *ctx, JSAsyncGeneratorData *s)\n"
        "{\n"
        "    js_async_generator_resume_next(ctx, s);\n"
        "}\n"
        "JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs)",
        "Win64 generator-capability include after promise definitions",
    )

    anchor = "JSValue JS_Call(JSContext *ctx,"
    if original.count(anchor) != 1:
        raise ValueError("Public JS_Call definition anchor changed")
    text = original.replace(anchor, "JSValue JS_LegacyCall(JSContext *ctx,", 1)

    definition = re.compile(r"(^static JSValue )JS_CallInternal(\([^;{}]*\)\s*\{)", re.M | re.S)
    text, count = definition.subn(r"\1JS_LegacyCallInternal\2", text)
    if count != 1:
        raise ValueError("Internal JS_CallInternal definition anchor changed")
    text = (
        "#define QJS_CVM_USE_LEGACY_CALL_INTERNAL 1\n"
        "#define QJS_CVM_FAST_NATIVE 1\n"
        "#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64)\n"
        "#include <xmmintrin.h>\n"
        "#define QJS_HYBRID_PREFETCH(p) _mm_prefetch((const char *)(p), _MM_HINT_T1)\n"
        "#endif\n"
        "#if defined(_MSC_VER)\n"
        "#define QJS_FAST_TLS_ARRAY(type, name, count, bytes) \\\n"
        "    static __declspec(thread) type name[count]; \\\n"
        "    static inline type *name##_tls_ptr(void) { return name; }\n"
        "#define QJS_FAST_TLS_VAR(type, name, bytes) \\\n"
        "    static __declspec(thread) type name; \\\n"
        "    static inline type *name##_tls_ptr(void) { return &name; }\n"
        "#else\n"
        "#define QJS_FAST_TLS_ARRAY(type, name, count, bytes) \\\n"
        '    _Static_assert(sizeof(type) * (count) <= (bytes), #name " TLS storage too small"); \\\n'
        '    __asm__(".section .tls$QJSCACHE,\\"dw\\"\\n.p2align 4\\n" \\\n'
        '            "QJS_Win64Tls_" #name ": .space " #bytes "\\n.text\\n"); \\\n'
        "    static inline __attribute__((always_inline)) type *name##_tls_ptr(void) { \\\n"
        "        type *p; \\\n"
        '        __asm__("movq %%gs:88, %0\\n\\t" \\\n'
        '                "movl _tls_index(%%rip), %%ecx\\n\\t" \\\n'
        '                "movq (%0,%%rcx,8), %0\\n\\t" \\\n'
        '                "leaq QJS_Win64Tls_" #name "(%%rip), %%rcx\\n\\t" \\\n'
        '                "leaq _tls_start(%%rip), %%r11\\n\\t" \\\n'
        '                "subq %%r11, %%rcx\\n\\taddq %%rcx, %0" \\\n'
        '                : "=&r"(p) : : "rcx", "r11"); \\\n'
        "        return p; \\\n"
        "    }\n"
        "#define QJS_FAST_TLS_VAR(type, name, bytes) QJS_FAST_TLS_ARRAY(type, name, 1, bytes)\n"
        "#endif\n" + text
    )

    public = re.compile(r"(^JSValue JS_LegacyCall\([^;{}]*\)\s*\{)(.*?^\})", re.M | re.S)
    match = public.search(text)
    if not match or match[2].count("JS_CallInternal(") != 1:
        raise ValueError("Original public JS_Call fallback body changed")
    text = (
        text[: match.start(2)]
        + match[2].replace("JS_CallInternal(", "JS_LegacyCallInternal(")
        + text[match.end(2) :]
    )

    text += """
#define JS_CallInternal JS_LegacyCallInternal

/* Windows x86-64 source-level native ASM VM foundation: exact core types in this TU. */
#include "interpreter-private-abi.h"
#include "src/common/call/interpreter-bytecode-metadata.inc"
#include "src/x86/win64/internal/win64-native-compat.inc"
#include "src/common/call/interpreter-slow-host-declare.inc"
#include "quickjs-win64-slow-host-declare.h"
#include "src/common/value/arithmetic.inc"
#ifdef QJS_PROPERTY_IC
#define QJS_WIN64_FAST_INSTANCEOF 1
#define QJS_FAST_INSTANCEOF_NO_DIRECT_DATA 1
#define QJS_FAST_INSTANCEOF_CTX_ENTRY 1
#include "src/common/value/instanceof-fast.inc"
#undef QJS_FAST_INSTANCEOF_CTX_ENTRY
#undef QJS_FAST_INSTANCEOF_NO_DIRECT_DATA
#endif
#include "quickjs-win64-loop.h"
#include "quickjs-win64-admission.h"
#include "src/common/call/quickjs-interpreter-shared.inc"
#include "src/common/call/interpreter-slow-host.inc"
#include "quickjs-win64-slow-host.h"
#if defined(_MSC_VER)
#define QJS_FAST_SLOW_OP_ATTR __declspec(code_seg(".qjsvm$zzzo")) __declspec(noinline)
#elif defined(_WIN32)
#define QJS_FAST_SLOW_OP_ATTR __attribute__((noinline, section(".qjsopt")))
#endif
#include "src/common/kernel/fast-slow-ops.inc"

#undef JS_CallInternal
static JSValue JS_CallInternal(JSContext *ctx, JSValueConst func_obj,
                               JSValueConst this_obj, JSValueConst new_target,
                               int argc, JSValueConst *argv, int flags)
{
#ifdef QJS_BASELINE_JIT
    if (!(flags & ~(JS_CALL_FLAG_COPY_ARGV | JS_CALL_FLAG_CONSTRUCTOR)) &&
        JS_VALUE_GET_TAG(func_obj) == JS_TAG_OBJECT &&
        JS_VALUE_GET_OBJ(func_obj)->class_id == JS_CLASS_BYTECODE_FUNCTION &&
        JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode->func_kind == JS_FUNC_NORMAL &&
        JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode->byte_code_buf != NULL &&
        (FRAME_KIND(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) == 128 ||
         (unlikely(ctx->rt->tjit_rt != NULL) && tjit_linux_should_tier_up(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode)))) {
        JSValue _tjr;
        if (likely(tjit_linux_try_call_direct(ctx, func_obj, this_obj, new_target, argc, argv, flags, &_tjr)))
            return _tjr;
        return JS_LegacyCallInternal(ctx, func_obj, this_obj, new_target, argc, argv, flags);
    }
#endif
    if ((flags & ~JS_CALL_FLAG_COPY_ARGV) || FRAME_STATE(ctx->rt) == 2 ||
        JS_VALUE_GET_TAG(func_obj) != JS_TAG_OBJECT ||
        JS_VALUE_GET_OBJ(func_obj)->class_id != JS_CLASS_BYTECODE_FUNCTION ||
        JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode->func_kind != JS_FUNC_NORMAL)
        return JS_LegacyCallInternal(ctx, func_obj, this_obj, new_target, argc, argv, flags);
#ifdef FRAME_ROOT_SL_BIT
    if ((FRAME_ROOT_SL_BYTE(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) &
         FRAME_ROOT_SL_BIT) &&
        JS_IsUndefined(new_target) &&
        !*js_frame_shared_slot())
        return JS_LegacyCallInternal(ctx, func_obj, this_obj, new_target, argc, argv, flags);
#endif
    if (unlikely(!FRAME_INTERNAL_STATE(ctx->rt)))
        FRAME_INTERNAL_STATE(ctx->rt) = qjs_internal_interp_internal_disabled() ? 2 : 1;
    if (FRAME_INTERNAL_STATE(ctx->rt) != 1 ||
        FRAME_KIND(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) == 2)
        return JS_LegacyCallInternal(ctx, func_obj, this_obj, new_target, argc, argv, flags);
#ifdef QJS_BASELINE_JIT
    if (unlikely(ctx->rt->tjit_rt != NULL)) {
        JSFunctionBytecode *_hb = JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode;
        if (!_hb->tjit_code && _hb->tjit_hotness != UINT32_MAX && tjit_is_enabled_rt(ctx->rt)) {
            _hb->tjit_hotness++;
            if (!ctx->rt->interrupt_handler && _hb->realm->interrupt_counter > 1531)
                _hb->realm->interrupt_counter = 1531;
        }
    }
#endif
    return JS_FrameCallEntryDispatch(ctx, func_obj, this_obj, new_target, argc, argv, flags);
}

JSValue JS_Call(JSContext *ctx, JSValueConst func_obj, JSValueConst this_obj,
                int argc, JSValueConst *argv)
{
    if (FRAME_STATE(ctx->rt) == 2 || JS_VALUE_GET_TAG(func_obj) != JS_TAG_OBJECT ||
        JS_VALUE_GET_OBJ(func_obj)->class_id != JS_CLASS_BYTECODE_FUNCTION ||
        JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode->func_kind != JS_FUNC_NORMAL)
        return JS_LegacyCall(ctx, func_obj, this_obj, argc, argv);
#ifdef QJS_BASELINE_JIT
    if (JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode->byte_code_buf != NULL &&
        (FRAME_KIND(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) == 128 ||
         (unlikely(ctx->rt->tjit_rt != NULL) && tjit_linux_should_tier_up(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode)))) {
        JSValue _tjr;
        if (likely(tjit_linux_try_call_direct(ctx, func_obj, this_obj, JS_UNDEFINED, argc, argv, JS_CALL_FLAG_COPY_ARGV, &_tjr)))
            return _tjr;
        return JS_LegacyCall(ctx, func_obj, this_obj, argc, argv);
    }
#endif
    if (FRAME_KIND(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) == 2)
        return JS_LegacyCall(ctx, func_obj, this_obj, argc, argv);
#ifdef FRAME_ROOT_SL_BIT
    if (!ctx->rt->current_stack_frame &&
        (FRAME_ROOT_SL_BYTE(JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode) &
         FRAME_ROOT_SL_BIT))
        return JS_LegacyCall(ctx, func_obj, this_obj, argc, argv);
#endif
#ifdef QJS_BASELINE_JIT
    if (unlikely(ctx->rt->tjit_rt != NULL)) {
        JSFunctionBytecode *_hb = JS_VALUE_GET_OBJ(func_obj)->u.func.function_bytecode;
        if (!_hb->tjit_code && _hb->tjit_hotness != UINT32_MAX && tjit_is_enabled_rt(ctx->rt)) {
            _hb->tjit_hotness++;
            if (!ctx->rt->interrupt_handler && _hb->realm->interrupt_counter > 1531)
                _hb->realm->interrupt_counter = 1531;
        }
    }
#endif
    return JS_FrameCallEntryDispatch(ctx, func_obj, this_obj, JS_UNDEFINED, argc,
                                     argv, JS_CALL_FLAG_COPY_ARGV);
}

#include "quickjs-win64-array-copy.h"
#include "quickjs-win64-json.h"
#include "quickjs-win64-locale.h"
#include "quickjs-win64-regexp.h"
#include "quickjs-win64-small-char.h"
"""
    out_c = output_dir / "quickjs-win64-foundation.c"
    out_c.write_text(text, encoding="utf-8", newline="\n")
    return out_c


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--upstream", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--compiler", required=True)
    ap.add_argument("--clang-cl", action="store_true")
    ap.add_argument("--gnu", action="store_true")
    ap.add_argument("--define", action="append", default=[])
    args = ap.parse_args()

    source = args.source.resolve()
    upstream = args.upstream.resolve()
    build = args.build.resolve()
    abi_dir = build / "generated/win64-abi"
    native_dir = build / "generated/win64-native"
    native_dir.mkdir(parents=True, exist_ok=True)

    # 1. Measure actual compiler layout via COFF probe
    layout = measure_win64(
        source,
        upstream,
        build,
        abi_dir,
        args.compiler,
        defines=args.define,
        is_clang_cl=args.clang_cl,
        is_gnu=args.gnu,
    )

    # 2. Generate quickjs-interpreter-slow.h (with Win64 fast instanceof, iterators, varargs, and exception walk)
    slow_mod = _load_module("qjs_win64_slow", source / "tools/x86/win64/codegen/generate-slow.py")
    iter_mod = _load_module("qjs_win64_iter", source / "tools/x86/common/codegen/iterator.py")
    varargs_mod = _load_module("qjs_win64_varargs", source / "tools/x86/common/codegen/varargs.py")
    iter_bodies, exception_loop = iter_mod.bodies(source)
    iter_bodies.pop("check_object", None)
    varargs_bodies = varargs_mod.core_bodies(source)

    loop_src = (source / "src/common/call/quickjs-interpreter-loop.inc").read_text(encoding="utf-8")
    exc_anchor = "    ret_val = JS_EXCEPTION;\nreturn_frame:"
    expanded_loop = replace_once(
        loop_src,
        exc_anchor,
        exception_loop + "\n" + exc_anchor,
        "Win64 catch/iterator-close exception marker walk",
    )
    slow_path = native_dir / "quickjs-interpreter-slow.h"
    slow_mod.generate(source, slow_path, interpreter_text=expanded_loop)
    ops_text = (source / "src/common/call/quickjs-interpreter-ops.inc").read_text(encoding="utf-8")
    ops_anchor = "        CASE(OP_instanceof):\n            sf->cur_pc = pc;"
    ops_text = replace_once(
        ops_text,
        ops_anchor,
        "        CASE(OP_instanceof):\n"
        "#if defined(QJS_WIN64_FAST_INSTANCEOF) && defined(QJS_PROPERTY_IC)\n"
        "            if (JS_FastInstanceOfContext(ctx, sp)) {\n"
        "                sp--;\n"
        "                BREAK;\n"
        "            }\n"
        "#endif\n"
        "            sf->cur_pc = pc;",
        "Win64 OP_instanceof fast path",
    )
    add_loc_old = (
        "#ifdef QJS_FRAME_LOCAL_ROPE_APPEND\n"
        "                } else if (JS_VALUE_GET_TAG(*pv) == JS_TAG_STRING_ROPE &&\n"
        "                           JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_STRING) {\n"
        "                    sf->cur_pc = pc;\n"
        "                    if (js_frame_append_local_rope(ctx, pv, *--sp) < 0)\n"
        "                        goto exception;\n"
        "#endif\n"
        "                } else if (JS_VALUE_GET_TAG(*pv) == JS_TAG_STRING) {\n"
        "                    JSValue op1;\n"
        "                    op1 = sp[-1];\n"
        "                    sp--;\n"
        "                    sf->cur_pc = pc;\n"
        "                    op1 = JS_ToPrimitiveFree(ctx, op1, HINT_NONE);\n"
        "                    if (JS_IsException(op1))\n"
        "                        goto exception;\n"
        "                    op1 = JS_ConcatString(ctx, js_dup(*pv), op1);\n"
        "                    if (JS_IsException(op1))\n"
        "                        goto exception;\n"
        "                    set_value(ctx, pv, op1);"
    )
    add_loc_new = (
        "#ifdef QJS_FRAME_LOCAL_ROPE_APPEND\n"
        "                } else if (JS_VALUE_GET_TAG(*pv) == JS_TAG_STRING_ROPE &&\n"
        "                           JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_STRING) {\n"
        "                    JSValue op1 = *--sp;\n"
        "                    if (JS_VALUE_GET_STRING(op1)->len == 0) {\n"
        "                        JS_FreeValue(ctx, op1);\n"
        "                    } else {\n"
        "                        sf->cur_pc = pc;\n"
        "                        if (js_frame_append_local_rope(ctx, pv, op1) < 0)\n"
        "                            goto exception;\n"
        "                    }\n"
        "#endif\n"
        "                } else if (JS_VALUE_GET_TAG(*pv) == JS_TAG_STRING) {\n"
        "                    JSValue op1;\n"
        "                    op1 = sp[-1];\n"
        "                    sp--;\n"
        "                    if (JS_VALUE_GET_TAG(op1) == JS_TAG_STRING) {\n"
        "                        JSString *p1 = JS_VALUE_GET_STRING(*pv);\n"
        "                        JSString *p2 = JS_VALUE_GET_STRING(op1);\n"
        "                        if (p2->len == 0) {\n"
        "                            JS_FreeValue(ctx, op1);\n"
        "                            BREAK;\n"
        "                        }\n"
        "                        if (JS_REF_COUNT(p1) == 1 && !p1->atom_type &&\n"
        "                            p1->kind == JS_STRING_KIND_NORMAL &&\n"
        "                            p1->is_wide_char == p2->is_wide_char &&\n"
        "                            js_malloc_usable_size(ctx, p1) >=\n"
        "                                sizeof(*p1) +\n"
        "                                    (((size_t)p1->len + (size_t)p2->len) << p1->is_wide_char) +\n"
        "                                    1 - p1->is_wide_char) {\n"
        "                            if (p1->is_wide_char) {\n"
        "                                memcpy(str16(p1) + p1->len, str16(p2),\n"
        "                                       (size_t)p2->len << 1);\n"
        "                                p1->len += p2->len;\n"
        "                            } else {\n"
        "                                memcpy(str8(p1) + p1->len, str8(p2), p2->len);\n"
        "                                p1->len += p2->len;\n"
        "                                str8(p1)[p1->len] = '\\0';\n"
        "                            }\n"
        "                            if (unlikely(p1->hash))\n"
        "                                p1->hash = 0;\n"
        "                            JS_FreeValue(ctx, op1);\n"
        "                            BREAK;\n"
        "                        }\n"
        "                        sf->cur_pc = pc;\n"
        "                        op1 = JS_ConcatString(ctx, js_dup(*pv), op1);\n"
        "                        if (JS_IsException(op1))\n"
        "                            goto exception;\n"
        "                        set_value(ctx, pv, op1);\n"
        "                        BREAK;\n"
        "                    }\n"
        "                    sf->cur_pc = pc;\n"
        "                    op1 = JS_ToPrimitiveFree(ctx, op1, HINT_NONE);\n"
        "                    if (JS_IsException(op1))\n"
        "                        goto exception;\n"
        "                    op1 = JS_ConcatString(ctx, js_dup(*pv), op1);\n"
        "                    if (JS_IsException(op1))\n"
        "                        goto exception;\n"
        "                    set_value(ctx, pv, op1);"
    )
    ops_text = replace_once(
        ops_text, add_loc_old, add_loc_new, "Win64 OP_add_loc fast string append"
    )
    extra_ops = """
        CASE(OP_regexp):
            {
                sf->cur_pc = pc;
                sp[-2] = js_regexp_constructor_internal(ctx, JS_UNDEFINED, sp[-2], sp[-1]);
                sp--;
                if (JS_IsException(sp[-1]))
                    goto exception;
            }
            BREAK;
        CASE(OP_set_name):
            {
                int ret;
                JSAtom atom;
                atom = get_u32(pc);
                pc += 4;
                sf->cur_pc = pc;
                ret = JS_DefineObjectName(ctx, sp[-1], atom, JS_PROP_CONFIGURABLE);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_set_name_computed):
            {
                int ret;
                sf->cur_pc = pc;
                ret = JS_DefineObjectNameComputed(ctx, sp[-1], sp[-2], JS_PROP_CONFIGURABLE);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_set_proto):
            {
                JSValue proto;
                proto = sp[-1];
                if (JS_IsObject(proto) || JS_IsNull(proto)) {
                    sf->cur_pc = pc;
                    if (JS_SetPrototypeInternal(ctx, sp[-2], proto, true) < 0)
                        goto exception;
                }
                sp--;
                *sp = JS_UNDEFINED;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, proto);
            }
            BREAK;
        CASE(OP_copy_data_properties):
            {
                int mask;
                mask = *pc++;
                sf->cur_pc = pc;
                if (JS_CopyDataProperties(ctx, sp[-1 - (mask & 3)],
                                          sp[-1 - ((mask >> 2) & 7)],
                                          sp[-1 - ((mask >> 5) & 7)], 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_check_object):
            if (unlikely(!JS_IsObject(sp[-1]))) {
                sf->cur_pc = pc;
                JS_ThrowTypeErrorNotAnObject(ctx);
                goto exception;
            }
            BREAK;
        CASE(OP_for_in_start):
            sf->cur_pc = pc;
            if (js_for_in_start(ctx, sp))
                goto exception;
            BREAK;
        CASE(OP_for_in_next):
            sf->cur_pc = pc;
            if (js_for_in_next(ctx, sp))
                goto exception;
            sp += 2;
            BREAK;
        CASE(OP_iterator_get_value_done):
            sf->cur_pc = pc;
            if (js_win64_slow_host_iter_get_val_done(state, frame, segment, used_bytes, pc, sp, ctx))
                goto exception;
            sp += 1;
            BREAK;
        CASE(OP_iterator_next):
            {
                JSValue ret, prev;
                sf->cur_pc = pc;
                ret = js_win64_slow_host_iter_next(state, frame, segment, used_bytes, pc, sp, ctx);
                if (JS_IsException(ret))
                    goto exception;
                prev = sp[-1];
                sp[-1] = ret;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, prev);
            }
            BREAK;
        CASE(OP_iterator_call):
            {
                JSValue ret = JS_UNDEFINED, prev;
                int flags = *pc++;
                int rc;
                sf->cur_pc = pc;
                rc = js_win64_slow_host_iter_call(state, frame, segment, used_bytes, pc, sp, ctx, flags, &ret);
                if (rc < 0)
                    goto exception;
                if (rc == 0) {
                    prev = sp[-1];
                    sp[-1] = ret;
                    state->sp = sp;
                    frame->saved_sp = sp;
                    sf->cur_sp = sp;
                    JS_FreeValue(ctx, prev);
                }
                sp[0] = js_bool(rc != 0);
                sp += 1;
            }
            BREAK;
        CASE(OP_get_super):
            {
                JSValue proto, prev;
                sf->cur_pc = pc;
                proto = js_win64_slow_host_get_super(state, frame, segment, used_bytes, pc, sp, ctx);
                if (JS_IsException(proto))
                    goto exception;
                prev = sp[-1];
                sp[-1] = proto;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, prev);
            }
            BREAK;
        CASE(OP_get_super_value):
            {
                JSValue val, v1, v2, v3;
                sf->cur_pc = pc;
                val = js_win64_slow_host_get_super_value(state, frame, segment, used_bytes, pc, sp, ctx);
                if (unlikely(JS_IsException(val)))
                    goto exception;
                v1 = sp[-1];
                v2 = sp[-2];
                v3 = sp[-3];
                sp[-3] = val;
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                sp -= 2;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, v1);
                JS_FreeValue(ctx, v2);
                JS_FreeValue(ctx, v3);
            }
            BREAK;
        CASE(OP_put_super_value):
            {
                JSValue v1, v2, v3, v4;
                int ret;
                sf->cur_pc = pc;
                ret = js_win64_slow_host_put_super_value(state, frame, segment, used_bytes, pc, sp, ctx);
                v1 = sp[-1];
                v2 = sp[-2];
                v3 = sp[-3];
                v4 = sp[-4];
                sp[-4] = JS_UNDEFINED;
                sp[-3] = JS_UNDEFINED;
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                sp -= 4;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, v1);
                JS_FreeValue(ctx, v2);
                JS_FreeValue(ctx, v3);
                JS_FreeValue(ctx, v4);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_set_home_object):
            js_method_set_home_object(ctx, sp[-1], sp[-2]);
            BREAK;
        CASE(OP_define_method):
            {
                JSAtom atom = get_u32(pc);
                int op_flags = pc[4];
                JSValue fn_val;
                int ret;
                pc += 5;
                sf->cur_pc = pc;
                ret = js_win64_slow_host_define_method(state, frame, segment, used_bytes, pc, sp, ctx, atom, op_flags, false);
                fn_val = sp[-1];
                sp[-1] = JS_UNDEFINED;
                sp -= 1;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, fn_val);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_define_method_computed):
            {
                int op_flags = *pc++;
                JSValue fn_val, key_val;
                int ret;
                sf->cur_pc = pc;
                ret = js_win64_slow_host_define_method(state, frame, segment, used_bytes, pc, sp, ctx, JS_ATOM_NULL, op_flags, true);
                fn_val = sp[-1];
                key_val = sp[-2];
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                sp -= 2;
                state->sp = sp;
                frame->saved_sp = sp;
                sf->cur_sp = sp;
                JS_FreeValue(ctx, fn_val);
                JS_FreeValue(ctx, key_val);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_define_class):
            {
                JSAtom atom = get_u32(pc);
                int class_flags = pc[4];
                pc += 5;
                sf->cur_pc = pc;
                if (js_win64_slow_host_define_class(state, frame, segment, used_bytes, pc, sp, ctx, atom, class_flags, JS_VALUE_GET_OBJ(sf->cur_func)->u.func.var_refs, sf, false) < 0)
                    goto exception;
            }
            BREAK;
        CASE(OP_define_class_computed):
            {
                JSAtom atom = get_u32(pc);
                int class_flags = pc[4];
                pc += 5;
                sf->cur_pc = pc;
                if (js_win64_slow_host_define_class(state, frame, segment, used_bytes, pc, sp, ctx, atom, class_flags, JS_VALUE_GET_OBJ(sf->cur_func)->u.func.var_refs, sf, true) < 0)
                    goto exception;
            }
            BREAK;
        CASE(OP_private_symbol):
            {
                JSAtom atom = get_u32(pc);
                JSValue val;
                pc += 4;
                sf->cur_pc = pc;
                val = JS_NewSymbolFromAtom(ctx, atom, JS_ATOM_TYPE_PRIVATE);
                if (unlikely(JS_IsException(val)))
                    goto exception;
                *sp++ = val;
            }
            BREAK;
        CASE(OP_check_brand):
            {
                int ret;
                sf->cur_pc = pc;
                ret = JS_CheckBrand(ctx, sp[-2], sp[-1]);
                if (unlikely(ret < 0))
                    goto exception;
                if (unlikely(!ret)) {
                    JS_ThrowTypeError(ctx, "invalid brand on object");
                    goto exception;
                }
            }
            BREAK;
        CASE(OP_add_brand):
            {
                sf->cur_pc = pc;
                if (unlikely(JS_AddBrand(ctx, sp[-2], sp[-1]) < 0))
                    goto exception;
                JSValue v0 = sp[-2], v1 = sp[-1];
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                sp -= 2;
                JS_FreeValue(ctx, v0);
                JS_FreeValue(ctx, v1);
            }
            BREAK;
        CASE(OP_get_private_field):
            {
                JSValue val, v0 = sp[-2], v1 = sp[-1];
                sf->cur_pc = pc;
                val = JS_GetPrivateField(ctx, v0, v1);
                sp[-2] = val;
                sp[-1] = JS_UNDEFINED;
                sp--;
                JS_FreeValue(ctx, v1);
                JS_FreeValue(ctx, v0);
                if (unlikely(JS_IsException(val)))
                    goto exception;
            }
            BREAK;
        CASE(OP_put_private_field):
            {
                JSValue v0 = sp[-3], v1 = sp[-2], v2 = sp[-1];
                int ret;
                sf->cur_pc = pc;
                sp[-3] = JS_UNDEFINED;
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                sp -= 3;
                ret = JS_SetPrivateField(ctx, v0, v2, v1);
                JS_FreeValue(ctx, v0);
                JS_FreeValue(ctx, v2);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_define_private_field):
            {
                JSValue v0 = sp[-3], v1 = sp[-2], v2 = sp[-1];
                int ret;
                sf->cur_pc = pc;
                sp[-2] = JS_UNDEFINED;
                sp[-1] = JS_UNDEFINED;
                sp -= 2;
                ret = JS_DefinePrivateField(ctx, v0, v1, v2);
                JS_FreeValue(ctx, v1);
                if (unlikely(ret < 0))
                    goto exception;
            }
            BREAK;
        CASE(OP_private_in):
            {
                sf->cur_pc = pc;
                if (unlikely(js_operator_private_in(ctx, sp)))
                    goto exception;
                sp--;
            }
            BREAK;
        CASE(OP_special_object):
            {
                int arg = *pc++;
                switch (arg) {
                case OP_SPECIAL_OBJECT_THIS_FUNC:
                    *sp++ = js_dup(sf->cur_func);
                    break;
                case OP_SPECIAL_OBJECT_HOME_OBJECT: {
                    JSObject *p1 = JS_VALUE_GET_OBJ(sf->cur_func)->u.func.home_object;
                    *sp++ = p1 ? js_dup(JS_MKPTR(JS_TAG_OBJECT, p1)) : JS_UNDEFINED;
                    break;
                }
                case OP_SPECIAL_OBJECT_NULL_PROTO:
                case OP_SPECIAL_OBJECT_VAR_OBJECT:
                    sf->cur_pc = pc;
                    *sp++ = JS_NewObjectProto(ctx, JS_NULL);
                    if (unlikely(JS_IsException(sp[-1])))
                        goto exception;
                    break;
                default:
                    JS_ThrowInternalError(ctx, "unsupported special object");
                    goto exception;
                }
            }
            BREAK;
"""
    ops_text = (
        ops_text
        + extra_ops
        + "\n"
        + "\n".join(iter_bodies.values())
        + "\n"
        + "\n".join(varargs_bodies.values())
        + "\n"
    )
    for old_call, new_call in (
        (
            "js_for_of_start(ctx, sp, false)",
            "js_win64_slow_host_start(state,frame,segment,used_bytes,pc,sp,ctx,false)",
        ),
        (
            "js_for_of_next(ctx, sp, offset)",
            "js_win64_slow_host_next(state,frame,segment,used_bytes,pc,sp,ctx,offset)",
        ),
        (
            "JS_IteratorClose(ctx, sp[-1], false)",
            "js_win64_slow_host_close(state,frame,segment,used_bytes,pc,sp,ctx,sp[-1],false)",
        ),
        (
            "js_append_enumerate(ctx, sp)",
            "js_win64_slow_host_append(state,frame,segment,used_bytes,pc,sp,ctx)",
        ),
        (
            "js_function_apply(ctx, sp[-3], 2, vc(&sp[-2]), magic)",
            "js_win64_slow_host_apply(state,frame,segment,used_bytes,pc,sp,ctx,magic)",
        ),
        (
            "JS_DefineObjectNameComputed(ctx, sp[-1], sp[-2], JS_PROP_CONFIGURABLE)",
            "js_win64_slow_host_set_name_computed(state,frame,segment,used_bytes,pc,sp,ctx)",
        ),
        (
            "JS_SetPrototypeInternal(ctx, sp[-2], proto, true)",
            "js_win64_slow_host_set_proto(state,frame,segment,used_bytes,pc,sp,ctx,proto)",
        ),
        (
            "JS_CopyDataProperties(ctx, sp[-1 - (mask & 3)],\n"
            "                                          sp[-1 - ((mask >> 2) & 7)],\n"
            "                                          sp[-1 - ((mask >> 5) & 7)], 0)",
            "js_win64_slow_host_copy_data_properties(state,frame,segment,used_bytes,pc,sp,ctx,mask)",
        ),
        (
            "js_for_in_start(ctx, sp)",
            "js_win64_slow_host_for_in_start(state,frame,segment,used_bytes,pc,sp,ctx)",
        ),
        (
            "js_for_in_next(ctx, sp)",
            "js_win64_slow_host_for_in_next(state,frame,segment,used_bytes,pc,sp,ctx)",
        ),
    ):
        ops_text = replace_once(ops_text, old_call, new_call, f"Win64 coherent slow op {old_call}")
    (native_dir / "quickjs-win64-ops.inc").write_text(ops_text, encoding="utf-8", newline="\n")

    dispatch_text = (source / "src/common/call/quickjs-interpreter-dispatch.inc").read_text(
        encoding="utf-8"
    )
    for op in (
        "regexp",
        "set_name",
        "set_name_computed",
        "set_proto",
        "copy_data_properties",
        "check_object",
        "for_in_start",
        "for_in_next",
        "for_of_start",
        "for_of_next",
        "iterator_close",
        "iterator_get_value_done",
        "iterator_next",
        "iterator_call",
        "get_super",
        "get_super_value",
        "put_super_value",
        "set_home_object",
        "define_method",
        "define_method_computed",
        "define_class",
        "define_class_computed",
        "private_symbol",
        "check_brand",
        "add_brand",
        "get_private_field",
        "put_private_field",
        "define_private_field",
        "private_in",
        "special_object",
        "catch",
        "gosub",
        "ret",
        "nip_catch",
        "append",
        "apply",
    ):
        dispatch_text = replace_once(
            dispatch_text,
            f"FRAME_TARGET({op}, invalid)",
            f"FRAME_TARGET({op}, OP_{op})",
            f"Win64 dispatch {op}",
        )
    (native_dir / "quickjs-win64-dispatch.inc").write_text(
        dispatch_text, encoding="utf-8", newline="\n"
    )

    slow_text = slow_path.read_text(encoding="utf-8")
    if "JSRuntime.tjit_rt" in layout["offsets"]:
        osr_disp_old = (
            "dispatch:\n"
            "#ifdef QJS_DEBUGGER\n"
            "    if (unlikely(dbg_saved_sf != NULL && sf == dbg_saved_sf && sf->cur_pc == dbg_set_pc))\n"
            "        sf->cur_pc=dbg_saved_pc;\n"
            "#endif\n"
            "    goto slow_step_done;\n"
            "execute_opcode:\n"
        )
        osr_disp_new = (
            "    if (unlikely(rt->tjit_rt != NULL) && !b->tjit_code && b->tjit_hotness != UINT32_MAX && tjit_is_enabled_rt(rt))\n"
            "        b->tjit_hotness++;\n"
            "    opcode = -1;\n"
            "dispatch:\n"
            "#ifdef QJS_DEBUGGER\n"
            "    if (unlikely(dbg_saved_sf != NULL && sf == dbg_saved_sf && sf->cur_pc == dbg_set_pc))\n"
            "        sf->cur_pc=dbg_saved_pc;\n"
            "#endif\n"
            "    if (unlikely(rt->tjit_rt != NULL) && unlikely(opcode == OP_goto || opcode == OP_goto8 || opcode == OP_goto16 || opcode == OP_if_true || opcode == OP_if_true8 || opcode == OP_if_false || opcode == OP_if_false8) && sp == stack_buf && FRAME_ROOT(frame) != 3 && b->func_kind == JS_FUNC_NORMAL\n"
            "#ifdef QJS_DEBUGGER\n"
            "        && likely(dbg_saved_sf == NULL)\n"
            "#endif\n"
            "    ) {\n"
            "        int _osr_rc = tjit_try_osr(ctx, b, sf, var_buf, arg_buf, stack_buf, &sp, &pc,\n"
            "            JS_VALUE_GET_OBJ(sf->cur_func)->u.func.var_refs, this_obj, sf->cur_func,\n"
            "            JS_UNDEFINED, sf->arg_count, (JSValueConst *)arg_buf, &ret_val);\n"
            "        if (_osr_rc == 1) goto return_frame;\n"
            "        if (_osr_rc == 2) goto exception;\n"
            "    }\n"
            "    goto slow_step_done;\n"
            "execute_opcode:\n"
        )
        slow_text = replace_once(
            slow_text,
            "incoming_copy, opcode, i,",
            "incoming_copy, opcode = -1, i,",
            "Win64 TJIT OSR opcode init",
        )
        slow_text = replace_once(
            slow_text,
            "              FRAME_SUPPORTED(JS_VALUE_GET_OBJ(callee)->u.func.function_bytecode)))) {",
            "              FRAME_SUPPORTED(JS_VALUE_GET_OBJ(callee)->u.func.function_bytecode) &&\n"
            "              !(unlikely(rt->tjit_rt != NULL) && tjit_linux_bump_and_should_tier_up(JS_VALUE_GET_OBJ(callee)->u.func.function_bytecode))))) {",
            "Win64 slow-step TJIT callee tier-up handoff",
        )
        slow_text = replace_once(
            slow_text,
            osr_disp_old,
            osr_disp_new,
            "Win64 TJIT OSR backedge dispatch",
        )
    slow_text = replace_once(
        slow_text,
        '#include "src/common/call/quickjs-interpreter-dispatch.inc"',
        '#include "quickjs-win64-dispatch.inc"',
        "Win64 slow dispatch include",
    )
    slow_text = replace_once(
        slow_text,
        '#include "src/common/call/quickjs-interpreter-ops.inc"',
        '#include "quickjs-win64-ops.inc"',
        "Win64 slow ops include",
    )
    slow_text = replace_once(
        slow_text,
        "ret_val = js_frame_legacy_call(ctx, callee, call_this, call_argc, vc(call_argv));",
        "ret_val = js_frame_slow_host_call(state, frame, segment, used_bytes, pc, sp, ctx, "
        "callee, call_this, call_argc, vc(call_argv));",
        "Win64 slow host call TLS bridge",
    )
    slow_text = replace_once(
        slow_text,
        "JS_IteratorClose(ctx, sp[-1], true)",
        "js_win64_slow_host_close(state,frame,segment,used_bytes,pc,sp,ctx,sp[-1],true)",
        "Win64 exception iterator close TLS bridge",
    )
    for old_rep, new_rep, lbl_rep in (
        (
            "            JSValue val = *--sp;\n            JS_FreeValue(ctx, val);",
            "            JSValue val = *--sp;\n"
            "            *sp = JS_UNDEFINED;\n"
            "            state->sp = sp; frame->saved_sp = sp; sf->cur_sp = sp;\n"
            "            JS_FreeValue(ctx, val);",
            "Win64 exception unwind pop publication",
        ),
        (
            "                    JS_FreeValue(ctx, sp[-1]); /* drop the next method */\n"
            "                    sp--;",
            "                    JSValue consumed = *--sp;\n"
            "                    *sp = JS_UNDEFINED;\n"
            "                    state->sp = sp; frame->saved_sp = sp; sf->cur_sp = sp;\n"
            "                    JS_FreeValue(ctx, consumed);",
            "Win64 exception iterator drop publication",
        ),
        (
            "                    rt->current_exception = JS_UNINITIALIZED;\n"
            "                    JS_FreeValueRT(rt, ctx->error_back_trace);",
            "                    rt->current_exception = JS_UNINITIALIZED;\n"
            "                    state->sp = sp; frame->saved_sp = sp; sf->cur_sp = sp;\n"
            "                    JS_FreeValueRT(rt, ctx->error_back_trace);",
            "Win64 exception backtrace publication",
        ),
        (
            "    for (pval = local_buf; pval < sp; pval++)\n        JS_FreeValue(ctx, *pval);",
            "    for (pval = local_buf; pval < sp; pval++) {\n"
            "        JSValue consumed = *pval;\n"
            "        *pval = JS_UNDEFINED;\n"
            "        JS_FreeValue(ctx, consumed);\n"
            "    }",
            "Win64 return_frame consumed-slot publication",
        ),
    ):
        slow_text = replace_once(slow_text, old_rep, new_rep, lbl_rep)
    slow_path.write_text(slow_text, encoding="utf-8", newline="\n")

    # 3. Generate Win64 register VM assembly (MASM + GAS/Clang Intel syntax)
    reg_mod = _load_module(
        "qjs_win64_register", source / "tools/x86/common/codegen/generate-register.py"
    )
    append_mod = _load_module(
        "qjs_win64_append", source / "tools/x86/common/codegen/array-append.py"
    )
    reg_mod.generate(
        source,
        native_dir,
        diagnostics=False,
        internal_entry=True,
        foundation_only=True,
        numeric_compare=("QJS_FRAME_EXPERIMENTAL_COMPARE" in args.define),
        win64_native=True,
        layout_override=layout,
        array_append_body=append_mod.body,
    )

    masm_in = native_dir / "quickjs-interpreter-register-win64.asm"
    gas_in = native_dir / "quickjs-interpreter-register-win64.S"
    masm_lines = masm_in.read_text(encoding="utf-8").splitlines()
    gas_lines = gas_in.read_text(encoding="utf-8").splitlines()

    # Replace CRT-import-dependent __imp_getenv with our portable JS_FrameGetenv bridge
    masm_lines = [
        "EXTERN JS_FrameGetenv:PROC"
        if line.strip() == "EXTERN __imp_getenv:QWORD"
        else line.replace("call QWORD PTR [__imp_getenv]", "call JS_FrameGetenv")
        for line in masm_lines
    ]
    gas_lines = [
        line.replace("call QWORD PTR [rip+__imp_getenv]", "call JS_FrameGetenv")
        for line in gas_lines
    ]

    # 4. Wire native Property IC handlers if QJS_PROPERTY_IC is enabled
    if layout.get("property_ic"):
        masm_lines, gas_lines = _inject_property_ic_win64(
            masm_lines, gas_lines, build, layout, source
        )
    masm_lines, gas_lines = _inject_fast_ops_win64(masm_lines, gas_lines, upstream, layout)

    # 4b. Append native x86-64 coroutine fast-segment executor (JS_CVMRunFastSegment)
    cvm_mod = _load_module(
        "qjs_cvm_fast_native", source / "tools/x86/common/codegen/cvm_fast_native.py"
    )
    cvm_masm, cvm_gas, _cvm_ops = cvm_mod.emit_win64(
        source, layout, bool(layout.get("property_ic"))
    )
    if masm_lines and masm_lines[-1].strip() == "END":
        masm_lines = masm_lines[:-1] + cvm_masm + ["END"]
    else:
        masm_lines += cvm_masm
    gas_lines += cvm_gas

    masm_text = "\n".join(masm_lines) + "\n"
    gas_text = "\n".join(gas_lines) + "\n"
    if "JSRuntime.tjit_rt" in layout["offsets"]:
        offs = layout["offsets"]
        off_fk = offs["JSFunctionBytecode.byte_code_buf"] - 1
        off_ac = offs["JSFunctionBytecode.arg_count"]
        tjit_call_anchor = (
            f"test BYTE PTR [r9+{off_fk}], 4\njnz interp_slow\nmovzx eax, WORD PTR [r9+{off_ac}]\n"
        )
        tjit_call_inject = (
            f"test BYTE PTR [r9+{off_fk}], 4\n"
            "jnz interp_slow\n"
            "mov r10, QWORD PTR [rbx+56]\n"
            f"mov r10, QWORD PTR [r10+{offs['JSRuntime.tjit_rt']}]\n"
            "test r10, r10\n"
            "jz interp_call_tjit_done\n"
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.enabled']}], 0\n"
            "je interp_call_tjit_done\n"
            f"cmp QWORD PTR [r9+{offs['JSFunctionBytecode.tjit_code']}], 0\n"
            "jne interp_call_tjit_done\n"
            f"mov eax, DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}]\n"
            "cmp eax, -1\n"
            "je interp_call_tjit_done\n"
            "inc eax\n"
            f"cmp eax, DWORD PTR [r10+{offs['TJitRuntime.threshold']}]\n"
            "jae interp_slow\n"
            "cmp eax, 3\n"
            "jne interp_call_tjit_store_hotness\n"
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.threshold_custom']}], 0\n"
            "jne interp_call_tjit_store_hotness\n"
            f"cmp DWORD PTR [r9+{offs['JSFunctionBytecode.byte_code_len']}], 24\n"
            "jae interp_slow\n"
            "interp_call_tjit_store_hotness:\n"
            f"mov DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}], eax\n"
            "mov r10, QWORD PTR [rbx+56]\n"
            f"cmp QWORD PTR [r10+{offs['JSRuntime.interrupt_handler']}], 0\n"
            "jne interp_call_tjit_done\n"
            f"mov r10, QWORD PTR [r9+{offs['JSFunctionBytecode.realm']}]\n"
            f"cmp DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531\n"
            "jle interp_call_tjit_done\n"
            f"mov DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531\n"
            "interp_call_tjit_done:\n"
            f"movzx eax, WORD PTR [r9+{off_ac}]\n"
        )
        masm_text = replace_once(
            masm_text, tjit_call_anchor, tjit_call_inject, "Win64 MASM TJIT call hotness guard"
        )
        gas_text = replace_once(
            gas_text, tjit_call_anchor, tjit_call_inject, "Win64 GAS TJIT call hotness guard"
        )
        off_ca = offs["JSFunctionBytecode.byte_code_buf"] - 3
        meta_masm_anchor = f"interp_meta_ready::\nmovzx eax, BYTE PTR [r9+{off_ca}]\n"
        meta_gas_anchor = f"interp_meta_ready:\nmovzx eax, BYTE PTR [r9+{off_ca}]\n"
        meta_masm_inject = (
            "interp_meta_ready::\n"
            "mov r10, QWORD PTR [rbx+56]\n"
            f"mov r10, QWORD PTR [r10+{offs['JSRuntime.tjit_rt']}]\n"
            "test r10, r10\n"
            "jz interp_meta_tjit_done\n"
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.enabled']}], 0\n"
            "je interp_meta_tjit_done\n"
            f"cmp QWORD PTR [r9+{offs['JSFunctionBytecode.tjit_code']}], 0\n"
            "jne interp_meta_tjit_done\n"
            f"mov eax, DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}]\n"
            "cmp eax, -1\n"
            "je interp_meta_tjit_done\n"
            "inc eax\n"
            f"cmp eax, DWORD PTR [r10+{offs['TJitRuntime.threshold']}]\n"
            "jae NEAR PTR interp_slow\n"
            "cmp eax, 3\n"
            "jne interp_meta_tjit_store_hotness\n"
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.threshold_custom']}], 0\n"
            "jne interp_meta_tjit_store_hotness\n"
            f"cmp DWORD PTR [r9+{offs['JSFunctionBytecode.byte_code_len']}], 24\n"
            "jae NEAR PTR interp_slow\n"
            "interp_meta_tjit_store_hotness:\n"
            f"mov DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}], eax\n"
            "mov r10, QWORD PTR [rbx+56]\n"
            f"cmp QWORD PTR [r10+{offs['JSRuntime.interrupt_handler']}], 0\n"
            "jne interp_meta_tjit_done\n"
            f"mov r10, QWORD PTR [r9+{offs['JSFunctionBytecode.realm']}]\n"
            f"cmp DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531\n"
            "jle interp_meta_tjit_done\n"
            f"mov DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531\n"
            "interp_meta_tjit_done:\n"
            f"movzx eax, BYTE PTR [r9+{off_ca}]\n"
        )
        meta_gas_inject = (
            "interp_meta_ready:\n"
            "mov r10, QWORD PTR [rbx+56]\n"
            f"mov r10, QWORD PTR [r10+{offs['JSRuntime.tjit_rt']}]\n"
            "test r10, r10\n"
            "jz interp_meta_tjit_done\n"
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.enabled']}], 0\n"
            "je interp_meta_tjit_done\n"
            f"cmp QWORD PTR [r9+{offs['JSFunctionBytecode.tjit_code']}], 0\n"
            "jne interp_meta_tjit_done\n"
            f"mov eax, DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}]\n"
            "cmp eax, -1\n"
            "je interp_meta_tjit_done\n"
            "inc eax\n"
            f"cmp eax, DWORD PTR [r10+{offs['TJitRuntime.threshold']}]\n"
            "jae interp_slow\n"
            "cmp eax, 3\n"
            "jne interp_meta_tjit_store_hotness\n"
            f"cmp BYTE PTR [r10+{offs['TJitRuntime.threshold_custom']}], 0\n"
            "jne interp_meta_tjit_store_hotness\n"
            f"cmp DWORD PTR [r9+{offs['JSFunctionBytecode.byte_code_len']}], 24\n"
            "jae interp_slow\n"
            "interp_meta_tjit_store_hotness:\n"
            f"mov DWORD PTR [r9+{offs['JSFunctionBytecode.tjit_hotness']}], eax\n"
            "mov r10, QWORD PTR [rbx+56]\n"
            f"cmp QWORD PTR [r10+{offs['JSRuntime.interrupt_handler']}], 0\n"
            "jne interp_meta_tjit_done\n"
            f"mov r10, QWORD PTR [r9+{offs['JSFunctionBytecode.realm']}]\n"
            f"cmp DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531\n"
            "jle interp_meta_tjit_done\n"
            f"mov DWORD PTR [r10+{offs['JSContext.interrupt_counter']}], 1531\n"
            "interp_meta_tjit_done:\n"
            f"movzx eax, BYTE PTR [r9+{off_ca}]\n"
        )
        masm_text = replace_once(
            masm_text,
            meta_masm_anchor,
            meta_masm_inject,
            "Win64 MASM TJIT meta call hotness guard",
        )
        gas_text = replace_once(
            gas_text,
            meta_gas_anchor,
            meta_gas_inject,
            "Win64 GAS TJIT meta call hotness guard",
        )
    _verify_win64_abi(masm_text, "quickjs-win64-vm.asm")
    _verify_win64_abi(gas_text, "quickjs-win64-vm.S")

    masm_out = native_dir / "quickjs-win64-vm.asm"
    gas_out = native_dir / "quickjs-win64-vm.S"
    masm_out.write_text(masm_text, encoding="utf-8", newline="\n")
    gas_out.write_text(gas_text, encoding="utf-8", newline="\n")

    # 5. Generate quickjs-win64-foundation.c
    core_path = Path(layout["compiler_input"])
    foundation_c = _build_foundation_c(core_path, native_dir, layout, source)

    receipt = dict(
        schema=1,
        backend="WIN_X86_64",
        toolchain="gnu" if args.gnu else ("clang-cl" if args.clang_cl else "msvc"),
        property_ic=bool(layout.get("property_ic")),
        masm_sha256=_sha(masm_out),
        gas_sha256=_sha(gas_out),
        foundation_c_sha256=_sha(foundation_c),
        layout_sha256=_sha(abi_dir / "layout.json"),
    )
    (native_dir / "PREPARE.json").write_text(
        json.dumps(receipt, indent=2) + "\n", encoding="utf-8", newline="\n"
    )
    tlr_patch = source / "src/talaria/vm-bridge/patch_native_zf.py"
    if tlr_patch.exists():
        import subprocess

        subprocess.run(
            [
                sys.executable,
                "-B",
                str(tlr_patch),
                "--backend",
                "win64",
                "--native-dir",
                str(native_dir),
                "--backports-dir",
                str(build / "generated/backports"),
            ],
            check=True,
        )
    print(
        f"WIN_X86_64 NATIVE PREPARED: property_ic={receipt['property_ic']}, "
        f"masm={masm_out.name}, gas={gas_out.name}"
    )


if __name__ == "__main__":
    main()
