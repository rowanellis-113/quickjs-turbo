"""Shared JSON fast-path, decline-token, and Baseline JIT dispatch patchers.

Single source of truth shared by ELF (`json_workers.py`, `build-foundation.py`,
`prepare_vm.py`) and split-branch native generators so changes to
`src/common/kernel/json.inc` never drift across backends.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise ValueError(f"Review JSON patch anchor ({label}): expected 1 match, got {count}")
    return text.replace(old, new, 1)


def patch_json_stringify_fast_and_decline(
    text: str,
    *,
    label: str,
    split_dual_branch: bool = False,
) -> str:
    """Inject `qjs_json_stringify_fast` + `qjs_json_decline_*` clear guards into `json.inc`."""
    stringify_guard = (
        "    if ((mode & JSON_NO_STRINGIFY) || !JS_IsUndefined(replacer) || !JS_IsUndefined(space))\n"
        "        goto original;"
    )
    if text.count(stringify_guard) != 2:
        raise ValueError(f"{label} JSON stringify guard changed")
    text = text.replace(
        stringify_guard,
        stringify_guard
        + "\n    if (unlikely(qjs_json_decline_hit(ctx, obj)))\n"
        + "        goto original;\n"
        + "    if (JS_IsObject(obj)) {\n"
        + "        JSValue fast_ret;\n"
        + "        int fast_r = qjs_json_stringify_fast(ctx, obj, &fast_ret);\n"
        + "        if (likely(fast_r != 0))\n"
        + "            return fast_r < 0 ? JS_EXCEPTION : fast_ret;\n"
        + "        qjs_json_decline_set(ctx, obj);\n"
        + "    }",
    )
    if split_dual_branch:
        omitted_ret = "    if (frame_json_omitted(obj))\n        return JS_UNDEFINED;"
        if text.count(omitted_ret) != 2:
            raise ValueError(f"{label} JSON stringify omitted return anchor changed")
        text = text.replace(
            omitted_ret,
            "    if (frame_json_omitted(obj)) {\n"
            "        qjs_json_decline_clear();\n"
            "        return JS_UNDEFINED;\n"
            "    }",
        )
        buf_init_ret = (
            "    if (string_buffer_init(ctx, &w.buffer, 256))\n        return JS_EXCEPTION;"
        )
        if text.count(buf_init_ret) != 2:
            raise ValueError(f"{label} JSON stringify buffer init anchor changed")
        text = text.replace(
            buf_init_ret,
            "    if (string_buffer_init(ctx, &w.buffer, 256)) {\n"
            "        qjs_json_decline_clear();\n"
            "        return JS_EXCEPTION;\n"
            "    }",
        )
    ok_ret = "    if (!r)\n        return string_buffer_end(&w.buffer);"
    if text.count(ok_ret) != 2:
        raise ValueError(f"{label} JSON stringify ok return anchor changed")
    text = text.replace(
        ok_ret,
        "    if (!r) {\n        qjs_json_decline_clear();\n        return string_buffer_end(&w.buffer);\n    }",
    )
    err_ret = "    if (r < 0)\n        return JS_EXCEPTION;"
    if text.count(err_ret) != 2:
        raise ValueError(f"{label} JSON stringify error return anchor changed")
    text = text.replace(
        err_ret,
        "    if (r < 0) {\n        qjs_json_decline_clear();\n        return JS_EXCEPTION;\n    }",
    )
    if split_dual_branch:
        text = _replace_once(
            text,
            "original:\n    return JS_LegacyJSONStringify(ctx, obj, replacer, space);",
            "original: {\n"
            "    JSValue orig_ret = JS_LegacyJSONStringify(ctx, obj, replacer, space);\n"
            "    qjs_json_decline_clear();\n"
            "    return orig_ret;\n"
            "}",
            f"{label} primary JSON stringify original fallback decline clear",
        )
        text = _replace_once(
            text,
            "original:\n"
            "    if (!(mode & (JSON_NO_STRINGIFY | JSON_NO_CALLBACK)))\n"
            "        return JS_LegacyJSONStringify(ctx, obj, replacer, space);\n"
            "    return JS_LegacyJSONStringify(ctx, obj, replacer, space);",
            "original: {\n"
            "    JSValue orig_ret = JS_LegacyJSONStringify(ctx, obj, replacer, space);\n"
            "    qjs_json_decline_clear();\n"
            "    return orig_ret;\n"
            "}",
            f"{label} alternate JSON stringify original fallback decline clear",
        )
    else:
        elf_orig = (
            "original:\n"
            "    if (!(mode & (JSON_NO_STRINGIFY | JSON_NO_CALLBACK)))\n"
            "        return JS_FrameJSONCallbackStringify(ctx, obj, replacer, space);\n"
            "    return JS_LegacyJSONStringify(ctx, obj, replacer, space);"
        )
        text = _replace_once(
            text,
            elf_orig,
            "original: {\n"
            "    JSValue orig_ret;\n"
            "    if (!(mode & (JSON_NO_STRINGIFY | JSON_NO_CALLBACK)))\n"
            "        orig_ret = JS_FrameJSONCallbackStringify(ctx, obj, replacer, space);\n"
            "    else\n"
            "        orig_ret = JS_LegacyJSONStringify(ctx, obj, replacer, space);\n"
            "    qjs_json_decline_clear();\n"
            "    return orig_ret;\n"
            "}",
            f"{label} JSON stringify original fallback decline clear",
        )
    return text


def patch_elf_json_tjit_dispatch(
    js_hdr: Path,
    *,
    receipt_path: Path | None = None,
    receipt_dict: dict | None = None,
    strict: bool = True,
) -> None:
    """Wire `tjit_fast_json_parse` / `tjit_fast_json_stringify` into generated ELF JSON header."""
    if not js_hdr.is_file():
        return
    js_txt = js_hdr.read_text(encoding="utf-8")
    jp_old = (
        "    if ((mode & linux_json_base_JSON_NO_DIRECT) || (argc > 1 && JS_IsFunction(ctx, argv[1])))\n"
        "        return JS_FrameJSONReviverValue(ctx, this_val, argc, argv);\n"
    )
    if strict and js_txt.count(jp_old) != 1:
        raise ValueError(
            f"Expected 1 JSON parse TJIT anchor in {js_hdr}, got {js_txt.count(jp_old)}"
        )
    if js_txt.count(jp_old) == 1:
        js_txt = js_txt.replace(
            jp_old,
            jp_old
            + "    if (unlikely(ctx->rt->tjit_rt != NULL)) { int _jp_ok = 0; JSValue _jpr = tjit_fast_json_parse(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, &_jp_ok); if (_jp_ok) return _jpr; }\n",
            1,
        )
    jst_old = "    return JS_JSONStringify(ctx, argv[0], argv[1], argv[2]);\n"
    if strict and js_txt.count(jst_old) < 1:
        raise ValueError(f"Expected >=1 JSON stringify TJIT anchor in {js_hdr}, got 0")
    if js_txt.count(jst_old) >= 1:
        js_txt = js_txt.replace(
            jst_old,
            "    if (unlikely(ctx->rt->tjit_rt != NULL)) { int _js_ok = 0; JSValue _jsr = tjit_fast_json_stringify(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED, argc > 2 ? argv[2] : JS_UNDEFINED, &_js_ok); if (_js_ok) return _jsr; }\n"
            + jst_old,
        )
    js_hdr.write_text(js_txt, encoding="utf-8", newline="\n")
    if receipt_path is not None and receipt_path.is_file():
        rec = (
            receipt_dict
            if receipt_dict is not None
            else json.loads(receipt_path.read_text(encoding="utf-8"))
        )
        rec["generated_sha256"] = hashlib.sha256(js_hdr.read_bytes()).hexdigest()
        receipt_path.write_text(json.dumps(rec, indent=2) + "\n", encoding="utf-8", newline="\n")


def patch_split_json_tjit_dispatch(text: str, *, label: str = "Native") -> str:
    """Wire `#ifdef QJS_BASELINE_JIT` fast JSON parse/stringify dispatch into `json.inc`."""
    jp_guard = (
        "    if ((mode & JSON_NO_DIRECT) || (argc > 1 && JS_IsFunction(ctx, argv[1])))\n"
        "        return js_json_parse(ctx, this_val, argc, argv);\n"
    )
    text = _replace_once(
        text,
        jp_guard,
        jp_guard
        + "#ifdef QJS_BASELINE_JIT\n"
        + "    if (unlikely(ctx->rt->tjit_rt != NULL)) {\n"
        + "        int _jp_ok = 0;\n"
        + "        JSValue _jpr = tjit_fast_json_parse(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, &_jp_ok);\n"
        + "        if (_jp_ok)\n"
        + "            return _jpr;\n"
        + "    }\n"
        + "#endif\n",
        f"{label} JSON parse TJIT dispatch",
    )
    jst_old = (
        "    if (frame_json_mode() & JSON_NO_STRINGIFY)\n"
        "        return js_json_stringify(ctx, this_val, argc, argv);\n"
    )
    if text.count(jst_old) != 2:
        raise ValueError(f"{label} JSON stringify TJIT dispatch anchor changed")
    text = text.replace(
        jst_old,
        jst_old
        + "#ifdef QJS_BASELINE_JIT\n"
        + "    if (unlikely(ctx->rt->tjit_rt != NULL)) {\n"
        + "        int _js_ok = 0;\n"
        + "        JSValue _jsr = tjit_fast_json_stringify(\n"
        + "            ctx, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED,\n"
        + "            argc > 2 ? argv[2] : JS_UNDEFINED, &_js_ok);\n"
        + "        if (_js_ok)\n"
        + "            return _jsr;\n"
        + "    }\n"
        + "#endif\n",
    )
    return text
