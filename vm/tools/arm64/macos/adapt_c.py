"""C/header ELF/GCC -> Mach-O/Apple-Clang adaptation for macOS ARM64."""

from pathlib import Path
import re
import shutil

from arm64.macos.tls_layout import (
    SHARED_TLS_MACOS_INC,
    VA_CACHE_STRUCT_DECL,
    render_tls_header,
    render_tls_source,
)
from common.macho.c_adapt import (
    ALIAS_DECL_RE,
    ATTR_BLOCK_RE,
    COMMON_HOT_INLINE_REWRITES,
    FAST_SLOW_OP_GUARD_RE,
    apply_inline_rewrites,
    expose_hidden_static_functions,
    map_c_section as _common_map_c_section,
    parse_alias_match,
    replace_exact,
    rewrite_attr_block,
    rewrite_includes,
    sha,
)

STANDALONE_C_SOURCES = (
    ("src/arm64/linux/interpreter-policy.c", "macos-arm64-interpreter-policy.c"),
    ("src/arm64/linux/scalar-policy.c", "macos-arm64-scalar-policy.c"),
)

FAST_SLOW_OP_APPLE_RE = re.compile(
    r"(#\s*elif\s+defined\(\s*__APPLE__\s*\)\s*\n"
    r"\s*#\s*define\s+QJS_FAST_SLOW_OP_ATTR\s*\\\s*\n"
    r'\s*__attribute__\(\s*(?:\\\s*\n\s*)?\(visibility\("hidden"\),\s*noinline,\s*section\()'
    r'"__TEXT,__qjs_text(?:,regular,pure_instructions)?"(\)\)\))',
    re.M,
)

CORE_ALIAS_TARGETS = (
    "js_function_apply",
    "js_function_call",
    "js_array_push",
    "js_math_imul",
    "js_math_min_max",
    "js_string_charCodeAt",
    "js_object_create",
    "js_reflect_apply",
)

# ARM64 macOS extends the common hot inline rewrites by isolating stack-buffer
# cold paths out of qjs_int_to_string_fast and qjs_number_to_string_int64_fast
# so hot Zero-SF/host-entry frames stay free of stack protector canaries.
ARM64_HOT_INLINE_REWRITES = tuple(
    (
        (
            "qjs_int_to_string_fast",
            "static inline JSValue qjs_int_to_string_fast(",
            "static __attribute__((noinline)) JSValue qjs_int_to_string_i32toa_slow(JSContext *ctx, int32_t v)\n"
            "{\n"
            "    char buf[16];\n"
            "    int len = (int)i32toa(buf, v);\n"
            "    return js_new_string8_len(ctx, buf, len);\n"
            "}\n"
            "static inline __attribute__((always_inline)) JSValue qjs_int_to_string_fast(",
        )
        if entry[0] == "qjs_int_to_string_fast"
        else entry[:3]
    )
    for entry in COMMON_HOT_INLINE_REWRITES
) + (
    (
        "qjs_int_to_string_fast_slow_call",
        "    char buf[16];\n"
        "    int len = (int)i32toa(buf, v);\n"
        "    return js_new_string8_len(ctx, buf, len);\n"
        "}\n"
        "\n"
        "static void qjs_runtime_drain_fast_pools(",
        "    return qjs_int_to_string_i32toa_slow(ctx, v);\n"
        "}\n"
        "\n"
        "static void qjs_runtime_drain_fast_pools(",
    ),
    (
        "qjs_number_to_string_int64_fast_noinline",
        "static JSValue qjs_number_to_string_int64_fast(",
        "static __attribute__((noinline)) JSValue qjs_number_to_string_int64_fast(",
    ),
)

VA_CACHE_LINUX_DECL = (
    "    static _Thread_local struct {\n"
    "        JSFunctionBytecode *caller;\n"
    "        JSContext *ctx;\n"
    "        JSShape *recv_shape;\n"
    "        JSObject *holder;\n"
    "        JSShape *holder_shape;\n"
    "        uint32_t method_slot;\n"
    "        JSAtom method_atom;\n"
    "        uint8_t proto_depth;\n"
    "        uint64_t epoch;\n"
    "        JSObject *function;\n"
    "        JSObject *apply;\n"
    "        JSFunctionBytecode *callee_b;\n"
    "    } va_cache[16];"
)


def map_c_section(name):
    return _common_map_c_section(
        name,
        pure_code_attrs=True,
        extra_rodata_prefixes=(".qjs.callback.abi",),
        target_label="Mach-O ARM64",
    )


def _rewrite_alias(match):
    typeof_sym, alias_name, target_sym = parse_alias_match(match)
    return (
        f'extern __typeof__({typeof_sym}) {alias_name} __attribute__((visibility("hidden")));\n'
        f'__asm__(".globl _{alias_name}\\n.private_extern _{alias_name}\\n'
        f'_{alias_name} = _{target_sym}\\n");'
    )


def adapt_c_text(
    text, *, is_core=False, is_arguments=False, is_fast_slow_ops=False, inline_counts=None
):
    text = ALIAS_DECL_RE.sub(_rewrite_alias, text)
    text = ATTR_BLOCK_RE.sub(
        lambda m: rewrite_attr_block(m, map_c_section, strip_tls_model=True), text
    )
    text = FAST_SLOW_OP_GUARD_RE.sub(r"\1defined(__ELF__) || defined(__APPLE__)\2", text)
    text, apple_opt_n = FAST_SLOW_OP_APPLE_RE.subn(
        r'\1"__TEXT,__qjs_opt,regular,pure_instructions"\2', text
    )
    if is_fast_slow_ops and apple_opt_n != 1:
        raise ValueError(
            f"Expected exactly 1 Apple QJS_FAST_SLOW_OP_ATTR rewrite in fast-slow-ops.inc, got {apple_opt_n}"
        )
    text = text.replace(
        "!defined(__aarch64__) || !defined(__linux__)",
        "!defined(__aarch64__) || (!defined(__linux__) && !defined(__APPLE__))",
    )
    text = text.replace(
        "defined(__linux__) && defined(__aarch64__)",
        "(defined(__linux__) || defined(__APPLE__)) && defined(__aarch64__)",
    )
    text = text.replace(
        "__atomic_load_n(&JS_FrameSlowDirectData.mode, __ATOMIC_RELAXED)",
        "atomic_load_explicit(&JS_FrameSlowDirectData.mode, memory_order_relaxed)",
    )
    text = text.replace("bigint_done:\n", "bigint_done:;\n")
    text = apply_inline_rewrites(text, ARM64_HOT_INLINE_REWRITES, inline_counts=inline_counts)
    if is_core:
        text = expose_hidden_static_functions(text, CORE_ALIAS_TARGETS, required=True)
    if is_arguments:
        old = "static FRAME_CODE bool js_frame_arguments_push("
        if text.count(old) == 1:
            text = text.replace(
                old,
                '__attribute__((used, noinline, visibility("hidden"))) FRAME_CODE bool js_frame_arguments_push(',
                1,
            )
    return text


