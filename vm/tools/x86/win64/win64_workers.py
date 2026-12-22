"""Win64 C worker header preparation (admission, JSON, locale, sort, array, regexp, slow-host)."""

import importlib.util
from pathlib import Path
import re
import sys

_TOOLS_ROOT = Path(__file__).resolve().parents[2]
if str(_TOOLS_ROOT) not in sys.path:
    sys.path.insert(0, str(_TOOLS_ROOT))

from common.backports.bellard_backports import replace_once
from common.backports.json_patch import (
    patch_json_stringify_fast_and_decline,
    patch_split_json_tjit_dispatch,
)


def _load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _prepare_win64_admission(source, output_dir, layout):
    c_match = _load_module("qjs_win64_c_match", source / "tools/common/backports/c_source_match.py")
    loop = (source / "src/common/call/quickjs-interpreter-loop.inc").read_text(encoding="utf-8")
    signature = "static FRAME_CODE bool js_frame_validate(JSFunctionBytecode *b)"
    original = c_match.extract_function(loop, signature)
    loop = replace_once(
        loop,
        "static FRAME_INLINE JSFunctionBytecode *js_frame_target(",
        "static no_inline bool js_frame_win64_admit(JSFunctionBytecode *b);\n\n"
        "static FRAME_INLINE JSFunctionBytecode *js_frame_target(",
        "Win64 admission forward declaration",
    )
    loop = replace_once(
        loop,
        "if (!FRAME_KIND(b) && !js_frame_validate(b))",
        "if (unlikely(!b->byte_code_buf)) return NULL;\n    if (!FRAME_KIND(b) && !js_frame_win64_admit(b))",
        "Win64 admission dispatch",
    )
    loop = replace_once(
        loop,
        "    if (FRAME_STATE(ctx->rt) == 1 && (flags == 0 || flags == JS_CALL_FLAG_COPY_ARGV)",
        "    if (unlikely(JS_VALUE_GET_TAG(func) == JS_TAG_OBJECT &&\n"
        "                 JS_VALUE_GET_OBJ(func)->class_id == JS_CLASS_BYTECODE_FUNCTION)) {\n"
        "        JSFunctionBytecode *_lb = JS_VALUE_GET_OBJ(func)->u.func.function_bytecode;\n"
        "        if (unlikely(!_lb->byte_code_buf && _lb->lazy_state)) {\n"
        "            if (unlikely(qjs_lazy_materialize_func(ctx, _lb) < 0))\n"
        "                return JS_EXCEPTION;\n"
        "        }\n"
        "    }\n"
        "    if (FRAME_STATE(ctx->rt) == 1 && (flags == 0 || flags == JS_CALL_FLAG_COPY_ARGV)",
        "Win64 entry lazy materialization",
    )
    if "JSRuntime.tjit_rt" in layout["offsets"]:
        loop = replace_once(
            loop,
            "    return FRAME_SUPPORTED(b) ? b : NULL;",
            "    if (FRAME_SUPPORTED(b) && unlikely(b->realm->rt->tjit_rt != NULL) && tjit_linux_bump_and_should_tier_up(b))\n"
            "        return NULL;\n"
            "    return FRAME_SUPPORTED(b) ? b : NULL;",
            "Win64 TJIT target tier-up handoff",
        )
        loop = replace_once(
            loop,
            "              FRAME_SUPPORTED(JS_VALUE_GET_OBJ(callee)->u.func.function_bytecode)))) {",
            "              FRAME_SUPPORTED(JS_VALUE_GET_OBJ(callee)->u.func.function_bytecode) &&\n"
            "              !(unlikely(rt->tjit_rt != NULL) && tjit_linux_bump_and_should_tier_up(JS_VALUE_GET_OBJ(callee)->u.func.function_bytecode))))) {",
            "Win64 TJIT callee tier-up handoff",
        )
        loop = replace_once(
            loop,
            "        if (object->class_id != JS_CLASS_BYTECODE_FUNCTION) {",
            "        if (object->class_id == JS_CLASS_BYTECODE_FUNCTION) {\n"
            "            JSFunctionBytecode *_tb = object->u.func.function_bytecode;\n"
            "            if (_tb->func_kind == JS_FUNC_NORMAL && _tb->byte_code_buf != NULL &&\n"
            "                (FRAME_KIND(_tb) == 128 || (unlikely(ctx->rt->tjit_rt != NULL) && tjit_linux_should_tier_up(_tb)))) {\n"
            "                JSValue _tjr;\n"
            "                if (likely(tjit_linux_try_call_direct(ctx, func, this_value, JS_UNDEFINED, argc, argv, 0, &_tjr)))\n"
            "                    return _tjr;\n"
            "            }\n"
            "        } else {",
            "Win64 TJIT direct call in loop",
        )
    (output_dir / "quickjs-win64-loop.h").write_text(loop, encoding="utf-8", newline="\n")

    extra_cases = """        case OP_regexp:
        case OP_set_name:
        case OP_set_name_computed:
        case OP_set_proto:
        case OP_copy_data_properties:
        case OP_check_object:
        case OP_for_in_start:
        case OP_for_in_next:
        case OP_iterator_get_value_done:
        case OP_iterator_next:
        case OP_iterator_call:
        case OP_get_super:
        case OP_get_super_value:
        case OP_put_super_value:
        case OP_set_home_object:
        case OP_define_method:
        case OP_define_method_computed:
        case OP_define_class:
        case OP_define_class_computed:
        case OP_private_symbol:
        case OP_check_brand:
        case OP_add_brand:
        case OP_get_private_field:
        case OP_put_private_field:
        case OP_define_private_field:
        case OP_private_in:
            if (js_win64_admit_flags() & 4u)
                return false;
            break;
        case OP_special_object:
            if ((js_win64_admit_flags() & 4u) ||
                (code[pos + 1] != OP_SPECIAL_OBJECT_NULL_PROTO &&
                 code[pos + 1] != OP_SPECIAL_OBJECT_THIS_FUNC &&
                 code[pos + 1] != OP_SPECIAL_OBJECT_HOME_OBJECT &&
                 code[pos + 1] != OP_SPECIAL_OBJECT_VAR_OBJECT))
                return false;
            break;
        case OP_for_of_start:
        case OP_for_of_next:
        case OP_iterator_close:
        case OP_catch:
        case OP_gosub:
        case OP_ret:
        case OP_nip_catch:
            if (js_win64_admit_flags() & 8u)
                return false;
            break;
        case OP_append:
        case OP_apply:
            if (js_win64_admit_flags() & 24u)
                return false;
            break;
"""
    anchor = "#undef FRAME_OP\n            break;\n"
    branch_anchor = "        case OP_goto:\n        case OP_if_true:\n        case OP_if_false:"
    branch_repl = "        case OP_catch:\n        case OP_gosub:\n" + branch_anchor

    short_fn = replace_once(
        original,
        signature,
        "static no_inline bool JS_FrameWin64ShortValidate(JSFunctionBytecode *b)",
        "Win64 short validator signature",
    )
    short_fn = replace_once(
        short_fn, "b->stack_size > 512", "b->stack_size > 1024", "Win64 short stack limit"
    )
    short_fn = replace_once(
        short_fn,
        "b->var_count > 128 || b->arg_count > 128",
        "b->var_count > 512 || b->arg_count > 256",
        "Win64 short var/arg limit",
    )
    short_fn = replace_once(short_fn, anchor, anchor + extra_cases, "Win64 short extra opcodes")
    short_fn = replace_once(short_fn, branch_anchor, branch_repl, "Win64 short catch/gosub targets")

    long_fn = replace_once(
        original,
        signature,
        "static FRAME_LARGE_CODE bool JS_FrameLongValidate(JSFunctionBytecode *b)",
        "Win64 long validator signature",
    )
    long_fn = replace_once(
        long_fn, "b->stack_size > 512", "b->stack_size > 1024", "Win64 long stack limit"
    )
    long_fn = replace_once(
        long_fn,
        "b->var_count > 128 || b->arg_count > 128",
        "b->var_count > 512 || b->arg_count > 256",
        "Win64 long var/arg limit",
    )
    long_fn = replace_once(
        long_fn,
        "int pos, size, op, index, target;",
        "int pos, size, op, index; int64_t target;",
        "Win64 long validator target width",
    )
    if long_fn.count("target = pos + 1 +") != 3:
        raise ValueError("Review Win64 checked branch-target arithmetic")
    long_fn = long_fn.replace("target = pos + 1 +", "target = (int64_t)pos + 1 +")
    long_fn = replace_once(
        long_fn,
        "uint8_t boundaries[(4096 + 7) / 8]",
        "uint8_t boundaries[FRAME_LARGE_BITMAP_BYTES]",
        "Win64 long validator bitmap",
    )
    long_fn = replace_once(
        long_fn,
        "b->byte_code_len > 4096",
        "b->byte_code_len > FRAME_LARGE_CODE_MAX",
        "Win64 long validator limit",
    )
    long_fn = replace_once(long_fn, anchor, anchor + extra_cases, "Win64 long extra opcodes")
    long_fn = replace_once(long_fn, branch_anchor, branch_repl, "Win64 long catch/gosub targets")
    admission_h = (
        "#include <stdatomic.h>\n"
        "static _Atomic unsigned char js_win64_admit_policy;\n"
        "static inline unsigned char js_win64_admit_flags(void)\n"
        "{\n"
        "    unsigned char mode = atomic_load_explicit(&js_win64_admit_policy, memory_order_relaxed);\n"
        "    if (unlikely(!mode)) {\n"
        "        unsigned char desired = 1u;\n"
        '        if (getenv("QJS_DISABLE_WIN64_ADMISSION") != NULL)\n'
        "            desired |= 2u;\n"
        '        if (getenv("QJS_DISABLE_WIN64_EXTRA_OPS") != NULL)\n'
        "            desired |= 4u;\n"
        '        if (getenv("QJS_DISABLE_FRAME_ITERATOR") != NULL ||\n'
        '            getenv("QJS_DISABLE_WIN64_ITERATOR") != NULL)\n'
        "            desired |= 8u;\n"
        '        if (getenv("QJS_DISABLE_FRAME_VARARGS") != NULL)\n'
        "            desired |= 16u;\n"
        "        atomic_compare_exchange_strong_explicit(&js_win64_admit_policy, &mode, desired,\n"
        "                                                memory_order_relaxed, memory_order_relaxed);\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }\n"
        "    return mode;\n"
        "}\n\n"
        "#define FRAME_LARGE_CODE_DEFAULT "
        + str(int(bool(layout.get("property_ic"))))
        + "\n"
        + '#include "src/common/call/large-code-policy.inc"\n\n'
        + short_fn
        + "\n\n"
        + long_fn
        + "\n\nstatic no_inline bool js_frame_win64_admit(JSFunctionBytecode *b)\n"
        "{\n"
        "    if (unlikely(!b->byte_code_buf))\n"
        "        return false;\n"
        "    if (js_frame_validate(b))\n"
        "        return true;\n"
        "    if (!js_frame_register_enabled(b->realm->rt) || (js_win64_admit_flags() & 2u))\n"
        "        return false;\n"
        "    if (b->byte_code_len <= 4096)\n"
        "        return JS_FrameWin64ShortValidate(b);\n"
        "    return js_frame_large_select(b);\n"
        "}\n"
    )
    (output_dir / "quickjs-win64-admission.h").write_text(
        admission_h, encoding="utf-8", newline="\n"
    )


