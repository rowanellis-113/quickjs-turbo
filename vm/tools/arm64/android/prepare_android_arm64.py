"""Prepare Android ARM64 (arm64-v8a, NDK Clang + Bionic ELF64) native VM inputs.

Runs the single-source AArch64 VM generator (tools/arm64/vm/prepare_vm.py)
using the actual Android NDK Clang target compiler, then adapts the generated
ELF64 assembly and C/header units for Android Bionic PIC/TLS compliance:
  - Eliminates all local-exec (:tprel_*) ELF TLS relocations in the VM by
    caching qjs_android_arm64_get_fast_vm_tls() once per activation at [x29, #112]
  - Strips GCC-only tls_model("local-exec"/"initial-exec") and noipa attributes
  - Verifies zero x18/w18 platform-register usage across generated & standalone ASM
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from arm64.android.tls_layout import TLS_IC_OFFSETS, render_tls_header, render_tls_source
from common.macho.c_adapt import (
    COMMON_HOT_INLINE_REWRITES,
    apply_inline_rewrites,
    rewrite_includes,
)

STANDALONE_ASM_SOURCES = (
    "asm/arm64/linux/comparison-identity.S",
    "asm/arm64/linux/array-own.S",
    "asm/arm64/linux/forwarding-probe.S",
    "asm/arm64/linux/forwarding-owned.S",
    "asm/arm64/linux/forwarding-prepared.S",
    "asm/arm64/linux/bigint-release.S",
)

STANDALONE_C_SOURCES = (
    ("src/arm64/linux/interpreter-policy.c", "android-arm64-interpreter-policy.c"),
    ("src/arm64/linux/scalar-policy.c", "android-arm64-scalar-policy.c"),
)

TBSS_BLOCK_RE = re.compile(
    r"#ifndef QJS_AARCH64_VM_INSTRUMENT\n"
    r'\.section \.tbss\.qjs_aarch64_fast_vm,"awT",%nobits\n'
    r".*?"
    r"#endif\n",
    re.S,
)

TLS_IC_ACCESS_RE = re.compile(
    r"    mrs (x\d+), tpidr_el0\n"
    r"    add \1, \1, :tprel_hi12:(\.Lfast_(?:leaf|arr_proto|ta_len|num_method|str_method)_ic)\n"
    r"    add \1, \1, :tprel_lo12_nc:\2\n"
)

TLS_MODEL_IN_ATTR_RE = re.compile(
    r',\s*tls_model\("(?:local-exec|initial-exec)"\)'
    r'|tls_model\("(?:local-exec|initial-exec)"\)\s*,\s*'
    r'|__attribute__\(\(\s*tls_model\("(?:local-exec|initial-exec)"\)\s*\)\)'
)

NOIPA_RE = re.compile(r"\bnoipa\b")
X18_OPERAND_RE = re.compile(r"\b[xw]18\b")
A64_X18_ENUM_RE = re.compile(r"\bA64_X18\b")
C_STR_LITERAL_RE = re.compile(r'"(?:\\.|[^"\\])*"')


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def put(path: Path, text: str) -> None:
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        with path.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)


def _strip_asm_comments(line: str) -> str:
    idx = line.find("//")
    return line[:idx] if idx >= 0 else line


def verify_no_x18(text: str, label: str) -> None:
    in_block = False
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw
        if in_block:
            end = line.find("*/")
            if end < 0:
                continue
            line = line[end + 2 :]
            in_block = False
        while "/*" in line:
            start = line.find("/*")
            end = line.find("*/", start + 2)
            if end < 0:
                line = line[:start]
                in_block = True
                break
            line = line[:start] + line[end + 2 :]
        code = _strip_asm_comments(line)
        if X18_OPERAND_RE.search(code):
            raise ValueError(
                f"Reserved Android platform register x18/w18 in {label}:{lineno}: {raw}"
            )


def verify_jit_no_x18(source: Path) -> list[str]:
    """Verify Android ARM64 TJIT/Tier-2/RJIT sources reserve A64_X18 and never emit x18/w18."""
    jit_dir = source / "src/arm64/common/jit"
    if not jit_dir.is_dir():
        return []
    verified: list[str] = []
    for path in sorted(jit_dir.iterdir()):
        if not path.is_file() or path.suffix not in {".h", ".inc", ".c"}:
            continue
        rel = path.relative_to(source).as_posix()
        text = path.read_text(encoding="utf-8")
        if path.name == "tjit_abi_aarch64.h":
            if "(1u << A64_X18)" not in text or "A64_TJIT_FORBIDDEN_GPR_MASK" not in text:
                raise ValueError(f"Missing A64_X18 in A64_TJIT_FORBIDDEN_GPR_MASK inside {rel}")
        in_block = False
        for lineno, raw in enumerate(text.splitlines(), 1):
            line = raw
            if in_block:
                end = line.find("*/")
                if end < 0:
                    continue
                line = line[end + 2 :]
                in_block = False
            while "/*" in line:
                start = line.find("/*")
                end = line.find("*/", start + 2)
                if end < 0:
                    line = line[:start]
                    in_block = True
                    break
                line = line[:start] + line[end + 2 :]
            code = C_STR_LITERAL_RE.sub('""', _strip_asm_comments(line))
            if X18_OPERAND_RE.search(code):
                raise ValueError(
                    f"Reserved Android platform register x18/w18 in {rel}:{lineno}: {raw}"
                )
            if path.name != "tjit_abi_aarch64.h" and A64_X18_ENUM_RE.search(code):
                raise ValueError(f"Forbidden A64_X18 register emission in {rel}:{lineno}: {raw}")
        verified.append(rel)
    return verified


def adapt_vm_asm(text: str) -> tuple[str, dict[str, int]]:
    old_save = "#define ARM_VM_SAVE_BYTES (ARM_VM_POLICY_OFF+16)\n"
    if text.count(old_save) != 1:
        raise ValueError("Expected unique ARM_VM_SAVE_BYTES macro in ARM64 VM")
    text = text.replace(old_save, "#define ARM_VM_SAVE_BYTES (ARM_VM_POLICY_OFF+32)\n", 1)

    anchor = ".Lpublication_selected:\n"
    if text.count(anchor) != 1:
        raise ValueError("Expected unique .Lpublication_selected anchor in ARM64 VM")
    tls_init = (
        ".Lpublication_selected:\n"
        "#ifndef QJS_AARCH64_VM_INSTRUMENT\n"
        "    bl qjs_android_arm64_get_fast_vm_tls\n"
        "    str x0, [x29, #112]\n"
        "#endif\n"
    )
    text = text.replace(anchor, tls_init, 1)

    text, n_tbss = TBSS_BLOCK_RE.subn("", text)
    if n_tbss != 1:
        raise ValueError(f"Expected exactly 1 .tbss.qjs_aarch64_fast_vm block, found {n_tbss}")

    tls_counts = {sym: 0 for sym in TLS_IC_OFFSETS}

    def repl_tls(match: re.Match[str]) -> str:
        reg, sym = match.group(1), match.group(2)
        tls_counts[sym] += 1
        off = TLS_IC_OFFSETS[sym]
        if off == 0:
            return f"    ldr {reg}, [x29, #112]\n"
        return f"    ldr {reg}, [x29, #112]\n    add {reg}, {reg}, #{off}\n"

    text = TLS_IC_ACCESS_RE.sub(repl_tls, text)
    for sym, cnt in tls_counts.items():
        if cnt < 1:
            raise ValueError(f"Expected >=1 fast-VM TLS IC access site for {sym}, got {cnt}")
    if ":tprel_hi12:.Lfast_" in text or ":tprel_lo12_nc:.Lfast_" in text:
        raise ValueError("Residual local-exec ELF .Lfast_* TLS relocation in Android ARM64 VM")

    verify_no_x18(text, "interpreter-aarch64-number-dataflow.S")
    return text, tls_counts


def _replace_exact(text: str, old: str, new: str, label: str) -> str:
    cnt = text.count(old)
    if cnt != 1:
        raise ValueError(f"Expected 1 occurrence for {label}, found {cnt}")
    return text.replace(old, new, 1)


def _patch_android_regexp_header(text: str) -> str:
    text = _replace_exact(
        text,
        "typedef struct js_linux_regexp_empty_proto_cache {",
        "typedef struct __attribute__((__may_alias__)) js_linux_regexp_empty_proto_cache {",
        "android js_linux_regexp_empty_proto_cache may_alias",
    )
    return _replace_exact(
        text,
        "#if !defined(QJS_UNIFIED_TLS_HEADER) && defined(QJS_FAST_TLS_VAR)\n"
        "QJS_FAST_TLS_VAR(js_linux_regexp_empty_proto_cache_t, js_linux_regexp_empty_cache, 192)\n"
        "#else\n"
        "QJS_UNIFIED_OR_FAST_TLS_VAR(js_linux_regexp_empty_proto_cache_t, js_linux_regexp_empty_cache, 192,\n"
        '                            REGEXP_EMPTY_CACHE, "unified TLS regexp_empty_cache layout")\n'
        "#endif",
        '#include "android-arm64-tls-ic.h"\n'
        "QJS_ANDROID_TLS_ASSERT_SLOT(js_linux_regexp_empty_proto_cache_t, 1,\n"
        "                            QJS_ANDROID_TLS_SIZE_LINUX_RE_EMPTY_CACHE,\n"
        "                            QJS_ANDROID_TLS_ALIGN_LINUX_RE_EMPTY_CACHE,\n"
        '                            "Android ARM64 linux_re_empty_cache layout");\n'
        "static inline js_linux_regexp_empty_proto_cache_t *js_linux_regexp_empty_cache_tls_ptr(void)\n"
        "{\n"
        "    return QJS_ANDROID_TLS_GLOBAL_PTR(QJS_ANDROID_TLS_OFF_LINUX_RE_EMPTY_CACHE,\n"
        "                                      js_linux_regexp_empty_proto_cache_t);\n"
        "}",
        "android quickjs-linux-regexp.h unified TLS",
    )


def _patch_android_literals_header(text: str) -> str:
    text = '#include "android-arm64-tls-ic.h"\n' + text
    for old_s, new_s, label in (
        (
            "typedef struct FastGetFieldCache {",
            "typedef struct __attribute__((__may_alias__)) FastGetFieldCache {",
            "android FastGetFieldCache may_alias",
        ),
        (
            "static _Thread_local FastGetFieldCache fg_cache[32];",
            "QJS_ANDROID_TLS_ASSERT_SLOT(FastGetFieldCache, 32, QJS_ANDROID_TLS_SIZE_FG_CACHE,\n"
            '                            QJS_ANDROID_TLS_ALIGN_FG_CACHE, "Android ARM64 fg_cache layout");',
            "android fg_cache decl",
        ),
        (
            "FastGetFieldCache *e = &fg_cache[slot];",
            "FastGetFieldCache *e = &QJS_ANDROID_TLS_GLOBAL_PTR(QJS_ANDROID_TLS_OFF_FG_CACHE, FastGetFieldCache)[slot];",
            "android fg_cache use",
        ),
        (
            "typedef struct {\n    JSContext *ctx;\n    uint64_t epoch;\n    JSFunctionBytecode *b;",
            "typedef struct __attribute__((__may_alias__)) {\n    JSContext *ctx;\n    uint64_t epoch;\n    JSFunctionBytecode *b;",
            "android CLCacheEntry may_alias",
        ),
        (
            "static _Thread_local CLCacheEntry cl_cache[64];",
            "QJS_ANDROID_TLS_ASSERT_SLOT(CLCacheEntry, 64, QJS_ANDROID_TLS_SIZE_CL_CACHE,\n"
            '                            QJS_ANDROID_TLS_ALIGN_CL_CACHE, "Android ARM64 cl_cache layout");',
            "android cl_cache decl",
        ),
        (
            "CLCacheEntry *e = &cl_cache[((uintptr_t)b >> 4) & 63u];",
            "CLCacheEntry *e = &QJS_ANDROID_TLS_GLOBAL_PTR(QJS_ANDROID_TLS_OFF_CL_CACHE, CLCacheEntry)[((uintptr_t)b >> 4) & 63u];",
            "android cl_cache use",
        ),
    ):
        text = _replace_exact(text, old_s, new_s, label)
    return text


def adapt_c_text(text: str, inline_counts: dict[str, int] | None = None) -> str:
    text = TLS_MODEL_IN_ATTR_RE.sub("", text)
    text = NOIPA_RE.sub("noinline", text)
    text = text.replace(
        '#include "interpreter-policy.h"',
        '#include "src/arm64/linux/interpreter-policy.h"',
    )
    text = text.replace(
        "__atomic_load_n(&JS_FrameSlowDirectData.mode, __ATOMIC_RELAXED)",
        "atomic_load_explicit(&JS_FrameSlowDirectData.mode, memory_order_relaxed)",
    )
    text = apply_inline_rewrites(text, COMMON_HOT_INLINE_REWRITES, inline_counts=inline_counts)
    return text


def _extract_compiler_argv0(entry: dict[str, object]) -> str:
    """Extract compiler executable path from a compile_commands.json entry."""
    arguments = entry.get("arguments")
    if isinstance(arguments, list) and arguments:
        first = arguments[0]
        if isinstance(first, str) and first.strip():
            return first.strip()
    cmd_str = entry.get("command", "")
    if not isinstance(cmd_str, str) or not cmd_str.strip():
        return ""
    try:
        tokens = shlex.split(cmd_str, posix=(os.name != "nt"))
    except ValueError:
        tokens = cmd_str.split()
    if not tokens:
        return ""
    first = tokens[0]
    if len(first) >= 2 and first[0] == first[-1] and first[0] in ('"', "'"):
        first = first[1:-1]
    return first


def find_ndk_objdump(compiler: Path | None, build: Path) -> Path | None:
    """Locate NDK llvm-objdump (supporting both POSIX and Windows .exe toolchains)."""
    names = (
        ("llvm-objdump.exe", "llvm-objdump")
        if os.name == "nt"
        else ("llvm-objdump", "llvm-objdump.exe")
    )

    def probe_dir(directory: Path) -> Path | None:
        for name in names:
            cand = directory / name
            if cand.is_file():
                return cand
        return None

    if compiler is not None:
        found = probe_dir(compiler.resolve().parent)
        if found is not None:
            return found

    for base in (build, *build.parents):
        compile_cmds = base / "compile_commands.json"
        if not compile_cmds.is_file():
            continue
        for entry in json.loads(compile_cmds.read_text(encoding="utf-8")):
            if not isinstance(entry, dict):
                continue
            first = _extract_compiler_argv0(entry)
            if first:
                found = probe_dir(Path(first).parent)
                if found is not None:
                    return found
    return None


def prepare_objdump_shim(
    ndk_objdump: Path, shim_dir: Path, *, is_windows: bool | None = None
) -> Path:
    """Create aarch64-linux-gnu-objdump and objdump shims pointing at NDK llvm-objdump."""
    use_win = (os.name == "nt") if is_windows is None else is_windows
    shim_dir.mkdir(parents=True, exist_ok=True)
    if use_win:
        for alias in ("aarch64-linux-gnu-objdump.cmd", "objdump.cmd"):
            (shim_dir / alias).write_text(
                f'@echo off\r\n"{ndk_objdump}" %*\r\n',
                encoding="utf-8",
            )
    else:
        for alias in ("aarch64-linux-gnu-objdump", "objdump"):
            (shim_dir / alias).symlink_to(ndk_objdump)
    return shim_dir


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--compiler", type=Path, help="Optional NDK C compiler path for llvm-objdump")
    args = ap.parse_args()

    source, build, out = (p.resolve() for p in (args.source, args.build, args.output))
    out.mkdir(parents=True, exist_ok=True)

    prepare_vm = source / "tools/arm64/vm/prepare_vm.py"
    env = os.environ.copy()
    shim_dir: Path | None = None
    # Provide NDK llvm-objdump as aarch64-linux-gnu-objdump so upstream c_return.py
    # stays byte-identical while working on hosts without GNU binutils (including add_subdirectory
    # and Windows NDK hosts with llvm-objdump.exe).
    ndk_objdump = find_ndk_objdump(args.compiler, build)
    if ndk_objdump is not None:
        shim_dir = Path(tempfile.mkdtemp(prefix="qjs-ndk-objdump-"))
        prepare_objdump_shim(ndk_objdump, shim_dir)
        env["PATH"] = str(shim_dir) + os.pathsep + env.get("PATH", "")
    try:
        subprocess.run(
            [
                sys.executable,
                "-B",
                str(prepare_vm),
                "--source",
                str(source),
                "--build",
                str(build),
                "--output",
                str(out),
                "--number-dataflow",
                "--linear-return",
                "--fast-vm",
            ],
            env=env,
            check=True,
        )
    finally:
        if shim_dir is not None:
            shutil.rmtree(shim_dir, ignore_errors=True)

    # 1. Emit PIC-safe 64B-aligned Android ARM64 fast-VM TLS IC owner.
    tls_h = out / "android-arm64-tls-ic.h"
    tls_c = out / "android-arm64-tls-ic.c"
    put(tls_h, render_tls_header())
    put(tls_c, render_tls_source())

    # 2. Adapt generated VM assembly for Android PIC/Bionic TLS & validate x18-free ASM.
    vm_asm = out / "interpreter-aarch64-number-dataflow.S"
    adapted_asm, tls_counts = adapt_vm_asm(vm_asm.read_text(encoding="utf-8"))
    put(vm_asm, adapted_asm)
    for rel in STANDALONE_ASM_SOURCES:
        verify_no_x18((source / rel).read_text(encoding="utf-8"), rel)
    verified_jit_files = verify_jit_no_x18(source)

    # 3. Copy & adapt standalone Linux ARM64 policy C units so Linux source owners stay untouched.
    adapted_c_files: dict[str, str] = {
        "android-arm64-tls-ic.c": sha(tls_c),
    }
    for src_rel, dst_name in STANDALONE_C_SOURCES:
        dst_path = out / dst_name
        put(dst_path, adapt_c_text((source / src_rel).read_text(encoding="utf-8")))
        adapted_c_files[dst_name] = sha(dst_path)

    # 4. Adapt all generated C/header/inc files in output for Clang (noipa -> noinline, strip local-exec TLS)
    #    and transitively adapt included .inc files (apply COMMON_HOT_INLINE_REWRITES & noipa->noinline).
    inc_root = out / "android-inc"
    if inc_root.exists():
        shutil.rmtree(inc_root)
    inc_root.mkdir(parents=True, exist_ok=True)
    adapted_inc: dict[str, str | None] = {}
    adapted_inc_hashes: dict[str, str] = {}
    inline_counts: dict[str, int] = {}

    def adapt_included_rel(rel_path: str) -> str | None:
        if rel_path in adapted_inc:
            return adapted_inc[rel_path]
        src_path = source / rel_path
        if not src_path.is_file():
            return None
        raw = src_path.read_text(encoding="utf-8")
        adapted_inc[rel_path] = None
        transformed = adapt_c_text(raw, inline_counts=inline_counts)
        transformed = rewrite_includes(transformed, src_path.parent, source, adapt_included_rel)
        if transformed == raw:
            return None
        out_rel = "android-inc/" + rel_path
        adapted_inc[rel_path] = out_rel
        dest = out / out_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        put(dest, transformed)
        adapted_inc_hashes[out_rel] = sha(dest)
        return out_rel

    android_patchers = {
        "quickjs-linux-regexp.h": _patch_android_regexp_header,
        "quickjs-linux-literals.h": _patch_android_literals_header,
    }
    adapted_generated = []
    for path in sorted(out.iterdir()):
        if not path.is_file() or path.suffix not in {".c", ".h", ".inc"}:
            continue
        if path.name in adapted_c_files or path.name == "android-arm64-tls-ic.h":
            continue
        raw = path.read_text(encoding="utf-8")
        fixed = adapt_c_text(raw, inline_counts=inline_counts)
        patcher = android_patchers.get(path.name)
        if patcher is not None:
            fixed = patcher(fixed)
        fixed = rewrite_includes(fixed, None, source, adapt_included_rel)
        if fixed != raw:
            put(path, fixed)
            adapted_generated.append(path.name)

    receipt = {
        "schema": 1,
        "backend": "ANDROID_ARM64",
        "abi": "arm64-v8a",
        "tls_model": "bionic-pic-safe-cached-slot-x29-112",
        "tls_ic_sites": tls_counts,
        "x18_verified_files": [vm_asm.name, *STANDALONE_ASM_SOURCES],
        "x18_verified_jit_files": verified_jit_files,
        "vm_asm_sha256": sha(vm_asm),
        "tls_header_sha256": sha(tls_h),
        "adapted_c_files": adapted_c_files,
        "adapted_generated_files": adapted_generated,
        "adapted_inc_files": adapted_inc_hashes,
        "vm_receipt_sha256": sha(out / "VM.json"),
    }
    put(out / "ANDROID-ADAPT.json", json.dumps(receipt, indent=2) + "\n")
    print(
        f"ANDROID_ARM64_ADAPTED tls_sites={sum(tls_counts.values())} "
        f"adapted_gen={len(adapted_generated)} adapted_inc={len(adapted_inc_hashes)} x18_clean=True"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
