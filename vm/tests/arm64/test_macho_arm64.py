"""ARM64 Mach-O parser, adapter, and machine policy checks."""

from pathlib import Path
import struct
import sys

TOOLS_DIR = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS_DIR))
from arm64.macos.adapt_asm import _verify_pure_instruction_sections
from arm64.macos.adapt_macho import (
    SCALAR_CONTROL_SYMBOLS,
    _adapt_one_asm,
    _relax_scalar_control_loads,
    adapt_c_entry_fast,
    adapt_c_text,
    map_c_section,
)
from arm64.macos.macho_arm64 import (
    CPU_TYPE_ARM64,
    MH_MAGIC_64,
    MH_OBJECT,
    S_ATTR_PURE_INSTRUCTIONS,
    MachOArm64,
)
from arm64.macos.record_native import (
    ARM64_CVM_ENTRY_INSN,
    ARM64_VM_ALL_SAVED_REGS,
    ARM64_VM_EPILOGUE_BYTES,
    ARM64_VM_FP_LR_REGS,
    ARM64_VM_PROLOGUE_BYTES,
    FAST_OPT_LEAVES,
    UNWIND_ARM64_MODE_DWARF,
    UNWIND_ARM64_MODE_FRAMELESS,
    verify_alias_identity,
    verify_arm64_cvm_unwind,
    verify_arm64_vm_fde,
    verify_compact_unwind_entry,
    verify_hot_opt_section,
)
from common.macho.verify import (
    has_unwind_coverage,
    is_cmake_option_on,
    lookup_compact_unwind,
    parse_compact_unwind,
)


def fixture(cputype=CPU_TYPE_ARM64, magic=MH_MAGIC_64, subtype=0):
    return struct.pack("<IIIIIIII", magic, cputype, subtype, MH_OBJECT, 0, 0, 0, 0)


def rejects(action, *, match=None):
    try:
        action()
    except ValueError as exc:
        if match is not None and match not in str(exc):
            raise AssertionError(f"Expected {match!r} in ValueError, got {exc!r}") from exc
        return
    raise AssertionError("Unreviewed/wrong ARM64 Mach-O accepted")


arm = fixture(CPU_TYPE_ARM64)
foreign = fixture(0x01000007)
assert MachOArm64(arm).cputype == CPU_TYPE_ARM64
assert MachOArm64(fixture(subtype=1)).cpusubtype == 1
for subtype in (2, 0x80000002):
    rejects(lambda: MachOArm64(fixture(subtype=subtype)), match="CPU subtype")
rejects(lambda: MachOArm64(foreign))
rejects(lambda: MachOArm64(fixture(magic=0xFEEDFACE)))
rejects(lambda: MachOArm64(arm[:31]))
for bad in (0, -1, 1.5, True, None):
    rejects(lambda: MachOArm64(arm, expected_cputype=bad))

sample = (
    ".text\n"
    ".global JS_FrameInterp\n"
    ".hidden JS_FrameInterp\n"
    ".type JS_FrameInterp,%function\n"
    "JS_FrameInterp:\n"
    ".cfi_startproc\n"
    "    adrp x0, ext_sym\n"
    "    add x0, x0, :lo12:ext_sym\n"
    "    b inner_lbl\n"
    "inner_lbl:\n"
    "    ret\n"
    ".cfi_endproc\n"
    ".size JS_FrameInterp, .-JS_FrameInterp\n"
    '.section .note.GNU-stack,"",%progbits\n'
)
rendered = _adapt_one_asm("sample.S", sample, {"JS_FrameInterp", "ext_sym"})
assert ".globl _JS_FrameInterp\n" in rendered, rendered
assert ".private_extern _JS_FrameInterp\n" in rendered, rendered
assert "_JS_FrameInterp:\n" in rendered, rendered
assert "adrp x0, _ext_sym@PAGE\n" in rendered, rendered
assert "add x0, x0, _ext_sym@PAGEOFF\n" in rendered, rendered
assert "L_inner_lbl:\n" in rendered, rendered
assert "b L_inner_lbl\n" in rendered, rendered
assert ".note.GNU-stack" not in rendered, rendered
assert rendered.endswith(".subsections_via_symbols\n"), rendered

