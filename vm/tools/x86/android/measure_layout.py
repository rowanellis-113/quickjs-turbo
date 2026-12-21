"""Measure Android x86-64 (NDK Clang + Bionic ELF64) private ABI from overlaid core prelude.

Compiles a standalone ELF64 layout probe using the actual NDK Clang compile flags
from compile_commands.json (supporting cross-compilation from Linux, macOS, and Windows
NDK hosts) and extracts exact struct sizes, field offsets (including TJIT runtime fields),
constants, and bitfield masks without linking the probe into the engine.
"""

from __future__ import annotations

import sys as _x86_sys
from pathlib import Path as _X86Path

_x86_sys.path.insert(0, str(_X86Path(__file__).resolve().parents[2]))
from x86.common.paths_x86 import activate_tools as _act_x86, source_file

_act_x86()

import json
import os
from pathlib import Path
import shlex
import subprocess
from types import SimpleNamespace

from elf64 import Elf64
from layout_input import find_compile_commands
from x86.common.measure_layout_common import measure_x86_sysv_layout, parse_measure_args, sha

_ALLOWED_PROBE_SANITIZERS = frozenset({"address", "undefined"})


def _is_probe_stripped_sanitizer_flag(arg: str) -> bool:
    if arg.startswith("-fsanitize="):
        parts = [part for part in arg[len("-fsanitize=") :].split(",") if part]
        if parts and all(part in _ALLOWED_PROBE_SANITIZERS for part in parts):
            return True
        raise ValueError("Unsupported sanitizer flag for native ABI probe: " + arg)
    if arg in ("-fsanitize-trap=undefined", "-fsanitize-trap=all"):
        return True
    if arg.startswith(("-fno-sanitize=", "-fno-sanitize-recover=")):
        return True
    return False


def _split_command_entry(command: dict[str, object]) -> list[str]:
    arguments = command.get("arguments")
    if isinstance(arguments, list) and arguments:
        return [str(a) for a in arguments]
    cmd_str = str(command.get("command", ""))
    tokens = shlex.split(cmd_str, posix=(os.name != "nt"))
    cleaned: list[str] = []
    for tok in tokens:
        if len(tok) >= 2 and tok[0] == tok[-1] and tok[0] in ('"', "'"):
            tok = tok[1:-1]
        cleaned.append(tok)
    return cleaned


def load_android_input(
    source: Path, build: Path, command_source: Path | None = None
) -> SimpleNamespace:
    source, build = Path(source).resolve(), Path(build).resolve()
    catalogue_path = source / "src/common/internal/abi/core-fields.json"
    catalogue = json.loads(catalogue_path.read_text(encoding="utf-8"))
    receipt = json.loads((build / "generated/backports/BACKPORTS.json").read_text(encoding="utf-8"))
    core = Path(receipt["compiler_input"])
    core_src = source_file(source, "quickjs.c")
    if sha(core) != receipt["compiler_input_sha256"] or sha(core_src) != catalogue["source_sha256"]:
        raise ValueError(
            "Core input changed; regenerate/review before measuring Android x86-64 layout"
        )
    selected = Path(command_source).resolve() if command_source else core_src.resolve()
    command = next(
        c
        for c in json.loads(find_compile_commands(build).read_text(encoding="utf-8"))
        if Path(c["file"]).resolve() == selected
    )
    argv = _split_command_entry(command)
    flags: list[str] = []
    sanitizers_stripped: list[str] = []
    index = 1
    while index < len(argv):
        arg = argv[index]
        if arg in ("-o", "-c", "-mllvm"):
            index += 2
        elif (
            arg == "-flto"
            or arg.startswith("-flto=")
            or arg in ("-ffat-lto-objects", "-fno-fat-lto-objects", "-fwhole-program")
        ):
            index += 1
        elif _is_probe_stripped_sanitizer_flag(arg):
            sanitizers_stripped.append(arg)
            index += 1
        else:
            flags.append(arg)
            index += 1
    if "-fno-lto" not in flags:
        flags.append("-fno-lto")
    text = core.read_text(encoding="utf-8")
    anchor = "static inline bool double_is_int32"
    if text.count(anchor) != 1:
        raise ValueError("Core prelude anchor changed")
    return SimpleNamespace(
        catalogue_path=catalogue_path,
        catalogue=catalogue,
        receipt=receipt,
        core=core,
        command=command,
        compiler=argv[0],
        flags=flags,
        sanitizers_stripped=sanitizers_stripped,
        prelude=text[: text.index(anchor)],
    )


def query_target_triple(compiler: str, flags: list[str]) -> str:
    cmd = [compiler]
    i = 0
    while i < len(flags):
        flag = flags[i]
        if flag in ("-target", "--target", "-isysroot", "--sysroot") and i + 1 < len(flags):
            cmd.extend([flag, flags[i + 1]])
            i += 2
            continue
        if flag.startswith(("--target=", "--sysroot=", "--gcc-toolchain=")):
            cmd.append(flag)
        i += 1
    cmd.append("-dumpmachine")
    return subprocess.check_output(cmd, text=True).strip()


def _section_attr(kind: str) -> str:
    if kind == "layout":
        return '__attribute__((used,section(".rodata.qjs_linux_layout"),aligned(8)))'
    if kind == "cet":
        return '__attribute__((used,section(".rodata.qjs_linux_cet")))'
    return f'__attribute__((used,section(".rodata.qjs_linux_{kind}")))'


def _read_elf_sections(obj: Path, bit_count: int):
    elf = Elf64.read(obj)
    if elf.kind != 1:
        raise ValueError("Android x86-64 layout probe must be relocatable ELF64")
    raw_layout = elf.section_data(elf.section(".rodata.qjs_linux_layout"))
    raw_cet = elf.section_data(elf.section(".rodata.qjs_linux_cet"))
    raw_bits = [
        elf.section_data(elf.section(f".rodata.qjs_linux_bit_{i}")) for i in range(bit_count)
    ]
    return raw_layout, raw_cet, raw_bits


def main() -> int:
    args = parse_measure_args(__doc__)
    actual_input = load_android_input(args.source, args.build, args.command_source)
    return measure_x86_sysv_layout(
        source=args.source,
        build=args.build,
        output=args.output,
        actual_input=actual_input,
        section_attr=_section_attr,
        read_sections=_read_elf_sections,
        target_triple=query_target_triple,
        extra_layout_fields={"host_os": "android", "object_format": "elf64"},
        scope="Actual Android NDK Clang x86-64 ELF64 layout and control-flow feature measurement",
        header_comment="Generated from actual Android NDK Clang x86-64 compiler input; do not edit.",
        assert_label="Android x86-64",
        banner="ANDROID X86_64 PRIVATE ABI MEASURED",
        extra_compile_flags=("-Wno-unknown-attributes",),
        strip_sanitizers_from_flags=False,
    )


if __name__ == "__main__":
    raise SystemExit(main())
