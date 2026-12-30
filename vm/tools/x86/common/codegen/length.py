"""Native get_length; exact logical length, guarded RC consumption, inherited slow exits."""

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
CODE = ".qjzzlc"
RW = ".qjzzlm$C"
CFI = ".qjzzlf"
MAGIC = b"QJSLN_UNWIND_v1!"
FOOTER = b"QJSLN_END_v1!!!!"
assert len(MAGIC) == len(FOOTER) == 16


def module(source, name):
    spec = importlib.util.spec_from_file_location(
        "length_" + name.replace("-", "_"), _frame_tool_path(name + ".py")
    )
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


BODY = r"""
#include <stdatomic.h>
typedef struct JSFrameLengthData {
    _Atomic(unsigned char) mode;
    unsigned char diagnostic;
    unsigned char reserved[6];
    _Atomic(uint64_t) strings,arrays,misses,abi;
} JSFrameLengthData;
_Static_assert(sizeof(JSFrameLengthData)==40 && offsetof(JSFrameLengthData,strings)==8 &&
    offsetof(JSFrameLengthData,arrays)==16 && offsetof(JSFrameLengthData,misses)==24 &&
    offsetof(JSFrameLengthData,abi)==32,"length control ABI");
_Static_assert(sizeof(JSValue)==16 && JS_TAG_INT==0 && JS_TAG_FLOAT64==8 &&
    JS_TAG_STRING==-7 && JS_TAG_OBJECT==-1 && JS_CLASS_ARRAY==2 &&
    offsetof(JSObject,class_id)==QJS_ABI_OFF_JSObject_class_id &&
    offsetof(JSObject,prop)==QJS_ABI_OFF_JSObject_prop,
    "length native object/tag ABI");
#if QJS_ABI_HAS_PREFIX_RC
_Static_assert(offsetof(JSMallocBlockHeader,user_data)-offsetof(JSMallocBlockHeader,ref_count)==-QJS_ABI_REF_COUNT_OFFSET,
    "length prefix reference count ABI");
#else
_Static_assert(offsetof(JSObject,header.ref_count)==QJS_ABI_REF_COUNT_OFFSET &&
    offsetof(JSString,header.ref_count)==QJS_ABI_REF_COUNT_OFFSET,
    "length inline reference count ABI");
#endif
#ifdef QJS_INTERP_FRAME_DIAGNOSTICS
#define LENGTH_DIAG 1
#else
#define LENGTH_DIAG 0
#endif
#ifdef _MSC_VER
#pragma section(".qjzzlm$C",read,write)
__declspec(allocate(".qjzzlm$C"))
#else
__attribute__((section(".qjzzlm$C"),used,aligned(8)))
#endif
JSFrameLengthData JS_FrameLengthData={0,LENGTH_DIAG,{1}};
FRAME_CODE void JS_FrameLengthConfigure(void)
{
    JSString s={0};JSObject object={0};uint32_t bits;unsigned char flags;
    s.len=0x1234;s.is_wide_char=1;object.fast_array=1;
    memcpy(&bits,(char *)&s+QJS_ABI_BIT_JSString_len_BYTE,sizeof(bits));
    memcpy(&flags,(char *)&object+QJS_ABI_BIT_JSObject_fast_array_BYTE,1);
    unsigned valid=bits==0x80001234u && flags==QJS_ABI_BIT_JSObject_fast_array_MASK;
    unsigned char mode=valid && !getenv("QJS_DISABLE_NATIVE_LENGTH")?1:2;
    atomic_store_explicit(&JS_FrameLengthData.abi,valid,memory_order_relaxed);
    atomic_store_explicit(&JS_FrameLengthData.mode,mode,memory_order_release);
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
    values = abi_constants(abi)
    ref = values["QJS_ABI_REF_COUNT_OFFSET"]
    length = values["QJS_ABI_BIT_JSString_len_BYTE"]
    string_length = "mov eax, DWORD PTR [rcx" + (f"+{length}" if length else "") + "]"
    g = json.loads(
        (_frame_generated_file(build, "quickjs-call-link-vm-generation.json")).read_text(
            encoding="utf-8-sig"
        )
    )
    blocks = []
    contracts = []
    external = {"JS_FrameLengthData", "JS_FrameInterpPropertyCold_unwind"}
    for tag in g["aliases"]:
        name = "JS_FrameLength" + tag
        fallback = "interp_slow" if tag == "M" else "dirty_interp_slow"
        external.add(fallback)
        fail = "length_" + tag + "_miss"
        string = "length_" + tag + "_string"
        commit = "length_" + tag + "_array_commit"
        b = [
            "cmp BYTE PTR [rip+JS_FrameLengthData], 1",
            "jne " + fail,
            "mov rdx, QWORD PTR [r13-8]",
            "mov rcx, QWORD PTR [r13-16]",
            "cmp rdx, -7",
            "je " + string,
            "cmp rdx, -1",
            "jne " + fail,
            f"cmp WORD PTR [rcx+{fields['JSObject.class_id']}], 2",
            "jne " + fail,
            f"test BYTE PTR [rcx+{values['QJS_ABI_BIT_JSObject_fast_array_BYTE']}], {values['QJS_ABI_BIT_JSObject_fast_array_MASK']}",
            "jz " + fail,
            f"cmp DWORD PTR [rcx{ref:+d}], 1",
            "jle " + fail,
            f"mov rdx, QWORD PTR [rcx+{fields['JSObject.prop']}]",
            "mov rax, QWORD PTR [rdx]",
            "mov r8, QWORD PTR [rdx+8]",
            "test r8, r8",
            "jz " + commit,
            "cmp r8, 8",
            "jne " + fail,
            commit + ":",
        ]
        if g["diagnostics"]:
            b += ["lock inc QWORD PTR [rip+JS_FrameLengthData+16]"]
        b += [
            f"dec DWORD PTR [rcx{ref:+d}]",
            "mov QWORD PTR [r13-16], rax",
            "mov QWORD PTR [r13-8], r8",
            "inc r12",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
            string + ":",
            f"cmp DWORD PTR [rcx{ref:+d}], 1",
            "jle " + fail,
            string_length,
            "and eax, 2147483647",
        ]
        if g["diagnostics"]:
            b += ["lock inc QWORD PTR [rip+JS_FrameLengthData+8]"]
        b += [
            f"dec DWORD PTR [rcx{ref:+d}]",
            "mov QWORD PTR [r13-16], rax",
            "mov QWORD PTR [r13-8], 0",
            "inc r12",
            "movzx eax, BYTE PTR [r12]",
            "jmp QWORD PTR [rdi+rax*8]",
            fail + ":",
        ]
        if g["diagnostics"]:
            b += ["lock inc QWORD PTR [rip+JS_FrameLengthData+24]"]
        b += ["jmp " + fallback]
        blocks.append((name, b))
        contracts.append(
            dict(
                family=tag,
                entry=name,
                fallback=fallback,
                opcode="get_length",
                no_call_allocation_or_rsp_change=True,
                logical_array_length="prop[0].u.value, not dense count",
                reference_count="strictly >1, decrement once",
                all_guards_before_mutation=True,
                release_counter_writes=False,
                diagnostic_counters=g["diagnostics"],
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
