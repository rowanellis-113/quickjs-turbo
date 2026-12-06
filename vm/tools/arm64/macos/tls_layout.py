"""Single source of truth for the unified macOS ARM64 Darwin TLV layout.

Consolidates all hot _Thread_local caches into one struct (QJSMacosArm64FastVMTLS)
accessed via a single __attribute__((const)) getter or the VM's cached tls_base
register slot ([x29, #112]), preventing Apple Clang GlobalOpt TLV scalarization.
"""

# (field_name, c_type, count_or_none, elem_size, align, asm_label_or_none)
TLS_SLOTS = (
    ("leaf_ic", "uint8_t", 2048, 1, 1, ".Lfast_leaf_ic"),
    ("arr_proto_ic", "uint8_t", 64, 1, 1, ".Lfast_arr_proto_ic"),
    ("ta_len_ic", "uint8_t", 128, 1, 1, ".Lfast_ta_len_ic"),
    ("shared_top", "void *", None, 8, 8, None),
    ("num_method_ic", "uint8_t", 256, 1, 1, ".Lfast_num_method_ic"),
    ("str_method_ic", "uint8_t", 256, 1, 1, ".Lfast_str_method_ic"),
    ("fast_instof_cache", "uint64_t", 512, 8, 8, None),
    ("fg_cache", "uint64_t", 288, 8, 8, None),
    ("cl_cache", "uint64_t", 1536, 8, 8, None),
    ("fast_ctor_cache", "uint64_t", 12800, 8, 8, None),
    ("priv_field_cache", "uint64_t", 768, 8, 8, None),
    ("str_key_cache", "uint64_t", 1024, 8, 8, None),
    ("str_atom_cache", "uint64_t", 768, 8, 8, None),
    ("regexp_empty_cache", "uint64_t", 16, 8, 8, None),
    ("linux_re_empty_cache", "uint64_t", 16, 8, 8, None),
    ("va_cache", "uint64_t", 192, 8, 8, None),
    ("json_decline_tok", "uint64_t", 4, 8, 8, None),
)


def _compute_layout():
    offsets = {}
    sizes = {}
    asm_offsets = {}
    cursor = 0
    for name, _ctype, count, elem_size, align, asm_label in TLS_SLOTS:
        cursor = (cursor + align - 1) & ~(align - 1)
        offsets[name] = cursor
        byte_size = elem_size * (count if count is not None else 1)
        sizes[name] = byte_size
        if asm_label is not None:
            asm_offsets[asm_label] = cursor
        cursor += byte_size
    return offsets, sizes, asm_offsets


TLS_OFFSETS, TLS_SIZES, TLS_IC_OFFSETS = _compute_layout()

SHARED_TLS_MACOS_INC = """/* Shared thread-local anchor slot unified with QJSMacosArm64FastVMTLS. MIT. */
#include "macos-arm64-tls-ic.h"
static SHARED_INLINE JSFrameSharedAnchor **js_frame_shared_slot(void)
{
    return (JSFrameSharedAnchor **)qjs_macos_arm64_get_shared_slot();
}
"""

VA_CACHE_STRUCT_DECL = """    typedef struct QJSMacosArm64VaCache {
        JSFunctionBytecode *caller;
        JSContext *ctx;
        JSShape *recv_shape;
        JSObject *holder;
        JSShape *holder_shape;
        uint32_t method_slot;
        JSAtom method_atom;
        uint8_t proto_depth;
        uint64_t epoch;
        JSObject *function;
        JSObject *apply;
        JSFunctionBytecode *callee_b;
    } QJSMacosArm64VaCache;
    _Static_assert(sizeof(QJSMacosArm64VaCache) * 16 <= QJS_MACOS_TLS_SIZE_VA_CACHE,
                   "macOS ARM64 va_cache size");"""


def render_tls_header():
    lines = [
        "/* Auto-generated macOS ARM64 unified Darwin TLV slot offsets and accessors. MIT. */",
        "#ifndef QJS_MACOS_ARM64_TLS_IC_H",
        "#define QJS_MACOS_ARM64_TLS_IC_H",
        "",
        'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));',
        'extern void **qjs_macos_arm64_get_shared_slot(void) __attribute__((visibility("hidden"), const));',
        "",
    ]
    for name, _ctype, _count, _elem_size, _align, _asm_label in TLS_SLOTS:
        upper = name.upper()
        lines.append(f"#define QJS_MACOS_TLS_OFF_{upper} {TLS_OFFSETS[name]}u")
        lines.append(f"#define QJS_MACOS_TLS_SIZE_{upper} {TLS_SIZES[name]}u")
    lines.extend(
        [
            "",
            "#define QJS_MACOS_TLS_PTR(base, off, type) ((type *)((char *)(base) + (off)))",
            "#define QJS_MACOS_TLS_GLOBAL_PTR(off, type) \\",
            "    ((type *)((char *)qjs_macos_arm64_get_fast_vm_tls() + (off)))",
            "",
            "#endif /* QJS_MACOS_ARM64_TLS_IC_H */",
            "",
        ]
    )
    return "\n".join(lines)


def render_tls_source():
    fields = []
    checks = []
    for name, ctype, count, _elem_size, _align, _asm_label in TLS_SLOTS:
        upper = name.upper()
        if count is None:
            decl = f"    {ctype}{name};" if ctype.endswith("*") else f"    {ctype} {name};"
        else:
            decl = f"    {ctype} {name}[{count}];"
        fields.append(f"{decl:<42s}/* {TLS_SIZES[name]} B @ {TLS_OFFSETS[name]} */")
        if TLS_OFFSETS[name] > 0:
            checks.append(
                f"offsetof(QJSMacosArm64FastVMTLS, {name}) == QJS_MACOS_TLS_OFF_{upper}"
            )
    fields_block = "\n".join(fields)
    checks_block = " &&\n                   ".join(checks)
    return (
        "/* Thread-local fast-VM inline caches and shared anchor slot for macOS ARM64 (Darwin TLV). MIT. */\n"
        "#include <stddef.h>\n"
        "#include <stdint.h>\n"
        '#include "macos-arm64-tls-ic.h"\n\n'
        "typedef struct QJSMacosArm64FastVMTLS {\n"
        f"{fields_block}\n"
        "} QJSMacosArm64FastVMTLS;\n\n"
        f"_Static_assert({checks_block},\n"
        '               "macOS ARM64 fast-VM TLS slot offset contract");\n\n'
        "static _Thread_local QJSMacosArm64FastVMTLS qjs_macos_arm64_fast_vm_tls;\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) void *qjs_macos_arm64_get_fast_vm_tls(void)\n'
        "{\n"
        "    return &qjs_macos_arm64_fast_vm_tls;\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) void **qjs_macos_arm64_get_shared_slot(void)\n'
        "{\n"
        "    return &qjs_macos_arm64_fast_vm_tls.shared_top;\n"
        "}\n"
    )