def adapt_c_entry_fast(raw, *, inline_counts=None):
    """Adapt src/arm64/linux/interpreter-c-entry-fast.inc preserving all Zero-SF fast paths
    while threading the cached Darwin TLV shared anchor slot (zero _tlv_get_addr calls) and
    keeping JS_FrameMacosArm64Host* lean with zero stack canary overhead."""
    text = adapt_c_text(raw, inline_counts=inline_counts)
    replacements = (
        (
            "static inline void js_arm_c_publish(JSFrameRegisterState *state, JSAArch64CInvokeScope *scope,\n"
            "                                    JSValue *argv, int argc, int visible)",
            "static inline void js_arm_c_publish(JSFrameRegisterState *state, JSAArch64CInvokeScope *scope,\n"
            "                                    JSValue *argv, int argc, int visible,\n"
            "                                    JSFrameSharedAnchor **slot)",
            "js_arm_c_publish signature",
        ),
        (
            "    scope->slot = js_frame_shared_slot();",
            "    scope->slot = slot;",
            "js_arm_c_publish slot",
        ),
        (
            "static __attribute__((noinline, cold)) JSValue js_arm_generic_invoke_padded(\n"
            "    JSFrameRegisterState *state, JSValue *argv, int argc, bool method, unsigned formal)",
            "static __attribute__((noinline, cold)) JSValue js_arm_generic_invoke_padded(\n"
            "    JSFrameRegisterState *state, JSValue *argv, int argc, bool method, unsigned formal,\n"
            "    JSFrameSharedAnchor **slot)",
            "js_arm_generic_invoke_padded signature",
        ),
        (
            "    js_arm_c_publish(state, &scope, argv, argc, (int)formal);",
            "    js_arm_c_publish(state, &scope, argv, argc, (int)formal, slot);",
            "js_arm_generic_invoke_padded publish call",
        ),
        (
            "static inline __attribute__((always_inline)) JSValue\n"
            "js_arm_generic_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)",
            "static inline __attribute__((always_inline)) JSValue\n"
            "js_arm_generic_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method,\n"
            "                          JSFrameSharedAnchor **slot)",
            "js_arm_generic_invoke_inl signature",
        ),
        (
            "        return js_arm_generic_invoke_padded(state, argv, argc, method, formal);",
            "        return js_arm_generic_invoke_padded(state, argv, argc, method, formal, slot);",
            "js_arm_generic_invoke_inl padded call",
        ),
        (
            "    js_arm_c_publish(state, &scope, argv, argc, argc);\n"
            "    js_arm_c_observe(0, function->u.cfunc.cproto);",
            "    js_arm_c_publish(state, &scope, argv, argc, argc, slot);\n"
            "    js_arm_c_observe(0, function->u.cfunc.cproto);",
            "js_arm_generic_invoke_inl publish call",
        ),
        (
            "static inline __attribute__((always_inline)) JSValue\n"
            "js_arm_numeric_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)\n"
            "{\n"
            "    (void)method;\n"
            "    JSObject *function = JS_VALUE_GET_OBJ(argv[-1]);\n"
            "    JSRuntime *rt = state->rt;\n"
            "    unsigned control = atomic_load_explicit(&JS_LinuxNumericControl, memory_order_relaxed);\n"
            "    if (likely((control & 1) && !rt->dump_flags)) {\n"
            "        --state->frame->bytecode->realm->interrupt_counter;\n"
            "        double a = JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0])\n"
            "                                                           : JS_VALUE_GET_FLOAT64(argv[0]);\n"
            "        JSValue result;\n"
            "        if (function->u.cfunc.cproto == JS_CFUNC_f_f)\n"
            "            result = js_number(function->u.cfunc.c_function.f_f(a));\n"
            "        else {\n"
            "            double b = JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[1])\n"
            "                                                               : JS_VALUE_GET_FLOAT64(argv[1]);\n"
            "            result = js_number(function->u.cfunc.c_function.f_f_f(a, b));\n"
            "        }\n"
            "        state->exception_pending = false;\n"
            "        return result;\n"
            "    }\n"
            "    JSAArch64CInvokeScope scope;\n"
            "    JSValue result;\n"
            "    --state->frame->bytecode->realm->interrupt_counter;\n"
            "    js_arm_c_publish(state, &scope, argv, argc, argc);\n"
            "    js_arm_c_observe(control & 1 ? 1 : 2, function->u.cfunc.cproto);\n"
            "    if (control & 1) {\n"
            "        double a = JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0])\n"
            "                                                           : JS_VALUE_GET_FLOAT64(argv[0]);\n"
            "        if (function->u.cfunc.cproto == JS_CFUNC_f_f)\n"
            "            result = js_number(function->u.cfunc.c_function.f_f(a));\n"
            "        else {\n"
            "            double b = JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[1])\n"
            "                                                               : JS_VALUE_GET_FLOAT64(argv[1]);\n"
            "            result = js_number(function->u.cfunc.c_function.f_f_f(a, b));\n"
            "        }\n"
            "    } else\n"
            "        result = JS_LinuxNumericTrampoline(&scope.frame.sf);\n"
            "    return js_arm_c_restore(state, &scope, result);\n"
            "}",
            "static __attribute__((noinline, cold)) JSValue\n"
            "js_arm_numeric_invoke_slow(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                           unsigned control, JSFrameSharedAnchor **slot)\n"
            "{\n"
            "    JSObject *function = JS_VALUE_GET_OBJ(argv[-1]);\n"
            "    JSAArch64CInvokeScope scope;\n"
            "    JSValue result;\n"
            "    --state->frame->bytecode->realm->interrupt_counter;\n"
            "    js_arm_c_publish(state, &scope, argv, argc, argc, slot);\n"
            "    js_arm_c_observe(control & 1 ? 1 : 2, function->u.cfunc.cproto);\n"
            "    if (control & 1) {\n"
            "        double a = JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0])\n"
            "                                                           : JS_VALUE_GET_FLOAT64(argv[0]);\n"
            "        if (function->u.cfunc.cproto == JS_CFUNC_f_f)\n"
            "            result = js_number(function->u.cfunc.c_function.f_f(a));\n"
            "        else {\n"
            "            double b = JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[1])\n"
            "                                                               : JS_VALUE_GET_FLOAT64(argv[1]);\n"
            "            result = js_number(function->u.cfunc.c_function.f_f_f(a, b));\n"
            "        }\n"
            "    } else\n"
            "        result = JS_LinuxNumericTrampoline(&scope.frame.sf);\n"
            "    return js_arm_c_restore(state, &scope, result);\n"
            "}\n"
            "static inline __attribute__((always_inline)) JSValue\n"
            "js_arm_numeric_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method,\n"
            "                          JSFrameSharedAnchor **slot)\n"
            "{\n"
            "    (void)method;\n"
            "    JSObject *function = JS_VALUE_GET_OBJ(argv[-1]);\n"
            "    JSRuntime *rt = state->rt;\n"
            "    unsigned control = atomic_load_explicit(&JS_LinuxNumericControl, memory_order_relaxed);\n"
            "    if (likely((control & 1) && !rt->dump_flags)) {\n"
            "        --state->frame->bytecode->realm->interrupt_counter;\n"
            "        double a = JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[0])\n"
            "                                                           : JS_VALUE_GET_FLOAT64(argv[0]);\n"
            "        JSValue result;\n"
            "        if (function->u.cfunc.cproto == JS_CFUNC_f_f)\n"
            "            result = js_number(function->u.cfunc.c_function.f_f(a));\n"
            "        else {\n"
            "            double b = JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT ? JS_VALUE_GET_INT(argv[1])\n"
            "                                                               : JS_VALUE_GET_FLOAT64(argv[1]);\n"
            "            result = js_number(function->u.cfunc.c_function.f_f_f(a, b));\n"
            "        }\n"
            "        state->exception_pending = false;\n"
            "        return result;\n"
            "    }\n"
            "    return js_arm_numeric_invoke_slow(state, argv, argc, control, slot);\n"
            "}",
            "js_arm_numeric_invoke_inl split",
        ),
        (
            "static inline __attribute__((always_inline)) JSValue\n"
            "js_arm_builtin_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method)",
            "static ARM_C_ENTRY JSValue\n"
            "js_arm_builtin_invoke_inl(JSFrameRegisterState *state, JSValue *argv, int argc, bool method,\n"
            "                          JSFrameSharedAnchor **slot)",
            "js_arm_builtin_invoke_inl signature",
        ),
        (
            "    view->slot = js_frame_shared_slot();",
            "    view->slot = slot;",
            "js_arm_builtin_invoke_inl slot",
        ),
        (
            "static inline __attribute__((always_inline)) bool\n"
            "js_arm_zero_sf_builtin(JSFrameRegisterState *state, JSContext *ctx, JSRuntime *rt,",
            "static __attribute__((noinline, cold)) JSValue\n"
            "js_arm_int_to_string_radix_cold(JSContext *ctx, int32_t v, int base)\n"
            "{\n"
            "    char buf1[70];\n"
            "    int len = i64toa_radix(buf1, v, base);\n"
            "    return js_new_string8_len(ctx, buf1, len);\n"
            "}\n"
            "static ARM_C_ENTRY bool\n"
            "js_arm_zero_sf_builtin(JSFrameRegisterState *state, JSContext *ctx, JSRuntime *rt,",
            "js_arm_zero_sf_builtin radix cold helper",
        ),
        (
            "            if (argc == 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) {\n"
            "                JSFrame *frame = state->frame;\n"
            "                frame->sf.cur_sp = state->sp;\n"
            "                js_frame_begin_c(state);\n"
            "                JSValue res = js_string_concat(ctx, argv[-2], 1, vc(argv));",
            "            if ((argc == 1 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING) ||\n"
            "                (argc == 2 && JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING &&\n"
            "                 JS_VALUE_GET_TAG(argv[1]) == JS_TAG_STRING)) {\n"
            "                JSFrame *frame = state->frame;\n"
            "                frame->sf.cur_sp = state->sp;\n"
            "                js_frame_begin_c(state);\n"
            "                JSValue res = js_string_concat(ctx, argv[-2], argc, vc(argv));",
            "js_arm_zero_sf_builtin 1-or-2-arg string_concat",
        ),
        (
            "                            if (likely(base == 10)) {\n"
            "#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE\n"
            "                                res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(argv[-2]));\n"
            "#else\n"
            "                                char buf[16];\n"
            "                                int len = (int)i32toa(buf, JS_VALUE_GET_INT(argv[-2]));\n"
            "                                res = js_new_string8_len(ctx, buf, len);\n"
            "#endif\n"
            "                            } else {\n"
            "                                char buf1[70];\n"
            "                                int len = i64toa_radix(buf1, JS_VALUE_GET_INT(argv[-2]), base);\n"
            "                                res = js_new_string8_len(ctx, buf1, len);\n"
            "                            }",
            "                            if (likely(base == 10)) {\n"
            "#ifdef QJS_INT_TO_STRING_FAST_AVAILABLE\n"
            "                                res = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(argv[-2]));\n"
            "#else\n"
            "                                res = js_arm_int_to_string_radix_cold(\n"
            "                                    ctx, JS_VALUE_GET_INT(argv[-2]), 10);\n"
            "#endif\n"
            "                            } else {\n"
            "                                res = js_arm_int_to_string_radix_cold(\n"
            "                                    ctx, JS_VALUE_GET_INT(argv[-2]), base);\n"
            "                            }",
            "js_arm_zero_sf_builtin radix cold",
        ),
        (
            "static ARM_C_COLD bool js_arm_zero_sf_extra(JSFrameRegisterState *state, JSContext *ctx,\n"
            "                                            JSRuntime *rt, JSObject *fn, JSValue *argv, int argc,\n"
            "                                            bool method, unsigned proto, JSValue *out_res)",
            "static ARM_C_COLD bool js_arm_zero_sf_extra(JSFrameRegisterState *state, JSContext *ctx,\n"
            "                                            JSRuntime *rt, JSObject *fn, JSValue *argv, int argc,\n"
            "                                            bool method, unsigned proto, JSValue *out_res,\n"
            "                                            JSFrameSharedAnchor **slot)",
            "js_arm_zero_sf_extra signature",
        ),
        (
            "            *out_res = js_arm_generic_invoke_inl(state, argv, argc, method);",
            "            *out_res = js_arm_generic_invoke_inl(state, argv, argc, method, slot);",
            "js_arm_zero_sf_extra json decline call",
        ),
        (
            "                        JSFrameSharedAnchor **slot, anchor;\n"
            "                        unsigned char active;\n"
            "                        frame->saved_sp = state->sp;\n"
            "                        frame->sf.cur_sp = state->sp;\n"
            "                        js_frame_begin_c(state);\n"
            "                        slot = js_frame_shared_slot();",
            "                        JSFrameSharedAnchor anchor;\n"
            "                        unsigned char active;\n"
            "                        frame->saved_sp = state->sp;\n"
            "                        frame->sf.cur_sp = state->sp;\n"
            "                        js_frame_begin_c(state);",
            "js_arm_zero_sf_extra reflect.apply slot",
        ),
        (
            "static ARM_C_COLD bool js_arm_bound_fast(JSFrameRegisterState *state, JSContext *ctx, JSRuntime *rt,\n"
            "                                         JSObject *fn, JSValue *argv, int argc, JSValue *out_res)",
            "static ARM_C_COLD bool js_arm_bound_fast(JSFrameRegisterState *state, JSContext *ctx, JSRuntime *rt,\n"
            "                                         JSObject *fn, JSValue *argv, int argc, JSValue *out_res,\n"
            "                                         JSFrameSharedAnchor **slot)",
            "js_arm_bound_fast signature",
        ),
        (
            "                JSFrameSharedAnchor **slot, anchor;\n"
            "                unsigned char active;\n"
            "                frame->saved_sp = state->sp;\n"
            "                frame->sf.cur_sp = state->sp;\n"
            "                js_frame_begin_c(state);\n"
            "                slot = js_frame_shared_slot();",
            "                JSFrameSharedAnchor anchor;\n"
            "                unsigned char active;\n"
            "                frame->saved_sp = state->sp;\n"
            "                frame->sf.cur_sp = state->sp;\n"
            "                js_frame_begin_c(state);",
            "js_arm_bound_fast slot",
        ),
        (
            "    __attribute__((always_inline)) JSValue js_arm_c_invoke_inl(JSFrameRegisterState *state,\n"
            "                                                               JSValue *argv, int argc, bool method,\n"
            "                                                               bool class_route)",
            "    __attribute__((always_inline)) JSValue js_arm_c_invoke_inl(JSFrameRegisterState *state,\n"
            "                                                               JSValue *argv, int argc, bool method,\n"
            "                                                               bool class_route,\n"
            "                                                               JSFrameSharedAnchor **slot)",
            "js_arm_c_invoke_inl signature",
        ),
        (
            "            js_arm_bound_fast(state, caller, rt, function, argv, argc, &bound_res))",
            "            js_arm_bound_fast(state, caller, rt, function, argv, argc, &bound_res, slot))",
            "js_arm_c_invoke_inl bound call",
        ),
        (
            "    if (likely(proto == JS_CFUNC_generic || proto == JS_CFUNC_generic_magic)) {\n"
            "        JSValue fast_res;\n"
            "        if (js_arm_zero_sf_builtin(state, caller, rt, function, argv, argc, method, proto, control,\n"
            "                                   &fast_res) ||\n"
            "            js_arm_zero_sf_extra(state, caller, rt, function, argv, argc, method, proto, &fast_res))\n"
            "            return fast_res;",
            "    if (likely(proto == JS_CFUNC_generic || proto == JS_CFUNC_generic_magic)) {\n"
            "        if (likely(!rt->dump_flags && function->u.cfunc.realm == caller)) {\n"
            "            void *fp = (void *)function->u.cfunc.c_function.generic;\n"
            "            if (proto == JS_CFUNC_generic) {\n"
            "                if (fp == (void *)js_Date_now && arm_host_stack_ok(state, rt, 256)) {\n"
            "                    --caller->interrupt_counter;\n"
            "                    state->exception_pending = false;\n"
            "                    int64_t t = date_now();\n"
            "                    if (unlikely(t == (int32_t)t))\n"
            "                        return JS_MKVAL(JS_TAG_INT, (int32_t)t);\n"
            "                    return __JS_NewFloat64((double)t);\n"
            "                }\n"
            "                if (method && fp == (void *)js_regexp_exec && argc >= 1 &&\n"
            "                    JS_VALUE_GET_TAG(argv[-2]) == JS_TAG_OBJECT &&\n"
            "                    JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING && !rt->interrupt_handler &&\n"
            "                    caller->interrupt_counter > 2 && arm_host_stack_ok(state, rt, 4096)) {\n"
            "                    JSObject *ro = JS_VALUE_GET_OBJ(argv[-2]);\n"
            "                    if (likely(ro->class_id == JS_CLASS_REGEXP && !ro->is_exotic &&\n"
            "                               ro->shape->prop_count >= 1)) {\n"
            "                        JSShapeProperty *prs = get_shape_prop(ro->shape);\n"
            "                        if (likely(prs[0].atom == JS_ATOM_lastIndex &&\n"
            "                                   (prs[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==\n"
            "                                       JS_PROP_WRITABLE &&\n"
            "                                   JS_VALUE_GET_TAG(ro->prop[0].u.value) == JS_TAG_INT)) {\n"
            "                            JSFrame *frame = state->frame;\n"
            "                            frame->sf.cur_sp = state->sp;\n"
            "                            js_frame_begin_c(state);\n"
            "                            JSValue res = js_regexp_exec(caller, argv[-2], 1, vc(argv));\n"
            "                            if (!FRAME_CHECKPOINT(frame))\n"
            "                                frame->sf.cur_sp = NULL;\n"
            "                            js_frame_finish_c(state);\n"
            "                            --caller->interrupt_counter;\n"
            "                            state->exception_pending = JS_IsException(res);\n"
            "                            if (unlikely(state->exception_pending))\n"
            "                                state->result = res;\n"
            "                            return res;\n"
            "                        }\n"
            "                    }\n"
            "                }\n"
            "            } else if (fp == (void *)js_math_min_max && argc == 2 &&\n"
            "                       JS_VALUE_GET_TAG(argv[0]) == JS_TAG_INT &&\n"
            "                       JS_VALUE_GET_TAG(argv[1]) == JS_TAG_INT &&\n"
            "                       arm_host_stack_ok(state, rt, 256)) {\n"
            "                int32_t a = JS_VALUE_GET_INT(argv[0]);\n"
            "                int32_t b = JS_VALUE_GET_INT(argv[1]);\n"
            "                int32_t r = function->u.cfunc.magic ? (a > b ? a : b) : (a < b ? a : b);\n"
            "                --caller->interrupt_counter;\n"
            "                state->exception_pending = false;\n"
            "                return JS_MKVAL(JS_TAG_INT, r);\n"
            "            }\n"
            "            JSValue fast_res;\n"
            "            if (js_arm_zero_sf_builtin(state, caller, rt, function, argv, argc, method,\n"
            "                                       proto, control, &fast_res) ||\n"
            "                js_arm_zero_sf_extra(state, caller, rt, function, argv, argc, method, proto,\n"
            "                                     &fast_res, slot))\n"
            "                return fast_res;\n"
            "        }",
            "js_arm_c_invoke_inl zero-sf fast leaves & extra call",
        ),
        (
            "        if ((slice || number) && (control & 7) != 2)\n"
            "            return js_arm_builtin_invoke_inl(state, argv, argc, method);\n"
            "        return js_arm_generic_invoke_inl(state, argv, argc, method);",
            "        if ((slice || number) && (control & 7) != 2)\n"
            "            return js_arm_builtin_invoke_inl(state, argv, argc, method, slot);\n"
            "        return js_arm_generic_invoke_inl(state, argv, argc, method, slot);",
            "js_arm_c_invoke_inl generic/builtin calls",
        ),
        (
            "    return js_arm_numeric_invoke_inl(state, argv, argc, method);\noriginal:",
            "    return js_arm_numeric_invoke_inl(state, argv, argc, method, slot);\noriginal:",
            "js_arm_c_invoke_inl numeric call",
        ),
        (
            "ARM_C_ENTRY JSValue JS_FrameAArch64GenericInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                 int argc, bool method)\n"
            "{\n"
            "    return js_arm_generic_invoke_inl(state, argv, argc, method);\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64NumericInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                 int argc, bool method)\n"
            "{\n"
            "    return js_arm_numeric_invoke_inl(state, argv, argc, method);\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64BuiltinInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                 int argc, bool method)\n"
            "{\n"
            "    return js_arm_builtin_invoke_inl(state, argv, argc, method);\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64CInvoke(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                           bool method, bool class_route)\n"
            "{\n"
            "    return js_arm_c_invoke_inl(state, argv, argc, method, class_route);\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64HostDirectValue(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                   int argc, bool method)\n"
            "{\n"
            "    return js_arm_c_invoke_inl(state, argv, argc, method, false);\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64HostValue(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                             bool method)\n"
            "{\n"
            "    return js_arm_c_invoke_inl(state, argv, argc, method, true);\n"
            "}\n"
            "ARM_C_ENTRY int JS_FrameInterpHostDirectShared(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                               bool method)\n"
            "{\n"
            "    state->result = js_arm_c_invoke_inl(state, argv, argc, method, false);\n"
            "    return state->exception_pending;\n"
            "}\n"
            "ARM_C_ENTRY int JS_FrameInterpHostShared(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                         bool method)\n"
            "{\n"
            "    state->result = js_arm_c_invoke_inl(state, argv, argc, method, true);\n"
            "    return state->exception_pending;\n"
            "}\n"
            "#undef ARM_C_ENTRY",
            '#include "src/arm64/macos/fast-slow-host-tail.inc"\n'
            "ARM_C_ENTRY JSValue JS_FrameAArch64GenericInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                 int argc, bool method)\n"
            "{\n"
            "    return js_arm_generic_invoke_inl(state, argv, argc, method, js_frame_shared_slot());\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64NumericInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                 int argc, bool method)\n"
            "{\n"
            "    return js_arm_numeric_invoke_inl(state, argv, argc, method, js_frame_shared_slot());\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64BuiltinInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                 int argc, bool method)\n"
            "{\n"
            "    return js_arm_builtin_invoke_inl(state, argv, argc, method, js_frame_shared_slot());\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64CInvoke(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                           bool method, bool class_route)\n"
            "{\n"
            "    return js_arm_c_invoke_inl(state, argv, argc, method, class_route, js_frame_shared_slot());\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64HostDirectValue(JSFrameRegisterState *state, JSValue *argv,\n"
            "                                                   int argc, bool method)\n"
            "{\n"
            "    return js_arm_c_invoke_inl(state, argv, argc, method, false, js_frame_shared_slot());\n"
            "}\n"
            "ARM_C_ENTRY JSValue JS_FrameAArch64HostValue(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                             bool method)\n"
            "{\n"
            "    return js_arm_c_invoke_inl(state, argv, argc, method, true, js_frame_shared_slot());\n"
            "}\n"
            "ARM_C_ENTRY int JS_FrameInterpHostDirectShared(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                               bool method)\n"
            "{\n"
            "    state->result = js_arm_c_invoke_inl(state, argv, argc, method, false, js_frame_shared_slot());\n"
            "    return state->exception_pending;\n"
            "}\n"
            "ARM_C_ENTRY int JS_FrameInterpHostShared(JSFrameRegisterState *state, JSValue *argv, int argc,\n"
            "                                         bool method)\n"
            "{\n"
            "    state->result = js_arm_c_invoke_inl(state, argv, argc, method, true, js_frame_shared_slot());\n"
            "    return state->exception_pending;\n"
            "}\n"
            "#undef ARM_C_ENTRY",
            "c-entry exported wrappers",
        ),
    )
    for old, new, label in replacements:
        text = replace_exact(text, old, new, label)
    head_end = text.index("ARM_C_ENTRY JSValue JS_FrameAArch64GenericInvoke(")
    if "js_frame_shared_slot(" in text[:head_end]:
        raise ValueError(
            "Unexpected residual js_frame_shared_slot() call in hot macOS ARM64 C-entry"
        )
    return text


