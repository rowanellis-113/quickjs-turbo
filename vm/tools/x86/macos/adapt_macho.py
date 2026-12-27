"""Deterministic ELF/GCC -> Mach-O/Clang adapter for generated x86-64 SysV sources."""

import json
from pathlib import Path
import re
import shutil
import sys

_TOOLS_DIR = str(Path(__file__).resolve().parents[2])
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from common.macho.c_adapt import (
    ALIAS_DECL_RE,
    ATTR_BLOCK_RE,
    COMMON_HOT_INLINE_REWRITES,
    FAST_SLOW_OP_GUARD_RE,
    apply_inline_rewrites,
    expose_hidden_static_functions,
    map_c_section as _common_map_c_section,
    parse_alias_match,
    replace_exact,
    rewrite_attr_block,
    rewrite_includes,
    sha,
)

# x86-64 macOS extends the common hot inline rewrites by isolating stack-buffer
# cold paths out of qjs_int_to_string_fast and qjs_number_to_string_int64_fast
# so hot interpreter/JIT frames stay free of stack protector canaries.
HOT_INLINE_REWRITES = tuple(
    (
        (
            "qjs_int_to_string_fast",
            "static inline JSValue qjs_int_to_string_fast(",
            "static __attribute__((noinline)) JSValue qjs_int_to_string_i32toa_slow(JSContext *ctx, int32_t v)\n"
            "{\n"
            "    char buf[16];\n"
            "    int len = (int)i32toa(buf, v);\n"
            "    return js_new_string8_len(ctx, buf, len);\n"
            "}\n"
            "static inline __attribute__((always_inline)) JSValue qjs_int_to_string_fast(",
            entry[3],
        )
        if entry[0] == "qjs_int_to_string_fast"
        else entry
    )
    for entry in COMMON_HOT_INLINE_REWRITES
) + (
    (
        "qjs_int_to_string_fast_slow_call",
        "    char buf[16];\n"
        "    int len = (int)i32toa(buf, v);\n"
        "    return js_new_string8_len(ctx, buf, len);\n"
        "}\n"
        "\n"
        "static void qjs_runtime_drain_fast_pools(",
        "    return qjs_int_to_string_i32toa_slow(ctx, v);\n"
        "}\n"
        "\n"
        "static void qjs_runtime_drain_fast_pools(",
        1,
    ),
    (
        "qjs_number_to_string_int64_fast_noinline",
        "static JSValue qjs_number_to_string_int64_fast(",
        "static __attribute__((noinline)) JSValue qjs_number_to_string_int64_fast(",
        2,
    ),
)

ASM_SECTION_MAP = {
    ".text.qjs_linux_vm": "__TEXT,__qjs_vm,regular,pure_instructions",
    ".text.qjs_linux_cold": "__TEXT,__qjs_cold,regular,pure_instructions",
    ".text.qjs_linux_ic_ext": "__TEXT,__qjs_icext,regular,pure_instructions",
    ".text.qjs_linux_opt": "__TEXT,__qjs_opt,regular,pure_instructions",
    ".qjs_linux_ic_ext": "__TEXT,__qjs_icext,regular,pure_instructions",
    ".qjs_linux_opt": "__TEXT,__qjs_opt,regular,pure_instructions",
    ".qjs_linux_slots": "__TEXT,__qjs_slots,regular,pure_instructions",
    ".qjs_linux_stack": "__TEXT,__qjs_stack,regular,pure_instructions",
    ".text.qjs_linux_forward": "__TEXT,__qjs_fwd,regular,pure_instructions",
    ".text.qjs_linux_publish_proxy": "__TEXT,__qjs_pprx,regular,pure_instructions",
    ".text.qjs_linux_host": "__TEXT,__qjs_host,regular,pure_instructions",
    ".text.qjs_linux_c_invoke": "__TEXT,__qjs_cinv,regular,pure_instructions",
    ".text.qjs_linux_c_special": "__TEXT,__qjs_cspc,regular,pure_instructions",
    ".text.qjs_linux_builtin_entry": "__TEXT,__qjs_bltn,regular,pure_instructions",
    ".text.qjs_linux_comparison_leaf": "__TEXT,__qjs_cmp,regular,pure_instructions",
    ".text.qjs_linux_bigint_release": "__TEXT,__qjs_big,regular,pure_instructions",
    ".text.qjs_linux_array_own": "__TEXT,__qjs_arow,regular,pure_instructions",
    ".text.qjs_linux_slow_selector": "__TEXT,__qjs_slws,regular,pure_instructions",
    ".text.qjs_linux_bridges": "__TEXT,__qjs_brdg,regular,pure_instructions",
    ".text.qjs_linux_entry": "__TEXT,__qjs_entr,regular,pure_instructions",
    ".text.qjs_cvm_fast": "__TEXT,__qjs_cvm,regular,pure_instructions",
    ".data.rel.ro.local.qjs_linux_dispatch": "__DATA_CONST,__const",
    ".data.rel.ro.local.qjs_linux_publish": "__DATA_CONST,__const",
    ".data.rel.ro.local.qjs_cvm_fast": "__DATA_CONST,__const",
    ".qjs_linux_slots_ro": "__TEXT,__const",
    ".rodata.qjs_linux_comparison": "__TEXT,__const",
    ".rodata.qjs_linux_add_local": "__TEXT,__const",
    ".rodata.qjs_cvm_fast": "__TEXT,__const",
    ".data.qjs_linux_comparison": "__DATA,__data",
    ".data.qjs_linux_global_arithmetic": "__DATA,__data",
}

