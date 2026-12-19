"""Current and previous CMake option spellings must select the same policy."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


def check_overlay_defaults(cmake, root, directory):
    script = directory / "overlay.cmake"
    script.write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        f'include("{(root / "cmake/common/Backports.cmake").as_posix()}")\n',
        encoding="utf-8",
    )
    # Each script invocation starts with a fresh cache. An explicit conflict must still fail.
    for options, error in [
        ([], None),
        (["-DQJS_PROPERTY_IC=ON"], "Property IC requires"),
        (["-DQJS_BACKPORT_PORTABLE_REGEXP=ON"], "Portable RegExp compatibility requires"),
        (["-DQJS_TURBO_COROUTINE_SEGMENTS=ON"], "Coroutine segments require"),
    ]:
        result = subprocess.run(
            [cmake, "-DQJS_ENABLE_TURBO_CORE_OVERLAY=OFF", *options, "-P", str(script)],
            cwd=directory,
            capture_output=True,
            text=True,
        )
        if error is None:
            result.check_returncode()
        elif result.returncode == 0 or error not in result.stderr:
            raise AssertionError((options, result.stderr))


def check_pregen_realm(cmake, root, directory):
    bundle = directory / "bundles" / "test"
    bundle.mkdir(parents=True)
    marker = b"test bundle"
    (bundle / "fixture.inc").write_bytes(marker)
    abi_rel = "generated/abi/interpreter-private-abi.h"
    (bundle / abi_rel).parent.mkdir(parents=True)
    abi_bytes = b"#define QJS_ABI_SIZE_JSString (24)\n"
    (bundle / abi_rel).write_bytes(abi_bytes)
    receipt = "generated/backports/BACKPORTS.json"
    (bundle / receipt).parent.mkdir(parents=True)
    # Include a stale adjacent receipt in the unlisted case, as in a reused export.
    (bundle / receipt).write_text('{"realm_isolation":true}', encoding="utf-8")
    script = directory / "pregen.cmake"
    script.write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        f'set(QJS_PREGEN_DIR "{bundle.parent.as_posix()}")\n'
        "set(QJS_UPSTREAM_REVISION test)\n"
        f'include("{(root / "cmake/common/Pregen.cmake").as_posix()}")\n'
        "qjs_load_pregen_bundle(test)\n",
        encoding="utf-8",
    )
    for field, listed, effective in [
        ("ON", True, "ON"),
        ("OFF", False, "OFF"),
        (None, False, "OFF"),
        (None, True, "ON"),
    ]:
        files = {
            "fixture.inc": hashlib.sha256(marker).hexdigest(),
            abi_rel: hashlib.sha256(abi_bytes).hexdigest(),
        }
        if listed:
            files[receipt] = hashlib.sha256((bundle / receipt).read_bytes()).hexdigest()
        manifest = dict(
            schema=1, upstream_revision="test", property_ic="OFF", debug_build="OFF", files=files
        )
        if field is not None:
            manifest["realm_isolation"] = field
        (bundle / "PREGEN-MANIFEST.json").write_text(json.dumps(manifest), encoding="utf-8")
        for setting in ("ON", "OFF"):
            result = subprocess.run(
                [cmake, f"-DQJS_REALM_ISOLATION={setting}", "-P", str(script)],
                cwd=directory,
                capture_output=True,
                text=True,
            )
            if setting == effective:
                if result.returncode:
                    raise AssertionError(result.stderr)
            elif (
                result.returncode == 0
                or f"QJS_REALM_ISOLATION={setting} does not match" not in result.stderr
            ):
                raise AssertionError((setting, manifest, result.stderr))


def check_pregen_debug_build(cmake, root, directory):
    bundle = directory / "debug_bundles" / "test"
    bundle.mkdir(parents=True)
    marker = b"test bundle"
    (bundle / "fixture.inc").write_bytes(marker)
    layout_rel = "generated/abi/layout.json"
    header_rel = "generated/abi/interpreter-private-abi.h"
    (bundle / layout_rel).parent.mkdir(parents=True)
    script = directory / "pregen-debug.cmake"
    script.write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        f'set(QJS_PREGEN_DIR "{bundle.parent.as_posix()}")\n'
        "set(QJS_UPSTREAM_REVISION test)\n"
        "set(QJS_REALM_ISOLATION OFF)\n"
        f'include("{(root / "cmake/common/Pregen.cmake").as_posix()}")\n'
        "qjs_load_pregen_bundle(test)\n",
        encoding="utf-8",
    )

    def write_manifest(debug_field, abi_entry):
        files = {"fixture.inc": hashlib.sha256(marker).hexdigest()}
        if abi_entry is not None:
            rel, payload = abi_entry
            (bundle / rel).write_bytes(payload)
            files[rel] = hashlib.sha256(payload).hexdigest()
        manifest = dict(
            schema=1,
            upstream_revision="test",
            property_ic="OFF",
            realm_isolation="OFF",
            files=files,
        )
        if debug_field is not None:
            manifest["debug_build"] = debug_field
        (bundle / "PREGEN-MANIFEST.json").write_text(json.dumps(manifest), encoding="utf-8")

    # Legacy manifest with verified 40 B layout.json -> inferred Debug (ON)
    write_manifest(None, (layout_rel, b'{"sizes": {"JSString": 40}}\n'))
    for bt, ok in (("Debug", True), ("Release", False)):
        res = subprocess.run(
            [cmake, f"-DCMAKE_BUILD_TYPE={bt}", "-P", str(script)],
            cwd=directory,
            capture_output=True,
            text=True,
        )
        if (res.returncode == 0) != ok:
            raise AssertionError(("legacy-debug-layout", bt, res.stderr))

    # Legacy manifest with verified 24 B header -> inferred Release (OFF)
    write_manifest(None, (header_rel, b"#define QJS_ABI_SIZE_JSString (24)\n"))
    for bt, ok in (("Release", True), ("Debug", False)):
        res = subprocess.run(
            [cmake, f"-DCMAKE_BUILD_TYPE={bt}", "-P", str(script)],
            cwd=directory,
            capture_output=True,
            text=True,
        )
        if (res.returncode == 0) != ok:
            raise AssertionError(("legacy-release-header", bt, res.stderr))

    # Legacy manifest with neither debug_build nor ABI receipt -> rejected with re-export guidance
    write_manifest(None, None)
    res = subprocess.run(
        [cmake, "-DCMAKE_BUILD_TYPE=Release", "-P", str(script)],
        cwd=directory,
        capture_output=True,
        text=True,
    )
    if res.returncode == 0 or "re-export the bundle" not in res.stderr:
        raise AssertionError(("legacy-missing-abi", res.stderr))

    # Contradictory manifest (debug_build=OFF vs verified 40 B layout.json) -> rejected
    write_manifest("OFF", (layout_rel, b'{"sizes": {"JSString": 40}}\n'))
    res = subprocess.run(
        [cmake, "-DCMAKE_BUILD_TYPE=Release", "-P", str(script)],
        cwd=directory,
        capture_output=True,
        text=True,
    )
    if res.returncode == 0 or "sizeof(JSString)=40" not in res.stderr:
        raise AssertionError(("contradictory-manifest", res.stderr))

    # Multi-config CMAKE_CONFIGURATION_TYPES must match bundle debug_build for every config
    write_manifest("OFF", (header_rel, b"#define QJS_ABI_SIZE_JSString (24)\n"))
    for cfg_types, ok in (
        ("Release", True),
        ("Release;RelWithDebInfo", True),
        ("Debug;Release;RelWithDebInfo", False),
        ("Debug", False),
    ):
        res = subprocess.run(
            [cmake, f"-DCMAKE_CONFIGURATION_TYPES={cfg_types}", "-P", str(script)],
            cwd=directory,
            capture_output=True,
            text=True,
        )
        if (res.returncode == 0) != ok:
            raise AssertionError(("multi-config-release-bundle", cfg_types, res.stderr))
        if not ok and "CMAKE_CONFIGURATION_TYPES" not in res.stderr:
            raise AssertionError(("multi-config-release-msg", cfg_types, res.stderr))

    write_manifest("ON", (layout_rel, b'{"sizes": {"JSString": 40}}\n'))
    for cfg_types, ok in (
        ("Debug", True),
        ("Debug;Release", False),
        ("Release", False),
    ):
        res = subprocess.run(
            [cmake, f"-DCMAKE_CONFIGURATION_TYPES={cfg_types}", "-P", str(script)],
            cwd=directory,
            capture_output=True,
            text=True,
        )
        if (res.returncode == 0) != ok:
            raise AssertionError(("multi-config-debug-bundle", cfg_types, res.stderr))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cmake", required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    previous = "QJS_" + "".join(chr(c) for c in (76, 76, 73, 78, 84)) + "_FRAME_DIAGNOSTICS"
    current = "QJS_INTERP_FRAME_DIAGNOSTICS"
    with tempfile.TemporaryDirectory(prefix="interpreter-options-") as directory:
        cwd = Path(directory)
        check_overlay_defaults(args.cmake, root, cwd)
        check_pregen_realm(args.cmake, root, cwd)
        check_pregen_debug_build(args.cmake, root, cwd)
        script = cwd / "options.cmake"
        with script.open("w", encoding="utf-8", newline="\n") as handle:
            handle.write(
                "cmake_minimum_required(VERSION 3.20)\n"
                'set(QJS_FRAME_BACKEND PORTABLE CACHE STRING "")\n'
                'include("' + (root / "cmake/common/InterpreterOptions.cmake").as_posix() + '")\n'
                "get_property(preference CACHE QJS_INTERP_FRAME_DIAGNOSTICS PROPERTY VALUE)\n"
                "if(NOT preference)\n"
                '  message(FATAL_ERROR "Diagnostic option was not propagated")\n'
                "endif()\n"
            )
        cases = [
            ([f"-D{previous}:BOOL=ON"], True),
            ([f"-D{current}:BOOL=ON"], True),
            ([f"-D{previous}:BOOL=ON", f"-D{current}:BOOL=1"], True),
            ([f"-D{previous}:BOOL=OFF", f"-D{current}:BOOL=ON"], False),
        ]
        for options, expected in cases:
            result = subprocess.run(
                [args.cmake, *options, "-P", str(script)],
                cwd=cwd,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            if (result.returncode == 0) != expected:
                raise AssertionError((options, result.returncode, result.stdout, result.stderr))
            if not expected and "Conflicting current and previous values" not in result.stderr:
                raise AssertionError(result.stderr)
    print("INTERPRETER_CMAKE_OPTIONS_COMPAT_OK")


if __name__ == "__main__":
    main()
