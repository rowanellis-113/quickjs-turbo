"""GNU validated native prototype snapshot load; original invalid-hint fallback, no timing claim."""

# Shared source/tool/artifact addressing for the x86 backend package.
import sys as _frame_sys
from pathlib import Path as _FramePath

_frame_tools_root = str(_FramePath(__file__).resolve().parents[3])
if _frame_tools_root not in _frame_sys.path:
    _frame_sys.path.insert(0, _frame_tools_root)
from x86.common.paths_x86 import (
    activate_tools as _frame_activate_tools,
    tool_path as _frame_tool_path,
    source_file as _frame_source_file,
    source_text as _frame_source_text,
    generated_file as _frame_generated_file,
    project_root as _frame_project_root,
    build_file as _frame_build_file,
)

_frame_activate_tools()
from native_abi import current as current_abi, source_abi
from abi_layout import constants as abi_constants
from pathlib import Path
import hashlib, importlib.util, json, os, re, struct, subprocess

sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()
CODE = ".qjzzdc"
RW = ".qjzzdm$C"
CFI = ".qjzzdf"
MAGIC = b"QJSPD_UNWIND_v1!"
FOOTER = b"QJSPD_END_v1!!!!"
assert len(MAGIC) == len(FOOTER) == 16


def module(source, name):
    spec = importlib.util.spec_from_file_location(
        "proto_direct_" + name.replace("-", "_"), _frame_tool_path(name + ".py")
    )
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


BODY = r"""
#include <stdatomic.h>
typedef struct JSFrameProtoDirectData {
 unsigned char mode,diagnostic,reserved[6];
 _Atomic(uint64_t) objects,strings,resumes,misses;
 uint64_t abi;
} JSFrameProtoDirectData;
_Static_assert(sizeof(JSFrameProtoDirectData)==48 && offsetof(JSFrameProtoDirectData,objects)==8 &&
 offsetof(JSFrameProtoDirectData,strings)==16 && offsetof(JSFrameProtoDirectData,resumes)==24 &&
 offsetof(JSFrameProtoDirectData,misses)==32 && offsetof(JSFrameProtoDirectData,abi)==40,
 "direct prototype control ABI");
_Static_assert(sizeof(JSValue)==16 && sizeof(JSStackFrame)==QJS_ABI_SIZE_JSStackFrame && sizeof(JSShapeProperty)==8 &&
 offsetof(JSObject,shape)==QJS_ABI_OFF_JSObject_shape && offsetof(JSObject,prop)==QJS_ABI_OFF_JSObject_prop &&
 offsetof(JSObject,class_id)==QJS_ABI_OFF_JSObject_class_id &&
 offsetof(JSShape,prop_count)==QJS_ABI_OFF_JSShape_prop_count && offsetof(JSShape,prop_hash_mask)==QJS_ABI_OFF_JSShape_prop_hash_mask &&
 offsetof(JSShape,proto)==QJS_ABI_OFF_JSShape_proto && offsetof(JSContext,class_proto)==QJS_ABI_OFF_JSContext_class_proto && JS_CLASS_ARRAY==2 &&
 JS_CLASS_STRING==5 && JS_TAG_OBJECT==-1 && JS_TAG_STRING==-7 && JS_PROP_TMASK==48,
 "native prototype load uses the pinned live-object ABI");
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
#define PROTO_DIRECT_DIAG 1
#else
#define PROTO_DIRECT_DIAG 0
#endif
__attribute__((section(".qjzzdm$C"),used,aligned(8)))
JSFrameProtoDirectData JS_FrameProtoDirectData={0,PROTO_DIRECT_DIAG,{4}};
extern void JS_FrameLengthConfigure(void);
FRAME_CODE void JS_FrameProtoDirectConfigure(void){
 JS_FrameLengthConfigure();
 JSShapeProperty prop={0};JSObject object={0};uint32_t flags;unsigned char exotic;
 prop.flags=JS_PROP_TMASK;object.is_exotic=1;
 memcpy(&flags,&prop,4);memcpy(&exotic,(char *)&object+QJS_ABI_BIT_JSObject_is_exotic_BYTE,1);
 unsigned valid=flags==0xc0000000u && exotic==QJS_ABI_BIT_JSObject_is_exotic_MASK;
 JS_FrameProtoDirectData.abi=valid;
 JS_FrameProtoDirectData.mode=valid && !getenv("QJS_DISABLE_PROTO_DIRECT")?1:2;
}
"""


def generate(source, build, path):
    parent = (_frame_generated_file(build, "quickjs-interpreter-varargs.c")).read_text(
        encoding="utf-8"
    )
    include = next(line for line in parent.splitlines() if line.startswith("#include "))
    start = parent.index("#ifndef QJS_FRAME_CONTEXT_TYPES\n#define QJS_FRAME_CONTEXT_TYPES\n")
    end = parent.index(
        "/* A supported opcode is declared once, for validation and dispatch. */", start
    )
    path.write_text(include + "\n" + parent[start:end] + "\n" + BODY, encoding="utf-8")


