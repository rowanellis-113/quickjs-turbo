"""x86-64 Mach-O parser and machine policy checks."""

from pathlib import Path
import importlib.util
import struct
import sys
import tempfile

TOOLS_DIR = Path(__file__).resolve().parents[3] / "tools"
sys.path.insert(0, str(TOOLS_DIR))
from common.macho.verify import FAST_OPT_LEAVES
from x86.macos.adapt_macho import adapt_asm_files, adapt_c_text, map_c_section
from x86.macos.macho64 import (
    CPU_TYPE_X86_64,
    MH_MAGIC_64,
    MH_OBJECT,
    S_ATTR_PURE_INSTRUCTIONS,
    MachO64,
)

_rn_spec = importlib.util.spec_from_file_location(
    "record_native", TOOLS_DIR / "x86/macos/record-native.py"
)
_rn_mod = importlib.util.module_from_spec(_rn_spec)
_rn_spec.loader.exec_module(_rn_mod)
CVM_EPILOGUE_BYTES = _rn_mod.CVM_EPILOGUE_BYTES
CVM_PROLOGUE_BYTES = _rn_mod.CVM_PROLOGUE_BYTES
HYBRID_GC_OPT_ASM_SYMS = _rn_mod.HYBRID_GC_OPT_ASM_SYMS
REQUIRED_OPT_ASM_SYMS = _rn_mod.REQUIRED_OPT_ASM_SYMS
expected_opt_asm_syms = _rn_mod.expected_opt_asm_syms
parse_eh_frame_fdes = _rn_mod.parse_eh_frame_fdes
sha = _rn_mod.sha
verify_adapt_receipt = _rn_mod.verify_adapt_receipt
verify_alias_identity = _rn_mod.verify_alias_identity
verify_cvm_unwind = _rn_mod.verify_cvm_unwind
verify_hot_opt_section = _rn_mod.verify_hot_opt_section

_ep_spec = importlib.util.spec_from_file_location(
    "export_pregen", TOOLS_DIR / "common/export-pregen.py"
)
_ep_mod = importlib.util.module_from_spec(_ep_spec)
_ep_spec.loader.exec_module(_ep_mod)
export_pregen_bundle = _ep_mod.export_bundle


def fixture(cputype=CPU_TYPE_X86_64, magic=MH_MAGIC_64):
    return struct.pack("<IIIIIIII", magic, cputype, 3, MH_OBJECT, 0, 0, 0, 0)


def rejects(action, *, match=None):
    try:
        action()
    except ValueError as exc:
        if match is not None and match not in str(exc):
            raise AssertionError(f"Expected ValueError matching {match!r}, got {exc!r}") from exc
        return
    raise AssertionError("Unreviewed/wrong Mach-O machine accepted")


x86 = fixture(CPU_TYPE_X86_64)
foreign = fixture(0x0100000C)
assert MachO64(x86).cputype == CPU_TYPE_X86_64
rejects(lambda: MachO64(foreign))
rejects(lambda: MachO64(fixture(magic=0xFEEDFACE)))
rejects(lambda: MachO64(x86[:31]))
for bad in (0, -1, 1.5, True, None):
    rejects(lambda: MachO64(x86, expected_cputype=bad))

