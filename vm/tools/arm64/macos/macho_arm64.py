"""ARM64 Mach-O parser wrapper and transparent probe section view."""

import re

from common.macho.macho64 import (
    LC_SEGMENT_64,
    LC_SYMTAB,
    MH_ALLOW_STACK_EXECUTION,
    MH_DYLIB,
    MH_EXECUTE,
    MH_MAGIC_64,
    MH_OBJECT,
    MH_PIE,
    N_EXT,
    N_PEXT,
    N_SECT,
    N_STAB,
    N_TYPE,
    S_ATTR_PURE_INSTRUCTIONS,
    VM_PROT_EXECUTE,
    VM_PROT_READ,
    VM_PROT_WRITE,
    MachO64 as _CommonMachO64,
)

CPU_TYPE_ARM64 = 0x0100000C
ARM64_RELOC_BRANCH26 = 2


class MachOArm64(_CommonMachO64):
    """Read-only 64-bit little-endian ARM64 Mach-O view."""

    def __init__(self, data, *, expected_cputype=CPU_TYPE_ARM64):
        super().__init__(data, expected_cputype=expected_cputype)
        # CPU_SUBTYPE_ARM64_ALL and CPU_SUBTYPE_ARM64_V8 use the ordinary ABI.
        if (self.cpusubtype & 0x00FFFFFF) not in (0, 1):
            raise ValueError(f"Unsupported Mach-O ARM64 CPU subtype: {self.cpusubtype:#x}")

    @classmethod
    def read(cls, path, *, expected_cputype=CPU_TYPE_ARM64):
        return cls(open(path, "rb").read(), expected_cputype=expected_cputype)


PROBE_SECTION_MAP = {
    ".qjs.vm.core": ("__TEXT", "__qjs_core"),
    ".qjs.vm.owned": ("__TEXT", "__qjs_own"),
    ".qjs.arm.creturn": ("__TEXT", "__qjs_cret"),
    ".qjs.arm.scalar_atom": ("__TEXT", "__qjs_scatm"),
    ".qjs.arm.string_len": ("__TEXT", "__qjs_slen"),
    ".qjs.arm.string_kind": ("__TEXT", "__qjs_sknd"),
    ".qjs.arm.string_nonnormal": ("__TEXT", "__qjs_snnm"),
}

_BIT_SEC_RE = re.compile(r"^\.qjs\.vm\.bit(\d+)$")


def map_probe_section(elf_name):
    if elf_name in PROBE_SECTION_MAP:
        return PROBE_SECTION_MAP[elf_name]
    m = _BIT_SEC_RE.match(elf_name)
    if m:
        return ("__TEXT", f"__qjs_b{m.group(1)}")
    raise ValueError("Unmapped ARM64 probe ELF section for Mach-O: " + elf_name)


def adapt_probe_source(text):
    """Rewrite ELF probe section names and GCC-only attributes for Apple Clang Mach-O."""
    text = re.sub(
        r'section\("(\.qjs\.[^"]+)"\)',
        lambda m: f'section("{map_probe_section(m.group(1))[0]},{map_probe_section(m.group(1))[1]}")',
        text,
    )
    text = re.sub(r"\bnoipa\b", "noinline", text)
    return text


class MachOProbeView:
    """Adapter presenting a Mach-O ARM64 object through the Elf64 probe interface."""

    def __init__(self, macho):
        self.macho = macho
        self.kind = macho.filetype

    def section(self, name):
        seg, sect = map_probe_section(name)
        return self.macho.section(seg, sect)

    def section_data(self, section):
        return self.macho.section_data(section)

    def symbols(self):
        return self.macho.symbols()
