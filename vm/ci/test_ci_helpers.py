#!/usr/bin/env python3
"""Unit tests for QuickJS-Turbo CI verification helpers."""

from __future__ import annotations

import importlib.util
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_android_ndk
import install_win64_mingw
import release_version
import verify_pe_imports
import verify_test262


def _build_synthetic_pe32_plus(dll_names: list[str], *, opt_magic: int = 0x20B) -> bytes:
    """Build a minimal valid x64 PE32+ image with an .idata import table."""
    e_lfanew = 0x80
    coff_size = 20
    opt_size = 240
    sec_off = e_lfanew + 4 + coff_size + opt_size
    sec_raw = 0x200
    sec_rva = 0x1000

    descriptors = bytearray()
    name_blob = bytearray()
    cur_rva = sec_rva + (len(dll_names) + 1) * 20
    for name in dll_names:
        descriptors.extend(struct.pack("<IIIII", 0, 0, 0, cur_rva + len(name_blob), 0))
        name_blob.extend(name.encode("ascii") + b"\x00")
    descriptors.extend(b"\x00" * 20)
    sec_data = bytes(descriptors + name_blob)
    total_size = sec_raw + len(sec_data)

    buf = bytearray(total_size)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, e_lfanew)
    buf[e_lfanew : e_lfanew + 4] = b"PE\x00\x00"

    coff = e_lfanew + 4
    struct.pack_into("<HHIIIHH", buf, coff, 0x8664, 1, 0, 0, 0, opt_size, 0)

    opt = coff + coff_size
    struct.pack_into("<H", buf, opt, opt_magic)
    struct.pack_into("<I", buf, opt + 108, 16)
    struct.pack_into("<II", buf, opt + 120, sec_rva, len(descriptors))

    buf[sec_off : sec_off + 8] = b".idata\x00\x00"
    struct.pack_into("<IIII", buf, sec_off + 8, len(sec_data), sec_rva, len(sec_data), sec_raw)
    buf[sec_raw : sec_raw + len(sec_data)] = sec_data
    return bytes(buf)


def _create_mock_runner(tmp: Path, payload: dict) -> Path:
    impl = tmp / "mock_impl.py"
    payload_file = tmp / "mock_payload.json"
    payload_file.write_text(json.dumps(payload), encoding="utf-8", newline="\n")
    impl.write_text(
        "\n".join(
            [
                "import json, sys",
                "from pathlib import Path",
                f"data = json.loads(Path({str(payload_file)!r}).read_text(encoding='utf-8'))",
                "sys.stdout.write(data.get('stdout', ''))",
                "sys.stderr.write(data.get('stderr', ''))",
                "raise SystemExit(data.get('exit_code', 0))",
            ]
        )
        + "\n",
        encoding="utf-8",
        newline="\n",
    )
    if os.name == "nt":
        runner = tmp / "run-test262.cmd"
        runner.write_text(
            f'@echo off\r\n"{sys.executable}" -B "{impl}" %*\r\n',
            encoding="utf-8",
        )
        return runner
    runner = tmp / "run-test262"
    runner.write_text(
        f'#!/bin/sh\nexec "{sys.executable}" -B "{impl}" "$@"\n',
        encoding="utf-8",
        newline="\n",
    )
    runner.chmod(0o755)
    return runner


class VerifyPEImportsTests(unittest.TestCase):
    def test_accepts_kernel32_only_and_rejects_dynamic_crt(self) -> None:
        pure = _build_synthetic_pe32_plus(["KERNEL32.dll"])
        self.assertEqual(verify_pe_imports.read_pe_imports(pure), ["KERNEL32.dll"])

        mixed = _build_synthetic_pe32_plus(["KERNEL32.dll", "VCRUNTIME140.dll"])
        self.assertEqual(
            verify_pe_imports.read_pe_imports(mixed), ["KERNEL32.dll", "VCRUNTIME140.dll"]
        )

        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            pure_path = tmp / "pure.exe"
            mixed_path = tmp / "mixed.exe"
            pure_path.write_bytes(pure)
            mixed_path.write_bytes(mixed)
            self.assertEqual(verify_pe_imports.main([str(pure_path)]), 0)
            self.assertEqual(verify_pe_imports.main([str(mixed_path)]), 1)
            self.assertEqual(
                verify_pe_imports.main(
                    ["--allow", "KERNEL32.dll", "--allow", "vcruntime140.dll", str(mixed_path)]
                ),
                0,
            )

    def test_rejects_non_pe_and_pe32(self) -> None:
        with self.assertRaisesRegex(ValueError, "Not an MZ"):
            verify_pe_imports.read_pe_imports(b"ELF\x00" + b"\x00" * 64)
        pe32 = _build_synthetic_pe32_plus(["KERNEL32.dll"], opt_magic=0x10B)
        with self.assertRaisesRegex(ValueError, "PE32\\+"):
            verify_pe_imports.read_pe_imports(pe32)