with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    (out / "quickjs-linux-vm.S").write_text(
        ".intel_syntax noprefix\n"
        '.section .text.qjs_linux_vm,"ax",@progbits\n'
        ".globl vm_entry\n"
        ".hidden vm_entry\n"
        "vm_entry:\n"
        ".cfi_startproc\n"
        "sub rsp, 72\n"
        ".cfi_adjust_cfa_offset 72\n"
        "jmp done_label\n"
        "done_label:\n"
        "add rsp, 72\n"
        ".cfi_adjust_cfa_offset -72\n"
        "ret\n"
        ".cfi_endproc\n"
        '.section .text.qjs_linux_ic_ext,"ax",@progbits\n'
        ".hidden ic_ext_blk\n"
        "ic_ext_blk:\n"
        ".cfi_startproc simple\n"
        ".cfi_def_cfa rsp, 144\n"
        ".cfi_offset rip, -8\n"
        "jmp ic_ext_inner\n"
        "ic_ext_inner:\n"
        "ret\n"
        ".cfi_endproc\n"
        '.section .qjs_linux_opt,"ax",@progbits\n'
        ".hidden opt_blk\n"
        "opt_blk:\n"
        ".cfi_startproc simple\n"
        ".cfi_def_cfa rsp, 144\n"
        ".cfi_offset rip, -8\n"
        "jmp opt_inner\n"
        "opt_inner:\n"
        "ret\n"
        ".cfi_endproc\n"
        ".hidden JS_LinuxGetPrivateField\n"
        "JS_LinuxGetPrivateField:\n"
        ".cfi_startproc simple\n"
        ".cfi_def_cfa rsp, 144\n"
        ".cfi_offset rip, -8\n"
        "linux_get_priv_probe:\n"
        "jz linux_get_priv_c\n"
        "je linux_get_priv_found\n"
        "jmp linux_get_priv_probe\n"
        "linux_get_priv_found:\n"
        "ret\n"
        "linux_get_priv_c:\n"
        "ret\n"
        ".cfi_endproc\n"
        ".hidden JS_LinuxCloseLoc\n"
        "JS_LinuxCloseLoc:\n"
        ".cfi_startproc simple\n"
        ".cfi_def_cfa rsp, 144\n"
        ".cfi_offset rip, -8\n"
        "jz linux_close_loc_ok\n"
        "linux_close_loc_scan:\n"
        "jnz linux_close_loc_scan\n"
        "linux_close_loc_ok:\n"
        "ret\n"
        ".cfi_endproc\n"
        '.section .data.rel.ro.local.qjs_linux_dispatch,"aw",@progbits\n'
        "dispatch_tbl:\n"
        ".quad done_label\n",
        encoding="utf-8",
    )
    (out / "quickjs-linux-bridges.S").write_text(".intel_syntax noprefix\n", encoding="utf-8")
    (out / "quickjs-linux-entry.S").write_text(".intel_syntax noprefix\n", encoding="utf-8")
    adapt_asm_files(out)
    rendered = (out / "quickjs-linux-vm.S").read_text(encoding="utf-8")
    assert "_vm_entry:\n" in rendered, rendered
    assert "L_done_label:\n" in rendered, rendered
    assert "jmp L_done_label\n" in rendered, rendered
    assert ".quad L_done_label\n" in rendered, rendered
    assert "dispatch_tbl:\n" in rendered, rendered
    assert ".section __TEXT,__qjs_icext,regular,pure_instructions\n" in rendered, rendered
    assert ".section __TEXT,__qjs_opt,regular,pure_instructions\n" in rendered, rendered
    assert "_ic_ext_blk:\n" in rendered and "L_ic_ext_inner:\n" in rendered, rendered
    assert "_opt_blk:\n" in rendered and "L_opt_inner:\n" in rendered, rendered
    assert "_JS_LinuxGetPrivateField:\n" in rendered, rendered
    assert "L_linux_get_priv_probe:\n" in rendered and "L_linux_get_priv_found:\n" in rendered
    assert "L_linux_get_priv_c:\n" in rendered
    assert "_JS_LinuxCloseLoc:\n" in rendered and "L_linux_close_loc_scan:\n" in rendered
    assert "L_linux_close_loc_ok:\n" in rendered
    for sym in (
        "JS_LinuxPutArrayElRcFree",
        "JS_LinuxIn",
        "JS_LinuxForInStart",
        "JS_LinuxCopyDataProperties",
        "JS_LinuxCloseLoc",
        "JS_LinuxGetPrivateField",
        "JS_LinuxPutPrivateField",
        "JS_LinuxCheckBrand",
        "JS_LinuxRest",
        "JS_LinuxAppend",
        "JS_LinuxApply",
    ):
        assert sym in REQUIRED_OPT_ASM_SYMS, sym
    opt_on = expected_opt_asm_syms({"offsets": {"JSRuntime.drc_ok": 123}})
    opt_off = expected_opt_asm_syms({"offsets": {}})
    assert len(REQUIRED_OPT_ASM_SYMS) == 28, len(REQUIRED_OPT_ASM_SYMS)
    assert HYBRID_GC_OPT_ASM_SYMS == ("JS_LinuxGetArrayElStrKey",), HYBRID_GC_OPT_ASM_SYMS
    assert "JS_LinuxGetArrayElStrKey" in opt_on and len(opt_on) == 29
    assert "JS_LinuxGetArrayElStrKey" not in opt_off and len(opt_off) == 28

    # Verify C foundation section attributes emitted by Linux build-foundation.py adapt cleanly.
    import re

    assert map_c_section(".qjs_linux_opt") == "__TEXT,__qjs_opt,regular,pure_instructions"
    assert map_c_section(".text.qjs_linux_opt") == "__TEXT,__qjs_opt,regular,pure_instructions"
    assert map_c_section("qjs_virtual_text") == "__TEXT,__qjs_varg,regular,pure_instructions"
    assert map_c_section(".text.qjs_linux_cold") == "__TEXT,__qjs_text,regular,pure_instructions"
    rejects(lambda: map_c_section(".qjs_unmapped_section"))
    c_foundation = (
        "#if defined(__ELF__)\n"
        '#define QJS_FAST_SLOW_OP_ATTR __attribute__((visibility("hidden"), noipa, '
        'section(".qjs_linux_opt")))\n'
        "#endif\n"
        "static JSValue js_function_apply(void) { return 0; }\n"
        "static JSValue js_function_call(void) { return 0; }\n"
    )
    adapted_c = adapt_c_text(c_foundation, is_foundation=True)
    assert (
        "#if defined(__ELF__) || defined(__APPLE__)\n#define QJS_FAST_SLOW_OP_ATTR " in adapted_c
    ), adapted_c
    assert 'section("__TEXT,__qjs_opt,regular,pure_instructions")' in adapted_c, adapted_c
    assert 'section(".qjs_linux_opt")' not in adapted_c, adapted_c
    assert "noinline" in adapted_c and "noipa" not in adapted_c, adapted_c
    bad_foundation = c_foundation.replace("#if defined(__ELF__)\n", "#if defined(__OTHER__)\n", 1)
    rejects(
        lambda: adapt_c_text(bad_foundation, is_foundation=True),
        match="QJS_FAST_SLOW_OP_ATTR",
    )
    # Legal preprocessor whitespace variants (e.g. double spaces after #define or #if) must be
    # rewritten rather than silently bypassed, and wrong guards with extra whitespace must fail.
    spaced_foundation = c_foundation.replace(
        "#if defined(__ELF__)\n#define QJS_FAST_SLOW_OP_ATTR ",
        "  #  if  defined( __ELF__ )\n  #  define  QJS_FAST_SLOW_OP_ATTR ",
        1,
    )
    adapted_spaced = adapt_c_text(spaced_foundation, is_foundation=True)
    assert "defined(__ELF__) || defined(__APPLE__)" in adapted_spaced, adapted_spaced
    assert 'section("__TEXT,__qjs_opt,regular,pure_instructions")' in adapted_spaced, adapted_spaced
    bad_spaced = bad_foundation.replace(
        "#define QJS_FAST_SLOW_OP_ATTR ", "#define  QJS_FAST_SLOW_OP_ATTR ", 1
    )
    rejects(
        lambda: adapt_c_text(bad_spaced, is_foundation=True),
        match="QJS_FAST_SLOW_OP_ATTR",
    )
    # Legal C comment between #define and macro name must never silently pass as 0 == 0.
    commented_def = c_foundation.replace(
        "#define QJS_FAST_SLOW_OP_ATTR ",
        "#define /* hot leaf */ QJS_FAST_SLOW_OP_ATTR ",
        1,
    )
    rejects(
        lambda: adapt_c_text(commented_def, is_foundation=True),
        match="QJS_FAST_SLOW_OP_ATTR",
    )
    # Missing macro definition when fast-slow-ops.inc is included or native_c_invoke requires it.
    missing_def_with_inc = (
        '#include "src/common/kernel/fast-slow-ops.inc"\n'
        "static JSValue js_function_apply(void) { return 0; }\n"
        "static JSValue js_function_call(void) { return 0; }\n"
    )
    rejects(
        lambda: adapt_c_text(missing_def_with_inc, is_foundation=True),
        match="QJS_FAST_SLOW_OP_ATTR",
    )
    minimal_no_attr = (
        "static JSValue js_function_apply(void) { return 0; }\n"
        "static JSValue js_function_call(void) { return 0; }\n"
    )
    rejects(
        lambda: adapt_c_text(minimal_no_attr, is_foundation=True, require_fast_slow_op=True),
        match="QJS_FAST_SLOW_OP_ATTR",
    )
    assert 'section("__TEXT,__qjs_opt,regular,pure_instructions")' in adapt_c_text(
        c_foundation, is_foundation=True, require_fast_slow_op=True
    )
    wave_l2_foundation = (
        c_foundation
        + "static JSValue js_string_charCodeAt(void) { return 0; }\n"
        + "static JSValue js_object_create(void) { return 0; }\n"
        + "static JSValue js_reflect_apply(void) { return 0; }\n"
        + "static inline int qjs_json_buf_ensure8(void *b) { return 0; }\n"
        + "static inline int qjs_json_putc8_fast(void *b) { return 0; }\n"
        + "static inline size_t qjs_inline_property_tail_bytes(const void *p) { return 0; }\n"
        + "static inline QJSInlinePropertyHeader *qjs_inline_property_header(const void *p) { return 0; }\n"
        + "static inline int qjs_inline_property_current(const void *p) { return 0; }\n"
        + "static inline bool qjs_default_array_iter_ctx_ok(void *c, void *o) { return 0; }\n"
        + "static inline bool qjs_json_is_dense_fast_array(const void *p) { return 0; }\n"
        + "static inline bool qjs_array_default_iter_ok(void *c, void *a) { return 0; }\n"
        + "static inline bool qjs_arguments_default_iter_ok(void *c, void *a) { return 0; }\n"
        + "static inline bool qjs_fast_spread_source_ok(void *c, int s, void *o, void *n) { return 0; }\n"
        + "static inline void qjs_retain_dyn_trans_shape(void *c, void *s) {}\n"
        + "static inline void *strv(void *p) { return 0; }\n"
        + "static inline uint8_t *str8(void *p) { return 0; }\n"
        + "static inline uint16_t *str16(void *p) { return 0; }\n"
    )
    inline_hits = {}
    adapted_l2 = adapt_c_text(
        wave_l2_foundation,
        is_foundation=True,
        require_fast_slow_op=True,
        inline_counts=inline_hits,
    )
    for fn in ("js_string_charCodeAt", "js_object_create", "js_reflect_apply"):
        assert f'__attribute__((used, noinline, visibility("hidden"))) JSValue {fn}(' in adapted_l2
    assert inline_hits.get("qjs_json_buf_ensure8") == 1, inline_hits
    assert inline_hits.get("qjs_json_putc8_fast") == 1, inline_hits
    assert inline_hits.get("qjs_inline_property_tail_bytes") == 1, inline_hits
    assert inline_hits.get("qjs_inline_property_header") == 1, inline_hits
    assert inline_hits.get("qjs_inline_property_current") == 1, inline_hits
    assert inline_hits.get("qjs_default_array_iter_ctx_ok") == 1, inline_hits
    assert inline_hits.get("qjs_json_is_dense_fast_array") == 1, inline_hits
    assert inline_hits.get("qjs_array_default_iter_ok") == 1, inline_hits
    assert inline_hits.get("qjs_arguments_default_iter_ok") == 1, inline_hits
    assert inline_hits.get("qjs_fast_spread_source_ok") == 1, inline_hits
    assert inline_hits.get("qjs_retain_dyn_trans_shape") == 1, inline_hits
    assert inline_hits.get("strv") == 1, inline_hits
    assert inline_hits.get("str8") == 1, inline_hits
    assert inline_hits.get("str16") == 1, inline_hits
    verify_alias_identity(
        {
            "_qjs_linux_core_js_reflect_apply": {"value": 0x100053BF0},
            "_js_reflect_apply": {"value": 0x100053BF0},
        },
        (("qjs_linux_core_js_reflect_apply", "js_reflect_apply"),),
    )
    rejects(
        lambda: verify_alias_identity(
            {
                "_qjs_linux_core_js_reflect_apply": {"value": 0x100053BF0},
                "_js_reflect_apply": {"value": 0x100053C00},
            },
            (("qjs_linux_core_js_reflect_apply", "js_reflect_apply"),),
        ),
        match="mismatch",
    )
    rejects(
        lambda: verify_alias_identity(
            {"_js_reflect_apply": {"value": 0x100053BF0}},
            (("qjs_linux_core_js_reflect_apply", "js_reflect_apply"),),
        ),
        match="Missing Mach-O alias pair",
    )
    verify_hot_opt_section(
        dict(addr=0x100130D40, size=12793, flags=S_ATTR_PURE_INSTRUCTIONS | 0x400),
        dict(addr=0x100148DC0, size=195413, flags=0),
    )
    rejects(
        lambda: verify_hot_opt_section(
            dict(addr=0x100130D40, size=12793, flags=0x400),
            dict(addr=0x100148DC0, size=195413, flags=0),
        ),
        match="S_ATTR_PURE_INSTRUCTIONS",
    )
    rejects(
        lambda: verify_hot_opt_section(
            dict(addr=0x1001E60D0, size=12793, flags=S_ATTR_PURE_INSTRUCTIONS | 0x400),
            dict(addr=0x100148DC0, size=195413, flags=0),
        ),
        match="before __TEXT,__const",
    )
    rejects(
        lambda: verify_hot_opt_section(
            dict(addr=0x100130D40, size=0, flags=S_ATTR_PURE_INSTRUCTIONS | 0x400),
            dict(addr=0x100148DC0, size=195413, flags=0),
        ),
        match="Empty",
    )
    bf_src = (TOOLS_DIR / "x86/linux/build-foundation.py").read_text(encoding="utf-8")
    bf_sections = re.findall(r'section\("([^"]+)"\)', bf_src)
    assert ".qjs_linux_opt" in bf_sections, bf_sections
    for sec in bf_sections:
        assert "," in map_c_section(sec), sec

