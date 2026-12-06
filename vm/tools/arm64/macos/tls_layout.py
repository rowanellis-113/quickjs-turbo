"""Single source of truth for the unified macOS ARM64 Darwin TLV layout.

Consolidates all hot _Thread_local caches into one struct (QJSMacosArm64FastVMTLS)
accessed via a single __attribute__((const)) getter or the VM's cached tls_base
register slot ([x29, #112]), preventing Apple Clang GlobalOpt TLV scalarization.
All typed cache slots are backed by 16-byte-aligned raw unsigned char storage and
accessed through __attribute__((__may_alias__)) typedefs with compile-time size
and alignment assertions so strict aliasing and ThinLTO remain sound.
"""

# (field_name, c_type, count_or_none, elem_size, align, asm_label_or_none)
TLS_SLOTS = (
    ("leaf_ic", "uint8_t", 2048, 1, 1, ".Lfast_leaf_ic"),
    ("arr_proto_ic", "uint8_t", 64, 1, 1, ".Lfast_arr_proto_ic"),
    ("ta_len_ic", "uint8_t", 128, 1, 1, ".Lfast_ta_len_ic"),
    ("shared_top", "unsigned char", 8, 1, 8, None),
    ("num_method_ic", "uint8_t", 256, 1, 1, ".Lfast_num_method_ic"),
    ("str_method_ic", "uint8_t", 256, 1, 1, ".Lfast_str_method_ic"),
    ("fast_instof_cache", "unsigned char", 4096, 1, 16, None),
    ("fg_cache", "unsigned char", 2304, 1, 16, None),
    ("cl_cache", "unsigned char", 12288, 1, 16, None),
    ("fast_ctor_cache", "unsigned char", 102400, 1, 16, None),
    ("priv_field_cache", "unsigned char", 6144, 1, 16, None),
    ("str_key_cache", "unsigned char", 8192, 1, 16, None),
    ("str_atom_cache", "unsigned char", 6144, 1, 16, None),
    ("regexp_empty_cache", "unsigned char", 128, 1, 16, None),
    ("linux_re_empty_cache", "unsigned char", 128, 1, 16, None),
    ("va_cache", "unsigned char", 1536, 1, 16, None),
    ("json_decline_tok", "unsigned char", 32, 1, 16, None),
)


def _compute_layout():
    offsets = {}
    sizes = {}
    aligns = {}
    asm_offsets = {}
    cursor = 0
    for name, _ctype, count, elem_size, align, asm_label in TLS_SLOTS:
        cursor = (cursor + align - 1) & ~(align - 1)
        offsets[name] = cursor
        byte_size = elem_size * (count if count is not None else 1)
        sizes[name] = byte_size
        aligns[name] = align
        if asm_label is not None:
            asm_offsets[asm_label] = cursor
        cursor += byte_size
    return offsets, sizes, aligns, asm_offsets


TLS_OFFSETS, TLS_SIZES, TLS_ALIGNS, TLS_IC_OFFSETS = _compute_layout()

SHARED_TLS_MACOS_INC = """/* Shared thread-local anchor slot unified with QJSMacosArm64FastVMTLS. MIT. */
#include "macos-arm64-tls-ic.h"
QJS_MACOS_TLS_ASSERT_SLOT(JSFrameSharedAnchor *, 1, QJS_MACOS_TLS_SIZE_SHARED_TOP,
                          QJS_MACOS_TLS_ALIGN_SHARED_TOP, "macOS ARM64 shared_top layout");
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
    QJS_MACOS_TLS_TYPEDEF(QJSMacosArm64VaCache, QJSMacosTlsVaCache);
    QJS_MACOS_TLS_ASSERT_SLOT(QJSMacosArm64VaCache, 16, QJS_MACOS_TLS_SIZE_VA_CACHE,
                              QJS_MACOS_TLS_ALIGN_VA_CACHE, "macOS ARM64 va_cache layout");"""


