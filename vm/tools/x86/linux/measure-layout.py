"""Measure Linux private ABI from this build's actual overlaid core prelude.

No Windows numeric layout or compiler clone signature is used. The catalogue
declares required field names; GCC emits their actual constants and bitfields.
The probe is compiled separately and never linked into the engine.
"""

import sys as _x86_sys
from pathlib import Path as _X86Path

_x86_sys.path.insert(0, str(_X86Path(__file__).resolve().parents[2]))
from x86.common.paths_x86 import activate_tools as _act_x86

_act_x86()

import subprocess

from elf64 import Elf64
from layout_input import load_input
from x86.common.measure_layout_common import measure_x86_sysv_layout, parse_measure_args


def _section_attr(kind: str) -> str:
    if kind == "layout":
        return '__attribute__((used,section(".rodata.qjs_linux_layout"),aligned(8)))'
    if kind == "cet":
        return '__attribute__((used,section(".rodata.qjs_linux_cet")))'
    return f'__attribute__((used,section(".rodata.qjs_linux_{kind}")))'


def _read_elf_sections(obj, bit_count: int):
    elf = Elf64.read(obj)
    if elf.kind != 1:
        raise ValueError("Layout probe must be relocatable ELF")
    raw_layout = elf.section_data(elf.section(".rodata.qjs_linux_layout"))
    raw_cet = elf.section_data(elf.section(".rodata.qjs_linux_cet"))
    raw_bits = [
        elf.section_data(elf.section(f".rodata.qjs_linux_bit_{i}")) for i in range(bit_count)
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
        read_sections=_read_elf_sections,
        target_triple=lambda compiler, _flags: subprocess.check_output(
            [compiler, "-dumpmachine"], text=True
        ).strip(),
        extra_layout_fields={},
        scope="Actual Linux compiler layout and control-flow feature measurement",
        header_comment="Generated from actual Linux compiler input; do not edit.",
        assert_label="Linux",
        banner="LINUX PRIVATE ABI MEASURED",
    )


if __name__ == "__main__":
    raise SystemExit(main())