def _patch_fast_slow_ops(text):
    text = '#include "macos-arm64-tls-ic.h"\n' + text
    text = replace_exact(
        text,
        "QJS_FAST_SLOW_OP_ATTR int JS_FastGetPrivateField(JSFrameRegisterState *state)\n"
        "{\n"
        "    uint8_t *pc = state->pc;\n"
        "    JSValue *sp = state->sp;\n"
        "    JSFrame *frame = state->frame;\n"
        "    JSContext *ctx = frame->bytecode->realm;\n"
        "    JSValue obj = sp[-2];\n"
        "    JSValue name = sp[-1];\n"
        "    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {\n"
        "        JSObject *p = JS_VALUE_GET_OBJ(obj);\n"
        "        JSAtom prop = js_symbol_to_atom(ctx, name);\n"
        "        JSValue val;\n"
        "        if (likely(qjs_priv_field_get_fast(ctx, p, prop, &val))) {",
        "QJS_FAST_SLOW_OP_ATTR int JS_FastGetPrivateField(JSFrameRegisterState *state, void *tls_base)\n"
        "{\n"
        "    uint8_t *pc = state->pc;\n"
        "    JSValue *sp = state->sp;\n"
        "    JSFrame *frame = state->frame;\n"
        "    JSContext *ctx = frame->bytecode->realm;\n"
        "    JSValue obj = sp[-2];\n"
        "    JSValue name = sp[-1];\n"
        "    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(name) == JS_TAG_SYMBOL)) {\n"
        "        JSObject *p = JS_VALUE_GET_OBJ(obj);\n"
        "        JSAtom prop = js_symbol_to_atom(ctx, name);\n"
        "        JSValue val;\n"
        "        if (likely(qjs_priv_field_get_fast_tls(\n"
        "                ctx, p, prop, &val,\n"
        "                QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_PRIV_FIELD_CACHE,\n"
        "                                  PrivFieldSlotCache)))) {",
        "JS_FastGetPrivateField tls_base",
    )
    text = replace_exact(
        text,
        "QJS_FAST_SLOW_OP_ATTR int JS_FastPutPrivateField(JSFrameRegisterState *state)\n",
        "QJS_FAST_SLOW_OP_ATTR int JS_FastPutPrivateField(JSFrameRegisterState *state, void *tls_base)\n",
        "JS_FastPutPrivateField sig",
    )
    return replace_exact(
        text,
        "        PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];",
        "        PrivFieldSlotCache *e =\n"
        "            &QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_PRIV_FIELD_CACHE,\n"
        "                               PrivFieldSlotCache)[idx];",
        "JS_FastPutPrivateField cache",
    )