# Verify CVM DWARF FDE coverage, compact-unwind offset matching, and body-row integrity.
CVM_BASE = 0x10012B1D0
CVM_SIZE = 11554
CVM_END = CVM_BASE + CVM_SIZE
CVM_FDE_OFF = 0x3648
CVM_BODY_RULE = (
    "CFA=RSP+72: RBX=[CFA-16], RSI=[CFA-32], RDI=[CFA-40], RBP=[CFA-24], "
    "R12=[CFA-48], R13=[CFA-56], R14=[CFA-64], R15=[CFA-72], RIP=[CFA-8]"
)


def make_fde_text(
    *,
    fde_off=CVM_FDE_OFF,
    lo=CVM_BASE,
    hi=CVM_END,
    prefix_size=0,
    body_pc=None,
    body_rule=CVM_BODY_RULE,
    epilogue_pc=None,
    extra_rows="",
):
    first_push = lo + prefix_size
    if body_pc is None:
        body_pc = first_push + len(CVM_PROLOGUE_BYTES)
    if epilogue_pc is None:
        epilogue_pc = hi - 11
    return (
        f"{fde_off:08x} 00000064 00000984 FDE cie=00002cc8 pc={lo:x}...{hi:x}\n"
        "  Format:       DWARF32\n"
        f"  0x{lo:x}: CFA=RSP+8: RIP=[CFA-8]\n"
        f"  0x{first_push + 1:x}: CFA=RSP+16: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{first_push + 2:x}: CFA=RSP+24: RBX=[CFA-16], RBP=[CFA-24], RIP=[CFA-8]\n"
        f"  0x{first_push + 3:x}: CFA=RSP+32: RBX=[CFA-16], RSI=[CFA-32], RBP=[CFA-24], RIP=[CFA-8]\n"
        f"  0x{first_push + 4:x}: CFA=RSP+40: RBX=[CFA-16], RSI=[CFA-32], RDI=[CFA-40], RBP=[CFA-24], RIP=[CFA-8]\n"
        f"  0x{first_push + 6:x}: CFA=RSP+48: RBX=[CFA-16], RSI=[CFA-32], RDI=[CFA-40], RBP=[CFA-24], R12=[CFA-48], RIP=[CFA-8]\n"
        f"  0x{first_push + 8:x}: CFA=RSP+56: RBX=[CFA-16], RSI=[CFA-32], RDI=[CFA-40], RBP=[CFA-24], R12=[CFA-48], R13=[CFA-56], RIP=[CFA-8]\n"
        f"  0x{first_push + 10:x}: CFA=RSP+64: RBX=[CFA-16], RSI=[CFA-32], RDI=[CFA-40], RBP=[CFA-24], R12=[CFA-48], R13=[CFA-56], R14=[CFA-64], RIP=[CFA-8]\n"
        f"  0x{body_pc:x}: {body_rule}\n"
        f"{extra_rows}"
        f"  0x{epilogue_pc:x}: CFA=RSP+64: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 9:x}: CFA=RSP+56: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 7:x}: CFA=RSP+48: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 5:x}: CFA=RSP+40: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 4:x}: CFA=RSP+32: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 3:x}: CFA=RSP+24: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 2:x}: CFA=RSP+16: RBX=[CFA-16], RIP=[CFA-8]\n"
        f"  0x{hi - 1:x}: CFA=RSP+8: RIP=[CFA-8]\n"
    )


