"""Check that test-only symbols are present in the probe build and absent from the SDK."""

import argparse
from pathlib import Path
import re
import subprocess

PROBE = re.compile(
    r"\b_?(qjs_test_(?:ctor_cache_|runtime_mega_|rt_\w*mega_epoch|shared_source_)\w*|qjs_tjit_debug_\w+|lre_rjit_debug_\w+)\b"
)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--sdk", required=True, type=Path)
    parser.add_argument("--tool", default="nm")
    parser.add_argument("--shared", action="store_true")
    args = parser.parse_args()
    dumpbin = Path(args.tool).stem.lower() == "dumpbin"
    installed_probes = list(args.sdk.rglob("*p0_p2_probe*"))
    assert not installed_probes, installed_probes

    def symbols(path, flags):
        text = subprocess.check_output([args.tool, *flags, str(path)], text=True, errors="replace")
        return set(PROBE.findall(text)), text

    if dumpbin:
        # Linked release PE files normally have no COFF symbols. Use the unstripped
        # objects to establish the positive control and the installed archive's index.
        inputs = [
            p
            for p in args.build.rglob("*.obj")
            if any(part.startswith("qjs-test-p0_p2_probe_") for part in p.parts)
        ]
        positive = set()
        for path in inputs:
            _, listing = symbols(path, ["/nologo", "/symbols"])
            for line in listing.splitlines():
                if "External" in line and "UNDEF" not in line:
                    positive.update(PROBE.findall(line))
        if args.shared:
            product = args.sdk / "bin/qjs.dll"
            leaked, listing = symbols(product, ["/nologo", "/exports"])
        else:
            product = args.sdk / "lib/qjs.lib"
            leaked, listing = symbols(product, ["/nologo", "/linkermember:1"])
        assert "JS_NewRuntime" in listing, product
        assert not leaked, (product, sorted(leaked))
    else:
        suffix = ".exe" if (args.sdk / "bin/qjs.exe").is_file() else ""
        positive, _ = symbols(args.build / ("interpreter-test-p0_p2_probes" + suffix), [])
        library = args.sdk / "lib/libqjs.a"
        if args.shared:
            if suffix:
                library = args.sdk / "bin/libqjs.dll"
            else:
                library = args.sdk / "lib/libqjs.so"
                if not library.is_file():
                    library = args.sdk / "lib/libqjs.dylib"
        for path in [
            library,
            args.sdk / ("bin/qjs" + suffix),
            args.sdk / ("bin/qjsc" + suffix),
        ]:
            leaked, listing = symbols(path, [])
            assert "JS_NewRuntime" in listing, f"No engine symbol table in {path}"
            assert not leaked, (path, sorted(leaked))
    required = {"qjs_test_ctor_cache_get_stats", "qjs_test_shared_source_take_lookups"}
    assert required <= positive, ("Missing positive controls", sorted(required - positive))
    if not dumpbin:
        tjit_unit = args.build / ("tjit-test-unit" + suffix)
        if tjit_unit.is_file():
            tjit_pos, _ = symbols(tjit_unit, [])
            tjit_req = {"qjs_tjit_debug_wx_arena_mode", "lre_rjit_debug_compiled_count"}
            assert tjit_req <= tjit_pos, (
                "Missing TJIT/RJIT debug probe positive controls",
                sorted(tjit_req - tjit_pos),
            )
    print("SDK_PROBE_SYMBOLS_PASS")


if __name__ == "__main__":
    main()