def _prepare_win64_json(source, output_dir):
    paths_mod = _load_module("qjs_common_paths", source / "tools/common/paths.py")
    json_mod = _load_module("qjs_linux_json", source / "tools/x86/linux/json_workers.py")
    text = paths_mod.source_text(source, "linux-json.inc")
    text = text.replace('#include "qjs-json-simd.h"', "#include <emmintrin.h>")
    text = text.replace("/* @QJS_MSC_INTRIN@ */", "#include <intrin.h>")
    text = text.replace(
        "#include <stdatomic.h>\n",
        "#include <stdatomic.h>\n"
        "static inline JSAtom frame_json_dup_atom(JSContext *ctx, JSAtom v)\n"
        "{\n"
        "    return JS_DupAtom(ctx, v);\n"
        "}\n",
        1,
    )
    text = re.sub(r"\bqjs_vec128_t\b", "__m128i", text)
    text = re.sub(r"\bqjs_vec_\w+\b", lambda m: json_mod.VEC_REV[m[0]], text)
    text = replace_once(
        text,
        "extern _Atomic unsigned char JS_FrameJSONControl;\n"
        "/* Generated native leaf helpers implement an indivisible byte read and locked\n"
        " * CAS. Their owned late code/unwind entries avoid adding volatile metadata\n"
        " * before the inherited dispatch table or retaining unused CRT COMDAT copies. */\n"
        "extern unsigned char JS_FrameJSONLoad8(const unsigned char *);\n"
        "extern _Bool JS_FrameJSONCAS8(unsigned char *, unsigned char *, unsigned char);",
        "static _Atomic unsigned char JS_FrameJSONControl;\n"
        "static __forceinline unsigned char JS_FrameJSONLoad8(const unsigned char *p)\n"
        "{\n"
        "    return atomic_load_explicit((const _Atomic unsigned char *)p, memory_order_relaxed);\n"
        "}\n"
        "static __forceinline _Bool JS_FrameJSONCAS8(unsigned char *p, unsigned char *expected,\n"
        "                                           unsigned char desired)\n"
        "{\n"
        "    return atomic_compare_exchange_strong_explicit(\n"
        "        (_Atomic unsigned char *)p, expected, desired, memory_order_relaxed,\n"
        "        memory_order_relaxed);\n"
        "}",
        "Win64 local JSON control atomics",
    )
    text = re.sub(
        r"QJS_CONTROL_SLOT_ADDR\(p,\s*(\w+)\);",
        lambda m: f"p = &{m[1]};",
        text,
    )
    text = re.sub(
        r"QJS_JSON_STACK_CHECK\(([^,]+),\s*([^\)]+)\);",
        lambda m: f"return js_check_stack_overflow({m[2].strip()}, 0);",
        text,
    )
    text = text.replace("JS_FrameJSONCallbackStringify(", "JS_LegacyJSONStringify(")
    old_prop = "                prop = js_realloc(p->ctx, o->prop, sizeof(JSProperty) * (size_t)e->to->prop_size);"
    if text.count(old_prop) != 1:
        raise ValueError("Review Win64 JSON property storage growth boundary")
    text = text.replace(
        old_prop,
        "#ifdef QJS_HYBRID_INLINE_PROPERTIES\n"
        "                prop = qjs_inline_property_realloc(\n"
        "                    p->ctx, o, sizeof(JSProperty) * (size_t)e->to->prop_size);\n"
        "#else\n" + old_prop + "\n#endif",
    )
    text = replace_once(
        text,
        "    value = strtod(buf, NULL);",
        "    {\n"
        "        JSATODTempMem atod_mem;\n"
        "        value = js_atod(buf, NULL, 10, 0, &atod_mem);\n"
        "    }",
        "Win64 JSON js_atod parser",
    )
    text = patch_json_stringify_fast_and_decline(text, label="Win64", split_dual_branch=True)
    text = patch_split_json_tjit_dispatch(text, label="Win64")
    (output_dir / "quickjs-win64-json.h").write_text(text, encoding="utf-8", newline="\n")


