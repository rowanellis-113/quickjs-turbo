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

import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
from types import SimpleNamespace

from elf64 import Elf64
from layout_input import find_compile_commands, requests


_ALLOWED_PROBE_SANITIZERS = frozenset({"address", "undefined"})


def sha(path: Path) -> str:
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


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


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument(
        "--command-source",
        type=Path,
        help="Select actual generated core compile flags for a normal native CMake target",
    )
    args = ap.parse_args()
    source, build, output = [p.resolve() for p in (args.source, args.build, args.output)]
    output.mkdir(parents=True, exist_ok=True)
    actual_input = load_android_input(source, build, args.command_source)
    catalogue_path = actual_input.catalogue_path
    catalogue = actual_input.catalogue
    receipt = actual_input.receipt
    core, compiler, flags = actual_input.core, actual_input.compiler, actual_input.flags
    command, prelude = actual_input.command, actual_input.prelude
    keys, expressions = requests(catalogue, receipt["property_ic"])
    if "drc_ok" in prelude:
        keys.append(("offsets", "JSRuntime.drc_ok"))
        expressions.append("offsetof(JSRuntime, drc_ok)")
    if "tjit_rt" in prelude:
        for _tn, _te in (
            ("JSRuntime.tjit_rt", "offsetof(JSRuntime, tjit_rt)"),
            ("JSFunctionBytecode.tjit_code", "offsetof(JSFunctionBytecode, tjit_code)"),
            ("JSFunctionBytecode.tjit_hotness", "offsetof(JSFunctionBytecode, tjit_hotness)"),
            ("TJitRuntime.threshold", "offsetof(TJitRuntime, threshold)"),
            ("TJitRuntime.enabled", "offsetof(TJitRuntime, enabled)"),
            ("TJitRuntime.threshold_custom", "offsetof(TJitRuntime, threshold_custom)"),
        ):
            keys.append(("offsets", _tn))
            expressions.append(_te)
    lines = [
        prelude,
        "#include <stdint.h>\n#include <stddef.h>",
        '__attribute__((used,section(".rodata.qjs_linux_layout"),aligned(8)))',
        "const uint64_t qjs_linux_layout[] = {",
        "0x514a534c41594f55ULL, 1, " + str(len(keys)) + ",",
    ]
    lines += [expr + "," for expr in expressions]
    lines += [
        "};",
        "#ifndef __CET__",
        "#define __CET__ 0",
        "#endif",
        '__attribute__((used,section(".rodata.qjs_linux_cet")))',
        "const uint32_t qjs_linux_cet = __CET__;",
    ]
    for index, name in enumerate(catalogue["bits"]):
        typename, field = name.split(".", 1)
        lines += [
            '__attribute__((used,section(".rodata.qjs_linux_bit_' + str(index) + '")))',
            "const " + typename + " qjs_linux_bit_" + str(index) + " = { ." + field + " = 1 };",
        ]
    probe, obj = output / "layout-probe.c", output / "layout-probe.o"
    probe.write_text("\n".join(lines) + "\n", encoding="utf-8")
    actual = [
        compiler,
        "-I" + str(core.parent),
        *flags,
        "-Wno-unused-function",
        "-Wno-unused-const-variable",
        "-Wno-unknown-attributes",
        "-c",
        str(probe),
        "-o",
        str(obj),
    ]
    with (output / "compile.stdout").open("wb") as so, (output / "compile.stderr").open("wb") as se:
        subprocess.run(actual, cwd=command["directory"], stdout=so, stderr=se, check=True)
    elf = Elf64.read(obj)
    if elf.kind != 1:
        raise ValueError("Android x86-64 layout probe must be relocatable ELF64")
    raw = elf.section_data(elf.section(".rodata.qjs_linux_layout"))
    if len(raw) != (len(keys) + 3) * 8:
        raise ValueError("Unexpected Android x86-64 layout probe extent")
    values = struct.unpack("<" + "Q" * (len(keys) + 3), raw)
    if values[:3] != (0x514A534C41594F55, 1, len(keys)):
        raise ValueError("Invalid Android x86-64 layout probe header")
    (cet,) = struct.unpack("<I", elf.section_data(elf.section(".rodata.qjs_linux_cet")))
    if cet not in (0, 1, 2, 3):
        raise ValueError("Unreviewed compiler CET feature bits: " + str(cet))
    layout = dict(
        schema=1,
        platform="linux-x86_64-sysv",
        host_os="android",
        object_format="elf64",
        sizes={},
        offsets={},
        constants={},
        bits={},
        compiler_features=dict(cet=cet),
    )
    for (group, name), value in zip(keys, values[3:]):
        if group == "constants" and value >= 1 << 63:
            value -= 1 << 64
        layout[group][name] = value
    for index, name in enumerate(catalogue["bits"]):
        raw = elf.section_data(elf.section(".rodata.qjs_linux_bit_" + str(index)))
        nonzero = [[i, value] for i, value in enumerate(raw) if value]
        if not nonzero:
            raise ValueError("Missing bitfield initializer: " + name)
        layout["bits"][name] = nonzero
    prefix_rc = "JSMallocBlockHeader.ref_count" in layout["offsets"]
    ref_model = "allocator-prefix" if prefix_rc else "inline-header"
    rc_off = (
        layout["offsets"]["JSMallocBlockHeader.ref_count"]
        - layout["offsets"]["JSMallocBlockHeader.user_data"]
        if prefix_rc
        else layout["offsets"]["JSGCObjectHeader.ref_count"]
    )
    coro_owner = int("JSStackFrame.cur_gc_obj" in layout["offsets"])
    layout.update(
        source_sha256=sha(source_file(source, "quickjs.c")),
        compiler_input_sha256=sha(core),
        compiler_input=str(core),
        reference_count_model=ref_model,
        public_header_sha256=sha(source_file(source, "quickjs.h")),
        catalogue_sha256=sha(catalogue_path),
        compiler=subprocess.check_output([compiler, "--version"], text=True).splitlines()[0],
        target=query_target_triple(compiler, flags),
        flags=flags,
        property_ic=receipt["property_ic"],
        value64_header=receipt["value64_header"],
        probe_sha256=sha(probe),
        object_sha256=sha(obj),
        compile_command=actual,
        scope="Actual Android NDK Clang x86-64 ELF64 layout and control-flow feature measurement",
    )
    (output / "layout.json").write_text(json.dumps(layout, indent=2) + "\n", encoding="utf-8")
    contract = [
        "/* Generated from actual Android NDK Clang x86-64 compiler input; do not edit. */",
        "#ifndef QJS_LINUX_PRIVATE_ABI_H",
        "#define QJS_LINUX_PRIVATE_ABI_H",
    ]
    for group, prefix in [("sizes", "SIZE_"), ("offsets", "OFF_"), ("constants", "CONST_")]:
        for name, value in layout[group].items():
            contract.append(
                "#define QJS_ABI_" + prefix + name.replace(".", "_") + " (" + str(value) + ")"
            )
    for name, bits in layout["bits"].items():
        if len(bits) != 1:
            raise ValueError("Review split bitfield before native access: " + name)
        contract += [
            "#define QJS_ABI_BIT_" + name.replace(".", "_") + "_BYTE (" + str(bits[0][0]) + ")",
            "#define QJS_ABI_BIT_" + name.replace(".", "_") + "_MASK (" + str(bits[0][1]) + ")",
        ]
    contract += [
        f"#define QJS_ABI_HAS_CORO_OWNER ({coro_owner})",
        f"#define QJS_ABI_HAS_PREFIX_RC ({int(prefix_rc)})",
        f"#define QJS_ABI_REF_COUNT_OFFSET ({rc_off})",
    ]
    values_hdr = [
        line.replace("QJS_LINUX_PRIVATE_ABI_H", "QJS_LINUX_PRIVATE_ABI_VALUES_H")
        for line in contract
    ]
    (output / "interpreter-private-abi-values.h").write_text(
        "\n".join(values_hdr + ["#endif", ""]), encoding="utf-8"
    )
    for name in layout["sizes"]:
        contract.append(
            "_Static_assert(sizeof("
            + name
            + ") == QJS_ABI_SIZE_"
            + name
            + ', "Android x86-64 size: '
            + name
            + '");'
        )
    for name, value in layout["offsets"].items():
        typename, field = name.split(".", 1)
        contract.append(
            "_Static_assert(offsetof("
            + typename
            + ", "
            + field
            + ") == "
            + str(value)
            + ', "Android x86-64 offset: '
            + name
            + '");'
        )
    contract += [
        "#ifdef __CET__",
        "_Static_assert(__CET__ == "
        + str(cet)
        + ', "Android x86-64 compiler CET profile changed");',
        "#else",
        "_Static_assert(0 == " + str(cet) + ', "Android x86-64 compiler CET profile changed");',
        "#endif",
        "#endif",
        "",
    ]
    (output / "interpreter-private-abi.h").write_text("\n".join(contract), encoding="utf-8")
    print(
        "ANDROID X86_64 PRIVATE ABI MEASURED",
        len(keys),
        "constants,",
        len(catalogue["bits"]),
        "bitfields",
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