def _patch_framework_fastpaths(text):
    text = replace_exact(
        text,
        "typedef struct PrivFieldSlotCache {",
        "typedef struct __attribute__((__may_alias__)) PrivFieldSlotCache {",
        "PrivFieldSlotCache may_alias struct",
    )
    text = replace_exact(
        text,
        "typedef struct {\n"
        "    JSContext *ctx;\n"
        "    uint64_t tag_bits;\n"
        "    const void *ptr;\n"
        "} QJSJsonDeclineToken;",
        "typedef struct __attribute__((__may_alias__)) {\n"
        "    JSContext *ctx;\n"
        "    uint64_t tag_bits;\n"
        "    const void *ptr;\n"
        "} QJSJsonDeclineToken;",
        "QJSJsonDeclineToken may_alias struct",
    )
    text = replace_exact(
        text,
        "QJS_FAST_TLS_ARRAY(PrivFieldSlotCache, js_priv_field_cache, 256, 6144)\n\n"
        "static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out)\n"
        "{\n"
        "    JSRuntime *rt = ctx->rt;\n"
        "    JSShape *sh = p->shape;\n"
        "    uint32_t idx =\n"
        "        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);\n"
        "    PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];",
        '#include "macos-arm64-tls-ic.h"\n'
        "QJS_MACOS_TLS_ASSERT_SLOT(PrivFieldSlotCache, 256, QJS_MACOS_TLS_SIZE_PRIV_FIELD_CACHE,\n"
        '                          QJS_MACOS_TLS_ALIGN_PRIV_FIELD_CACHE, "macOS ARM64 priv_field_cache layout");\n'
        "static inline PrivFieldSlotCache *js_priv_field_cache_tls_ptr(void)\n"
        "{\n"
        "    return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_PRIV_FIELD_CACHE,\n"
        "                                    PrivFieldSlotCache);\n"
        "}\n\n"
        "static inline __attribute__((always_inline)) bool\n"
        "qjs_priv_field_get_fast_tls(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out,\n"
        "                            PrivFieldSlotCache *cache)\n"
        "{\n"
        "    JSRuntime *rt = ctx->rt;\n"
        "    JSShape *sh = p->shape;\n"
        "    uint32_t idx =\n"
        "        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);\n"
        "    PrivFieldSlotCache *e = &cache[idx];",
        "framework-fastpaths priv_field_cache header",
    )
    text = replace_exact(
        text,
        "        *out = js_dup(pr->u.value);\n        return true;\n    }\n    return false;\n}\n",
        "        *out = js_dup(pr->u.value);\n"
        "        return true;\n"
        "    }\n"
        "    return false;\n"
        "}\n\n"
        "static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out)\n"
        "{\n"
        "    return qjs_priv_field_get_fast_tls(ctx, p, prop, out, js_priv_field_cache_tls_ptr());\n"
        "}\n",
        "framework-fastpaths priv_field_get_fast wrapper",
    )
    return replace_exact(
        text,
        "QJS_FAST_TLS_ARRAY(QJSJsonDeclineToken, qjs_json_decline_tok, 1, 24)",
        "QJS_MACOS_TLS_ASSERT_SLOT(QJSJsonDeclineToken, 1, QJS_MACOS_TLS_SIZE_JSON_DECLINE_TOK,\n"
        '                          QJS_MACOS_TLS_ALIGN_JSON_DECLINE_TOK, "macOS ARM64 json_decline_tok layout");\n'
        "static inline QJSJsonDeclineToken *qjs_json_decline_tok_tls_ptr(void)\n"
        "{\n"
        "    return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_JSON_DECLINE_TOK,\n"
        "                                    QJSJsonDeclineToken);\n"
        "}",
        "framework-fastpaths json_decline_tok unified TLS",
    )


