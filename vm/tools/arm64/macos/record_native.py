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
    collect_git_metadata,
    find_xcode_tool,
    has_unwind_coverage,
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
    const_section = macho.section("__TEXT", "__const")
    opt_section = macho.section("__TEXT", "__qjs_opt")
    verify_hot_opt_section(opt_section, const_section)
    for sec_name in ("__qjs_text", "__qjs_varg"):
        verify_pure_code_section(macho, sec_name)

    defined_symbols = {s["name"]: s for s in macho.symbols() if s["defined"]}
    required = [
        "JS_FrameInterp",
        "qjs_aarch64_vm_end",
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
    if vm_addr % 64 != 0:
        raise ValueError(f"JS_FrameInterp must be 64-byte aligned, got {hex(vm_addr)}")

    require_in_section(defined_symbols, "JS_FrameInterp", vm_section, "__TEXT,__qjs_vm")
    require_in_section(defined_symbols, "JS_CVMRunFastSegment", cvm_section, "__TEXT,__qjs_cvm")
    require_in_section(defined_symbols, "JS_CVMFastEligible", const_section, "__TEXT,__const")
    for leaf_sym in FAST_OPT_LEAVES:
        require_in_section(defined_symbols, leaf_sym, opt_section, "__TEXT,__qjs_opt")
    verify_alias_identity(defined_symbols, REQUIRED_ALIASES)

    cvm_section_symbols = [
        sym["name"]
        for sym in defined_symbols.values()
        if cvm_section["addr"] <= sym["value"] < cvm_section["addr"] + cvm_section["size"]
    ]
    if sorted(cvm_section_symbols) != ["_JS_CVMRunFastSegment"]:
        raise ValueError(
            f"Expected __TEXT,__qjs_cvm to exclusively contain _JS_CVMRunFastSegment, got {cvm_section_symbols}"
        )

    dwarfdump = find_xcode_tool("dwarfdump")
    objdump = find_xcode_tool("objdump")
    otool = find_xcode_tool("otool")

    eh = subprocess.check_output([dwarfdump, "--eh-frame", str(binary)], text=True)
    fde_blocks = parse_eh_frame_fdes(eh)
    spans = [(lo, hi) for _, lo, hi, _ in fde_blocks]

    unwind_out = subprocess.check_output([objdump, "--unwind-info", str(binary)], text=True)
    compact_entries = parse_compact_unwind(unwind_out, text_seg["vmaddr"])

    for sym in ("JS_FrameInterp", "JS_CVMRunFastSegment", "JS_Call", "JS_FrameInterpSlow"):
        addr = defined_symbols["_" + sym]["value"]
        if not has_unwind_coverage(addr, spans, compact_entries):
            raise ValueError("Missing unwind (DWARF FDE / compact unwind) coverage for: " + sym)

    vm_end = defined_symbols["_qjs_aarch64_vm_end"]["value"]
    vm_fde = next(((lo, hi) for _, lo, hi, _ in fde_blocks if lo == vm_addr), None)
    if vm_fde is None or vm_fde[1] < vm_end:
        raise ValueError(
            f"JS_FrameInterp FDE {vm_fde} does not cover full VM range [{hex(vm_addr)}..{hex(vm_end)})"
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