# Reserved Darwin ARM64 platform register x18/w18 must be rejected.
rejects(
    lambda: _adapt_one_asm("bad_x18.S", ".text\n    mov x18, x0\n    ret\n", set()),
    match="x18/w18",
)
rejects(
    lambda: _adapt_one_asm("bad_w18.S", ".text\n    add w18, w0, #1\n    ret\n", set()),
    match="x18/w18",
)

# Pure-instruction section guard rejects embedded jump tables or 64-bit literal pools.
_verify_pure_instruction_sections(
    "clean.S",
    ".section __TEXT,__qjs_vm,regular,pure_instructions\nret\n.section __TEXT,__const\n.quad 1\n",
)
rejects(
    lambda: _verify_pure_instruction_sections(
        "dirty_quad.S",
        ".section __TEXT,__qjs_vm,regular,pure_instructions\n.quad 0x61c8864680b583eb\n",
    ),
    match="pure_instructions",
)
rejects(
    lambda: _verify_pure_instruction_sections(
        "dirty_word.S",
        ".section __TEXT,__qjs_vm,regular,pure_instructions\n.word Lslow - _JS_FrameInterp\n",
    ),
    match="pure_instructions",
)

# Verify direct adrp + ldrb [reg, :lo12:sym] translates cleanly to Darwin @PAGE/@PAGEOFF
# and _relax_scalar_control_loads handles mixed legacy ldarb + shared direct ldrb sites.
ctrl_asm = (
    ".text\n"
    "    adrp x9, JS_FrameOwnBytecodeData\n"
    "    add x9, x9, :lo12:JS_FrameOwnBytecodeData\n"
    "    ldarb w9, [x9]\n"
    "    adrp x9, JS_FrameNumberPropertyControl\n"
    "    add x9, x9, :lo12:JS_FrameNumberPropertyControl\n"
    "    ldarb w10, [x9]\n"
    "    adrp x10, JS_LinuxCInvokeControl\n"
    "    add x10, x10, :lo12:JS_LinuxCInvokeControl\n"
    "    ldarb w10, [x10]\n"
    "    adrp x14, JS_LinuxCInvokeControl\n"
    "    ldrb w14, [x14, :lo12:JS_LinuxCInvokeControl]\n"
    "    adrp x14, JS_LinuxDensePopControl\n"
    "    ldrb w14, [x14, :lo12:JS_LinuxDensePopControl]\n"
    "    adrp x14, JS_LinuxDensePopLeafControl\n"
    "    ldrb w14, [x14, :lo12:JS_LinuxDensePopLeafControl]\n"
)
relaxed_asm, ctrl_counts = _relax_scalar_control_loads(ctrl_asm)
assert "ldarb" not in relaxed_asm, relaxed_asm
assert ctrl_counts["JS_FrameOwnBytecodeData"] == (1, 0, 1), ctrl_counts
assert ctrl_counts["JS_LinuxCInvokeControl"] == (1, 1, 1), ctrl_counts
assert ctrl_counts["JS_LinuxDensePopControl"] == (0, 1, 0), ctrl_counts
assert ctrl_counts["JS_LinuxDensePopLeafControl"] == (0, 1, 0), ctrl_counts
macho_ctrl = _adapt_one_asm("ctrl.S", relaxed_asm, set(SCALAR_CONTROL_SYMBOLS))
assert "adrp x14, _JS_LinuxCInvokeControl@PAGE\n" in macho_ctrl, macho_ctrl
assert "ldrb w14, [x14, _JS_LinuxCInvokeControl@PAGEOFF]\n" in macho_ctrl, macho_ctrl
assert "ldrb w14, [x14, _JS_LinuxDensePopControl@PAGEOFF]\n" in macho_ctrl, macho_ctrl
assert "ldrb w14, [x14, _JS_LinuxDensePopLeafControl@PAGEOFF]\n" in macho_ctrl, macho_ctrl

# Missing control symbol or residual ldarb must fail loudly.
rejects(
    lambda: _relax_scalar_control_loads(ctrl_asm.replace("JS_LinuxDensePopLeafControl", "OtherSym"))
)
rejects(
    lambda: _relax_scalar_control_loads(
        ctrl_asm + "    adrp x14, JS_LinuxCInvokeControl\n    ldarb w14, [x14]\n"
    )
)