def _patch_string_key_lookup(text):
    text = replace_exact(
        text,
        "typedef struct StrKeySlotCache {",
        "typedef struct __attribute__((__may_alias__)) StrKeySlotCache {",
        "StrKeySlotCache may_alias struct",
    )
    text = replace_exact(
        text,
        "typedef struct StrAtomCache {",
        "typedef struct __attribute__((__may_alias__)) StrAtomCache {",
        "StrAtomCache may_alias struct",
    )
    return replace_exact(
        text,
        "QJS_FAST_TLS_ARRAY(StrKeySlotCache, js_str_key_cache, 256, 8192)\n"
        "QJS_FAST_TLS_ARRAY(StrAtomCache, js_str_atom_cache, 256, 6144)",
        '#include "macos-arm64-tls-ic.h"\n'
        "QJS_MACOS_TLS_ASSERT_SLOT(StrKeySlotCache, 256, QJS_MACOS_TLS_SIZE_STR_KEY_CACHE,\n"
        '                          QJS_MACOS_TLS_ALIGN_STR_KEY_CACHE, "macOS ARM64 str_key_cache layout");\n'
        "QJS_MACOS_TLS_ASSERT_SLOT(StrAtomCache, 256, QJS_MACOS_TLS_SIZE_STR_ATOM_CACHE,\n"
        '                          QJS_MACOS_TLS_ALIGN_STR_ATOM_CACHE, "macOS ARM64 str_atom_cache layout");\n'
        "static inline StrKeySlotCache *js_str_key_cache_tls_ptr(void)\n"
        "{\n"
        "    return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_STR_KEY_CACHE,\n"
        "                                    StrKeySlotCache);\n"
        "}\n"
        "static inline StrAtomCache *js_str_atom_cache_tls_ptr(void)\n"
        "{\n"
        "    return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_STR_ATOM_CACHE,\n"
        "                                    StrAtomCache);\n"
        "}",
        "string-key-lookup unified TLS",
    )


