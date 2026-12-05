"""x86-64 Mach-O parser wrapper over shared architecture-neutral MachO64."""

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
    VM_PROT_EXECUTE,
    VM_PROT_READ,
    VM_PROT_WRITE,
    MachO64 as _CommonMachO64,
)

CPU_TYPE_X86_64 = 0x01000007
S_ATTR_PURE_INSTRUCTIONS = 0x80000000


class MachO64(_CommonMachO64):
    """Read-only 64-bit little-endian x86-64 Mach-O view."""

    def __init__(self, data, *, expected_cputype=CPU_TYPE_X86_64):
        super().__init__(data, expected_cputype=expected_cputype)

    @classmethod
    def read(cls, path, *, expected_cputype=CPU_TYPE_X86_64):
        return cls(open(path, "rb").read(), expected_cputype=expected_cputype)


__all__ = [
    "CPU_TYPE_X86_64",
    "LC_SEGMENT_64",
    "LC_SYMTAB",
    "MH_ALLOW_STACK_EXECUTION",
    "MH_DYLIB",
    "MH_EXECUTE",
    "MH_MAGIC_64",
    "MH_OBJECT",
    "MH_PIE",
    "MachO64",
    "N_EXT",
    "N_PEXT",
    "N_SECT",
    "N_STAB",
    "N_TYPE",
    "S_ATTR_PURE_INSTRUCTIONS",
    "VM_PROT_EXECUTE",
    "VM_PROT_READ",
    "VM_PROT_WRITE",
]