cvm_sec = dict(addr=CVM_BASE, size=CVM_SIZE)
cvm_bytes = (
    CVM_PROLOGUE_BYTES
    + b"\x90" * (CVM_SIZE - len(CVM_PROLOGUE_BYTES) - len(CVM_EPILOGUE_BYTES))
    + CVM_EPILOGUE_BYTES
)
valid_fdes = parse_eh_frame_fdes(make_fde_text())
assert verify_cvm_unwind(
    CVM_BASE,
    cvm_sec,
    cvm_bytes,
    ["_JS_CVMRunFastSegment"],
    (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
    valid_fdes,
) == (CVM_FDE_OFF, CVM_BASE, CVM_END)

# ENDBR64 delays the pushes by four bytes while the entry row stays at the function start.
endbr64 = bytes.fromhex("f3 0f 1e fa")
cet_bytes = endbr64 + cvm_bytes
cet_end = CVM_BASE + len(cet_bytes)
cet_args = (
    CVM_BASE,
    dict(addr=CVM_BASE, size=len(cet_bytes)),
    cet_bytes,
    ["_JS_CVMRunFastSegment"],
    (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
)
assert verify_cvm_unwind(
    *cet_args, parse_eh_frame_fdes(make_fde_text(hi=cet_end, prefix_size=len(endbr64)))
) == (CVM_FDE_OFF, CVM_BASE, cet_end)
rejects(lambda: verify_cvm_unwind(*cet_args, parse_eh_frame_fdes(make_fde_text(hi=cet_end))))

# Edge-shift regressions: delaying body rule from +12 to +18 or pulling restore
# transition forward from -11 to -20 must be rejected against exact push/pop bounds.
delayed_body_fdes = parse_eh_frame_fdes(make_fde_text(body_pc=CVM_BASE + 18))
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        delayed_body_fdes,
    )
)
early_restore_fdes = parse_eh_frame_fdes(make_fde_text(epilogue_pc=CVM_END - 20))
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        early_restore_fdes,
    )
)
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        b"\x90" * CVM_SIZE,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        valid_fdes,
    )
)