def _patch_constructors(text):
    signature = "static FRAME_CODE int js_linux_iterator_for_of_start_body("
    old_call = "if (js_for_of_start(ctx, sp, false))"
    if text.count(signature) == 1 and text.count(old_call) == 1:
        return text.replace(
            signature,
            '#include "src/arm64/macos/array-iterator-start.inc"\n' + signature,
            1,
        ).replace(old_call, "if (js_macos_arm64_for_of_start(ctx, sp))", 1)
    if signature in text or old_call in text:
        raise ValueError("Unexpected AArch64 iterator-start body in the Mach-O adapter")
    return text


def _patch_regexp_header(text):
    text = replace_exact(
        text,
        "typedef struct js_linux_regexp_empty_proto_cache {",
        "typedef struct __attribute__((__may_alias__)) js_linux_regexp_empty_proto_cache {",
        "js_linux_regexp_empty_proto_cache may_alias struct",
    )
    return replace_exact(
        text,
        "QJS_FAST_TLS_VAR(js_linux_regexp_empty_proto_cache_t, js_linux_regexp_empty_cache, 96)",
        '#include "macos-arm64-tls-ic.h"\n'
        "QJS_MACOS_TLS_ASSERT_SLOT(js_linux_regexp_empty_proto_cache_t, 1,\n"
        "                          QJS_MACOS_TLS_SIZE_LINUX_RE_EMPTY_CACHE,\n"
        "                          QJS_MACOS_TLS_ALIGN_LINUX_RE_EMPTY_CACHE,\n"
        '                          "macOS ARM64 linux_re_empty_cache layout");\n'
        "static inline js_linux_regexp_empty_proto_cache_t *js_linux_regexp_empty_cache_tls_ptr(void)\n"
        "{\n"
        "    return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_LINUX_RE_EMPTY_CACHE,\n"
        "                                    js_linux_regexp_empty_proto_cache_t);\n"
        "}",
        "quickjs-linux-regexp.h unified TLS",
    )


def _patch_regexp_replace_empty(text):
    return replace_exact(
        text,
        "typedef struct js_regexp_empty_proto_cache {",
        "typedef struct __attribute__((__may_alias__)) js_regexp_empty_proto_cache {",
        "js_regexp_empty_proto_cache may_alias struct",
    )


def _patch_virtual_arguments(text, *, is_c_unit):
    text = '#include "macos-arm64-tls-ic.h"\n' + text
    if is_c_unit:
        text = replace_exact(
            text,
            "static FRAME_CODE int js_linux_virtual_arguments_step(JSFrameRegisterState *state)",
            "static FRAME_CODE int js_linux_virtual_arguments_step(JSFrameRegisterState *state, void *tls_base)",
            "virtual-arguments step sig",
        )
        text = replace_exact(
            text,
            VA_CACHE_LINUX_DECL,
            VA_CACHE_STRUCT_DECL
            + "\n    QJSMacosArm64VaCache *va_cache =\n"
            + "        QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_VA_CACHE, QJSMacosArm64VaCache);",
            "virtual-arguments va_cache unified TLS",
        )
        return replace_exact(
            text,
            "int JS_LinuxVirtualArgumentsStep(JSFrameRegisterState *state)\n"
            "{\n"
            "    return js_linux_virtual_arguments_step(state);\n"
            "}",
            "int JS_LinuxVirtualArgumentsStep(JSFrameRegisterState *state)\n"
            "{\n"
            "    return js_linux_virtual_arguments_step(state, qjs_macos_arm64_get_fast_vm_tls());\n"
            "}\n"
            '__attribute__((visibility("hidden"))) FRAME_CODE\n'
            "int JS_MacosArm64VirtualArgumentsStep(JSFrameRegisterState *state, void *tls_base)\n"
            "{\n"
            "    return js_linux_virtual_arguments_step(state, tls_base);\n"
            "}",
            "JS_MacosArm64VirtualArgumentsStep wrapper",
        )
    return replace_exact(
        text,
        VA_CACHE_LINUX_DECL,
        VA_CACHE_STRUCT_DECL
        + "\n    QJSMacosArm64VaCache *va_cache =\n"
        + "        QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_VA_CACHE, QJSMacosArm64VaCache);",
        "quickjs-linux-arguments.h va_cache unified TLS",
    )


def _patch_default_string_sort(text):
    start_marker = "typedef struct JSDefaultStringSortTask {"
    end_marker = "\nLINUX_ARRAY_CODE void JS_ArrayDefaultStringSortDispatch("
    s = text.find(start_marker)
    e = text.find(end_marker)
    if s < 0 or e < 0 or e <= s:
        raise ValueError("Expected default-string-sort block in quickjs-linux-arrays.h")
    return text[:s] + '#include "src/arm64/macos/default-string-sort.inc"\n\n' + text[e:]


def _patch_builtin_header(text):
    old_num_int = (
        "    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {\n"
        "        char buf[70];\n"
        "        int len = i64toa_radix(buf, JS_VALUE_GET_INT(val), 10);\n"
        "        *out = js_new_string8_len(ctx, buf, len);\n"
        "        return;\n"
        "    }"
    )
    if text.count(old_num_int) == 1:
        return text.replace(
            old_num_int,
            "    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {\n"
            "        *out = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(val));\n"
            "        return;\n"
            "    }",
            1,
        )
    return text


def _patch_core(text):
    text = replace_exact(
        text,
        '#include "quickjs-portable-js_regexp_Symbol_replace.h"',
        '#include "macos-arm64-tls-ic.h"\n'
        "#define QJS_FAST_TLS_VAR(type, name, bytes) \\\n"
        "    QJS_MACOS_TLS_ASSERT_SLOT(type, 1, QJS_MACOS_TLS_SIZE_REGEXP_EMPTY_CACHE, \\\n"
        '                              QJS_MACOS_TLS_ALIGN_REGEXP_EMPTY_CACHE, "macOS ARM64 regexp_empty_cache layout"); \\\n'
        "    static inline type *name##_tls_ptr(void) { \\\n"
        "        return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_REGEXP_EMPTY_CACHE, type); \\\n"
        "    }\n"
        '#include "quickjs-portable-js_regexp_Symbol_replace.h"\n'
        "#undef QJS_FAST_TLS_VAR",
        "quickjs-aarch64.c portable regexp_empty_cache unified TLS",
    )
    old_dtoa = (
        "if (likely(radix == 10 && n_digits == 0 && flags == JS_DTOA_FORMAT_FREE)) "
        "{ len = qjs_dtoa_fast_free10(static_buf, d); return js_new_string8_len(ctx, static_buf, len); }"
    )
    text = replace_exact(
        text,
        old_dtoa,
        old_dtoa
        + "\n    if (likely(radix == 10)) { len = qjs_dtoa_fast_fixed10(static_buf, d, n_digits, flags); "
        + "if (likely(len >= 0)) return js_new_string8_len(ctx, static_buf, len); }",
        "js_dtoa2 fast hook in quickjs-aarch64.c",
    )
    old_concat = (
        "    d = strv(q);\n"
        "    n = p->len << is_wide_char;\n"
        "    memcpy(d, strv(p), n);\n"
        "    d += n;\n"
        "    for (i = 0; i < argc; i++) {\n"
        "        p = JS_VALUE_GET_STRING(argv[i]);\n"
        "        n = p->len << is_wide_char;\n"
        "        memcpy(d, strv(p), n);\n"
        "        d += n;\n"
        "    }"
    )
    text = replace_exact(
        text,
        old_concat,
        '#include "src/arm64/macos/string-concat-fast.inc"',
        "js_string_concat copy loop in quickjs-aarch64.c",
    )
    old_free_str = (
        "        case JS_STRING_KIND_INDIRECT:\n"
        "            js_free_rt(rt, strv(str));\n"
        "            break;\n"
        "        }\n"
        "        js_free_rt(rt, str);"
    )
    return replace_exact(
        text,
        old_free_str,
        "        case JS_STRING_KIND_INDIRECT:\n"
        "            js_free_rt(rt, strv(str));\n"
        "            break;\n"
        "        }\n"
        '#include "src/arm64/macos/free-string-arena-fast.inc"',
        "js_free_string0 tail in quickjs-aarch64.c",
    )


