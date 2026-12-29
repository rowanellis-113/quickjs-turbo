"""Bind a normally linked CMake macOS x86-64 Mach-O image to its generated inputs."""

import sys as _x86_sys
from pathlib import Path as _X86Path

_x86_sys.path.insert(0, str(_X86Path(__file__).resolve().parents[2]))
from x86.common.paths_x86 import activate_tools as _act_x86, upstream_root

_act_x86()

import argparse
import json
from pathlib import Path
import subprocess

from common.macho.verify import (
    FAST_OPT_LEAVES,
    FDE_ROW_RE,
    collect_git_metadata,
    has_unwind_coverage,
    is_cmake_option_on,
    lookup_compact_unwind,
    parse_compact_unwind,
    parse_eh_frame_fdes,
    require_in_section,
    sha,
    verify_adapt_receipt,
    verify_alias_identity,
    verify_hot_opt_section,
    verify_macho_security,
    verify_pure_code_section,
)
from x86.macos.macho64 import MachO64


REQUIRED_CVM_BODY_RULES = (
    "CFA=RSP+72:",
    "RBX=[CFA-16]",
    "RBP=[CFA-24]",
    "RSI=[CFA-32]",
    "RDI=[CFA-40]",
    "R12=[CFA-48]",
    "R13=[CFA-56]",
    "R14=[CFA-64]",
    "R15=[CFA-72]",
    "RIP=[CFA-8]",
)

# Exact x86-64 SysV machine code emitted by cvm_fast_native.py:
#   Prologue (12B): push rbx, rbp, rsi, rdi, r12, r13, r14, r15
#   Epilogue (13B): pop r15, r14, r13, r12, rdi, rsi, rbp, rbx; ret
CVM_ENDBR64 = bytes.fromhex("f3 0f 1e fa")
CVM_PROLOGUE_BYTES = bytes.fromhex("535556574154415541564157")
CVM_EPILOGUE_BYTES = bytes.fromhex("415f415e415d415c5f5e5d5bc3")
CVM_PROLOGUE_STEPS = (
    (0, "CFA=RSP+8:"),
    (1, "CFA=RSP+16:"),
    (2, "CFA=RSP+24:"),
    (3, "CFA=RSP+32:"),
    (4, "CFA=RSP+40:"),
    (6, "CFA=RSP+48:"),
    (8, "CFA=RSP+56:"),
    (10, "CFA=RSP+64:"),
)
CVM_EPILOGUE_STEPS = (
    (-11, "CFA=RSP+64:"),
    (-9, "CFA=RSP+56:"),
    (-7, "CFA=RSP+48:"),
    (-5, "CFA=RSP+40:"),
    (-4, "CFA=RSP+32:"),
    (-3, "CFA=RSP+24:"),
    (-2, "CFA=RSP+16:"),
    (-1, "CFA=RSP+8:"),
)


