#!/usr/bin/env python3
"""Verify Linux ELF SDK compatibility (manylinux glibc ceiling, musl purity, and -fPIC hygiene)."""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import subprocess
import sys

GLIBC_VER_RE = re.compile(r"\bGLIBC_(\d+(?:\.\d+)+)\b")
GLIBC_PRIVATE_RE = re.compile(r"\bGLIBC_PRIVATE\b")
INTERP_RE = re.compile(r"\[Requesting program interpreter:\s*([^\]]+)\]")
NEEDED_RE = re.compile(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]")
TEXTREL_TAG_RE = re.compile(r"\(TEXTREL\)")
FLAGS_LINE_RE = re.compile(r"\((?:FLAGS|FLAGS_1)\)\s+(.+)$")

FORBIDDEN_PIC_RELOC_RE = re.compile(
    r"\b(?:"
    r"R_X86_64_32|R_X86_64_32S|R_X86_64_TPOFF32|R_X86_64_TPOFF64|R_X86_64_GOTTPOFF"
    r"|R_AARCH64_ABS32|R_AARCH64_TLSLE_[A-Z0-9_]+|R_AARCH64_TLSIE_[A-Z0-9_]+"
    r")\b"
)


def parse_version_tuple(version: str) -> tuple[int, ...]:
    parts = [int(part) for part in version.strip().split(".")]
    while len(parts) < 3:
        parts.append(0)
    return tuple(parts)


def format_version_tuple(version: tuple[int, ...]) -> str:
    if len(version) == 3 and version[2] == 0:
        return f"{version[0]}.{version[1]}"
    return ".".join(str(p) for p in version)


def parse_glibc_versions(text: str) -> tuple[list[tuple[int, ...]], bool]:
    """Return sorted unique GLIBC version tuples and whether GLIBC_PRIVATE appeared."""
    versions = sorted({parse_version_tuple(m.group(1)) for m in GLIBC_VER_RE.finditer(text)})
    has_private = bool(GLIBC_PRIVATE_RE.search(text))
    return versions, has_private


def parse_elf_dynamic_and_interp(text: str) -> tuple[str | None, list[str], bool, bool]:
    """Parse interpreter, DT_NEEDED list, TEXTREL, and STATIC_TLS from `readelf -W -d -l`."""
    interp_match = INTERP_RE.search(text)
    interpreter = interp_match.group(1).strip() if interp_match else None
    needed = NEEDED_RE.findall(text)
    has_textrel = bool(TEXTREL_TAG_RE.search(text))
    has_static_tls = False
    for line in text.splitlines():
        flags_match = FLAGS_LINE_RE.search(line)
        if not flags_match:
            continue
        tokens = set(flags_match.group(1).split())
        if "TEXTREL" in tokens:
            has_textrel = True
        if "STATIC_TLS" in tokens:
            has_static_tls = True
    return interpreter, needed, has_textrel, has_static_tls


def find_forbidden_pic_relocs(readelf_r_output: str) -> list[tuple[str, str, str]]:
    """Return (member, section, reloc_line) entries for non-PIC or static-TLS relocations."""
    cur_file = "<object>"
    cur_section = ""
    bad: list[tuple[str, str, str]] = []
    for raw in readelf_r_output.splitlines():
        line = raw.strip()
        if line.startswith("File: "):
            cur_file = line[6:].strip()
            cur_section = ""
            continue
        if line.startswith("Relocation section '"):
            cur_section = line.split("'", 2)[1]
            continue
        if cur_section.startswith((".rela.debug_", ".rel.debug_")) or cur_section in (
            ".rela.eh_frame",
            ".rel.eh_frame",
        ):
            continue
        if FORBIDDEN_PIC_RELOC_RE.search(line):
            bad.append((cur_file, cur_section, line))
    return bad


