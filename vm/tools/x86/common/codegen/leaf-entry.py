"""Opcode & JSFunctionBytecode header contract verifier for x86 codegen tools.

Exact bytecode-length frameless VM leaf templates were retired in Phase 2B.
"""

import re
import sys as _frame_sys
from pathlib import Path as _FramePath

_frame_tools_root = str(_FramePath(__file__).resolve().parents[3])
if _frame_tools_root not in _frame_sys.path:
    _frame_sys.path.insert(0, _frame_tools_root)
from x86.common.paths_x86 import (
    activate_tools as _frame_activate_tools,
    source_file as _frame_source_file,
    source_text as _frame_source_text,
)

_frame_activate_tools()


def checked_opcodes(source):
    core = _frame_source_file(source, "quickjs.c").read_text(encoding="utf-8")
    header = core[
        core.index("typedef struct JSFunctionBytecode {") : core.index("} JSFunctionBytecode;")
    ]
    flags = re.findall(r"uint8_t\s+(\w+)\s*:\s*(\d+)\s*;", header)
    assert flags == [
        ("is_strict_mode", "1"),
        ("has_prototype", "1"),
        ("has_simple_parameter_list", "1"),
        ("is_derived_class_constructor", "1"),
        ("need_home_object", "1"),
        ("func_kind", "2"),
        ("new_target_allowed", "1"),
        ("super_call_allowed", "1"),
        ("super_allowed", "1"),
        ("arguments_allowed", "1"),
        ("backtrace_barrier", "1"),
    ]

    prefix = header[: header.index("uint8_t *byte_code_buf;")]
    prefix = re.sub(r"/\*.*?\*/", "", prefix, flags=re.S)
    expected = "typedef struct JSFunctionBytecode { JSGCObjectHeader header; " + "".join(
        "uint8_t " + n + " : " + w + "; " for n, w in flags
    )
    assert "".join(prefix.split()) == "".join(expected.split()), (
        "Header padding is occupied or rearranged"
    )
    assert "/* XXX: 5 bits available */\n    uint8_t *byte_code_buf;" in header
    assert header.count("uint8_t") == 13 and "JSGCObjectHeader header;" in header
    assert core.count("b = js_mallocz(ctx, function_size);") == 2
    assert "memset(&bc, 0, sizeof(bc));" in core and "memcpy(b, &bc, sizeof(*b));" in core
    assert "FRAME_KIND(b)" in _frame_source_text(source, "quickjs-interpreter-loop.h")
    ids = {
        m[1]: i
        for i, m in enumerate(
            re.finditer(
                r"^DEF\(\s*(\w+)\s*,",
                _frame_source_file(source, "quickjs-opcode.h").read_text(),
                re.M,
            )
        )
    }
    assert ids["get_arg3"] - ids["get_arg0"] == 3
    assert ids["push_7"] - ids["push_minus1"] == 8
    return ids