def verify_cvm_unwind(
    cvm_addr,
    cvm_section,
    cvm_section_bytes,
    cvm_section_symbols,
    compact_entry,
    fde_blocks,
):
    """Verify JS_CVMRunFastSegment DWARF FDE covers the exclusive __TEXT,__qjs_cvm section."""
    sec_addr = cvm_section["addr"]
    sec_size = cvm_section["size"]
    sec_end = sec_addr + sec_size
    if sec_size < 128 or len(cvm_section_bytes) != sec_size:
        raise ValueError(f"Invalid __TEXT,__qjs_cvm section size: {sec_size}")
    if cvm_addr != sec_addr:
        raise ValueError(
            f"Expected JS_CVMRunFastSegment at __TEXT,__qjs_cvm start {hex(sec_addr)}, got {hex(cvm_addr)}"
        )
    if sorted(cvm_section_symbols) != ["_JS_CVMRunFastSegment"]:
        raise ValueError(
            f"Expected __TEXT,__qjs_cvm to exclusively contain _JS_CVMRunFastSegment, got {cvm_section_symbols}"
        )
    if (
        compact_entry is None
        or compact_entry[0] != cvm_addr
        or (compact_entry[1] & 0x0F000000) != 0x04000000
    ):
        raise ValueError(
            f"Expected DWARF compact unwind mode for JS_CVMRunFastSegment: {compact_entry}"
        )

    expected_fde_offset = compact_entry[1] & 0x00FFFFFF
    cvm_fde = next(
        ((off, lo, hi, txt) for off, lo, hi, txt in fde_blocks if lo == cvm_addr),
        None,
    )
    if cvm_fde is None:
        raise ValueError("Missing DWARF FDE starting at JS_CVMRunFastSegment")
    fde_offset, fde_lo, fde_hi, fde_txt = cvm_fde
    if fde_offset != expected_fde_offset:
        raise ValueError(
            f"Compact unwind FDE offset mismatch for JS_CVMRunFastSegment: "
            f"compact={hex(expected_fde_offset)}, fde={hex(fde_offset)}"
        )
    if fde_hi <= fde_lo or fde_hi > sec_end:
        raise ValueError(
            f"Invalid FDE bounds [{hex(fde_lo)}..{hex(fde_hi)}) for __TEXT,__qjs_cvm end {hex(sec_end)}"
        )
    trailing = sec_end - fde_hi
    if trailing >= 16:
        raise ValueError(
            f"Truncated FDE for JS_CVMRunFastSegment: covers {fde_hi - fde_lo} of {sec_size} bytes"
        )
    if trailing > 0:
        pad = cvm_section_bytes[fde_hi - sec_addr :]
        if any(b not in (0x90, 0x00) for b in pad):
            raise ValueError(f"Non-padding bytes after JS_CVMRunFastSegment FDE end: {pad.hex()}")

    fde_bytes = cvm_section_bytes[: fde_hi - sec_addr]
    # IBT adds an ENDBR64 before the first push. It leaves the entry CFA unchanged.
    prefix_size = len(CVM_ENDBR64) if fde_bytes.startswith(CVM_ENDBR64) else 0
    if not fde_bytes.startswith(CVM_PROLOGUE_BYTES, prefix_size):
        raise ValueError(
            f"Unexpected JS_CVMRunFastSegment push sequence: "
            f"{fde_bytes[prefix_size : prefix_size + len(CVM_PROLOGUE_BYTES)].hex()} "
            f"(expected {CVM_PROLOGUE_BYTES.hex()})"
        )
    if not fde_bytes.endswith(CVM_EPILOGUE_BYTES):
        raise ValueError(
            f"Unexpected JS_CVMRunFastSegment epilogue bytes: {fde_bytes[-13:].hex()} "
            f"(expected {CVM_EPILOGUE_BYTES.hex()})"
        )

    first_push = fde_lo + prefix_size
    expected_body_start = first_push + len(CVM_PROLOGUE_BYTES)

    rows = [(int(m.group(1), 16), m.group(2).strip()) for m in FDE_ROW_RE.finditer(fde_txt)]
    expected_row_count = len(CVM_PROLOGUE_STEPS) + 1 + len(CVM_EPILOGUE_STEPS)
    if len(rows) != expected_row_count:
        raise ValueError(
            f"Expected {expected_row_count} decoded DWARF unwind rows for JS_CVMRunFastSegment, "
            f"got {len(rows)}"
        )

    for idx, (rel_off, expected_cfa) in enumerate(CVM_PROLOGUE_STEPS):
        row_pc, row_rule = rows[idx]
        expected_pc = first_push + rel_off if rel_off else fde_lo
        if row_pc != expected_pc or expected_cfa not in row_rule:
            raise ValueError(
                f"Prologue unwind mismatch at row {idx}: got ({hex(row_pc)}, {row_rule!r}), "
                f"expected ({hex(expected_pc)}, {expected_cfa!r})"
            )

    body_idx = len(CVM_PROLOGUE_STEPS)
    body_pc, body_rule = rows[body_idx]
    if body_pc != expected_body_start or not all(
        tok in body_rule for tok in REQUIRED_CVM_BODY_RULES
    ):
        raise ValueError(
            f"JS_CVMRunFastSegment body unwind row must start at {hex(expected_body_start)} "
            f"with full CFA=RSP+72 rules; got ({hex(body_pc)}, {body_rule!r})"
        )

    for offset_idx, (rel_end, expected_cfa) in enumerate(CVM_EPILOGUE_STEPS):
        row_pc, row_rule = rows[body_idx + 1 + offset_idx]
        expected_pc = fde_hi + rel_end
        if row_pc != expected_pc or expected_cfa not in row_rule:
            raise ValueError(
                f"Epilogue unwind mismatch at step {offset_idx}: got ({hex(row_pc)}, {row_rule!r}), "
                f"expected ({hex(expected_pc)}, {expected_cfa!r})"
            )
    return fde_offset, fde_lo, fde_hi


