"""Bind a normally linked CMake macOS ARM64 Mach-O image to its generated inputs."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from arm64.macos.macho_arm64 import (
    CPU_TYPE_ARM64,
    MH_ALLOW_STACK_EXECUTION,
    MH_EXECUTE,
    MH_PIE,
    S_ATTR_PURE_INSTRUCTIONS,
    VM_PROT_EXECUTE,
    VM_PROT_READ,
    VM_PROT_WRITE,
    MachOArm64,
)
from arm64.paths_arm64 import upstream_root

FDE_BLOCK_RE = re.compile(
    r"^([0-9a-fA-F]+) [0-9a-fA-F]+ [0-9a-fA-F]+ FDE .*?pc=([0-9a-fA-F]+)\.\.\.([0-9a-fA-F]+)"
    r"[\s\S]*?(?=\n[0-9a-fA-F]+ [0-9a-fA-F]+ [0-9a-fA-F]+ (?:CIE|FDE)|\Z)",
    re.M,
)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def _find_tool(name):
    clt = Path("/Library/Developer/CommandLineTools/usr/bin") / name
    if clt.is_file():
        return str(clt)
    found = shutil.which(name)
    if found:
        return found
    raise FileNotFoundError(f"Required macOS Xcode Command Line Tool not found: {name}")


def verify_adapt_receipt(adapt, generated_dir):
    generated_dir = Path(generated_dir)
    for field, expected_type in (
        ("c_files", dict),
        ("asm_files", dict),
        ("adapted_includes", list),
        ("adapted_include_files", dict),
    ):
        if field not in adapt or not isinstance(adapt[field], expected_type):
            raise ValueError(f"Missing or invalid {field} in MACOS-ADAPT.json")

    expected_inc_keys = {"macos-inc/" + rel for rel in adapt["adapted_includes"]}
    actual_inc_keys = set(adapt["adapted_include_files"].keys())
    if actual_inc_keys != expected_inc_keys:
        missing = sorted(expected_inc_keys - actual_inc_keys)
        extra = sorted(actual_inc_keys - expected_inc_keys)
        raise ValueError(
            f"adapted_include_files mismatch in MACOS-ADAPT.json: missing={missing[:5]}, extra={extra[:5]}"
        )

    all_inputs = {
        **adapt["c_files"],
        **adapt["asm_files"],
        **adapt["adapted_include_files"],
    }
    for name, expected_hash in all_inputs.items():
        target = generated_dir / name
        if not target.is_file() or sha(target) != expected_hash:
            raise ValueError("Generated macOS ARM64 native input changed or missing: " + name)


def verify_hot_opt_section(opt_section, const_section):
    """Verify __TEXT,__qjs_opt keeps S_ATTR_PURE_INSTRUCTIONS and stays before __TEXT,__const."""
    if opt_section["size"] == 0:
        raise ValueError("Empty optimized fast-path code section")
    if (opt_section["flags"] & S_ATTR_PURE_INSTRUCTIONS) != S_ATTR_PURE_INSTRUCTIONS:
        raise ValueError(
            "Expected S_ATTR_PURE_INSTRUCTIONS on __TEXT,__qjs_opt, got flags="
            + hex(opt_section["flags"])
        )
    if opt_section["addr"] >= const_section["addr"]:
        raise ValueError(
            f"Expected __TEXT,__qjs_opt ({hex(opt_section['addr'])}) before __TEXT,__const "
            f"({hex(const_section['addr'])})"
        )


def verify_alias_identity(defined_symbols, pairs):
    """Verify Mach-O symbol aliases resolve to the exact addresses of their target functions."""
    for alias_name, target_name in pairs:
        alias_sym = defined_symbols.get("_" + alias_name)
        target_sym = defined_symbols.get("_" + target_name)
        if alias_sym is None or target_sym is None:
            raise ValueError(f"Missing Mach-O alias pair: {alias_name} -> {target_name}")
        if alias_sym["value"] != target_sym["value"]:
            raise ValueError(
                f"Mach-O alias address mismatch: {alias_name} ({hex(alias_sym['value'])}) "
                f"!= {target_name} ({hex(target_sym['value'])})"
            )


def parse_eh_frame_fdes(eh_text):
    return [
        (int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16), m.group(0))
        for m in FDE_BLOCK_RE.finditer(eh_text)
    ]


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

    verify_adapt_receipt(adapt, generated)

    macho = MachOArm64.read(binary)
    if macho.cputype != CPU_TYPE_ARM64:
        raise ValueError(f"Expected CPU_TYPE_ARM64, got {hex(macho.cputype)}")
    if macho.filetype != MH_EXECUTE:
        raise ValueError("Expected Mach-O MH_EXECUTE binary")
    if not (macho.flags & MH_PIE):
        raise ValueError("Expected PIE Mach-O binary (MH_PIE)")
    if macho.flags & MH_ALLOW_STACK_EXECUTION:
        raise ValueError("Mach-O binary must have non-executable stack")
    for seg in macho.segments:
        if (seg["initprot"] & VM_PROT_WRITE) and (seg["initprot"] & VM_PROT_EXECUTE):
            raise ValueError("W^X violation in Mach-O segment: " + seg["segname"])
    text_seg = next(s for s in macho.segments if s["segname"] == "__TEXT")
    if (text_seg["initprot"] & (VM_PROT_READ | VM_PROT_EXECUTE)) != (
        VM_PROT_READ | VM_PROT_EXECUTE
    ) or (text_seg["initprot"] & VM_PROT_WRITE):
        raise ValueError(f"Expected __TEXT RX permissions, got {hex(text_seg['initprot'])}")

    vm_section = macho.section("__TEXT", "__qjs_vm")
    if vm_section["size"] == 0:
        raise ValueError("Empty __TEXT,__qjs_vm section")
    if (vm_section["flags"] & S_ATTR_PURE_INSTRUCTIONS) != S_ATTR_PURE_INSTRUCTIONS:
        raise ValueError(
            "Expected S_ATTR_PURE_INSTRUCTIONS on __TEXT,__qjs_vm, got flags="
            + hex(vm_section["flags"])
        )
    cvm_section = macho.section("__TEXT", "__qjs_cvm")
    if cvm_section["size"] == 0:
        raise ValueError("Empty __TEXT,__qjs_cvm section")
    if (cvm_section["flags"] & S_ATTR_PURE_INSTRUCTIONS) != S_ATTR_PURE_INSTRUCTIONS:
        raise ValueError(
            "Expected S_ATTR_PURE_INSTRUCTIONS on __TEXT,__qjs_cvm, got flags="
            + hex(cvm_section["flags"])
        )
    const_section = macho.section("__TEXT", "__const")
    opt_section = macho.section("__TEXT", "__qjs_opt")
    verify_hot_opt_section(opt_section, const_section)
    for sec_name in ("__qjs_text", "__qjs_varg"):
        sec = macho.section("__TEXT", sec_name)
        if sec["size"] == 0:
            raise ValueError(f"Empty __TEXT,{sec_name} section")
        if (sec["flags"] & S_ATTR_PURE_INSTRUCTIONS) != S_ATTR_PURE_INSTRUCTIONS:
            raise ValueError(
                f"Expected S_ATTR_PURE_INSTRUCTIONS on __TEXT,{sec_name}, got flags="
                + hex(sec["flags"])
            )

    defined_symbols = {s["name"]: s for s in macho.symbols() if s["defined"]}
    fast_opt_leaves = (
        "JS_FastForInNext",
        "JS_FastForOfStart",
        "JS_FastForOfExhaust",
        "JS_FastArrayFromDirect",
        "JS_FastPutVarInitCell",
        "JS_FastDelete",
        "JS_FastPutObjectIntEl",
        "JS_FastNullProto",
        "JS_FastIn",
        "JS_FastFClosure8",
        "JS_FastDefineField",
        "JS_FastCheckBrand",
        "JS_FastAddBrand",
        "JS_FastGetPrivateField",
        "JS_FastPutPrivateField",
        "JS_FastDefinePrivateField",
        "JS_FastGetArrayElStrObj",
        "JS_FastPutArrayElStrObj",
    )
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
        *fast_opt_leaves,
    ]
    missing = [name for name in sorted(set(required)) if ("_" + name) not in defined_symbols]
    if missing:
        raise ValueError("Missing required native Mach-O ARM64 symbols: " + ", ".join(missing))

    vm_addr = defined_symbols["_JS_FrameInterp"]["value"]
    if vm_addr % 64 != 0:
        raise ValueError(f"JS_FrameInterp must be 64-byte aligned, got {hex(vm_addr)}")

    def require_in_section(sym_name, sec, sec_label):
        sym_addr = defined_symbols["_" + sym_name]["value"]
        if not (sec["addr"] <= sym_addr < sec["addr"] + sec["size"]):
            raise ValueError(f"Symbol {sym_name} ({hex(sym_addr)}) outside {sec_label}")

    require_in_section("JS_FrameInterp", vm_section, "__TEXT,__qjs_vm")
    require_in_section("JS_CVMRunFastSegment", cvm_section, "__TEXT,__qjs_cvm")
    require_in_section("JS_CVMFastEligible", const_section, "__TEXT,__const")
    for leaf_sym in fast_opt_leaves:
        require_in_section(leaf_sym, opt_section, "__TEXT,__qjs_opt")
    verify_alias_identity(
        defined_symbols,
        (
            ("qjs_linux_core_js_function_apply", "js_function_apply"),
            ("qjs_aarch64_core_js_function_call", "js_function_call"),
            ("qjs_linux_core_js_array_push", "js_array_push"),
            ("qjs_linux_core_js_math_imul", "js_math_imul"),
            ("qjs_linux_core_js_math_min_max", "js_math_min_max"),
            ("qjs_linux_core_js_string_charCodeAt", "js_string_charCodeAt"),
            ("qjs_linux_core_js_object_create", "js_object_create"),
            ("qjs_linux_core_js_reflect_apply", "js_reflect_apply"),
            ("JS_LinuxVirtualArgumentsPush", "js_frame_arguments_push"),
        ),
    )

    cvm_section_symbols = [
        sym["name"]
        for sym in defined_symbols.values()
        if cvm_section["addr"] <= sym["value"] < cvm_section["addr"] + cvm_section["size"]
    ]
    if sorted(cvm_section_symbols) != ["_JS_CVMRunFastSegment"]:
        raise ValueError(
            f"Expected __TEXT,__qjs_cvm to exclusively contain _JS_CVMRunFastSegment, got {cvm_section_symbols}"
        )

    dwarfdump = _find_tool("dwarfdump")
    objdump = _find_tool("objdump")
    otool = _find_tool("otool")

    eh = subprocess.check_output([dwarfdump, "--eh-frame", str(binary)], text=True)
    fde_blocks = parse_eh_frame_fdes(eh)
    spans = [(lo, hi) for _, lo, hi, _ in fde_blocks]

    text_base = text_seg["vmaddr"]
    unwind_out = subprocess.check_output([objdump, "--unwind-info", str(binary)], text=True)
    compact_entries = [
        (text_base + int(m.group(1), 16), int(m.group(2), 16))
        for m in re.finditer(
            r"\[\d+\]:\s+function offset=0x([0-9a-fA-F]+),\s+encoding(?:\[\d+\])?=0x([0-9a-fA-F]+)",
            unwind_out,
        )
    ]
    compact_entries.sort(key=lambda item: item[0])

    def has_unwind(addr):
        if any(lo <= addr < hi for lo, hi in spans):
            return True
        lo_i, hi_i = 0, len(compact_entries) - 1
        found = -1
        while lo_i <= hi_i:
            mid = (lo_i + hi_i) // 2
            if compact_entries[mid][0] <= addr:
                found = mid
                lo_i = mid + 1
            else:
                hi_i = mid - 1
        return found >= 0 and compact_entries[found][1] != 0

    for sym in ("JS_FrameInterp", "JS_CVMRunFastSegment", "JS_Call", "JS_FrameInterpSlow"):
        addr = defined_symbols["_" + sym]["value"]
        if not has_unwind(addr):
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
    git_root = upstream_root(source)
    git = subprocess.run(
        ["git", "-C", str(git_root), "rev-parse", "--show-toplevel"],
        text=True,
        capture_output=True,
    )
    if git.returncode == 0 and Path(git.stdout.strip()).resolve() in {
        source.resolve(),
        git_root.resolve(),
    }:
        record["source_commit"] = subprocess.check_output(
            ["git", "-C", str(git_root), "rev-parse", "HEAD"], text=True
        ).strip()
        record["source_dirty"] = subprocess.check_output(
            ["git", "-C", str(git_root), "status", "--porcelain"], text=True
        )
    (build / "BUILD.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(
        f"MACOS_ARM64_VM_OK cputype={hex(CPU_TYPE_ARM64)} native_opcodes={len(vm['native_opcodes'])} "
        f"align64 full-FDE PIE NX no-WX"
    )


if __name__ == "__main__":
    main()
