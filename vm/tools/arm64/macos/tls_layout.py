"""Single source of truth for the unified macOS ARM64 Darwin TLV layout.

Consolidates all hot _Thread_local caches (ASM fast-VM ICs, shared C-call anchor
slot, FastGetField/CompoundLeaf caches, and RegExp/framework caches) into one
64-byte aligned _Thread_local struct (QJSMacosArm64FastVMTLS) accessed via a
lock-free 4-slot reclaimable tpidrro_el0 TSD cache or the VM's cached tls_base
register slot ([x29, #112]), preventing Apple Clang GlobalOpt TLV scalarization
and eliminating dyld _tlv_get_addr overhead across main + worker JS threads.
"""

# (field_name, c_type, count_or_none, elem_size, align, asm_label_or_none)
TLS_SLOTS = (
    ("leaf_ic", "uint8_t", 2048, 1, 16, ".Lfast_leaf_ic"),
    ("arr_proto_ic", "uint8_t", 64, 1, 16, ".Lfast_arr_proto_ic"),
    ("ta_len_ic", "uint8_t", 128, 1, 16, ".Lfast_ta_len_ic"),
    ("shared_top", "struct JSFrameSharedAnchor *", None, 8, 8, None),
    ("num_method_ic", "uint8_t", 256, 1, 16, ".Lfast_num_method_ic"),
    ("str_method_ic", "uint8_t", 256, 1, 16, ".Lfast_str_method_ic"),
    ("fg_cache", "unsigned char", 2304, 1, 16, None),
    ("cl_cache", "unsigned char", 12288, 1, 16, None),
    ("regexp_empty_cache", "unsigned char", 192, 1, 16, None),
    ("linux_re_empty_cache", "unsigned char", 192, 1, 16, None),
    ("regexp_test_cache", "unsigned char", 64, 1, 16, None),
    ("for_in_proto_cache", "unsigned char", 48, 1, 16, None),
    ("array_slice_cache", "unsigned char", 80, 1, 16, None),
    ("array_iter_cache", "unsigned char", 80, 1, 16, None),
    ("regexp_sym_replace_cache", "unsigned char", 64, 1, 16, None),
    ("date_fields_cache", "unsigned char", 96, 1, 16, None),
    ("fast_in_proto_cache", "unsigned char", 2048, 1, 16, None),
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
    return QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_SHARED_TOP, JSFrameSharedAnchor *);
}
"""


def render_tls_header():
    lines = [
        "/* Auto-generated macOS ARM64 unified Darwin TLV slot offsets and 4-slot TSD cache. MIT. */",
        "#ifndef QJS_MACOS_ARM64_TLS_IC_H",
        "#define QJS_MACOS_ARM64_TLS_IC_H",
        "",
        "#include <stdatomic.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "struct JSFrameSharedAnchor;",
        "",
        "typedef struct QJSMacosArm64TlsSlot {",
        "    _Atomic(uintptr_t) tsd;",
        "    void *ptr;",
        "} QJSMacosArm64TlsSlot;",
        "",
        "#define QJS_MACOS_ARM64_TLS_CACHE_SLOTS 4u",
        'extern QJSMacosArm64TlsSlot qjs_macos_arm64_tls_slots[QJS_MACOS_ARM64_TLS_CACHE_SLOTS] __attribute__((visibility("hidden")));',
        'extern void *qjs_macos_arm64_get_tls_slow(uintptr_t tsd) __attribute__((visibility("hidden"), noinline));',
        'extern void *qjs_macos_arm64_get_fast_vm_tls(void) __attribute__((visibility("hidden"), const));',
        'extern struct JSFrameSharedAnchor **qjs_macos_arm64_get_shared_slot(void) __attribute__((visibility("hidden"), const));',
        "",
        "static inline uintptr_t qjs_macos_arm64_read_tsd(void)",
        "{",
        "    uintptr_t tsd;",
        '    __asm__("mrs %0, tpidrro_el0" : "=r"(tsd));',
        "    return tsd & ~(uintptr_t)7u;",
        "}",
        "",
        "static inline void *qjs_macos_arm64_tls_base_inline(void)",
        "{",
        "    uintptr_t tsd = qjs_macos_arm64_read_tsd();",
        "    if (__builtin_expect(atomic_load_explicit(&qjs_macos_arm64_tls_slots[0].tsd, memory_order_acquire) == tsd, 1))",
        "        return qjs_macos_arm64_tls_slots[0].ptr;",
        "    if (__builtin_expect(atomic_load_explicit(&qjs_macos_arm64_tls_slots[1].tsd, memory_order_acquire) == tsd, 1))",
        "        return qjs_macos_arm64_tls_slots[1].ptr;",
        "    if (atomic_load_explicit(&qjs_macos_arm64_tls_slots[2].tsd, memory_order_acquire) == tsd)",
        "        return qjs_macos_arm64_tls_slots[2].ptr;",
        "    if (atomic_load_explicit(&qjs_macos_arm64_tls_slots[3].tsd, memory_order_acquire) == tsd)",
        "        return qjs_macos_arm64_tls_slots[3].ptr;",
        "    return qjs_macos_arm64_get_tls_slow(tsd);",
        "}",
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
            "    ((type *)((unsigned char *)qjs_macos_arm64_tls_base_inline() + (off)))",
            "#define QJS_UNIFIED_TLS_MAY_ALIAS __attribute__((__may_alias__))",
            "#define QJS_UNIFIED_TLS_ASSERT_SLOT(type, count, slot, msg) \\",
            "    QJS_MACOS_TLS_ASSERT_SLOT(type, count, QJS_MACOS_TLS_SIZE_##slot, \\",
            "                              QJS_MACOS_TLS_ALIGN_##slot, msg)",
            "#define QJS_UNIFIED_TLS_SLOT_PTR(slot, type) \\",
            "    QJS_MACOS_TLS_GLOBAL_PTR(QJS_MACOS_TLS_OFF_##slot, type)",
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
        "/* 64-byte alignment keeps hot ICs cache-line aligned on Apple Silicon. */\n"
        "static _Alignas(64) _Thread_local QJSMacosArm64FastVMTLS qjs_macos_arm64_fast_vm_tls;\n"
        "/* Lock-free 4-slot reclaimable tpidrro_el0 TSD cache eliminating dyld _tlv_get_addr across main + worker JS threads.\n"
        " * Slot tsd states: 0 = uninit, 1 = claiming, 2 = retired (owner exited, reclaimable), >=8 (8B-aligned) = live owner TSD. */\n"
        '__attribute__((visibility("hidden"))) _Alignas(64) QJSMacosArm64TlsSlot qjs_macos_arm64_tls_slots[QJS_MACOS_ARM64_TLS_CACHE_SLOTS] = {{0}};\n'
        "static pthread_key_t qjs_macos_arm64_tls_dtor_key;\n"
        "static pthread_once_t qjs_macos_arm64_tls_key_once = PTHREAD_ONCE_INIT;\n"
        "static _Atomic(int) qjs_macos_arm64_tls_key_ready;\n\n"
        "static void qjs_macos_arm64_tls_owner_dtor(void *arg)\n"
        "{\n"
        "    uintptr_t idx1 = (uintptr_t)arg;\n"
        "    if (idx1 >= 1u && idx1 <= QJS_MACOS_ARM64_TLS_CACHE_SLOTS) {\n"
        "        atomic_store_explicit(&qjs_macos_arm64_tls_slots[idx1 - 1u].tsd, 2u, memory_order_release);\n"
        "    }\n"
        "}\n\n"
        "static void qjs_macos_arm64_tls_create_key(void)\n"
        "{\n"
        "    if (pthread_key_create(&qjs_macos_arm64_tls_dtor_key, qjs_macos_arm64_tls_owner_dtor) == 0) {\n"
        "        atomic_store_explicit(&qjs_macos_arm64_tls_key_ready, 1, memory_order_release);\n"
        "    }\n"
        "}\n\n"
        "static __attribute__((constructor)) void qjs_macos_arm64_tls_lib_init(void)\n"
        "{\n"
        "    pthread_once(&qjs_macos_arm64_tls_key_once, qjs_macos_arm64_tls_create_key);\n"
        "}\n\n"
        "static __attribute__((destructor)) void qjs_macos_arm64_tls_lib_fini(void)\n"
        "{\n"
        "    if (atomic_exchange_explicit(&qjs_macos_arm64_tls_key_ready, 0, memory_order_acq_rel)) {\n"
        "        for (unsigned i = 0; i < QJS_MACOS_ARM64_TLS_CACHE_SLOTS; i++) {\n"
        "            atomic_store_explicit(&qjs_macos_arm64_tls_slots[i].tsd, 2u, memory_order_release);\n"
        "        }\n"
        "        pthread_key_delete(qjs_macos_arm64_tls_dtor_key);\n"
        "    }\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline)) void *qjs_macos_arm64_get_tls_slow(uintptr_t tsd)\n'
        "{\n"
        "    pthread_once(&qjs_macos_arm64_tls_key_once, qjs_macos_arm64_tls_create_key);\n"
        "    QJSMacosArm64FastVMTLS *p = &qjs_macos_arm64_fast_vm_tls;\n"
        "    if (tsd < 8u)\n"
        "        return p;\n"
        "    if (!atomic_load_explicit(&qjs_macos_arm64_tls_key_ready, memory_order_acquire))\n"
        "        return p;\n"
        "    for (unsigned i = 0; i < QJS_MACOS_ARM64_TLS_CACHE_SLOTS; i++) {\n"
        "        uintptr_t cur = atomic_load_explicit(&qjs_macos_arm64_tls_slots[i].tsd, memory_order_acquire);\n"
        "        if (cur == tsd)\n"
        "            return qjs_macos_arm64_tls_slots[i].ptr;\n"
        "        if (cur == 0u || cur == 2u) {\n"
        "            uintptr_t expected = cur;\n"
        "            if (atomic_compare_exchange_strong_explicit(\n"
        "                    &qjs_macos_arm64_tls_slots[i].tsd, &expected, 1u,\n"
        "                    memory_order_acq_rel, memory_order_relaxed)) {\n"
        "                if (pthread_setspecific(qjs_macos_arm64_tls_dtor_key, (void *)(uintptr_t)(i + 1u)) == 0) {\n"
        "                    qjs_macos_arm64_tls_slots[i].ptr = p;\n"
        "                    atomic_store_explicit(&qjs_macos_arm64_tls_slots[i].tsd, tsd, memory_order_release);\n"
        "                } else {\n"
        "                    atomic_store_explicit(&qjs_macos_arm64_tls_slots[i].tsd, 2u, memory_order_release);\n"
        "                }\n"
        "                return p;\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return p;\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) void *qjs_macos_arm64_get_fast_vm_tls(void)\n'
        "{\n"
        "    return qjs_macos_arm64_tls_base_inline();\n"
        "}\n\n"
        '__attribute__((visibility("hidden"), noinline, const)) struct JSFrameSharedAnchor **qjs_macos_arm64_get_shared_slot(void)\n'
        "{\n"
        "    QJSMacosArm64FastVMTLS *p = (QJSMacosArm64FastVMTLS *)qjs_macos_arm64_tls_base_inline();\n"
        "    return &p->shared_top;\n"
        "}\n"
    )