def _prepare_win64_locale(source, output_dir):
    locale = (source / "src/common/string/locale-compare.inc").read_text(encoding="utf-8")
    boundary = "/* Native compound interpreter entry."
    if locale.count(boundary) != 1:
        raise ValueError("Review Win64 locale-compare boundary")
    locale = locale[: locale.index(boundary)]
    locale = replace_once(
        locale,
        "#ifdef _MSC_VER\n"
        "extern unsigned char JS_FrameCallMetaLoadByte(unsigned char *);\n"
        "extern unsigned char JS_FrameCallMetaInitByte(unsigned char *, unsigned char);\n"
        '#pragma section(".qjslfm", read, write)\n'
        '__declspec(allocate(".qjslfm"))\n'
        "#else\n"
        '__attribute__((section(".qjslfm"), aligned(1)))\n'
        "#endif\n"
        "static unsigned char js_frame_locale_compare_control;",
        "#include <stdatomic.h>\nstatic _Atomic unsigned char js_frame_locale_compare_control;",
        "Win64 locale control declaration",
    )
    locale = replace_once(
        locale,
        "#ifdef _MSC_VER\n"
        "    mode = JS_FrameCallMetaLoadByte(&js_frame_locale_compare_control);\n"
        "#else\n"
        "    mode = __atomic_load_n(&js_frame_locale_compare_control, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "    if (unlikely(mode == 0)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_LOCALE_COMPARE_LATIN1") ? 2 : 1;\n'
        "#ifdef _MSC_VER\n"
        "        mode = JS_FrameCallMetaInitByte(&js_frame_locale_compare_control, desired);\n"
        "#else\n"
        "        __atomic_compare_exchange_n(&js_frame_locale_compare_control, &mode, desired, false,\n"
        "                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "    mode = atomic_load_explicit(&js_frame_locale_compare_control, memory_order_relaxed);\n"
        "    if (unlikely(mode == 0)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_LOCALE_COMPARE_LATIN1") ? 2 : 1;\n'
        "        atomic_compare_exchange_strong_explicit(&js_frame_locale_compare_control, &mode,\n"
        "                                                desired, memory_order_relaxed,\n"
        "                                                memory_order_relaxed);\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "Win64 locale control atomics",
    )
    (output_dir / "quickjs-win64-locale.h").write_text(locale, encoding="utf-8", newline="\n")


