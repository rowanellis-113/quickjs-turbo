"""ARM64 Mach-O parser, adapter, and machine policy checks."""

from pathlib import Path
import struct
import sys

TOOLS_DIR = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS_DIR))
from arm64.macos.adapt_macho import (
    SCALAR_CONTROL_SYMBOLS,
    _adapt_one_asm,
    _relax_scalar_control_loads,
)
from arm64.macos.macho_arm64 import CPU_TYPE_ARM64, MH_MAGIC_64, MH_OBJECT, MachOArm64


def fixture(cputype=CPU_TYPE_ARM64, magic=MH_MAGIC_64):
    return struct.pack("<IIIIIIII", magic, cputype, 0, MH_OBJECT, 0, 0, 0, 0)


def rejects(action):
    try:
        action()
    except ValueError:
        return
    raise AssertionError("Unreviewed/wrong ARM64 Mach-O accepted")


arm = fixture(CPU_TYPE_ARM64)
foreign = fixture(0x01000007)
assert MachOArm64(arm).cputype == CPU_TYPE_ARM64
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

print(f"MACHO_ARM64_POLICY_OK cputype={hex(CPU_TYPE_ARM64)} rejects=wrong,32bit,truncated,invalid")
