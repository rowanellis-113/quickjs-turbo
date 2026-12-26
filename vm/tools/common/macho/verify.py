"""Shared Mach-O image, unwind, receipt, and metadata verification helpers."""

import hashlib
from pathlib import Path
import re
import shutil
import subprocess

from common.macho.macho64 import (
    MH_ALLOW_STACK_EXECUTION,
    MH_EXECUTE,
    MH_PIE,
    S_ATTR_PURE_INSTRUCTIONS,
    VM_PROT_EXECUTE,
    VM_PROT_READ,
    VM_PROT_WRITE,
)

FAST_OPT_LEAVES = (
    "JS_FastForInStart",
    "JS_FastForInNext",
    "JS_FastCopyDataProperties",
    "JS_FastPutArrayElRcFree",
    "JS_FastForOfStart",
    "JS_FastForOfExhaust",
    "JS_FastArrayFromDirect",
    "JS_FastPutVarInitCell",
    "JS_FastDelete",
    "JS_FastPutObjectIntEl",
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
    "JS_FastDefineArrayElStrObj",
    "JS_FastRest",
    "JS_FastAppend",
    "JS_FastApply",
    "JS_FastNullProto",
)

FDE_BLOCK_RE = re.compile(
    r"^([0-9a-fA-F]+) [0-9a-fA-F]+ [0-9a-fA-F]+ FDE .*?pc=([0-9a-fA-F]+)\.\.\.([0-9a-fA-F]+)"
    r"[\s\S]*?(?=\n[0-9a-fA-F]+ [0-9a-fA-F]+ [0-9a-fA-F]+ (?:CIE|FDE)|\Z)",
    re.M,
)
FDE_ROW_RE = re.compile(r"^\s*0x([0-9a-fA-F]+):\s*(.+)$", re.M)
TOP_LEVEL_UNWIND_RE = re.compile(
    r"\[\d+\]:\s+function offset=0x([0-9a-fA-F]+),\s+2nd level page offset=0x([0-9a-fA-F]+)"
)
SECOND_LEVEL_HEADER_RE = re.compile(
    r"Second level index\[\d+\]:\s+offset in section=0x([0-9a-fA-F]+)"
)
COMPACT_UNWIND_RE = re.compile(
    r"\[\d+\]:\s+function offset=0x([0-9a-fA-F]+),\s+encoding(?:\[\d+\])?=0x([0-9a-fA-F]+)"
)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def find_xcode_tool(name):
    clt = Path("/Library/Developer/CommandLineTools/usr/bin") / name
    if clt.is_file():
        return str(clt)
    found = shutil.which(name)
    if found:
        return found
    raise FileNotFoundError(f"Required macOS Xcode Command Line Tool not found: {name}")


def compiler_target_triple(compiler, flags=()):
    """Query compiler -dumpmachine while honoring cross-target Apple/Clang flags."""
    cmd = [compiler]
    i = 0
    flags = list(flags)
    while i < len(flags):
        flag = flags[i]
        if flag in ("-arch", "-target", "--target", "-isysroot") and i + 1 < len(flags):
            cmd.extend([flag, flags[i + 1]])
            i += 2
            continue
        if flag.startswith(
            (
                "--target=",
                "-mmacosx-version-min=",
                "-miphoneos-version-min=",
                "-mios-version-min=",
                "-mios-simulator-version-min=",
                "-mtvos-version-min=",
                "-mxros-version-min=",
            )
        ):
            cmd.append(flag)
        i += 1
    cmd.append("-dumpmachine")
    return subprocess.check_output(cmd, text=True).strip()


def verify_adapt_receipt(adapt, generated_dir, *, label="macOS"):
    """Verify MACOS-ADAPT.json completeness and SHA-256 hashes of all adapted inputs."""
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
            f"adapted_include_files mismatch in MACOS-ADAPT.json: "
            f"missing={missing[:5]}, extra={extra[:5]}"
        )

    all_inputs = {
        **adapt["c_files"],
        **adapt["asm_files"],
        **adapt["adapted_include_files"],
    }
    for name, expected_hash in all_inputs.items():
        target = generated_dir / name
        if not target.is_file() or sha(target) != expected_hash:
            raise ValueError(f"Generated {label} native input changed or missing: {name}")


def verify_macho_security(macho, expected_cputype=None):
    """Verify Mach-O executable type, PIE, NX stack, W^X segments, and RX __TEXT."""
    if expected_cputype is not None and macho.cputype != expected_cputype:
        raise ValueError(
            f"Expected Mach-O cputype {hex(expected_cputype)}, got {hex(macho.cputype)}"
        )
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
    return text_seg