def _prepare_win64_sort(source, output_dir):
    sort_src = (source / "src/common/array/default-string-sort.inc").read_text(encoding="utf-8")
    boundary = "#ifdef _MSC_VER\nextern void qjs_default_string_sort_original"
    if sort_src.count(boundary) != 1:
        raise ValueError("Review Win64 default-string-sort boundary")
    sort_src = sort_src[: sort_src.index(boundary)]
    sort_src = replace_once(
        sort_src,
        "#ifdef _MSC_VER\n"
        "extern unsigned char JS_FrameCallMetaLoadByte(unsigned char *);\n"
        "extern unsigned char JS_FrameCallMetaInitByte(unsigned char *, unsigned char);\n"
        "#endif\n"
        "static unsigned char js_default_string_sort_mode;",
        "#include <stdatomic.h>\nstatic _Atomic unsigned char js_default_string_sort_mode;",
        "Win64 default-string-sort control declaration",
    )
    sort_src = replace_once(
        sort_src,
        "#ifdef _MSC_VER\n"
        "    mode = JS_FrameCallMetaLoadByte(&js_default_string_sort_mode);\n"
        "#else\n"
        "    mode = __atomic_load_n(&js_default_string_sort_mode, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "    if (unlikely(!mode)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_DEFAULT_STRING_RADIX") ? 2 : 1;\n'
        "#ifdef _MSC_VER\n"
        "        mode = JS_FrameCallMetaInitByte(&js_default_string_sort_mode, desired);\n"
        "#else\n"
        "        __atomic_compare_exchange_n(&js_default_string_sort_mode, &mode, desired, false,\n"
        "                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "    mode = atomic_load_explicit(&js_default_string_sort_mode, memory_order_relaxed);\n"
        "    if (unlikely(!mode)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_DEFAULT_STRING_RADIX") ? 2 : 1;\n'
        "        atomic_compare_exchange_strong_explicit(&js_default_string_sort_mode, &mode,\n"
        "                                                desired, memory_order_relaxed,\n"
        "                                                memory_order_relaxed);\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "Win64 default-string-sort control atomics",
    )
    sort_src += (
        "\nstatic void JS_ArrayDefaultStringSortDispatch(\n"
        "    void *base, size_t count, size_t size, cmp_f compare, void *opaque)\n"
        "{\n"
        "    if (size != sizeof(ValueSlot) || !js_default_string_sort_try(base, count, opaque))\n"
        "        rqsort(base, count, size, compare, opaque);\n"
        "}\n"
    )
    (output_dir / "quickjs-win64-sort.h").write_text(sort_src, encoding="utf-8", newline="\n")


