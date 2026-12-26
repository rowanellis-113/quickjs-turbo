"""Bind a normally linked CMake macOS ARM64 Mach-O image to its generated inputs."""

import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from arm64.macos.macho_arm64 import CPU_TYPE_ARM64, MachOArm64
from arm64.paths_arm64 import upstream_root
from common.macho.verify import (
    FAST_OPT_LEAVES,
    FDE_ROW_RE,
    collect_git_metadata,
    find_xcode_tool,
    has_unwind_coverage,
    is_cmake_option_on,
    parse_compact_unwind,
    parse_eh_frame_fdes,
    require_in_section,
    sha,
    verify_adapt_receipt,
    verify_alias_identity,
    verify_compact_unwind_entry,
    verify_hot_opt_section,
    verify_macho_security,
    verify_pure_code_section,
)

UNWIND_ARM64_MODE_FRAMELESS = 0x02000000
UNWIND_ARM64_MODE_DWARF = 0x03000000

ARM64_VM_SAVE_BYTES = 128
ARM64_VM_PROLOGUE_BYTES = bytes.fromhex(
    "fd7bb8a9"  # stp x29, x30, [sp, #-128]!
    "fd030091"  # mov x29, sp
    "f35301a9"  # stp x19, x20, [sp, #16]
    "f55b02a9"  # stp x21, x22, [sp, #32]
    "f76303a9"  # stp x23, x24, [sp, #48]
    "f96b04a9"  # stp x25, x26, [sp, #64]
    "fb7305a9"  # stp x27, x28, [sp, #80]
)
ARM64_VM_EPILOGUE_BYTES = bytes.fromhex(
    "f35341a9"  # ldp x19, x20, [sp, #16]
    "f55b42a9"  # ldp x21, x22, [sp, #32]
    "f76343a9"  # ldp x23, x24, [sp, #48]
    "f96b44a9"  # ldp x25, x26, [sp, #64]
    "fb7345a9"  # ldp x27, x28, [sp, #80]
    "fd7bc8a8"  # ldp x29, x30, [sp], #128
    "c0035fd6"  # ret
)
ARM64_VM_FP_LR_REGS = {
    "W29": f"[CFA-{ARM64_VM_SAVE_BYTES}]",
    "W30": f"[CFA-{ARM64_VM_SAVE_BYTES - 8}]",
}
ARM64_VM_ALL_SAVED_REGS = {
    **ARM64_VM_FP_LR_REGS,
    **{f"W{reg}": f"[CFA-{ARM64_VM_SAVE_BYTES - (16 + 8 * (reg - 19))}]" for reg in range(19, 29)},
}
ARM64_CVM_ENTRY_INSN = bytes.fromhex("ef0300aa")  # mov x15, x0
ARM64_CFA_RE = re.compile(r"^CFA=WSP(?:\+(\d+))?(?::\s*(.*))?$")


def _parse_arm64_fde_row(rule):
    """Parse a dwarfdump --eh-frame ARM64 row into (cfa_offset, {reg: expr})."""
    m = ARM64_CFA_RE.match(rule.strip())
    if not m:
        raise ValueError(f"Unrecognized ARM64 DWARF CFA rule: {rule!r}")
    cfa_off = int(m.group(1)) if m.group(1) is not None else 0
    regs = {}
    rest = (m.group(2) or "").strip()
    if rest:
        for item in rest.split(","):
            tok = item.strip()
            if "=" not in tok:
                raise ValueError(f"Malformed ARM64 DWARF register rule {tok!r} in {rule!r}")
            reg, expr = tok.split("=", 1)
            regs[reg.strip()] = expr.strip()
    return cfa_off, regs