# Verify __TEXT,__qjs_opt section mapping, Apple QJS_FAST_SLOW_OP_ATTR rewrite, hot inline
# rewrites, Mach-O alias target exposure, and Wave L1-L3 verification helpers.
assert map_c_section(".qjs_linux_opt") == "__TEXT,__qjs_opt,regular,pure_instructions"
assert map_c_section(".text.qjs_linux_opt") == "__TEXT,__qjs_opt,regular,pure_instructions"
assert map_c_section("qjs_virtual_text") == "__TEXT,__qjs_varg,regular,pure_instructions"
assert map_c_section(".text.qjs_arm_c_entry_cold") == "__TEXT,__qjs_text,regular,pure_instructions"

fast_slow_sample = (
    "#elif defined(__ELF__)\n"
    "#define QJS_FAST_SLOW_OP_ATTR \\\n"
    '    __attribute__((visibility("hidden"), noipa, section(".text.qjs_linux_opt")))\n'
    "#elif defined(__APPLE__)\n"
    "#define QJS_FAST_SLOW_OP_ATTR \\\n"
    '    __attribute__((visibility("hidden"), noinline, section("__TEXT,__qjs_text")))\n'
    "static inline JSValue qjs_fast_op_idx_to_str(void *ctx, unsigned idx) { return 0; }\n"
)
fast_inline_hits = {}
adapted_fast = adapt_c_text(fast_slow_sample, is_fast_slow_ops=True, inline_counts=fast_inline_hits)
assert (
    "#elif defined(__APPLE__)\n#define QJS_FAST_SLOW_OP_ATTR \\\n"
    '    __attribute__((visibility("hidden"), noinline, '
    'section("__TEXT,__qjs_opt,regular,pure_instructions")))'
) in adapted_fast, adapted_fast
assert fast_inline_hits.get("qjs_fast_op_idx_to_str") == 1, fast_inline_hits
rejects(
    lambda: adapt_c_text("int no_apple_macro(void) { return 0; }\n", is_fast_slow_ops=True),
    match="QJS_FAST_SLOW_OP_ATTR",
)

core_sample = (
    "".join(
        f"static JSValue {fn}(void) {{ return 0; }}\n"
        for fn in (
            "js_function_apply",
            "js_function_call",
            "js_array_push",
            "js_math_imul",
            "js_math_min_max",
            "js_string_charCodeAt",
            "js_object_create",
            "js_reflect_apply",
        )
    )
    + "static inline JSValue qjs_int_to_string_fast(void *c, int v) { return 0; }\n"
    + "static JSValue js_new_string_char(void *c, unsigned ch) { return 0; }\n"
    + "static inline int qjs_json_buf_ensure8(void *b) { return 0; }\n"
    + "static inline int qjs_json_putc8_fast(void *b) { return 0; }\n"
    + "static inline int qjs_inline_property_current(const void *p) { return 0; }\n"
)
core_inline_hits = {}
adapted_core = adapt_c_text(core_sample, is_core=True, inline_counts=core_inline_hits)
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
    assert f'__attribute__((used, noinline, visibility("hidden"))) JSValue {fn}(' in adapted_core, (
        fn
    )
for k in (
    "qjs_int_to_string_fast",
    "js_new_string_char",
    "qjs_json_buf_ensure8",
    "qjs_json_putc8_fast",
    "qjs_inline_property_current",
):
    assert core_inline_hits.get(k) == 1, (k, core_inline_hits)

# Verify real src/arm64/linux/interpreter-c-entry-fast.inc adapts cleanly while keeping all
# Zero-SF host fast paths and zero _tlv_get_addr on hot paths.
c_entry_src = (
    Path(__file__).resolve().parents[2] / "src/arm64/linux/interpreter-c-entry-fast.inc"
).read_text(encoding="utf-8")
adapted_entry = adapt_c_entry_fast(c_entry_src)
for expected_tok in (
    "js_arm_zero_sf_builtin",
    "js_arm_zero_sf_extra",
    "js_arm_bound_fast",
    "js_arm_ctor_func_fast",
    '#include "src/arm64/macos/fast-slow-host-tail.inc"',
):
    assert expected_tok in adapted_entry, expected_tok
tail_inc = (
    Path(__file__).resolve().parents[2] / "src/arm64/macos/fast-slow-host-tail.inc"
).read_text(encoding="utf-8")
for expected_fn in (
    "JS_FrameMacosArm64HostDirectValue",
    "JS_FrameMacosArm64HostValue",
    "JS_MacosArm64FastSlowStep",
):
    assert expected_fn in tail_inc, expected_fn