REQUIRED_OPT_ASM_SYMS = (
    "JS_FrameLinuxNullProtoOpcode",
    "JS_LinuxPutVar",
    "JS_LinuxGetArrayElStrObj",
    "JS_LinuxPutArrayElStrKey",
    "JS_LinuxPutArrayElRcFree",
    "JS_LinuxPutArrayElObjInt",
    "JS_LinuxForInNext",
    "JS_LinuxDefineField",
    "JS_LinuxFClosure",
    "JS_LinuxFClosure8",
    "JS_LinuxCheckBrand",
    "JS_LinuxAddBrand",
    "JS_LinuxIn",
    "JS_LinuxForInStart",
    "JS_LinuxCopyDataProperties",
    "JS_LinuxCloseLoc",
    "JS_LinuxGetPrivateField",
    "JS_LinuxPutPrivateField",
    "JS_LinuxDefinePrivateField",
    "JS_LinuxForOfStart",
    "JS_LinuxForOfNext",
    "JS_LinuxIteratorClose",
    "JS_LinuxDefineArrayEl",
    "JS_LinuxArrayFrom",
    "JS_LinuxDelete",
    "JS_LinuxRest",
    "JS_LinuxAppend",
    "JS_LinuxApply",
)
HYBRID_GC_OPT_ASM_SYMS = ("JS_LinuxGetArrayElStrKey",)