class VerifyTest262Tests(unittest.TestCase):
    def setUp(self) -> None:
        self.known = {
            "test262/test/known/a.js [default]",
            "test262/test/known/b.js [strict]",
            "test262/test/known/fixed_target.js [default]",
        }

    def test_passing_run_with_fixed_errors_and_exit_code_1(self) -> None:
        stdout = "test262/test/known/fixed_target.js:12: OK, fixed error: TypeError: old\n"
        stderr = "Result: 2/100 errors, 5 excluded, 3 skipped, 1 fixed\n"
        res = verify_test262.evaluate_output(self.known, stdout, stderr, 1)
        self.assertTrue(res["passed"], res)
        self.assertEqual(res["fixed_count"], 1)
        self.assertEqual(res["failed"], 2)

    def test_rejects_new_changed_and_crash_exit_codes(self) -> None:
        new_out = "test262/test/new/fail.js:5: unexpected error: ReferenceError: x\n"
        new_err = "Result: 4/100 errors, 1 new\n"
        self.assertFalse(verify_test262.evaluate_output(self.known, new_out, new_err, 1)["passed"])

        chg_out = (
            "test262/test/known/b.js:9: strict mode: unexpected error: RangeError: new\n"
            "test262/test/known/b.js:7: strict mode: previous error: TypeError: old\n"
        )
        chg_err = "Result: 3/100 errors, 1 changed\n"
        self.assertFalse(verify_test262.evaluate_output(self.known, chg_out, chg_err, 1)["passed"])

        ok_out = ""
        ok_err = "Result: 3/100 errors\n"
        self.assertFalse(verify_test262.evaluate_output(self.known, ok_out, ok_err, 139)["passed"])
        self.assertFalse(verify_test262.evaluate_output(self.known, ok_out, ok_err, -11)["passed"])

    def test_cli_end_to_end_with_mock_runner(self) -> None:
        script = Path(__file__).resolve().with_name("verify_test262.py")
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            (tmp / "test262.conf").write_text("[config]\n", encoding="utf-8", newline="\n")
            (tmp / "test262_errors.txt").write_text(
                "\n".join(
                    [
                        "test262/test/known/a.js:1: TypeError: err",
                        "test262/test/known/b.js:2: strict mode: TypeError: err",
                        "test262/test/known/fixed_target.js:3: TypeError: old",
                    ]
                )
                + "\n",
                encoding="utf-8",
                newline="\n",
            )
            pass_runner = _create_mock_runner(
                tmp,
                {
                    "stdout": (
                        "test262/test/known/fixed_target.js:3: OK, fixed error: TypeError: old\n"
                    ),
                    "stderr": "Result: 2/100 errors, 4 excluded, 1 fixed\n",
                    "exit_code": 1,
                },
            )
            report = tmp / "out" / "pass.json"
            proc = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(script),
                    "--repo-root",
                    str(tmp),
                    "--runner",
                    str(pass_runner),
                    "--name",
                    "mock-pass",
                    "--skip-corpus-pin",
                    "--output",
                    str(report),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            loaded = json.loads(report.read_text(encoding="utf-8"))
            self.assertTrue(loaded["passed"])
            self.assertEqual(loaded["counts"]["fixed"], 1)

            fail_runner = _create_mock_runner(
                tmp,
                {
                    "stdout": "test262/test/new/reg.js:4: unexpected error: TypeError: boom\n",
                    "stderr": "Result: 4/100 errors, 1 new\n",
                    "exit_code": 1,
                },
            )
            fail_report = tmp / "out" / "fail.json"
            fail_proc = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(script),
                    "--repo-root",
                    str(tmp),
                    "--runner",
                    str(fail_runner),
                    "--name",
                    "mock-fail",
                    "--skip-corpus-pin",
                    "--output",
                    str(fail_report),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(fail_proc.returncode, 1)


