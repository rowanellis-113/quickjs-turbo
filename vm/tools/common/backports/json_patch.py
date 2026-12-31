"""Shared unified fast JSON.parse / JSON.stringify dispatch patcher.

Single source of truth shared by ELF (`json_workers.py`, `build-foundation.py`,
`prepare_vm.py`) and split-branch native generators so `src/common/kernel/json.inc`
routes directly to the single unified `qjs_json_parse_fast` /
`qjs_json_stringify_fast` layer in `src/common/internal/fast-json.inc` with
zero duplicate decline tokens or multi-layer retries.
"""

from __future__ import annotations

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
    """Route `json.inc` directly through unified `qjs_json_stringify_fast` & `qjs_json_parse_fast`."""
    del split_dual_branch
    jp_guard = (
        "    if ((mode & JSON_NO_DIRECT) || (argc > 1 && JS_IsFunction(ctx, argv[1])))\n"
        "        return js_json_parse(ctx, this_val, argc, argv);\n"
    )
    text = _replace_once(
        text,
        jp_guard,
        jp_guard
        + "    {\n"
        + "        int _jp_ok = 0;\n"
        + "        JSValue _jpr = qjs_json_parse_fast(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, &_jp_ok);\n"
        + "        if (_jp_ok)\n"
        + "            return _jpr;\n"
        + "    }\n",
        f"{label} JSON parse fast dispatch",
    )
    stringify_guard = (
        "    if ((mode & JSON_NO_STRINGIFY) || !JS_IsUndefined(replacer) || !JS_IsUndefined(space))\n"
        "        goto original;"
    )
    if text.count(stringify_guard) != 2:
        raise ValueError(f"{label} JSON stringify guard changed")
    text = text.replace(
        stringify_guard,
        "    uint8_t _skip_jf = ctx->rt->json_fast_skip_once;\n"
        "    ctx->rt->json_fast_skip_once = 0;\n"
        + stringify_guard
        + "\n    if (!_skip_jf) {\n"
        + "        JSValue fast_ret;\n"
        + "        int fast_r = qjs_json_stringify_fast(ctx, obj, &fast_ret);\n"
        + "        if (likely(fast_r != 0))\n"
        + "            return fast_r < 0 ? JS_EXCEPTION : fast_ret;\n"
        + "    }\n"
        + "    goto original;",
    )
    return text


def patch_elf_json_tjit_dispatch(
    js_hdr: Path,
    *,
    receipt_path: Path | None = None,
    receipt_dict: dict | None = None,
    strict: bool = True,
) -> None:
    """No-op compatibility hook: unified `qjs_json_{parse,stringify}_fast` is wired directly."""
    del js_hdr, receipt_path, receipt_dict, strict


def patch_split_json_tjit_dispatch(text: str, *, label: str = "Native") -> str:
    """No-op compatibility hook: unified `qjs_json_{parse,stringify}_fast` is wired directly."""
    del label
    return text
