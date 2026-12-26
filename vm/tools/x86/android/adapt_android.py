"""Deterministic GCC/ELF -> Android NDK Clang/Bionic PIC ELF64 adapter for x86-64 SysV sources.

Keeps Linux x86-64 source owners byte-identical while adapting generated C/H/inc and ASM
translation units for Android NDK Clang + LLD + Bionic shared-library (-fPIC) rules:
  - Rewrites GCC-only `noipa` attributes to Clang `noinline` while preserving ELF64 sections
  - Strips any `tls_model("local-exec"/"initial-exec")` attributes so NDK Clang `-fPIC`
    selects PIC-safe Bionic TLS (emutls on API 21-28, TLSLD/TLSGD on API 29+)
  - Applies Clang C11 atomic, label-before-brace, FE_DOWNWARD int64->double conversion,
    and hot small static helper `always_inline` rewrites
  - Audits generated `.S` and x86/common JIT emitter sources to guarantee zero `%fs:`/`%gs:`
    segment TLS accesses and zero `@TPOFF`/`@GOTTPOFF` static-TLS assembly relocations
"""

from __future__ import annotations

import json
from pathlib import Path
import re
import shutil
import sys

_TOOLS_DIR = str(Path(__file__).resolve().parents[2])
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from common.macho.c_adapt import (
    ATTR_BLOCK_RE,
    COMMON_HOT_INLINE_REWRITES,
    apply_inline_rewrites,
    rewrite_attr_block,
    rewrite_includes,
    sha,
)

HOT_INLINE_REWRITES = COMMON_HOT_INLINE_REWRITES

FORBIDDEN_ASM_TLS_RE = re.compile(
    r"(?:%[fg]s\s*:|\b[fg]s\s*:\s*\[|@(?:TPOFF|GOTTPOFF|TLSLE)\b)",
    re.I,
)


def _keep_elf_section(name: str) -> str:
    return name


def _rewrite_attr_block(match: re.Match[str]) -> str:
    return rewrite_attr_block(match, _keep_elf_section, strip_tls_model=True)


def adapt_c_text(
    text: str,
    *,
    inline_counts: dict[str, int] | None = None,
) -> str:
    text = ATTR_BLOCK_RE.sub(_rewrite_attr_block, text)
    text = text.replace(
        "defined(__linux__) && defined(__x86_64__)",
        "(defined(__linux__) || defined(__ANDROID__)) && defined(__x86_64__)",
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
    text = apply_inline_rewrites(text, HOT_INLINE_REWRITES, inline_counts=inline_counts)
    return text


def adapt_c_tree(source: Path, output: Path) -> tuple[dict[str, str], list[str], dict[str, str]]:
    """Adapt generated C/headers and transitively copy+adapt included ELF .inc files."""
    inc_root = output / "android-inc"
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
        transformed = _rewrite_includes(transformed, src_path.parent)
        if transformed == raw:
            return None
        out_rel = "android-inc/" + rel_path
        adapted_inc[rel_path] = out_rel
        dest = output / out_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(transformed, encoding="utf-8")
        adapted_inc_hashes[out_rel] = sha(dest)
        return out_rel

    def _rewrite_includes(text: str, current_dir: Path | None) -> str:
        return rewrite_includes(text, current_dir, source, adapt_included_rel)

    adapted_files: dict[str, str] = {}
    for path in sorted(output.iterdir()):
        if not path.is_file() or path.suffix not in (".c", ".h"):
            continue
        raw = path.read_text(encoding="utf-8")
        new_text = adapt_c_text(raw, inline_counts=inline_counts)
        new_text = _rewrite_includes(new_text, None)
        if new_text != raw:
            path.write_text(new_text, encoding="utf-8")
        adapted_files[path.name] = sha(path)

    for key, _old_sig, _new_sig, expected in HOT_INLINE_REWRITES:
        actual = inline_counts.get(key, 0)
        if actual != expected:
            raise ValueError(
                f"Android x86-64 hot inline anchor count mismatch for {key}: "
                f"expected {expected}, got {actual}"
            )

    int_expr_src = source / "src/x86/linux/integer-expression.c"
    int_expr_dst = output / "quickjs-android-integer-expression.c"
    int_expr_dst.write_text(
        adapt_c_text(int_expr_src.read_text(encoding="utf-8")), encoding="utf-8"
    )
    adapted_files[int_expr_dst.name] = sha(int_expr_dst)
    return (
        adapted_files,
        sorted(k for k, v in adapted_inc.items() if v is not None),
        dict(sorted(adapted_inc_hashes.items())),
    )


def verify_asm_and_jit_pic_clean(source: Path, output: Path) -> tuple[dict[str, str], list[str]]:
    """Verify generated ELF64 .S files and x86-64 JIT headers contain zero static-TLS or segment-TLS sequences."""
    asm_names = ("quickjs-linux-vm.S", "quickjs-linux-bridges.S", "quickjs-linux-entry.S")
    asm_hashes: dict[str, str] = {}
    for name in asm_names:
        asm_path = output / name
        text = asm_path.read_text(encoding="utf-8")
        for lineno, line in enumerate(text.splitlines(), 1):
            stripped = line.split("//", 1)[0].split("#", 1)[0]
            if FORBIDDEN_ASM_TLS_RE.search(stripped):
                raise ValueError(
                    f"Forbidden static/segment TLS reference in Android x86-64 {name}:{lineno}: {line.strip()}"
                )
        asm_hashes[name] = sha(asm_path)

    jit_verified: list[str] = []
    for jit_dir in (source / "src/x86/common/jit", source / "src/common/jit"):
        if not jit_dir.is_dir():
            continue
        for path in sorted(jit_dir.iterdir()):
            if not path.is_file() or path.suffix not in (".h", ".inc", ".c"):
                continue
            rel = path.relative_to(source).as_posix()
            text = path.read_text(encoding="utf-8")
            if re.search(r'tls_model\("(?:local-exec|initial-exec)"\)', text):
                raise ValueError(f"Forbidden static tls_model in JIT source {rel}")
            jit_verified.append(rel)
    return asm_hashes, jit_verified


def adapt_all(source: Path, output: Path) -> dict[str, object]:
    source, output = Path(source).resolve(), Path(output).resolve()
    c_hashes, copied_incs, inc_hashes = adapt_c_tree(source, output)
    asm_hashes, jit_verified = verify_asm_and_jit_pic_clean(source, output)
    record: dict[str, object] = dict(
        schema=1,
        backend="ANDROID_X86_64",
        abi="x86_64",
        target="android-x86_64-elf",
        tls_model="bionic-pic-safe-compiler-managed",
        c_files=c_hashes,
        adapted_includes=copied_incs,
        adapted_include_files=inc_hashes,
        asm_files=asm_hashes,
        pic_verified_jit_files=jit_verified,
        vm_receipt_sha256=sha(output / "VM.json"),
    )
    (output / "ANDROID-ADAPT.json").write_text(
        json.dumps(record, indent=2) + "\n", encoding="utf-8"
    )
    print(
        "ANDROID_X86_64_ADAPTED",
        len(c_hashes),
        "C/H files,",
        len(copied_incs),
        "includes,",
        len(asm_hashes),
        "ASM files,",
        len(jit_verified),
        "JIT files verified",
    )
    return record
