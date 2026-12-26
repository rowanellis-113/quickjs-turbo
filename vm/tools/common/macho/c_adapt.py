"""Shared ELF/GCC -> Mach-O/Apple-Clang C source adaptation helpers."""

import hashlib
from pathlib import Path
import re

C_SECTION_RE = re.compile(r'section\("([^"]+)"\)')
ATTR_BLOCK_RE = re.compile(r"__attribute__\(\(([^()]*(?:\([^()]*\)[^()]*)*)\)\)")
ALIAS_DECL_RE = re.compile(
    r'extern\s+__typeof__\((\w+)\)\s+(\w+)\s*\n?\s*__attribute__\(\(\s*alias\("(\w+)"\)\s*,\s*visibility\("hidden"\)\s*\)\)\s*;'
)
INCLUDE_ANY_RE = re.compile(r'^(\s*#include\s+")([^"\n]+)(")', re.M)
MACRO_SRC_RE = re.compile(r'^(\s*#define\s+\w+\s+")(src/[^"\n]+)(")', re.M)
FAST_SLOW_OP_GUARD_RE = re.compile(
    r"^(\s*#\s*if\s+)defined\(\s*__ELF__\s*\)(\s*\n\s*#\s*define\s+QJS_FAST_SLOW_OP_ATTR\b)",
    re.M,
)

C_TEXT_SECTION_PREFIXES = (
    ".text.",
    ".text$",
    ".qjsvm",
    ".qjsprop",
    ".qjslng",
    ".qjscmp$C",
    ".qjscmp$S",
    ".qjssrc",
    ".qjsleaf",
    ".qjsjson",
    ".qjscbck",
    ".qjscbwr",
    ".qzzec",
)
C_RODATA_SECTION_PREFIXES = (".rodata.", ".qjsro")
C_DATA_SECTION_PREFIXES = (
    ".data.",
    ".data$",
    ".bss.",
    ".qjscmp$D",
    ".qjsacm",
    ".qjscbmt",
    ".qjsem",
    ".qjslfm",
    ".qjspmet",
    ".qjsrfm",
    ".qjsrmet",
    ".qjzzpm",
    ".qzzem",
)

# Small hot internal static helpers that Apple Clang leaves out-of-line due to
# noipa->noinline conversion or forward declarations.
COMMON_HOT_INLINE_REWRITES = (
    (
        "js_str_key_cache_probe",
        "static inline bool js_str_key_cache_probe(",
        "static inline __attribute__((always_inline)) bool js_str_key_cache_probe(",
        1,
    ),
    (
        "js_linux_regexp_empty_guard",
        "static QJS_LINUX_REGEXP_CODE bool js_linux_regexp_empty_guard(",
        "static inline __attribute__((always_inline)) bool js_linux_regexp_empty_guard(",
        1,
    ),
    (
        "js_linux_regexp_split_guard",
        "static QJS_LINUX_REGEXP_CODE bool js_linux_regexp_split_guard(",
        "static inline __attribute__((always_inline)) bool js_linux_regexp_split_guard(",
        1,
    ),
    (
        "js_linux_try_dense_next",
        "static bool js_linux_try_dense_next(",
        "static inline __attribute__((always_inline)) bool js_linux_try_dense_next(",
        2,
    ),
    (
        "qjs_fast_op_idx_to_str",
        "static inline JSValue qjs_fast_op_idx_to_str(",
        "static inline __attribute__((always_inline)) JSValue qjs_fast_op_idx_to_str(",
        1,
    ),
    (
        "qjs_int_to_string_fast",
        "static inline JSValue qjs_int_to_string_fast(",
        "static inline __attribute__((always_inline)) JSValue qjs_int_to_string_fast(",
        1,
    ),
    (
        "js_new_string_char",
        "static JSValue js_new_string_char(",
        "static inline __attribute__((always_inline)) JSValue js_new_string_char(",
        1,
    ),
    (
        "qjs_json_buf_ensure8",
        "static inline int qjs_json_buf_ensure8(",
        "static inline __attribute__((always_inline)) int qjs_json_buf_ensure8(",
        1,
    ),
    (
        "qjs_json_putc8_fast",
        "static inline int qjs_json_putc8_fast(",
        "static inline __attribute__((always_inline)) int qjs_json_putc8_fast(",
        1,
    ),
    (
        "qjs_inline_property_tail_bytes",
        "static inline size_t qjs_inline_property_tail_bytes(",
        "static inline __attribute__((always_inline)) size_t qjs_inline_property_tail_bytes(",
        1,
    ),
    (
        "qjs_inline_property_header",
        "static inline QJSInlinePropertyHeader *qjs_inline_property_header(",
        "static inline __attribute__((always_inline)) QJSInlinePropertyHeader *qjs_inline_property_header(",
        1,
    ),
    (
        "qjs_inline_property_current",
        "static inline int qjs_inline_property_current(",
        "static inline __attribute__((always_inline)) int qjs_inline_property_current(",
        1,
    ),
    (
        "qjs_default_array_iter_ctx_ok",
        "static inline bool qjs_default_array_iter_ctx_ok(",
        "static inline __attribute__((always_inline)) bool qjs_default_array_iter_ctx_ok(",
        1,
    ),
    (
        "qjs_json_is_dense_fast_array",
        "static inline bool qjs_json_is_dense_fast_array(",
        "static inline __attribute__((always_inline)) bool qjs_json_is_dense_fast_array(",
        1,
    ),
    (
        "qjs_array_default_iter_ok",
        "static inline bool qjs_array_default_iter_ok(",
        "static inline __attribute__((always_inline)) bool qjs_array_default_iter_ok(",
        1,
    ),
    (
        "qjs_arguments_default_iter_ok",
        "static inline bool qjs_arguments_default_iter_ok(",
        "static inline __attribute__((always_inline)) bool qjs_arguments_default_iter_ok(",
        1,
    ),
    (
        "qjs_fast_spread_source_ok",
        "static inline bool qjs_fast_spread_source_ok(",
        "static inline __attribute__((always_inline)) bool qjs_fast_spread_source_ok(",
        1,
    ),
    (
        "qjs_retain_dyn_trans_shape",
        "static inline void qjs_retain_dyn_trans_shape(",
        "static inline __attribute__((always_inline)) void qjs_retain_dyn_trans_shape(",
        1,
    ),
    (
        "strv",
        "static inline void *strv(",
        "static inline __attribute__((always_inline)) void *strv(",
        3,
    ),
    (
        "str8",
        "static inline uint8_t *str8(",
        "static inline __attribute__((always_inline)) uint8_t *str8(",
        3,
    ),
    (
        "str16",
        "static inline uint16_t *str16(",
        "static inline __attribute__((always_inline)) uint16_t *str16(",
        3,
    ),
)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def replace_exact(text, old, new, label):
    n = text.count(old)
    if n != 1:
        raise ValueError(f"Expected exactly 1 occurrence of {label} in Mach-O adapter, got {n}")
    return text.replace(old, new, 1)


