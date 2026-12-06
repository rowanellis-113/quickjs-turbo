"""Bind a normally linked CMake macOS ARM64 Mach-O image to its generated inputs."""

import argparse
import json
from pathlib import Path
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

UNWIND_ARM64_MODE_DWARF = 0x03000000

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
        "JS_CompilerFunctionPlan",
        "JS_FrameAtod",
        "JS_LinuxVirtualArgumentsStep",
        *FAST_OPT_LEAVES,
    ]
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
    vm_fde_txt = next(txt for off, _, _, txt in fde_blocks if off == vm_fde[0])
    vm_rows = [(int(m.group(1), 16), m.group(2).strip()) for m in FDE_ROW_RE.finditer(vm_fde_txt)]
    body_rows = [(pc, rule) for pc, rule in vm_rows if pc > vm_addr + 200]
    if not body_rows:
        raise ValueError("Missing decoded post-epilogue DWARF rows in JS_FrameInterp FDE")
    required_regs = tuple(f"W{r}=[CFA-" for r in (*range(19, 31),))
    for row_pc, row_rule in body_rows:
        if not row_rule.startswith("CFA=WSP+"):
            raise ValueError(
                f"JS_FrameInterp FDE body row at {hex(row_pc)} lost CFA frame offset: {row_rule!r}"
            )
        cfa_off = int(row_rule.split("CFA=WSP+", 1)[1].split(":", 1)[0])
        if cfa_off < 128 or not all(tok in row_rule for tok in required_regs):
            raise ValueError(
                f"JS_FrameInterp FDE body row at {hex(row_pc)} has invalid CFA/register rules: "
                f"{row_rule!r}"
            )
    cvm_encoding, _ = verify_compact_unwind_entry(
        "JS_CVMRunFastSegment",
        cvm_addr,
        compact_entries,
        fde_blocks,
        dwarf_mode=UNWIND_ARM64_MODE_DWARF,
        end_addr=cvm_section_end,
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
    record = dict(
        status="built-normal-CMake-macos-arm64-native-backend",
        register_vm=True,
        cvm_asm_linked=True,
        cvm_fast_segments=cvm_c_enabled,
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