def _prepare_win64_array_copy(source, output_dir):
    copy_src = (source / "src/common/array/copy-grow.inc").read_text(encoding="utf-8")
    copy_src = replace_once(
        copy_src,
        "#ifdef _MSC_VER\n"
        "extern unsigned char JS_FrameCallMetaLoadByte(unsigned char *);\n"
        "extern unsigned char JS_FrameCallMetaInitByte(unsigned char *, unsigned char);\n"
        '#pragma section(".qjsacm", read, write)\n'
        '__declspec(allocate(".qjsacm"))\n'
        "#else\n"
        '__attribute__((section(".qjsacm"), aligned(1)))\n'
        "#endif\n"
        "static unsigned char js_frame_array_copy_mode;",
        "#include <stdatomic.h>\nstatic _Atomic unsigned char js_frame_array_copy_mode;",
        "Win64 array-copy control declaration",
    )
    copy_src = replace_once(
        copy_src,
        "#ifdef _MSC_VER\n"
        "    mode = JS_FrameCallMetaLoadByte(&js_frame_array_copy_mode);\n"
        "#else\n"
        "    mode = __atomic_load_n(&js_frame_array_copy_mode, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "    if (unlikely(!mode)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_ARRAY_COPY_GROW") ? 2 : 1;\n'
        "#ifdef _MSC_VER\n"
        "        mode = JS_FrameCallMetaInitByte(&js_frame_array_copy_mode, desired);\n"
        "#else\n"
        "        __atomic_compare_exchange_n(&js_frame_array_copy_mode, &mode, desired, false,\n"
        "                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "    mode = atomic_load_explicit(&js_frame_array_copy_mode, memory_order_relaxed);\n"
        "    if (unlikely(!mode)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_ARRAY_COPY_GROW") ? 2 : 1;\n'
        "        atomic_compare_exchange_strong_explicit(&js_frame_array_copy_mode, &mode,\n"
        "                                                desired, memory_order_relaxed,\n"
        "                                                memory_order_relaxed);\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "Win64 array-copy control atomics",
    )
    (output_dir / "quickjs-win64-array-copy.h").write_text(copy_src, encoding="utf-8", newline="\n")