DROP_SECTIONS = frozenset({".note.GNU-stack", ".note.gnu.property"})

LEAQ_RIP_RE = re.compile(r'(__asm__[^(]*\("lea[q]?\s+)([A-Za-z_][A-Za-z0-9_]*)(\(%%rip\))')
FAST_SLOW_OP_DEF_RE = re.compile(r"^\s*#\s*define\s+QJS_FAST_SLOW_OP_ATTR\b", re.M)
FAST_SLOW_OP_REWRITTEN_RE = re.compile(
    r"^\s*#\s*if\s+defined\(\s*__ELF__\s*\)\s*\|\|\s*defined\(\s*__APPLE__\s*\)\s*\n"
    r"\s*#\s*define\s+QJS_FAST_SLOW_OP_ATTR\b",
    re.M,
)


def map_c_section(name):
    return _common_map_c_section(name, pure_code_attrs=True, target_label="Mach-O")


def _rewrite_attr_block(match):
    return rewrite_attr_block(match, map_c_section, strip_tls_model=False)


def _rewrite_alias(match):
    typeof_sym, alias_name, target_sym = parse_alias_match(match)
    return (
        f'extern __typeof__({typeof_sym}) {alias_name} __attribute__((visibility("hidden")));\n'
        f'__asm__(".globl _{alias_name}\\n.private_extern _{alias_name}\\n'
        f'_{alias_name} = _{target_sym}\\n");'
    )


