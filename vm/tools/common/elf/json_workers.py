"""Source-owned fast JSON parser/stringify entry family.

Routes non-callback JSON.parse and JSON.stringify through the unified cross-backend
fast path in src/common/internal/fast-json.inc and routes callback/reviver paths
directly to core JS_LegacyParseJSON / JS_LegacyJSONStringify (no cloned callback islands).
"""

import hashlib
import json
import re
import sys
from c_workers import replace_one


def generate(source, output, core, adapter, layout, *, arch_adapt=None):
    from common.paths import source_file, source_text

    raw = source_file(source, "quickjs.c").read_text()
    originals = {m[2]: m[0] for m in adapter.FUNCTION.finditer(raw)}

    def island(text, prefix):
        text = text.replace("static inline __attribute__((always_inline))", "LINUX_JSON_INLINE")
        text = "#define LINUX_JSON_INLINE static inline __attribute__((always_inline))\n" + text
        names = {
            m[2] for m in adapter.FUNCTION.finditer(text) if not m[2].startswith(("JS_", "__"))
        }
        names |= set(re.findall(r"\b(?:FrameJSON\w*|FrameSource\w*|DirectJSONQuote)\b", text))
        names |= set(re.findall(r"^#define\s+(\w+)", text, re.M))
        names |= set(re.findall(r"\bJSON_NO_\w+\b", text))
        names |= set(
            re.findall(
                r"^static _Atomic\s+(?:unsigned char|uintptr_t|uint32_t)\s+(\w+)", text, re.M
            )
        )
        pattern = re.compile(
            r"\b(?:" + "|".join(map(re.escape, sorted(names, key=len, reverse=True))) + r")\b"
        )
        text = pattern.sub(lambda m: prefix + m[0], text)
        for before, after in (
            (".qjsjson", ".text.qjs_json"),
            (".qjscbmt$zzjson", ".bss.qjs_json_control"),
        ):
            text = text.replace(before, after)
        macros = sorted(set(re.findall(r"^#define\s+(\w+)", text, re.M)))
        for match in reversed(list(adapter.FUNCTION.finditer(text))):
            signature = match[0][: match[0].index("{")]
            if (
                "__attribute__" not in signature
                and not re.search(r"\b(?:JSON\w*INLINE|\w+_INLINE|inline)\b", signature)
                and not re.search(r"\b\w+_CODE\b", signature)
            ):
                text = (
                    text[: match.start()]
                    + '__attribute__((section(".text.qjs_json_owned"), noipa))\n'
                    + text[match.start() :]
                )
        return text + "\n" + "".join("#undef " + name + "\n" for name in macros)

    atom = originals["JS_DupAtom"].replace(
        "JSAtom JS_DupAtom(",
        "static inline __attribute__((always_inline)) JSAtom linux_json_dup_atom(",
        1,
    )
    prefix = (
        atom
        + "\n"
        + """
JSValue JS_FrameJSONParse(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_FrameJSONStringify(JSContext *, JSValueConst, int, JSValueConst *);
"""
    )

    # Preserve original public/internal fallback bodies under JS_Legacy*.
    for old, new in (
        ("JS_ParseJSON", "JS_LegacyParseJSON"),
        ("JS_JSONStringify", "JS_LegacyJSONStringify"),
    ):
        core = re.sub(r"\b" + old + r"\b", new, core)
    core = replace_one(
        core,
        "/* qjs_json_fast_entry */ if (1 &&",
        "/* qjs_json_fast_entry */ if (0 &&",
        "disable redundant fast-stringify retry inside JS_LegacyJSONStringify",
    )
    for old, new in (
        ("js_json_parse", "JS_FrameJSONParse"),
        ("js_json_stringify", "JS_FrameJSONStringify"),
    ):
        pattern = r'(JS_CFUNC_DEF\("(?:parse|stringify)",\s*\d+,\s*)' + old + r"(\s*\))"
        core, count = re.subn(pattern, lambda m: m[1] + new + m[2], core)
        if count != 1:
            raise ValueError("JSON builtin table route changed: " + old)
    anchor = "static const JSCFunctionListEntry js_json_funcs[] = {"
    core = replace_one(
        core,
        anchor,
        prefix[prefix.index("JSValue JS_FrameJSONParse") :] + anchor,
        "JSON builtin prototypes",
    )

    base = source_text(source, "linux-json.inc")
    sys.path.insert(0, str(source / "tools/common/backports"))
    from json_patch import patch_json_stringify_fast_and_decline

    base = patch_json_stringify_fast_and_decline(base, label="ELF", split_dual_branch=False)
    base = base.replace("frame_json_dup_atom", "linux_json_dup_atom")
    entries = ["JS_ParseJSON", "JS_JSONStringify", "JS_FrameJSONParse", "JS_FrameJSONStringify"]

    text = prefix + "\n" + island(base, "linux_json_base_")
    architecture_record = {}
    if arch_adapt is not None:
        text, architecture_record = arch_adapt(source, output, text, adapter)
    path = output / "quickjs-linux-json.h"
    path.write_text(text)
    report = dict(
        status="complete-family-generated-not-qualified",
        entries=entries,
        generated_sha256=hashlib.sha256(text.encode()).hexdigest(),
        proofs={},
        fallback_chain="parser->original core;stringify->fast-json->original core",
        private_types="actual source types",
        object_inputs=False,
        layout_reference_count_model=layout["reference_count_model"],
    )
    if architecture_record:
        report["target_detail"] = architecture_record
    (output / "JSON-WORKERS.json").write_text(json.dumps(report, indent=2) + "\n")
    return core + '\n#include "quickjs-linux-json.h"\n', report