# Trailing NOP alignment (<16B) inside __TEXT,__qjs_cvm is accepted; non-NOP code is rejected.
padded_sec = dict(addr=CVM_BASE, size=CVM_SIZE + 4)
assert verify_cvm_unwind(
    CVM_BASE,
    padded_sec,
    cvm_bytes + b"\x90\x90\x90\x90",
    ["_JS_CVMRunFastSegment"],
    (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
    valid_fdes,
) == (CVM_FDE_OFF, CVM_BASE, CVM_END)
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        padded_sec,
        cvm_bytes + b"\xc3\x90\x90\x90",
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        valid_fdes,
    )
)

# Truncated FDE (e.g. 128 bytes of an 11,554-byte section) must be rejected.
trunc_fdes = parse_eh_frame_fdes(make_fde_text(hi=CVM_BASE + 128, epilogue_pc=CVM_BASE + 117))
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        trunc_fdes,
    )
)

# Compact-unwind 24-bit FDE offset mismatch and non-DWARF encoding (0x02011860) must be rejected.
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04009999),
        valid_fdes,
    )
)
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x02011860),
        valid_fdes,
    )
)

# Rules scattered across different rows or dropped mid-function must be rejected.
split_fdes = parse_eh_frame_fdes(
    make_fde_text(
        body_rule="CFA=RSP+72: RBX=[CFA-16], RBP=[CFA-24], RIP=[CFA-8]",
        extra_rows=(
            f"  0x{CVM_BASE + 20:x}: CFA=RSP+64: RSI=[CFA-32], RDI=[CFA-40], "
            "R12=[CFA-48], R13=[CFA-56], R14=[CFA-64], R15=[CFA-72], RIP=[CFA-8]\n"
        ),
    )
)
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        split_fdes,
    )
)
mid_drop_fdes = parse_eh_frame_fdes(
    make_fde_text(
        extra_rows=f"  0x{CVM_BASE + 256:x}: CFA=RSP+8: RIP=[CFA-8]\n",
    )
)
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        mid_drop_fdes,
    )
)