def _run_readelf(readelf: str, args: list[str], target: Path) -> str:
    proc = subprocess.run(
        [readelf, "-W", *args, str(target)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"{readelf} {' '.join(args)} {target} failed: {proc.stderr.strip()}")
    return proc.stdout


def _find_sdk_archives(sdk_dir: Path) -> list[Path]:
    found: list[Path] = []
    for libdir in ("lib", "lib64"):
        d = sdk_dir / libdir
        if d.is_dir():
            found.extend(sorted(d.glob("libqjs*.a")))
    return found


def verify_sdk(
    *,
    sdk_dir: Path,
    libc: str,
    max_glibc: str | None,
    check_pic: bool,
    shared_so: Path | None,
    allow_no_cli: bool,
    readelf: str,
) -> list[str]:
    errors: list[str] = []
    max_glibc_tuple = parse_version_tuple(max_glibc) if max_glibc else None

    archives = _find_sdk_archives(sdk_dir)
    if not archives:
        errors.append(f"{sdk_dir}: no libqjs*.a archives found under lib/ or lib64/")

    cli_bins: list[Path] = []
    for name in ("qjs", "qjsc"):
        candidate = sdk_dir / "bin" / name
        if candidate.is_file():
            cli_bins.append(candidate)
    if not cli_bins and not allow_no_cli:
        errors.append(f"{sdk_dir}: expected bin/qjs or bin/qjsc (pass --allow-no-cli for lib-only)")

    def check_glibc_versions(label: str, text: str) -> None:
        versions, has_private = parse_glibc_versions(text)
        if has_private:
            errors.append(f"{label}: forbidden GLIBC_PRIVATE symbol dependency")
        if libc == "musl":
            if versions:
                shown = [format_version_tuple(v) for v in versions]
                errors.append(f"{label}: musl build must not reference GLIBC symbols ({shown})")
        elif max_glibc_tuple is not None:
            too_new = [v for v in versions if v > max_glibc_tuple]
            if too_new:
                shown = [format_version_tuple(v) for v in too_new]
                errors.append(
                    f"{label}: requires GLIBC {shown}, exceeding --max-glibc {max_glibc}"
                )
        max_seen = format_version_tuple(versions[-1]) if versions else "none"
        print(f"ELF_VER {label}: libc={libc} max_glibc={max_seen}")

    for bin_path in cli_bins:
        dyn_out = _run_readelf(readelf, ["-d", "-l"], bin_path)
        interp, needed, has_textrel, has_static_tls = parse_elf_dynamic_and_interp(dyn_out)
        print(
            f"ELF_BIN {bin_path.name}: interp={interp} needed={needed} "
            f"textrel={has_textrel} static_tls={has_static_tls}"
        )
        if has_textrel:
            errors.append(f"{bin_path}: forbidden TEXTREL")
        if libc == "musl":
            if not interp or "ld-musl-" not in interp:
                errors.append(f"{bin_path}: expected ld-musl-* interpreter, got {interp!r}")
            if not any("libc.musl-" in lib for lib in needed):
                errors.append(f"{bin_path}: expected libc.musl-* in DT_NEEDED, got {needed}")
            if any(lib.startswith(("libc.so.", "libm.so.")) for lib in needed):
                errors.append(f"{bin_path}: unexpected glibc DT_NEEDED in musl binary: {needed}")
        else:
            if interp and "ld-musl-" in interp:
                errors.append(f"{bin_path}: glibc SDK must not use musl interpreter {interp!r}")
            if not any(lib.startswith("libc.so.") for lib in needed):
                errors.append(f"{bin_path}: expected libc.so.* in DT_NEEDED, got {needed}")
            if any("libc.musl-" in lib for lib in needed):
                errors.append(f"{bin_path}: unexpected musl DT_NEEDED in glibc binary: {needed}")
        ver_out = _run_readelf(readelf, ["-V", "-s"], bin_path)
        check_glibc_versions(bin_path.name, ver_out)

    for archive in archives:
        sym_out = _run_readelf(readelf, ["-s"], archive)
        check_glibc_versions(archive.name, sym_out)
        if check_pic:
            rel_out = _run_readelf(readelf, ["-r"], archive)
            bad_relocs = find_forbidden_pic_relocs(rel_out)
            print(f"ELF_PIC {archive.name}: forbidden_relocs={len(bad_relocs)}")
            if bad_relocs:
                sample = "; ".join(f"{f}:{s} ({line})" for f, s, line in bad_relocs[:5])
                errors.append(
                    f"{archive}: {len(bad_relocs)} non-PIC/static-TLS relocations "
                    f"(sample: {sample})"
                )

    if shared_so is not None:
        if not shared_so.is_file():
            errors.append(f"{shared_so}: shared consumer .so not found")
        else:
            so_dyn = _run_readelf(readelf, ["-d", "-l"], shared_so)
            _interp, needed, has_textrel, has_static_tls = parse_elf_dynamic_and_interp(so_dyn)
            print(
                f"ELF_SO {shared_so.name}: needed={needed} "
                f"textrel={has_textrel} static_tls={has_static_tls}"
            )
            if has_textrel:
                errors.append(f"{shared_so}: forbidden TEXTREL in shared library")
            if has_static_tls:
                errors.append(f"{shared_so}: forbidden DF_STATIC_TLS in shared library")
            so_ver = _run_readelf(readelf, ["-V", "-s"], shared_so)
            check_glibc_versions(shared_so.name, so_ver)

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True, help="Installed SDK prefix directory")
    parser.add_argument(
        "--libc",
        choices=("glibc", "musl"),
        required=True,
        help="Expected C library ABI for this Linux SDK",
    )
    parser.add_argument(
        "--max-glibc",
        default=None,
        help="Maximum allowed GLIBC symbol version (e.g. 2.28 for manylinux_2_28)",
    )
    parser.add_argument(
        "--check-pic",
        action="store_true",
        help="Fail if any static archive object contains non-PIC or static-TLS relocations",
    )
    parser.add_argument(
        "--shared-so",
        type=Path,
        default=None,
        help="Optional linked consumer .so to verify zero TEXTREL and zero STATIC_TLS",
    )
    parser.add_argument(
        "--allow-no-cli",
        action="store_true",
        help="Allow lib-only SDKs without bin/qjs or bin/qjsc",
    )
    parser.add_argument("--readelf", default="readelf", help="Path to readelf executable")
    args = parser.parse_args(argv)

    if args.libc == "musl" and args.max_glibc is not None:
        parser.error("--max-glibc is only valid with --libc glibc")

    try:
        errors = verify_sdk(
            sdk_dir=args.sdk,
            libc=args.libc,
            max_glibc=args.max_glibc,
            check_pic=args.check_pic,
            shared_so=args.shared_so,
            allow_no_cli=args.allow_no_cli,
            readelf=args.readelf,
        )
    except RuntimeError as exc:
        print(f"ELF_SDK_ERROR: {exc}", file=sys.stderr)
        return 1

    if errors:
        for err in errors:
            print(f"ELF_SDK_ERROR: {err}", file=sys.stderr)
        return 1
    print(f"ELF_SDK_OK sdk={args.sdk} libc={args.libc}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