def adapt_c_text(
    text,
    *,
    is_foundation=False,
    is_arguments=False,
    require_fast_slow_op=False,
    inline_counts=None,
):
    text = ALIAS_DECL_RE.sub(_rewrite_alias, text)
    text = ATTR_BLOCK_RE.sub(_rewrite_attr_block, text)
    text = LEAQ_RIP_RE.sub(lambda m: f"{m.group(1)}_{m.group(2)}{m.group(3)}", text)
    text = FAST_SLOW_OP_GUARD_RE.sub(r"\1defined(__ELF__) || defined(__APPLE__)\2", text)
    text = text.replace(
        "defined(__linux__) && defined(__x86_64__)",
        "(defined(__linux__) || defined(__APPLE__)) && defined(__x86_64__)",
    )
    text = text.replace(
        "__atomic_load_n(&JS_FrameSlowDirectData.mode, __ATOMIC_RELAXED)",
        "atomic_load_explicit(&JS_FrameSlowDirectData.mode, memory_order_relaxed)",
    )
    text = text.replace("bigint_done:\n", "bigint_done:;\n")
    # Clang lowers (double)(uint64_t) on x86-64 using an SSE2 subpd/addsd bias
    # sequence whose 0-0 subtraction yields -0.0 under FE_DOWNWARD. Both
    # mantissa (<= 10^15 - 1) and scale (<= 10^15) fit in int64_t and lower to
    # exact single-instruction cvtsi2sdq across all IEEE-754 rounding modes.
    text = text.replace("result.d = (double)mantissa;", "result.d = (double)(int64_t)mantissa;")
    text = text.replace("result.d /= (double)scale;", "result.d /= (double)(int64_t)scale;")
    # Restore inlining of small hot internal static helpers that Apple Clang
    # leaves out-of-line due to noipa->noinline conversion or forward decls.
    text = apply_inline_rewrites(text, HOT_INLINE_REWRITES, inline_counts=inline_counts)
    if is_foundation:
        need_fast_slow_op = (
            require_fast_slow_op or "QJS_FAST_SLOW_OP_ATTR" in text or "fast-slow-ops.inc" in text
        )
        fast_defs = len(FAST_SLOW_OP_DEF_RE.findall(text))
        fast_rewritten = len(FAST_SLOW_OP_REWRITTEN_RE.findall(text))
        if need_fast_slow_op and (fast_defs != 1 or fast_rewritten != 1):
            raise ValueError(
                "Expected exactly one Apple-enabled QJS_FAST_SLOW_OP_ATTR definition in "
                f"foundation for Mach-O __qjs_opt (defined={fast_defs}, rewritten={fast_rewritten})"
            )
        # Expose js_function_apply and js_function_call with hidden linkage so
        # Mach-O symbol aliases (_qjs_linux_core_js_function_{apply,call}) resolve
        # to the exact same addresses without GCC __attribute__((alias(...))).
        text = expose_hidden_static_functions(
            text, ("js_function_apply", "js_function_call"), required=True
        )
        text = expose_hidden_static_functions(
            text, ("js_string_charCodeAt", "js_object_create", "js_reflect_apply"), required=False
        )
    if is_arguments:
        old = "static FRAME_CODE bool js_frame_arguments_push("
        if text.count(old) != 1:
            raise ValueError("Expected static definition for js_frame_arguments_push")
        text = text.replace(
            old,
            '__attribute__((used, noinline, visibility("hidden"))) FRAME_CODE bool js_frame_arguments_push(',
            1,
        )
    return text


def _patch_default_string_sort(text):
    start_marker = "typedef struct JSDefaultStringSortTask {"
    end_marker = "\nLINUX_ARRAY_CODE void JS_ArrayDefaultStringSortDispatch("
    s = text.find(start_marker)
    e = text.find(end_marker)
    if s < 0 or e < 0 or e <= s:
        raise ValueError("Expected default-string-sort block in quickjs-linux-arrays.h")
    return text[:s] + '#include "src/common/macho/default-string-sort.inc"\n\n' + text[e:]


def _patch_builtin_header(text):
    old_num_int = (
        "    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {\n"
        "        char buf[70];\n"
        "        int len = i64toa_radix(buf, JS_VALUE_GET_INT(val), 10);\n"
        "        *out = js_new_string8_len(ctx, buf, len);\n"
        "        return;\n"
        "    }"
    )
    if text.count(old_num_int) == 1:
        return text.replace(
            old_num_int,
            "    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {\n"
            "        *out = qjs_int_to_string_fast(ctx, JS_VALUE_GET_INT(val));\n"
            "        return;\n"
            "    }",
            1,
        )
    return text


def _patch_foundation(text):
    old_dtoa = (
        "if (likely(radix == 10 && n_digits == 0 && flags == JS_DTOA_FORMAT_FREE)) "
        "{ len = qjs_dtoa_fast_free10(static_buf, d); return js_new_string8_len(ctx, static_buf, len); }"
    )
    text = replace_exact(
        text,
        old_dtoa,
        old_dtoa
        + "\n    if (likely(radix == 10)) { len = qjs_dtoa_fast_fixed10(static_buf, d, n_digits, flags); "
        + "if (likely(len >= 0)) return js_new_string8_len(ctx, static_buf, len); }",
        "js_dtoa2 fast hook in quickjs-linux-foundation.c",
    )
    old_concat = (
        "    d = strv(q);\n"
        "    n = p->len << is_wide_char;\n"
        "    memcpy(d, strv(p), n);\n"
        "    d += n;\n"
        "    for (i = 0; i < argc; i++) {\n"
        "        p = JS_VALUE_GET_STRING(argv[i]);\n"
        "        n = p->len << is_wide_char;\n"
        "        memcpy(d, strv(p), n);\n"
        "        d += n;\n"
        "    }"
    )
    text = replace_exact(
        text,
        old_concat,
        '#include "src/common/macho/string-concat-fast.inc"',
        "js_string_concat copy loop in quickjs-linux-foundation.c",
    )
    old_free_str = (
        "        case JS_STRING_KIND_INDIRECT:\n"
        "            js_free_rt(rt, strv(str));\n"
        "            break;\n"
        "        }\n"
        "        js_free_rt(rt, str);"
    )
    return replace_exact(
        text,
        old_free_str,
        "        case JS_STRING_KIND_INDIRECT:\n"
        "            js_free_rt(rt, strv(str));\n"
        "            break;\n"
        "        }\n"
        '#include "src/common/macho/free-string-arena-fast.inc"',
        "js_free_string0 tail in quickjs-linux-foundation.c",
    )