# Non-exclusive __TEXT,__qjs_cvm section must be rejected.
rejects(
    lambda: verify_cvm_unwind(
        CVM_BASE,
        cvm_sec,
        cvm_bytes,
        ["_JS_CVMRunFastSegment", "_unexpected_sym"],
        (CVM_BASE, 0x04000000 | CVM_FDE_OFF),
        valid_fdes,
    )
)

# Verify MACOS-ADAPT.json adapted_include_files receipt completeness and tamper detection.
with tempfile.TemporaryDirectory() as tmp:
    gen = Path(tmp)
    (gen / "a.c").write_text("int a(void) { return 1; }\n", encoding="utf-8")
    (gen / "a.S").write_text(".text\n", encoding="utf-8")
    inc = gen / "macos-inc/src/foo.inc"
    inc.parent.mkdir(parents=True, exist_ok=True)
    inc.write_text("/* adapted */\n", encoding="utf-8")
    good_adapt = {
        "c_files": {"a.c": sha(gen / "a.c")},
        "asm_files": {"a.S": sha(gen / "a.S")},
        "adapted_includes": ["src/foo.inc"],
        "adapted_include_files": {"macos-inc/src/foo.inc": sha(inc)},
    }
    verify_adapt_receipt(good_adapt, gen)

    missing_field = {k: v for k, v in good_adapt.items() if k != "adapted_include_files"}
    rejects(lambda: verify_adapt_receipt(missing_field, gen))

    missing_inc = {**good_adapt, "adapted_include_files": {}}
    rejects(lambda: verify_adapt_receipt(missing_inc, gen))

    extra_inc = {
        **good_adapt,
        "adapted_include_files": {
            "macos-inc/src/foo.inc": sha(inc),
            "macos-inc/src/bar.inc": sha(inc),
        },
    }
    rejects(lambda: verify_adapt_receipt(extra_inc, gen))

    inc.write_text("/* tampered */\n", encoding="utf-8")
    rejects(lambda: verify_adapt_receipt(good_adapt, gen))