def _prepare_win64_regexp(source, output_dir, backports_dir):
    adapter = _load_module(
        "qjs_win64_obj_adapter", source / "tools/common/c_extract/object_adapter_c.py"
    )
    paths_mod = _load_module("qjs_win64_re_paths", source / "tools/common/paths.py")
    raw = paths_mod.source_file(source, "quickjs.c").read_text(encoding="utf-8")

    # 1. Cached atomic QJS_DISABLE_REGEXP_SPLIT wrapper around portable split.inc
    split_h = (backports_dir / "quickjs-portable-js_regexp_Symbol_split.h").read_text(
        encoding="utf-8"
    )
    split_h = (
        "#include <stdatomic.h>\n"
        "static inline bool js_win64_regexp_split_disabled(void)\n"
        "{\n"
        "    static _Atomic unsigned char control;\n"
        "    unsigned char mode = atomic_load_explicit(&control, memory_order_relaxed);\n"
        "    if (unlikely(!mode)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_REGEXP_SPLIT") ? 2 : 1;\n'
        "        atomic_compare_exchange_strong_explicit(&control, &mode, desired,\n"
        "                                                memory_order_relaxed,\n"
        "                                                memory_order_relaxed);\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }\n"
        "    return mode != 1;\n"
        "}\n"
        + replace_once(
            split_h,
            'getenv("QJS_DISABLE_REGEXP_SPLIT")',
            "js_win64_regexp_split_disabled()",
            "Win64 cached regexp split disable check",
        )
    )
    (output_dir / "quickjs-win64-split.h").write_text(split_h, encoding="utf-8", newline="\n")

    # 2. Owned RegExp flags + owned callback-argv @@replace (preserving replace-empty.inc fallback)
    flags_inc = (source / "src/common/kernel/regexp-flags.inc").read_text(encoding="utf-8")
    flags_inc = replace_once(
        flags_inc,
        "#ifdef _MSC_VER\n"
        "extern unsigned char JS_FrameCallMetaLoadByte(unsigned char *);\n"
        "extern unsigned char JS_FrameCallMetaInitByte(unsigned char *, unsigned char);\n"
        '#pragma section(".qjsrfm", read, write)\n'
        '__declspec(allocate(".qjsrfm"))\n'
        "#else\n"
        '__attribute__((section(".qjsrfm")))\n'
        "#endif\n"
        "static unsigned char js_frame_regexp_flags_control;",
        "#include <stdatomic.h>\nstatic _Atomic unsigned char js_frame_regexp_flags_control;",
        "Win64 regexp flags control declaration",
    )
    flags_inc = replace_once(
        flags_inc,
        "#ifdef _MSC_VER\n"
        "    mode = JS_FrameCallMetaLoadByte(&js_frame_regexp_flags_control);\n"
        "#else\n"
        "    mode = __atomic_load_n(&js_frame_regexp_flags_control, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "    if (!mode) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_REGEXP_FLAGS_LEAF") ? 2 : 1;\n'
        '        if (getenv("QJS_DISABLE_REGEXP_FLAGS_BATCH"))\n'
        "            desired |= 4;\n"
        "#ifdef _MSC_VER\n"
        "        mode = JS_FrameCallMetaInitByte(&js_frame_regexp_flags_control, desired);\n"
        "#else\n"
        "        __atomic_compare_exchange_n(&js_frame_regexp_flags_control, &mode, desired, false,\n"
        "                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);\n"
        "#endif\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "    mode = atomic_load_explicit(&js_frame_regexp_flags_control, memory_order_relaxed);\n"
        "    if (unlikely(!mode)) {\n"
        '        unsigned char desired = getenv("QJS_DISABLE_REGEXP_FLAGS_LEAF") ? 2 : 1;\n'
        '        if (getenv("QJS_DISABLE_REGEXP_FLAGS_BATCH"))\n'
        "            desired |= 4;\n"
        "        atomic_compare_exchange_strong_explicit(&js_frame_regexp_flags_control, &mode,\n"
        "                                                desired, memory_order_relaxed,\n"
        "                                                memory_order_relaxed);\n"
        "        if (!mode)\n"
        "            mode = desired;\n"
        "    }",
        "Win64 regexp flags control atomics",
    )
    flags_fn = next(m[0] for m in adapter.FUNCTION.finditer(raw) if m[2] == "js_regexp_get_flags")
    flags_fn = flags_fn.replace(
        "static JSValue js_regexp_get_flags(", "JSValue JS_RegExpOwnedFlags(", 1
    )
    flags_fn = flags_fn.replace("JS_GetPropertyStr(", "js_frame_regexp_flag_property_str(")
    flags_fn = flags_fn.replace("JS_GetProperty(", "js_frame_regexp_flag_property(")
    flags_fn = replace_once(
        flags_fn,
        "    char str[8], *p = str;",
        """    unsigned char flags_mode = js_frame_regexp_flags_mode();
    if ((flags_mode & 3) != 1 ||
        JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT ||
        JS_VALUE_GET_OBJ(this_val)->class_id != JS_CLASS_REGEXP)
        return js_regexp_get_flags(ctx, this_val);
    char str[8], *p = str;
    int flag_bits;
    if (!(flags_mode & 4) && js_frame_regexp_flags_batch(ctx, this_val, &flag_bits)) {
        if (flag_bits & LRE_FLAG_INDICES) *p++ = 'd';
        if (flag_bits & LRE_FLAG_GLOBAL) *p++ = 'g';
        if (flag_bits & LRE_FLAG_IGNORECASE) *p++ = 'i';
        if (flag_bits & LRE_FLAG_MULTILINE) *p++ = 'm';
        if (flag_bits & LRE_FLAG_DOTALL) *p++ = 's';
        if (flag_bits & LRE_FLAG_UNICODE) *p++ = 'u';
        if (flag_bits & LRE_FLAG_UNICODE_SETS) *p++ = 'v';
        if (flag_bits & LRE_FLAG_STICKY) *p++ = 'y';
        if (p == str) return js_empty_string(ctx->rt);
        return js_new_string8_len(ctx, str, p - str);
    }""",
        "Win64 regexp batch flags entry",
    )

    replace_inc = (source / "src/common/kernel/regexp-replace.inc").read_text(encoding="utf-8")
    replace_inc = replace_once(
        replace_inc,
        "#ifdef QJS_INTERP_FRAME_INTERNAL_ENTRY\n"
        "extern JSValue JS_FrameDispatchInternal(JSContext *, JSValueConst, JSValueConst, JSValueConst, int,\n"
        "                                        JSValueConst *, int);\n"
        "#endif\n",
        "",
        "Win64 same-TU internal selector for regexp replace",
    )
    replace_inc = replace_once(
        replace_inc,
        "    /* Native string replacement keeps the exact inherited builtin path. */\n",
        "    {\n"
        "        JSValue _lr = js_regexp_empty_literal_replace(ctx, this_val, argv[0], argv[1]);\n"
        "        if (!JS_IsUninitialized(_lr))\n"
        "            return _lr;\n"
        "    }\n"
        "    /* Native string replacement keeps the exact inherited builtin path. */\n",
        "Win64 regexp zero-alloc literal/function replace fast path",
    )
    replace_inc = replace_once(
        replace_inc,
        "JS_FrameDispatchInternal(",
        "JS_CallInternal(",
        "Win64 regexp owned callback dispatch",
    )
    re_header = (
        "#ifndef QJS_INTERP_FRAME_INTERNAL_ENTRY\n"
        "#define QJS_INTERP_FRAME_INTERNAL_ENTRY 1\n"
        "#endif\n" + flags_inc + "\n" + flags_fn + "\n" + replace_inc + "\n"
    )
    (output_dir / "quickjs-win64-regexp.h").write_text(re_header, encoding="utf-8", newline="\n")


