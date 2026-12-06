"""Deterministic ELF/GCC -> Mach-O/Apple-Clang adapter orchestrator for ARM64 VM sources."""

import json
from pathlib import Path

from arm64.macos.adapt_asm import (
    ARM64_RESERVED,
    ASM_SECTION_MAP,
    DROP_SECTIONS,
    SCALAR_CONTROL_SYMBOLS,
    STANDALONE_ASM_SOURCES,
    _adapt_one_asm,
    _relax_scalar_control_loads,
    adapt_asm_files,
)
from arm64.macos.adapt_c import (
    STANDALONE_C_SOURCES,
    adapt_c_entry_fast,
    adapt_c_text,
    adapt_c_tree,
    map_c_section,
)
from arm64.macos.tls_layout import TLS_IC_OFFSETS, TLS_OFFSETS, TLS_SIZES
from common.macho.c_adapt import sha

__all__ = [
    "ARM64_RESERVED",
    "ASM_SECTION_MAP",
    "DROP_SECTIONS",
    "SCALAR_CONTROL_SYMBOLS",
    "STANDALONE_ASM_SOURCES",
    "STANDALONE_C_SOURCES",
    "TLS_IC_OFFSETS",
    "TLS_OFFSETS",
    "TLS_SIZES",
    "_adapt_one_asm",
    "_relax_scalar_control_loads",
    "adapt_all",
    "adapt_asm_files",
    "adapt_c_entry_fast",
    "adapt_c_text",
    "adapt_c_tree",
    "map_c_section",
    "sha",
]


def adapt_all(source, output):
    source, output = Path(source).resolve(), Path(output).resolve()
    c_hashes, copied_incs, inc_hashes, inline_counts = adapt_c_tree(source, output)
    # Pregen builds also need these generated C includes, which require no adaptation.
    vm_receipt = json.loads((output / "VM.json").read_text(encoding="utf-8"))
    c_includes = {
        "interpreter-aarch64-dispatch-c.inc": vm_receipt["c_dispatch_sha256"],
        "interpreter-aarch64-complete-ops.inc": vm_receipt["extended_calls"]["semantic_ops_sha256"],
    }
    for name, expected in c_includes.items():
        if sha(output / name) != expected:
            raise ValueError(f"Generated C include does not match VM receipt: {name}")
    c_hashes.update(c_includes)
    asm_hashes, prefixed_syms = adapt_asm_files(source, output)
    record = dict(
        schema=1,
        target="macos-arm64-macho",
        c_files=c_hashes,
        adapted_includes=copied_incs,
        adapted_include_files=inc_hashes,
        asm_files=asm_hashes,
        hot_inline_counts=inline_counts,
        prefixed_symbol_count=len(prefixed_syms),
    )
    (output / "MACOS-ADAPT.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(
        "MACOS ARM64 MACH-O ADAPTED",
        len(c_hashes),
        "C/H files,",
        len(copied_incs),
        "includes,",
        len(asm_hashes),
        "ASM files",
    )
    return record
