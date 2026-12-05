"""Deterministic ELF/GCC -> Mach-O/Apple-Clang adapter for ARM64 VM sources."""

import hashlib
import json
from pathlib import Path
import re
import shutil

ASM_SECTION_MAP = {
    ".text": "__TEXT,__qjs_vm,regular,pure_instructions",
    ".rodata.qjs_aarch64_dispatch": "__TEXT,__qjs_vm,regular,pure_instructions",
    ".text.qjs_cvm_fast": "__TEXT,__qjs_cvm,regular,pure_instructions",
    ".data.rel.ro.local.qjs_cvm_fast": "__DATA_CONST,__const",
    ".rodata.qjs_cvm_fast": "__TEXT,__const",
    ".rodata.str1.1": "__TEXT,__const",
    ".rodata.qjs_arm_add_local": "__TEXT,__const",
    ".rodata.qjs_aarch64_fast_pol": "__TEXT,__const",
    ".bss.qjs_aarch64_fast_vm": "__DATA,__qjs_fvm",
    ".text.qjs_arm_array_own": "__TEXT,__qjs_arow,regular,pure_instructions",
    ".text.qjs_arm_bigint_release": "__TEXT,__qjs_big,regular,pure_instructions",
    ".text.qjs_arm_comparison_leaf": "__TEXT,__qjs_cmp,regular,pure_instructions",
    ".text.qjs_arm_forward": "__TEXT,__qjs_fwdp,regular,pure_instructions",
    ".text.qjs_arm_forward_owned": "__TEXT,__qjs_fwdo,regular,pure_instructions",
    ".text.qjs_arm_forward_prepared": "__TEXT,__qjs_fwdq,regular,pure_instructions",
}

DROP_SECTIONS = frozenset({".note.GNU-stack", ".note.gnu.property", ".tbss.qjs_aarch64_fast_vm"})

STANDALONE_ASM_SOURCES = (
    ("asm/arm64/linux/comparison-identity.S", "macos-arm64-comparison-identity.S"),
    ("asm/arm64/linux/array-own.S", "macos-arm64-array-own.S"),
    ("asm/arm64/linux/forwarding-probe.S", "macos-arm64-forwarding-probe.S"),
    ("asm/arm64/linux/forwarding-owned.S", "macos-arm64-forwarding-owned.S"),
    ("asm/arm64/linux/forwarding-prepared.S", "macos-arm64-forwarding-prepared.S"),
    ("asm/arm64/linux/bigint-release.S", "macos-arm64-bigint-release.S"),
)

STANDALONE_C_SOURCES = (
    ("src/arm64/linux/interpreter-policy.c", "macos-arm64-interpreter-policy.c"),
    ("src/arm64/linux/scalar-policy.c", "macos-arm64-scalar-policy.c"),
)

TLS_IC_OFFSETS = {
    ".Lfast_leaf_ic": 0,
    ".Lfast_arr_proto_ic": 2048,
    ".Lfast_ta_len_ic": 2112,
    ".Lfast_num_method_ic": 2248,
    ".Lfast_str_method_ic": 2504,
}

C_SECTION_RE = re.compile(r'section\("([^"]+)"\)')
ATTR_BLOCK_RE = re.compile(r"__attribute__\(\(([^()]*(?:\([^()]*\)[^()]*)*)\)\)")
ALIAS_DECL_RE = re.compile(
    r'extern\s+__typeof__\((\w+)\)\s+(\w+)\s*\n?\s*__attribute__\(\(\s*alias\("(\w+)"\)\s*,\s*visibility\("hidden"\)\s*\)\)\s*;'
)
INCLUDE_ANY_RE = re.compile(r'^(\s*#include\s+")([^"\n]+)(")', re.M)
MACRO_SRC_RE = re.compile(r'^(\s*#define\s+\w+\s+")(src/[^"\n]+)(")', re.M)
FAST_SLOW_OP_APPLE_RE = re.compile(
    r"(#\s*elif\s+defined\(\s*__APPLE__\s*\)\s*\n"
    r"\s*#\s*define\s+QJS_FAST_SLOW_OP_ATTR\s*\\\s*\n"
    r'\s*__attribute__\(\(visibility\("hidden"\),\s*noinline,\s*section\()"__TEXT,__qjs_text"(\)\)\))',
    re.M,
)
FAST_SLOW_OP_GUARD_RE = re.compile(
    r"^(\s*#\s*if\s+)defined\(\s*__ELF__\s*\)(\s*\n\s*#\s*define\s+QJS_FAST_SLOW_OP_ATTR\b)",
    re.M,
)

TLS_IC_C_SOURCE = """/* Thread-local fast-VM inline caches and shared anchor slot for macOS ARM64 (Darwin TLV). MIT. */
#include <stddef.h>
#include <stdint.h>

typedef struct QJSMacosArm64FastVMTLS {
    uint8_t leaf_ic[2048];
    uint8_t arr_proto_ic[64];
    uint8_t ta_len_ic[128];
    void *shared_top;
    uint8_t num_method_ic[256];       /* 256 B @ 2248 */
    uint8_t str_method_ic[256];       /* 256 B @ 2504 */
    uint64_t fast_instof_cache[512];  /* 4096 B @ 2760 */
    uint64_t fg_cache[288];           /* 2304 B @ 6856 */
    uint64_t cl_cache[1536];          /* 12288 B @ 9160 */
    uint64_t fast_ctor_cache[12800];  /* 102400 B @ 21448 */
    uint64_t priv_field_cache[768];   /* 6144 B @ 123848 */
    uint64_t str_key_cache[1024];     /* 8192 B @ 129992 */
    uint64_t str_atom_cache[768];     /* 6144 B @ 138184 */
    uint64_t regexp_empty_cache[16];  /* 128 B @ 144328 */
    uint64_t linux_re_empty_cache[16];/* 128 B @ 144456 */
    uint64_t va_cache[192];           /* 1536 B @ 144584 */
    uint64_t json_decline_tok[4];     /* 32 B @ 146120 */
} QJSMacosArm64FastVMTLS;

_Static_assert(offsetof(QJSMacosArm64FastVMTLS, shared_top) == 2240 &&
                   offsetof(QJSMacosArm64FastVMTLS, num_method_ic) == 2248 &&
                   offsetof(QJSMacosArm64FastVMTLS, str_method_ic) == 2504 &&
                   offsetof(QJSMacosArm64FastVMTLS, fast_instof_cache) == 2760 &&
                   offsetof(QJSMacosArm64FastVMTLS, fg_cache) == 6856 &&
                   offsetof(QJSMacosArm64FastVMTLS, cl_cache) == 9160 &&
                   offsetof(QJSMacosArm64FastVMTLS, fast_ctor_cache) == 21448 &&
                   offsetof(QJSMacosArm64FastVMTLS, priv_field_cache) == 123848 &&
                   offsetof(QJSMacosArm64FastVMTLS, str_key_cache) == 129992 &&
                   offsetof(QJSMacosArm64FastVMTLS, str_atom_cache) == 138184 &&
                   offsetof(QJSMacosArm64FastVMTLS, regexp_empty_cache) == 144328 &&
                   offsetof(QJSMacosArm64FastVMTLS, linux_re_empty_cache) == 144456 &&
                   offsetof(QJSMacosArm64FastVMTLS, va_cache) == 144584 &&
                   offsetof(QJSMacosArm64FastVMTLS, json_decline_tok) == 146120,
               "macOS ARM64 fast-VM TLS slot offset contract");

static _Thread_local QJSMacosArm64FastVMTLS qjs_macos_arm64_fast_vm_tls;

__attribute__((visibility("hidden"), noinline, const)) void *qjs_macos_arm64_get_fast_vm_tls(void)
{
    return &qjs_macos_arm64_fast_vm_tls;
}

__attribute__((visibility("hidden"), noinline, const)) void **qjs_macos_arm64_get_shared_slot(void)
{
    return &qjs_macos_arm64_fast_vm_tls.shared_top;
}
"""

SHARED_TLS_MACOS_INC = """/* Shared thread-local anchor slot unified with QJSMacosArm64FastVMTLS. MIT. */
extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));
extern void **qjs_macos_arm64_get_shared_slot(void) __attribute__((visibility("hidden"), const));
static SHARED_INLINE JSFrameSharedAnchor **js_frame_shared_slot(void)
{
    return (JSFrameSharedAnchor **)qjs_macos_arm64_get_shared_slot();
}
"""

