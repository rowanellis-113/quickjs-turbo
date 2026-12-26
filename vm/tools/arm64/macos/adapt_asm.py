"""ARM64 ELF -> Darwin Mach-O assembly adaptation for macOS ARM64."""

import re

from arm64.macos.tls_layout import TLS_IC_OFFSETS
from common.macho.c_adapt import sha

ASM_SECTION_MAP = {
    ".text": "__TEXT,__qjs_vm,regular,pure_instructions",
    ".rodata.qjs_aarch64_dispatch": "__TEXT,__const",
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

SCALAR_CONTROL_SYMBOLS = (
    "JS_FrameOwnBytecodeData",
    "JS_FrameNumberPropertyControl",
    "JS_LinuxCInvokeControl",
    "JS_LinuxDensePopControl",
    "JS_LinuxDensePopLeafControl",
)

OPTIONAL_SCALAR_BYTE_SYMBOLS = ("JS_LinuxComparisonControl",)

SCALAR_WORD_CONTROL_SYMBOLS = (
    "JS_FrameLooseEqMode",
    "JS_FrameReferenceMode",
)


def _relax_scalar_control_loads(text):
    """Relax acquire barriers to plain relaxed byte loads on read-mostly scalar control flags."""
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
    for sym in OPTIONAL_SCALAR_BYTE_SYMBOLS:
        ldarb_pat = re.compile(
            rf"(    adrp (x\d+), {sym}\n"
            rf"    add \2, \2, :lo12:{sym}\n"
            rf"    )ldarb (w\d+), \[\2\]\n"
        )
        text, n_relaxed = ldarb_pat.subn(r"\1ldrb \3, [\2]\n", text)
        if n_relaxed:
            counts[sym] = (n_relaxed, 0, 0)
    for sym in SCALAR_WORD_CONTROL_SYMBOLS:
        ldar_pat = re.compile(
            rf"(    adrp (x\d+), {sym}\n"
            rf"    add \2, \2, :lo12:{sym}\n"
            rf"    )ldar (w\d+), \[\2\]\n"
        )
        text, n_wrel = ldar_pat.subn(r"\1ldr \3, [\2]\n", text)
        if n_wrel:
            counts[sym] = (n_wrel, 0, 0)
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
        text = text.replace(old_tail, f"    ldr x4, [x29, #112]\n    b {new_target}\n", 1)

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
    return text.replace(iter_close_anchor, iter_close_fast, 1)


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
            stack.append((True, False))
            continue
        if s == "#ifndef QJS_AARCH64_VM_INSTRUMENT":
            stack.append((True, all(e for _, e in stack)))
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


PURE_CODE_DATA_RE = re.compile(
    r"^\.(?:byte|short|hword|2byte|word|long|4byte|quad|xword|8byte|"
    r"ascii|asciz|string|zero|space|fill)\b"
)


def _rewrite_vm_pure_code_and_tables(rendered):
    """Keep __TEXT,__qjs_vm and __TEXT,__qjs_cvm strictly pure instructions and split proxies."""
    old_vm = ".p2align 6\n.globl _JS_FrameInterp\n"
    if rendered.count(old_vm) != 1:
        raise ValueError("Expected unique .p2align 6 before _JS_FrameInterp")
    rendered = rendered.replace(old_vm, ".p2align 7\n.globl _JS_FrameInterp\n", 1)

    # Apple Clang's llvm-mc fails to restore its tracked CFA offset across
    # `.cfi_remember_state` / `.cfi_def_cfa_offset 0` / `.cfi_restore_state`,
    # causing subsequent `.cfi_adjust_cfa_offset` directives to reset CFA to SP+0.
    # Re-establish `ARM_VM_SAVE_BYTES` explicitly right after `.cfi_restore_state`.
    old_restore = ".cfi_def_cfa_offset 0\nret\n.cfi_restore_state\n"
    if rendered.count(old_restore) != 1:
        raise ValueError("Expected unique epilogue .cfi_restore_state in _JS_FrameInterp")
    rendered = rendered.replace(
        old_restore,
        ".cfi_def_cfa_offset 0\nret\n.cfi_restore_state\n.cfi_def_cfa_offset ARM_VM_SAVE_BYTES\n",
        1,
    )

    old_cvm = ".section __TEXT,__qjs_cvm,regular,pure_instructions\n.p2align 4\n"
    if rendered.count(old_cvm) != 1:
        raise ValueError("Expected unique .p2align 4 for __TEXT,__qjs_cvm")
    rendered = rendered.replace(
        old_cvm, ".section __TEXT,__qjs_cvm,regular,pure_instructions\n.p2align 7\n", 1
    )

    # Relocate the two 64-bit multiplicative hash constants out of pure-instruction sections
    # into __TEXT,__const so __qjs_vm and __qjs_cvm contain only instructions (no data-in-code).
    vm_const_block = ".p2align 3\nLfast_hash_mul_const:\n.quad 0x61c8864680b583eb\n"
    cvm_const_block = ".p2align 3\nLcvm_hash_mul_const:\n.quad 0x61c8864680b583eb\n"
    if rendered.count(vm_const_block) != 1 or rendered.count(cvm_const_block) != 1:
        raise ValueError("Expected unique Lfast_hash_mul_const and Lcvm_hash_mul_const pools")
    rendered = rendered.replace(vm_const_block, "", 1).replace(cvm_const_block, "", 1)

    rendered, n_vm_const = re.subn(
        r"^ldr (x\d+), Lfast_hash_mul_const$",
        r"adrp \1, _qjs_macos_arm64_hash_mul_const@PAGE\n"
        r"ldr \1, [\1, _qjs_macos_arm64_hash_mul_const@PAGEOFF]",
        rendered,
        flags=re.M,
    )
    rendered, n_cvm_const = re.subn(
        r"^ldr (x\d+), Lcvm_hash_mul_const$",
        r"adrp \1, _qjs_macos_arm64_hash_mul_const@PAGE\n"
        r"ldr \1, [\1, _qjs_macos_arm64_hash_mul_const@PAGEOFF]",
        rendered,
        flags=re.M,
    )
    if n_vm_const < 1 or n_cvm_const < 1:
        raise ValueError(
            f"Expected >=1 hash constant load in VM and CVM, got vm={n_vm_const}, cvm={n_cvm_const}"
        )

    # Bind _qjs_aarch64_vm_end to _JS_FrameInterp's atom via .alt_entry and isolate the
    # publication proxy trampolines in their own pure-instruction section (__TEXT,__qjs_pprx).
    old_vm_end = (
        ".cfi_endproc\n"
        ".globl _qjs_aarch64_vm_end\n"
        ".private_extern _qjs_aarch64_vm_end\n"
        "_qjs_aarch64_vm_end:\n"
    )
    if rendered.count(old_vm_end) != 1:
        raise ValueError("Expected unique _qjs_aarch64_vm_end marker after _JS_FrameInterp")
    rendered = rendered.replace(
        old_vm_end,
        ".cfi_endproc\n"
        ".globl _qjs_aarch64_vm_end\n"
        ".private_extern _qjs_aarch64_vm_end\n"
        ".alt_entry _qjs_aarch64_vm_end\n"
        "_qjs_aarch64_vm_end:\n"
        ".section __TEXT,__qjs_pprx,regular,pure_instructions\n",
        1,
    )

    # Frameless proxies use the default ARM64 CFA (sp + 0); omitting redundant
    # `.cfi_def_cfa sp, 0` lets LLVM emit compact frameless unwind (0x02000000)
    # instead of 29 redundant DWARF FDEs.
    rendered = rendered.replace(".cfi_startproc\n.cfi_def_cfa sp, 0\n", ".cfi_startproc\n")

    # Rebase the 3 jump tables in __TEXT,__const relative to _JS_FrameInterp so every
    # .word entry is a pure assembly-time constant with zero Mach-O relocations.
    old_init_loops = (
        "Lfast_env_store:\n"
        "adrp x4, Ldispatch_table@PAGE\n"
        "add x4, x4, Ldispatch_table@PAGEOFF\n"
        "adrp x5, Lfast_orig_ptrs@PAGE\n"
        "add x5, x5, Lfast_orig_ptrs@PAGEOFF\n"
        "mov w8, #0\n"
        "Lfast_ptrs_loop0:\n"
        "ldrsw x6, [x4, x8, lsl #2]\n"
        "add x6, x4, x6\n"
        "str x6, [x5, x8, lsl #3]\n"
        "add w8, w8, #1\n"
        "cmp w8, #256\n"
        "b.lo Lfast_ptrs_loop0\n"
        "adrp x4, _qjs_aarch64_publish_clean@PAGE\n"
        "add x4, x4, _qjs_aarch64_publish_clean@PAGEOFF\n"
        "adrp x5, Lfast_clean_ptrs@PAGE\n"
        "add x5, x5, Lfast_clean_ptrs@PAGEOFF\n"
        "mov w8, #0\n"
        "Lfast_ptrs_loop1:\n"
        "ldrsw x6, [x4, x8, lsl #2]\n"
        "add x6, x4, x6\n"
        "str x6, [x5, x8, lsl #3]\n"
        "add w8, w8, #1\n"
        "cmp w8, #256\n"
        "b.lo Lfast_ptrs_loop1\n"
        "adrp x4, _qjs_aarch64_publish_dirty@PAGE\n"
        "add x4, x4, _qjs_aarch64_publish_dirty@PAGEOFF\n"
        "adrp x5, Lfast_dirty_ptrs@PAGE\n"
        "add x5, x5, Lfast_dirty_ptrs@PAGEOFF\n"
        "mov w8, #0\n"
        "Lfast_ptrs_loop2:\n"
        "ldrsw x6, [x4, x8, lsl #2]\n"
        "add x6, x4, x6\n"
        "str x6, [x5, x8, lsl #3]\n"
        "add w8, w8, #1\n"
        "cmp w8, #256\n"
        "b.lo Lfast_ptrs_loop2\n"
    )
    if rendered.count(old_init_loops) != 1:
        raise ValueError("Expected unique dispatch pointer materialization loops in ARM64 VM")
    new_init_loops = (
        old_init_loops.replace(
            "Lfast_env_store:\n",
            "Lfast_env_store:\n"
            "adrp x9, _JS_FrameInterp@PAGE\n"
            "add x9, x9, _JS_FrameInterp@PAGEOFF\n",
            1,
        )
        .replace(
            "adrp x4, Ldispatch_table@PAGE\nadd x4, x4, Ldispatch_table@PAGEOFF\n",
            "adrp x4, _qjs_aarch64_publish_original@PAGE\n"
            "add x4, x4, _qjs_aarch64_publish_original@PAGEOFF\n",
            1,
        )
        .replace("add x6, x4, x6\n", "add x6, x9, x6\n")
    )
    rendered = rendered.replace(old_init_loops, new_init_loops, 1)

    rendered, n_rebased = re.subn(
        r"^\.word (L[A-Za-z0-9_]+) - (?:Ldispatch_table|_qjs_aarch64_publish_(?:clean|dirty))$",
        r".word \1 - _JS_FrameInterp",
        rendered,
        flags=re.M,
    )
    if n_rebased != 768:
        raise ValueError(f"Expected 768 jump-table entries (3 x 256) to rebase, got {n_rebased}")

    # Anchor anonymous L-prefixed data blocks with non-local Mach-O symbols so
    # .subsections_via_symbols assigns each block a well-defined atom.
    anchors = (
        (
            ".section __TEXT,__const\nLfast_env_s0:\n",
            ".section __TEXT,__const\n"
            ".p2align 3\n"
            ".private_extern _qjs_macos_arm64_hash_mul_const\n"
            "_qjs_macos_arm64_hash_mul_const:\n"
            ".quad 0x61c8864680b583eb\n"
            ".private_extern _qjs_macos_arm64_fast_env_strs\n"
            "_qjs_macos_arm64_fast_env_strs:\n"
            "Lfast_env_s0:\n",
            "fast_env_s0 anchor",
        ),
        (
            ".section __TEXT,__const\nLfast_pol_ops_16:\n",
            ".section __TEXT,__const\n"
            ".private_extern _qjs_macos_arm64_fast_pol_ops\n"
            "_qjs_macos_arm64_fast_pol_ops:\n"
            "Lfast_pol_ops_16:\n",
            "fast_pol_ops_16 anchor",
        ),
        (
            ".section __DATA,__qjs_fvm\n.p2align 13\nLfast_clean_ptrs:\n",
            ".section __DATA,__qjs_fvm\n"
            ".p2align 13\n"
            ".private_extern _qjs_macos_arm64_fast_vm_state\n"
            "_qjs_macos_arm64_fast_vm_state:\n"
            "Lfast_clean_ptrs:\n",
            "fast_clean_ptrs anchor",
        ),
        (
            ".section __DATA_CONST,__const\n.p2align 3\nLcvm_fast_table:\n",
            ".section __DATA_CONST,__const\n"
            ".p2align 3\n"
            ".private_extern _qjs_macos_arm64_cvm_fast_table\n"
            "_qjs_macos_arm64_cvm_fast_table:\n"
            "Lcvm_fast_table:\n",
            "cvm_fast_table anchor",
        ),
    )
    for old, new, label in anchors:
        if rendered.count(old) != 1:
            raise ValueError(f"Expected unique {label} in adapted ARM64 VM assembly")
        rendered = rendered.replace(old, new, 1)
    return rendered


def _verify_pure_instruction_sections(name, rendered):
    """Fail loudly if any data directive remains inside a pure_instructions Mach-O section."""
    sec = None
    for lineno, raw in enumerate(rendered.splitlines(), 1):
        line = raw.strip()
        if line.startswith(".section "):
            sec = line[9:]
        elif sec and "pure_instructions" in sec and PURE_CODE_DATA_RE.match(line):
            raise ValueError(
                f"Data directive {line!r} in pure_instructions section {sec!r} at {name}:{lineno}"
            )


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
    alt_entry_syms = set()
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

        line = re.sub(r"(?<![A-Za-z0-9_])\.L([A-Za-z0-9_\\@]+)", r"L\1", line)
        line = re.sub(r"\badrp\s+(x\d+),\s*\\(\w+)$", r"adrp \1, _\\\2@PAGE", line)
        line = re.sub(r":lo12:\\(\w+)", r"_\\\1@PAGEOFF", line)
        line = rewrite_syms(line)
        line = re.sub(r"\badrp\s+(x\d+),\s*([A-Za-z_][A-Za-z0-9_]*)$", r"adrp \1, \2@PAGE", line)
        line = re.sub(r":lo12:([A-Za-z_][A-Za-z0-9_]*)", r"\1@PAGEOFF", line)

        # Split multi-entry frameless leaf procedures at global labels while keeping
        # fallthrough/shared local labels attached to the parent atom via .alt_entry.
        if in_cfi and not cfi_has_frame and re.fullmatch(r"_[A-Za-z0-9_]+:", line):
            sym = line[:-1]
            alt_entry_syms.add(sym)
            out_lines.append(".cfi_endproc")
            out_lines.append(f".alt_entry {sym}")
            out_lines.append(line)
            out_lines.append(f"L_alt{sym}:")
            out_lines.append(".cfi_startproc")
            continue

        out_lines.append(line)

    # Under .subsections_via_symbols, ARM64 conditional branches must target local labels.
    if alt_entry_syms:
        cond_br_re = re.compile(
            r"^((?:b\.[a-z]{2}|cbn?z\s+[xw]\d+,|tbn?z\s+[xw]\d+,\s*#[^,]+,)\s+)("
            + "|".join(map(re.escape, sorted(alt_entry_syms, key=len, reverse=True)))
            + r")$"
        )
        out_lines = [cond_br_re.sub(r"\1L_alt\2", ln) for ln in out_lines]

    out_lines.append(".subsections_via_symbols")
    rendered = "\n".join(out_lines) + "\n"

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
    reserved_x18_re = re.compile(r"\b[xw]18\b", re.I)
    for lineno, check_line in enumerate(out_lines, 1):
        code = check_line.split("//", 1)[0].split(";", 1)[0]
        if reserved_x18_re.search(code):
            raise ValueError(
                f"Reserved Darwin ARM64 platform register x18/w18 in {name}:{lineno}: {check_line}"
            )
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

    prefixed_global = set()
    for txt in raw_texts.values():
        _, ext, undef = _scan_asm_symbols(txt)
        prefixed_global |= ext | undef
    prefixed_global -= ARM64_RESERVED

    asm_hashes = {}
    for name, txt in raw_texts.items():
        rendered = _adapt_one_asm(name, txt, prefixed_global)
        if name == vm_name:
            rendered = _rewrite_vm_pure_code_and_tables(rendered)
        _verify_pure_instruction_sections(name, rendered)
        dst = output / name
        dst.write_text(rendered, encoding="utf-8")
        asm_hashes[name] = sha(dst)
    return asm_hashes, sorted(prefixed_global)