def expected_opt_asm_syms(layout):
    if layout.get("offsets", {}).get("JSRuntime.drc_ok") is not None:
        return REQUIRED_OPT_ASM_SYMS + HYBRID_GC_OPT_ASM_SYMS
    return REQUIRED_OPT_ASM_SYMS


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--binary", type=Path, required=True)
    ap.add_argument("--archive", type=Path, required=True)
    ap.add_argument("--parser-disabled", action="store_true")
    a = ap.parse_args()
    source, build, binary, archive = [p.resolve() for p in (a.source, a.build, a.binary, a.archive)]
    generated = build / "generated/macos-native"
    adapt = json.loads((generated / "MACOS-ADAPT.json").read_text(encoding="utf-8"))
    vm = json.loads((generated / "VM.json").read_text(encoding="utf-8"))
    layout = json.loads((build / "generated/macos-abi/layout.json").read_text(encoding="utf-8"))

    verify_adapt_receipt(adapt, generated)

    macho = MachO64.read(binary)
    text_seg = verify_macho_security(macho)

    varg_section = macho.section("__TEXT", "__qjs_varg")
    if varg_section["size"] == 0:
        raise ValueError("Empty virtual arguments code section")
    cvm_section = verify_pure_code_section(macho, "__qjs_cvm", label="CVM fast-segment code")
    const_section = macho.section("__TEXT", "__const")
    opt_section = macho.section("__TEXT", "__qjs_opt")
    verify_hot_opt_section(opt_section, const_section)
    if layout.get("property_ic"):
        verify_pure_code_section(macho, "__qjs_icext", label="extended IC code")

    defined_symbols = {s["name"]: s for s in macho.symbols() if s["defined"]}
    fast_opt_leaves = tuple(
        s for s in FAST_OPT_LEAVES if layout.get("property_ic") or s != "JS_FastPutVarInitCell"
    )
    required = [
        vm["private_entry"],
        *vm["helper_mapping"].values(),
        *vm.get("extra_native_functions", []),
        *vm.get("extra_vm_functions", []),
        *vm.get("returning_forward_functions", []),
        *fast_opt_leaves,
        "JS_Call",
        "JS_FrameCallEntryDispatch",
        "JS_LinuxVirtualArgumentsStep",
        "JS_LinuxVirtualArgumentsPush",
        "JS_FrameAtod",
        "JS_LinuxIntExpressionInit",
        "JS_CVMRunFastSegment",
        "JS_CVMFastEligible",
    ]
    if not (a.parser_disabled or is_cmake_option_on(build, "QJS_DISABLE_PARSER")):
        required.append("JS_CompilerFunctionPlan")
    opt_asm_syms = expected_opt_asm_syms(layout)
    if vm.get("native_c_invoke"):
        required.extend(opt_asm_syms)
        required.extend(
            (
                "JS_LinuxHostExtraFast",
                "qjs_linux_charcodeat_private",
                "qjs_linux_math_imul_private",
            )
        )
    missing = [name for name in sorted(set(required)) if ("_" + name) not in defined_symbols]
    if missing:
        raise ValueError("Missing required native Mach-O symbols: " + ", ".join(missing[:20]))

    hot_order_path = source / "cmake/x86/macos/hot-order.txt"
    if (
        hot_order_path.is_file()
        and layout.get("property_ic")
        and layout.get("offsets", {}).get("JSRuntime.drc_ok") is not None
        and vm.get("native_c_invoke")
    ):
        hot_order_syms = [
            line.strip()
            for line in hot_order_path.read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.strip().startswith("#")
        ]
        hit_syms = [s for s in hot_order_syms if s in defined_symbols]
        if hot_order_syms and (len(hit_syms) * 100 < len(hot_order_syms) * 90):
            miss_hot = [s for s in hot_order_syms if s not in defined_symbols]
            raise ValueError(
                f"x86 hot-order.txt hit rate too low ({len(hit_syms)}/{len(hot_order_syms)}); "
                f"missing: {miss_hot[:10]}"
            )

    require_in_section(defined_symbols, "JS_CVMRunFastSegment", cvm_section, "__TEXT,__qjs_cvm")
    require_in_section(defined_symbols, "JS_CVMFastEligible", const_section, "__TEXT,__const")
    require_in_section(
        defined_symbols, "JS_LinuxVirtualArgumentsStep", varg_section, "__TEXT,__qjs_varg"
    )
    for leaf_sym in fast_opt_leaves:
        require_in_section(defined_symbols, leaf_sym, opt_section, "__TEXT,__qjs_opt")
    for opt_asm_sym in opt_asm_syms:
        if vm.get("native_c_invoke") or ("_" + opt_asm_sym) in defined_symbols:
            require_in_section(defined_symbols, opt_asm_sym, opt_section, "__TEXT,__qjs_opt")
        dirty_sym = "dirty_" + opt_asm_sym
        if ("_" + dirty_sym) in defined_symbols:
            require_in_section(defined_symbols, dirty_sym, opt_section, "__TEXT,__qjs_opt")
    if vm.get("native_c_invoke"):
        cspc_section = verify_pure_code_section(
            macho, "__qjs_cspc", label="C-special fast-leaf code"
        )
        require_in_section(
            defined_symbols, "qjs_linux_charcodeat_private", cspc_section, "__TEXT,__qjs_cspc"
        )
        require_in_section(
            defined_symbols, "qjs_linux_math_imul_private", cspc_section, "__TEXT,__qjs_cspc"
        )
        verify_alias_identity(
            defined_symbols,
            (
                ("qjs_linux_core_js_function_apply", "js_function_apply"),
                ("qjs_linux_core_js_function_call", "js_function_call"),
                ("qjs_linux_core_js_array_push", "js_array_push"),
                ("qjs_linux_core_js_math_imul", "js_math_imul"),
                ("qjs_linux_core_js_math_min_max", "js_math_min_max"),
                ("qjs_linux_core_js_string_charCodeAt", "js_string_charCodeAt"),
                ("qjs_linux_core_js_object_create", "js_object_create"),
                ("qjs_linux_core_js_reflect_apply", "js_reflect_apply"),
            ),
        )

    # Verify DWARF EH frame coverage for assembly VM entries and compact unwind / EH frame
    # coverage for compiled C entries.
    eh = subprocess.check_output(["dwarfdump", "--eh-frame", str(binary)], text=True)
    fde_blocks = parse_eh_frame_fdes(eh)
    spans = [(lo, hi) for _, lo, hi, _ in fde_blocks]
    if not spans:
        raise ValueError("Missing DWARF EH frame FDE entries in Mach-O binary")

    unwind_out = subprocess.check_output(["objdump", "--unwind-info", str(binary)], text=True)
    compact_entries = parse_compact_unwind(unwind_out, text_seg["vmaddr"])

    for check_sym in (vm["private_entry"], "JS_Call", "JS_CVMRunFastSegment"):
        addr = defined_symbols["_" + check_sym]["value"]
        if not any(lo <= addr < hi for lo, hi in spans):
            raise ValueError("Missing EH frame FDE for native ASM symbol: " + check_sym)

    cvm_addr = defined_symbols["_JS_CVMRunFastSegment"]["value"]
    cvm_section_symbols = [
        sym["name"]
        for sym in defined_symbols.values()
        if cvm_section["addr"] <= sym["value"] < cvm_section["addr"] + cvm_section["size"]
    ]
    verify_cvm_unwind(
        cvm_addr,
        cvm_section,
        macho.section_data(cvm_section),
        cvm_section_symbols,
        lookup_compact_unwind(compact_entries, cvm_addr),
        fde_blocks,
    )

    for check_sym in ("JS_LinuxVirtualArgumentsStep", "JS_LinuxVirtualArgumentsPush"):
        addr = defined_symbols["_" + check_sym]["value"]
        if not has_unwind_coverage(addr, spans, compact_entries):
            raise ValueError("Missing unwind coverage for native C symbol: " + check_sym)

    otool_out = subprocess.check_output(["otool", "-l", str(binary)], text=True)
    (build / "native-macho.txt").write_text(otool_out, encoding="utf-8")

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
        baseline_jit_enabled = layout.get("offsets", {}).get("JSRuntime.tjit_rt") is not None
    record = dict(
        status="built-normal-CMake-macos-x86_64-native-backend",
        register_vm=True,
        cvm_asm_linked=True,
        cvm_fast_segments=cvm_c_enabled,
        baseline_jit=baseline_jit_enabled,
        debugger=debugger_enabled,
        internal_quota=True,
        internal_entry_routed=True,
        source=str(source),
        binary_sha256=sha(binary),
        archive_sha256=sha(archive),
        backend="MACOS_X86_64",
        PIE=True,
        nonexec_stack=True,
        wx_clean=True,
        fde_count=len(spans),
        required_symbols_verified=len(set(required)),
        adapt_sha256=sha(generated / "MACOS-ADAPT.json"),
        vm_sha256=sha(generated / "VM.json"),
        layout=str(build / "generated/macos-abi/layout.json"),
        layout_sha256=sha(build / "generated/macos-abi/layout.json"),
    )
    record.update(collect_git_metadata(source, upstream_root(source)))
    (build / "BUILD.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print("MACOS NATIVE CMAKE IMAGE BOUND", binary)


if __name__ == "__main__":
    main()
