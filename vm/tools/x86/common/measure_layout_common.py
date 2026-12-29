"""Shared SysV x86-64 private ABI layout measurement engine (Linux ELF, macOS Mach-O, Android ELF).

Single source of truth for:
- Adding optional `drc_ok` and Baseline JIT (`tjit_rt` / `TJitRuntime`) field probes
- Emitting `layout-probe.c` with layout table, `__CET__`, and bitfield sections
- Compiling `layout-probe.o` without sanitizer instrumentation
- Unpacking measured sizes, offsets, constants, bitfields, ref-count model, and CET profile
- Writing `layout.json`, `interpreter-private-abi-values.h`, and `interpreter-private-abi.h`
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from typing import Callable

from layout_input import requests
from x86.common.paths_x86 import source_file

LAYOUT_PROBE_MAGIC = 0x514A534C41594F55

_TJIT_PROBE_FIELDS = (
    ("JSRuntime.tjit_rt", "offsetof(JSRuntime, tjit_rt)"),
    ("JSFunctionBytecode.tjit_code", "offsetof(JSFunctionBytecode, tjit_code)"),
    ("JSFunctionBytecode.tjit_hotness", "offsetof(JSFunctionBytecode, tjit_hotness)"),
    ("TJitRuntime.threshold", "offsetof(TJitRuntime, threshold)"),
    ("TJitRuntime.enabled", "offsetof(TJitRuntime, enabled)"),
    ("TJitRuntime.threshold_custom", "offsetof(TJitRuntime, threshold_custom)"),
)


def sha(path: Path) -> str:
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def parse_measure_args(description: str | None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=description)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument(
        "--command-source",
        type=Path,
        help="Select actual generated core compile flags for a normal native CMake target",
    )
    return ap.parse_args()


def measure_x86_sysv_layout(
    *,
    source: Path,
    build: Path,
    output: Path,
    actual_input,
    section_attr: Callable[[str], str],
    read_sections: Callable[[Path, int], tuple[bytes, bytes, list[bytes]]],
    target_triple: Callable[[str, list[str]], str],
    extra_layout_fields: dict[str, object],
    scope: str,
    header_comment: str,
    assert_label: str,
    banner: str,
    extra_compile_flags: tuple[str, ...] = (),
    strip_sanitizers_from_flags: bool = True,
) -> int:
    source, build, output = source.resolve(), build.resolve(), output.resolve()
    output.mkdir(parents=True, exist_ok=True)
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
        for field_name, expr in _TJIT_PROBE_FIELDS:
            keys.append(("offsets", field_name))
            expressions.append(expr)

    lines = [
        prelude,
        "#include <stdint.h>\n#include <stddef.h>",
        section_attr("layout"),
        "const uint64_t qjs_linux_layout[] = {",
        f"0x514a534c41594f55ULL, 1, {len(keys)},",
    ]
    lines += [expr + "," for expr in expressions]
    lines += [
        "};",
        "#ifndef __CET__",
        "#define __CET__ 0",
        "#endif",
        section_attr("cet"),
        "const uint32_t qjs_linux_cet = __CET__;",
    ]
    for index, name in enumerate(catalogue["bits"]):
        typename, field = name.split(".", 1)
        lines += [
            section_attr(f"bit_{index}"),
            f"const {typename} qjs_linux_bit_{index} = {{ .{field} = 1 }};",
        ]

    probe, obj = output / "layout-probe.c", output / "layout-probe.o"
    probe.write_text("\n".join(lines) + "\n", encoding="utf-8")
    probe_flags = (
        [
            f
            for f in flags
            if not f.startswith(("-fsanitize=", "-fno-sanitize=", "-fno-sanitize-recover"))
        ]
        if strip_sanitizers_from_flags
        else list(flags)
    )
    actual = [
        compiler,
        "-I" + str(core.parent),
        *probe_flags,
        "-Wno-unused-function",
        "-Wno-unused-const-variable",
        *extra_compile_flags,
        "-c",
        str(probe),
        "-o",
        str(obj),
    ]
    with (output / "compile.stdout").open("wb") as so, (output / "compile.stderr").open("wb") as se:
        subprocess.run(actual, cwd=command["directory"], stdout=so, stderr=se, check=True)

    raw_layout, raw_cet, raw_bits = read_sections(obj, len(catalogue["bits"]))
    if len(raw_layout) != (len(keys) + 3) * 8:
        raise ValueError(f"Unexpected {assert_label} layout probe extent")
    values = struct.unpack("<" + "Q" * (len(keys) + 3), raw_layout)
    if values[:3] != (LAYOUT_PROBE_MAGIC, 1, len(keys)):
        raise ValueError(f"Invalid {assert_label} layout probe header")
    (cet,) = struct.unpack("<I", raw_cet)
    if cet not in (0, 1, 2, 3):
        raise ValueError("Unreviewed compiler CET feature bits: " + str(cet))

    layout: dict[str, object] = dict(
        schema=1,
        platform="linux-x86_64-sysv",
        **extra_layout_fields,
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
    for name, raw in zip(catalogue["bits"], raw_bits):
        nonzero = [[i, value] for i, value in enumerate(raw) if value]
        if not nonzero:
            raise ValueError("Missing bitfield initializer: " + name)
        layout["bits"][name] = nonzero

    offsets = layout["offsets"]
    prefix_rc = "JSMallocBlockHeader.ref_count" in offsets
    ref_model = "allocator-prefix" if prefix_rc else "inline-header"
    rc_off = (
        offsets["JSMallocBlockHeader.ref_count"] - offsets["JSMallocBlockHeader.user_data"]
        if prefix_rc
        else offsets["JSGCObjectHeader.ref_count"]
    )
    coro_owner = int("JSStackFrame.cur_gc_obj" in offsets)
    layout.update(
        source_sha256=sha(source_file(source, "quickjs.c")),
        compiler_input_sha256=sha(core),
        compiler_input=str(core),
        reference_count_model=ref_model,
        public_header_sha256=sha(source_file(source, "quickjs.h")),
        catalogue_sha256=sha(catalogue_path),
        compiler=subprocess.check_output([compiler, "--version"], text=True).splitlines()[0],
        target=target_triple(compiler, flags),
        flags=flags,
        property_ic=receipt["property_ic"],
        value64_header=receipt["value64_header"],
        probe_sha256=sha(probe),
        object_sha256=sha(obj),
        compile_command=actual,
        scope=scope,
    )
    (output / "layout.json").write_text(json.dumps(layout, indent=2) + "\n", encoding="utf-8")

    contract = [
        f"/* {header_comment} */",
        "#ifndef QJS_LINUX_PRIVATE_ABI_H",
        "#define QJS_LINUX_PRIVATE_ABI_H",
    ]
    for group, prefix in [("sizes", "SIZE_"), ("offsets", "OFF_"), ("constants", "CONST_")]:
        for name, value in layout[group].items():
            contract.append(f"#define QJS_ABI_{prefix}{name.replace('.', '_')} ({value})")
    for name, bits in layout["bits"].items():
        if len(bits) != 1:
            raise ValueError("Review split bitfield before native access: " + name)
        contract += [
            f"#define QJS_ABI_BIT_{name.replace('.', '_')}_BYTE ({bits[0][0]})",
            f"#define QJS_ABI_BIT_{name.replace('.', '_')}_MASK ({bits[0][1]})",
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
            f'_Static_assert(sizeof({name}) == QJS_ABI_SIZE_{name}, "{assert_label} size: {name}");'
        )
    for name, value in offsets.items():
        typename, field = name.split(".", 1)
        contract.append(
            f'_Static_assert(offsetof({typename}, {field}) == {value}, "{assert_label} offset: {name}");'
        )
    contract += [
        "#ifdef __CET__",
        f'_Static_assert(__CET__ == {cet}, "{assert_label} compiler CET profile changed");',
        "#else",
        f'_Static_assert(0 == {cet}, "{assert_label} compiler CET profile changed");',
        "#endif",
        "#endif",
        "",
    ]
    (output / "interpreter-private-abi.h").write_text("\n".join(contract), encoding="utf-8")
    print(banner, len(keys), "constants,", len(catalogue["bits"]), "bitfields")
    return 0