def _patch_literals_header(text):
    text = '#include "macos-arm64-tls-ic.h"\n' + text
    for old_s, new_s, label in (
        (
            "typedef struct FastCtorMeta {",
            "typedef struct __attribute__((__may_alias__)) FastCtorMeta {",
            "FastCtorMeta may_alias struct",
        ),
        (
            "typedef struct {\n"
            "    JSObject *ctor;\n"
            "    JSShape *ctor_shape;\n"
            "    uint64_t epoch;\n"
            "    JSContext *ctx;\n"
            "    JSObject *holder;\n"
            "    JSShape *holder_shape;\n"
            "    JSObject *method;\n"
            "    uint16_t ctor_prop_count;\n"
            "    uint16_t holder_prop_count;\n"
            "    uint16_t has_inst_slot;\n"
            "    uint8_t proto_slot;\n"
            "    uint8_t holder_depth;\n"
            "} FastInstOfEntry;",
            "typedef struct __attribute__((__may_alias__)) {\n"
            "    JSObject *ctor;\n"
            "    JSShape *ctor_shape;\n"
            "    uint64_t epoch;\n"
            "    JSContext *ctx;\n"
            "    JSObject *holder;\n"
            "    JSShape *holder_shape;\n"
            "    JSObject *method;\n"
            "    uint16_t ctor_prop_count;\n"
            "    uint16_t holder_prop_count;\n"
            "    uint16_t has_inst_slot;\n"
            "    uint8_t proto_slot;\n"
            "    uint8_t holder_depth;\n"
            "} FastInstOfEntry;",
            "FastInstOfEntry may_alias struct",
        ),
        (
            "typedef struct FastGetFieldCache {",
            "typedef struct __attribute__((__may_alias__)) FastGetFieldCache {",
            "FastGetFieldCache may_alias struct",
        ),
        (
            "typedef struct {\n"
            "    JSContext *ctx;\n"
            "    uint64_t epoch;\n"
            "    JSFunctionBytecode *b;\n"
            "    uint64_t bc_head;\n"
            "    uint64_t bc_tail;\n"
            "    int bc_len;\n"
            "    uint8_t kind;\n"
            "    uint8_t op_extra;\n"
            "    uint8_t glob1_which;\n"
            "    uint8_t glob2_which;\n"
            "    JSAtom a0, a1, a2, a3, a4;\n"
            "    JSShape *sh0, *sh0_alt, *sh1, *sh2, *sh_g1, *sh_g1_alt, *sh_g2, *sh_g2_alt;\n"
            "    uint32_t slot0, slot0_alt, slot1, slot2, slot2_alt, slot3, slot3_alt, slot_g1, slot_g2;\n"
            "} CLCacheEntry;",
            "typedef struct __attribute__((__may_alias__)) {\n"
            "    JSContext *ctx;\n"
            "    uint64_t epoch;\n"
            "    JSFunctionBytecode *b;\n"
            "    uint64_t bc_head;\n"
            "    uint64_t bc_tail;\n"
            "    int bc_len;\n"
            "    uint8_t kind;\n"
            "    uint8_t op_extra;\n"
            "    uint8_t glob1_which;\n"
            "    uint8_t glob2_which;\n"
            "    JSAtom a0, a1, a2, a3, a4;\n"
            "    JSShape *sh0, *sh0_alt, *sh1, *sh2, *sh_g1, *sh_g1_alt, *sh_g2, *sh_g2_alt;\n"
            "    uint32_t slot0, slot0_alt, slot1, slot2, slot2_alt, slot3, slot3_alt, slot_g1, slot_g2;\n"
            "} CLCacheEntry;",
            "CLCacheEntry may_alias struct",
        ),
        (
            "static _Thread_local FastCtorMeta fast_ctor_cache[256];",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "static _Thread_local FastCtorMeta fast_ctor_cache[256];\n"
            "#else\n"
            "QJS_MACOS_TLS_ASSERT_SLOT(FastCtorMeta, 256, QJS_MACOS_TLS_SIZE_FAST_CTOR_CACHE,\n"
            '                          QJS_MACOS_TLS_ALIGN_FAST_CTOR_CACHE, "macOS ARM64 fast_ctor_cache layout");\n'
            "#endif",
            "fast_ctor_cache decl",
        ),
        (
            "static inline int js_fast_construct_try_impl(JSFrameRegisterState *state)",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "static inline __attribute__((always_inline)) int js_fast_construct_try_impl(JSFrameRegisterState *state)\n"
            "#else\n"
            "static inline __attribute__((always_inline)) int js_fast_construct_try_impl(JSFrameRegisterState *state, void *tls_base)\n"
            "#endif",
            "js_fast_construct_try_impl sig",
        ),
        (
            "FastCtorMeta *m = &fast_ctor_cache[slot];",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "    FastCtorMeta *m = &fast_ctor_cache[slot];\n"
            "#else\n"
            "    FastCtorMeta *m = &QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_FAST_CTOR_CACHE, FastCtorMeta)[slot];\n"
            "#endif",
            "fast_ctor_cache use",
        ),
        (
            "               noinline)) int JS_FastConstructCall(JSFrameRegisterState *state)\n"
            "{\n"
            "    return js_fast_construct_try_impl(state);\n"
            "}",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "               noinline)) int JS_FastConstructCall(JSFrameRegisterState *state)\n"
            "{\n"
            "    return js_fast_construct_try_impl(state);\n"
            "}\n"
            "#else\n"
            "               noinline)) int JS_FastConstructCall(JSFrameRegisterState *state, void *tls_base)\n"
            "{\n"
            "    return js_fast_construct_try_impl(state, tls_base);\n"
            "}\n"
            "#endif",
            "JS_FastConstructCall sig",
        ),
        (
            "static inline int js_fast_instanceof_impl(JSContext *ctx, JSRuntime *rt, JSValue *sp)",
            "QJS_MACOS_TLS_ASSERT_SLOT(FastInstOfEntry, 64, QJS_MACOS_TLS_SIZE_FAST_INSTOF_CACHE,\n"
            '                          QJS_MACOS_TLS_ALIGN_FAST_INSTOF_CACHE, "macOS ARM64 fast_instof_cache layout");\n'
            "static inline int js_fast_instanceof_impl(JSContext *ctx, JSRuntime *rt, JSValue *sp, FastInstOfEntry *instof_cache)",
            "js_fast_instanceof_impl sig",
        ),
        (
            "&fast_instof_cache_tls_ptr()[",
            "&instof_cache[",
            "fast_instof_cache use",
        ),
        (
            "               noinline)) int JS_FastInstanceOf(JSFrameRegisterState *state, JSValue *sp)\n"
            "{\n"
            "    return js_fast_instanceof_impl(state->frame->bytecode->realm, state->rt, sp);\n"
            "}",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "               noinline)) int JS_FastInstanceOf(JSFrameRegisterState *state, JSValue *sp)\n"
            "{\n"
            "    return js_fast_instanceof_impl(state->frame->bytecode->realm, state->rt, sp, fast_instof_cache_tls_ptr());\n"
            "}\n"
            "#else\n"
            "               noinline)) int JS_FastInstanceOf(JSFrameRegisterState *state, JSValue *sp, void *tls_base)\n"
            "{\n"
            "    return js_fast_instanceof_impl(\n"
            "        state->frame->bytecode->realm, state->rt, sp,\n"
            "        QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_FAST_INSTOF_CACHE, FastInstOfEntry));\n"
            "}\n"
            "#endif",
            "JS_FastInstanceOf sig",
        ),
        (
            "return js_fast_instanceof_impl(ctx, ctx->rt, sp);",
            "return js_fast_instanceof_impl(ctx, ctx->rt, sp, fast_instof_cache_tls_ptr());",
            "JS_FastInstanceOfContext call",
        ),
        (
            "static _Thread_local FastGetFieldCache fg_cache[32];",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "static _Thread_local FastGetFieldCache fg_cache[32];\n"
            "#else\n"
            "QJS_MACOS_TLS_ASSERT_SLOT(FastGetFieldCache, 32, QJS_MACOS_TLS_SIZE_FG_CACHE,\n"
            '                          QJS_MACOS_TLS_ALIGN_FG_CACHE, "macOS ARM64 fg_cache layout");\n'
            "#endif",
            "fg_cache decl",
        ),
        (
            "JS_FastGetField(JSFrameRegisterState *state)",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "JS_FastGetField(JSFrameRegisterState *state)\n"
            "#else\n"
            "JS_FastGetField(JSFrameRegisterState *state, void *tls_base)\n"
            "#endif",
            "JS_FastGetField sig",
        ),
        (
            "FastGetFieldCache *e = &fg_cache[slot];",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "    FastGetFieldCache *e = &fg_cache[slot];\n"
            "#else\n"
            "    FastGetFieldCache *e = &QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_FG_CACHE, FastGetFieldCache)[slot];\n"
            "#endif",
            "fg_cache use",
        ),
        (
            "static _Thread_local CLCacheEntry cl_cache[64];",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "static _Thread_local CLCacheEntry cl_cache[64];\n"
            "#else\n"
            "QJS_MACOS_TLS_ASSERT_SLOT(CLCacheEntry, 64, QJS_MACOS_TLS_SIZE_CL_CACHE,\n"
            '                          QJS_MACOS_TLS_ALIGN_CL_CACHE, "macOS ARM64 cl_cache layout");\n'
            "#endif",
            "cl_cache decl",
        ),
        (
            "JS_FastCompoundLeaf(JSFrameRegisterState *state, JSFunctionBytecode *b, JSValue *argv, int argc,\n"
            "                    uint32_t call_flags, JSValue *out_res)",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "JS_FastCompoundLeaf(JSFrameRegisterState *state, JSFunctionBytecode *b, JSValue *argv, int argc,\n"
            "                    uint32_t call_flags, JSValue *out_res)\n"
            "#else\n"
            "JS_FastCompoundLeaf(JSFrameRegisterState *state, JSFunctionBytecode *b, JSValue *argv, int argc,\n"
            "                    uint32_t call_flags, JSValue *out_res, void *tls_base)\n"
            "#endif",
            "JS_FastCompoundLeaf sig",
        ),
        (
            "CLCacheEntry *e = &cl_cache[((uintptr_t)b >> 4) & 63u];",
            "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
            "    CLCacheEntry *e = &cl_cache[((uintptr_t)b >> 4) & 63u];\n"
            "#else\n"
            "    CLCacheEntry *e = &QJS_MACOS_TLS_PTR(tls_base, QJS_MACOS_TLS_OFF_CL_CACHE, CLCacheEntry)[((uintptr_t)b >> 4) & 63u];\n"
            "#endif",
            "cl_cache use",
        ),
    ):
        text = replace_exact(text, old_s, new_s, label + " in quickjs-linux-literals.h")
    return text