OUTPUT_FILE_PATCHERS = {
    "quickjs-linux-arrays.h": _patch_default_string_sort,
    "quickjs-linux-builtin.h": _patch_builtin_header,
    "quickjs-linux-foundation.c": _patch_foundation,
}


def adapt_c_tree(source, output):
    """Adapt generated C/headers and transitively copy+adapt included ELF .inc files."""
    inc_root = output / "macos-inc"
    if inc_root.exists():
        shutil.rmtree(inc_root)
    inc_root.mkdir(parents=True, exist_ok=True)
    adapted_inc = {}
    adapted_inc_hashes = {}
    inline_counts = {}

    def adapt_included_rel(rel_path):
        if rel_path in adapted_inc:
            return adapted_inc[rel_path]
        src_path = source / rel_path
        if not src_path.is_file():
            return None
        raw = src_path.read_text(encoding="utf-8")
        # Reserve slot before recursing to avoid cycles
        adapted_inc[rel_path] = None
        if rel_path == "src/common/value/dtoa-fast.inc":
            transformed = (
                adapt_c_text(raw, inline_counts=inline_counts)
                + '\n#include "src/common/macho/dtoa-fixed10.inc"\n'
            )
        else:
            transformed = adapt_c_text(raw, inline_counts=inline_counts)
        transformed = _rewrite_includes(transformed, src_path.parent)
        if transformed == raw:
            return None
        out_rel = "macos-inc/" + rel_path
        adapted_inc[rel_path] = out_rel
        dest = output / out_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(transformed, encoding="utf-8")
        adapted_inc_hashes[out_rel] = sha(dest)
        return out_rel

    def _rewrite_includes(text, current_dir):
        return rewrite_includes(text, current_dir, source, adapt_included_rel)

    vm_json = output / "VM.json"
    require_fast_slow_op = bool(
        vm_json.is_file() and json.loads(vm_json.read_text(encoding="utf-8")).get("native_c_invoke")
    )
    adapted_files = {}
    for path in sorted(output.iterdir()):
        if not path.is_file() or path.suffix not in (".c", ".h"):
            continue
        raw = path.read_text(encoding="utf-8")
        is_foundation = path.name == "quickjs-linux-foundation.c"
        new_text = adapt_c_text(
            raw,
            is_foundation=is_foundation,
            is_arguments=(path.name == "quickjs-linux-arguments.h"),
            require_fast_slow_op=(is_foundation and require_fast_slow_op),
            inline_counts=inline_counts,
        )
        patcher = OUTPUT_FILE_PATCHERS.get(path.name)
        if patcher is not None:
            new_text = patcher(new_text)
        new_text = _rewrite_includes(new_text, None)
        if new_text != raw:
            path.write_text(new_text, encoding="utf-8")
        adapted_files[path.name] = sha(path)

    for key, _old_sig, _new_sig, expected in HOT_INLINE_REWRITES:
        actual = inline_counts.get(key, 0)
        if actual != expected:
            raise ValueError(
                f"Hot inline anchor count mismatch for {key}: expected {expected}, got {actual}"
            )

    # Also adapt src/x86/linux/integer-expression.c into generated output
    int_expr_src = source / "src/x86/linux/integer-expression.c"
    int_expr_dst = output / "quickjs-macos-integer-expression.c"
    int_expr_dst.write_text(
        adapt_c_text(int_expr_src.read_text(encoding="utf-8")), encoding="utf-8"
    )
    adapted_files[int_expr_dst.name] = sha(int_expr_dst)
    return (
        adapted_files,
        sorted(k for k, v in adapted_inc.items() if v is not None),
        dict(sorted(adapted_inc_hashes.items())),
    )