def _prepare_win64_small_char(source, output_dir):
    small = (source / "src/common/kernel/small-char.c").read_text(encoding="utf-8")
    small = replace_once(
        small,
        '#include "src/common/call/interpreter-retained-context.inc"\n',
        "",
        "Win64 small-char retained-context include",
    )
    small = replace_once(
        small,
        "extern JSValue qjs_frame_core_js_new_string_char(JSContext *, uint16_t);\n"
        "extern JSAtom qjs_frame_core___JS_NewAtom(JSRuntime *, JSString *, int);\n",
        "",
        "Win64 small-char same-TU static functions",
    )
    small = re.sub(
        r'\s*__attribute__\(\(section\("\.qjzzpm"\),\s*aligned\(\d+\)\)\)',
        "",
        small,
    )
    small = small.replace("FRAME_INLINE", "WIN64_SC_INLINE")
    small = small.replace("FRAME_CODE", "no_inline")
    small = re.sub(r"\bqjs_frame_core_js_new_string_char\b", "js_new_string_char", small)
    small = re.sub(r"\bqjs_frame_core___JS_NewAtom\b", "__JS_NewAtom", small)
    header = (
        "#if defined(_MSC_VER)\n"
        "#define WIN64_SC_INLINE __forceinline\n"
        "#else\n"
        "#define WIN64_SC_INLINE inline __attribute__((always_inline))\n"
        "#endif\n" + small + "\n#undef WIN64_SC_INLINE\n"
    )
    (output_dir / "quickjs-win64-small-char.h").write_text(header, encoding="utf-8", newline="\n")