def source_blocks(build, msvc):
    abi = current_abi()
    fields = abi["offsets"]
    assert not msvc, "GNU-only native prototype path; MS retained"
    g = json.loads(
        (_frame_generated_file(build, "quickjs-call-link-vm-generation.json")).read_text(
            encoding="utf-8-sig"
        )
    )
    main = (_frame_generated_file(build, "quickjs-interpreter-register-win64.S")).read_text(
        encoding="ascii"
    )
    length = re.search(r"cmp r9d, (\d+)\nje JS_FrameProtoLoadFallback", main)
    assert length
    length_atom = int(length[1])
    blocks = []
    contracts = []
    external = {
        "JS_FrameProtoDirectData",
        "JS_FrameProtoLoadControl",
        "JS_FrameProtoPersistControl",
        "JS_FrameProtoPersistentHints",
        "JS_FrameInterpPropertyCold_unwind",
    }
    for tag in g["aliases"]:
        is_main = tag == "M"
        prefix = "proto_direct_" + tag
        old_try = "JS_FrameProtoPersistentTry" if is_main else "dirty_JS_FrameProtoPersistentTry"
        old_end = (
            "JS_FrameProtoPersistentTry_end" if is_main else "JS_FramePublishDirtyProtoTry_end"
        )
        original = (
            main
            if is_main
            else (_frame_generated_file(build, "quickjs-interpreter-publish-win64.S")).read_text(
                encoding="ascii"
            )
        )
        assert original.count(old_try + ":\n") == original.count(old_end + ":\n") == 1
        stream = original.split(old_try + ":\n", 1)[1].split(old_end + ":\n", 1)[0].splitlines()
        assert all(line and not line.startswith(".") for line in stream)
        labelmap = {line[:-1]: prefix + "_" + line[:-1] for line in stream if line.endswith(":")}
        slow = labelmap["proto_persist_slow" if is_main else "dirty_proto_persist_slow"]
        original_lines = list(stream)
        for i, line in enumerate(stream):
            stream[i] = re.sub(r"\b[A-Za-z_]\w*\b", lambda m: labelmap.get(m[0], m[0]), line)
        old_slow = (
            "JS_FrameProtoPersistentFill"
            if is_main
            else "JS_FramePublishBefore_FrameProtoPersistentFill"
        )
        old_obj = "JS_FrameProtoObjectEntry" if is_main else "dirty_JS_FrameProtoObjectEntry"
        old_str = (
            "JS_FrameProtoLoadEntry" if is_main else "JS_FramePublishDirty_FrameProtoLoadEntry"
        )
        external.update((old_try, old_slow, old_obj, old_str))
        # All global/live-descriptor guards and original empty-slot promotion
        # remain in their original order. Only the full-private-bucket exit is
        # redirected to a direct load, after R8/R10 have already been validated.
        full = prefix + "_validated_full"
        needle = ["cmp QWORD PTR [r11], 0", "jne " + slow, "mov BYTE PTR [rdx+rcx], 0"]
        hits = [i for i in range(len(stream) - 2) if stream[i : i + 3] == needle]
        assert len(hits) == 1
        stream[hits[0] + 1] = "jne " + full
        for a, b in [
            ("mov r9d, DWORD PTR [r12+1]", ["test r9d, r9d", "js " + slow]),
            ("cmp DWORD PTR [r13-8], -7", None),
            (f"cmp WORD PTR [r8+{fields['JSObject.class_id']}], 2", None),
        ]:
            assert stream.count(a) == 1
            at = stream.index(a)
            if b:
                stream[at + 1 : at + 1] = b
            else:
                assert stream[at + 1] == "jne " + slow
                stream[at + 2 : at + 2] = ["cmp r9d, " + str(length_atom), "je " + slow]
        if g["diagnostics"]:
            at = stream.index(slow + ":") + 1
            stream[at:at] = ["lock inc QWORD PTR [rip+JS_FrameProtoDirectData+32]"]
        body = [
            "cmp BYTE PTR [rip+JS_FrameProtoDirectData], 1",
            "jne " + old_try,
            *stream,
            full + ":",
            "mov ecx, r10d",
            "shl rcx, 4",
            f"add rcx, QWORD PTR [r8+{fields['JSObject.prop']}]",
            "mov rax, QWORD PTR [rcx]",
            "mov rdx, QWORD PTR [rcx+8]",
            "test edx, edx",
            "jns " + prefix + "_primitive",
            f"inc DWORD PTR [rax{abi_constants(abi)['QJS_ABI_REF_COUNT_OFFSET']:+d}]",
            prefix + "_primitive:",
        ]
        if g["diagnostics"]:
            body += [
                "cmp DWORD PTR [r13-8], -1",
                "jne " + prefix + "_count_string",
                "lock inc QWORD PTR [rip+JS_FrameProtoDirectData+8]",
                "jmp " + prefix + "_counted",
                prefix + "_count_string:",
                "lock inc QWORD PTR [rip+JS_FrameProtoDirectData+16]",
                prefix + "_counted:",
            ]
        body += [
            "mov QWORD PTR [r13], rax",
            "mov QWORD PTR [r13+8], rdx",
            "add r13, 16",
            "mov eax, 2",
            "ret",
        ]
        name = "JS_FrameProtoDirect" + tag
        blocks.append((name, body))
        for kind, old_target in [("Object", old_obj), ("String", old_str)]:
            resume = ["cmp eax, 2", "jne " + old_target]
            if g["diagnostics"]:
                resume += ["lock inc QWORD PTR [rip+JS_FrameProtoDirectData+24]"]
            resume += ["add r12, 5", "movzx eax, BYTE PTR [r12]", "jmp QWORD PTR [rdi+rax*8]"]
            blocks.append((name + kind, resume))
        contracts.append(
            dict(
                family=tag,
                entry=name,
                original_try=old_try,
                old_slow=old_slow,
                cloned_source="quickjs-interpreter-register-win64.S"
                if is_main
                else "quickjs-interpreter-publish-win64.S",
                cloned_source_sha256=hashlib.sha256(original.encode("ascii")).hexdigest(),
                original_guard_stream=original_lines,
                renamed_labels=labelmap,
                handoff="Only a fully validated persistent live snapshot plus full private two-way bucket reaches the direct loader. Current R8 holder/R10 atom-slot is reused; no second holder/descriptor lookup.",
                controls="Mode2 branches to original Try at the original CALL stack depth. Invalid hints in mode1 use the cloned ORIGINAL C/publication tail; no common-failure direct-loader detour. Counters schema version4: off uses old Try and records no new misses.",
                ABI="Private EAX2/R13 output, one live-value duplicate, original CALL return slot and ordinary RET; EAX0/1 retry/fallback unchanged. Native ASM has no CALL/RSP mutation/GC/allocation/poll. R12 advances only at root-CFI continuation.",
                layout="Old Try body/tail completely unchanged; only original CALL displacement plus two marker-aware retry displacements per family. Clone is isolated in the same separate late module, not appended on top of v1.",
                status="unqualified source only; fresh actual native, two-level all-instruction unwind, loaded-byte/layout gates and paired source-parent-off-stock timings required",
            )
        )
    return blocks, external, g, contracts