def _decode_arm64_sp_write(insn):
    """Classify any ARM64 instruction that writes SP (R31).

    Returns None when SP is unmodified, ("sub_imm", bytes) or ("add_imm", bytes)
    for 64-bit `sub/add sp, sp, #imm`, or ("other", kind) for any other SP write
    (including single-register/pair pre-/post-index writeback, extended-reg add/sub,
    logical immediate, or mov-to-sp).
    """
    if (insn & 0x3F00001F) == 0x1100001F:
        sf = (insn >> 31) & 1
        op = (insn >> 30) & 1
        rn = (insn >> 5) & 0x1F
        sh = (insn >> 22) & 1
        imm12 = (insn >> 10) & 0xFFF
        imm = imm12 << (12 if sh else 0)
        if sf == 1 and rn == 31 and ((insn >> 23) & 1) == 0:
            return ("sub_imm" if op else "add_imm", imm)
        return ("other", "add_sub_imm_sp")
    if (insn & 0x3F20001F) == 0x0B20001F:
        return ("other", "add_sub_ext_sp")
    if (insn & 0x1F80001F) == 0x1200001F and ((insn >> 29) & 3) != 3:
        return ("other", "logical_imm_sp")
    if (insn & 0x3A8003E0) == 0x288003E0:
        return ("other", "ldp_stp_writeback_sp")
    if (insn & 0x3B2007E0) == 0x380007E0:
        return ("other", "ldr_str_writeback_sp")
    if (insn & 0xBF8003E0) in (0x0C8003E0, 0x0D8003E0):
        return ("other", "simd_ldst_post_sp")
    return None


def _scan_vm_sp_range(vm_addr, vm_bytes, start_off, end_off, expected):
    """Track every SP-modifying instruction in [start_off..end_off) into expected FDE rows."""
    cur_cfa = ARM64_VM_SAVE_BYTES
    for off in range(start_off, end_off, 4):
        insn = struct.unpack_from("<I", vm_bytes, off)[0]
        sp_eff = _decode_arm64_sp_write(insn)
        if sp_eff is None:
            continue
        kind, val = sp_eff
        if kind == "sub_imm":
            cur_cfa += val
            expected.append((vm_addr + off + 4, cur_cfa, ARM64_VM_ALL_SAVED_REGS))
        elif kind == "add_imm":
            cur_cfa -= val
            if cur_cfa < ARM64_VM_SAVE_BYTES:
                raise ValueError(
                    f"Unbalanced add sp at JS_FrameInterp+{hex(off)} drops CFA to {cur_cfa}"
                )
            expected.append((vm_addr + off + 4, cur_cfa, ARM64_VM_ALL_SAVED_REGS))
        else:
            raise ValueError(
                f"Unexpected SP-modifying instruction ({val}) at JS_FrameInterp+{hex(off)}: "
                f"{hex(insn)}"
            )
    if cur_cfa != ARM64_VM_SAVE_BYTES:
        raise ValueError(
            f"Unbalanced SP adjustments in JS_FrameInterp [{hex(start_off)}..{hex(end_off)}): "
            f"end CFA={cur_cfa}"
        )