class InstallWin64MinGWTests(unittest.TestCase):
    def test_rejects_checksum_mismatch_and_cleans_partial_archive(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td) / "winlibs"
            archive = dest / install_win64_mingw.ARCHIVE_NAME

            class _Resp(io.BytesIO):
                def __enter__(self):
                    return self

                def __exit__(self, *args):
                    self.close()

            with patch.object(
                install_win64_mingw.urllib.request,
                "urlopen",
                side_effect=lambda req, timeout=180: _Resp(b"corrupt-archive-bytes"),
            ):
                with self.assertRaisesRegex(RuntimeError, "Checksum mismatch"):
                    install_win64_mingw.ensure_toolchain(dest)
            self.assertFalse(archive.exists())

    def test_writes_github_output_when_tools_already_extracted(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            dest = root / "winlibs"
            bin_dir = dest / "mingw64/bin"
            bin_dir.mkdir(parents=True)
            for exe in ("gcc.exe", "g++.exe", "objdump.exe", "as.exe", "ninja.exe"):
                (bin_dir / exe).write_bytes(b"")
            fake_cmake = root / "cmake.exe"
            fake_cmake.write_bytes(b"")
            gh_out = root / "github_output.txt"

            with patch.object(install_win64_mingw.shutil, "which", return_value=str(fake_cmake)):
                rc = install_win64_mingw.main(["--dest", str(dest), "--github-output", str(gh_out)])

            self.assertEqual(rc, 0)
            parsed = dict(
                line.split("=", 1) for line in gh_out.read_text(encoding="utf-8").splitlines()
            )
            self.assertEqual(
                set(parsed), {"cmake", "ninja", "gcc", "gxx", "objdump", "as", "mingw_bin"}
            )
            self.assertEqual(parsed["cmake"], fake_cmake.as_posix())
            self.assertEqual(parsed["gcc"], (bin_dir / "gcc.exe").as_posix())
            self.assertEqual(parsed["mingw_bin"], str(bin_dir))


class ReleaseVersionTests(unittest.TestCase):
    def _make_vm_tree(self, root: Path, version: str, upstream_version: str = "0.15.1") -> Path:
        cmake_dir = root / "cmake"
        cmake_dir.mkdir(parents=True, exist_ok=True)
        (root / "VERSION").write_text(f"{version}\n", encoding="utf-8", newline="\n")
        (cmake_dir / "QuickJSUpstreamPin.cmake").write_text(
            "\n".join(
                [
                    'set(QJS_UPSTREAM_REVISION "bf8988fc401e737f9946cd10a3463b48aab0fd7e")',
                    f'set(QJS_UPSTREAM_VERSION "{upstream_version}")',
                ]
            )
            + "\n",
            encoding="utf-8",
            newline="\n",
        )
        return root

    def test_official_and_prerelease_versions_and_tag_validation(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            vm_official = self._make_vm_tree(root / "official", "0.15.1-turbo.1")
            info = release_version.resolve_release_info(vm_official)
            self.assertEqual(info.version, "0.15.1-turbo.1")
            self.assertEqual(info.tag, "v0.15.1-turbo.1")
            self.assertFalse(info.prerelease)
            self.assertTrue(info.make_latest)
            self.assertEqual(
                release_version.validate_tag(info, "refs/tags/v0.15.1-turbo.1"), "v0.15.1-turbo.1"
            )

            vm_pre = self._make_vm_tree(root / "pre", "0.15.1-turbo.2-rc.1")
            pre = release_version.resolve_release_info(vm_pre)
            self.assertEqual(pre.tag, "v0.15.1-turbo.2-rc.1")
            self.assertTrue(pre.prerelease)
            self.assertFalse(pre.make_latest)

    def test_rejects_invalid_or_mismatched_versions_and_tags(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            for idx, bad_ver in enumerate(("0.16.0-turbo.1", "0.15.1-turbo.0", "0.15.1")):
                vm_bad = self._make_vm_tree(root / f"bad_{idx}", bad_ver)
                self.assertEqual(release_version.main(["--vm-root", str(vm_bad)]), 1)

            vm_good = self._make_vm_tree(root / "good", "0.15.1-turbo.1")
            self.assertEqual(
                release_version.main(["--vm-root", str(vm_good), "--tag", "v0.15.1-turbo.2"]), 1
            )

    def test_writes_github_output_sdk_metadata_and_release_notes(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            vm_dir = self._make_vm_tree(root / "vm", "0.15.1-turbo.1")
            gh_out = root / "gh_output.txt"
            sdk_dir = root / "sdk"
            notes_md = root / "notes.md"
            sha = "0123456789abcdef0123456789abcdef01234567"

            rc = release_version.main(
                [
                    "--vm-root",
                    str(vm_dir),
                    "--tag",
                    "refs/tags/v0.15.1-turbo.1",
                    "--github-output",
                    str(gh_out),
                    "--write-sdk-metadata",
                    str(sdk_dir),
                    "--platform",
                    "linux-x86_64",
                    "--write-release-notes",
                    str(notes_md),
                    "--git-sha",
                    sha,
                ]
            )
            self.assertEqual(rc, 0)

            parsed = dict(
                line.split("=", 1) for line in gh_out.read_text(encoding="utf-8").splitlines()
            )
            self.assertEqual(parsed["version"], "0.15.1-turbo.1")
            self.assertEqual(parsed["tag"], "v0.15.1-turbo.1")
            self.assertEqual(parsed["upstream_version"], "0.15.1")
            self.assertEqual(parsed["prerelease"], "false")
            self.assertEqual(parsed["make_latest"], "true")

            sdk_meta = json.loads((sdk_dir / "quickjs-turbo-version.json").read_text("utf-8"))
            self.assertEqual(sdk_meta["product"], "quickjs-turbo")
            self.assertEqual(sdk_meta["tag"], "v0.15.1-turbo.1")
            self.assertEqual(sdk_meta["platform"], "linux-x86_64")
            self.assertEqual(sdk_meta["git_sha"], sha)

            notes_text = notes_md.read_text(encoding="utf-8")
            self.assertIn("v0.15.1-turbo.1", notes_text)
            self.assertIn("0.15.1", notes_text)
            self.assertIn(sha, notes_text)


class Arm64PrepareVmContractTests(unittest.TestCase):
    def test_js_call_internal_guards_non_normal_func_kind(self) -> None:
        prepare_vm = Path(__file__).resolve().parents[1] / "tools/arm64/vm/prepare_vm.py"
        text = prepare_vm.read_text(encoding="utf-8")
        self.assertIn("function_bytecode->func_kind!=JS_FUNC_NORMAL", text)


class AndroidNdkHelperTests(unittest.TestCase):
    def test_abi_routing_matrix(self) -> None:
        self.assertEqual(build_android_ndk.ABI_METADATA["arm64-v8a"]["expected_backend"], "ANDROID_ARM64")
        self.assertTrue(build_android_ndk.ABI_METADATA["arm64-v8a"]["is_64bit"])
        for abi in ("armeabi-v7a", "x86_64", "x86"):
            self.assertEqual(build_android_ndk.ABI_METADATA[abi]["expected_backend"], "PORTABLE")

    def test_find_ndk_validates_toolchain_file(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            ndk = Path(td) / "ndk"
            tc = ndk / "build/cmake/android.toolchain.cmake"
            tc.parent.mkdir(parents=True)
            tc.write_text("# mock toolchain\n", encoding="utf-8", newline="\n")
            self.assertEqual(build_android_ndk.find_ndk(ndk), ndk.resolve())
            with self.assertRaises(FileNotFoundError):
                build_android_ndk.find_ndk(Path(td) / "missing")
            with patch.dict(os.environ, {}, clear=True):
                with self.assertRaises(FileNotFoundError):
                    build_android_ndk.find_ndk(None)

    def test_linux_build_peers_android_cohort_excludes_node_jitless(self) -> None:
        script = Path(__file__).resolve().parents[1] / "tools/common/bench/linux-build-peers.py"
        spec = importlib.util.spec_from_file_location("linux_build_peers_mod", script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            out_dir = root / "peers-out"
            qjs_linux = root / "qjs-linux"
            qjs_android = root / "qjs-android"
            fake_node = root / "node"
            for bin_path in (qjs_linux, qjs_android, fake_node):
                bin_path.write_bytes(b"\x7fELF-mock-" + bin_path.name.encode("ascii"))

            with patch.object(mod, "host_elf_machine", return_value=183):
                with self.assertRaises(SystemExit):
                    mod.main(
                        [
                            "--output",
                            str(out_dir),
                            "--android-cohort",
                            "--qjs-android",
                            str(qjs_android),
                            "--fetch-node",
                            "--skip-primjs",
                            "--skip-hermes",
                        ]
                    )
                with self.assertRaises(SystemExit):
                    mod.main(
                        [
                            "--output",
                            str(out_dir),
                            "--android-cohort",
                            "--qjs-android",
                            str(qjs_android),
                            "--node",
                            str(fake_node),
                            "--skip-primjs",
                            "--skip-hermes",
                        ]
                    )
                rc = mod.main(
                    [
                        "--output",
                        str(out_dir),
                        "--android-cohort",
                        "--qjs",
                        str(qjs_linux),
                        "--qjs-android",
                        str(qjs_android),
                        "--skip-primjs",
                        "--skip-hermes",
                    ]
                )
            self.assertEqual(rc, 0)
            engines = json.loads((out_dir / "engines.json").read_text(encoding="utf-8"))
            names = [e["name"] for e in engines]
            kinds = {e["engine"] for e in engines}
            self.assertEqual(names, ["cand", "android"])
            self.assertNotIn("node", kinds)
            self.assertNotIn("node", names)

            # Reject missing explicit engine paths and empty manifests
            with patch.object(mod, "host_elf_machine", return_value=183):
                with self.assertRaises(SystemExit):
                    mod.main(
                        [
                            "--output",
                            str(root / "missing-out"),
                            "--qjs",
                            str(root / "does-not-exist"),
                            "--skip-primjs",
                            "--skip-hermes",
                        ]
                    )
                with self.assertRaises(SystemExit):
                    mod.main(
                        [
                            "--output",
                            str(root / "empty-out"),
                            "--skip-primjs",
                            "--skip-hermes",
                        ]
                    )

    def test_cdp_core_symbol_gate_catches_exact_and_prefixed_symbols(self) -> None:
        nm_clean = "cdp-protocol.c.o:\n                 U malloc\n                 U JS_Eval\n"
        self.assertEqual(build_android_ndk.find_forbidden_cdp_core_symbols(nm_clean), [])

        for sym in ("pthread_create", "cdp_server_poll", "QJS_CdpStartServer", "socket"):
            nm_bad = f"bad.c.o:\n                 U malloc\n                 U {sym}\n"
            self.assertEqual(build_android_ndk.find_forbidden_cdp_core_symbols(nm_bad), [sym])

    def test_prepare_android_arm64_windows_objdump_discovery_and_shim(self) -> None:
        script = (
            Path(__file__).resolve().parents[1] / "tools/arm64/android/prepare_android_arm64.py"
        )
        spec = importlib.util.spec_from_file_location("prepare_android_arm64_mod", script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            ndk_bin = root / "Android SDK/ndk/toolchains/llvm/prebuilt/windows-x86_64/bin"
            ndk_bin.mkdir(parents=True)
            clang_exe = ndk_bin / "clang.exe"
            objdump_exe = ndk_bin / "llvm-objdump.exe"
            clang_exe.write_bytes(b"")
            objdump_exe.write_bytes(b"")

            bld = root / "build/sub"
            bld.mkdir(parents=True)
            # Quoted POSIX-slash command string with spaces in directory path
            (root / "build/compile_commands.json").write_text(
                json.dumps([{"command": f'"{clang_exe.as_posix()}" -c foo.c'}]),
                encoding="utf-8",
            )
            self.assertEqual(mod.find_ndk_objdump(clang_exe, bld), objdump_exe)
            self.assertEqual(mod.find_ndk_objdump(None, bld), objdump_exe)

            # Quoted native-separator command string with spaces in directory path
            (root / "build/compile_commands.json").write_text(
                json.dumps([{"command": f'"{clang_exe}" -c foo.c'}]),
                encoding="utf-8",
            )
            self.assertEqual(mod.find_ndk_objdump(None, bld), objdump_exe)

            # Structured arguments[] list with spaces in directory path
            (root / "build/compile_commands.json").write_text(
                json.dumps([{"arguments": [str(clang_exe), "-c", "foo.c"]}]),
                encoding="utf-8",
            )
            self.assertEqual(mod.find_ndk_objdump(None, bld), objdump_exe)

            shim_dir = root / "shim"
            mod.prepare_objdump_shim(objdump_exe, shim_dir, is_windows=True)
            self.assertTrue((shim_dir / "aarch64-linux-gnu-objdump.cmd").is_file())
            self.assertTrue((shim_dir / "objdump.cmd").is_file())
            self.assertIn(
                str(objdump_exe),
                (shim_dir / "aarch64-linux-gnu-objdump.cmd").read_text(encoding="utf-8"),
            )

    def test_export_pregen_detects_debug_from_abi_receipt_and_parent_cache(self) -> None:
        script = Path(__file__).resolve().parents[1] / "tools/common/export-pregen.py"
        spec = importlib.util.spec_from_file_location("export_pregen_mod", script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            # Root build: CMakeCache.txt in parent, generated ABI receipt in child vm/
            parent_build = root / "root-dbg"
            sub_build = parent_build / "vm"
            abi_dir = sub_build / "generated/abi"
            abi_dir.mkdir(parents=True)
            (parent_build / "CMakeCache.txt").write_text(
                "CMAKE_BUILD_TYPE:STRING=Debug\nQJS_PROPERTY_IC:BOOL=ON\n",
                encoding="utf-8",
            )
            (abi_dir / "layout.json").write_text(
                json.dumps({"sizes": {"JSString": 40}}) + "\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(sub_build), "ON")
            self.assertEqual(mod.detect_core_option(sub_build, "property_ic"), "ON")

            # Measured ABI receipt wins even without CMakeCache.txt (e.g. header-only backend)
            hdr_build = root / "hdr-rel"
            hdr_dir = hdr_build / "generated/vm"
            hdr_dir.mkdir(parents=True)
            (hdr_dir / "interpreter-private-abi.h").write_text(
                "#define QJS_ABI_SIZE_JSString (24)\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(hdr_build), "OFF")
            (hdr_dir / "interpreter-private-abi.h").write_text(
                "#define QJS_ABI_SIZE_JSString (40)\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(hdr_build), "ON")

            # Parent CMakeCache.txt fallback when no ABI receipt exists
            cache_only = root / "cache-only/vm"
            cache_only.mkdir(parents=True)
            (cache_only.parent / "CMakeCache.txt").write_text(
                "CMAKE_BUILD_TYPE:STRING=Debug\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(cache_only), "ON")

    def test_export_pregen_detects_32bit_wasm_debug_and_release_abi(self) -> None:
        script = Path(__file__).resolve().parents[1] / "tools/common/export-pregen.py"
        spec = importlib.util.spec_from_file_location("export_pregen_wasm_mod", script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            rel_build = root / "wasm-rel"
            rel_dir = rel_build / "generated/wasm32-vm"
            rel_dir.mkdir(parents=True)
            (rel_dir / "layout.json").write_text(
                json.dumps({"pointer_size": 4, "sizes": {"JSValue": 8, "JSString": 16}}) + "\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(rel_build), "OFF")

            dbg_build = root / "wasm-dbg"
            dbg_dir = dbg_build / "generated/wasm32-vm"
            dbg_dir.mkdir(parents=True)
            (dbg_dir / "layout.json").write_text(
                json.dumps({"pointer_size": 4, "sizes": {"JSValue": 8, "JSString": 24}}) + "\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(dbg_build), "ON")

            hdr_build = root / "wasm-hdr"
            hdr_dir = hdr_build / "generated/wasm32-vm"
            hdr_dir.mkdir(parents=True)
            (hdr_dir / "interpreter-private-abi.h").write_text(
                "#define QJS_ABI_POINTER_SIZE (4)\n#define QJS_ABI_SIZE_JSString (16)\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(hdr_build), "OFF")
            (hdr_dir / "interpreter-private-abi.h").write_text(
                "#define QJS_ABI_POINTER_SIZE (4)\n#define QJS_ABI_SIZE_JSString (24)\n",
                encoding="utf-8",
            )
            self.assertEqual(mod.detect_debug_build(hdr_build), "ON")


class UnifiedBenchAndChartTests(unittest.TestCase):
    def _load_module(self, name: str, rel_path: str):
        script = Path(__file__).resolve().parents[2] / rel_path
        spec = importlib.util.spec_from_file_location(name, script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod

    def test_run_bench_target_detection_and_parsers(self) -> None:
        mod = self._load_module("run_bench_mod", "vm/tools/common/bench/run_bench.py")

        class Args:
            target = "auto"
            wasi_sdk = None
            wasmtime = None
            binaryen = None
            engine = None
            android_cohort = False
            android_ndk = None

        self.assertEqual(mod.detect_target(Args(), "linux"), "linux")
        self.assertEqual(mod.detect_target(Args(), "darwin"), "macos")
        self.assertEqual(mod.detect_target(Args(), "win32"), "windows")

        wasm_args = Args()
        wasm_args.engine = ["turbo=/tmp/qjs.wasm"]
        self.assertEqual(mod.detect_target(wasm_args, "linux"), "wasm")

        android_args = Args()
        android_args.android_cohort = True
        self.assertEqual(mod.detect_target(android_args, "linux"), "android")

        self.assertEqual(
            mod.parse_peak_rss_mib(" 134217728  maximum resident set size\n", "darwin"), 128.0
        )
        self.assertEqual(mod.parse_peak_rss_mib("QJS_MAXRSS_KB=16384\n", "linux"), 16.0)
        self.assertEqual(
            mod.parse_peak_rss_mib("Maximum resident set size (kbytes): 20480\n", "linux"), 20.0
        )

        v8_score, v8_cases = mod.parse_v8_output(
            "Richards: 3100\nDeltaBlue: 2400\nScore (version 7): 2376.5\n"
        )
        self.assertEqual(v8_score, 2376.5)
        self.assertEqual(v8_cases["Richards"], 3100.0)

        micro = mod.parse_micro56_output(
            " TEST N TIME (ns)\n empty_loop 200000 10.00\n prop_read 50000 40.00\n total 50.00\n"
        )
        self.assertEqual(micro["case_count"], 2)
        self.assertEqual(micro["geomean_ns_per_op"], 20.0)
        self.assertEqual(micro["total_ns"], 50.0)

    def test_wasm_bench_parsers_and_manifests(self) -> None:
        mod = self._load_module("bench_wasm32_mod", "vm/tools/wasm/bench_wasm32.py")
        # Minimal valid wasm binary: magic + version + section 10 (code, 3 bytes)
        wasm_blob = b"\x00asm\x01\x00\x00\x00\x0a\x03\x00\x00\x00"
        self.assertEqual(mod.parse_wasm_sections(wasm_blob), {10: 3})

        for wl in mod.JETSTREAM11_WORKLOADS:
            kind, case = mod.load_jetstream_case(wl)
            self.assertIn(kind, ("jet10", "extra8"))
            self.assertEqual(case["name"], wl)

        self.assertEqual(
            mod.parse_jetstream_ms(
                'JETSTREAM10_RESULT {"name":"Air","cold_ms":50.0,"samples_ms":[40.0,44.0]}\n',
                "Air",
            ),
            42.0,
        )
        self.assertEqual(
            mod.parse_jetstream_ms(
                'DONE {"name":"js-tokens","cold":{"body_ms":10},"samples":[{"body_ms":8},{"body_ms":12}]}\n',
                "js-tokens",
            ),
            10.0,
        )

    def test_readme_svg_charts_are_fresh(self) -> None:
        script = Path(__file__).resolve().parent / "generate_readme_charts.py"
        proc = subprocess.run(
            [sys.executable, "-B", str(script), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