def has_tables(co):
    return any(
        (s["name"] == "interp_table" and s["section"] > 0)
        or s["name"] == "JS_FramePublishDirtyTable"
        for s in co.all_symbols.values()
    )


def packet(image):
    raw = bytearray(image.read_bytes())
    pe = struct.unpack_from("<I", raw, 60)[0]
    opt = pe + 24
    at = opt + struct.unpack_from("<H", raw, pe + 20)[0]
    sections = []
    for i in range(struct.unpack_from("<H", raw, pe + 6)[0]):
        pos = at + 40 * i
        name = raw[pos : pos + 8].rstrip(b"\0").decode("ascii")
        size, rva, physical_size, physical = struct.unpack_from("<IIII", raw, pos + 8)
        sections.append(
            dict(
                name=name,
                size=size,
                rva=rva,
                physical_size=physical_size,
                physical=physical,
                flags=struct.unpack_from("<I", raw, pos + 36)[0],
            )
        )
    found = [s for s in sections if s["name"] == CFI]
    if not found:
        return None
    assert len(found) == 1
    s = found[0]
    assert s["flags"] & 0xE0000000 == 0x40000000
    data = raw[s["physical"] : s["physical"] + s["size"]]
    assert data.startswith(MAGIC)
    ends = [i for i in range(len(data)) if data.startswith(FOOTER, i)]
    assert len(ends) == 1
    end = ends[0]
    assert end > 32 and (end - 32) % 12 == 0
    native = [bytes(data[i : i + 12]) for i in range(32, end, 12)]
    capacity, version = struct.unpack_from("<II", data, end + 16)
    assert version == 1 and end + 24 + capacity <= s["size"]
    return raw, opt, sections, s, native, end + 24, capacity


def strip_native_before_parent(image):
    """Parent's fixed RO packet never receives this independent contribution."""
    p = packet(image)
    if not p:
        return
    raw, opt, sections, s, native, relative, capacity = p
    directory = opt + 112 + 3 * 8
    rva, size = struct.unpack_from("<II", raw, directory)
    current = next(
        v for v in sections if v["rva"] <= rva and rva + size <= v["rva"] + v["physical_size"]
    )
    off = current["physical"] + rva - current["rva"]
    rows = [bytes(raw[i : i + 12]) for i in range(off, off + size, 12)]
    extra = set(native)
    filtered = [r for r in rows if r not in extra]
    if len(filtered) == len(rows):
        return
    table = b"".join(filtered)
    assert len(table) <= capacity
    target = s["physical"] + relative
    raw[target : target + capacity] = table + bytes(capacity - len(table))
    struct.pack_into("<II", raw, directory, s["rva"] + relative, len(table))
    image.write_bytes(raw)