verify_hot_opt_section(
    dict(addr=0x100100000, size=4096, flags=S_ATTR_PURE_INSTRUCTIONS | 0x400),
    dict(addr=0x100120000, size=65536, flags=0),
)
rejects(
    lambda: verify_hot_opt_section(
        dict(addr=0x100100000, size=0, flags=S_ATTR_PURE_INSTRUCTIONS),
        dict(addr=0x100120000, size=65536, flags=0),
    ),
    match="Empty",
)
rejects(
    lambda: verify_hot_opt_section(
        dict(addr=0x100100000, size=4096, flags=0),
        dict(addr=0x100120000, size=65536, flags=0),
    ),
    match="S_ATTR_PURE_INSTRUCTIONS",
)
rejects(
    lambda: verify_hot_opt_section(
        dict(addr=0x100130000, size=4096, flags=S_ATTR_PURE_INSTRUCTIONS),
        dict(addr=0x100120000, size=65536, flags=0),
    ),
    match="before __TEXT,__const",
)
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

# Verify compact unwind DWARF FDE offset resolution rejects wrong/truncated/missing FDEs.
vm_lo, vm_hi = 0x10017A700, 0x100188938
proxy_lo, proxy_hi = 0x100188BEC, 0x100188C04
sample_fdes = [
    (0x14, vm_lo, vm_hi, ""),
    (0x3F8, proxy_lo, proxy_hi, ""),
]
good_enc, good_fde = verify_compact_unwind_entry(
    "JS_FrameInterp",
    vm_lo,
    [(vm_lo, UNWIND_ARM64_MODE_DWARF | 0x14), (vm_hi, 0)],
    sample_fdes,
    dwarf_mode=UNWIND_ARM64_MODE_DWARF,
    end_addr=vm_hi,
    require_dwarf=True,
)
assert good_enc == (UNWIND_ARM64_MODE_DWARF | 0x14) and good_fde == (0x14, vm_lo, vm_hi)
rejects(
    lambda: verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_lo,
        [(vm_lo, UNWIND_ARM64_MODE_DWARF | 0x3F8), (vm_hi, 0)],
        sample_fdes,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_hi,
        require_dwarf=True,
    ),
    match="wrong FDE",
)
rejects(
    lambda: verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_lo,
        [(vm_lo, UNWIND_ARM64_MODE_DWARF | 0x14), (vm_hi, 0)],
        [(0x14, vm_lo, vm_hi - 4, "")],
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_hi,
        require_dwarf=True,
    ),
    match="does not cover full range",
)
rejects(
    lambda: verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_lo,
        [(vm_lo, UNWIND_ARM64_MODE_DWARF | 0x999), (vm_hi, 0)],
        sample_fdes,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_hi,
        require_dwarf=True,
    ),
    match="missing FDE",
)
# Reject an interior compact unwind entry switching rules mid-function (e.g. VM+0x300).
rejects(
    lambda: verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_lo,
        [
            (vm_lo, UNWIND_ARM64_MODE_DWARF | 0x14),
            (vm_lo + 0x300, UNWIND_ARM64_MODE_FRAMELESS),
            (vm_hi, 0),
        ],
        sample_fdes,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_hi,
        require_dwarf=True,
    ),
    match="interior compact unwind",
)
# Reject compact unwind table terminating 16 bytes before DWARF VM end or lacking a sentinel.
rejects(
    lambda: verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_lo,
        [(vm_lo, UNWIND_ARM64_MODE_DWARF | 0x14), (vm_hi - 0x10, 0)],
        sample_fdes,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_hi,
        require_dwarf=True,
    ),
    match="ends early",
)
rejects(
    lambda: verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_lo,
        [(vm_lo, UNWIND_ARM64_MODE_DWARF | 0x14)],
        sample_fdes,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_hi,
        require_dwarf=True,
    ),
    match="terminating sentinel",
)
cvm_enc, cvm_fde = verify_compact_unwind_entry(
    "JS_CVMRunFastSegment",
    0x100189880,
    [(0x100189880, UNWIND_ARM64_MODE_FRAMELESS), (0x1001898C0, 0)],
    sample_fdes,
    dwarf_mode=UNWIND_ARM64_MODE_DWARF,
    end_addr=0x1001898C0,
)
assert cvm_enc == UNWIND_ARM64_MODE_FRAMELESS and cvm_fde is None