def render_tls_header():
    lines = [
        "/* Auto-generated macOS ARM64 unified Darwin TLV slot offsets and accessors. MIT. */",
        "#ifndef QJS_MACOS_ARM64_TLS_IC_H",
        "#define QJS_MACOS_ARM64_TLS_IC_H",
        "",
        "#include <stddef.h>",
        "",
        'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));',
        'extern void **qjs_macos_arm64_get_shared_slot(void) __attribute__((visibility("hidden"), const));',
        "",
    ]
    for name, _ctype, _count, _elem_size, _align, _asm_label in TLS_SLOTS:
        upper = name.upper()
        lines.append(f"#define QJS_MACOS_TLS_OFF_{upper} {TLS_OFFSETS[name]}u")
        lines.append(f"#define QJS_MACOS_TLS_SIZE_{upper} {TLS_SIZES[name]}u")
        lines.append(f"#define QJS_MACOS_TLS_ALIGN_{upper} {TLS_ALIGNS[name]}u")
    lines.extend(
        [
            "",
            "#define QJS_MACOS_TLS_ASSERT_SLOT(type, count, slot_size, slot_align, msg) \\",
            "    _Static_assert(sizeof(type) * (size_t)(count) <= (size_t)(slot_size) && \\",
            "                       _Alignof(type) <= (size_t)(slot_align) && \\",
            "                       ((size_t)(slot_align) % _Alignof(type)) == 0, \\",
            "                   msg)",
            "#define QJS_MACOS_TLS_TYPEDEF(type, alias_name) \\",
            "    typedef type __attribute__((__may_alias__)) alias_name",
            "#define QJS_MACOS_TLS_PTR(base, off, alias_type) \\",
            "    ((alias_type *)((unsigned char *)(base) + (off)))",
            "#define QJS_MACOS_TLS_GLOBAL_PTR(off, alias_type) \\",
            "    ((alias_type *)((unsigned char *)qjs_macos_arm64_get_fast_vm_tls() + (off)))",
            "",
            "#endif /* QJS_MACOS_ARM64_TLS_IC_H */",
            "",
        ]
    )
    return "\n".join(lines)


def render_tls_source():
    fields = []
    checks = []
    for name, ctype, count, _elem_size, align, _asm_label in TLS_SLOTS:
        upper = name.upper()
        align_prefix = f"_Alignas({align}) " if align > 1 else ""
        if count is None:
            decl = (
                f"    {align_prefix}{ctype}{name};"
                if ctype.endswith("*")
                else f"    {align_prefix}{ctype} {name};"
            )
        else:
            decl = f"    {align_prefix}{ctype} {name}[{count}];"
        fields.append(f"{decl:<52s}/* {TLS_SIZES[name]} B @ {TLS_OFFSETS[name]} (align {align}) */")
        checks.append(f"offsetof(QJSMacosArm64FastVMTLS, {name}) == QJS_MACOS_TLS_OFF_{upper}")
        checks.append(
            f"sizeof(((QJSMacosArm64FastVMTLS *)0)->{name}) == QJS_MACOS_TLS_SIZE_{upper}"
        )
        if align > 1:
            checks.append(f"(QJS_MACOS_TLS_OFF_{upper} % QJS_MACOS_TLS_ALIGN_{upper}) == 0")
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
        '               "macOS ARM64 fast-VM TLS slot layout contract");\n'
        "_Static_assert(_Alignof(QJSMacosArm64FastVMTLS) >= 16,\n"
        '               "macOS ARM64 fast-VM TLS struct alignment");\n\n'
        "static _Thread_local QJSMacosArm64FastVMTLS qjs_macos_arm64_fast_vm_tls;\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) void *qjs_macos_arm64_get_fast_vm_tls(void)\n'
        "{\n"
        "    return &qjs_macos_arm64_fast_vm_tls;\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) void **qjs_macos_arm64_get_shared_slot(void)\n'
        "{\n"
        "    return (void **)(unsigned char *)&qjs_macos_arm64_fast_vm_tls.shared_top;\n"
        "}\n"
    )