def verify_arm64_vm_fde(vm_addr, vm_end, vm_bytes, vm_fde_offset, fde_blocks):
    """Verify JS_FrameInterp DWARF FDE rows match actual ARM64 prologue/epilogue/SP instructions."""
    vm_size = vm_end - vm_addr
    if vm_size < 256 or len(vm_bytes) != vm_size or (vm_size % 4) != 0:
        raise ValueError(f"Invalid __TEXT,__qjs_vm machine-code size: {vm_size}")
    if not vm_bytes.startswith(ARM64_VM_PROLOGUE_BYTES):
        raise ValueError(
            f"Unexpected JS_FrameInterp prologue bytes: {vm_bytes[: len(ARM64_VM_PROLOGUE_BYTES)].hex()}"
        )
    epilogue_off = vm_bytes.find(ARM64_VM_EPILOGUE_BYTES)
    if epilogue_off < len(ARM64_VM_PROLOGUE_BYTES) or (epilogue_off % 4) != 0:
        raise ValueError(
            f"Missing aligned JS_FrameInterp epilogue sequence (offset={epilogue_off})"
        )
    if vm_bytes.find(ARM64_VM_EPILOGUE_BYTES, epilogue_off + 4) != -1:
        raise ValueError("Expected unique JS_FrameInterp epilogue sequence")

    vm_fde_txt = next(txt for off, _, _, txt in fde_blocks if off == vm_fde_offset)
    rows = [(int(m.group(1), 16), m.group(2).strip()) for m in FDE_ROW_RE.finditer(vm_fde_txt)]
    if not rows:
        raise ValueError("Missing decoded DWARF rows in JS_FrameInterp FDE")

    # Build expected (pc, cfa_off, saved_regs) timeline across the entire function,
    # scanning both [prologue_end..epilogue_off) and [epilogue_end..vm_size).
    expected = [
        (vm_addr, 0, {}),
        (vm_addr + 4, ARM64_VM_SAVE_BYTES, ARM64_VM_FP_LR_REGS),
        (vm_addr + len(ARM64_VM_PROLOGUE_BYTES), ARM64_VM_SAVE_BYTES, ARM64_VM_ALL_SAVED_REGS),
    ]
    _scan_vm_sp_range(vm_addr, vm_bytes, len(ARM64_VM_PROLOGUE_BYTES), epilogue_off, expected)
    expected.extend(
        [
            (vm_addr + epilogue_off, ARM64_VM_SAVE_BYTES, ARM64_VM_ALL_SAVED_REGS),
            (vm_addr + epilogue_off + 20, ARM64_VM_SAVE_BYTES, ARM64_VM_FP_LR_REGS),
            (vm_addr + epilogue_off + 24, 0, {}),
            (vm_addr + epilogue_off + 28, ARM64_VM_SAVE_BYTES, ARM64_VM_ALL_SAVED_REGS),
        ]
    )
    body_start = epilogue_off + len(ARM64_VM_EPILOGUE_BYTES)
    _scan_vm_sp_range(vm_addr, vm_bytes, body_start, vm_size, expected)

    if len(rows) != len(expected):
        raise ValueError(
            f"JS_FrameInterp FDE row count mismatch: got {len(rows)}, expected {len(expected)}"
        )
    for idx, ((row_pc, row_rule), (exp_pc, exp_cfa, exp_regs)) in enumerate(zip(rows, expected)):
        got_cfa, got_regs = _parse_arm64_fde_row(row_rule)
        if row_pc != exp_pc or got_cfa != exp_cfa or got_regs != exp_regs:
            raise ValueError(
                f"JS_FrameInterp FDE row {idx} mismatch at {hex(row_pc)} (expected {hex(exp_pc)}): "
                f"got CFA=WSP+{got_cfa} regs={got_regs}, expected CFA=WSP+{exp_cfa} regs={exp_regs}"
            )
    return len(rows)


def verify_arm64_cvm_unwind(cvm_addr, cvm_section, cvm_bytes, compact_entries, fde_blocks):
    """Verify JS_CVMRunFastSegment is a 0-byte frameless leaf with exact 0x02000000 compact unwind."""
    sec_addr = cvm_section["addr"]
    sec_size = cvm_section["size"]
    sec_end = sec_addr + sec_size
    if sec_size < 64 or len(cvm_bytes) != sec_size or (sec_size % 4) != 0:
        raise ValueError(f"Invalid __TEXT,__qjs_cvm section size: {sec_size}")
    if cvm_addr != sec_addr:
        raise ValueError(
            f"Expected JS_CVMRunFastSegment at __TEXT,__qjs_cvm start {hex(sec_addr)}, "
            f"got {hex(cvm_addr)}"
        )
    if not cvm_bytes.startswith(ARM64_CVM_ENTRY_INSN):
        raise ValueError(
            f"Unexpected JS_CVMRunFastSegment entry instruction: {cvm_bytes[:4].hex()} "
            f"(expected {ARM64_CVM_ENTRY_INSN.hex()})"
        )
    for off in range(0, sec_size, 4):
        insn = struct.unpack_from("<I", cvm_bytes, off)[0]
        sp_eff = _decode_arm64_sp_write(insn)
        if sp_eff is not None:
            raise ValueError(
                f"Frameless JS_CVMRunFastSegment unexpectedly modifies SP ({sp_eff[0]}:{sp_eff[1]}) "
                f"at +{hex(off)}: {hex(insn)}"
            )
    cvm_encoding, _ = verify_compact_unwind_entry(
        "JS_CVMRunFastSegment",
        cvm_addr,
        compact_entries,
        fde_blocks,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=sec_end,
    )
    if cvm_encoding != UNWIND_ARM64_MODE_FRAMELESS:
        raise ValueError(
            f"Expected 0-byte frameless compact unwind {hex(UNWIND_ARM64_MODE_FRAMELESS)} for "
            f"JS_CVMRunFastSegment, got {hex(cvm_encoding)}"
        )
    for e_addr, e_enc in compact_entries:
        if cvm_addr < e_addr < sec_end and e_enc != UNWIND_ARM64_MODE_FRAMELESS:
            raise ValueError(
                f"Unexpected compact unwind change at {hex(e_addr)} inside JS_CVMRunFastSegment: "
                f"{hex(e_enc)}"
            )
    return cvm_encoding