MACOS_ARM64_FAST_SLOW_AND_HOST_TAIL = """ARM_C_ENTRY int JS_MacosArm64FastSlowStep(JSFrameRegisterState *state)
{
    JSFrame *frame = state->frame;
    if (unlikely(state->exception_pending || !frame))
        return JS_FrameInterpSlow(state);
    uint8_t *pc = state->pc;
    uint8_t op = *pc;
    JSValue *sp = state->sp;
    if (op == OP_to_object) {
        if (likely(JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT)) {
            state->pc = pc + 1;
            return 0;
        }
        return JS_FrameInterpSlow(state);
    }
    JSStackFrame *sf = &frame->sf;
    JSContext *ctx = frame->bytecode->realm;
    if (op == OP_define_array_el) {
        JSValue obj = sp[-3];
        JSValue idx_val = sp[-2];
        if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(idx_val) == JS_TAG_INT)) {
            JSObject *arr = JS_VALUE_GET_OBJ(obj);
            int32_t idx = JS_VALUE_GET_INT(idx_val);
            if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array && arr->extensible &&
                       idx >= 0)) {
                js_frame_begin_c(state);
                sf->cur_pc = pc + 1;
                frame->saved_sp = sp;
                int ret = JS_DefinePropertyValueUint32(ctx, obj, (uint32_t)idx, sp[-1],
                                                       JS_PROP_C_W_E | JS_PROP_THROW);
                sp -= 1;
                if (unlikely(ret < 0)) {
                    state->pc = pc + 1;
                    state->sp = frame->saved_sp = sp;
                    state->exception_pending = true;
                    js_frame_finish_c(state);
                    return JS_FrameInterpSlow(state);
                }
                state->pc = pc + 1;
                state->sp = frame->saved_sp = sp;
                sf->cur_pc = pc + 1;
                js_frame_finish_c(state);
                return 0;
            }
        }
        return JS_FrameInterpSlow(state);
    }
    if (op == OP_get_array_el) {
        JSValue obj = sp[-2];
        JSValue key = sp[-1];
        if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_TAG(key) == JS_TAG_STRING)) {
            JSObject *arr = JS_VALUE_GET_OBJ(obj);
            JSString *s = JS_VALUE_GET_STRING(key);
            if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array && !s->is_wide_char)) {
                uint32_t len = s->len;
                if (likely(len >= 1u && len <= 9u)) {
                    const uint8_t *p = str8(s);
                    uint32_t c0 = (uint32_t)(p[0] - '0');
                    if (likely(c0 <= 9u && (len == 1u || c0 != 0u))) {
                        uint32_t idx = c0;
                        bool ok = true;
                        for (uint32_t k = 1u; k < len; k++) {
                            uint32_t d = (uint32_t)(p[k] - '0');
                            if (unlikely(d > 9u)) {
                                ok = false;
                                break;
                            }
                            idx = idx * 10u + d;
                        }
                        if (likely(ok && idx < arr->u.array.count)) {
                            JSValue val = js_dup(arr->u.array.u.values[idx]);
                            js_frame_begin_c(state);
                            JS_FreeValue(ctx, key);
                            JS_FreeValue(ctx, obj);
                            sp[-2] = val;
                            sp -= 1;
                            state->pc = pc + 1;
                            state->sp = frame->saved_sp = sp;
                            sf->cur_pc = pc + 1;
                            js_frame_finish_c(state);
                            return 0;
                        }
                    }
                }
            }
        }
        return JS_FrameInterpSlow(state);
    }
    return JS_FrameInterpSlow(state);
}
ARM_C_ENTRY JSValue JS_FrameMacosArm64HostDirectValue(JSFrameRegisterState *state, JSValue *argv,
                                                      int argc, bool method, void *tls_base)
{
    return js_arm_c_invoke_inl(state, argv, argc, method, false,
                               (JSFrameSharedAnchor **)((char *)tls_base + 2240));
}
ARM_C_ENTRY JSValue JS_FrameMacosArm64HostValue(JSFrameRegisterState *state, JSValue *argv,
                                                int argc, bool method, void *tls_base)
{
    return js_arm_c_invoke_inl(state, argv, argc, method, true,
                               (JSFrameSharedAnchor **)((char *)tls_base + 2240));
}
"""


def _replace_exact(text, old, new, label):
    n = text.count(old)
    if n != 1:
        raise ValueError(f"Expected exactly 1 occurrence of {label} in macOS ARM64 adapter, got {n}")
    return text.replace(old, new, 1)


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
            MACOS_ARM64_FAST_SLOW_AND_HOST_TAIL
            + "ARM_C_ENTRY JSValue JS_FrameAArch64GenericInvoke(JSFrameRegisterState *state, JSValue *argv,\n"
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
        text = _replace_exact(text, old, new, label)
    # Only the 8 legacy/generic wrappers may call js_frame_shared_slot(); hot paths use cached slot.
    head_end = text.index("ARM_C_ENTRY JSValue JS_FrameAArch64GenericInvoke(")
    if "js_frame_shared_slot(" in text[:head_end]:
        raise ValueError("Unexpected residual js_frame_shared_slot() call in hot macOS ARM64 C-entry")
    return text

# ARM64 registers and assembler keywords that must never receive a Mach-O '_' prefix.
ARM64_RESERVED = frozenset(
    {
        *(f"x{i}" for i in range(31)),
        *(f"w{i}" for i in range(31)),
        *(f"d{i}" for i in range(32)),
        *(f"s{i}" for i in range(32)),
        *(f"v{i}" for i in range(32)),
        *(f"q{i}" for i in range(32)),
        *(f"b{i}" for i in range(32)),
        *(f"h{i}" for i in range(32)),
        "sp",
        "xzr",
        "wzr",
        "lr",
        "fp",
        "nzcv",
        "fpcr",
        "fpsr",
        "tpidr_el0",
        "ish",
        "lsl",
        "lsr",
        "asr",
        "uxtw",
        "sxtw",
        "uxtx",
        "sxtx",
        "eq",
        "ne",
        "cs",
        "hs",
        "cc",
        "lo",
        "mi",
        "pl",
        "vs",
        "vc",
        "hi",
        "ls",
        "ge",
        "lt",
        "gt",
        "le",
        "al",
    }
)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def map_c_section(name):
    if "," in name:
        return name
    if name == "qjs_virtual_text":
        return "__TEXT,__qjs_varg,regular,pure_instructions"
    if name in (".qjs_linux_opt", ".text.qjs_linux_opt"):
        return "__TEXT,__qjs_opt,regular,pure_instructions"
    if name.startswith(
        (
            ".text.",
            ".text$",
            ".qjsvm",
            ".qjsprop",
            ".qjslng",
            ".qjscmp$C",
            ".qjscmp$S",
            ".qjssrc",
            ".qjsleaf",
            ".qjsjson",
            ".qjscbck",
            ".qjscbwr",
            ".qzzec",
        )
    ):
        return "__TEXT,__qjs_text,regular,pure_instructions"
    if name.startswith((".rodata.", ".qjsro", ".qjs.callback.abi")):
        return "__TEXT,__const"
    if name.startswith(
        (
            ".data.",
            ".data$",
            ".bss.",
            ".qjscmp$D",
            ".qjsacm",
            ".qjscbmt",
            ".qjsem",
            ".qjslfm",
            ".qjspmet",
            ".qjsrfm",
            ".qjsrmet",
            ".qjzzpm",
            ".qzzem",
        )
    ):
        return "__DATA,__qjs_data"
    raise ValueError("Unmapped ELF C section name for Mach-O ARM64: " + name)


def _rewrite_attr_block(match):
    inner = match.group(1)
    inner = C_SECTION_RE.sub(lambda m: f'section("{map_c_section(m.group(1))}")', inner)
    inner = re.sub(r"\bnoipa\b", "noinline", inner)
    inner = re.sub(r',?\s*tls_model\("[^"]+"\)', "", inner)
    inner = re.sub(r'tls_model\("[^"]+"\)\s*,?', "", inner)
    inner = inner.strip().strip(",").strip()
    if not inner:
        return ""
    return f"__attribute__(({inner}))"


def _rewrite_alias(match):
    typeof_sym, alias_name, target_sym = match.group(1), match.group(2), match.group(3)
    if typeof_sym != target_sym:
        raise ValueError(f"Unexpected alias target mismatch: {typeof_sym} vs {target_sym}")
    return (
        f'extern __typeof__({typeof_sym}) {alias_name} __attribute__((visibility("hidden")));\n'
        f'__asm__(".globl _{alias_name}\\n.private_extern _{alias_name}\\n'
        f'_{alias_name} = _{target_sym}\\n");'
    )


HOT_INLINE_REWRITES = (
    (
        "js_str_key_cache_probe",
        "static inline bool js_str_key_cache_probe(",
        "static inline __attribute__((always_inline)) bool js_str_key_cache_probe(",
    ),
    (
        "js_linux_regexp_empty_guard",
        "static QJS_LINUX_REGEXP_CODE bool js_linux_regexp_empty_guard(",
        "static inline __attribute__((always_inline)) bool js_linux_regexp_empty_guard(",
    ),
    (
        "js_linux_regexp_split_guard",
        "static QJS_LINUX_REGEXP_CODE bool js_linux_regexp_split_guard(",
        "static inline __attribute__((always_inline)) bool js_linux_regexp_split_guard(",
    ),
    (
        "js_linux_try_dense_next",
        "static bool js_linux_try_dense_next(",
        "static inline __attribute__((always_inline)) bool js_linux_try_dense_next(",
    ),
    (
        "qjs_fast_op_idx_to_str",
        "static inline JSValue qjs_fast_op_idx_to_str(",
        "static inline __attribute__((always_inline)) JSValue qjs_fast_op_idx_to_str(",
    ),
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
    ),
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
        "js_new_string_char",
        "static JSValue js_new_string_char(",
        "static inline __attribute__((always_inline)) JSValue js_new_string_char(",
    ),
    (
        "qjs_number_to_string_int64_fast_noinline",
        "static JSValue qjs_number_to_string_int64_fast(",
        "static __attribute__((noinline)) JSValue qjs_number_to_string_int64_fast(",
    ),
    (
        "qjs_json_buf_ensure8",
        "static inline int qjs_json_buf_ensure8(",
        "static inline __attribute__((always_inline)) int qjs_json_buf_ensure8(",
    ),
    (
        "qjs_json_putc8_fast",
        "static inline int qjs_json_putc8_fast(",
        "static inline __attribute__((always_inline)) int qjs_json_putc8_fast(",
    ),
)