def _prepare_win64_slow_host(source, output_dir):
    c_match = _load_module(
        "qjs_win64_host_match", source / "tools/common/backports/c_source_match.py"
    )
    owner = (source / "src/common/call/interpreter-slow-host.inc").read_text(encoding="utf-8")
    template = c_match.extract_function(
        owner, "static QJS_FRAME_SLOW_HOST_CODE JSValue\njs_frame_slow_host_call("
    )
    body = template[template.index("{") :]
    original = "js_frame_legacy_call(ctx, callee, receiver, argc, argv)"
    if body.count(original) != 2:
        raise ValueError("Review Win64 slow-host template consumers")
    common_decl = (
        "struct JSFrameRegisterState *state, struct JSFrame *frame, struct JSFrameSegment *segment, "
        "size_t used, uint8_t *pc, JSValue *sp, JSContext *ctx"
    )
    common = (
        "JSFrameRegisterState *state, JSFrame *frame, JSFrameSegment *segment, "
        "size_t used, uint8_t *pc, JSValue *sp, JSContext *ctx"
    )
    specs = [
        ("start", "int", ", bool async", "js_for_of_start(ctx, sp, async)"),
        ("next", "int", ", int offset", "js_for_of_next(ctx, sp, offset)"),
        (
            "close",
            "int",
            ", JSValueConst object, bool throwing",
            "JS_IteratorClose(ctx, object, throwing)",
        ),
        ("append", "int", "", "js_append_enumerate(ctx, sp)"),
        (
            "apply",
            "JSValue",
            ", int magic",
            "js_function_apply(ctx, sp[-3], 2, vc(&sp[-2]), magic)",
        ),
        (
            "set_name_computed",
            "int",
            "",
            "JS_DefineObjectNameComputed(ctx, sp[-1], sp[-2], JS_PROP_CONFIGURABLE)",
        ),
        (
            "set_proto",
            "int",
            ", JSValueConst proto",
            "JS_SetPrototypeInternal(ctx, sp[-2], proto, true)",
        ),
        (
            "copy_data_properties",
            "int",
            ", int mask",
            "JS_CopyDataProperties(ctx, sp[-1 - (mask & 3)], sp[-1 - ((mask >> 2) & 7)], sp[-1 - ((mask >> 5) & 7)], 0)",
        ),
        ("for_in_start", "int", "", "js_for_in_start(ctx, sp)"),
        ("for_in_next", "int", "", "js_for_in_next(ctx, sp)"),
        ("iter_get_val_done", "int", "", "js_iterator_get_value_done(ctx, sp)"),
        ("iter_next", "JSValue", "", "JS_Call(ctx, sp[-3], sp[-4], 1, vc(sp - 1))"),
        (
            "iter_call",
            "int",
            ", int flags, JSValue *out_ret",
            "js_win64_op_iterator_call(ctx, sp, flags, out_ret)",
        ),
        ("get_super", "JSValue", "", "JS_GetPrototype(ctx, sp[-1])"),
        ("get_super_value", "JSValue", "", "js_win64_op_get_super_value(ctx, sp)"),
        ("put_super_value", "int", "", "js_win64_op_put_super_value(ctx, sp)"),
        (
            "define_method",
            "int",
            ", JSAtom atom, int op_flags, bool is_computed",
            "js_win64_op_define_method(ctx, sp, atom, op_flags, is_computed)",
        ),
        (
            "define_class",
            "int",
            ", JSAtom atom, int class_flags, JSVarRef **cur_var_refs, JSStackFrame *cur_sf, bool is_computed",
            "js_op_define_class(ctx, sp, atom, class_flags, cur_var_refs, cur_sf, is_computed)",
        ),
    ]
    helper_defs = """static QJS_FRAME_SLOW_HOST_CODE int js_win64_op_iterator_call(
    JSContext *ctx, JSValue *sp, int flags, JSValue *out_ret)
{
    JSValue method = JS_GetProperty(ctx, sp[-4], (flags & 1) ? JS_ATOM_throw : JS_ATOM_return);
    if (JS_IsException(method))
        return -1;
    if (JS_IsUndefined(method) || JS_IsNull(method))
        return 1;
    JSValue ret = (flags & 2) ? JS_CallFree(ctx, method, sp[-4], 0, NULL)
                              : JS_CallFree(ctx, method, sp[-4], 1, vc(sp - 1));
    if (JS_IsException(ret))
        return -1;
    *out_ret = ret;
    return 0;
}

static QJS_FRAME_SLOW_HOST_CODE JSValue js_win64_op_get_super_value(JSContext *ctx, JSValue *sp)
{
    JSAtom atom = JS_ValueToAtom(ctx, sp[-1]);
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    JSValue val = JS_GetPropertyInternal(ctx, sp[-2], atom, sp[-3], false);
    JS_FreeAtom(ctx, atom);
    return val;
}

static QJS_FRAME_SLOW_HOST_CODE int js_win64_op_put_super_value(JSContext *ctx, JSValue *sp)
{
    if (JS_VALUE_GET_TAG(sp[-3]) != JS_TAG_OBJECT) {
        JS_ThrowTypeErrorNotAnObject(ctx);
        return -1;
    }
    JSAtom atom = JS_ValueToAtom(ctx, sp[-2]);
    if (unlikely(atom == JS_ATOM_NULL))
        return -1;
    int ret = JS_SetPropertyInternal2(ctx, sp[-3], atom, js_dup(sp[-1]), sp[-4], JS_PROP_THROW_STRICT);
    JS_FreeAtom(ctx, atom);
    return ret;
}

"""
    helper_defs += (
        (source / "src/common/call/define-method.inc")
        .read_text(encoding="utf-8")
        .replace("js_native_op_define_method", "js_win64_op_define_method")
    )
    decls, defs = [], [helper_defs]
    for name, result, extra, call in specs:
        decl_sig = f"static {result} js_win64_slow_host_{name}({common_decl}{extra})"
        sig = f"static QJS_FRAME_SLOW_HOST_CODE {result} js_win64_slow_host_{name}({common}{extra})"
        code = body.replace(original, call)
        if result == "int":
            code = replace_once(code, "    JSValue result;", "    int result;", "Win64 host int")
        code = replace_once(
            code,
            "    state->sp = sp;",
            "    state->sp = sp;\n    frame->saved_sp = sp;\n    frame->sf.cur_pc = pc;",
            "Win64 host cursor publication",
        )
        decls.append(decl_sig + ";")
        defs.append(sig + "\n" + code)
    (output_dir / "quickjs-win64-slow-host-declare.h").write_text(
        "\n".join(decls) + "\n", encoding="utf-8", newline="\n"
    )
    (output_dir / "quickjs-win64-slow-host.h").write_text(
        "\n\n".join(defs) + "\n", encoding="utf-8", newline="\n"
    )