# Verify export-pregen.py ignores stale incremental files outside MACOS-ADAPT.json.
with tempfile.TemporaryDirectory() as tmp:
    import json

    root = Path(tmp)
    src_vm = Path(__file__).resolve().parents[3]
    bld = root / "build"
    out = root / "pregen"
    (bld / "interpreter-backend.json").parent.mkdir(parents=True, exist_ok=True)
    (bld / "interpreter-backend.json").write_text(
        json.dumps({"effective": "MACOS_X86_64"}), encoding="utf-8"
    )
    nat = bld / "generated/macos-native"
    nat.mkdir(parents=True, exist_ok=True)
    (nat / "a.c").write_bytes(b"int a(void) { return 1; }\n")
    (nat / "a.S").write_bytes(b".text\n")
    (nat / "stale.c").write_text("/* leftover */\n", encoding="utf-8")
    kept_inc = nat / "macos-inc/src/kept.inc"
    kept_inc.parent.mkdir(parents=True, exist_ok=True)
    kept_inc.write_bytes(b"/* kept */\n")
    stale_inc = nat / "macos-inc/src/stale-tls.inc"
    stale_inc.write_text("/* stale */\n", encoding="utf-8")
    adapt_json = {
        "schema": 1,
        "target": "macos-x86_64-macho",
        "c_files": {"a.c": sha(nat / "a.c")},
        "asm_files": {"a.S": sha(nat / "a.S")},
        "adapted_includes": ["src/kept.inc"],
        "adapted_include_files": {"macos-inc/src/kept.inc": sha(kept_inc)},
    }
    (nat / "MACOS-ADAPT.json").write_text(json.dumps(adapt_json), encoding="utf-8")
    # Also plant a second stale architecture receipt in the same build directory.
    other = bld / "generated/other-native"
    other.mkdir(parents=True, exist_ok=True)
    (other / "other.c").write_bytes(b"int other(void) { return 0; }\n")
    (other / "MACOS-ADAPT.json").write_text(
        json.dumps(
            {
                "schema": 1,
                "target": "macos-other-macho",
                "c_files": {"other.c": sha(other / "other.c")},
                "asm_files": {},
                "adapted_includes": [],
                "adapted_include_files": {},
            }
        ),
        encoding="utf-8",
    )
    bundle = export_pregen_bundle(src_vm, bld, out)
    manifest = json.loads((bundle / "PREGEN-MANIFEST.json").read_text(encoding="utf-8"))
    exported = set(manifest["files"].keys())
    assert "generated/macos-native/macos-inc/src/kept.inc" in exported
    assert "generated/macos-native/macos-inc/src/stale-tls.inc" not in exported
    assert "generated/macos-native/stale.c" not in exported
    assert not any(k.startswith("generated/other-native/") for k in exported)
    assert manifest["file_count"] == 4