def adapt_c_text(
    text, *, is_core=False, is_arguments=False, is_fast_slow_ops=False, inline_counts=None
):
    text = ALIAS_DECL_RE.sub(_rewrite_alias, text)
    text = ATTR_BLOCK_RE.sub(_rewrite_attr_block, text)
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
    for key, old_sig, new_sig in HOT_INLINE_REWRITES:
        n = text.count(old_sig)
        if n:
            text = text.replace(old_sig, new_sig)
            if inline_counts is not None:
                inline_counts[key] = inline_counts.get(key, 0) + n
    if is_core:
        for fn in (
            "js_function_apply",
            "js_function_call",
            "js_array_push",
            "js_math_imul",
            "js_math_min_max",
            "js_string_charCodeAt",
            "js_object_create",
            "js_reflect_apply",
        ):
            old = f"static JSValue {fn}("
            if text.count(old) < 1:
                raise ValueError("Expected static definition for Mach-O alias target: " + fn)
            text = text.replace(
                old,
                f'__attribute__((used, noinline, visibility("hidden"))) JSValue {fn}(',
            )
    if is_arguments:
        old = "static FRAME_CODE bool js_frame_arguments_push("
        if text.count(old) == 1:
            text = text.replace(
                old,
                '__attribute__((used, noinline, visibility("hidden"))) FRAME_CODE bool js_frame_arguments_push(',
                1,
            )
    return text


DEFAULT_STRING_SORT_MACOS_BODY = """typedef struct JSDefaultStringSortTask {
    uint32_t start, count, depth;
} JSDefaultStringSortTask;

static inline __attribute__((always_inline)) int
js_default_string_ptr_compare(JSString *sa, JSString *sb, uint32_t depth)
{
    uint32_t la = sa->len, lb = sb->len;
    uint32_t len = la < lb ? la : lb;
    const uint8_t *pa = str8(sa) + depth;
    const uint8_t *pb = str8(sb) + depth;
    uint32_t rem = len - depth;
    uint32_t k = 0;
    if (rem <= 16) {
        for (; k < rem; k++) {
            if (pa[k] != pb[k])
                return (int)pa[k] - (int)pb[k];
        }
    } else {
        int result = memcmp(pa, pb, rem);
        if (result)
            return result;
    }
    return (la > lb) - (la < lb);
}

static inline __attribute__((always_inline)) int
js_default_string_index_compare(JSString *const *strs, uint32_t a, uint32_t b, uint32_t depth)
{
    int cmp = js_default_string_ptr_compare(strs[a], strs[b], depth);
    if (cmp)
        return cmp;
    return (a > b) - (a < b);
}

static void js_default_string_index_insertion(JSString *const *strs, uint32_t *order,
                                              uint32_t count, uint32_t depth)
{
    uint32_t i, j, value;
    for (i = 1; i < count; i++) {
        value = order[i];
        JSString *sv = strs[value];
        for (j = i; j; j--) {
            uint32_t prev = order[j - 1];
            int cmp = js_default_string_ptr_compare(strs[prev], sv, depth);
            if (cmp < 0 || (cmp == 0 && prev < value))
                break;
            order[j] = prev;
        }
        order[j] = value;
    }
}

static void js_default_string_index_sift(JSString *const *strs, uint32_t *order, uint32_t root,
                                         uint32_t count, uint32_t depth)
{
    uint32_t value = order[root], child;
    while (root < count / 2) {
        child = root * 2 + 1;
        if (child + 1 < count &&
            js_default_string_index_compare(strs, order[child], order[child + 1], depth) < 0)
            child++;
        if (js_default_string_index_compare(strs, value, order[child], depth) >= 0)
            break;
        order[root] = order[child];
        root = child;
    }
    order[root] = value;
}

static void js_default_string_index_heap(JSString *const *strs, uint32_t *order, uint32_t count,
                                         uint32_t depth)
{
    uint32_t i, temp;
    for (i = count / 2; i; i--)
        js_default_string_index_sift(strs, order, i - 1, count, depth);
    for (i = count; i > 1; i--) {
        temp = order[0];
        order[0] = order[i - 1];
        order[i - 1] = temp;
        js_default_string_index_sift(strs, order, 0, i - 1, depth);
    }
}

/* Single-chase L1-cached MSD radix sort for 8-bit strings. No allocation,
 * polling, callback or refcount operation is allowed while slots are moved. */
static no_inline void js_default_string_sort_kernel(ValueSlot *values, JSString **strs, uint32_t n,
                                                    uint32_t *order, uint32_t *scratch,
                                                    uint16_t *keys, JSDefaultStringSortTask *tasks,
                                                    uint32_t capacity)
{
    uint32_t counts[257], cursor[257], top = 1, i, j, bucket, begin, end;
    JSDefaultStringSortTask task;
    memset(counts, 0, sizeof(counts));
    tasks[0] = (JSDefaultStringSortTask){0, n, 0};
    for (i = 0; i < n; i++)
        order[i] = i;
    while (top) {
        task = tasks[--top];
        uint32_t start = task.start;
        uint32_t tcount = task.count;
        uint32_t depth = task.depth;
        if (depth > 32) {
            js_default_string_index_heap(strs, order + start, tcount, depth);
            continue;
        }
        end = start + tcount;
        uint32_t min_b = 257, max_b = 0;
        for (i = start; i < end; i++) {
            JSString *s = strs[order[i]];
            bucket = depth < s->len ? (uint32_t)str8(s)[depth] + 1 : 0;
            keys[i] = (uint16_t)bucket;
            counts[bucket]++;
            if (bucket) {
                if (bucket < min_b)
                    min_b = bucket;
                if (bucket > max_b)
                    max_b = bucket;
            }
        }
        if (counts[0] == tcount) {
            counts[0] = 0;
            continue;
        }
        if (counts[0] == 0 && min_b == max_b) {
            counts[min_b] = 0;
            if (top < capacity)
                tasks[top++] = (JSDefaultStringSortTask){start, tcount, depth + 1};
            else
                js_default_string_index_heap(strs, order + start, tcount, depth + 1);
            continue;
        }
        begin = start;
        cursor[0] = begin;
        begin += counts[0];
        for (bucket = min_b; bucket <= max_b; bucket++) {
            cursor[bucket] = begin;
            begin += counts[bucket];
        }
        for (i = start; i < end; i++) {
            uint32_t b = keys[i];
            scratch[cursor[b]++] = order[i];
        }
        memcpy(order + start, scratch + start, tcount * sizeof(*order));
        begin = start + counts[0];
        counts[0] = 0;
        for (bucket = min_b; bucket <= max_b; bucket++) {
            uint32_t count = counts[bucket];
            counts[bucket] = 0;
            if (count > 1) {
                if (count < 24)
                    js_default_string_index_insertion(strs, order + begin, count, depth + 1);
                else if (top < capacity)
                    tasks[top++] = (JSDefaultStringSortTask){begin, count, depth + 1};
                else
                    js_default_string_index_heap(strs, order + begin, count, depth + 1);
            }
            begin += count;
        }
    }
    for (i = 0; i < n; i++) {
        ValueSlot temp;
        if (order[i] == i)
            continue;
        temp = values[i];
        j = i;
        while ((begin = order[j]) != i) {
            values[j] = values[begin];
            order[j] = j;
            j = begin;
        }
        values[j] = temp;
        order[j] = j;
    }
}

static bool js_default_string_sort_try(ValueSlot *values, size_t n, struct array_sort_context *asc)
{
    uint32_t i, capacity;
    size_t order_bytes, keys_off, strs_off, tasks_off, bytes;
    uint8_t *workspace;
    bool non_decreasing = true;
    bool strictly_desc = true;
    JSString *prev_s = NULL;
    if (n < 64 || n > 1048576 || asc->has_method || asc->exception ||
        !js_default_string_sort_enabled() || js_check_stack_overflow(asc->ctx->rt, 4096))
        return false;
    for (i = 0; i < n; i++) {
        JSString *s;
        if (JS_VALUE_GET_TAG(values[i].val) != JS_TAG_STRING || values[i].str)
            return false;
        s = JS_VALUE_GET_STRING(values[i].val);
        if (s->is_wide_char)
            return false;
        if (prev_s) {
            if (non_decreasing || strictly_desc) {
                int cmp = js_default_string_ptr_compare(prev_s, s, 0);
                if (cmp > 0)
                    non_decreasing = false;
                if (cmp <= 0)
                    strictly_desc = false;
            }
        }
        prev_s = s;
    }
    if (non_decreasing)
        return true;
    if (strictly_desc) {
        uint32_t lo = 0, hi = (uint32_t)n - 1;
        while (lo < hi) {
            ValueSlot tmp = values[lo];
            values[lo++] = values[hi];
            values[hi--] = tmp;
        }
        return true;
    }
    capacity = (uint32_t)n / 16 + 1;
    order_bytes = 2 * n * sizeof(uint32_t);
    keys_off = order_bytes;
    strs_off = (keys_off + n * sizeof(uint16_t) + 7) & ~(size_t)7;
    tasks_off = strs_off + n * sizeof(JSString *);
    bytes = tasks_off + capacity * sizeof(JSDefaultStringSortTask);
    workspace = js_malloc_rt(asc->ctx->rt, bytes);
    if (!workspace)
        return false;
    uint32_t *order = (uint32_t *)workspace;
    uint32_t *scratch = order + n;
    uint16_t *keys = (uint16_t *)(workspace + keys_off);
    JSString **strs = (JSString **)(workspace + strs_off);
    JSDefaultStringSortTask *tasks = (JSDefaultStringSortTask *)(workspace + tasks_off);
    for (i = 0; i < n; i++)
        strs[i] = JS_VALUE_GET_STRING(values[i].val);
    js_default_string_sort_kernel(values, strs, (uint32_t)n, order, scratch, keys, tasks, capacity);
    js_free_rt(asc->ctx->rt, workspace);
    return true;
}"""


