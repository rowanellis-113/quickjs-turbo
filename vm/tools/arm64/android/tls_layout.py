"""Single source of truth for the Android ARM64 fast-VM TLS IC layout.

Consolidates the five hot ASM fast-VM inline caches into one 64-byte aligned
_Thread_local struct (QJSAndroidArm64FastVMTLS) accessed once per VM activation
via qjs_android_arm64_get_fast_vm_tls() and cached at [x29, #112]. This removes
all ELF local-exec (:tprel_*) relocations so static libqjs.a links cleanly into
both -fPIC Android JNI shared libraries and -fPIE executables across API 21..28
(emutls) and API 29+ (native ELF TLSDESC), while satisfying Bionic ARM64's
64-byte PT_TLS minimum alignment requirement.
"""

TLS_SLOTS = (
    ("leaf_ic", "uint8_t", 2048, 1, 16, ".Lfast_leaf_ic"),
    ("arr_proto_ic", "uint8_t", 64, 1, 16, ".Lfast_arr_proto_ic"),
    ("ta_len_ic", "uint8_t", 128, 1, 16, ".Lfast_ta_len_ic"),
    ("num_method_ic", "uint8_t", 256, 1, 16, ".Lfast_num_method_ic"),
    ("str_method_ic", "uint8_t", 256, 1, 16, ".Lfast_str_method_ic"),
)


def _compute_layout():
    offsets = {}
    sizes = {}
    asm_offsets = {}
    cursor = 0
    for name, _ctype, count, elem_size, align, asm_label in TLS_SLOTS:
        cursor = (cursor + align - 1) & ~(align - 1)
        offsets[name] = cursor
        byte_size = elem_size * count
        sizes[name] = byte_size
        asm_offsets[asm_label] = cursor
        cursor += byte_size
    return offsets, sizes, asm_offsets


TLS_OFFSETS, TLS_SIZES, TLS_IC_OFFSETS = _compute_layout()


def render_tls_header():
    lines = [
        "/* Auto-generated Android ARM64 PIC-safe fast-VM TLS IC offsets. MIT. */",
        "#ifndef QJS_ANDROID_ARM64_TLS_IC_H",
        "#define QJS_ANDROID_ARM64_TLS_IC_H",
        "",
        'extern void *qjs_android_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));',
        "",
    ]
    for name, _ctype, _count, _elem_size, _align, _asm_label in TLS_SLOTS:
        upper = name.upper()
        lines.append(f"#define QJS_ANDROID_TLS_OFF_{upper} {TLS_OFFSETS[name]}u")
        lines.append(f"#define QJS_ANDROID_TLS_SIZE_{upper} {TLS_SIZES[name]}u")
    lines.extend(["", "#endif /* QJS_ANDROID_ARM64_TLS_IC_H */", ""])
    return "\n".join(lines)


def render_tls_source():
    fields = []
    checks = []
    for name, ctype, count, _elem_size, _align, _asm_label in TLS_SLOTS:
        upper = name.upper()
        decl = f"    {ctype} {name}[{count}];"
        fields.append(f"{decl:<34s}/* {TLS_SIZES[name]} B @ {TLS_OFFSETS[name]} */")
        if TLS_OFFSETS[name] > 0:
            checks.append(
                f"offsetof(QJSAndroidArm64FastVMTLS, {name}) == QJS_ANDROID_TLS_OFF_{upper}"
            )
    fields_block = "\n".join(fields)
    checks_block = " &&\n                   ".join(checks)
    return (
        "/* Thread-local fast-VM inline caches for Android ARM64 (PIC-safe Bionic TLS). MIT. */\n"
        "#include <stddef.h>\n"
        "#include <stdint.h>\n"
        '#include "android-arm64-tls-ic.h"\n'
        "\n"
        "typedef struct QJSAndroidArm64FastVMTLS {\n"
        f"{fields_block}\n"
        "} QJSAndroidArm64FastVMTLS;\n"
        "\n"
        f"_Static_assert({checks_block},\n"
        '               "Android ARM64 fast-VM TLS IC layout mismatch");\n'
        "\n"
        "/* 64-byte alignment keeps hot ICs cache-line aligned and satisfies ARM64 Bionic PT_TLS >= 64. */\n"
        "static _Alignas(64) _Thread_local QJSAndroidArm64FastVMTLS qjs_android_arm64_fast_vm_tls;\n"
        "\n"
        '__attribute__((visibility("hidden"), const, noinline))\n'
        "void *qjs_android_arm64_get_fast_vm_tls(void)\n"
        "{\n"
        "    return &qjs_android_arm64_fast_vm_tls;\n"
        "}\n"
    )