# Verify x86-64 ld64 hot-order.txt stays aligned with every FAST_OPT_LEAVES and OPT ASM leaf.
hot_order_syms = {
    line.strip()
    for line in (Path(__file__).resolve().parents[3] / "cmake/x86/macos/hot-order.txt")
    .read_text(encoding="utf-8")
    .splitlines()
    if line.strip() and not line.strip().startswith("#")
}
expected_hot_order = (
    set(FAST_OPT_LEAVES)
    | set(REQUIRED_OPT_ASM_SYMS)
    | set(HYBRID_GC_OPT_ASM_SYMS)
    | {
        "JS_FastConstructTry",
        "JS_FrameSlowDirectTryInstanceOfLeaf",
        "JS_LinuxInstanceOfLeaf",
        "JS_FrameInterpHostDirectShared",
        "JS_LinuxHostExtraFast",
        "JS_CVMRunFastSegment",
    }
)
missing_hot_order = [s for s in sorted(expected_hot_order) if f"_{s}" not in hot_order_syms]
assert not missing_hot_order, f"Hot opt symbols missing from x86 hot-order.txt: {missing_hot_order}"
for stale_sym in (
    "_JS_FastConstructCall",
    "_JS_FastCompoundLeaf",
    "_JS_FastInstanceOf",
    "_JS_FastGetField",
):
    assert stale_sym not in hot_order_syms, f"Stale non-x86 symbol in hot-order.txt: {stale_sym}"

print(
    "MACHO_X86_POLICY_OK cputype=0x01000007 "
    "rejects=wrong,32bit,truncated,invalid,cvm_fde_gaps,cvm_edge_shifts,adapt_receipt_gaps,stale_pregen"
)