DTOA_FIXED_MACOS_APPEND = """
/* Exact guarded 128-bit binary64 formatter for toFixed/toPrecision/toExponential.
 * Uses the existing qjs_schub_pow10[617] table with a strict midpoint guard band;
 * any exact tie or out-of-range case returns -1 to fall back to js_dtoa(). MIT. */
static const uint64_t qjs_pow10_u64[19] = {
    UINT64_C(1),
    UINT64_C(10),
    UINT64_C(100),
    UINT64_C(1000),
    UINT64_C(10000),
    UINT64_C(100000),
    UINT64_C(1000000),
    UINT64_C(10000000),
    UINT64_C(100000000),
    UINT64_C(1000000000),
    UINT64_C(10000000000),
    UINT64_C(100000000000),
    UINT64_C(1000000000000),
    UINT64_C(10000000000000),
    UINT64_C(100000000000000),
    UINT64_C(1000000000000000),
    UINT64_C(10000000000000000),
    UINT64_C(100000000000000000),
    UINT64_C(1000000000000000000),
};

static inline int64_t qjs_schub_round_u64(uint64_t c, int32_t q_exp, int32_t k)
{
    if (unlikely(k < -324 || k > 292))
        return -1;
    int32_t r = qjs_ashr64((int64_t)(-k) * 217706, 16);
    int32_t s = 62 - (q_exp + r);
    if (unlikely(s < 1 || s > 126))
        return -1;
    const QJSSchubPow10 *pow10 = &qjs_schub_pow10[k + 324];
    __uint128_t p_lo = (__uint128_t)c * pow10->g0;
    __uint128_t p_hi = (__uint128_t)c * pow10->g1 + (p_lo >> 64);
    __uint128_t q128 = p_hi >> s;
    if (unlikely(q128 >= (UINT64_C(1) << 61)))
        return -1;
    uint64_t q = (uint64_t)q128;
    uint64_t frac = (s >= 64) ? (uint64_t)(p_hi >> (s - 64))
                              : ((uint64_t)(p_hi << (64 - s)) | ((uint64_t)p_lo >> s));
    const uint64_t half = UINT64_C(0x8000000000000000);
    const uint64_t eps = UINT64_C(1) << 54;
    if (frac < half - eps)
        return (int64_t)q;
    if (frac > half + eps)
        return (int64_t)(q + 1u);
    return -1;
}

static int qjs_dtoa_fast_fixed10(char *buf, double d, int n_digits, int flags)
{
    uint64_t bits;
    memcpy(&bits, &d, sizeof(bits));
    uint32_t sign = (uint32_t)(bits >> 63);
    uint32_t b_exp = (uint32_t)((bits >> 52) & 0x7ffu);
    if (unlikely(b_exp == 0u || b_exp == 0x7ffu))
        return -1;
    uint64_t mant = bits & ((UINT64_C(1) << 52) - 1u);
    uint64_t c = mant | (UINT64_C(1) << 52);
    int32_t q_exp = (int32_t)b_exp - 1075;
    char *q = buf;

    if (flags == JS_DTOA_FORMAT_FRAC) {
        if (unlikely(n_digits < 0 || n_digits > 18 || b_exp >= 1075u))
            return -1;
        double ad = fabs(d);
        uint64_t ip = (uint64_t)ad;
        double fp = ad - (double)ip;
        uint64_t fq = 0;
        if (fp != 0.0) {
            uint64_t fbits;
            memcpy(&fbits, &fp, sizeof(fbits));
            uint32_t fb_exp = (uint32_t)((fbits >> 52) & 0x7ffu);
            if (unlikely(fb_exp == 0u))
                return -1;
            uint64_t fc = (fbits & ((UINT64_C(1) << 52) - 1u)) | (UINT64_C(1) << 52);
            int32_t fq_exp = (int32_t)fb_exp - 1075;
            int64_t rq = qjs_schub_round_u64(fc, fq_exp, -n_digits);
            if (unlikely(rq < 0))
                return -1;
            fq = (uint64_t)rq;
            if (unlikely(fq >= qjs_pow10_u64[n_digits])) {
                ip++;
                fq -= qjs_pow10_u64[n_digits];
            }
        }
        if (sign)
            *q++ = '-';
        q += qjs_u64_to_digits(q, ip);
        if (n_digits > 0) {
            *q++ = '.';
            char fbuf[24];
            int flen = qjs_u64_to_digits(fbuf, fq);
            if (flen < n_digits) {
                memset(q, '0', (size_t)(n_digits - flen));
                q += n_digits - flen;
            }
            memcpy(q, fbuf, (size_t)flen);
            q += flen;
        }
        *q = '\\0';
        return (int)(q - buf);
    }

    if (likely((flags == JS_DTOA_FORMAT_FIXED ||
                flags == (JS_DTOA_FORMAT_FIXED | JS_DTOA_EXP_ENABLED)) &&
               n_digits >= 1 && n_digits <= 17)) {
        int32_t E = 1 + qjs_ashr64((int64_t)((int32_t)b_exp - 1024) * 315653, 20);
        int32_t k = E - n_digits;
        int64_t rq = qjs_schub_round_u64(c, q_exp, k);
        if (unlikely(rq < 0))
            return -1;
        uint64_t uq = (uint64_t)rq;
        if (unlikely(uq >= qjs_pow10_u64[n_digits])) {
            E++;
            k++;
            rq = qjs_schub_round_u64(c, q_exp, k);
            if (unlikely(rq < 0))
                return -1;
            uq = (uint64_t)rq;
            if (unlikely(uq >= qjs_pow10_u64[n_digits]))
                return -1;
        } else if (unlikely(uq < qjs_pow10_u64[n_digits - 1])) {
            E--;
            k--;
            rq = qjs_schub_round_u64(c, q_exp, k);
            if (unlikely(rq < 0))
                return -1;
            uq = (uint64_t)rq;
            if (unlikely(uq < qjs_pow10_u64[n_digits - 1] || uq >= qjs_pow10_u64[n_digits]))
                return -1;
        }
        if (sign)
            *q++ = '-';
        char digits[24];
        qjs_u64_to_digits(digits, uq);
        int P = n_digits;
        if ((flags & JS_DTOA_EXP_MASK) == JS_DTOA_EXP_ENABLED || E <= -6 || E > P) {
            *q++ = digits[0];
            if (P > 1) {
                *q++ = '.';
                memcpy(q, digits + 1, (size_t)(P - 1));
                q += P - 1;
            }
            *q++ = 'e';
            int32_t exp = E - 1;
            if (exp < 0) {
                *q++ = '-';
                exp = -exp;
            } else {
                *q++ = '+';
            }
            q += u32toa(q, (uint32_t)exp);
        } else if (E <= 0) {
            *q++ = '0';
            *q++ = '.';
            if (E < 0) {
                memset(q, '0', (size_t)(-E));
                q += -E;
            }
            memcpy(q, digits, (size_t)P);
            q += P;
        } else if (E < P) {
            memcpy(q, digits, (size_t)E);
            q += E;
            *q++ = '.';
            memcpy(q, digits + E, (size_t)(P - E));
            q += P - E;
        } else {
            memcpy(q, digits, (size_t)P);
            q += P;
        }
        *q = '\\0';
        return (int)(q - buf);
    }
    return -1;
}
"""