def _scan_asm_symbols(text):
    """Collect defined labels, global/hidden symbols, and referenced symbols in one .S file."""
    defined = set()
    extern_or_global = set()
    referenced = set()
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith(("/*", "*", "//", "#")):
            continue
        m = re.fullmatch(r"(\.?[A-Za-z_]\w*):", line)
        if m:
            defined.add(m.group(1))
            continue
        if line.startswith(".globl "):
            for sym in line[7:].split(","):
                s = sym.strip()
                if s:
                    extern_or_global.add(s)
            continue
        if line.startswith(".hidden "):
            for sym in line[8:].split(","):
                s = sym.strip()
                if s:
                    extern_or_global.add(s)
            continue
        if line.startswith(".quad "):
            for item in line[6:].split(","):
                tok = item.strip()
                if re.fullmatch(r"[A-Za-z_]\w*", tok):
                    referenced.add(tok)
            continue
        m = re.fullmatch(r"(?:call|jmp|j\w+)\s+([A-Za-z_]\w*)(?:@PLT)?", line)
        if m:
            referenced.add(m.group(1))
            continue
        for m in re.finditer(r"\[rip\s*\+\s*([A-Za-z_]\w*)(?:\s*\+\s*\d+)?\]", line):
            referenced.add(m.group(1))
    undefined = referenced - defined
    return defined, extern_or_global, undefined


