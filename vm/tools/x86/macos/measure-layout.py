"""Measure macOS x86-64 private ABI from this build's actual overlaid core prelude.

The catalogue declares required field names; Clang emits their actual constants
and bitfields into Mach-O sections. The probe is compiled separately and never
linked into the engine.
"""

import sys as _x86_sys
from pathlib import Path as _X86Path

_x86_sys.path.insert(0, str(_X86Path(__file__).resolve().parents[2]))
from x86.common.paths_x86 import activate_tools as _act_x86

_act_x86()

from common.macho.verify import compiler_target_triple
from layout_input import load_input
from x86.common.measure_layout_common import measure_x86_sysv_layout, parse_measure_args
from x86.macos.macho64 import MH_OBJECT, MachO64


def _section_attr(kind: str) -> str:
    if kind == "layout":
        return '__attribute__((used,section("__TEXT,__qjs_layout"),aligned(8)))'
    if kind == "cet":
        return '__attribute__((used,section("__TEXT,__qjs_cet")))'
    idx = kind.removeprefix("bit_")
    return f'__attribute__((used,section("__TEXT,__qjs_b{idx}")))'


def _read_macho_sections(obj, bit_count: int):
    macho = MachO64.read(obj)
    if macho.filetype != MH_OBJECT:
        raise ValueError("Layout probe must be relocatable Mach-O object")
    raw_layout = macho.section_data(macho.section("__TEXT", "__qjs_layout"))
    raw_cet = macho.section_data(macho.section("__TEXT", "__qjs_cet"))
    raw_bits = [
        macho.section_data(macho.section("__TEXT", f"__qjs_b{i}")) for i in range(bit_count)
    ]
    return raw_layout, raw_cet, raw_bits


def main():
    args = parse_measure_args(__doc__)
    actual_input = load_input(args.source, args.build, args.command_source)
    return measure_x86_sysv_layout(
        source=args.source,
        build=args.build,
        output=args.output,
        actual_input=actual_input,
        section_attr=_section_attr,
        read_sections=_read_macho_sections,
        target_triple=compiler_target_triple,
        extra_layout_fields={"host_os": "macos", "object_format": "macho64"},
        scope="Actual macOS Clang x86-64 LP64 layout measurement",
        header_comment="Generated from actual macOS Clang compiler input; do not edit.",
        assert_label="macOS",
        banner="MACOS PRIVATE ABI MEASURED",
    )


if __name__ == "__main__":
    raise SystemExit(main())