def _adapt_default_string_sort(text):
    start_marker = "typedef struct JSDefaultStringSortTask {"
    end_marker = "\nLINUX_ARRAY_CODE void JS_ArrayDefaultStringSortDispatch("
    s = text.find(start_marker)
    e = text.find(end_marker)
    if s < 0 or e < 0 or e <= s:
        raise ValueError("Expected default-string-sort block in quickjs-linux-arrays.h")
    return text[:s] + DEFAULT_STRING_SORT_MACOS_BODY + "\n\n" + text[e:]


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
            transformed = _rewrite_includes(transformed, src_path.parent)
        elif rel_path == "src/common/kernel/fast-slow-ops.inc":
            transformed = adapt_c_text(raw, is_fast_slow_ops=True, inline_counts=inline_counts)
            # Pass cached VM tls_base directly into #private field fast leaves (zero _tlv_get_addr).
            transformed = _replace_exact(
                transformed,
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
                "        if (likely(qjs_priv_field_get_fast_tls(ctx, p, prop, &val,\n"
                "                                               (PrivFieldSlotCache *)((char *)tls_base + 123848)))) {",
                "JS_FastGetPrivateField tls_base",
            )
            transformed = _replace_exact(
                transformed,
                "QJS_FAST_SLOW_OP_ATTR int JS_FastPutPrivateField(JSFrameRegisterState *state)\n",
                "QJS_FAST_SLOW_OP_ATTR int JS_FastPutPrivateField(JSFrameRegisterState *state, void *tls_base)\n",
                "JS_FastPutPrivateField sig",
            )
            transformed = _replace_exact(
                transformed,
                "        PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];",
                "        PrivFieldSlotCache *e = &((PrivFieldSlotCache *)((char *)tls_base + 123848))[idx];",
                "JS_FastPutPrivateField cache",
            )
            transformed = _rewrite_includes(transformed, src_path.parent)
        elif rel_path == "src/common/internal/framework-fastpaths.inc":
            transformed = adapt_c_text(raw, inline_counts=inline_counts)
            # Route js_priv_field_cache through unified QJSMacosArm64FastVMTLS (prevents GlobalOpt TLV split)
            # and expose zero-TLV qjs_priv_field_get_fast_tls for JS_FastGetPrivateField.
            transformed = _replace_exact(
                transformed,
                "QJS_FAST_TLS_ARRAY(PrivFieldSlotCache, js_priv_field_cache, 256, 6144)\n\n"
                "static bool qjs_priv_field_get_fast(JSContext *ctx, JSObject *p, JSAtom prop, JSValue *out)\n"
                "{\n"
                "    JSRuntime *rt = ctx->rt;\n"
                "    JSShape *sh = p->shape;\n"
                "    uint32_t idx =\n"
                "        (uint32_t)((((uintptr_t)sh >> 5) ^ (uint32_t)prop ^ ((uint32_t)prop >> 8)) & 255u);\n"
                "    PrivFieldSlotCache *e = &js_priv_field_cache_tls_ptr()[idx];",
                'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));\n'
                '_Static_assert(sizeof(PrivFieldSlotCache) * 256 <= 6144, "macOS ARM64 priv_field_cache size");\n'
                "static inline PrivFieldSlotCache *js_priv_field_cache_tls_ptr(void)\n"
                "{\n"
                "    return (PrivFieldSlotCache *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 123848);\n"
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
            transformed = _replace_exact(
                transformed,
                "        *out = js_dup(pr->u.value);\n"
                "        return true;\n"
                "    }\n"
                "    return false;\n"
                "}\n",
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
            transformed = _replace_exact(
                transformed,
                "QJS_FAST_TLS_ARRAY(QJSJsonDeclineToken, qjs_json_decline_tok, 1, 24)",
                '_Static_assert(sizeof(QJSJsonDeclineToken) <= 32, "macOS ARM64 json_decline_tok size");\n'
                "static inline QJSJsonDeclineToken *qjs_json_decline_tok_tls_ptr(void)\n"
                "{\n"
                "    return (QJSJsonDeclineToken *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 146120);\n"
                "}",
                "framework-fastpaths json_decline_tok unified TLS",
            )
            transformed = _rewrite_includes(transformed, src_path.parent)
        elif rel_path == "src/common/property/string-key-lookup.inc":
            transformed = adapt_c_text(raw, inline_counts=inline_counts)
            transformed = _replace_exact(
                transformed,
                "QJS_FAST_TLS_ARRAY(StrKeySlotCache, js_str_key_cache, 256, 8192)\n"
                "QJS_FAST_TLS_ARRAY(StrAtomCache, js_str_atom_cache, 256, 6144)",
                'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));\n'
                '_Static_assert(sizeof(StrKeySlotCache) * 256 <= 8192, "macOS ARM64 str_key_cache size");\n'
                '_Static_assert(sizeof(StrAtomCache) * 256 <= 6144, "macOS ARM64 str_atom_cache size");\n'
                "static inline StrKeySlotCache *js_str_key_cache_tls_ptr(void)\n"
                "{\n"
                "    return (StrKeySlotCache *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 129992);\n"
                "}\n"
                "static inline StrAtomCache *js_str_atom_cache_tls_ptr(void)\n"
                "{\n"
                "    return (StrAtomCache *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 138184);\n"
                "}",
                "string-key-lookup unified TLS",
            )
            transformed = _rewrite_includes(transformed, src_path.parent)
        elif rel_path == "src/common/value/dtoa-fast.inc":
            transformed = adapt_c_text(raw, inline_counts=inline_counts) + DTOA_FIXED_MACOS_APPEND
            transformed = _rewrite_includes(transformed, src_path.parent)
        else:
            transformed = adapt_c_text(raw, inline_counts=inline_counts)
            transformed = _rewrite_includes(transformed, src_path.parent)
        if transformed == raw:
            return None
        out_rel = "macos-inc/" + rel_path
        adapted_inc[rel_path] = out_rel
        dest = output / out_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(transformed, encoding="utf-8")
        adapted_inc_hashes[out_rel] = sha(dest)
        return out_rel

    def _rewrite_includes(text, current_dir):
        def repl_include(m):
            inc = m.group(2)
            if inc.startswith("src/"):
                new_rel = adapt_included_rel(inc)
                return f"{m.group(1)}{new_rel or inc}{m.group(3)}"
            if current_dir is not None:
                sibling = (current_dir / inc).resolve()
                if sibling.is_file() and sibling.is_relative_to(source):
                    rel = sibling.relative_to(source).as_posix()
                    new_rel = adapt_included_rel(rel)
                    return f"{m.group(1)}{new_rel or rel}{m.group(3)}"
            return m.group(0)

        def repl_macro(m):
            new_rel = adapt_included_rel(m.group(2))
            if new_rel:
                return f"{m.group(1)}{new_rel}{m.group(3)}"
            return m.group(0)

        text = INCLUDE_ANY_RE.sub(repl_include, text)
        text = MACRO_SRC_RE.sub(repl_macro, text)
        return text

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
        if path.name == "interpreter-aarch64-constructors.h":
            signature = "static FRAME_CODE int js_linux_iterator_for_of_start_body("
            old_call = "if (js_for_of_start(ctx, sp, false))"
            if new_text.count(signature) == 1 and new_text.count(old_call) == 1:
                new_text = new_text.replace(
                    signature,
                    '#include "src/arm64/macos/array-iterator-start.inc"\n' + signature,
                    1,
                ).replace(old_call, "if (js_macos_arm64_for_of_start(ctx, sp))", 1)
            elif signature in new_text or old_call in new_text:
                raise ValueError("Unexpected AArch64 iterator-start body in the Mach-O adapter")
        if path.name == "quickjs-linux-regexp.h":
            new_text = _replace_exact(
                new_text,
                "QJS_FAST_TLS_VAR(js_linux_regexp_empty_proto_cache_t, js_linux_regexp_empty_cache, 96)",
                'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));\n'
                '_Static_assert(sizeof(js_linux_regexp_empty_proto_cache_t) <= 128, "macOS ARM64 linux_re_empty_cache size");\n'
                "static inline js_linux_regexp_empty_proto_cache_t *js_linux_regexp_empty_cache_tls_ptr(void)\n"
                "{\n"
                "    return (js_linux_regexp_empty_proto_cache_t *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 144456);\n"
                "}",
                "quickjs-linux-regexp.h unified TLS",
            )
        if path.name in ("quickjs-linux-virtual-arguments.c", "quickjs-linux-arguments.h"):
            va_decl = (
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
            if path.name == "quickjs-linux-virtual-arguments.c":
                new_text = _replace_exact(
                    new_text,
                    "static FRAME_CODE int js_linux_virtual_arguments_step(JSFrameRegisterState *state)",
                    'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));\n'
                    "static FRAME_CODE int js_linux_virtual_arguments_step(JSFrameRegisterState *state, void *tls_base)",
                    "virtual-arguments step sig",
                )
                new_text = _replace_exact(
                    new_text,
                    va_decl,
                    "    typedef struct QJSMacosArm64VaCache {\n"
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
                    "    } QJSMacosArm64VaCache;\n"
                    '    _Static_assert(sizeof(QJSMacosArm64VaCache) * 16 <= 1536, "macOS ARM64 va_cache size");\n'
                    "    QJSMacosArm64VaCache *va_cache = (QJSMacosArm64VaCache *)((char *)tls_base + 144584);",
                    "virtual-arguments va_cache unified TLS",
                )
                new_text = _replace_exact(
                    new_text,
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
            else:
                new_text = _replace_exact(
                    new_text,
                    va_decl,
                    '    extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));\n'
                    "    typedef struct QJSMacosArm64VaCache {\n"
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
                    "    } QJSMacosArm64VaCache;\n"
                    '    _Static_assert(sizeof(QJSMacosArm64VaCache) * 16 <= 1536, "macOS ARM64 va_cache size");\n'
                    "    QJSMacosArm64VaCache *va_cache = (QJSMacosArm64VaCache *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 144584);",
                    "quickjs-linux-arguments.h va_cache unified TLS",
                )
        if path.name == "quickjs-linux-arrays.h":
            new_text = _adapt_default_string_sort(new_text)
        if path.name == "quickjs-linux-builtin.h":
            old_num_int = (
                "    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {\n"
                "        char buf[70];\n"
                "        int len = i64toa_radix(buf, JS_VALUE_GET_INT(val), 10);\n"
                "        *out = js_new_string8_len(ctx, buf, len);\n"
                "        return;\n"
                "    }"
            )
            if new_text.count(old_num_int) == 1:
                new_text = new_text.replace(
                    old_num_int,
                    "    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {\n"
                    "        *out = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(val));\n"
                    "        return;\n"
                    "    }",
                    1,
                )
        if path.name == "quickjs-aarch64.c":
            new_text = _replace_exact(
                new_text,
                '#include "quickjs-portable-js_regexp_Symbol_replace.h"',
                'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));\n'
                "#define QJS_FAST_TLS_VAR(type, name, bytes) \\\n"
                '    _Static_assert(sizeof(type) <= 128, "macOS ARM64 regexp_empty_cache size"); \\\n'
                "    static inline type *name##_tls_ptr(void) { \\\n"
                "        return (type *)((char *)qjs_macos_arm64_get_fast_vm_tls() + 144328); \\\n"
                "    }\n"
                '#include "quickjs-portable-js_regexp_Symbol_replace.h"\n'
                "#undef QJS_FAST_TLS_VAR",
                "quickjs-aarch64.c portable regexp_empty_cache unified TLS",
            )
            old_dtoa = (
                "if (likely(radix == 10 && n_digits == 0 && flags == JS_DTOA_FORMAT_FREE)) "
                "{ len = qjs_dtoa_fast_free10(static_buf, d); return js_new_string8_len(ctx, static_buf, len); }"
            )
            if new_text.count(old_dtoa) != 1:
                raise ValueError("Expected unique js_dtoa2 fast hook in quickjs-aarch64.c")
            new_dtoa = (
                old_dtoa
                + "\n    if (likely(radix == 10)) { len = qjs_dtoa_fast_fixed10(static_buf, d, n_digits, flags); "
                + "if (likely(len >= 0)) return js_new_string8_len(ctx, static_buf, len); }"
            )
            new_text = new_text.replace(old_dtoa, new_dtoa, 1)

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
            if new_text.count(old_concat) != 1:
                raise ValueError("Expected unique js_string_concat copy loop in quickjs-aarch64.c")
            new_concat = (
                "    d = strv(q);\n"
                "    if (likely(!is_wide_char)) {\n"
                "        n = p->len;\n"
                "        if (likely(p->kind == JS_STRING_KIND_NORMAL && n == 1)) {\n"
                "            *d++ = ((const char *)(p + 1))[0];\n"
                "        } else {\n"
                "            memcpy(d, strv(p), n);\n"
                "            d += n;\n"
                "        }\n"
                "        for (i = 0; i < argc; i++) {\n"
                "            p = JS_VALUE_GET_STRING(argv[i]);\n"
                "            n = p->len;\n"
                "            if (likely(p->kind == JS_STRING_KIND_NORMAL)) {\n"
                "                const char *src = (const char *)(p + 1);\n"
                "                if (likely(n == 1)) {\n"
                "                    *d++ = src[0];\n"
                "                } else if (n <= 8) {\n"
                "                    for (uint32_t k = 0; k < n; k++)\n"
                "                        d[k] = src[k];\n"
                "                    d += n;\n"
                "                } else {\n"
                "                    memcpy(d, src, n);\n"
                "                    d += n;\n"
                "                }\n"
                "            } else {\n"
                "                memcpy(d, strv(p), n);\n"
                "                d += n;\n"
                "            }\n"
                "        }\n"
                "    } else {\n"
                "        n = p->len << 1;\n"
                "        memcpy(d, strv(p), n);\n"
                "        d += n;\n"
                "        for (i = 0; i < argc; i++) {\n"
                "            p = JS_VALUE_GET_STRING(argv[i]);\n"
                "            n = p->len << 1;\n"
                "            memcpy(d, strv(p), n);\n"
                "            d += n;\n"
                "        }\n"
                "    }"
            )
            new_text = new_text.replace(old_concat, new_concat, 1)

            old_free_str = (
                "        case JS_STRING_KIND_INDIRECT:\n"
                "            js_free_rt(rt, strv(str));\n"
                "            break;\n"
                "        }\n"
                "        js_free_rt(rt, str);"
            )
            if new_text.count(old_free_str) != 1:
                raise ValueError("Expected unique js_free_string0 tail in quickjs-aarch64.c")
            new_free_str = (
                "        case JS_STRING_KIND_INDIRECT:\n"
                "            js_free_rt(rt, strv(str));\n"
                "            break;\n"
                "        }\n"
                "        {\n"
                "            JSMallocBlockHeader *b = container_of(str, JSMallocBlockHeader, user_data);\n"
                "            if (likely(b->u.block_idx != JS_ARENA_FREE_NIL)) {\n"
                "                unsigned int block_idx = b->u.block_idx;\n"
                "                unsigned int block_size_idx = b->block_size_idx;\n"
                "                unsigned int block_size = arena_block_sizes[block_size_idx];\n"
                "                size_t free_size = (size_t)block_size - sizeof(JSMallocBlockHeader) + MALLOC_OVERHEAD;\n"
                "                JSArena *ar = (JSArena *)((uint8_t *)b - (size_t)block_size * block_idx - sizeof(JSArena));\n"
                "                JSMallocState *s = &rt->malloc_state;\n"
                "                if (likely(free_size <= s->malloc_size && ar->n_used_blocks > 1)) {\n"
                "                    s->malloc_count--;\n"
                "                    s->malloc_size -= free_size;\n"
                "                    b->u.free_next = ar->first_free_block;\n"
                "                    ar->first_free_block = block_idx;\n"
                "                    if (unlikely(ar->n_used_blocks == ar->n_blocks))\n"
                "                        list_add(&ar->free_link, &rt->arena_state.free_arena_list[block_size_idx]);\n"
                "                    ar->n_used_blocks--;\n"
                "                    return;\n"
                "                }\n"
                "            }\n"
                "            js_free_rt(rt, str);\n"
                "        }"
            )
            new_text = new_text.replace(old_free_str, new_free_str, 1)
        if path.name == "quickjs-linux-literals.h":
            # Phase 1: pass cached VM tls_base ([x29, #104]) into the 4 hot helpers to eliminate _tlv_get_addr.
            for old_s, new_s, label in (
                (
                    "static _Thread_local FastCtorMeta fast_ctor_cache[256];",
                    "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                    "static _Thread_local FastCtorMeta fast_ctor_cache[256];\n"
                    "#else\n"
                    '_Static_assert(sizeof(FastCtorMeta) * 256 <= 102400, "macOS ARM64 fast_ctor_cache size");\n'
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
                    "    FastCtorMeta *m = &((FastCtorMeta *)((char *)tls_base + 21448))[slot];\n"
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
                    '_Static_assert(sizeof(FastInstOfEntry) * 64 <= 4096, "macOS ARM64 fast_instof_cache size");\n'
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
                    "    return js_fast_instanceof_impl(state->frame->bytecode->realm, state->rt, sp, (FastInstOfEntry *)((char *)tls_base + 2760));\n"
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
                    '_Static_assert(sizeof(FastGetFieldCache) * 32 <= 2304, "macOS ARM64 fg_cache size");\n'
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
                    "    FastGetFieldCache *e = &((FastGetFieldCache *)((char *)tls_base + 6856))[slot];\n"
                    "#endif",
                    "fg_cache use",
                ),
                (
                    "static _Thread_local CLCacheEntry cl_cache[64];",
                    "#ifdef QJS_AARCH64_VM_INSTRUMENT\n"
                    "static _Thread_local CLCacheEntry cl_cache[64];\n"
                    "#else\n"
                    '_Static_assert(sizeof(CLCacheEntry) * 64 <= 12288, "macOS ARM64 cl_cache size");\n'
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
                    "    CLCacheEntry *e = &((CLCacheEntry *)((char *)tls_base + 9160))[((uintptr_t)b >> 4) & 63u];\n"
                    "#endif",
                    "cl_cache use",
                ),
            ):
                if new_text.count(old_s) != 1:
                    raise ValueError(f"Expected unique {label} in quickjs-linux-literals.h")
                new_text = new_text.replace(old_s, new_s, 1)
        new_text = _rewrite_includes(new_text, None)
        if new_text != raw:
            path.write_text(new_text, encoding="utf-8")
        adapted_files[path.name] = sha(path)

    for src_rel, dst_name in STANDALONE_C_SOURCES:
        raw = (source / src_rel).read_text(encoding="utf-8")
        new_text = _rewrite_includes(
            adapt_c_text(raw, inline_counts=inline_counts), (source / src_rel).parent
        )
        dst = output / dst_name
        dst.write_text(new_text, encoding="utf-8")
        adapted_files[dst_name] = sha(dst)

    tls_dst = output / "macos-arm64-tls-ic.c"
    tls_dst.write_text(TLS_IC_C_SOURCE, encoding="utf-8")
    adapted_files[tls_dst.name] = sha(tls_dst)

    return (
        adapted_files,
        sorted(k for k, v in adapted_inc.items() if v is not None),
        dict(sorted(adapted_inc_hashes.items())),
        inline_counts,
    )


SCALAR_CONTROL_SYMBOLS = (
    "JS_FrameOwnBytecodeData",
    "JS_FrameNumberPropertyControl",
    "JS_LinuxCInvokeControl",
    "JS_LinuxDensePopControl",
    "JS_LinuxDensePopLeafControl",
)


def _relax_scalar_control_loads(text):
    """Relax acquire barriers to plain relaxed byte loads on read-mostly scalar control flags.

    Shared ARM64 generators may already emit direct `adrp reg, sym` + `ldrb wreg, [reg, :lo12:sym]`
    or `adrp + add + ldrb [reg, #off]`. Verify every control symbol is present in an allowed
    relaxed form, relax any remaining `adrp + add + ldarb`, and reject residual `ldarb`.
    """
    counts = {}
    for sym in SCALAR_CONTROL_SYMBOLS:
        ldarb_pat = re.compile(
            rf"(    adrp (x\d+), {sym}\n"
            rf"    add \2, \2, :lo12:{sym}\n"
            rf"    )ldarb (w\d+), \[\2\]\n"
        )
        text, n_relaxed = ldarb_pat.subn(r"\1ldrb \3, [\2]\n", text)
        direct_ldrb_pat = re.compile(
            rf"    adrp (x\d+), {sym}\n"
            rf"    ldrb w\d+, \[\1, :lo12:{sym}\]\n"
        )
        n_direct = len(direct_ldrb_pat.findall(text))
        add_ldrb_pat = re.compile(
            rf"    adrp (x\d+), {sym}\n"
            rf"    add \1, \1, :lo12:{sym}\n"
            rf"    ldrb w\d+, \[\1(?:, #[^\]]+)?\]\n"
        )
        n_add = len(add_ldrb_pat.findall(text))
        if n_direct + n_add < 1:
            raise ValueError(
                f"Expected relaxed scalar control load for {sym} in ARM64 VM "
                f"(relaxed={n_relaxed}, direct={n_direct}, add_ldrb={n_add})"
            )
        residual_ldarb = re.compile(
            rf"    adrp (x\d+), {sym}\n(?:    add \1, \1, :lo12:{sym}\n)?    ldarb "
        )
        if residual_ldarb.search(text):
            raise ValueError(f"Residual ldarb on scalar control symbol {sym} in ARM64 VM")
        counts[sym] = (n_relaxed, n_direct, n_add)
    return text, counts


def _rewrite_tls_ic_in_vm(text):
    """Replace Linux .tbss fast-VM IC access with Darwin TLV pointer cached at [x29, #112]."""
    old_save = "#define ARM_VM_SAVE_BYTES (ARM_VM_POLICY_OFF+16)\n"
    if text.count(old_save) != 1:
        raise ValueError("Expected unique ARM_VM_SAVE_BYTES macro in ARM64 VM")
    text = text.replace(old_save, "#define ARM_VM_SAVE_BYTES (ARM_VM_POLICY_OFF+32)\n", 1)

    anchor = ".Lpublication_selected:\n"
    if text.count(anchor) != 1:
        raise ValueError("Expected unique .Lpublication_selected anchor in ARM64 VM")
    tls_init = (
        ".Lpublication_selected:\n"
        "#ifndef QJS_AARCH64_VM_INSTRUMENT\n"
        "    bl qjs_macos_arm64_get_fast_vm_tls\n"
        "    str x0, [x29, #112]\n"
        "#endif\n"
    )
    text = text.replace(anchor, tls_init, 1)

    tls_pat = re.compile(
        r"    mrs (x\d+), tpidr_el0\n"
        r"    add \1, \1, :tprel_hi12:(\.Lfast_(?:leaf|arr_proto|ta_len|num_method|str_method)_ic)\n"
        r"    add \1, \1, :tprel_lo12_nc:\2\n"
    )

    tls_counts = {sym: 0 for sym in TLS_IC_OFFSETS}

    def repl_tls(m):
        reg, sym = m.group(1), m.group(2)
        tls_counts[sym] += 1
        off = TLS_IC_OFFSETS[sym]
        if off == 0:
            return f"    ldr {reg}, [x29, #112]\n"
        return f"    ldr {reg}, [x29, #112]\n    add {reg}, {reg}, #{off}\n"

    text = tls_pat.sub(repl_tls, text)
    for sym, cnt in tls_counts.items():
        if cnt < 1:
            raise ValueError(f"Expected >=1 fast-VM TLS IC access site for {sym}, got {cnt}")
    if ":tprel_hi12:.Lfast_" in text:
        raise ValueError("Residual ELF .Lfast_* TLS relocation in ARM64 VM")

    for old_target, new_target in (
        ("JS_FrameAArch64HostDirectValue", "JS_FrameMacosArm64HostDirectValue"),
        ("JS_FrameAArch64HostValue", "JS_FrameMacosArm64HostValue"),
    ):
        old_tail = f"    b {old_target}\n"
        if text.count(old_tail) != 1:
            raise ValueError(f"Expected unique publication proxy tail call to {old_target}")
        text = text.replace(
            old_tail,
            f"    ldr x4, [x29, #112]\n    b {new_target}\n",
            1,
        )

    # Pass cached tls_base ([x29, #112]) to hot VM C helpers (zero _tlv_get_addr).
    for old_call, reg in (
        ("    b JS_FastConstructCall\n", "x1"),
        ("    bl JS_FastGetField\n", "x1"),
        ("    bl JS_FastInstanceOf\n", "x2"),
        ("    bl JS_FastCompoundLeaf\n", "x6"),
        ("    bl JS_FastGetPrivateField\n", "x1"),
        ("    bl JS_FastPutPrivateField\n", "x1"),
    ):
        if text.count(old_call) < 1:
            raise ValueError(f"Expected call site {old_call.strip()} in ARM64 VM")
        text = text.replace(
            old_call,
            f"#ifndef QJS_AARCH64_VM_INSTRUMENT\n    ldr {reg}, [x29, #112]\n#endif\n{old_call}",
        )
    old_va_call = "    bl JS_LinuxVirtualArgumentsStep\n"
    if text.count(old_va_call) != 1:
        raise ValueError("Expected unique JS_LinuxVirtualArgumentsStep call in ARM64 VM")
    text = text.replace(
        old_va_call,
        "#ifndef QJS_AARCH64_VM_INSTRUMENT\n"
        "    ldr x1, [x29, #112]\n"
        "    bl JS_MacosArm64VirtualArgumentsStep\n"
        "#else\n"
        "    bl JS_LinuxVirtualArgumentsStep\n"
        "#endif\n",
        1,
    )

    old_slow_tail = "    b JS_FrameInterpSlow\n"
    if text.count(old_slow_tail) != 1:
        raise ValueError("Expected unique publication proxy tail call to JS_FrameInterpSlow")
    text = text.replace(old_slow_tail, "    b JS_MacosArm64FastSlowStep\n", 1)

    text, _ = _relax_scalar_control_loads(text)

    # Skip redundant Lproperty_own_try when Lget_field2 sees a non-object (primitive number/string).
    old_nonobj = "    cmp x1, #ARM_CONST_JS_TAG_OBJECT\n    b.ne .Lproperty_method_legacy\n"
    if text.count(old_nonobj) == 1:
        text = text.replace(
            old_nonobj,
            "    cmp x1, #ARM_CONST_JS_TAG_OBJECT\n"
            "    b.eq .Lmac_prop_is_obj\n"
            "    cmp w17, #2\n"
            "    b.eq .Lproperty_method_live\n"
            "    b .Lproperty_method_legacy\n"
            ".Lmac_prop_is_obj:\n",
            1,
        )

    # Fast inline ARM64 path for OP_iterator_close when iterator is already exhausted (JS_UNDEFINED).
    iter_close_anchor = ".Literator_iterator_close:\n"
    if text.count(iter_close_anchor) != 1:
        raise ValueError("Expected unique .Literator_iterator_close anchor in ARM64 VM")
    iter_close_fast = (
        ".Literator_iterator_close:\n"
        "    ldp x0, x1, [x21, #-48]\n"
        "    cmp x1, #ARM_CONST_JS_TAG_UNDEFINED\n"
        "    b.ne .Lmac_iter_close_slow\n"
        "    ldp x2, x3, [x21, #-32]\n"
        "    tbz x3, #63, .Lmac_iter_close_pop\n"
        "    ldur w4, [x2, #ARM_REF_COUNT_OFFSET]\n"
        "    cmp w4, #1\n"
        "    b.le .Lmac_iter_close_slow\n"
        "    sub w4, w4, #1\n"
        "    stur w4, [x2, #ARM_REF_COUNT_OFFSET]\n"
        ".Lmac_iter_close_pop:\n"
        "    sub x21, x21, #48\n"
        "    add x20, x20, #1\n"
        "    ARM_DISPATCH_NEXT 1\n"
        ".Lmac_iter_close_slow:\n"
    )
    text = text.replace(iter_close_anchor, iter_close_fast, 1)
    return text


def _inline_generated_asm_includes(text, output):
    """Inline generated dispatch/publication .inc fragments so Mach-O adaptation is self-contained."""
    for inc_name in (
        "interpreter-aarch64-dispatch.inc",
        "interpreter-aarch64-publication-tables.inc",
        "interpreter-aarch64-publication-proxies.inc",
    ):
        directive = f'#include "{inc_name}"'
        if directive in text:
            inc_text = (output / inc_name).read_text(encoding="utf-8")
            text = text.replace(directive, inc_text)
    return text


def _scan_asm_symbols(text):
    """Collect defined labels, global/hidden symbols, and referenced C symbols in one ARM64 .S file."""
    defined = set()
    extern_or_global = set()
    referenced = set()
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith(("/*", "*", "//", "#")):
            continue
        m = re.fullmatch(r"(\.?[A-Za-z_]\w*):", line)
        if m:
            defined.add(m.group(1))
            continue
        if line.startswith((".globl ", ".global ")):
            rest = line.split(None, 1)[1]
            for sym in rest.split(","):
                s = sym.strip()
                if s:
                    extern_or_global.add(s)
            continue
        if line.startswith(".hidden "):
            for sym in line[8:].split(","):
                s = sym.strip()
                if s:
                    extern_or_global.add(s)
            continue
        if line.startswith("ARM_COMPARE_STAT "):
            continue
        m = re.match(r"^(?:bl|b(?:\.[a-z]{2})?)\s+([A-Za-z_]\w*)$", line)
        if m:
            referenced.add(m.group(1))
            continue
        m = re.match(r"^adrp\s+x\d+,\s*([A-Za-z_]\w*)$", line)
        if m:
            referenced.add(m.group(1))
            continue
        for m in re.finditer(r":lo12:([A-Za-z_]\w*)", line):
            referenced.add(m.group(1))
        for m in re.finditer(r":tprel_(?:hi12|lo12_nc):([A-Za-z_]\w*)", line):
            referenced.add(m.group(1))
        if line.startswith(".quad "):
            for item in line[6:].split(","):
                tok = item.strip()
                if re.fullmatch(r"[A-Za-z_]\w*", tok):
                    referenced.add(tok)
    undefined = referenced - defined
    return defined, extern_or_global, undefined


def _strip_instrument_ifdefs(text):
    """Strip `#ifdef QJS_AARCH64_VM_INSTRUMENT ... #endif` blocks in Release Mach-O output."""
    out = []
    stack = []  # list of (is_inst_block, emitting)
    for raw in text.splitlines():
        s = raw.strip()
        if s == "#ifdef QJS_AARCH64_VM_INSTRUMENT":
            parent_emit = all(e for _, e in stack)
            stack.append((True, False if parent_emit else False))
            continue
        if s == "#ifndef QJS_AARCH64_VM_INSTRUMENT":
            parent_emit = all(e for _, e in stack)
            stack.append((True, parent_emit))
            continue
        if s.startswith(("#ifdef ", "#ifndef ", "#if ")):
            parent_emit = all(e for _, e in stack)
            stack.append((False, parent_emit))
            if parent_emit:
                out.append(raw)
            continue
        if s == "#else":
            if not stack:
                raise ValueError("Unbalanced #else in ARM64 assembly")
            is_inst, cur_emit = stack.pop()
            parent_emit = all(e for _, e in stack)
            if is_inst:
                stack.append((True, parent_emit and not cur_emit))
            else:
                stack.append((False, parent_emit))
                if parent_emit:
                    out.append(raw)
            continue
        if s == "#endif":
            if not stack:
                raise ValueError("Unbalanced #endif in ARM64 assembly")
            is_inst, _ = stack.pop()
            if not is_inst and all(e for _, e in stack):
                out.append(raw)
            continue
        if all(e for _, e in stack):
            out.append(raw)
    if stack:
        raise ValueError("Unclosed #if/#ifdef in ARM64 assembly")
    return "\n".join(out) + "\n"


def _adapt_one_asm(name, text, prefixed_global):
    defined, ext, undef = _scan_asm_symbols(text)
    prefixed = (prefixed_global | ext | undef) - ARM64_RESERVED

    # Collect non-'L' TU-local labels inside .cfi_startproc..endproc so Mach-O never splits atoms.
    cfi_locals = set()
    in_cfi = False
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith(".cfi_startproc"):
            in_cfi = True
        elif line == ".cfi_endproc":
            in_cfi = False
        elif in_cfi:
            m = re.fullmatch(r"([A-Za-z_]\w*):", line)
            if m:
                sym = m.group(1)
                if sym not in prefixed and not sym.startswith("L"):
                    cfi_locals.add(sym)
    cfi_locals -= ARM64_RESERVED

    rename_map = {s: "_" + s for s in prefixed}
    for s in cfi_locals:
        rename_map[s] = "L_" + s
    sym_pattern = (
        re.compile(
            r"(?<![A-Za-z0-9_\\.])(?:"
            + "|".join(map(re.escape, sorted(rename_map, key=len, reverse=True)))
            + r")(?![A-Za-z0-9_])"
        )
        if rename_map
        else None
    )

    def rewrite_syms(line):
        if sym_pattern is None:
            return line
        return sym_pattern.sub(lambda m: rename_map[m.group(0)], line)

    out_lines = []
    skip_section = False
    in_cfi = False
    cfi_has_frame = False
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith(("/*", "*", "//")):
            out_lines.append(line)
            continue
        if line.startswith("#"):
            line = line.replace(
                "!defined(__aarch64__) || !defined(__linux__)",
                "!defined(__aarch64__) || (!defined(__linux__) && !defined(__APPLE__))",
            )
            out_lines.append(line)
            continue
        if line == ".text":
            skip_section = False
            out_lines.append(".section " + ASM_SECTION_MAP[".text"])
            continue
        if line.startswith(".section "):
            m = re.match(r"\.section\s+([^,\s]+)", line)
            if not m:
                raise ValueError("Cannot parse ELF .section directive: " + line)
            sec_name = m.group(1)
            if sec_name in DROP_SECTIONS:
                skip_section = True
                continue
            skip_section = False
            if sec_name not in ASM_SECTION_MAP:
                raise ValueError(f"Unmapped ELF ARM64 ASM section for Mach-O in {name}: {sec_name}")
            out_lines.append(".section " + ASM_SECTION_MAP[sec_name])
            continue
        if skip_section:
            continue
        if line.startswith((".type ", ".size ")):
            continue
        if line.startswith(".hidden "):
            for sym in line[8:].split(","):
                s = sym.strip()
                if s and s in defined:
                    out_lines.append(".private_extern _" + s)
            continue
        if line.startswith((".globl ", ".global ")):
            rest = line.split(None, 1)[1]
            for sym in rest.split(","):
                s = sym.strip()
                if s:
                    out_lines.append(".globl _" + s)
            continue
        if line.startswith((".asciz ", "ARM_COMPARE_STAT ")):
            out_lines.append(line)
            continue

        if line.startswith(".cfi_startproc"):
            in_cfi = True
            cfi_has_frame = False
            out_lines.append(line)
            continue
        if line == ".cfi_endproc":
            in_cfi = False
            cfi_has_frame = False
            out_lines.append(line)
            continue
        if in_cfi and line.startswith((".cfi_def_cfa", ".cfi_offset", ".cfi_adjust_cfa")):
            cfi_has_frame = True
            out_lines.append(line)
            continue

        # Convert ELF .L local labels to Mach-O L local labels (preserving \@ macro suffixes).
        line = re.sub(r"(?<![A-Za-z0-9_])\.L([A-Za-z0-9_\\@]+)", r"L\1", line)

        # Rewrite macro parameter adrp/:lo12: (e.g. ARM_COMPARE_STAT \symbol).
        line = re.sub(r"\badrp\s+(x\d+),\s*\\(\w+)$", r"adrp \1, _\\\2@PAGE", line)
        line = re.sub(r":lo12:\\(\w+)", r"_\\\1@PAGEOFF", line)

        # Rewrite symbol names (adding '_' prefix for global/extern symbols).
        line = rewrite_syms(line)

        # Convert ARM64 ELF page/lo12 relocations to Mach-O @PAGE / @PAGEOFF.
        line = re.sub(
            r"\badrp\s+(x\d+),\s*([A-Za-z_][A-Za-z0-9_]*)$",
            r"adrp \1, \2@PAGE",
            line,
        )
        line = re.sub(
            r":lo12:([A-Za-z_][A-Za-z0-9_]*)",
            r"\1@PAGEOFF",
            line,
        )

        # Split multi-entry frameless leaf procedures at global labels so each Mach-O atom has its own FDE.
        if in_cfi and not cfi_has_frame and re.fullmatch(r"_[A-Za-z0-9_]+:", line):
            out_lines.append(".cfi_endproc")
            out_lines.append(line)
            out_lines.append(".cfi_startproc")
            continue

        out_lines.append(line)

    rendered = "\n".join(out_lines) + "\n"

    # Verify zero non-L labels inside any CFI procedure.
    in_cfi = False
    for check_line in out_lines:
        if check_line.startswith(".cfi_startproc"):
            in_cfi = True
        elif check_line == ".cfi_endproc":
            in_cfi = False
        elif in_cfi:
            m = re.fullmatch(r"([A-Za-z_]\w*):", check_line)
            if m and not m.group(1).startswith("L"):
                raise ValueError(f"Non-local Mach-O label {m.group(1)!r} inside CFI in {name}")

    for forbidden in (
        "%progbits",
        "@progbits",
        "%nobits",
        "%function",
        "%object",
        ":lo12:",
        ":tprel_",
        "tpidr_el0",
        ".size ",
        ".type ",
        ".hidden ",
    ):
        if forbidden in rendered:
            raise ValueError(f"ELF directive/token {forbidden!r} leaked into Mach-O ARM64 {name}")
    return rendered


def adapt_asm_files(source, output):
    """Translate generated and standalone ARM64 ELF assembly files to Darwin Mach-O."""
    vm_name = "interpreter-aarch64-number-dataflow.S"
    vm_raw = (output / vm_name).read_text(encoding="utf-8")
    vm_raw = _inline_generated_asm_includes(vm_raw, output)
    vm_raw = _rewrite_tls_ic_in_vm(vm_raw)
    vm_raw = _strip_instrument_ifdefs(vm_raw)

    raw_texts = {vm_name: vm_raw}
    for src_rel, dst_name in STANDALONE_ASM_SOURCES:
        txt = (source / src_rel).read_text(encoding="utf-8")
        raw_texts[dst_name] = _strip_instrument_ifdefs(txt)

    # Gather cross-TU symbols across all adapted assembly files.
    prefixed_global = set()
    for txt in raw_texts.values():
        _, ext, undef = _scan_asm_symbols(txt)
        prefixed_global |= ext | undef
    prefixed_global -= ARM64_RESERVED

    asm_hashes = {}
    for name, txt in raw_texts.items():
        rendered = _adapt_one_asm(name, txt, prefixed_global)
        if name == vm_name:
            old_vm = ".p2align 6\n.globl _JS_FrameInterp\n"
            if rendered.count(old_vm) != 1:
                raise ValueError("Expected unique .p2align 6 before _JS_FrameInterp")
            rendered = rendered.replace(old_vm, ".p2align 7\n.globl _JS_FrameInterp\n", 1)
            old_cvm = ".section __TEXT,__qjs_cvm,regular,pure_instructions\n.p2align 4\n"
            if rendered.count(old_cvm) != 1:
                raise ValueError("Expected unique .p2align 4 for __TEXT,__qjs_cvm")
            rendered = rendered.replace(
                old_cvm, ".section __TEXT,__qjs_cvm,regular,pure_instructions\n.p2align 7\n", 1
            )
        dst = output / name
        dst.write_text(rendered, encoding="utf-8")
        asm_hashes[name] = sha(dst)
    return asm_hashes, sorted(prefixed_global)


def adapt_all(source, output):
    source, output = Path(source).resolve(), Path(output).resolve()
    c_hashes, copied_incs, inc_hashes, inline_counts = adapt_c_tree(source, output)
    # Pregen builds also need these generated C includes, which require no adaptation.
    vm_receipt = json.loads((output / "VM.json").read_text(encoding="utf-8"))
    c_includes = {
        "interpreter-aarch64-dispatch-c.inc": vm_receipt["c_dispatch_sha256"],
        "interpreter-aarch64-complete-ops.inc": vm_receipt["extended_calls"]["semantic_ops_sha256"],
    }
    for name, expected in c_includes.items():
        if sha(output / name) != expected:
            raise ValueError(f"Generated C include does not match VM receipt: {name}")
    c_hashes.update(c_includes)
    asm_hashes, prefixed_syms = adapt_asm_files(source, output)
    record = dict(
        schema=1,
        target="macos-arm64-macho",
        c_files=c_hashes,
        adapted_includes=copied_incs,
        adapted_include_files=inc_hashes,
        asm_files=asm_hashes,
        hot_inline_counts=inline_counts,
        prefixed_symbol_count=len(prefixed_syms),
    )
    (output / "MACOS-ADAPT.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(
        "MACOS ARM64 MACH-O ADAPTED",
        len(c_hashes),
        "C/H files,",
        len(copied_incs),
        "includes,",
        len(asm_hashes),
        "ASM files",
    )
    return record