REQUIRED_ALIASES = (
    ("qjs_linux_core_js_function_apply", "js_function_apply"),
    ("qjs_aarch64_core_js_function_call", "js_function_call"),
    ("qjs_linux_core_js_array_push", "js_array_push"),
    ("qjs_linux_core_js_math_imul", "js_math_imul"),
    ("qjs_linux_core_js_math_min_max", "js_math_min_max"),
    ("qjs_linux_core_js_string_charCodeAt", "js_string_charCodeAt"),
    ("qjs_linux_core_js_object_create", "js_object_create"),
    ("qjs_linux_core_js_reflect_apply", "js_reflect_apply"),
    ("JS_LinuxVirtualArgumentsPush", "js_frame_arguments_push"),
)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--binary", type=Path, required=True)
    ap.add_argument("--archive", type=Path, required=True)
    ap.add_argument("--parser-disabled", action="store_true")
    a = ap.parse_args()
    source, build, binary, archive = [p.resolve() for p in (a.source, a.build, a.binary, a.archive)]
    generated = build / "generated/aarch64-vm"
    adapt = json.loads((generated / "MACOS-ADAPT.json").read_text(encoding="utf-8"))
    vm = json.loads((generated / "VM.json").read_text(encoding="utf-8"))

    verify_adapt_receipt(adapt, generated, label="macOS ARM64")

    macho = MachOArm64.read(binary)
    text_seg = verify_macho_security(macho, expected_cputype=CPU_TYPE_ARM64)

    vm_section = verify_pure_code_section(macho, "__qjs_vm")
    cvm_section = verify_pure_code_section(macho, "__qjs_cvm")
    pprx_section = verify_pure_code_section(macho, "__qjs_pprx")
    const_section = macho.section("__TEXT", "__const")
    opt_section = macho.section("__TEXT", "__qjs_opt")
    verify_hot_opt_section(opt_section, const_section)
    for sec_name in ("__qjs_text", "__qjs_varg"):
        verify_pure_code_section(macho, sec_name)

    defined_symbols = {s["name"]: s for s in macho.symbols() if s["defined"]}
    required = [
        "JS_FrameInterp",
        "qjs_aarch64_vm_end",
        "qjs_aarch64_publish_original",
        "qjs_aarch64_publish_clean",
        "qjs_aarch64_publish_dirty",
        "qjs_macos_arm64_hash_mul_const",
        "JS_Call",
        "JS_FrameCallEntryDispatch",
        "JS_FrameInterpSlow",
        "JS_CVMRunFastSegment",
        "JS_CVMFastEligible",
        "qjs_macos_arm64_get_fast_vm_tls",
        "JS_FrameMacosArm64HostDirectValue",
        "JS_FrameMacosArm64HostValue",
        "JS_MacosArm64FastSlowStep",
        "JS_FrameAtod",
        "JS_LinuxVirtualArgumentsStep",
        *FAST_OPT_LEAVES,
    ]
    if not (a.parser_disabled or is_cmake_option_on(build, "QJS_DISABLE_PARSER")):
        required.append("JS_CompilerFunctionPlan")
    missing = [name for name in sorted(set(required)) if ("_" + name) not in defined_symbols]
    if missing:
        raise ValueError("Missing required native Mach-O ARM64 symbols: " + ", ".join(missing))

    vm_addr = defined_symbols["_JS_FrameInterp"]["value"]
    vm_end = defined_symbols["_qjs_aarch64_vm_end"]["value"]
    if vm_addr % 64 != 0:
        raise ValueError(f"JS_FrameInterp must be 64-byte aligned, got {hex(vm_addr)}")

    require_in_section(defined_symbols, "JS_FrameInterp", vm_section, "__TEXT,__qjs_vm")
    require_in_section(defined_symbols, "JS_CVMRunFastSegment", cvm_section, "__TEXT,__qjs_cvm")
    for const_sym in (
        "JS_CVMFastEligible",
        "qjs_aarch64_publish_original",
        "qjs_aarch64_publish_clean",
        "qjs_aarch64_publish_dirty",
        "qjs_macos_arm64_hash_mul_const",
    ):
        require_in_section(defined_symbols, const_sym, const_section, "__TEXT,__const")
    for leaf_sym in FAST_OPT_LEAVES:
        require_in_section(defined_symbols, leaf_sym, opt_section, "__TEXT,__qjs_opt")
    verify_alias_identity(defined_symbols, REQUIRED_ALIASES)

    vm_section_end = vm_section["addr"] + vm_section["size"]
    if vm_addr != vm_section["addr"] or vm_end != vm_section_end:
        raise ValueError(
            f"Expected __TEXT,__qjs_vm [{hex(vm_section['addr'])}..{hex(vm_section_end)}) to "
            f"match [JS_FrameInterp..qjs_aarch64_vm_end) [{hex(vm_addr)}..{hex(vm_end)})"
        )
    vm_section_symbols = [
        sym["name"]
        for sym in defined_symbols.values()
        if vm_section["addr"] <= sym["value"] < vm_section_end
    ]
    if sorted(vm_section_symbols) != ["_JS_FrameInterp"]:
        raise ValueError(
            f"Expected __TEXT,__qjs_vm to exclusively contain _JS_FrameInterp, got {vm_section_symbols}"
        )

    cvm_addr = defined_symbols["_JS_CVMRunFastSegment"]["value"]
    cvm_section_end = cvm_section["addr"] + cvm_section["size"]
    if cvm_addr != cvm_section["addr"]:
        raise ValueError(
            f"Expected JS_CVMRunFastSegment at __TEXT,__qjs_cvm start {hex(cvm_section['addr'])}, "
            f"got {hex(cvm_addr)}"
        )
    cvm_section_symbols = [
        sym["name"]
        for sym in defined_symbols.values()
        if cvm_section["addr"] <= sym["value"] < cvm_section_end
    ]
    if sorted(cvm_section_symbols) != ["_JS_CVMRunFastSegment"]:
        raise ValueError(
            f"Expected __TEXT,__qjs_cvm to exclusively contain _JS_CVMRunFastSegment, got {cvm_section_symbols}"
        )

    pprx_section_symbols = [
        sym
        for sym in defined_symbols.values()
        if pprx_section["addr"] <= sym["value"] < pprx_section["addr"] + pprx_section["size"]
    ]
    if not pprx_section_symbols:
        raise ValueError("Expected publication proxy symbols in __TEXT,__qjs_pprx")

    dwarfdump = find_xcode_tool("dwarfdump")
    objdump = find_xcode_tool("objdump")
    otool = find_xcode_tool("otool")

    eh = subprocess.check_output([dwarfdump, "--eh-frame", str(binary)], text=True)
    fde_blocks = parse_eh_frame_fdes(eh)
    spans = [(lo, hi) for _, lo, hi, _ in fde_blocks]

    unwind_out = subprocess.check_output([objdump, "--unwind-info", str(binary)], text=True)
    compact_entries = parse_compact_unwind(unwind_out, text_seg["vmaddr"])

    vm_encoding, vm_fde = verify_compact_unwind_entry(
        "JS_FrameInterp",
        vm_addr,
        compact_entries,
        fde_blocks,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=vm_end,
        require_dwarf=True,
    )
    vm_fde_rows = verify_arm64_vm_fde(
        vm_addr, vm_end, macho.section_data(vm_section), vm_fde[0], fde_blocks
    )
    cvm_encoding = verify_arm64_cvm_unwind(
        cvm_addr, cvm_section, macho.section_data(cvm_section), compact_entries, fde_blocks
    )
    for sym in ("JS_Call", "JS_FrameInterpSlow"):
        addr = defined_symbols["_" + sym]["value"]
        verify_compact_unwind_entry(
            sym, addr, compact_entries, fde_blocks, dwarf_mode=UNWIND_ARM64_MODE_DWARF
        )
    for proxy_sym in pprx_section_symbols:
        if not has_unwind_coverage(proxy_sym["value"], spans, compact_entries):
            raise ValueError(f"Missing unwind coverage for proxy {proxy_sym['name']}")
        entry = next((e for e in compact_entries if e[0] == proxy_sym["value"]), None)
        if entry is not None and (entry[1] & 0x0F000000) == UNWIND_ARM64_MODE_DWARF:
            verify_compact_unwind_entry(
                proxy_sym["name"].lstrip("_"),
                proxy_sym["value"],
                compact_entries,
                fde_blocks,
                dwarf_mode=UNWIND_ARM64_MODE_DWARF,
            )

    otool_out = subprocess.check_output([otool, "-l", str(binary)], text=True)
    (build / "native-macho-arm64.txt").write_text(otool_out, encoding="utf-8")

    cvm_c_enabled = (
        "_JS_CVMResumeEntry" in defined_symbols and "_JS_CVMResumeInternal" in defined_symbols
    )
    debugger_enabled = "_QJS_DebugAttach" in defined_symbols
    backports_path = build / "generated/backports/BACKPORTS.json"
    if backports_path.is_file():
        baseline_jit_enabled = bool(
            json.loads(backports_path.read_text(encoding="utf-8")).get("baseline_jit")
        )
    else:
        baseline_jit_enabled = is_cmake_option_on(build, "QJS_BASELINE_JIT")
    record = dict(
        status="built-normal-CMake-macos-arm64-native-backend",
        register_vm=True,
        cvm_asm_linked=True,
        cvm_fast_segments=cvm_c_enabled,
        baseline_jit=baseline_jit_enabled,
        debugger=debugger_enabled,
        native_opcodes=len(vm["native_opcodes"]),
        vm_aligned_64=True,
        source=str(source),
        binary_sha256=sha(binary),
        archive_sha256=sha(archive),
        backend="MACOS_ARM64",
        cputype=hex(CPU_TYPE_ARM64),
        PIE=True,
        nonexec_stack=True,
        wx_clean=True,
        fde_count=len(spans),
        compact_unwind_count=len(compact_entries),
        vm_compact_unwind=hex(vm_encoding),
        vm_fde_offset=hex(vm_fde[0]),
        vm_fde_rows=vm_fde_rows,
        cvm_compact_unwind=hex(cvm_encoding),
        required_symbols_verified=len(set(required)),
        adapt_sha256=sha(generated / "MACOS-ADAPT.json"),
        vm_sha256=sha(generated / "VM.json"),
    )
    record.update(collect_git_metadata(source, upstream_root(source)))
    (build / "BUILD.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(
        f"MACOS_ARM64_VM_OK cputype={hex(CPU_TYPE_ARM64)} native_opcodes={len(vm['native_opcodes'])} "
        f"align64 full-FDE PIE NX no-WX"
    )


if __name__ == "__main__":
    main()