OUTPUT_FILE_PATCHERS = {
    "interpreter-aarch64-constructors.h": _patch_constructors,
    "quickjs-linux-regexp.h": _patch_regexp_header,
    "quickjs-linux-virtual-arguments.c": lambda t: _patch_virtual_arguments(t, is_c_unit=True),
    "quickjs-linux-arguments.h": lambda t: _patch_virtual_arguments(t, is_c_unit=False),
    "quickjs-linux-arrays.h": _patch_default_string_sort,
    "quickjs-linux-builtin.h": _patch_builtin_header,
    "quickjs-aarch64.c": _patch_core,
    "quickjs-linux-literals.h": _patch_literals_header,
}


def adapt_c_tree(source, output):
    """Adapt generated C/H files and transitively copy+adapt included ELF .inc/.h files."""
    inc_root = output / "macos-inc"
    if inc_root.exists():
        shutil.rmtree(inc_root)
    inc_root.mkdir(parents=True, exist_ok=True)
    adapted_inc = {}
    adapted_inc_hashes = {}
    inline_counts = {}

    def adapt_included_rel(rel_path):
        if rel_path in adapted_inc:
            return adapted_inc[rel_path]
        src_path = source / rel_path
        if not src_path.is_file():
            return None
        raw = src_path.read_text(encoding="utf-8")
        adapted_inc[rel_path] = None
        if rel_path == "src/common/linux/interpreter-linux-shared-tls.inc":
            transformed = SHARED_TLS_MACOS_INC
        elif rel_path == "src/arm64/linux/interpreter-c-entry-fast.inc":
            transformed = adapt_c_entry_fast(raw, inline_counts=inline_counts)
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        elif rel_path == "src/common/kernel/fast-slow-ops.inc":
            transformed = _patch_fast_slow_ops(
                adapt_c_text(raw, is_fast_slow_ops=True, inline_counts=inline_counts)
            )
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        elif rel_path == "src/common/internal/framework-fastpaths.inc":
            transformed = _patch_framework_fastpaths(adapt_c_text(raw, inline_counts=inline_counts))
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        elif rel_path == "src/common/property/string-key-lookup.inc":
            transformed = _patch_string_key_lookup(adapt_c_text(raw, inline_counts=inline_counts))
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        elif rel_path == "src/common/regexp/replace-empty.inc":
            transformed = _patch_regexp_replace_empty(
                adapt_c_text(raw, inline_counts=inline_counts)
            )
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        elif rel_path == "src/common/value/dtoa-fast.inc":
            transformed = (
                adapt_c_text(raw, inline_counts=inline_counts)
                + '\n#include "src/arm64/macos/dtoa-fixed10.inc"\n'
            )
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        else:
            transformed = adapt_c_text(raw, inline_counts=inline_counts)
            transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        if transformed == raw:
            return None
        out_rel = "macos-inc/" + rel_path
        adapted_inc[rel_path] = out_rel
        dest = output / out_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(transformed, encoding="utf-8")
        adapted_inc_hashes[out_rel] = sha(dest)
        return out_rel

    adapted_files = {}
    for path in sorted(output.iterdir()):
        if not path.is_file() or path.suffix not in (".c", ".h"):
            continue
        if path.name.endswith("-probe.c") or path.name == "macos-probe-compat.inc":
            continue
        raw = path.read_text(encoding="utf-8")
        new_text = adapt_c_text(
            raw,
            is_core=(path.name == "quickjs-aarch64.c"),
            is_arguments=(path.name == "quickjs-linux-arguments.h"),
            inline_counts=inline_counts,
        )
        patcher = OUTPUT_FILE_PATCHERS.get(path.name)
        if patcher is not None:
            new_text = patcher(new_text)
        new_text = rewrite_includes(new_text, None, source, adapt_included_rel)
        if new_text != raw:
            path.write_text(new_text, encoding="utf-8")
        adapted_files[path.name] = sha(path)

    for src_rel, dst_name in STANDALONE_C_SOURCES:
        raw = (source / src_rel).read_text(encoding="utf-8")
        new_text = rewrite_includes(
            adapt_c_text(raw, inline_counts=inline_counts),
            (source / src_rel).parent,
            source,
            adapt_included_rel,
        )
        dst = output / dst_name
        dst.write_text(new_text, encoding="utf-8")
        adapted_files[dst_name] = sha(dst)

    for filename, content in (
        ("macos-arm64-tls-ic.h", render_tls_header()),
        ("macos-arm64-tls-ic.c", render_tls_source()),
    ):
        dst = output / filename
        dst.write_text(content, encoding="utf-8")
        adapted_files[filename] = sha(dst)

    return (
        adapted_files,
        sorted(k for k, v in adapted_inc.items() if v is not None),
        dict(sorted(adapted_inc_hashes.items())),
        inline_counts,
    )