# Regression tests for exact VM register-slot offsets (X19 moved to X20 slot) and
# exact CVM 0-byte frameless stack depth (0x02000000 vs 16-byte 0x02010000).
nop_insn = bytes.fromhex("1f2003d5")
sub_sp_32 = bytes.fromhex("ff8300d1")
add_sp_32 = bytes.fromhex("ff830091")
syn_vm_addr = 0x100100000
syn_epilogue_off = 0x40
syn_sub_off = 0x80
syn_add_off = 0x88
syn_vm_bytes = (
    ARM64_VM_PROLOGUE_BYTES
    + nop_insn * ((syn_epilogue_off - len(ARM64_VM_PROLOGUE_BYTES)) // 4)
    + ARM64_VM_EPILOGUE_BYTES
    + nop_insn * ((syn_sub_off - (syn_epilogue_off + len(ARM64_VM_EPILOGUE_BYTES))) // 4)
    + sub_sp_32
    + nop_insn
    + add_sp_32
    + nop_insn * 30
)
syn_vm_end = syn_vm_addr + len(syn_vm_bytes)
fp_lr_str = ", ".join(f"{k}={v}" for k, v in ARM64_VM_FP_LR_REGS.items())
all_regs_str = ", ".join(f"{k}={v}" for k, v in ARM64_VM_ALL_SAVED_REGS.items())
syn_fde_txt = "\n".join(
    [
        f"  {hex(syn_vm_addr)}: CFA=WSP",
        f"  {hex(syn_vm_addr + 4)}: CFA=WSP+128: {fp_lr_str}",
        f"  {hex(syn_vm_addr + len(ARM64_VM_PROLOGUE_BYTES))}: CFA=WSP+128: {all_regs_str}",
        f"  {hex(syn_vm_addr + syn_epilogue_off)}: CFA=WSP+128: {all_regs_str}",
        f"  {hex(syn_vm_addr + syn_epilogue_off + 20)}: CFA=WSP+128: {fp_lr_str}",
        f"  {hex(syn_vm_addr + syn_epilogue_off + 24)}: CFA=WSP",
        f"  {hex(syn_vm_addr + syn_epilogue_off + 28)}: CFA=WSP+128: {all_regs_str}",
        f"  {hex(syn_vm_addr + syn_sub_off + 4)}: CFA=WSP+160: {all_regs_str}",
        f"  {hex(syn_vm_addr + syn_add_off + 4)}: CFA=WSP+128: {all_regs_str}",
    ]
)
assert (
    verify_arm64_vm_fde(
        syn_vm_addr,
        syn_vm_end,
        syn_vm_bytes,
        0x14,
        [(0x14, syn_vm_addr, syn_vm_end, syn_fde_txt)],
    )
    == 9
)
# Mutate X19 save slot to X20's stack slot ([CFA-104]) while keeping machine bytes identical.
bad_x19_fde_txt = syn_fde_txt.replace("W19=[CFA-112]", "W19=[CFA-104]")
rejects(
    lambda: verify_arm64_vm_fde(
        syn_vm_addr,
        syn_vm_end,
        syn_vm_bytes,
        0x14,
        [(0x14, syn_vm_addr, syn_vm_end, bad_x19_fde_txt)],
    ),
    match="FDE row",
)
# Mutate body SP adjustment CFA from +160 to +128 while keeping sub sp, sp, #32 intact.
bad_cfa_fde_txt = syn_fde_txt.replace("CFA=WSP+160", "CFA=WSP+128")
rejects(
    lambda: verify_arm64_vm_fde(
        syn_vm_addr,
        syn_vm_end,
        syn_vm_bytes,
        0x14,
        [(0x14, syn_vm_addr, syn_vm_end, bad_cfa_fde_txt)],
    ),
    match="FDE row",
)

# Reject unrecorded 16-byte stack allocation placed between prologue and epilogue.
sub_sp_16 = bytes.fromhex("ff4300d1")  # sub sp, sp, #16
add_sp_16 = bytes.fromhex("ff430091")  # add sp, sp, #16
bad_pre_epilogue_vm_bytes = (
    ARM64_VM_PROLOGUE_BYTES
    + sub_sp_16
    + nop_insn
    + add_sp_16
    + nop_insn * ((syn_epilogue_off - len(ARM64_VM_PROLOGUE_BYTES) - 12) // 4)
    + syn_vm_bytes[syn_epilogue_off:]
)
rejects(
    lambda: verify_arm64_vm_fde(
        syn_vm_addr,
        syn_vm_end,
        bad_pre_epilogue_vm_bytes,
        0x14,
        [(0x14, syn_vm_addr, syn_vm_end, syn_fde_txt)],
    ),
    match="row count mismatch",
)

syn_cvm_addr = 0x100189880
syn_cvm_bytes = ARM64_CVM_ENTRY_INSN + nop_insn * 15
syn_cvm_end = syn_cvm_addr + len(syn_cvm_bytes)
syn_cvm_sec = dict(addr=syn_cvm_addr, size=len(syn_cvm_bytes))
assert (
    verify_arm64_cvm_unwind(
        syn_cvm_addr,
        syn_cvm_sec,
        syn_cvm_bytes,
        [(syn_cvm_addr, UNWIND_ARM64_MODE_FRAMELESS), (syn_cvm_end, 0)],
        sample_fdes,
    )
    == UNWIND_ARM64_MODE_FRAMELESS
)
# Mutate zero-stack frameless CVM unwind to 16-byte (0x02001000) and 256-byte (0x02010000).
for bad_cvm_enc in (
    UNWIND_ARM64_MODE_FRAMELESS | 0x00001000,
    UNWIND_ARM64_MODE_FRAMELESS | 0x00010000,
):
    rejects(
        lambda enc=bad_cvm_enc: verify_arm64_cvm_unwind(
            syn_cvm_addr,
            syn_cvm_sec,
            syn_cvm_bytes,
            [(syn_cvm_addr, enc), (syn_cvm_end, 0)],
            sample_fdes,
        ),
        match="0-byte frameless",
    )
# Reject single-register str/ldr SP writeback inside frameless CVM.
str_x0_sp_pre16 = bytes.fromhex("e00f1ff8")  # str x0, [sp, #-16]!
ldr_x0_sp_post16 = bytes.fromhex("e00741f8")  # ldr x0, [sp], #16
bad_cvm_sp_bytes = ARM64_CVM_ENTRY_INSN + str_x0_sp_pre16 + ldr_x0_sp_post16 + nop_insn * 13
rejects(
    lambda: verify_arm64_cvm_unwind(
        syn_cvm_addr,
        dict(addr=syn_cvm_addr, size=len(bad_cvm_sp_bytes)),
        bad_cvm_sp_bytes,
        [(syn_cvm_addr, UNWIND_ARM64_MODE_FRAMELESS), (syn_cvm_addr + len(bad_cvm_sp_bytes), 0)],
        sample_fdes,
    ),
    match="ldr_str_writeback_sp",
)

# Control pair for compact unwind top-level sentinel end address:
# CVM covers [0x100192000..0x100192fc4); exact sentinel at 0x192fc4 passes,
# while truncating the sentinel 16 bytes early to 0x192fb4 is rejected.
ctrl_text_base = 0x100000000
ctrl_cvm_off = 0x192000
ctrl_cvm_size = 0xFC4
ctrl_cvm_addr = ctrl_text_base + ctrl_cvm_off
ctrl_cvm_end = ctrl_cvm_addr + ctrl_cvm_size
ctrl_cvm_bytes = ARM64_CVM_ENTRY_INSN + nop_insn * ((ctrl_cvm_size // 4) - 1)
ctrl_cvm_sec = dict(addr=ctrl_cvm_addr, size=ctrl_cvm_size)


def _unwind_dump(sentinel_off, *, include_sentinel=True, extra_top=""):
    sentinel_line = (
        f"    [1]: function offset=0x{sentinel_off:08x}, "
        "2nd level page offset=0x00000000, LSDA offset=0x00000080\n"
        if include_sentinel
        else ""
    )
    return (
        "  Top level indices:\n"
        f"    [0]: function offset=0x{ctrl_cvm_off:08x}, "
        "2nd level page offset=0x00000080, LSDA offset=0x00000080\n"
        f"{extra_top}"
        f"{sentinel_line}"
        "  Second level indices:\n"
        f"    Second level index[0]: offset in section=0x00000080, "
        f"base function offset=0x{ctrl_cvm_off:08x}\n"
        f"      [0]: function offset=0x{ctrl_cvm_off:08x}, encoding[1]=0x02000000\n"
    )


exact_entries = parse_compact_unwind(_unwind_dump(0x192FC4), ctrl_text_base)
assert lookup_compact_unwind(exact_entries, ctrl_cvm_end - 4) == (
    ctrl_cvm_addr,
    UNWIND_ARM64_MODE_FRAMELESS,
)
assert lookup_compact_unwind(exact_entries, ctrl_cvm_end) is None
assert not has_unwind_coverage(ctrl_cvm_end, [], exact_entries)
assert (
    verify_arm64_cvm_unwind(ctrl_cvm_addr, ctrl_cvm_sec, ctrl_cvm_bytes, exact_entries, sample_fdes)
    == UNWIND_ARM64_MODE_FRAMELESS
)

early_entries = parse_compact_unwind(_unwind_dump(0x192FB4), ctrl_text_base)
assert lookup_compact_unwind(early_entries, ctrl_cvm_end - 20) == (
    ctrl_cvm_addr,
    UNWIND_ARM64_MODE_FRAMELESS,
)
assert lookup_compact_unwind(early_entries, ctrl_cvm_end - 16) is None
assert not has_unwind_coverage(ctrl_cvm_end - 16, [], early_entries)
rejects(
    lambda: verify_arm64_cvm_unwind(
        ctrl_cvm_addr, ctrl_cvm_sec, ctrl_cvm_bytes, early_entries, sample_fdes
    ),
    match="ends early at 0x100192fb4",
)
rejects(
    lambda: parse_compact_unwind(_unwind_dump(0x192FC4, include_sentinel=False), ctrl_text_base),
    match="terminating top-level sentinel",
)
gap_top = (
    "    [1]: function offset=0x00192fb4, "
    "2nd level page offset=0x00000000, LSDA offset=0x00000080\n"
    "    [2]: function offset=0x00192fc4, "
    "2nd level page offset=0x00000e80, LSDA offset=0x00000080\n"
)
rejects(
    lambda: parse_compact_unwind(_unwind_dump(0x193000, extra_top=gap_top), ctrl_text_base),
    match="Missing second-level compact unwind page",
)
gap_entries = parse_compact_unwind(
    _unwind_dump(0x193000, extra_top=gap_top)
    + (
        "    Second level index[1]: offset in section=0x00000e80, "
        "base function offset=0x00192fc4\n"
        "      [0]: function offset=0x00192fc4, encoding[1]=0x02000000\n"
    ),
    ctrl_text_base,
)
rejects(
    lambda: verify_arm64_cvm_unwind(
        ctrl_cvm_addr, ctrl_cvm_sec, ctrl_cvm_bytes, gap_entries, sample_fdes
    ),
    match="ends early at 0x100192fb4",
)


# Control pair for compact unwind second-level page leading gap:
# Page 0 covers [0x00002370..0x0018fd00) ending with a frameless rule at 0x18f000;
# Page 1 starts at 0x0018fd00. Delaying Page 1's first entry to 0x0018fd10 leaves
# [0x10018fd00..0x10018fd10) uncovered (libunwind never falls back to Page 0).
def _two_page_unwind_dump(page1_first_off):
    return (
        "  Top level indices: (count = 3)\n"
        "    [0]: function offset=0x00002370, "
        "2nd level page offset=0x00000080, LSDA offset=0x00000080\n"
        "    [1]: function offset=0x0018fd00, "
        "2nd level page offset=0x00000e80, LSDA offset=0x00000080\n"
        "    [2]: function offset=0x00192fc4, "
        "2nd level page offset=0x00000000, LSDA offset=0x00000080\n"
        "  Second level indices:\n"
        "    Second level index[0]: offset in section=0x00000080, "
        "base function offset=0x00002370\n"
        "      [0]: function offset=0x00002370, encoding[0]=0x0400001f\n"
        "      [1]: function offset=0x0018f000, encoding[1]=0x02000000\n"
        "    Second level index[1]: offset in section=0x00000e80, "
        "base function offset=0x0018fd00\n"
        f"      [0]: function offset=0x{page1_first_off:08x}, encoding[1]=0x02000000\n"
    )


page_head_cvm_addr = ctrl_text_base + 0x18FD00
page_head_cvm_size = 0x192FC4 - 0x18FD00
page_head_cvm_bytes = ARM64_CVM_ENTRY_INSN + nop_insn * ((page_head_cvm_size // 4) - 1)
page_head_cvm_sec = dict(addr=page_head_cvm_addr, size=page_head_cvm_size)

good_two_page = parse_compact_unwind(_two_page_unwind_dump(0x18FD00), ctrl_text_base)
assert lookup_compact_unwind(good_two_page, page_head_cvm_addr) == (
    page_head_cvm_addr,
    UNWIND_ARM64_MODE_FRAMELESS,
)
assert (
    verify_arm64_cvm_unwind(
        page_head_cvm_addr, page_head_cvm_sec, page_head_cvm_bytes, good_two_page, sample_fdes
    )
    == UNWIND_ARM64_MODE_FRAMELESS
)

bad_page_head_gap = parse_compact_unwind(_two_page_unwind_dump(0x18FD10), ctrl_text_base)
assert lookup_compact_unwind(bad_page_head_gap, page_head_cvm_addr) is None
assert lookup_compact_unwind(bad_page_head_gap, page_head_cvm_addr + 12) is None
assert not has_unwind_coverage(page_head_cvm_addr, [], bad_page_head_gap)
assert lookup_compact_unwind(bad_page_head_gap, page_head_cvm_addr + 16) == (
    page_head_cvm_addr + 16,
    UNWIND_ARM64_MODE_FRAMELESS,
)
rejects(
    lambda: verify_arm64_cvm_unwind(
        page_head_cvm_addr, page_head_cvm_sec, page_head_cvm_bytes, bad_page_head_gap, sample_fdes
    ),
    match="Missing compact unwind entry",
)
# Also reject a function starting on Page 0 (0x18f000) that spans across Page 1's leading gap.
spanning_cvm_addr = ctrl_text_base + 0x18F000
spanning_cvm_size = 0x192FC4 - 0x18F000
spanning_cvm_bytes = ARM64_CVM_ENTRY_INSN + nop_insn * ((spanning_cvm_size // 4) - 1)
spanning_cvm_sec = dict(addr=spanning_cvm_addr, size=spanning_cvm_size)
assert (
    verify_arm64_cvm_unwind(
        spanning_cvm_addr, spanning_cvm_sec, spanning_cvm_bytes, good_two_page, sample_fdes
    )
    == UNWIND_ARM64_MODE_FRAMELESS
)
rejects(
    lambda: verify_arm64_cvm_unwind(
        spanning_cvm_addr, spanning_cvm_sec, spanning_cvm_bytes, bad_page_head_gap, sample_fdes
    ),
    match="ends early at 0x10018fd00",
)

# Verify ARM64 ld64 hot-order.txt stays 1:1 aligned with every FAST_OPT_LEAVES symbol.
hot_order_syms = {
    line.strip()
    for line in (Path(__file__).resolve().parents[2] / "cmake/arm64/macos/hot-order.txt")
    .read_text(encoding="utf-8")
    .splitlines()
    if line.strip() and not line.strip().startswith("#")
}
missing_hot_order = [sym for sym in FAST_OPT_LEAVES if ("_" + sym) not in hot_order_syms]
assert not missing_hot_order, f"FAST_OPT_LEAVES missing from hot-order.txt: {missing_hot_order}"

import tempfile

with tempfile.TemporaryDirectory() as _cache_tmp:
    _sub = Path(_cache_tmp) / "sub"
    _sub.mkdir()
    assert not is_cmake_option_on(_sub, "QJS_DISABLE_PARSER")
    (Path(_cache_tmp) / "CMakeCache.txt").write_text(
        "QJS_DISABLE_PARSER:BOOL=ON\nQJS_HYBRID_GC:BOOL=OFF\n", encoding="utf-8"
    )
    assert is_cmake_option_on(_sub, "QJS_DISABLE_PARSER")
    assert not is_cmake_option_on(_sub, "QJS_HYBRID_GC")

print(
    f"MACHO_ARM64_POLICY_OK cputype={hex(CPU_TYPE_ARM64)} "
    "rejects=wrong,32bit,truncated,invalid,opt-section,aliases,unwind-fde,interior-unwind,"
    "sentinel-end,page-head-gap,pure-code,vm-reg-slot,vm-sp-write,cvm-stack-depth,cvm-sp-write"
)