def verify_pure_code_section(macho, sec_name, *, label=None):
    sec = macho.section("__TEXT", sec_name)
    desc = label or f"__TEXT,{sec_name}"
    if sec["size"] == 0:
        raise ValueError(f"Empty {desc} section")
    if (sec["flags"] & S_ATTR_PURE_INSTRUCTIONS) != S_ATTR_PURE_INSTRUCTIONS:
        raise ValueError(
            f"Expected S_ATTR_PURE_INSTRUCTIONS on __TEXT,{sec_name}, got flags="
            + hex(sec["flags"])
        )
    return sec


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


def require_in_section(defined_symbols, sym_name, sec, sec_label):
    sym_addr = defined_symbols["_" + sym_name]["value"]
    if not (sec["addr"] <= sym_addr < sec["addr"] + sec["size"]):
        raise ValueError(f"Symbol {sym_name} ({hex(sym_addr)}) outside {sec_label}")


def parse_eh_frame_fdes(eh_text):
    """Parse dwarfdump --eh-frame FDE blocks into (fde_offset, lo, hi, block_text)."""
    return [
        (int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16), m.group(0))
        for m in FDE_BLOCK_RE.finditer(eh_text)
    ]


def parse_compact_unwind(unwind_text, text_base):
    """Parse compact unwind entries per second-level page with top-level sentinel/gap bounds."""
    top_entries = [
        (text_base + int(m.group(1), 16), int(m.group(2), 16))
        for m in TOP_LEVEL_UNWIND_RE.finditer(unwind_text)
    ]
    if not top_entries or top_entries[-1][1] != 0:
        raise ValueError("Missing terminating top-level sentinel in compact unwind table")
    for (prev_addr, _), (next_addr, _) in zip(top_entries, top_entries[1:]):
        if next_addr < prev_addr:
            raise ValueError(
                f"Unsorted compact unwind top-level indices: {hex(prev_addr)} > {hex(next_addr)}"
            )

    page_headers = list(SECOND_LEVEL_HEADER_RE.finditer(unwind_text))
    pages_by_offset = {}
    for p_idx, hdr in enumerate(page_headers):
        page_off = int(hdr.group(1), 16)
        start = hdr.end()
        end = page_headers[p_idx + 1].start() if p_idx + 1 < len(page_headers) else len(unwind_text)
        pages_by_offset[page_off] = [
            (text_base + int(m.group(1), 16), int(m.group(2), 16))
            for m in COMPACT_UNWIND_RE.finditer(unwind_text, start, end)
        ]

    entries = []
    sentinel_end = top_entries[-1][0]
    for i in range(len(top_entries) - 1):
        page_lo, page_off = top_entries[i]
        page_hi = top_entries[i + 1][0]
        if page_lo >= page_hi:
            continue
        if page_off == 0:
            entries.append((page_lo, 0))
            continue
        if page_off not in pages_by_offset:
            raise ValueError(
                f"Missing second-level compact unwind page at section offset {hex(page_off)} "
                f"for range [{hex(page_lo)}..{hex(page_hi)})"
            )
        page_entries = [
            (addr, enc) for addr, enc in pages_by_offset[page_off] if page_lo <= addr < page_hi
        ]
        page_entries.sort(key=lambda item: item[0])
        if not page_entries:
            entries.append((page_lo, 0))
        else:
            # A second-level page whose first entry starts after page_lo leaves
            # [page_lo..page_entries[0][0]) uncovered; libunwind never falls back
            # to the previous page.
            if page_entries[0][0] > page_lo:
                entries.append((page_lo, 0))
            entries.extend(page_entries)
    entries.append((sentinel_end, 0))
    return entries


def _lookup_compact_unwind_index(compact_entries, addr):
    if not compact_entries:
        return -1
    if compact_entries[-1][1] != 0:
        raise ValueError("Compact unwind table missing terminating sentinel entry")
    if addr < compact_entries[0][0] or addr >= compact_entries[-1][0]:
        return -1
    lo_i, hi_i = 0, len(compact_entries) - 2
    found = -1
    while lo_i <= hi_i:
        mid = (lo_i + hi_i) // 2
        if compact_entries[mid][0] <= addr:
            found = mid
            lo_i = mid + 1
        else:
            hi_i = mid - 1
    return found


def lookup_compact_unwind(compact_entries, addr):
    idx = _lookup_compact_unwind_index(compact_entries, addr)
    if idx < 0 or compact_entries[idx][1] == 0:
        return None
    return compact_entries[idx]


def has_unwind_coverage(addr, spans, compact_entries):
    if any(lo <= addr < hi for lo, hi in spans):
        return True
    entry = lookup_compact_unwind(compact_entries, addr)
    return entry is not None and entry[1] != 0