def adapt_asm_files(output):
    """Translate generated ELF x86-64 Intel-syntax assembly files to Mach-O."""
    names = ("quickjs-linux-vm.S", "quickjs-linux-bridges.S", "quickjs-linux-entry.S")
    texts = {n: (output / n).read_text(encoding="utf-8") for n in names}

    # Gather every symbol that is global, hidden, or cross-TU referenced across the 3 files.
    prefixed = set()
    defined_per_file = {}
    for n, text in texts.items():
        defined, ext, undef = _scan_asm_symbols(text)
        defined_per_file[n] = defined
        prefixed |= ext | undef

    # Never prefix x86 registers or assembler keywords (defensive guard).
    registers = {
        "rax",
        "rbx",
        "rcx",
        "rdx",
        "rsi",
        "rdi",
        "rbp",
        "rsp",
        "r8",
        "r9",
        "r10",
        "r11",
        "r12",
        "r13",
        "r14",
        "r15",
        "eax",
        "ebx",
        "ecx",
        "edx",
        "esi",
        "edi",
        "ebp",
        "esp",
        "r8d",
        "r9d",
        "r10d",
        "r11d",
        "r12d",
        "r13d",
        "r14d",
        "r15d",
        "ax",
        "bx",
        "cx",
        "dx",
        "si",
        "di",
        "bp",
        "sp",
        "al",
        "bl",
        "cl",
        "dl",
        "sil",
        "dil",
        "bpl",
        "spl",
        "r8b",
        "r9b",
        "r10b",
        "r11b",
        "r12b",
        "r13b",
        "r14b",
        "r15b",
        "rip",
    }
    prefixed -= registers

    def collect_cfi_locals(text, defined):
        """Collect TU-local labels inside .cfi_startproc..endproc blocks.

        Mach-O splits linker atoms at every non-'L' label, which breaks
        DW_CFA_advance_loc expressions across internal labels inside a CFI
        procedure. Renaming those TU-local labels to 'L_<name>' keeps each
        procedure a single Mach-O atom with valid DWARF EH frame FDEs.
        """
        locals_in_cfi = set()
        in_cfi = False
        for raw in text.splitlines():
            line = raw.strip()
            if line.startswith(".cfi_startproc"):
                in_cfi = True
            elif line == ".cfi_endproc":
                in_cfi = False
            elif in_cfi:
                m = re.fullmatch(r"([A-Za-z_]\w*):", line)
                if m:
                    sym = m.group(1)
                    if sym not in prefixed and not sym.startswith("L"):
                        locals_in_cfi.add(sym)
        locals_in_cfi -= registers
        for sym in locals_in_cfi:
            renamed = "L_" + sym
            if renamed in defined or renamed in prefixed:
                raise ValueError(f"Mach-O local label rename collision: {sym} -> {renamed}")
        return locals_in_cfi

    result_hashes = {}
    for n, text in texts.items():
        defined = defined_per_file[n]
        cfi_locals = collect_cfi_locals(text, defined)
        rename_map = {s: "_" + s for s in prefixed}
        for s in cfi_locals:
            rename_map[s] = "L_" + s
        sym_pattern = (
            re.compile(
                r"\b(?:"
                + "|".join(map(re.escape, sorted(rename_map, key=len, reverse=True)))
                + r")\b"
            )
            if rename_map
            else None
        )

        def rewrite_syms(line, _pat=sym_pattern, _map=rename_map):
            if _pat is None:
                return line
            return _pat.sub(lambda m: _map[m.group(0)], line)

        out_lines = []
        skip_note = False
        for raw in text.splitlines():
            line = raw.strip()
            if not line:
                continue
            if line.startswith(("/*", "*", "//")):
                out_lines.append(line)
                continue
            if line.startswith(".section "):
                m = re.match(r"\.section\s+([^,\s]+)", line)
                if not m:
                    raise ValueError("Cannot parse ELF .section directive: " + line)
                sec_name = m.group(1)
                if sec_name in DROP_SECTIONS:
                    skip_note = True
                    continue
                skip_note = False
                if sec_name not in ASM_SECTION_MAP:
                    raise ValueError("Unmapped ELF ASM section for Mach-O: " + sec_name)
                out_lines.append(".section " + ASM_SECTION_MAP[sec_name])
                continue
            if skip_note:
                # Skip directives inside .note.gnu.property / .note.GNU-stack
                if line.startswith((".p2align", ".long", ".asciz", ".quad", ".byte", ".zero")):
                    continue
                skip_note = False
            if line.startswith((".type ", ".size ")):
                continue
            if line.startswith(".hidden "):
                for sym in line[8:].split(","):
                    s = sym.strip()
                    if s and s in defined:
                        out_lines.append(".private_extern _" + s)
                continue
            if line.startswith(".globl "):
                for sym in line[7:].split(","):
                    s = sym.strip()
                    if s:
                        out_lines.append(".globl _" + s)
                continue
            if line.startswith(".asciz "):
                out_lines.append(line)
                continue
            # Remove ELF @PLT suffix
            line = line.replace("@PLT", "")
            # Convert ELF .L local labels to Mach-O L local labels
            line = re.sub(r"(?<![A-Za-z0-9_])\.L([A-Za-z0-9_]+)", r"L\1", line)
            line = rewrite_syms(line)
            out_lines.append(line)
        rendered = "\n".join(out_lines) + "\n"
        # Sanity check: ensure no non-L label remains inside any CFI procedure
        in_cfi = False
        for check_line in out_lines:
            if check_line.startswith(".cfi_startproc"):
                in_cfi = True
            elif check_line == ".cfi_endproc":
                in_cfi = False
            elif in_cfi:
                m = re.fullmatch(r"([A-Za-z_]\w*):", check_line)
                if m and not m.group(1).startswith("L"):
                    raise ValueError(f"Non-local Mach-O label {m.group(1)!r} inside CFI in {n}")
        # Sanity check: ensure no ELF-only directives leaked into Mach-O output
        for forbidden in (
            "@progbits",
            "@function",
            "@object",
            "@PLT",
            "@note",
            ".size ",
            ".type ",
            ".hidden ",
        ):
            if forbidden in rendered:
                raise ValueError(f"ELF directive {forbidden!r} leaked into Mach-O {n}")
        (output / n).write_text(rendered, encoding="utf-8")
        result_hashes[n] = sha(output / n)
    return result_hashes, sorted(prefixed)


def adapt_all(source, output):
    source, output = Path(source).resolve(), Path(output).resolve()
    c_hashes, copied_incs, inc_hashes = adapt_c_tree(source, output)
    asm_hashes, prefixed_syms = adapt_asm_files(output)
    record = dict(
        schema=1,
        target="macos-x86_64-macho",
        c_files=c_hashes,
        adapted_includes=copied_incs,
        adapted_include_files=inc_hashes,
        asm_files=asm_hashes,
        prefixed_symbol_count=len(prefixed_syms),
    )
    (output / "MACOS-ADAPT.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(
        "MACOS MACH-O ADAPTED",
        len(c_hashes),
        "C/H files,",
        len(copied_incs),
        "includes,",
        len(asm_hashes),
        "ASM files",
    )
    return record