def map_c_section(name, *, pure_code_attrs=False, extra_rodata_prefixes=(), target_label="Mach-O"):
    if "," in name:
        return name
    code_suffix = ",regular,pure_instructions" if pure_code_attrs else ""
    if name == "qjs_virtual_text":
        return "__TEXT,__qjs_varg" + code_suffix
    if name in (".qjs_linux_opt", ".text.qjs_linux_opt"):
        return "__TEXT,__qjs_opt,regular,pure_instructions"
    if name.startswith(C_TEXT_SECTION_PREFIXES):
        return "__TEXT,__qjs_text" + code_suffix
    if name.startswith(C_RODATA_SECTION_PREFIXES + tuple(extra_rodata_prefixes)):
        return "__TEXT,__const"
    if name.startswith(C_DATA_SECTION_PREFIXES):
        return "__DATA,__qjs_data"
    raise ValueError(f"Unmapped ELF C section name for {target_label}: {name}")


def rewrite_attr_block(match, section_mapper, *, strip_tls_model=False):
    inner = match.group(1)
    inner = C_SECTION_RE.sub(lambda m: f'section("{section_mapper(m.group(1))}")', inner)
    inner = re.sub(r"\bnoipa\b", "noinline", inner)
    if strip_tls_model:
        inner = re.sub(r',?\s*tls_model\("[^"]+"\)', "", inner)
        inner = re.sub(r'tls_model\("[^"]+"\)\s*,?', "", inner)
        inner = inner.strip().strip(",").strip()
        if not inner:
            return ""
    return f"__attribute__(({inner}))"


def parse_alias_match(match):
    typeof_sym, alias_name, target_sym = match.group(1), match.group(2), match.group(3)
    if typeof_sym != target_sym:
        raise ValueError(f"Unexpected alias target mismatch: {typeof_sym} vs {target_sym}")
    return typeof_sym, alias_name, target_sym


def apply_inline_rewrites(text, rewrites, inline_counts=None):
    for entry in rewrites:
        key, old_sig, new_sig = entry[0], entry[1], entry[2]
        n = text.count(old_sig)
        if n:
            text = text.replace(old_sig, new_sig)
            if inline_counts is not None:
                inline_counts[key] = inline_counts.get(key, 0) + n
    return text


def expose_hidden_static_functions(text, names, *, required=True):
    for fn in names:
        old = f"static JSValue {fn}("
        cnt = text.count(old)
        if required and cnt < 1:
            raise ValueError("Expected static definition for Mach-O alias target: " + fn)
        if cnt >= 1:
            text = text.replace(
                old,
                f'__attribute__((used, noinline, visibility("hidden"))) JSValue {fn}(',
            )
    return text


def rewrite_includes(text, current_dir, source, adapt_included_rel):
    def repl_include(m):
        inc = m.group(2)
        if inc.startswith("src/"):
            new_rel = adapt_included_rel(inc)
            return f"{m.group(1)}{new_rel or inc}{m.group(3)}"
        if current_dir is not None:
            sibling = (current_dir / inc).resolve()
            if sibling.is_file() and sibling.is_relative_to(source):
                rel = sibling.relative_to(source).as_posix()
                new_rel = adapt_included_rel(rel)
                return f"{m.group(1)}{new_rel or rel}{m.group(3)}"
        return m.group(0)

    def repl_macro(m):
        new_rel = adapt_included_rel(m.group(2))
        if new_rel:
            return f"{m.group(1)}{new_rel}{m.group(3)}"
        return m.group(0)

    text = INCLUDE_ANY_RE.sub(repl_include, text)
    text = MACRO_SRC_RE.sub(repl_macro, text)
    return text
