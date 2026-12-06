"""Measure Apple Clang ARM64 JSValue return and typed final-release Mach-O ABI."""

import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess

from arm64.macos.macho_arm64 import ARM64_RELOC_BRANCH26


def _symbol_code_bytes(macho, name):
    syms = macho.symbols()
    target = next((s for s in syms if s["defined"] and s["name"] == "_" + name), None)
    if target is None:
        raise ValueError("Missing ARM64 Mach-O witness symbol: _" + name)
    section = macho.sections[target["n_sect"] - 1]
    raw = macho.section_data(section)
    start = target["value"] - section["addr"]
    later = sorted(
        s["value"] - section["addr"]
        for s in syms
        if s["defined"]
        and s["n_sect"] == target["n_sect"]
        and (s["value"] - section["addr"]) > start
    )
    end = later[0] if later else len(raw)
    data = raw[start:end]
    # Strip trailing 4-byte ARM64 alignment NOPs (0xD503201F) if present.
    while len(data) > 4 and struct.unpack_from("<I", data, len(data) - 4)[0] == 0xD503201F:
        data = data[:-4]
    return section, start, data


def generate(source, output, actual, probe, preamble, checks):
    path = source / "src/arm64/linux/abi/c-return.json"
    contract = json.loads(path.read_text())
    for name, expected in contract["source_owners"].items():
        if hashlib.sha256((source / name).read_bytes()).hexdigest() != expected:
            raise ValueError("Review host-result ownership owner: " + name)
    loop = (source / "src/common/call/quickjs-interpreter-loop.inc").read_text()
    signature = re.findall(r"^FRAME_CODE void JS_FrameInterpFree\([^;{}]+\)", loop, re.M)
    if len(signature) != 1:
        raise ValueError("Review actual typed final-release declaration")
    declaration = signature[0].replace("FRAME_CODE", "extern", 1) + ";\n"
    code = (
        actual.prelude
        + preamble
        + '\n#include "src/common/call/interpreter-context-types.inc"\n'
        + checks
        + declaration
        + """
_Static_assert(__builtin_types_compatible_p(__typeof__(&JS_FrameInterpFree),
    void (*)(JSFrameRegisterState *,JSContext *,JSValue)),"Actual final-release type");
__attribute__((visibility("hidden"),noinline))
JSValue qjs_aarch64_value_return_witness(uintptr_t payload,int64_t tag)
{JSValue value;value.u.ptr=(void *)payload;value.tag=tag;return value;}
__attribute__((visibility("hidden"),noinline))
void qjs_aarch64_value_free_witness(JSFrameRegisterState *state,JSContext *ctx,
                                  uintptr_t payload,int64_t tag)
{JSValue value;value.u.ptr=(void *)payload;value.tag=tag;JS_FrameInterpFree(state,ctx,value);}
__attribute__((used,section(".qjs.arm.creturn"),aligned(8)))
const uint64_t qjs_aarch64_value_geometry[]={sizeof(JSValue),_Alignof(JSValue),
    offsetof(JSValue,tag),sizeof(JSFrameRegisterState),sizeof(JSFrame)};
"""
    )
    view, values = probe("c-return-abi-probe", code, ".qjs.arm.creturn")
    if values != [16, 8, 8, 168, 128]:
        raise ValueError("Actual C return/value/frame geometry changed: " + repr(values))
    macho = view.macho
    syms_by_idx = {s["index"]: s for s in macho.symbols()}
    words = {}
    free_reloc_ok = False
    for name, expected in [
        ("qjs_aarch64_value_return_witness", 0xD65F03C0),
        ("qjs_aarch64_value_free_witness", 0x14000000),
    ]:
        section, start, data = _symbol_code_bytes(macho, name)
        if len(data) != 4 or struct.unpack("<I", data)[0] != expected:
            raise ValueError(
                "Review target scalar/aggregate Mach-O ABI witness: " + name + " " + data.hex()
            )
        words[name] = data.hex()
        if name == "qjs_aarch64_value_free_witness":
            for rel in macho.section_relocations(section):
                if (
                    rel["address"] == start
                    and rel["type"] == ARM64_RELOC_BRANCH26
                    and rel["extern"]
                    and syms_by_idx.get(rel["symbolnum"], {}).get("name") == "_JS_FrameInterpFree"
                ):
                    free_reloc_ok = True
                    break
    if not free_reloc_ok:
        raise ValueError(
            "Free witness must have ARM64_RELOC_BRANCH26 tail-call to _JS_FrameInterpFree"
        )

    obj = output / "c-return-abi-probe.o"
    compiler_dir = Path(actual.compiler).resolve().parent
    otool_candidates = [
        compiler_dir / "otool",
        Path("/Library/Developer/CommandLineTools/usr/bin/otool"),
        Path(shutil.which("otool") or "/usr/bin/otool"),
    ]
    otool = str(next((p for p in otool_candidates if p.is_file()), "/usr/bin/otool"))
    dump = subprocess.check_output([otool, "-tvr", str(obj)], text=True)
    output.joinpath("c-return-abi-probe.disassembly.txt").write_text(dump)

    record = dict(
        schema=1,
        status="actual-target-ABI-measured-not-executed",
        platform="macos-arm64-macho",
        geometry=values,
        return_abi="Scalar payload/tag x0/x1 are the actual JSValue aggregate return; RET-only compiler witness",
        free_abi="State/context x0/x1 and scalar payload/tag x2/x3 match actual typed JSValue free; B-only ARM64_RELOC_BRANCH26 witness",
        witness_instructions=words,
        actual_free_declaration=signature[0],
        object_sha256=hashlib.sha256(obj.read_bytes()).hexdigest(),
        source_sha256=hashlib.sha256((output / "c-return-abi-probe.c").read_bytes()).hexdigest(),
        contract_sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
        native_consumer="Ascending receiver/callee/argv; detach before decref; last owner uses original typed Free and owning result spill; tail uses consumed-parent continuation",
        frame_growth=0,
        state_growth=0,
        physical_stack_growth=0,
        hardware_performance_qualified=False,
    )
    output.joinpath("C-RETURN.json").write_text(json.dumps(record, indent=2) + "\n")
    return record
