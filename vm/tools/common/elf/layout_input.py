"""Shared actual-core input and field requests; architecture policy stays with callers."""

import hashlib
import json
from pathlib import Path
import shlex
import sys
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from common.paths import source_file


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def find_compile_commands(build):
    build = Path(build).resolve()
    for directory in (build, *build.parents):
        candidate = directory / "compile_commands.json"
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(
        f"compile_commands.json not found in {build} or parent build directories"
    )


_ALLOWED_PROBE_SANITIZERS = frozenset({"address", "undefined"})


def _is_probe_stripped_sanitizer_flag(arg):
    if arg.startswith("-fsanitize="):
        parts = [part for part in arg[len("-fsanitize=") :].split(",") if part]
        if parts and all(part in _ALLOWED_PROBE_SANITIZERS for part in parts):
            return True
        raise ValueError("Unsupported sanitizer flag for native ABI probe: " + arg)
    if arg in ("-fsanitize-trap=undefined", "-fsanitize-trap=all", "-fsanitize-coverage=trace-pc"):
        return True
    if arg.startswith(("-fno-sanitize=", "-fno-sanitize-recover=")):
        return True
    return False


def load_input(source, build, command_source=None):
    source, build = Path(source).resolve(), Path(build).resolve()
    catalogue_path = source / "src/common/internal/abi/core-fields.json"
    catalogue = json.loads(catalogue_path.read_text())
    receipt = json.loads((build / "generated/backports/BACKPORTS.json").read_text())
    core = Path(receipt["compiler_input"])
    core_src = source_file(source, "quickjs.c")
    if sha(core) != receipt["compiler_input_sha256"] or sha(core_src) != catalogue["source_sha256"]:
        raise ValueError("Core input changed; regenerate/review before measuring Linux layout")
    selected = Path(command_source).resolve() if command_source else core_src.resolve()
    compile_cmds = json.loads(find_compile_commands(build).read_text())
    command = next(
        (c for c in compile_cmds if Path(c["file"]).resolve() == selected),
        None,
    )
    if command is None and command_source is None:
        portable_talaria = (
            build / "generated/portable-talaria/quickjs-portable-foundation.c"
        ).resolve()
        command = next(
            (c for c in compile_cmds if Path(c["file"]).resolve() == portable_talaria),
            None,
        )
    if command is None:
        raise StopIteration(f"Compile command not found for {selected}")
    argv, flags, sanitizers_stripped, index = shlex.split(command["command"]), [], [], 1
    while index < len(argv):
        arg = argv[index]
        if arg in ("-o", "-c"):
            index += 2
        elif (
            arg == "-flto"
            or arg.startswith("-flto=")
            or arg
            in (
                "-ffat-lto-objects",
                "-fno-fat-lto-objects",
                "-fwhole-program",
            )
        ):
            index += 1
        elif _is_probe_stripped_sanitizer_flag(arg):
            sanitizers_stripped.append(arg)
            index += 1
        else:
            flags.append(arg)
            index += 1
    if "-fno-lto" not in flags:
        flags.append("-fno-lto")
    text, anchor = core.read_text(), "static inline bool double_is_int32"
    if text.count(anchor) != 1:
        raise ValueError("Core prelude anchor changed")
    return SimpleNamespace(
        catalogue_path=catalogue_path,
        catalogue=catalogue,
        receipt=receipt,
        core=core,
        command=command,
        compiler=argv[0],
        flags=flags,
        sanitizers_stripped=sanitizers_stripped,
        prelude=text[: text.index(anchor)],
    )


def requests(catalogue, property_ic, alignment=False):
    keys, expressions = [], []
    for name in catalogue["sizes"] + (
        catalogue.get("property_ic_sizes", []) if property_ic else []
    ):
        keys.append(("sizes", name))
        expressions.append("sizeof(" + name + ")")
    for name in catalogue["offsets"] + (
        catalogue.get("property_ic_offsets", []) if property_ic else []
    ):
        owner, field = name.split(".", 1)
        keys.append(("offsets", name))
        expressions.append("offsetof(" + owner + ", " + field + ")")
    for name in catalogue["constants"]:
        keys.append(("constants", name))
        expressions.append("(uint64_t)(int64_t)(" + name + ")")
    if alignment:
        for name in catalogue["sizes"]:
            keys.append(("alignment", name))
            expressions.append("_Alignof(" + name + ")")
    return keys, expressions
