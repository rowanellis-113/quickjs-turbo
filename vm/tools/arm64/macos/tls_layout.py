"""Single source of truth for the unified macOS ARM64 Darwin TLV layout.

Consolidates all hot _Thread_local caches into one struct (QJSMacosArm64FastVMTLS)
accessed via a single __attribute__((const)) getter or the VM's cached tls_base
register slot ([x29, #112]), preventing Apple Clang GlobalOpt TLV scalarization.
The shared anchor pointer slot uses its real pointer type (`struct JSFrameSharedAnchor *`),
and every opaque typed cache slot is backed by 16-byte-aligned raw unsigned char
storage whose consumer struct definition carries `__attribute__((__may_alias__))`
together with compile-time size and alignment assertions.
"""

# (field_name, c_type, count_or_none, elem_size, align, asm_label_or_none)
TLS_SLOTS = (
    ("leaf_ic", "uint8_t", 2048, 1, 1, ".Lfast_leaf_ic"),
    ("arr_proto_ic", "uint8_t", 64, 1, 1, ".Lfast_arr_proto_ic"),
    ("ta_len_ic", "uint8_t", 128, 1, 1, ".Lfast_ta_len_ic"),
    ("shared_top", "struct JSFrameSharedAnchor *", None, 8, 8, None),
    ("num_method_ic", "uint8_t", 256, 1, 1, ".Lfast_num_method_ic"),
    ("str_method_ic", "uint8_t", 256, 1, 1, ".Lfast_str_method_ic"),
    ("fg_cache", "unsigned char", 2304, 1, 16, None),
    ("cl_cache", "unsigned char", 12288, 1, 16, None),
    ("regexp_empty_cache", "unsigned char", 192, 1, 16, None),
    ("linux_re_empty_cache", "unsigned char", 192, 1, 16, None),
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
    return qjs_macos_arm64_get_shared_slot();
}
"""


def render_tls_header():
    lines = [
        "/* Auto-generated macOS ARM64 unified Darwin TLV slot offsets and accessors. MIT. */",
        "#ifndef QJS_MACOS_ARM64_TLS_IC_H",
        "#define QJS_MACOS_ARM64_TLS_IC_H",
        "",
        "#include <stddef.h>",
        "",
        "struct JSFrameSharedAnchor;",
        "",
        'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));',
        'extern struct JSFrameSharedAnchor **qjs_macos_arm64_get_shared_slot(void) __attribute__((visibility("hidden"), const));',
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
            "#define QJS_MACOS_TLS_PTR(base, off, type) \\",
            "    ((type *)((unsigned char *)(base) + (off)))",
            "#define QJS_MACOS_TLS_GLOBAL_PTR(off, type) \\",
            "    ((type *)((unsigned char *)qjs_macos_arm64_get_fast_vm_tls() + (off)))",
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
        fields.append(f"{decl:<56s}/* {TLS_SIZES[name]} B @ {TLS_OFFSETS[name]} (align {align}) */")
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
        "#include <pthread.h>\n"
        "#include <stdatomic.h>\n"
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
        "static _Thread_local QJSMacosArm64FastVMTLS qjs_macos_arm64_fast_vm_tls;\n"
        "/* Fast single-owner TSD cache eliminating dyld _tlv_get_addr calls on the hot JS thread.\n"
        " * States: 0 = uninit, 1 = claiming, 2 = retired (owner exited), >=8 (8B-aligned) = live owner TSD. */\n"
        "static _Atomic(uintptr_t) qjs_macos_arm64_tls_owner_tsd;\n"
        "static QJSMacosArm64FastVMTLS *qjs_macos_arm64_tls_owner_ptr;\n"
        "static pthread_key_t qjs_macos_arm64_tls_dtor_key;\n"
        "static _Atomic(int) qjs_macos_arm64_tls_key_created;\n\n"
        "static void qjs_macos_arm64_tls_owner_dtor(void *arg)\n"
        "{\n"
        "    (void)arg;\n"
        "    atomic_store_explicit(&qjs_macos_arm64_tls_owner_tsd, 2u, memory_order_release);\n"
        "}\n\n"
        "static __attribute__((destructor)) void qjs_macos_arm64_tls_lib_fini(void)\n"
        "{\n"
        "    if (atomic_exchange_explicit(&qjs_macos_arm64_tls_key_created, 0, memory_order_acq_rel)) {\n"
        "        atomic_store_explicit(&qjs_macos_arm64_tls_owner_tsd, 2u, memory_order_release);\n"
        "        pthread_key_delete(qjs_macos_arm64_tls_dtor_key);\n"
        "    }\n"
        "}\n\n"
        "static inline uintptr_t qjs_macos_arm64_read_tsd(void)\n"
        "{\n"
        "    uintptr_t tsd;\n"
        '    __asm__("mrs %0, tpidrro_el0" : "=r"(tsd));\n'
        "    return tsd & ~(uintptr_t)7u;\n"
        "}\n\n"
        "static __attribute__((noinline)) QJSMacosArm64FastVMTLS *qjs_macos_arm64_get_tls_slow(uintptr_t tsd)\n"
        "{\n"
        "    QJSMacosArm64FastVMTLS *p = &qjs_macos_arm64_fast_vm_tls;\n"
        "    uintptr_t expected = 0u;\n"
        "    if (tsd >= 8u &&\n"
        "        atomic_compare_exchange_strong_explicit(&qjs_macos_arm64_tls_owner_tsd, &expected, 1u,\n"
        "                                                memory_order_acq_rel, memory_order_relaxed)) {\n"
        "        if (pthread_key_create(&qjs_macos_arm64_tls_dtor_key, qjs_macos_arm64_tls_owner_dtor) == 0) {\n"
        "            atomic_store_explicit(&qjs_macos_arm64_tls_key_created, 1, memory_order_release);\n"
        "            if (pthread_setspecific(qjs_macos_arm64_tls_dtor_key, (void *)1) == 0) {\n"
        "                qjs_macos_arm64_tls_owner_ptr = p;\n"
        "                atomic_store_explicit(&qjs_macos_arm64_tls_owner_tsd, tsd, memory_order_release);\n"
        "            } else {\n"
        "                atomic_store_explicit(&qjs_macos_arm64_tls_owner_tsd, 2u, memory_order_release);\n"
        "            }\n"
        "        } else {\n"
        "            atomic_store_explicit(&qjs_macos_arm64_tls_owner_tsd, 2u, memory_order_release);\n"
        "        }\n"
        "    }\n"
        "    return p;\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) void *qjs_macos_arm64_get_fast_vm_tls(void)\n'
        "{\n"
        "    uintptr_t tsd = qjs_macos_arm64_read_tsd();\n"
        "    if (__builtin_expect(atomic_load_explicit(&qjs_macos_arm64_tls_owner_tsd, memory_order_acquire) == tsd, 1))\n"
        "        return qjs_macos_arm64_tls_owner_ptr;\n"
        "    return qjs_macos_arm64_get_tls_slow(tsd);\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) struct JSFrameSharedAnchor **qjs_macos_arm64_get_shared_slot(void)\n'
        "{\n"
        "    uintptr_t tsd = qjs_macos_arm64_read_tsd();\n"
        "    if (__builtin_expect(atomic_load_explicit(&qjs_macos_arm64_tls_owner_tsd, memory_order_acquire) == tsd, 1))\n"
        "        return &qjs_macos_arm64_tls_owner_ptr->shared_top;\n"
        "    return &qjs_macos_arm64_get_tls_slow(tsd)->shared_top;\n"
        "}\n"
    )