def verify_compact_unwind_entry(
    sym_name,
    addr,
    compact_entries,
    fde_blocks,
    *,
    dwarf_mode,
    end_addr=None,
    require_dwarf=False,
):
    """Verify a function's compact unwind entry and half-open range coverage."""
    if end_addr is not None and end_addr <= addr:
        raise ValueError(f"Invalid address range [{hex(addr)}..{hex(end_addr)}) for {sym_name}")
    idx = _lookup_compact_unwind_index(compact_entries, addr)
    entry = compact_entries[idx] if idx >= 0 else None
    if entry is None or entry[1] == 0:
        raise ValueError(f"Missing compact unwind entry for {sym_name} at {hex(addr)}: got {entry}")
    encoding = entry[1]
    is_dwarf = (encoding & 0x0F000000) == dwarf_mode
    if require_dwarf and not is_dwarf:
        raise ValueError(
            f"Expected DWARF compact unwind mode {hex(dwarf_mode)} for {sym_name}, "
            f"got {hex(encoding)}"
        )
    if not is_dwarf:
        # Non-DWARF compact encodings may be run-length coalesced across adjacent
        # functions with identical unwind rules; walk half-open intervals [lo..hi)
        # until [addr..end_addr) is covered with the exact same encoding.
        if end_addr is not None:
            cur = idx
            while True:
                span_hi = compact_entries[cur + 1][0]
                if span_hi >= end_addr:
                    break
                cur += 1
                next_addr, next_enc = compact_entries[cur]
                if next_enc == 0:
                    raise ValueError(
                        f"Compact unwind coverage for {sym_name} [{hex(addr)}..{hex(end_addr)}) "
                        f"ends early at {hex(next_addr)}"
                    )
                if next_enc != encoding:
                    raise ValueError(
                        f"Compact unwind change to {hex(next_enc)} at {hex(next_addr)} inside "
                        f"{sym_name} [{hex(addr)}..{hex(end_addr)}) (expected {hex(encoding)})"
                    )
        return encoding, None

    if entry[0] != addr:
        raise ValueError(
            f"DWARF compact unwind entry for {sym_name} ({hex(addr)}) starts at wrong address "
            f"{hex(entry[0])} (encoding={hex(encoding)})"
        )
    expected_fde_offset = encoding & 0x00FFFFFF
    fde = next(
        ((off, lo, hi, txt) for off, lo, hi, txt in fde_blocks if off == expected_fde_offset),
        None,
    )
    if fde is None:
        raise ValueError(
            f"Compact unwind entry {hex(encoding)} for {sym_name} references missing FDE "
            f"at __eh_frame+{hex(expected_fde_offset)}"
        )
    fde_offset, fde_lo, fde_hi, _ = fde
    if fde_lo != addr:
        raise ValueError(
            f"Compact unwind entry {hex(encoding)} for {sym_name} ({hex(addr)}) points to "
            f"wrong FDE at __eh_frame+{hex(fde_offset)} covering [{hex(fde_lo)}..{hex(fde_hi)})"
        )
    if end_addr is not None and fde_hi < end_addr:
        raise ValueError(
            f"FDE at __eh_frame+{hex(fde_offset)} [{hex(fde_lo)}..{hex(fde_hi)}) for {sym_name} "
            f"does not cover full range [{hex(addr)}..{hex(end_addr)})"
        )
    if end_addr is not None:
        span_hi = compact_entries[idx + 1][0]
        if span_hi < end_addr:
            next_addr, next_enc = compact_entries[idx + 1]
            if next_enc == 0:
                raise ValueError(
                    f"Compact unwind coverage for DWARF function {sym_name} "
                    f"[{hex(addr)}..{hex(end_addr)}) ends early at {hex(next_addr)}"
                )
            raise ValueError(
                f"Unexpected interior compact unwind entry {hex(next_enc)} at {hex(next_addr)} "
                f"inside DWARF function {sym_name} [{hex(addr)}..{hex(end_addr)})"
            )
    return encoding, (fde_offset, fde_lo, fde_hi)


def is_cmake_option_on(build, option):
    prefix = f"{option}:"
    for directory in (Path(build), *Path(build).parents):
        cache = directory / "CMakeCache.txt"
        if cache.is_file():
            for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
                if line.startswith(prefix):
                    _, _, val = line.partition("=")
                    return val.strip().upper() in {"1", "ON", "TRUE", "YES", "Y"}
            return False
    return False


def collect_git_metadata(source, git_root):
    git = subprocess.run(
        ["git", "-C", str(git_root), "rev-parse", "--show-toplevel"],
        text=True,
        capture_output=True,
    )
    if git.returncode == 0 and Path(git.stdout.strip()).resolve() in {
        Path(source).resolve(),
        Path(git_root).resolve(),
    }:
        return {
            "source_commit": subprocess.check_output(
                ["git", "-C", str(git_root), "rev-parse", "HEAD"], text=True
            ).strip(),
            "source_dirty": subprocess.check_output(
                ["git", "-C", str(git_root), "status", "--porcelain"], text=True
            ),
        }
    return {}
