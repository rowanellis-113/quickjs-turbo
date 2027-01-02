#!/usr/bin/env python3
"""Unit tests for QuickJS-Turbo CI verification helpers."""

from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import shutil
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
import turbo_history
import verify_elf_sdk
import verify_pe_imports
import verify_sdk_receipt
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
    with payload_file.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(payload))
    with impl.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(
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
            + "\n"
        )
    if os.name == "nt":
        runner = tmp / "run-test262.cmd"
        runner.write_text(
            f'@echo off\r\n"{sys.executable}" -B "{impl}" %*\r\n',
            encoding="utf-8",
        )
        return runner
    runner = tmp / "run-test262"
    with runner.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(f'#!/bin/sh\nexec "{sys.executable}" -B "{impl}" "$@"\n')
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
            with (tmp / "test262.conf").open("w", encoding="utf-8", newline="\n") as fh:
                fh.write("[config]\n")
            with (tmp / "test262_errors.txt").open("w", encoding="utf-8", newline="\n") as fh:
                fh.write(
                    "\n".join(
                        [
                            "test262/test/known/a.js:1: TypeError: err",
                            "test262/test/known/b.js:2: strict mode: TypeError: err",
                            "test262/test/known/fixed_target.js:3: TypeError: old",
                        ]
                    )
                    + "\n"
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
                    "--exclude-config",
                    "test262-fast.conf",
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
            self.assertIn("-x", loaded["command"])
            self.assertIn("test262-fast.conf", loaded["command"])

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

    def test_optimization_coverage_tjit_guards(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        asm_trace = (repo_root / "vm" / "tests" / "common" / "trace_optimization_asm.py").read_text(
            encoding="utf-8"
        )
        self.assertIn('env["QJS_BASELINE_JIT"] = "0"', asm_trace)

        tests_cmake = (repo_root / "vm" / "cmake" / "common" / "InterpreterTests.cmake").read_text(
            encoding="utf-8"
        )
        self.assertIn("NAME tjit-t1-test262-fast", tests_cmake)
        self.assertIn("ci/verify_test262.py", tests_cmake)
        self.assertIn("--exclude-config test262-fast.conf", tests_cmake)

        opt_yml = (repo_root / ".github" / "workflows" / "optimization.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("-E '^(interpreter-optimization-fuzz|upstream-test-std)$'", opt_yml)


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
        with (root / "VERSION").open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(f"{version}\n")
        with (cmake_dir / "QuickJSUpstreamPin.cmake").open(
            "w", encoding="utf-8", newline="\n"
        ) as fh:
            fh.write(
                "\n".join(
                    [
                        'set(QJS_UPSTREAM_REVISION "bf8988fc401e737f9946cd10a3463b48aab0fd7e")',
                        f'set(QJS_UPSTREAM_VERSION "{upstream_version}")',
                    ]
                )
                + "\n"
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

    def test_validate_doc_upstream_pins_catches_stale_docs(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            vm_dir = self._make_vm_tree(Path(td) / "vm", "0.18.0-turbo.1", "0.18.0")
            arch_dir = vm_dir / "docs" / "architecture" / "common"
            arch_dir.mkdir(parents=True)
            (arch_dir / "FORMAT.md").write_text(
                "The 19 pinned QuickJS-NG `0.17.0` upstream inputs.\n", encoding="utf-8"
            )
            self.assertEqual(release_version.main(["--vm-root", str(vm_dir)]), 1)
            (arch_dir / "FORMAT.md").write_text(
                "The 19 pinned QuickJS-NG `0.18.0` upstream inputs.\n", encoding="utf-8"
            )
            self.assertEqual(release_version.main(["--vm-root", str(vm_dir)]), 0)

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
        self.assertEqual(
            build_android_ndk.ABI_METADATA["arm64-v8a"]["expected_backend"], "ANDROID_ARM64"
        )
        self.assertTrue(build_android_ndk.ABI_METADATA["arm64-v8a"]["is_64bit"])
        self.assertEqual(
            build_android_ndk.ABI_METADATA["x86_64"]["expected_backend"], "ANDROID_X86_64"
        )
        self.assertTrue(build_android_ndk.ABI_METADATA["x86_64"]["is_64bit"])
        for abi in ("armeabi-v7a", "x86"):
            self.assertEqual(build_android_ndk.ABI_METADATA[abi]["expected_backend"], "PORTABLE")

    def test_find_ndk_validates_toolchain_file(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            ndk = Path(td) / "ndk"
            tc = ndk / "build/cmake/android.toolchain.cmake"
            tc.parent.mkdir(parents=True)
            with tc.open("w", encoding="utf-8", newline="\n") as fh:
                fh.write("# mock toolchain\n")
            self.assertEqual(build_android_ndk.find_ndk(ndk), ndk.resolve())
            with self.assertRaises(FileNotFoundError):
                build_android_ndk.find_ndk(Path(td) / "missing")
            with patch.dict(os.environ, {}, clear=True):
                with self.assertRaises(FileNotFoundError):
                    build_android_ndk.find_ndk(None)

    def test_linux_build_peers_5way_cohort_excludes_node_jitless(self) -> None:
        bench_dir = Path(__file__).resolve().parents[1] / "tools/common/bench"
        script = bench_dir / "linux-build-peers.py"
        spec = importlib.util.spec_from_file_location("linux_build_peers_mod", script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            out_dir = root / "peers-out"
            qjs_tjit = root / "qjs-turbo-tjit"
            qjs_tvm = root / "qjs-turbo-tvm"
            qjs_port = root / "qjs-portable"
            qjs_bel = root / "qjs-bellard"
            qjs_ng = root / "qjs-ng"
            qjs_android = root / "qjs-android"
            for bin_path in (qjs_tjit, qjs_tvm, qjs_port, qjs_bel, qjs_ng, qjs_android):
                bin_path.write_bytes(b"\x7fELF-mock-" + bin_path.name.encode("ascii"))

            with patch.object(mod, "host_elf_machine", return_value=183):
                # Node --jitless flags (--fetch-node / --node) are removed and rejected
                with self.assertRaises(SystemExit):
                    mod.main(
                        [
                            "--output",
                            str(out_dir),
                            "--qjs-tjit",
                            str(qjs_tjit),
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
                            "--qjs-tjit",
                            str(qjs_tjit),
                            "--node",
                            str(qjs_tjit),
                            "--skip-primjs",
                            "--skip-hermes",
                        ]
                    )
                rc = mod.main(
                    [
                        "--output",
                        str(out_dir),
                        "--android-cohort",
                        "--qjs-tjit",
                        str(qjs_tjit),
                        "--qjs-tvm",
                        str(qjs_tvm),
                        "--qjs-portable",
                        str(qjs_port),
                        "--qjs-bellard",
                        str(qjs_bel),
                        "--qjs-ng",
                        str(qjs_ng),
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
            self.assertEqual(
                names, ["turbo-tjit", "turbo-tvm", "portable", "bellard", "ng", "android"]
            )
            self.assertIn("bellard", kinds)
            self.assertNotIn("node", kinds)
            self.assertNotIn("node", names)

            # Verify linux-peers.py and linux-selected.py exclude node and support bellard
            for fname in ("linux-peers.py", "linux-selected.py"):
                p_src = (bench_dir / fname).read_text(encoding="utf-8")
                self.assertNotIn('"--jitless"', p_src)
                self.assertIn('"bellard"', p_src)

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

    def test_android_arm64_jit_x18_gate_and_pregen_baseline_jit_contract(self) -> None:
        vm_root = Path(__file__).resolve().parents[1]
        script = vm_root / "tools/arm64/android/prepare_android_arm64.py"
        spec = importlib.util.spec_from_file_location("prepare_android_arm64_jit_mod", script)
        assert spec is not None and spec.loader is not None
        prep_mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(prep_mod)

        # 1. Real vm/src/arm64/common/jit/* must pass x18/A64_X18 ShadowCallStack audit.
        verified = prep_mod.verify_jit_no_x18(vm_root)
        self.assertIn("src/arm64/common/jit/tjit_abi_aarch64.h", verified)
        self.assertGreaterEqual(len(verified), 7)

        # 2. Negative controls: reject x18/w18 asm operand, A64_X18 emission, or missing mask.
        with tempfile.TemporaryDirectory() as td:
            fake_vm = Path(td) / "vm"
            jit_dir = fake_vm / "src/arm64/common/jit"
            jit_dir.mkdir(parents=True)
            abi_h = jit_dir / "tjit_abi_aarch64.h"
            abi_h.write_text(
                "enum { A64_X18 = 18 };\n#define A64_TJIT_FORBIDDEN_GPR_MASK (1u << A64_X18)\n",
                encoding="utf-8",
            )
            emit_inc = jit_dir / "tjit_aarch64_tier1.inc"
            emit_inc.write_text("/* x18 reserved in comment */ int ok = 1;\n", encoding="utf-8")
            self.assertEqual(len(prep_mod.verify_jit_no_x18(fake_vm)), 2)

            emit_inc.write_text(
                "void bad(void) { a64_movz(c, 1, A64_X18, 0, 0); }\n", encoding="utf-8"
            )
            with self.assertRaisesRegex(ValueError, "A64_X18"):
                prep_mod.verify_jit_no_x18(fake_vm)

            emit_inc.write_text('void bad2(void) { __asm__("mov x0, x18"); }\n', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "A64_X18|x18"):
                # Note: string literal stripped, test bare token outside quotes too:
                emit_inc.write_text("int w18 = 0;\n", encoding="utf-8")
                prep_mod.verify_jit_no_x18(fake_vm)

            emit_inc.write_text("int ok = 1;\n", encoding="utf-8")
            abi_h.write_text("#define A64_TJIT_FORBIDDEN_GPR_MASK 0u\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "A64_TJIT_FORBIDDEN_GPR_MASK"):
                prep_mod.verify_jit_no_x18(fake_vm)

        # 3. build_android_ndk.py --baseline-jit=ON warns and disables JIT on PORTABLE-only invocation.
        with tempfile.TemporaryDirectory() as td:
            ndk = Path(td) / "ndk"
            llvm_bin = ndk / "toolchains/llvm/prebuilt/linux-x86_64/bin"
            llvm_bin.mkdir(parents=True)
            (ndk / "build/cmake").mkdir(parents=True)
            (ndk / "build/cmake/android.toolchain.cmake").write_text("# mock\n", encoding="utf-8")
            seen_cmds: list[list[str]] = []

            def fake_run(argv, **kwargs):
                seen_cmds.append([str(x) for x in argv])
                raise RuntimeError("STOP_AFTER_CONFIGURE")

            stderr_buf = io.StringIO()
            with (
                patch.object(build_android_ndk, "run", side_effect=fake_run),
                contextlib.redirect_stderr(stderr_buf),
            ):
                with self.assertRaisesRegex(RuntimeError, "STOP_AFTER_CONFIGURE"):
                    build_android_ndk.main(
                        [
                            "--ndk",
                            str(ndk),
                            "--build",
                            str(Path(td) / "b"),
                            "--out",
                            str(Path(td) / "o"),
                            "--abis",
                            "armeabi-v7a",
                            "--baseline-jit",
                            "ON",
                        ]
                    )
            self.assertIn("WARNING: --baseline-jit=ON requested", stderr_buf.getvalue())
            self.assertEqual(len(seen_cmds), 1)
            self.assertIn("-DQJS_BASELINE_JIT=OFF", seen_cmds[0])

        # 4. Pregen.cmake must enforce baseline_jit agreement between bundle and build.
        cmake_exe = shutil.which("cmake")
        if cmake_exe:
            with tempfile.TemporaryDirectory() as td:
                root = Path(td)
                bundle = root / "bundles/android_arm64"
                (bundle / "generated/abi").mkdir(parents=True)
                marker = b"/* android arm64 fixture */\n"
                abi_hdr = b"#define QJS_ABI_SIZE_JSString (24)\n"
                (bundle / "fixture.inc").write_bytes(marker)
                (bundle / "generated/abi/interpreter-private-abi.h").write_bytes(abi_hdr)
                manifest = {
                    "schema": 1,
                    "upstream_revision": "test",
                    "property_ic": "ON",
                    "realm_isolation": "ON",
                    "baseline_jit": "ON",
                    "debug_build": "OFF",
                    "files": {
                        "fixture.inc": hashlib.sha256(marker).hexdigest(),
                        "generated/abi/interpreter-private-abi.h": hashlib.sha256(
                            abi_hdr
                        ).hexdigest(),
                    },
                }
                (bundle / "PREGEN-MANIFEST.json").write_text(json.dumps(manifest), encoding="utf-8")
                script_cm = root / "check_pregen_jit.cmake"
                script_cm.write_text(
                    "cmake_minimum_required(VERSION 3.20)\n"
                    f'set(QJS_PREGEN_DIR "{(root / "bundles").as_posix()}")\n'
                    "set(QJS_UPSTREAM_REVISION test)\n"
                    "set(QJS_PROPERTY_IC ON)\n"
                    "set(QJS_REALM_ISOLATION ON)\n"
                    f'include("{(vm_root / "cmake/common/Pregen.cmake").as_posix()}")\n'
                    "qjs_load_pregen_bundle(android_arm64)\n",
                    encoding="utf-8",
                )
                ok_run = subprocess.run(
                    [
                        cmake_exe,
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DQJS_BASELINE_JIT=ON",
                        "-P",
                        str(script_cm),
                    ],
                    cwd=root,
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(ok_run.returncode, 0, ok_run.stderr)
                bad_run = subprocess.run(
                    [
                        cmake_exe,
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DQJS_BASELINE_JIT=OFF",
                        "-P",
                        str(script_cm),
                    ],
                    cwd=root,
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(bad_run.returncode, 0)
                self.assertIn("QJS_BASELINE_JIT=OFF does not match pregen bundle", bad_run.stderr)

    def test_android_x86_64_adapt_and_archive_pic_gate(self) -> None:
        vm_root = Path(__file__).resolve().parents[1]
        adapt_script = vm_root / "tools/x86/android/adapt_android.py"
        spec = importlib.util.spec_from_file_location("adapt_android_mod", adapt_script)
        assert spec is not None and spec.loader is not None
        adapt_mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(adapt_mod)

        # 1. adapt_c_text rewrites GCC noipa -> noinline, strips static tls_model, preserves ELF section.
        sample_c = (
            '__attribute__((noipa, section(".text.hot"))) static void f(void) {}\n'
            'static __thread __attribute__((tls_model("local-exec"))) int tls_a;\n'
            'static _Thread_local __attribute__((tls_model("initial-exec"), aligned(64))) int tls_b;\n'
            "#if defined(__linux__) && defined(__x86_64__)\nint ok = 1;\n#endif\n"
        )
        adapted = adapt_mod.adapt_c_text(sample_c)
        self.assertIn("noinline", adapted)
        self.assertNotIn("noipa", adapted)
        self.assertIn('section(".text.hot")', adapted)
        self.assertNotIn("tls_model", adapted)
        self.assertIn(
            "(defined(__linux__) || defined(__ANDROID__)) && defined(__x86_64__)", adapted
        )

        # 2. Real JIT headers + clean generated ASM pass verify_asm_and_jit_pic_clean; segment/static TLS fails.
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td) / "out"
            out_dir.mkdir(parents=True)
            for asm_name in (
                "quickjs-linux-vm.S",
                "quickjs-linux-bridges.S",
                "quickjs-linux-entry.S",
            ):
                (out_dir / asm_name).write_text(
                    ".text\n.globl JS_FrameInterp\nJS_FrameInterp:\n  ret\n",
                    encoding="utf-8",
                )
            asm_hashes, jit_verified = adapt_mod.verify_asm_and_jit_pic_clean(vm_root, out_dir)
            self.assertEqual(len(asm_hashes), 3)
            self.assertIn("src/common/jit/tjit.inc", jit_verified)
            self.assertIn("src/common/jit/rjit.inc", jit_verified)

            for bad_asm in (
                "  movq %fs:0, %rax\n",
                "  leaq foo@TPOFF(%rax), %rcx\n",
                "  movq bar@GOTTPOFF(%rip), %rax\n",
            ):
                (out_dir / "quickjs-linux-vm.S").write_text(bad_asm, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "Forbidden static/segment TLS"):
                    adapt_mod.verify_asm_and_jit_pic_clean(vm_root, out_dir)

        # 3. x86_64 ELF relocation gate accepts PIC/TLSLD/DTPOFF32 and rejects static-TLS & 32-bit abs.
        clean_readelf = (
            "000000000010 000500000004 R_X86_64_PLT32   0000 __tls_get_addr - 4\n"
            "000000000018 000600000014 R_X86_64_TLSLD   0000 rjit_tls - 4\n"
            "000000000020 000600000015 R_X86_64_DTPOFF32 0000 rjit_tls + 0\n"
            "000000000028 000700000002 R_X86_64_PC32    0000 helper - 4\n"
            "000000000030 00080000002a R_X86_64_REX_GOTPCRELX 0000 sym - 4\n"
        )
        self.assertEqual(build_android_ndk.find_forbidden_x86_64_relocs(clean_readelf), [])
        for bad_rel in (
            "R_X86_64_TPOFF32",
            "R_X86_64_TPOFF64",
            "R_X86_64_GOTTPOFF",
            "R_X86_64_32",
            "R_X86_64_32S",
        ):
            self.assertEqual(
                build_android_ndk.find_forbidden_x86_64_relocs(f"0000 0001 {bad_rel} 0000 sym\n"),
                [bad_rel],
            )

        # 4. Pregen.cmake enforces baseline_jit agreement for android_x86_64 bundles.
        cmake_exe = shutil.which("cmake")
        if cmake_exe:
            with tempfile.TemporaryDirectory() as td:
                root = Path(td)
                bundle = root / "bundles/android_x86_64"
                (bundle / "generated/android-x86-abi").mkdir(parents=True)
                marker = b"/* android x86_64 fixture */\n"
                abi_hdr = b"#define QJS_ABI_SIZE_JSString (24)\n"
                (bundle / "fixture.inc").write_bytes(marker)
                (bundle / "generated/android-x86-abi/interpreter-private-abi.h").write_bytes(
                    abi_hdr
                )
                manifest = {
                    "schema": 1,
                    "upstream_revision": "test",
                    "property_ic": "ON",
                    "realm_isolation": "ON",
                    "baseline_jit": "ON",
                    "debug_build": "OFF",
                    "files": {
                        "fixture.inc": hashlib.sha256(marker).hexdigest(),
                        "generated/android-x86-abi/interpreter-private-abi.h": hashlib.sha256(
                            abi_hdr
                        ).hexdigest(),
                    },
                }
                (bundle / "PREGEN-MANIFEST.json").write_text(json.dumps(manifest), encoding="utf-8")
                script_cm = root / "check_pregen_x86_64_jit.cmake"
                script_cm.write_text(
                    "cmake_minimum_required(VERSION 3.20)\n"
                    f'set(QJS_PREGEN_DIR "{(root / "bundles").as_posix()}")\n'
                    "set(QJS_UPSTREAM_REVISION test)\n"
                    "set(QJS_PROPERTY_IC ON)\n"
                    "set(QJS_REALM_ISOLATION ON)\n"
                    f'include("{(vm_root / "cmake/common/Pregen.cmake").as_posix()}")\n'
                    "qjs_load_pregen_bundle(android_x86_64)\n",
                    encoding="utf-8",
                )
                ok_run = subprocess.run(
                    [
                        cmake_exe,
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DQJS_BASELINE_JIT=ON",
                        "-P",
                        str(script_cm),
                    ],
                    cwd=root,
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(ok_run.returncode, 0, ok_run.stderr)
                bad_run = subprocess.run(
                    [
                        cmake_exe,
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DQJS_BASELINE_JIT=OFF",
                        "-P",
                        str(script_cm),
                    ],
                    cwd=root,
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(bad_run.returncode, 0)
                self.assertIn("QJS_BASELINE_JIT=OFF does not match pregen bundle", bad_run.stderr)

    def test_macos_x86_64_and_arm64_pregen_baseline_jit_contract(self) -> None:
        vm_root = Path(__file__).resolve().parents[1]
        cm_text = " ".join((vm_root / "CMakeLists.txt").read_text(encoding="utf-8").split())
        self.assertIn('QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_X86_64"', cm_text)
        self.assertIn('QJS_FRAME_BACKEND_EFFECTIVE STREQUAL "MACOS_ARM64"', cm_text)
        self.assertIn('CMAKE_SYSTEM_NAME STREQUAL "Darwin"', cm_text)

        cmake_exe = shutil.which("cmake")
        if not cmake_exe:
            return
        for slug, abi_dir in (
            ("macos_x86_64", "generated/macos-abi"),
            ("macos_arm64", "generated/aarch64-vm"),
        ):
            with tempfile.TemporaryDirectory() as td:
                root = Path(td)
                bundle = root / "bundles" / slug
                (bundle / abi_dir).mkdir(parents=True)
                marker = f"/* {slug} jit fixture */\n".encode("utf-8")
                abi_hdr = b"#define QJS_ABI_SIZE_JSString (24)\n"
                (bundle / "fixture.inc").write_bytes(marker)
                (bundle / abi_dir / "interpreter-private-abi.h").write_bytes(abi_hdr)
                manifest = {
                    "schema": 1,
                    "upstream_revision": "test",
                    "property_ic": "ON",
                    "realm_isolation": "ON",
                    "baseline_jit": "ON",
                    "debug_build": "OFF",
                    "files": {
                        "fixture.inc": hashlib.sha256(marker).hexdigest(),
                        f"{abi_dir}/interpreter-private-abi.h": hashlib.sha256(abi_hdr).hexdigest(),
                    },
                }
                (bundle / "PREGEN-MANIFEST.json").write_text(json.dumps(manifest), encoding="utf-8")
                script_cm = root / f"check_pregen_{slug}_jit.cmake"
                script_cm.write_text(
                    "cmake_minimum_required(VERSION 3.20)\n"
                    f'set(QJS_PREGEN_DIR "{(root / "bundles").as_posix()}")\n'
                    "set(QJS_UPSTREAM_REVISION test)\n"
                    "set(QJS_PROPERTY_IC ON)\n"
                    "set(QJS_REALM_ISOLATION ON)\n"
                    f'include("{(vm_root / "cmake/common/Pregen.cmake").as_posix()}")\n'
                    f"qjs_load_pregen_bundle({slug})\n",
                    encoding="utf-8",
                )
                ok_run = subprocess.run(
                    [
                        cmake_exe,
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DQJS_BASELINE_JIT=ON",
                        "-P",
                        str(script_cm),
                    ],
                    cwd=root,
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(ok_run.returncode, 0, ok_run.stderr)
                bad_run = subprocess.run(
                    [
                        cmake_exe,
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DQJS_BASELINE_JIT=OFF",
                        "-P",
                        str(script_cm),
                    ],
                    cwd=root,
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(bad_run.returncode, 0)
                self.assertIn("QJS_BASELINE_JIT=OFF does not match pregen bundle", bad_run.stderr)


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
        self.assertIsNone(mod.effective_cpu_pin(2, "darwin"))
        self.assertIsNone(mod.effective_cpu_pin(None, "win32"))
        self.assertEqual(mod.effective_cpu_pin(2, "win32"), 2)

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
        spec = importlib.util.spec_from_file_location("qjs_generate_readme_charts", script)
        assert spec and spec.loader
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        self.assertFalse(mod._is_candidate_cohort("v0.18.0-turbo.4", "v0.18.0-turbo.5"))
        self.assertFalse(mod._is_candidate_cohort("v0.18.0-turbo.5", "v0.18.0-turbo.5"))
        self.assertTrue(mod._is_candidate_cohort("v0.18.0-turbo.5", "v0.18.0-turbo.4"))
        self.assertTrue(mod._is_candidate_cohort("v0.18.0-turbo.5-rc.1", "v0.18.0-turbo.5"))
        proc = subprocess.run(
            [sys.executable, "-B", str(script), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        native_svg = (
            Path(__file__).resolve().parents[2]
            / "vm/docs/architecture/common/assets/bench-native-dark.svg"
        ).read_text(encoding="utf-8")
        self.assertNotIn("v0.18.0-turbo.4 candidate", native_svg)

    def test_test262_ic_off_workflow_and_env_forwarding(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        wf_text = (repo_root / ".github" / "workflows" / "test262.yml").read_text(encoding="utf-8")
        m = re.search(r"(?m)^  linux-x86_64-ic-off:\n(.*?)(?:^  \S|\Z)", wf_text, re.S)
        self.assertIsNotNone(m, "linux-x86_64-ic-off job missing from test262.yml")
        job_block = m.group(1)
        self.assertIn("--extra-env QJS_DISABLE_PROPERTY_IC=1", job_block)
        self.assertNotIn("QJS_DISABLE_PROPERTY_IC=1 python3", job_block)

        verifier = repo_root / "vm" / "ci" / "verify_test262.py"
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            (tmp / "test262_errors.txt").write_text("", encoding="utf-8")
            probe_py = tmp / "fake_runner.py"
            probe_py.write_text(
                "import os, sys\n"
                "val = os.environ.get('QJS_DISABLE_PROPERTY_IC', 'unset')\n"
                "print(f'IC_ENV={val}')\n"
                "print('Result: 0/1 errors, 0 excluded, 0 skipped', file=sys.stderr)\n",
                encoding="utf-8",
            )
            if sys.platform.startswith("win"):
                runner = tmp / "fake_runner.cmd"
                runner.write_text(
                    f'@echo off\r\n"{sys.executable}" -B "{probe_py}" %*\r\n',
                    encoding="utf-8",
                )
            else:
                runner = tmp / "fake_runner.sh"
                runner.write_text(
                    f'#!/bin/sh\nexec "{sys.executable}" -B "{probe_py}" "$@"\n',
                    encoding="utf-8",
                )
                runner.chmod(0o755)

            parent_env = dict(os.environ)
            parent_env["QJS_DISABLE_PROPERTY_IC"] = "1"

            # Control 1: default invocation must strip inherited QJS_* from parent env.
            out_default = tmp / "default.json"
            p1 = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(verifier),
                    "--repo-root",
                    str(tmp),
                    "--skip-corpus-pin",
                    "--runner",
                    str(runner),
                    "--name",
                    "default",
                    "--output",
                    str(out_default),
                ],
                env=parent_env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(p1.returncode, 0, p1.stdout + p1.stderr)
            self.assertIn("IC_ENV=unset", (tmp / "default.stdout").read_text(encoding="utf-8"))

            # Control 2: explicit --extra-env must deliver QJS_DISABLE_PROPERTY_IC=1 to child.
            out_ic_off = tmp / "ic-off.json"
            p2 = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(verifier),
                    "--repo-root",
                    str(tmp),
                    "--skip-corpus-pin",
                    "--runner",
                    str(runner),
                    "--extra-env",
                    "QJS_DISABLE_PROPERTY_IC=1",
                    "--name",
                    "ic-off",
                    "--output",
                    str(out_ic_off),
                ],
                env=parent_env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(p2.returncode, 0, p2.stdout + p2.stderr)
            self.assertIn("IC_ENV=1", (tmp / "ic-off.stdout").read_text(encoding="utf-8"))

    def test_stability_wrapper_enforces_exit_code_and_marker(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        wrapper = repo_root / "vm" / "tests" / "common" / "stability" / "run_stability_test.py"
        marker = r"STABILITY_SOAK_MEMORY_OK.*drift_pct=.*live=0 bytes=0"

        # 1. Valid marker + non-zero exit code 23 -> MUST fail with 23.
        p_nz = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--expect-regex",
                marker,
                "--",
                sys.executable,
                "-c",
                "import sys; print('STABILITY_SOAK_MEMORY_OK drift_pct=0.00 live=0 bytes=0'); sys.exit(23)",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(p_nz.returncode, 23, p_nz.stdout + p_nz.stderr)

        # 2. Exit code 0 + missing marker -> MUST fail non-zero.
        p_miss = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--expect-regex",
                marker,
                "--",
                sys.executable,
                "-c",
                "print('WRONG_OUTPUT')",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(p_miss.returncode, 0, p_miss.stdout + p_miss.stderr)

        # 3. Exit code 0 + valid marker -> MUST pass.
        p_ok = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--expect-regex",
                marker,
                "--",
                sys.executable,
                "-c",
                "print('STABILITY_SOAK_MEMORY_OK drift_pct=0.00 live=0 bytes=0')",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(p_ok.returncode, 0, p_ok.stdout + p_ok.stderr)

    def test_differential_scripts_reject_mutual_failure_and_empty_output(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        fuzz_script = repo_root / "vm" / "tests" / "common" / "fuzzing" / "fuzz_eval_diff.py"
        eco_script = (
            repo_root / "vm" / "tests" / "common" / "stability" / "test_ecosystem_differential.py"
        )

        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            fail_stub = tmp / "fail_stub.py"
            fail_stub.write_text("import sys; sys.exit(1)\n", encoding="utf-8")
            empty_stub = tmp / "empty_stub.py"
            empty_stub.write_text("import sys; sys.exit(0)\n", encoding="utf-8")
            bare_prefix_stub = tmp / "bare_prefix.py"
            bare_prefix_stub.write_text(
                "import sys; sys.stdout.buffer.write(b'FUZZ_RES:\\n')\n", encoding="utf-8"
            )
            ok_lf_stub = tmp / "ok_lf.py"
            ok_lf_stub.write_text(
                "import re, sys\n"
                "m = re.search(r'fuzz_(\\d+)\\.js$', sys.argv[1])\n"
                "seed = m.group(1) if m else '0'\n"
                "sys.stdout.buffer.write(f'FUZZ_RES:seed={seed}|1|2|3|4|5\\n'.encode())\n",
                encoding="utf-8",
            )
            ok_crlf_stub = tmp / "ok_crlf.py"
            ok_crlf_stub.write_text(
                "import re, sys\n"
                "m = re.search(r'fuzz_(\\d+)\\.js$', sys.argv[1])\n"
                "seed = m.group(1) if m else '0'\n"
                "sys.stdout.buffer.write(f'FUZZ_RES:seed={seed}|1|2|3|4|5\\r\\n'.encode())\n",
                encoding="utf-8",
            )
            ok_diff_stub = tmp / "ok_diff.py"
            ok_diff_stub.write_text(
                "import re, sys\n"
                "m = re.search(r'fuzz_(\\d+)\\.js$', sys.argv[1])\n"
                "seed = m.group(1) if m else '0'\n"
                "sys.stdout.buffer.write(f'FUZZ_RES:seed={seed}|9|8|7|6|5\\n'.encode())\n",
                encoding="utf-8",
            )

            def cmd_for(stub: Path) -> str:
                return f'"{sys.executable}" -B "{stub}"'

            # Mutual exit 1 -> fuzz_eval_diff MUST fail.
            r1 = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(fuzz_script),
                    "--candidate",
                    cmd_for(fail_stub),
                    "--reference",
                    cmd_for(fail_stub),
                    "--count",
                    "3",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(r1.returncode, 0, r1.stdout + r1.stderr)

            # Mutual exit 0 + empty stdout -> fuzz_eval_diff MUST fail.
            r2 = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(fuzz_script),
                    "--candidate",
                    cmd_for(empty_stub),
                    "--reference",
                    cmd_for(empty_stub),
                    "--count",
                    "3",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(r2.returncode, 0, r2.stdout + r2.stderr)

            # Mutual bare prefix `FUZZ_RES:` without structured payload -> MUST fail.
            r_bare = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(fuzz_script),
                    "--candidate",
                    cmd_for(bare_prefix_stub),
                    "--reference",
                    cmd_for(bare_prefix_stub),
                    "--count",
                    "2",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(r_bare.returncode, 0, r_bare.stdout + r_bare.stderr)

            # LF vs CRLF line ending difference -> raw byte check MUST fail.
            r_crlf = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(fuzz_script),
                    "--candidate",
                    cmd_for(ok_lf_stub),
                    "--reference",
                    cmd_for(ok_crlf_stub),
                    "--count",
                    "2",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(r_crlf.returncode, 0, r_crlf.stdout + r_crlf.stderr)

            # Single-sided mismatch -> fuzz_eval_diff MUST fail.
            r3 = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(fuzz_script),
                    "--candidate",
                    cmd_for(ok_lf_stub),
                    "--reference",
                    cmd_for(ok_diff_stub),
                    "--count",
                    "2",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(r3.returncode, 0, r3.stdout + r3.stderr)

            # Non-positive --count -> fuzz_eval_diff MUST fail.
            for bad_count in ("0", "-2"):
                r_bad = subprocess.run(
                    [
                        sys.executable,
                        "-B",
                        str(fuzz_script),
                        "--candidate",
                        cmd_for(ok_lf_stub),
                        "--reference",
                        cmd_for(ok_lf_stub),
                        "--count",
                        bad_count,
                    ],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertNotEqual(r_bad.returncode, 0, r_bad.stdout + r_bad.stderr)

            # Matching valid structured payload bytes -> fuzz_eval_diff MUST pass.
            r_ok = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(fuzz_script),
                    "--candidate",
                    cmd_for(ok_lf_stub),
                    "--reference",
                    cmd_for(ok_lf_stub),
                    "--count",
                    "2",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)

            # Mutual exit 0 + empty stdout -> ecosystem diff MUST fail.
            e_empty = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(eco_script),
                    "--candidate",
                    cmd_for(empty_stub),
                    "--reference",
                    cmd_for(empty_stub),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(e_empty.returncode, 0, e_empty.stdout + e_empty.stderr)

            # LF vs CRLF raw byte mismatch -> ecosystem diff MUST fail.
            e_crlf = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(eco_script),
                    "--candidate",
                    cmd_for(ok_lf_stub),
                    "--reference",
                    cmd_for(ok_crlf_stub),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(e_crlf.returncode, 0, e_crlf.stdout + e_crlf.stderr)

            # Matching non-empty raw bytes -> ecosystem diff MUST pass.
            e_ok = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(eco_script),
                    "--candidate",
                    cmd_for(ok_lf_stub),
                    "--reference",
                    cmd_for(ok_lf_stub),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(e_ok.returncode, 0, e_ok.stdout + e_ok.stderr)

    def test_stability_and_wasi_pr_workflow_contracts(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        stab_wf = (repo_root / ".github" / "workflows" / "stability.yml").read_text(
            encoding="utf-8"
        )
        # P2-04: never expand workflow_dispatch inputs directly inside run: shell scripts.
        in_run = False
        run_indent = 0
        for lineno, line in enumerate(stab_wf.splitlines(), 1):
            stripped = line.lstrip()
            indent = len(line) - len(stripped)
            if re.match(r"run:\s*\|", stripped):
                in_run = True
                run_indent = indent
                continue
            if in_run:
                if stripped and indent <= run_indent:
                    in_run = False
                elif "${{ inputs." in line or "${{ github.event.inputs." in line:
                    self.fail(f"Direct input expansion in stability.yml run block line {lineno}")

        # P1-02: sanitizer job must run exhaustive OOM sweep.
        m_san = re.search(r"(?m)^  sanitizers-and-gc-stress:\n(.*?)(?:^  \S|\Z)", stab_wf, re.S)
        self.assertIsNotNone(m_san)
        self.assertIn('QJS_OOM_SWEEP_FULL: "1"', m_san.group(1))

        # P2-01 (round 2): arbitrary-precision input validators must reject 64-bit overflow & bad bounds.
        py_snippets = [
            m.group(1) or m.group(2)
            for m in re.finditer(r"""python3? -c (?:'([^']+)'|"([^"]+)")""", stab_wf)
        ]
        scale_validators = [s for s in py_snippets if "SOAK_SCALE_INPUT" in s]
        fuzz_validators = [s for s in py_snippets if "FUZZ_COUNT_INPUT" in s]
        self.assertEqual(
            len(scale_validators),
            3,
            f"Expected 3 SOAK_SCALE_INPUT validators, found {len(scale_validators)}",
        )
        self.assertEqual(
            len(fuzz_validators),
            1,
            f"Expected 1 FUZZ_COUNT_INPUT validator, found {len(fuzz_validators)}",
        )
        for scale_validator in scale_validators:
            for val, should_pass in (
                ("1", True),
                ("6", True),
                ("100", True),
                ("0", False),
                ("-1", False),
                ("01", False),
                ("101", False),
                ("9223372036854775808", False),
                ("9999999999999999999999999999", False),
                ("1; id", False),
            ):
                env = dict(os.environ, SOAK_SCALE_INPUT=val)
                p = subprocess.run(
                    [sys.executable, "-c", scale_validator],
                    env=env,
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(p.returncode == 0, should_pass, f"soak_scale={val!r}: {p.stderr}")
        fuzz_validator = fuzz_validators[0]
        for val, should_pass in (
            ("1", True),
            ("200", True),
            ("50000", True),
            ("0", False),
            ("-5", False),
            ("0200", False),
            ("50001", False),
            ("9223372036854775808", False),
            ("9999999999999999999999999999", False),
            ("200 && uname", False),
        ):
            env = dict(os.environ, FUZZ_COUNT_INPUT=val)
            p = subprocess.run(
                [sys.executable, "-c", fuzz_validator],
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(p.returncode == 0, should_pass, f"fuzz_count={val!r}: {p.stderr}")

        # Verify all 8 platforms are wired into stability.yml with exhaustive OOM sweep.
        for expected_job in (
            "native-and-debug-soak",
            "windows-stability",
            "macos-stability",
            "android-arm64-stability",
            "sanitizers-and-gc-stress",
            "differential-and-libfuzzer",
            "wasm32-stability",
        ):
            self.assertIn(f"\n  {expected_job}:\n", stab_wf)
        for expected_backend in (
            "LINUX_X86_64",
            "LINUX_AARCH64",
            "WIN_X86_64",
            "MACOS_X86_64",
            "MACOS_ARM64",
            "ANDROID_ARM64",
            "WASM32_TURBO",
        ):
            self.assertIn(expected_backend, stab_wf)

        # P1-01 & P2-01 (audit): WASI L2 job must forward env vars into Wasmtime, assert
        # effective == WASM32_TURBO, and verify mode=full + scale=2 markers on ctest output.
        m_wasi_l2 = re.search(r"(?m)^  wasm32-stability:\n(.*?)(?:^  \S|\Z)", stab_wf, re.S)
        self.assertIsNotNone(m_wasi_l2)
        wasi_l2 = m_wasi_l2.group(1)
        self.assertIn("--env;QJS_OOM_SWEEP_FULL=1;--env;QJS_SOAK_SCALE=2", wasi_l2)
        self.assertIn('assert d["effective"] == "WASM32_TURBO"', wasi_l2)
        self.assertIn("STABILITY_OOM_SWEEP_OK mode=full", wasi_l2)
        self.assertIn(
            "STABILITY_SOAK_MEMORY_OK backend=WASM32_TURBO scale=2 contexts=500 rounds=600",
            wasi_l2,
        )

        # P2-02: PR WASI job in ci.yml must build and filter all 7 stability targets with --no-tests=error.
        ci_wf = (repo_root / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        m_wasi = re.search(
            r"Build WASM32_TURBO & run WASI CTest regression suite(.*?)Verify zero-Python Pregen",
            ci_wf,
            re.S,
        )
        self.assertIsNotNone(m_wasi)
        wasi_block = m_wasi.group(1)
        self.assertIn("--no-tests=error", wasi_block)
        for target in (
            "stability-oom-sweep",
            "stability-soak-memory",
            "stability-fault-recovery",
            "stability-mt-runtime",
            "stability-bytecode-roundtrip",
            "stability-fuzz-bytecode-read",
            "stability-fuzz-regexp-json",
        ):
            self.assertIn(target, wasi_block)

    def test_perf_site_render_gate_and_negative_controls(self):
        repo_root = Path(__file__).resolve().parents[2]
        ci_wf = (repo_root / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        pages_wf = (repo_root / ".github" / "workflows" / "pages.yml").read_text(encoding="utf-8")
        self.assertIn("python -B vm/ci/check_release_peers.py", ci_wf)
        self.assertIn("actions/setup-node@v7", pages_wf)
        self.assertIn("python3 vm/ci/check_release_peers.py", pages_wf)

        script = repo_root / "vm" / "ci" / "check_release_peers.py"
        app_js = repo_root / "perf-site" / "app.js"
        site_data = repo_root / "perf-site" / "data" / "benchmarks.json"

        # Positive control: current perf-site/app.js + benchmarks.json MUST pass rendered DOM check.
        res0 = subprocess.run(
            [sys.executable, "-B", str(script)],
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        self.assertEqual(res0.returncode, 0, res0.stderr)
        self.assertIn("rendered perf-site DOM", res0.stdout)

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            # Negative control 1: / 1024 -> / 1000 produces wrong +15.1 KiB badge and MUST be rejected.
            bad_app = tmp_dir / "app_bad_badge.js"
            orig_app = app_js.read_text(encoding="utf-8")
            mutated_app = orig_app.replace(
                "(turboSize.opt_oz_gzip9_bytes - portSize.opt_oz_gzip9_bytes) / 1024",
                "(turboSize.opt_oz_gzip9_bytes - portSize.opt_oz_gzip9_bytes) / 1000",
                1,
            )
            self.assertNotEqual(orig_app, mutated_app)
            bad_app.write_text(mutated_app, encoding="utf-8")
            res1 = subprocess.run(
                [sys.executable, "-B", str(script), "--app-js", str(bad_app)],
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
            self.assertNotEqual(res1.returncode, 0)
            self.assertIn("Wasm footprint badge mismatch", res1.stderr)

            # Negative control 2: stale 4-cohort history summary MUST be rejected.
            bad_site = tmp_dir / "benchmarks_stale_history.json"
            data = json.loads(site_data.read_text(encoding="utf-8"))
            data["versionHistory"][-1]["summary"] = (
                "Cross-platform Web Framework & Modern-JS fast-path parity: "
                "-2.5% to -4.8% JetStream-17 across all 4 cohorts."
            )
            bad_site.write_text(json.dumps(data), encoding="utf-8")
            res2 = subprocess.run(
                [sys.executable, "-B", str(script), "--site-data", str(bad_site)],
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
            self.assertNotEqual(res2.returncode, 0)
            self.assertIn("latest summary mismatch", res2.stderr)

            # A score from the separate execution-mode test cannot stand in for the full suite.
            data = json.loads(site_data.read_text(encoding="utf-8"))
            linux = data["releaseSuite"]["linux-x86_64"]["engines"]["turbo"]
            linux["score"] = data["releaseComparison"]["linux"]["default"]["score"]
            bad_suite = tmp_dir / "benchmarks_mixed_runs.json"
            bad_suite.write_text(json.dumps(data), encoding="utf-8")
            mismatch = subprocess.run(
                [sys.executable, "-B", str(script), "--site-data", str(bad_suite)],
                capture_output=True,
                text=True,
                encoding="utf-8",
            )
            self.assertNotEqual(mismatch.returncode, 0)
            self.assertIn("generate_release_suite.py", mismatch.stderr)

            # Release notes generator must embed curated notes for current vm/VERSION when present.
            notes_out = tmp_dir / "release-notes.md"
            res3 = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "vm" / "ci" / "release_version.py"),
                    "--write-release-notes",
                    str(notes_out),
                    "--git-sha",
                    "deadbeef",
                ],
                capture_output=True,
                text=True,
                encoding="utf-8",
            )
            self.assertEqual(res3.returncode, 0, res3.stderr)
            notes_text = notes_out.read_text(encoding="utf-8")
            self.assertIn("## Highlights in `v0.18.0-turbo.6`", notes_text)
            self.assertNotIn("Draft release notes", notes_text)
            self.assertIn("v0.18.0-turbo.5...v0.18.0-turbo.6", notes_text)
            self.assertIn("BENCHMARK-turbo.6.md", notes_text)
            self.assertNotIn("](../benchmarks/", notes_text)
            self.assertIn("d7215b0ad3fc2c562e8317fd9bca058fd4863804", notes_text)
            self.assertIn("QJS_TURBO_OPT_JIT_OFF", notes_text)
            self.assertIn("--no-jit", notes_text)
            self.assertIn("QJS_BASELINE_JIT=AUTO", notes_text)
            self.assertIn("WASM32_TURBO", notes_text)

        dbg_wf = (repo_root / ".github" / "workflows" / "debugger.yml").read_text(encoding="utf-8")
        self.assertIn("wasm32-wasi-debugger:", dbg_wf)
        self.assertIn('assert d["effective"] == "WASM32_TURBO"', dbg_wf)
        self.assertIn("interpreter-wasi-cdp-reactor", dbg_wf)
        self.assertIn("interpreter-wasi-cdp-shipped", dbg_wf)
        self.assertIn("interpreter-wasi-cdp-shipped-off", dbg_wf)
        self.assertIn("NODE_WASI_OK", dbg_wf)
        self.assertIn("v*-turbo.*", dbg_wf)

        stab_wf = (repo_root / ".github" / "workflows" / "stability.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("v*-turbo.*", stab_wf)

        # Verify run_stability_test.py --stream both rejects non-zero exit & 0/0 counts.
        wrapper = repo_root / "vm" / "tests" / "common" / "stability" / "run_stability_test.py"
        w_fail_rc = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--stream",
                "both",
                "--expect-regex",
                "Result: 0/122 errors",
                "--",
                sys.executable,
                "-c",
                "import sys; sys.stderr.write('Result: 0/122 errors\\n'); sys.exit(23)",
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        self.assertEqual(w_fail_rc.returncode, 23)
        w_fail_zero = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--stream",
                "both",
                "--expect-regex",
                "Result: 0/122 errors",
                "--",
                sys.executable,
                "-c",
                "import sys; sys.stderr.write('Result: 0/0 errors\\n')",
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        self.assertNotEqual(w_fail_zero.returncode, 0)
        w_ok = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--stream",
                "both",
                "--expect-regex",
                "Result: 0/122 errors",
                "--",
                sys.executable,
                "-c",
                "import sys; sys.stderr.write('Result: 0/122 errors, 9 excluded\\n')",
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        self.assertEqual(w_ok.returncode, 0, w_ok.stderr)

        # Verify targeted --retry-on-regex retries matching transient failures
        # but never retries unrelated failures or sanitizer errors.
        with tempfile.TemporaryDirectory() as retry_tmp:
            marker_file = Path(retry_tmp) / "count.txt"
            w_retry_ok = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(wrapper),
                    "--stream",
                    "both",
                    "--expect-regex",
                    "^$",
                    "--max-retries",
                    "2",
                    "--retry-on-regex",
                    "second pipe handler was not called",
                    "--",
                    sys.executable,
                    "-c",
                    (
                        "from pathlib import Path; import sys; "
                        f"p = Path({str(marker_file)!r}); "
                        "n = int(p.read_text()) + 1 if p.exists() else 1; "
                        "p.write_text(str(n)); "
                        "sys.stderr.write('second pipe handler was not called\\n') if n == 1 else None; "
                        "sys.exit(1 if n == 1 else 0)"
                    ),
                ],
                capture_output=True,
                text=True,
                encoding="utf-8",
            )
            self.assertEqual(w_retry_ok.returncode, 0, w_retry_ok.stderr)
            self.assertEqual(marker_file.read_text(encoding="utf-8"), "2")
            self.assertIn("STABILITY_WRAPPER_RETRY", w_retry_ok.stderr)

            asan_marker = Path(retry_tmp) / "asan_count.txt"
            w_no_retry_asan = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(wrapper),
                    "--stream",
                    "both",
                    "--expect-regex",
                    "^$",
                    "--max-retries",
                    "2",
                    "--retry-on-regex",
                    "second pipe handler was not called",
                    "--",
                    sys.executable,
                    "-c",
                    (
                        "from pathlib import Path; import sys; "
                        f"p = Path({str(asan_marker)!r}); "
                        "n = int(p.read_text()) + 1 if p.exists() else 1; "
                        "p.write_text(str(n)); "
                        "sys.stderr.write('AddressSanitizer: heap-use-after-free\\nsecond pipe handler was not called\\n'); "
                        "sys.exit(1)"
                    ),
                ],
                capture_output=True,
                text=True,
                encoding="utf-8",
            )
            self.assertNotEqual(w_no_retry_asan.returncode, 0)
            self.assertEqual(asan_marker.read_text(encoding="utf-8"), "1")

        # Upstream QuickJS-NG test suite wiring & Test262 backend enforcement.
        t262_wf = (repo_root / ".github" / "workflows" / "test262.yml").read_text(encoding="utf-8")
        for backend in (
            "LINUX_X86_64",
            "LINUX_AARCH64",
            "WIN_X86_64",
            "MACOS_ARM64",
            "MACOS_X86_64",
            "PORTABLE",
        ):
            self.assertIn(f"--expect-backend {backend}", t262_wf)

        common_tests = (repo_root / "vm" / "cmake" / "common" / "InterpreterTests.cmake").read_text(
            encoding="utf-8"
        )
        for name in ("upstream-tests-suite", "upstream-lre", "upstream-function-source"):
            self.assertIn(name, common_tests)

        cmakelists = (repo_root / "vm" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("if(qjs_use_turbo_regexp)", cmakelists)

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            fake_runner = tmp_dir / "run-test262"
            fake_runner.write_text("#!/bin/sh\n", encoding="utf-8")
            (tmp_dir / "interpreter-backend.json").write_text(
                json.dumps({"effective": "PORTABLE"}), encoding="utf-8"
            )
            bad_be = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "vm" / "ci" / "verify_test262.py"),
                    "--runner",
                    str(fake_runner),
                    "--expect-backend",
                    "LINUX_X86_64",
                    "--skip-corpus-pin",
                    "--name",
                    "neg-backend",
                    "--output",
                    str(tmp_dir / "report.json"),
                ],
                capture_output=True,
                text=True,
                encoding="utf-8",
            )
            self.assertNotEqual(bad_be.returncode, 0)
            self.assertIn("effective backend 'PORTABLE' != expected 'LINUX_X86_64'", bad_be.stderr)


class RealworldNpm100BenchExitCodeTests(unittest.TestCase):
    def _load_mod(self):
        script = (
            Path(__file__).resolve().parents[1]
            / "tools/common/bench/realworld-npm100/run_realworld_bench.py"
        )
        spec = importlib.util.spec_from_file_location("run_realworld_bench_mod", script)
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod

    def test_primary_timed_block_failures_return_nonzero_and_unverified(self) -> None:
        mod = self._load_mod()
        self.assertNotIn("node", mod.ENGINE_LABELS)
        for key in ("turbo_tjit", "turbo_tvm", "portable", "bellard", "ng"):
            self.assertIn(key, mod.ENGINE_LABELS)
        with tempfile.TemporaryDirectory() as td:
            work = Path(td)
            dist = work / "dist"
            dist.mkdir()
            (dist / "acorn.mjs").write_text("// mock bundle\n", encoding="utf-8")

            # Case 1: Precheck passes, both timed blocks fail on primary turbo-tjit -> rc=1, verified=0
            seq_both_fail = [
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": False, "err": "timeout>30s"},
                {"ok": False, "err": "timeout>30s"},
            ]
            out1 = work / "both_fail.json"
            with patch.object(mod, "run_bundle", side_effect=seq_both_fail):
                rc1 = mod.main(
                    [
                        "--work-dir",
                        str(work),
                        "--turbo-tjit",
                        "/mock/qjs-turbo-tjit",
                        "--node",
                        "/mock/node",
                        "--only",
                        "acorn",
                        "--blocks",
                        "2",
                        "--out-json",
                        str(out1),
                    ]
                )
            self.assertNotEqual(rc1, 0)
            data1 = json.loads(out1.read_text(encoding="utf-8"))
            self.assertEqual(data1["verified_count"], 0)
            self.assertFalse(data1["packages"][0]["digest_match"])
            self.assertTrue(data1["primary_failures"])
            self.assertNotIn("node", data1["engine_order"])

            # Case 2: Precheck passes, only 1/2 timed blocks succeed on primary turbo-tjit -> rc=1, verified=0
            seq_one_fail = [
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "d1", "body_ms": 1.2, "load_ms": 0.1, "wall_ms": 2.2},
                {"ok": False, "err": "rc=1"},
            ]
            out2 = work / "one_fail.json"
            with patch.object(mod, "run_bundle", side_effect=seq_one_fail):
                rc2 = mod.main(
                    [
                        "--work-dir",
                        str(work),
                        "--turbo-tjit",
                        "/mock/qjs-turbo-tjit",
                        "--node",
                        "/mock/node",
                        "--only",
                        "acorn",
                        "--blocks",
                        "2",
                        "--out-json",
                        str(out2),
                    ]
                )
            self.assertNotEqual(rc2, 0)
            data2 = json.loads(out2.read_text(encoding="utf-8"))
            self.assertEqual(data2["verified_count"], 0)
            self.assertFalse(data2["packages"][0]["digest_match"])

            # Case 3: Primary turbo-tjit + turbo-tvm complete 2/2 blocks, optional bellard fails -> rc=0, verified=1
            seq_peer_fail = [
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "d1", "body_ms": 1.1, "load_ms": 0.1, "wall_ms": 2.1},
                # Block 1: turbo_tjit, turbo_tvm, bellard
                {"ok": True, "digest": "d1", "body_ms": 1.1, "load_ms": 0.1, "wall_ms": 2.1},
                {"ok": True, "digest": "d1", "body_ms": 1.5, "load_ms": 0.1, "wall_ms": 2.5},
                {"ok": False, "err": "DOMException not defined"},
                # Block 2 (reversed): bellard, turbo_tvm, turbo_tjit
                {"ok": False, "err": "DOMException not defined"},
                {"ok": True, "digest": "d1", "body_ms": 1.6, "load_ms": 0.1, "wall_ms": 2.6},
                {"ok": True, "digest": "d1", "body_ms": 1.2, "load_ms": 0.1, "wall_ms": 2.2},
            ]
            out3 = work / "peer_fail.json"
            with patch.object(mod, "run_bundle", side_effect=seq_peer_fail):
                rc3 = mod.main(
                    [
                        "--work-dir",
                        str(work),
                        "--turbo-tjit",
                        "/mock/qjs-turbo-tjit",
                        "--turbo-tvm",
                        "/mock/qjs-turbo-tvm",
                        "--bellard",
                        "/mock/qjs-bellard",
                        "--node",
                        "/mock/node",
                        "--only",
                        "acorn",
                        "--blocks",
                        "2",
                        "--out-json",
                        str(out3),
                    ]
                )
            self.assertEqual(rc3, 0)
            data3 = json.loads(out3.read_text(encoding="utf-8"))
            self.assertEqual(data3["verified_count"], 1)
            self.assertTrue(data3["packages"][0]["digest_match"])
            self.assertEqual(data3["engine_order"], ["turbo_tjit", "turbo_tvm", "bellard"])
            self.assertEqual(len(data3["primary_failures"]), 0)
            self.assertEqual(len(data3["peer_failures"]), 2)

            # Case 4: Precheck fails on primary turbo-tjit, both timed blocks succeed -> rc=1, verified=0
            seq_precheck_fail = [
                {"ok": True, "digest": "d1", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "WRONG", "body_ms": 1.0, "load_ms": 0.1, "wall_ms": 2.0},
                {"ok": True, "digest": "d1", "body_ms": 1.1, "load_ms": 0.1, "wall_ms": 2.1},
                {"ok": True, "digest": "d1", "body_ms": 1.2, "load_ms": 0.1, "wall_ms": 2.2},
            ]
            out4 = work / "precheck_fail.json"
            with patch.object(mod, "run_bundle", side_effect=seq_precheck_fail):
                rc4 = mod.main(
                    [
                        "--work-dir",
                        str(work),
                        "--turbo-tjit",
                        "/mock/qjs-turbo-tjit",
                        "--node",
                        "/mock/node",
                        "--only",
                        "acorn",
                        "--blocks",
                        "2",
                        "--out-json",
                        str(out4),
                    ]
                )
            self.assertNotEqual(rc4, 0)
            data4 = json.loads(out4.read_text(encoding="utf-8"))
            self.assertEqual(data4["verified_count"], 0)
            self.assertFalse(data4["packages"][0]["digest_match"])
            self.assertTrue(data4["primary_failures"])


class DockerBenchEnvTests(unittest.TestCase):
    def test_docker_bench_assets_and_bootstrap_helpers(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        bench_dir = repo_root / "vm/tools/common/bench"
        dockerfile = (bench_dir / "docker/Dockerfile").read_text(encoding="utf-8")
        devcontainer = json.loads(
            (repo_root / ".devcontainer/devcontainer.json").read_text(encoding="utf-8")
        )
        wf = (repo_root / ".github/workflows/bench-image.yml").read_text(encoding="utf-8")
        readme = (repo_root / "README.md").read_text(encoding="utf-8")

        self.assertIn("safe.directory '*'", dockerfile)
        self.assertIn("sha256sum -c -", dockerfile)
        self.assertIn("NG_VERSION=0.19.0", dockerfile)
        self.assertIn("NG_SRC=/opt/quickjs-ng", dockerfile)
        self.assertIn("NG_BIN=/opt/quickjs-ng/qjs", dockerfile)
        self.assertIn("PREINSTALL_V8", dockerfile)
        self.assertIn("PREINSTALL_JETSTREAM", dockerfile)
        self.assertIn("PREINSTALL_NPM100", dockerfile)
        self.assertIn("bootstrap.corpus_fingerprint", dockerfile)
        self.assertEqual(
            devcontainer["build"]["dockerfile"], "../vm/tools/common/bench/docker/Dockerfile"
        )
        self.assertIn("--network=none", wf)
        self.assertIn("v8-native.json", wf)
        self.assertIn("jetstream10-native.json", wf)
        self.assertIn("BENCH_IMAGE_5WAY_PEERS_OK", wf)
        self.assertIn("ghcr.io/rowanellis-113/quickjs-turbo-bench", readme)
        self.assertIn("vm/tools/common/bench/bootstrap.py", readme)
        self.assertNotIn("--with-node-jitless", readme)
        self.assertIn("PRODUCTION.md", readme)

        release_wf = (repo_root / ".github/workflows/release.yml").read_text(encoding="utf-8")
        self.assertIn("actions/attest-build-provenance@v2", release_wf)
        fuzz_wf = (repo_root / ".github/workflows/fuzz-continuous.yml").read_text(encoding="utf-8")
        self.assertIn("fuzz_bytecode_read", fuzz_wf)
        self.assertIn("fuzz_regexp_json", fuzz_wf)
        pc_in = (repo_root / "vm/cmake/common/quickjs-turbo.pc.in").read_text(encoding="utf-8")
        self.assertIn("Name: quickjs-turbo", pc_in)
        self.assertIn("prefix=@QJS_TURBO_PC_PREFIX@", pc_in)
        self.assertIn("libdir=@QJS_TURBO_PC_LIBDIR@", pc_in)
        self.assertIn("includedir=@QJS_TURBO_PC_INCLUDEDIR@", pc_in)
        self.assertIn("Libs: -L${libdir} -lqjs@QJS_TURBO_PC_LIBS@", pc_in)
        self.assertIn("Cflags: -I${includedir}@QJS_TURBO_PC_CFLAGS@", pc_in)
        cdp_pc_in = (repo_root / "vm/cmake/common/quickjs-turbo-cdp.pc.in").read_text(
            encoding="utf-8"
        )
        self.assertIn("Name: quickjs-turbo-cdp", cdp_pc_in)
        self.assertIn("Requires: quickjs-turbo = @QJS_TURBO_PC_VERSION@", cdp_pc_in)
        self.assertIn("-lqjs-cdp -lqjs-cdp-core", cdp_pc_in)
        self.assertNotIn("-lws2_32", cdp_pc_in)
        self.assertIn("-DQJS_DEBUGGER", cdp_pc_in)
        wasi_cdp_pc_in = (repo_root / "vm/cmake/common/quickjs-turbo-wasi-cdp.pc.in").read_text(
            encoding="utf-8"
        )
        self.assertIn("Name: quickjs-turbo-wasi-cdp", wasi_cdp_pc_in)
        self.assertIn("Requires: quickjs-turbo = @QJS_TURBO_PC_VERSION@", wasi_cdp_pc_in)
        self.assertIn("-lqjs-wasi-cdp -lqjs-cdp-core", wasi_cdp_pc_in)
        self.assertIn("-DQJS_DEBUGGER", wasi_cdp_pc_in)
        vm_cmake = (repo_root / "vm/CMakeLists.txt").read_text(encoding="utf-8")
        self.assertNotIn(
            'file(RELATIVE_PATH _qjs_pc_prefix_rel "/${CMAKE_INSTALL_LIBDIR}/pkgconfig" "/")',
            vm_cmake,
        )
        self.assertIn("${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/pkgconfig", vm_cmake)
        self.assertIn("foreach(_qjs_lib IN LISTS qjs_libs)", vm_cmake)
        self.assertIn('list(APPEND _qjs_pc_dep_libs "-lpthread")', vm_cmake)
        self.assertIn("quickjs-turbo-cdp.pc.in", vm_cmake)
        self.assertIn("quickjs-turbo-wasi-cdp.pc.in", vm_cmake)
        self.assertIn("quickjs-turboConfig.cmake.in", vm_cmake)
        self.assertIn("qjsConfig.cmake.in", vm_cmake)
        self.assertIn("write_basic_package_version_file(", vm_cmake)
        self.assertIn("target_link_libraries(qjs PRIVATE Threads::Threads)", vm_cmake)
        self.assertIn("target_link_libraries(qjs-cdp PRIVATE Threads::Threads)", vm_cmake)
        self.assertNotIn("-lws2_32", vm_cmake)
        turbo_cfg_in = (repo_root / "vm/cmake/common/quickjs-turboConfig.cmake.in").read_text(
            encoding="utf-8"
        )
        self.assertIn("find_dependency(Threads)", turbo_cfg_in)
        self.assertIn("quickjs-turboTargets.cmake", turbo_cfg_in)
        qjs_cfg_in = (repo_root / "vm/cmake/common/qjsConfig.cmake.in").read_text(encoding="utf-8")
        self.assertIn("find_dependency(Threads)", qjs_cfg_in)
        self.assertIn("qjsTargets.cmake", qjs_cfg_in)
        self.assertIn("-o /work/app.c /work/app.js", readme)
        self.assertNotIn("-c -o /work/app.c", readme)
        dockerfile_text = (repo_root / "vm/docker/Dockerfile").read_text(encoding="utf-8")
        self.assertIn("-o /work/app.c /work/app.js", dockerfile_text)
        self.assertNotIn("-c -o /work/app.c", dockerfile_text)
        cmake_bin = shutil.which("cmake")
        if cmake_bin:
            with tempfile.TemporaryDirectory() as tmp:
                probe = Path(tmp) / "probe_pc_rel.cmake"
                with probe.open("w", encoding="utf-8", newline="\n") as fh:
                    fh.write(
                        'set(CMAKE_CURRENT_BINARY_DIR "' + Path(tmp).as_posix() + '")\n'
                        'foreach(libdir IN ITEMS "lib" "lib/x86_64-linux-gnu")\n'
                        '  file(RELATIVE_PATH rel "${CMAKE_CURRENT_BINARY_DIR}/${libdir}/pkgconfig" "${CMAKE_CURRENT_BINARY_DIR}")\n'
                        '  string(REGEX REPLACE "/$" "" rel "${rel}")\n'
                        '  message(STATUS "PC_REL:${libdir}=${rel}")\n'
                        "endforeach()\n"
                    )
                pc_res = subprocess.run(
                    [cmake_bin, "-P", str(probe)],
                    capture_output=True,
                    text=True,
                    check=True,
                )
                self.assertIn("PC_REL:lib=../..", pc_res.stdout)
                self.assertIn("PC_REL:lib/x86_64-linux-gnu=../../..", pc_res.stdout)
        prod_doc = (repo_root / "vm/docs/architecture/common/PRODUCTION.md").read_text(
            encoding="utf-8"
        )
        self.assertIn("QJS_DISABLE_PROPERTY_IC=1", prod_doc)
        self.assertIn("trusted, integrity-verified writer", prod_doc)
        self.assertIn("verify bytecode origin", prod_doc)
        self.assertIn("qjs_lre_compile_cached", prod_doc)
        self.assertIn("v0.18.0-turbo.6", prod_doc)

        bs_path = bench_dir / "bootstrap.py"
        spec = importlib.util.spec_from_file_location("qjs_bench_bootstrap", bs_path)
        assert spec and spec.loader
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        self.assertEqual(
            mod.parse_csv_choices("all", mod.ALL_SUITES, "--suite"),
            ["v8", "micro56", "nsh_jscall", "jetstream", "npm100"],
        )
        rb_spec = importlib.util.spec_from_file_location(
            "qjs_bench_run_nsh", bench_dir / "run_bench.py"
        )
        assert rb_spec and rb_spec.loader
        rb_mod = importlib.util.module_from_spec(rb_spec)
        rb_spec.loader.exec_module(rb_mod)
        parsed_nsh = rb_mod.parse_nsh_jscall_output(
            "0a. C->JS root : leaf_floor (non-closure)    :    13.3 ns/call (500000 calls)\n"
            "0b. C->JS root : closure_leaf (captured k)   :    31.0 ns/call (500000 calls)\n"
            "0c. JS->JS loop: closure_leaf (after 0b)     :    20.5 ns/iter (500000 iters)\n"
            "1.  C->JS root : reactive_thunk (2x C+concat) :   189.4 ns/call (200000 calls)\n"
            "2.  C->JS root : prop_getter_thunk (get+C)   :   279.1 ns/call (200000 calls)\n"
            "3.  C->JS root : mount_component (5x fclosure) :   628.6 ns/call (100000 calls)\n"
        )
        self.assertEqual(parsed_nsh["case_count"], 6)
        self.assertEqual(parsed_nsh["cases"]["leaf_floor"], 13.3)
        self.assertEqual(parsed_nsh["cases"]["mount_component"], 628.6)
        self.assertGreater(parsed_nsh["reactive_geomean_ns"], 300.0)
        self.assertEqual(len(mod.V8_V7_FILES), 10)
        self.assertEqual(len(mod.NG_SHA256), 64)
        self.assertEqual(len(mod.BELLARD_SHA256), 64)
        self.assertEqual(mod.ALL_PEERS, ("turbo-tjit", "turbo-tvm", "portable", "bellard", "ng"))
        self.assertEqual(
            mod.parse_csv_choices(
                "turbo,ng,turbo-tjit", mod.ALL_PEERS, "--peers", mod.PEER_ALIASES
            ),
            ["turbo-tjit", "ng"],
        )
        with self.assertRaises(SystemExit):
            mod.parse_csv_choices("bogus", mod.ALL_PEERS, "--peers", mod.PEER_ALIASES)

        # Verify Node --jitless is removed and --ng-ref / --bellard-ref are exposed
        bs_parser = mod.build_parser()
        bs_opts = {opt for act in bs_parser._actions for opt in act.option_strings}
        self.assertNotIn("--with-node-jitless", bs_opts)
        self.assertIn("--ng-ref", bs_opts)
        self.assertIn("--bellard-ref", bs_opts)
        self.assertIn("--ng-src", bs_opts)
        self.assertIn("--ng-bin", bs_opts)

        # Verify bench_macos.py (x86 + arm64) and shared macos_cohort.py use 5-way cohort
        # and exclude Node --jitless, and pin_darwin_core gracefully falls back on Apple Silicon.
        macos_x86_src = (repo_root / "vm/tools/x86/macos/bench_macos.py").read_text(
            encoding="utf-8"
        )
        macos_arm64_src = (repo_root / "vm/tools/arm64/macos/bench_macos.py").read_text(
            encoding="utf-8"
        )
        macos_cohort_src = (repo_root / "vm/tools/common/bench/macos_cohort.py").read_text(
            encoding="utf-8"
        )
        for src in (macos_x86_src, macos_arm64_src, macos_cohort_src):
            self.assertNotIn('"--jitless"', src)
        self.assertIn("MACOS_X86_64", macos_x86_src)
        self.assertIn("MACOS_ARM64", macos_arm64_src)
        self.assertIn('"turbo-tjit"', macos_cohort_src)
        self.assertIn('"turbo-tvm"', macos_cohort_src)
        self.assertIn('"portable"', macos_cohort_src)
        mc_spec = importlib.util.spec_from_file_location(
            "qjs_bench_macos_cohort", bench_dir / "macos_cohort.py"
        )
        assert mc_spec and mc_spec.loader
        cohort_mod = importlib.util.module_from_spec(mc_spec)
        mc_spec.loader.exec_module(cohort_mod)
        self.assertEqual(
            cohort_mod.FORWARD_ORDER,
            ("turbo-tjit", "turbo-tvm", "portable", "ng", "bellard"),
        )
        self.assertEqual(
            cohort_mod.REPORT_ROW_ORDER,
            ("turbo-tjit", "turbo-tvm", "portable", "bellard", "ng"),
        )
        self.assertIn("darwin-default-qos-unpinned", macos_cohort_src)

        for os_name, arch in (
            ("linux", "x86_64"),
            ("linux", "arm64"),
            ("macos", "arm64"),
            ("macos", "x86_64"),
            ("windows", "x86_64"),
        ):
            wasi_url, wasi_kind, wasi_sha = mod.toolchain_download_spec("wasi-sdk", os_name, arch)
            wt_url, wt_kind, wt_sha = mod.toolchain_download_spec("wasmtime", os_name, arch)
            self.assertTrue(wasi_url.startswith("https://github.com/WebAssembly/wasi-sdk/"))
            self.assertEqual(wasi_kind, "tar.gz")
            self.assertEqual(len(wasi_sha), 64)
            self.assertTrue(wt_url.startswith("https://github.com/bytecodealliance/wasmtime/"))
            self.assertIn(wt_kind, {"tar.xz", "zip"})
            self.assertEqual(len(wt_sha), 64)

        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / "tool"
            with patch.object(
                mod.urllib.request,
                "urlretrieve",
                side_effect=lambda _url, path: Path(path).write_bytes(b"tampered-bytes"),
            ):
                with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
                    mod._download_and_extract(
                        "https://example.invalid/tool.tar.gz", "tar.gz", dest, "bin/tool", "0" * 64
                    )
            self.assertFalse((Path(tmp) / "tool.tar.gz").exists())

        npm100_src = bench_dir / "realworld-npm100"
        fp1 = mod.corpus_fingerprint(npm100_src)
        fp2 = mod.corpus_fingerprint(npm100_src)
        self.assertEqual(fp1, fp2)
        self.assertEqual(len(fp1), 64)

        with tempfile.TemporaryDirectory() as tmp:
            prebaked = Path(tmp) / "prebaked"
            (prebaked / "dist").mkdir(parents=True)
            (prebaked / "corpus.sha256").write_text(fp1 + "\n", encoding="utf-8")
            with patch.object(mod, "_run", side_effect=AssertionError("should not rebuild")):
                resolved = mod.resolve_npm100_work_dir(
                    repo_root, Path(tmp) / "cache", "/mock/node", prebaked_dir=prebaked
                )
            self.assertEqual(resolved, prebaked)

        # P1-1: print_wasm_bench_summary must consume bench_wasm32.py jetstream11 schema (geomean_ms + cases)
        with tempfile.TemporaryDirectory() as tmp:
            wasm_json = Path(tmp) / "jetstream11-wasm.json"
            wasm_json.write_text(
                json.dumps(
                    {
                        "runtimes": {
                            "wasmtime": {
                                "v8": {
                                    "turbo-tjit": {"median_score": 1180.0},
                                    "portable": {"median_score": 980.0},
                                    "bellard": {"median_score": 780.0},
                                    "ng": {"median_score": 745.0},
                                },
                                "jetstream11": {
                                    "turbo-tjit": {"geomean_ms": 98.5, "cases": {"Air": 82.0}},
                                    "portable": {"geomean_ms": 120.0, "cases": {"Air": 105.0}},
                                    "bellard": {"geomean_ms": 160.0, "cases": {"Air": 140.0}},
                                    "ng": {"geomean_ms": 150.0, "cases": {"Air": 135.0}},
                                },
                            }
                        }
                    }
                ),
                encoding="utf-8",
            )
            mod.print_wasm_bench_summary("WASI test", wasm_json)

        # P1-2: Bellard WASI minimal host must expose --std, std.loadScript/loadFile/out.flush/exit, os.now
        wasi_peers_src = (repo_root / "vm/tools/wasm/build_wasi_peers.py").read_text(
            encoding="utf-8"
        )
        for sym in ("--std", "js_std_load_script", "js_std_load_file", "js_os_now", "loadScript"):
            self.assertIn(sym, wasi_peers_src)
        self.assertEqual(
            mod.SUITE_SUPPORTED_PEERS[("v8", "wasm")],
            ("turbo-tjit", "portable", "bellard", "ng"),
        )
        self.assertEqual(
            mod.SUITE_SUPPORTED_PEERS[("jetstream", "wasm")],
            ("turbo-tjit", "portable", "bellard", "ng"),
        )
        self.assertNotIn("turbo-tvm", mod.SUITE_SUPPORTED_PEERS[("v8", "wasm")])
        self.assertNotIn("bellard", mod.SUITE_SUPPORTED_PEERS[("micro56", "wasm")])

        # P1-3: Windows npm100 bundler must use win32-safe npm-cli.js / cmd.exe npm.cmd invocation
        bundler_src = (npm100_src / "build_bundles.mjs").read_text(encoding="utf-8")
        self.assertIn("runNpmInstall", bundler_src)
        self.assertIn("npm-cli.js", bundler_src)
        self.assertIn("npm.cmd", bundler_src)

        # P2-1: Changing build flags must invalidate build key & artifact stamp
        fp_default = mod.build_env_fingerprint({"CC": "gcc"})
        fp_flags = mod.build_env_fingerprint({"CC": "gcc", "CFLAGS": "-O2 -DTEST=1"})
        self.assertNotEqual(fp_default, fp_flags)
        with tempfile.TemporaryDirectory() as tmp:
            out_bin = Path(tmp) / "qjs-turbo"
            out_bin.write_bytes(b"fake-bin")
            mod._write_stamp(out_bin, "old-key")
            self.assertTrue(mod._stamp_matches(out_bin, "old-key"))
            self.assertFalse(mod._stamp_matches(out_bin, "new-key"))

        # P2-2: corpus_fingerprint must change when build_bundles.mjs changes
        with tempfile.TemporaryDirectory() as tmp:
            fake_src = Path(tmp) / "npm100"
            (fake_src / "workloads").mkdir(parents=True)
            (fake_src / "build_bundles.mjs").write_text("v1\n", encoding="utf-8")
            (fake_src / "manifest.json").write_text("{}\n", encoding="utf-8")
            (fake_src / "shim.mjs").write_text("// shim\n", encoding="utf-8")
            (fake_src / "workloads/part1.mjs").write_text("// p1\n", encoding="utf-8")
            fp_a = mod.corpus_fingerprint(fake_src)
            (fake_src / "build_bundles.mjs").write_text("v2\n", encoding="utf-8")
            fp_b = mod.corpus_fingerprint(fake_src)
            self.assertNotEqual(fp_a, fp_b)

        # P2-1b: Untracked nested subdir files must change repo_build_key; non-git dir disables reuse
        with tempfile.TemporaryDirectory() as tmp:
            nogit = Path(tmp) / "nogit"
            nogit.mkdir()
            self.assertFalse(mod.repo_has_verified_vcs(nogit))
            self.assertTrue(mod.repo_build_key(nogit).endswith("-nogit"))

            git_repo = Path(tmp) / "gitrepo"
            git_repo.mkdir()
            subprocess.run(["git", "-C", str(git_repo), "init", "-q"], check=True)
            subprocess.run(["git", "-C", str(git_repo), "config", "user.email", "t@e"], check=True)
            subprocess.run(["git", "-C", str(git_repo), "config", "user.name", "t"], check=True)
            (git_repo / "base.c").write_text("int x = 1;\n", encoding="utf-8")
            subprocess.run(["git", "-C", str(git_repo), "add", "base.c"], check=True)
            subprocess.run(["git", "-C", str(git_repo), "commit", "-qm", "init"], check=True)
            self.assertTrue(mod.repo_has_verified_vcs(git_repo))
            nested = git_repo / "newdir" / "extra.h"
            nested.parent.mkdir()
            nested.write_text("#define VAL 99\n", encoding="utf-8")
            k1, ok1 = mod.resolve_repo_build_key(git_repo)
            self.assertTrue(ok1)
            nested.write_text("#define VAL 115\n", encoding="utf-8")
            k2, ok2 = mod.resolve_repo_build_key(git_repo)
            self.assertTrue(ok2)
            self.assertNotEqual(k1, k2)

            # Unreadable untracked file inside a Git checkout must mark cacheable=False
            with patch.object(Path, "read_bytes", side_effect=PermissionError("unreadable")):
                k_unreadable, ok_unreadable = mod.resolve_repo_build_key(git_repo)
            self.assertFalse(ok_unreadable)
            self.assertTrue(k_unreadable.endswith("-unverified"))

        # P2-2b: Explicit --v8-dir must verify all 10 file SHA-256 digests (reject tampered richards.js)
        with tempfile.TemporaryDirectory() as tmp:
            bad_v8 = Path(tmp) / "v8-tampered"
            bad_v8.mkdir()
            for fname in mod.V8_V7_FILES:
                (bad_v8 / fname).write_text("tampered\n", encoding="utf-8")
            with self.assertRaises(SystemExit) as ctx_exc:
                mod.ensure_v8_corpus(bad_v8, Path(tmp) / "cache", allow_download=False)
            self.assertIn("SHA-256", str(ctx_exc.exception))

        # P2-3: jetstream10.py must apply affinity outside assert (safe under PYTHONOPTIMIZE=1),
        # query actual mask, and record requested_cpu separately when affinity API is unavailable
        jet10_src = (bench_dir / "jetstream10.py").read_text(encoding="utf-8")
        self.assertIn('"--cpu"', jet10_src)
        self.assertIn("sched_setaffinity", jet10_src)
        self.assertIn("GetProcessAffinityMask", jet10_src)
        self.assertIn("requested_cpu", jet10_src)
        self.assertIn("unpinned (requested CPU", jet10_src)
        self.assertNotIn("assert affinity(", jet10_src)
        self.assertNotIn("unmodified workload files; CPU2;", jet10_src)

        # P2-4: run_bench.py must hash .wasm guest module (not host wasmtime) as engine sha256
        run_bench_src = (bench_dir / "run_bench.py").read_text(encoding="utf-8")
        self.assertIn("host_runtime_sha256", run_bench_src)
        self.assertIn("guest_module", run_bench_src)

    def test_sanitizer_turbo_vm_and_gc_contracts(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        elf_dir = repo_root / "vm" / "tools" / "common" / "elf"
        sys.path.insert(0, str(elf_dir))
        try:
            import layout_input  # type: ignore[import-not-found]

            # Qualified probe-stripped sanitizer flags: only ASan/UBSan + recover/sub-check toggles.
            self.assertTrue(layout_input._is_probe_stripped_sanitizer_flag("-fsanitize=address"))
            self.assertTrue(layout_input._is_probe_stripped_sanitizer_flag("-fsanitize=undefined"))
            self.assertTrue(
                layout_input._is_probe_stripped_sanitizer_flag("-fsanitize=address,undefined")
            )
            self.assertTrue(
                layout_input._is_probe_stripped_sanitizer_flag("-fno-sanitize-recover=all")
            )
            self.assertTrue(
                layout_input._is_probe_stripped_sanitizer_flag("-fno-sanitize=function")
            )
            self.assertTrue(
                layout_input._is_probe_stripped_sanitizer_flag("-fsanitize-trap=undefined")
            )
            self.assertTrue(layout_input._is_probe_stripped_sanitizer_flag("-fsanitize-trap=all"))
            self.assertFalse(layout_input._is_probe_stripped_sanitizer_flag("-O2"))
            # TSan, MSan, and fuzzer flags must never be silently stripped on native ASM probes.
            for bad in (
                "-fsanitize=thread",
                "-fsanitize=memory",
                "-fsanitize=fuzzer-no-link",
                "-fsanitize=address,thread",
            ):
                with self.assertRaises(ValueError):
                    layout_input._is_probe_stripped_sanitizer_flag(bad)
        finally:
            if str(elf_dir) in sys.path:
                sys.path.remove(str(elf_dir))

        # CMake must NOT unconditionally force QJS_HYBRID_GC OFF under sanitizers and must
        # expose QJS_SANITIZE_NATIVE_VM, QJS_ASAN_POISON_ARENA, WASI/Android UBSan-trap mode,
        # and QJS_USE_PREGEN_ASM sanitizer mutual exclusion.
        cmake_src = (repo_root / "vm" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("xoption(\n    QJS_SANITIZE_NATIVE_VM", cmake_src)
        self.assertIn("xoption(QJS_ASAN_POISON_ARENA", cmake_src)
        self.assertIn("-fsanitize-trap=undefined", cmake_src)
        self.assertIn(
            "QJS_USE_PREGEN_ASM=ON cannot be combined with sanitized native VM builds",
            cmake_src,
        )
        self.assertIn("if(QJS_USE_PREGEN_ASM\n   AND QJS_ENABLE_INTERP_FRAME", cmake_src)
        self.assertNotIn("disabling QJS_HYBRID_GC", cmake_src)

        # CI & stability workflows must wire Hybrid GC + JSArena poisoning + native/WASI/Android/macOS sanitizers.
        ci_src = (repo_root / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        self.assertIn("-DQJS_ASAN_POISON_ARENA=ON", ci_src)
        stab_src = (repo_root / ".github" / "workflows" / "stability.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("-DQJS_SANITIZE_NATIVE_VM=ON", stab_src)
        self.assertIn("sanitizers-arm64-native:", stab_src)
        self.assertIn("sanitizers-macos-arm64-native:", stab_src)
        self.assertIn("valgrind-native-x64:", stab_src)
        self.assertIn("ANDROID_ARM64 UBSan-trap", stab_src)
        self.assertIn("WASM32_TURBO UBSan-trap", stab_src)
        self.assertIn("verify_wasi_ubsan_subset.py", stab_src)
        self.assertIn("stability-fuzz-gc-graph", stab_src)
        self.assertIn("fuzz_gc_graph", stab_src)
        dbg_src = (repo_root / ".github" / "workflows" / "debugger.yml").read_text(encoding="utf-8")
        self.assertIn("arena-asan-default-bypass", dbg_src)
        self.assertIn("interpreter-test-turbo_api", dbg_src)
        self.assertIn("api-test", dbg_src)
        self.assertIn("^upstream-api$", dbg_src)
        docker_file = (repo_root / "vm" / "docker" / "Dockerfile").read_text(encoding="utf-8")
        self.assertIn("ARG QJS_DEBUGGER=ON", docker_file)
        self.assertIn("WORKDIR /work", docker_file)
        self.assertIn('ENTRYPOINT ["/usr/local/bin/qjs"]', docker_file)
        self.assertIn("EXPOSE 9229", docker_file)
        self.assertNotIn("-p 9229:9229", docker_file)
        self.assertNotIn('-v "$PWD":/work', docker_file)
        docker_wf = (repo_root / ".github" / "workflows" / "docker-image.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("linux/amd64", docker_wf)
        self.assertIn("linux/arm64", docker_wf)
        self.assertIn("workflow_call:", docker_wf)
        self.assertIn("smoke-only:", docker_wf)
        self.assertIn("format('{0}', inputs.push_image) == 'false'", docker_wf)
        self.assertIn("format('{0}', inputs.push_image) != 'false'", docker_wf)
        self.assertIn("vm/ci/docker_runtime_smoke.sh", docker_wf)
        self.assertIn("vm/ci/docker_image_tags.py", docker_wf)
        # Least-privilege: top-level permissions must remain read-only; PR smoke has no package write.
        wf_header = docker_wf.split("\njobs:\n", 1)[0]
        self.assertNotIn("packages: write", wf_header)
        self.assertIn("default: false", wf_header.split("workflow_dispatch:", 1)[1])

        smoke_sh = (repo_root / "vm" / "ci" / "docker_runtime_smoke.sh").read_text(encoding="utf-8")
        self.assertIn("-p 127.0.0.1:19229:9229", smoke_sh)
        self.assertIn("--inspect-brk=0.0.0.0:9229", smoke_sh)
        self.assertIn('HostIp") == "127.0.0.1"', smoke_sh)
        self.assertIn("Debugger.enable", smoke_sh)
        self.assertIn("Debugger.paused", smoke_sh)
        self.assertIn("Debugger.resume", smoke_sh)
        self.assertIn("debug_smoke.js", smoke_sh)
        self.assertIn("quickjs-turbo/", smoke_sh)

        release_wf = (repo_root / ".github" / "workflows" / "release.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("publish-docker:", release_wf)
        self.assertIn("uses: ./.github/workflows/docker-image.yml", release_wf)

        readme_src = (repo_root / "README.md").read_text(encoding="utf-8")
        self.assertNotIn("-p 9229:9229", readme_src)
        self.assertIn("-p 127.0.0.1:9229:9229", readme_src)
        self.assertNotIn('-v "$PWD":', readme_src)
        self.assertIn('-v "${PWD}:/work"', readme_src)
        site_html = (repo_root / "perf-site" / "index.html").read_text(encoding="utf-8")
        self.assertNotIn('-v "$PWD":/work', site_html)
        self.assertIn('-v "${PWD}:/work"', site_html)

        import docker_image_tags  # noqa: PLC0415

        sha = "abcdef1234567890abcdef1234567890abcdef12"
        img = "ghcr.io/rowanellis-113/quickjs-turbo"
        # Non-main test branch must NEVER emit :latest.
        branch_tags = docker_image_tags.compute_tags(
            image=img,
            sha=sha,
            event_name="workflow_dispatch",
            ref="refs/heads/test-branch",
        )
        self.assertEqual(branch_tags, [f"{img}:sha-abcdef123456"])
        # Trusted main push emits :sha and :latest.
        main_tags = docker_image_tags.compute_tags(
            image=img,
            sha=sha,
            event_name="push",
            ref="refs/heads/main",
        )
        self.assertEqual(main_tags, [f"{img}:sha-abcdef123456", f"{img}:latest"])
        # Stable release tag via workflow_call emits :sha, :vTag, :tag, and :latest.
        stable_tags = docker_image_tags.compute_tags(
            image=img,
            sha=sha,
            event_name="workflow_call",
            ref="refs/tags/v0.17.0-turbo.11",
            release_tag="v0.17.0-turbo.11",
            prerelease=False,
        )
        self.assertEqual(
            stable_tags,
            [
                f"{img}:sha-abcdef123456",
                f"{img}:v0.17.0-turbo.11",
                f"{img}:0.17.0-turbo.11",
                f"{img}:latest",
            ],
        )
        # Prerelease / RC tag must NEVER emit :latest.
        rc_tags = docker_image_tags.compute_tags(
            image=img,
            sha=sha,
            event_name="workflow_call",
            ref="refs/tags/v0.17.0-turbo.11-rc.1",
            release_tag="v0.17.0-turbo.11-rc.1",
            prerelease=False,
        )
        self.assertEqual(
            rc_tags,
            [
                f"{img}:sha-abcdef123456",
                f"{img}:v0.17.0-turbo.11-rc.1",
                f"{img}:0.17.0-turbo.11-rc.1",
            ],
        )
        flag_pre_tags = docker_image_tags.compute_tags(
            image=img,
            sha=sha,
            event_name="workflow_call",
            ref="refs/heads/main",
            release_tag="v0.17.0-turbo.11",
            prerelease=True,
        )
        self.assertNotIn(f"{img}:latest", flag_pre_tags)
        t262_src = (repo_root / ".github" / "workflows" / "test262.yml").read_text(encoding="utf-8")
        self.assertIn("linux-x86_64-asan-ubsan:", t262_src)
        fuzz_src = (repo_root / ".github" / "workflows" / "fuzz-continuous.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("fuzz_gc_graph", fuzz_src)
        self.assertIn("-DQJS_ASAN_POISON_ARENA=ON", fuzz_src)

        # P1-1: backport-core.py must detect Clang __has_feature(address_sanitizer) as well as GCC.
        bp_src = (
            repo_root / "vm" / "tools" / "common" / "backports" / "backport-core.py"
        ).read_text(encoding="utf-8")
        self.assertIn("__has_feature(address_sanitizer)", bp_src)
        self.assertIn("QJS_COMPILER_HAS_ASAN", bp_src)

        # P1-2, P2 & P3: InterpreterTests.cmake must forward WASI --env for all 4 hybrid-gc modes,
        # assert guest-reported mode (3/0/2/1), wrap arena tests via run_stability_test.py,
        # register hybrid-gc/double-free traps + fuzz_gc_graph, and prepend ASAN_OPTIONS on native ASan.
        tests_cmake = (repo_root / "vm" / "cmake" / "common" / "InterpreterTests.cmake").read_text(
            encoding="utf-8"
        )
        self.assertIn("--env QJS_HYBRID_GC_REPORT=1", tests_cmake)
        self.assertIn('HYBRID_GC \\\\{\\"mode\\":${hybrid_expected_mode},', tests_cmake)
        self.assertIn("ARENA_ASAN_POISON_OK host_mallocs=[1-4]", tests_cmake)
        self.assertIn("ARENA_ASAN_DEFAULT_BYPASS_OK host_mallocs=[0-9]+", tests_cmake)
        self.assertIn('--expect-regex "TURBO_API_PASS" --', tests_cmake)
        self.assertIn("interpreter-arena-asan-default-bypass", tests_cmake)
        self.assertIn("interpreter-arena-asan-hybrid-gc-trap", tests_cmake)
        self.assertIn("interpreter-arena-asan-double-free-trap", tests_cmake)
        self.assertIn("stability-fuzz-gc-graph", tests_cmake)
        self.assertIn("ASAN_OPTIONS=string_prepend:detect_stack_use_after_return=0:", tests_cmake)

        # P1-01 regression gate: every stability.yml build+ctest pair selecting stability- or fuzz-
        # MUST explicitly build stability-fuzz-gc-graph so CTest never fails with rc=8 (missing exe).
        # Walk job/step blocks in stability.yml and verify every --target list that builds
        # stability-fuzz-regexp-json also builds stability-fuzz-gc-graph.
        joined_cmds: list[str] = []
        cur = ""
        for raw_line in stab_src.splitlines():
            s = raw_line.strip()
            if cur:
                cur = cur + " " + s
            else:
                cur = s
            if cur.endswith("\\") or cur.endswith("`"):
                cur = cur[:-1].rstrip()
            else:
                joined_cmds.append(cur)
                cur = ""
        if cur:
            joined_cmds.append(cur)
        fuzz_blocks = [
            c
            for c in joined_cmds
            if ("cmake --build" in c or "$cmake --build" in c) and "stability-fuzz-regexp-json" in c
        ]
        self.assertGreaterEqual(len(fuzz_blocks), 11)
        for idx, blk in enumerate(fuzz_blocks):
            self.assertIn(
                "stability-fuzz-gc-graph",
                blk,
                f"stability.yml build command #{idx} builds stability-fuzz-regexp-json without stability-fuzz-gc-graph:\n{blk}",
            )

        # Regression gate: every stability.yml ctest selecting interpreter-hybrid-gc- or
        # interpreter-gc-frame-scheduler must have its preceding cmake --build explicitly build
        # the matching C test executables so scheduled sanitizer runs never fail with missing exes.
        hybrid_gc_ctests = [
            (i, c)
            for i, c in enumerate(joined_cmds)
            if "ctest " in c and "interpreter-hybrid-gc-" in c
        ]
        self.assertGreaterEqual(len(hybrid_gc_ctests), 6)
        for idx, ctest_cmd in hybrid_gc_ctests:
            prev_build = next(
                (
                    joined_cmds[j]
                    for j in range(idx - 1, -1, -1)
                    if "cmake --build" in joined_cmds[j]
                ),
                "",
            )
            self.assertIn(
                "interpreter-test-hybrid_gc_wave1",
                prev_build,
                f"stability.yml ctest #{idx} selects interpreter-hybrid-gc- without building interpreter-test-hybrid_gc_wave1:\n{prev_build}\n{ctest_cmd}",
            )
            if "interpreter-gc-frame-scheduler" in ctest_cmd:
                self.assertIn(
                    "interpreter-test-gc_frame_scheduler",
                    prev_build,
                    f"stability.yml ctest #{idx} selects interpreter-gc-frame-scheduler without building interpreter-test-gc_frame_scheduler:\n{prev_build}\n{ctest_cmd}",
                )

        # P2-01: run_stability_test.py --expect-nonzero must reject rc==0 even when marker matches,
        # reject forbidden markers, and pass only when rc!=0 and marker matches.
        wrapper = repo_root / "vm" / "tests" / "common" / "stability" / "run_stability_test.py"
        p_zero = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--expect-nonzero",
                "--stream",
                "both",
                "--forbid-regex",
                "UNEXPECTED_SURVIVAL",
                "--expect-regex",
                "AddressSanitizer: use-after-poison",
                "--",
                sys.executable,
                "-c",
                'import sys; sys.stderr.write("ERROR: AddressSanitizer: use-after-poison\\n")',
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(p_zero.returncode, 0)
        self.assertIn("expected non-zero exit status", p_zero.stderr)

        p_forbid = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--expect-nonzero",
                "--stream",
                "both",
                "--forbid-regex",
                "UNEXPECTED_SURVIVAL",
                "--expect-regex",
                "AddressSanitizer: use-after-poison",
                "--",
                sys.executable,
                "-c",
                'import sys; sys.stderr.write("AddressSanitizer: use-after-poison UNEXPECTED_SURVIVAL\\n"); sys.exit(1)',
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(p_forbid.returncode, 0)
        self.assertIn("forbidden marker", p_forbid.stderr)

        p_trap_ok = subprocess.run(
            [
                sys.executable,
                "-B",
                str(wrapper),
                "--expect-nonzero",
                "--stream",
                "both",
                "--forbid-regex",
                "UNEXPECTED_SURVIVAL",
                "--expect-regex",
                "JSArena double-free detected[\\s\\S]*AddressSanitizer: use-after-poison",
                "--",
                sys.executable,
                "-c",
                'import sys; sys.stderr.write("JSArena double-free detected\\nAddressSanitizer: use-after-poison\\n"); sys.exit(1)',
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(p_trap_ok.returncode, 0, p_trap_ok.stderr)

        # P2-01 in InterpreterTests.cmake: negative ASan traps must pass --expect-nonzero.
        self.assertIn("--expect-nonzero", tests_cmake)
        self.assertIn("FUZZ_GC_GRAPH_OK runs=132 curated_steps=24", tests_cmake)

        # P1 WASI UBSan-trap pinned subset manifest must exist, point to 14 real files with
        # matching pinned SHA-256 digests, reject mismatched build identity (PORTABLE / UBSan OFF),
        # and reject tampered corpus files.
        wasi_subset_path = repo_root / "vm" / "ci" / "verify_wasi_ubsan_subset.py"
        wasi_spec = importlib.util.spec_from_file_location(
            "verify_wasi_ubsan_subset_mod", wasi_subset_path
        )
        assert wasi_spec is not None and wasi_spec.loader is not None
        wasi_subset_mod = importlib.util.module_from_spec(wasi_spec)
        wasi_spec.loader.exec_module(wasi_subset_mod)
        self.assertEqual(len(wasi_subset_mod.PINNED_WASI_SUBSET), 14)
        for rel, _flags, _marker, expected_sha in wasi_subset_mod.PINNED_WASI_SUBSET:
            script_file = repo_root / rel
            self.assertTrue(script_file.is_file(), f"Missing WASI subset script: {rel}")
            self.assertEqual(
                hashlib.sha256(script_file.read_bytes()).hexdigest(),
                expected_sha,
                f"Pinned SHA-256 drift for WASI subset script: {rel}",
            )
        self.assertGreaterEqual(len(wasi_subset_mod.PINNED_WASI_HELPERS), 1)
        for rel_helper, expected_helper_sha in wasi_subset_mod.PINNED_WASI_HELPERS:
            helper_file = repo_root / rel_helper
            self.assertTrue(helper_file.is_file(), f"Missing WASI helper module: {rel_helper}")
            self.assertEqual(
                hashlib.sha256(helper_file.read_bytes()).hexdigest(),
                expected_helper_sha,
                f"Pinned SHA-256 drift for WASI helper module: {rel_helper}",
            )
        wasi_src = wasi_subset_path.read_text(encoding="utf-8")
        self.assertIn('"qjs_wasm_sha256"', wasi_src)
        self.assertIn('"corpus_sha256"', wasi_src)
        self.assertIn('"sha256": script_sha256', wasi_src)
        self.assertIn("qjs-cli-build-receipt.json", wasi_src)
        self.assertIn("WriteCliBuildReceipt.cmake", cmake_src)
        self.assertIn("qjs_cli_backend_probe", cmake_src)
        self.assertIn("target_compile_options(qjs_cli_backend_probe PRIVATE -fno-lto)", cmake_src)
        self.assertIn('PROPERTY LINK_DEPENDS "$<TARGET_OBJECTS:qjs_cli_backend_probe>"', cmake_src)
        self.assertIn("verify_wasi_ubsan_subset.py", ci_src)

        with tempfile.TemporaryDirectory() as tmp:
            troot = Path(tmp)
            # Negative control A: PORTABLE + UBSan OFF link-time receipt must be rejected.
            plain_bld = troot / "plain"
            plain_bld.mkdir()
            plain_wasm = plain_bld / "qjs"
            plain_raw = b"\x00asm\x01\x00\x00\x00plain"
            plain_wasm.write_bytes(plain_raw)
            (plain_bld / "qjs-cli-build-receipt.json").write_text(
                json.dumps(
                    {
                        "schema": 1,
                        "qjs_sha256": hashlib.sha256(plain_raw).hexdigest(),
                        "qjs_bytes": len(plain_raw),
                        "backend": "PORTABLE",
                        "sanitizer": "none",
                        "hybrid_gc": False,
                    }
                )
                + "\n",
                encoding="utf-8",
            )
            p_plain = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(wasi_subset_path),
                    "--repo-root",
                    str(repo_root),
                    "--wasmtime",
                    "wasmtime",
                    "--qjs-wasm",
                    str(plain_wasm),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(p_plain.returncode, 0)
            self.assertIn("backend_mismatch", p_plain.stderr)

            # Negative control B: WASM32_TURBO + UBSan OFF receipt (e.g. stale pre-relink) must fail.
            noubsan_bld = troot / "noubsan"
            noubsan_bld.mkdir()
            noubsan_wasm = noubsan_bld / "qjs"
            noubsan_raw = b"\x00asm\x01\x00\x00\x00noubsan"
            noubsan_wasm.write_bytes(noubsan_raw)
            (noubsan_bld / "qjs-cli-build-receipt.json").write_text(
                json.dumps(
                    {
                        "schema": 1,
                        "qjs_sha256": hashlib.sha256(noubsan_raw).hexdigest(),
                        "qjs_bytes": len(noubsan_raw),
                        "backend": "WASM32_TURBO",
                        "sanitizer": "none",
                        "hybrid_gc": True,
                    }
                )
                + "\n",
                encoding="utf-8",
            )
            p_noubsan = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(wasi_subset_path),
                    "--repo-root",
                    str(repo_root),
                    "--wasmtime",
                    "wasmtime",
                    "--qjs-wasm",
                    str(noubsan_wasm),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(p_noubsan.returncode, 0)
            self.assertIn("sanitizer_mismatch", p_noubsan.stderr)

            # Negative control C: Binary swapped after link-time receipt -> qjs_sha256_mismatch.
            swap_bld = troot / "swap"
            swap_bld.mkdir()
            swap_wasm = swap_bld / "qjs"
            swap_wasm.write_bytes(b"\x00asm\x01\x00\x00\x00swapped")
            (swap_bld / "qjs-cli-build-receipt.json").write_text(
                json.dumps(
                    {
                        "schema": 1,
                        "qjs_sha256": "0" * 64,
                        "qjs_bytes": 16,
                        "backend": "WASM32_TURBO",
                        "sanitizer": "ubsan-trap",
                        "hybrid_gc": True,
                    }
                )
                + "\n",
                encoding="utf-8",
            )
            p_swap = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(wasi_subset_path),
                    "--repo-root",
                    str(repo_root),
                    "--wasmtime",
                    "wasmtime",
                    "--qjs-wasm",
                    str(swap_wasm),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(p_swap.returncode, 0)
            self.assertIn("qjs_sha256_mismatch", p_swap.stderr)

            # Negative control D: Valid receipt + tampered shared helper tests/assert.js MUST fail.
            good_bld = troot / "good"
            good_bld.mkdir()
            good_wasm = good_bld / "qjs"
            good_raw = b"\x00asm\x01\x00\x00\x00stripped-release-ok"
            good_wasm.write_bytes(good_raw)
            (good_bld / "qjs-cli-build-receipt.json").write_text(
                json.dumps(
                    {
                        "schema": 1,
                        "qjs_sha256": hashlib.sha256(good_raw).hexdigest(),
                        "qjs_bytes": len(good_raw),
                        "backend": "WASM32_TURBO",
                        "sanitizer": "ubsan-trap",
                        "hybrid_gc": True,
                    }
                )
                + "\n",
                encoding="utf-8",
            )
            tampered_repo = troot / "repo"
            (tampered_repo / "tests").mkdir(parents=True)
            (tampered_repo / "tests" / "assert.js").write_text(
                "export function assert() {}\n", encoding="utf-8"
            )
            p_helper = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(wasi_subset_path),
                    "--repo-root",
                    str(tampered_repo),
                    "--wasmtime",
                    "wasmtime",
                    "--qjs-wasm",
                    str(good_wasm),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(p_helper.returncode, 0)
            self.assertIn("helper_sha256_mismatch", p_helper.stderr)

        # P2 macOS arm64 compile-option gate must reject -fsanitize=address by default and allow it
        # only when QJS_SANITIZE_NATIVE_VM=1 (while still rejecting -fsanitize=thread).
        macos_check_path = (
            repo_root / "vm" / "cmake" / "arm64" / "macos" / "check-c-compile-options.sh"
        )
        macos_check = macos_check_path.read_text(encoding="utf-8")
        self.assertIn("QJS_SANITIZE_NATIVE_VM", macos_check)
        self.assertIn(
            "-fsanitize=address | -fsanitize=undefined | -fsanitize=address,undefined", macos_check
        )
        if os.name != "nt":
            with tempfile.TemporaryDirectory() as td:
                td_path = Path(td)
                fake_cc = td_path / "clang"
                fake_cc.write_text(
                    "#!/bin/sh\n"
                    'if [ "$1" = "-###" ]; then\n'
                    '  if [ -n "${FAKE_CC1_EXTRA:-}" ]; then\n'
                    '    printf \'"clang" "-cc1" "-fsanitize=address,alignment,array-bounds" "-fsanitize-system-ignorelist=/tmp/thread_memory_ws/asan.txt" "%s"\\n\' "$FAKE_CC1_EXTRA" >&2\n'
                    "  else\n"
                    '    printf \'"clang" "-cc1" "-fsanitize=address,alignment,array-bounds" "-fsanitize-system-ignorelist=/tmp/thread_memory_ws/asan.txt"\\n\' >&2\n'
                    "  fi\n"
                    "fi\n"
                    "exit 0\n",
                    encoding="utf-8",
                )
                fake_cc.chmod(0o755)
                fake_ccache = td_path / "ccache"
                fake_ccache.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
                fake_ccache.chmod(0o755)
                fake_py = td_path / "python3"
                fake_py.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
                fake_py.chmod(0o755)
                rsp = td_path / "flags.rsp"
                rsp.write_text("-O2 -fsanitize=address,undefined\n", encoding="utf-8")
                env_san = os.environ.copy()
                env_san["QJS_SANITIZE_NATIVE_VM"] = "1"
                p_ok = subprocess.run(
                    [
                        "/bin/sh",
                        str(macos_check_path),
                        "qjs",
                        str(fake_ccache),
                        str(fake_py),
                        "-B",
                        "backport-core.py",
                        "--",
                        str(fake_cc),
                        "-c",
                        "foo.c",
                        f"@{rsp}",
                    ],
                    env=env_san,
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(p_ok.returncode, 0, p_ok.stderr)
                env_bad_cc1 = env_san.copy()
                env_bad_cc1["FAKE_CC1_EXTRA"] = "-fapprox-func"
                p_bad_cc1 = subprocess.run(
                    [
                        "/bin/sh",
                        str(macos_check_path),
                        "qjs",
                        str(fake_ccache),
                        str(fake_py),
                        "-B",
                        "backport-core.py",
                        "--",
                        str(fake_cc),
                        "-c",
                        "foo.c",
                        f"@{rsp}",
                    ],
                    env=env_bad_cc1,
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertNotEqual(p_bad_cc1.returncode, 0)
                self.assertIn("-fapprox-func", p_bad_cc1.stderr)
                p_bad_fuzz = subprocess.run(
                    [
                        "/bin/sh",
                        str(macos_check_path),
                        "qjs",
                        str(fake_cc),
                        "-c",
                        "foo.c",
                        "-fsanitize=fuzzer-no-link",
                    ],
                    env=env_san,
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertNotEqual(p_bad_fuzz.returncode, 0)

            # P3-1 macOS x86-64 compile-option gate: arbitrary ccache/python wrapper nesting,
            # ignorelist path containing thread/memory, and -cc1 coverage/FP rejection.
            macos_x86_check_path = (
                repo_root / "vm" / "cmake" / "x86" / "macos" / "check-c-compile-options.sh"
            )
            with tempfile.TemporaryDirectory() as td:
                td_path = Path(td)
                fake_cc = td_path / "clang"
                fake_cc.write_text(
                    "#!/bin/sh\n"
                    'if [ "$1" = "-###" ]; then\n'
                    '  if [ -n "${FAKE_CC1_EXTRA:-}" ]; then\n'
                    '    printf \'"clang" "-cc1" "-fsanitize=address,alignment" "-fsanitize-system-ignorelist=/tmp/memory-thread/asan.txt" "%s"\\n\' "$FAKE_CC1_EXTRA" >&2\n'
                    "  else\n"
                    '    printf \'"clang" "-cc1" "-fsanitize=address,alignment" "-fsanitize-system-ignorelist=/tmp/memory-thread/asan.txt"\\n\' >&2\n'
                    "  fi\n"
                    "fi\n"
                    "exit 0\n",
                    encoding="utf-8",
                )
                fake_cc.chmod(0o755)
                fake_py = td_path / "python3"
                fake_py.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
                fake_py.chmod(0o755)
                fake_ccache = td_path / "ccache"
                fake_ccache.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
                fake_ccache.chmod(0o755)
                rsp = td_path / "flags.rsp"
                rsp.write_text("-O2 -fsanitize=address,undefined\n", encoding="utf-8")
                env_san = os.environ.copy()
                env_san["QJS_SANITIZE_NATIVE_VM"] = "1"
                for cmd in (
                    [
                        "/bin/sh",
                        str(macos_x86_check_path),
                        "qjs",
                        str(fake_py),
                        "-B",
                        "backport-core.py",
                        "--",
                        str(fake_ccache),
                        str(fake_cc),
                        "-c",
                        "foo.c",
                        f"@{rsp}",
                    ],
                    [
                        "/bin/sh",
                        str(macos_x86_check_path),
                        "qjs",
                        str(fake_ccache),
                        str(fake_py),
                        "-B",
                        "backport-core.py",
                        "--",
                        str(fake_cc),
                        "-c",
                        "foo.c",
                        f"@{rsp}",
                    ],
                ):
                    p_ok = subprocess.run(
                        cmd, env=env_san, capture_output=True, text=True, check=False
                    )
                    self.assertEqual(p_ok.returncode, 0, p_ok.stderr)
                    env_cov = env_san.copy()
                    env_cov["FAKE_CC1_EXTRA"] = "-fsanitize-coverage-type=1"
                    p_cov = subprocess.run(
                        cmd, env=env_cov, capture_output=True, text=True, check=False
                    )
                    self.assertNotEqual(p_cov.returncode, 0)
                    self.assertIn("-fsanitize-coverage-type=1", p_cov.stderr)
                    env_fp = env_san.copy()
                    env_fp["FAKE_CC1_EXTRA"] = "-fapprox-func"
                    p_fp = subprocess.run(
                        cmd, env=env_fp, capture_output=True, text=True, check=False
                    )
                    self.assertNotEqual(p_fp.returncode, 0)
                    self.assertIn("-fapprox-func", p_fp.stderr)


class VerifyElfSdkTests(unittest.TestCase):
    def test_glibc_version_parsing_and_private_detection(self) -> None:
        sample = """
Version needs section '.gnu.version_r' contains 2 entries:
  0x0010:   Name: GLIBC_2.2.5  Flags: none  Version: 3
  0x0020:   Name: GLIBC_2.28  Flags: none  Version: 4
  0x0030:   Name: GLIBC_2.3.4  Flags: none  Version: 5
"""
        vers, has_private = verify_elf_sdk.parse_glibc_versions(sample)
        self.assertFalse(has_private)
        self.assertEqual(vers, [(2, 2, 5), (2, 3, 4), (2, 28, 0)])
        self.assertLessEqual(vers[-1], verify_elf_sdk.parse_version_tuple("2.28"))

        priv_vers, has_priv = verify_elf_sdk.parse_glibc_versions(
            "foo@GLIBC_PRIVATE bar@GLIBC_2.29"
        )
        self.assertTrue(has_priv)
        self.assertGreater(priv_vers[-1], verify_elf_sdk.parse_version_tuple("2.28"))

    def test_dynamic_and_interp_parsing(self) -> None:
        musl_dyn = """
  INTERP         0x000318 0x0000000000000318
      [Requesting program interpreter: /lib/ld-musl-x86_64.so.1]
 0x0000000000000001 (NEEDED)             Shared library: [libc.musl-x86_64.so.1]
 0x000000000000001e (FLAGS)              BIND_NOW
"""
        interp, needed, textrel, static_tls = verify_elf_sdk.parse_elf_dynamic_and_interp(musl_dyn)
        self.assertEqual(interp, "/lib/ld-musl-x86_64.so.1")
        self.assertEqual(needed, ["libc.musl-x86_64.so.1"])
        self.assertFalse(textrel)
        self.assertFalse(static_tls)

        bad_dyn = """
 0x0000000000000016 (TEXTREL)            0x0
 0x000000000000001e (FLAGS)              STATIC_TLS BIND_NOW
"""
        _, _, textrel2, static_tls2 = verify_elf_sdk.parse_elf_dynamic_and_interp(bad_dyn)
        self.assertTrue(textrel2)
        self.assertTrue(static_tls2)

    def test_pic_relocation_filter_skips_debug_and_catches_tlsle_and_abs32(self) -> None:
        sample = """
File: libqjs.a(good.c.o)
Relocation section '.rela.debug_info' at offset 0x100 contains 1 entries:
0000000000000010  000000010000000a R_X86_64_32            0000000000000000 .debug_str + 0
Relocation section '.rela.text' at offset 0x200 contains 2 entries:
0000000000000010  0000000100000002 R_X86_64_PC32          0000000000000000 .rodata - 4
0000000000000020  0000000200000004 R_X86_64_PLT32         0000000000000000 memcpy - 4

File: libqjs.a(bad_arm64.S.o)
Relocation section '.rela.text' at offset 0x300 contains 1 entries:
0000000000007c38  0000001900000225 R_AARCH64_TLSLE_ADD_TPREL_HI12 0000000000000800 .Lfast_leaf_ic + 0

File: libqjs.a(bad_x64.c.o)
Relocation section '.rela.text' at offset 0x400 contains 1 entries:
0000000000000018  0000000200000017 R_X86_64_TPOFF32       0000000000000000 tls_var - 4
"""
        bad = verify_elf_sdk.find_forbidden_pic_relocs(sample)
        self.assertEqual(len(bad), 2)
        self.assertIn("bad_arm64.S.o", bad[0][0])
        self.assertIn("R_AARCH64_TLSLE_ADD_TPREL_HI12", bad[0][2])
        self.assertIn("bad_x64.c.o", bad[1][0])
        self.assertIn("R_X86_64_TPOFF32", bad[1][2])

    def test_verify_sdk_end_to_end_mocked_glibc_and_musl(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            sdk = root / "sdk"
            (sdk / "bin").mkdir(parents=True)
            (sdk / "lib").mkdir(parents=True)
            (sdk / "bin" / "qjs").write_bytes(b"\x7fELF")
            (sdk / "bin" / "qjsc").write_bytes(b"\x7fELF")
            (sdk / "lib" / "libqjs.a").write_bytes(b"!<arch>\n")
            so_path = root / "libconsumer.so"
            so_path.write_bytes(b"\x7fELF")

            def fake_manylinux(_readelf: str, args: list[str], target: Path) -> str:
                if args == ["-d", "-l"]:
                    return (
                        "  [Requesting program interpreter: /lib64/ld-linux-x86-64.so.2]\n"
                        "  0x1 (NEEDED) Shared library: [libm.so.6]\n"
                        "  0x1 (NEEDED) Shared library: [libc.so.6]\n"
                    )
                if args == ["-V", "-s"]:
                    return "  Name: GLIBC_2.2.5\n  Name: GLIBC_2.28\n"
                if args == ["-s"]:
                    return "  1: 0000000000000000 0 FUNC GLOBAL DEFAULT UND pow@GLIBC_2.2.5\n"
                if args == ["-r"]:
                    return "File: libqjs.a(x.o)\nRelocation section '.rela.text':\nR_X86_64_PLT32\n"
                raise AssertionError(args)

            with patch.object(verify_elf_sdk, "_run_readelf", side_effect=fake_manylinux):
                errs = verify_elf_sdk.verify_sdk(
                    sdk_dir=sdk,
                    libc="glibc",
                    max_glibc="2.28",
                    check_pic=True,
                    shared_so=so_path,
                    allow_no_cli=False,
                    readelf="readelf",
                )
                self.assertEqual(errs, [])

                # Negative control: tightening max_glibc to 2.27 must fail.
                errs_strict = verify_elf_sdk.verify_sdk(
                    sdk_dir=sdk,
                    libc="glibc",
                    max_glibc="2.27",
                    check_pic=True,
                    shared_so=so_path,
                    allow_no_cli=False,
                    readelf="readelf",
                )
                self.assertTrue(any("exceeding --max-glibc 2.27" in e for e in errs_strict))

            def fake_musl(_readelf: str, args: list[str], target: Path) -> str:
                if args == ["-d", "-l"]:
                    return (
                        "  [Requesting program interpreter: /lib/ld-musl-aarch64.so.1]\n"
                        "  0x1 (NEEDED) Shared library: [libc.musl-aarch64.so.1]\n"
                    )
                if args in (["-V", "-s"], ["-s"]):
                    return "  1: 0000000000000000 0 FUNC GLOBAL DEFAULT UND malloc\n"
                if args == ["-r"]:
                    return (
                        "File: libqjs.a(x.o)\nRelocation section '.rela.text':\nR_AARCH64_CALL26\n"
                    )
                raise AssertionError(args)

            with patch.object(verify_elf_sdk, "_run_readelf", side_effect=fake_musl):
                errs_musl = verify_elf_sdk.verify_sdk(
                    sdk_dir=sdk,
                    libc="musl",
                    max_glibc=None,
                    check_pic=True,
                    shared_so=so_path,
                    allow_no_cli=False,
                    readelf="readelf",
                )
                self.assertEqual(errs_musl, [])

    def test_linux_sdk_packaging_contracts(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        release_wf = (repo_root / ".github/workflows/release.yml").read_text(encoding="utf-8")
        ci_wf = (repo_root / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        app_js = (repo_root / "perf-site/app.js").read_text(encoding="utf-8")

        for image in (
            "quay.io/pypa/manylinux_2_28_x86_64",
            "quay.io/pypa/manylinux_2_28_aarch64",
            "alpine:3.21",
        ):
            self.assertIn(image, release_wf)
            self.assertIn(image, ci_wf)

        for slug in ("linux-x86_64-musl", "linux-aarch64-musl"):
            self.assertIn(slug, release_wf)
            self.assertIn(slug, app_js)

        for script in (
            "vm/tools/x86/linux/build/product-linux.sh",
            "vm/tools/arm64/build/product-linux-aarch64.sh",
            "vm/tools/arm64/build/product-linux-aarch64-portable.sh",
        ):
            self.assertIn(
                "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
                (repo_root / script).read_text(encoding="utf-8"),
            )

    def test_verify_sdk_receipt_macos_and_linux_pregen_and_baseline_jit(self) -> None:
        commit = "6e4157fced0876ee630e72cc53d4d5e6f57150f0"
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            for platform, slug in (
                ("macos-x86_64", "macos_x86_64"),
                ("macos-arm64", "macos_arm64"),
            ):
                sdk = root / platform
                (sdk / "bin").mkdir(parents=True)
                (sdk / "lib").mkdir(parents=True)
                (sdk / "share/doc/quickjs").mkdir(parents=True)
                pregen_dir = sdk / "share/quickjs-turbo/pregen" / slug
                pregen_dir.mkdir(parents=True)

                qjs_bytes = b"macho-qjs-" + platform.encode("ascii")
                lib_bytes = b"macho-lib-" + platform.encode("ascii")
                inc_bytes = b"/* adapted pregen */\n"
                (sdk / "bin/qjs").write_bytes(qjs_bytes)
                (sdk / "lib/libqjs.a").write_bytes(lib_bytes)
                (pregen_dir / "generated.inc").write_bytes(inc_bytes)

                (sdk / "quickjs-turbo-version.json").write_text(
                    json.dumps({"platform": platform, "git_sha": commit}),
                    encoding="utf-8",
                )
                build_json = {
                    "source_commit": commit,
                    "source_dirty": "",
                    "baseline_jit": True,
                    "binary_sha256": hashlib.sha256(qjs_bytes).hexdigest(),
                    "archive_sha256": hashlib.sha256(lib_bytes).hexdigest(),
                    "build_archive_sha256": "a" * 64,
                }
                (sdk / "share/doc/quickjs/BUILD.json").write_text(
                    json.dumps(build_json), encoding="utf-8"
                )
                manifest = {
                    "schema": 1,
                    "slug": slug,
                    "baseline_jit": "ON",
                    "file_count": 1,
                    "files": {"generated.inc": hashlib.sha256(inc_bytes).hexdigest()},
                }
                (pregen_dir / "PREGEN-MANIFEST.json").write_text(
                    json.dumps(manifest), encoding="utf-8"
                )

                verify_sdk_receipt.verify(sdk, platform, commit)

                # Negative 1: tampered pregen file must be caught on macOS SDKs.
                (pregen_dir / "generated.inc").write_bytes(b"/* tampered */\n")
                with self.assertRaisesRegex(ValueError, "hash mismatch"):
                    verify_sdk_receipt.verify(sdk, platform, commit)
                (pregen_dir / "generated.inc").write_bytes(inc_bytes)

                # Negative 2: baseline_jit=OFF in PREGEN-MANIFEST.json must be rejected.
                (pregen_dir / "PREGEN-MANIFEST.json").write_text(
                    json.dumps({**manifest, "baseline_jit": "OFF"}), encoding="utf-8"
                )
                with self.assertRaisesRegex(ValueError, "expected baseline_jit=ON"):
                    verify_sdk_receipt.verify(sdk, platform, commit)
                (pregen_dir / "PREGEN-MANIFEST.json").write_text(
                    json.dumps(manifest), encoding="utf-8"
                )

                # Negative 3: missing/false baseline_jit in BUILD.json must be rejected.
                (sdk / "share/doc/quickjs/BUILD.json").write_text(
                    json.dumps({**build_json, "baseline_jit": False}), encoding="utf-8"
                )
                with self.assertRaisesRegex(ValueError, "expected BUILD.json baseline_jit=true"):
                    verify_sdk_receipt.verify(sdk, platform, commit)

            # Non-x86-Linux non-macOS SDKs: linux-aarch64*, windows-x86_64-*, android-ndk
            for platform, slug, bin_rel, lib_rel in (
                ("linux-aarch64", "linux_aarch64", "bin/qjs", "lib/libqjs.a"),
                ("linux-aarch64-musl", "linux_aarch64", "bin/qjs", "lib/libqjs.a"),
                ("windows-x86_64-msvc-md", "win_x86_64", "bin/qjs.exe", "lib/qjs.lib"),
                ("windows-x86_64-mingw", "win_x86_64", "bin/qjs.exe", "lib/libqjs.a"),
            ):
                sdk = root / platform
                (sdk / bin_rel).parent.mkdir(parents=True, exist_ok=True)
                (sdk / lib_rel).parent.mkdir(parents=True, exist_ok=True)
                (sdk / bin_rel).write_bytes(b"bin-" + platform.encode("ascii"))
                (sdk / lib_rel).write_bytes(b"lib-" + platform.encode("ascii"))
                pregen_dir = sdk / "share/quickjs-turbo/pregen" / slug
                pregen_dir.mkdir(parents=True, exist_ok=True)
                inc_bytes = b"/* pregen */\n"
                (pregen_dir / "vm.S").write_bytes(inc_bytes)
                (sdk / "quickjs-turbo-version.json").write_text(
                    json.dumps({"platform": platform, "git_sha": commit}), encoding="utf-8"
                )
                manifest = {
                    "schema": 1,
                    "slug": slug,
                    "baseline_jit": "ON",
                    "file_count": 1,
                    "files": {"vm.S": hashlib.sha256(inc_bytes).hexdigest()},
                }
                (pregen_dir / "PREGEN-MANIFEST.json").write_text(
                    json.dumps(manifest), encoding="utf-8"
                )
                verify_sdk_receipt.verify(sdk, platform, commit)
                (pregen_dir / "PREGEN-MANIFEST.json").write_text(
                    json.dumps({**manifest, "baseline_jit": "OFF"}), encoding="utf-8"
                )
                with self.assertRaisesRegex(ValueError, "expected baseline_jit=ON"):
                    verify_sdk_receipt.verify(sdk, platform, commit)

            android_sdk = root / "android-ndk"
            (android_sdk / "android-ndk-manifest.json").parent.mkdir(parents=True, exist_ok=True)
            (android_sdk / "android-ndk-manifest.json").write_text("{}", encoding="utf-8")
            (android_sdk / "quickjs-turbo-version.json").write_text(
                json.dumps({"platform": "android-ndk", "git_sha": commit}), encoding="utf-8"
            )
            for abi in ("arm64-v8a", "x86_64", "armeabi-v7a", "x86"):
                p = android_sdk / abi / "lib/libqjs.a"
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b"android-" + abi.encode("ascii"))
            for slug in ("android_arm64", "android_x86_64"):
                pd = android_sdk / "pregen" / slug
                pd.mkdir(parents=True, exist_ok=True)
                b = b"/* android pregen */\n"
                (pd / "vm.S").write_bytes(b)
                (pd / "PREGEN-MANIFEST.json").write_text(
                    json.dumps(
                        {
                            "schema": 1,
                            "slug": slug,
                            "baseline_jit": "ON",
                            "debugger": "OFF",
                            "file_count": 1,
                            "files": {"vm.S": hashlib.sha256(b).hexdigest()},
                        }
                    ),
                    encoding="utf-8",
                )
            verify_sdk_receipt.verify(android_sdk, "android-ndk", commit)
            (android_sdk / "pregen/android_arm64/PREGEN-MANIFEST.json").write_text(
                json.dumps(
                    {
                        "schema": 1,
                        "slug": "android_arm64",
                        "baseline_jit": "ON",
                        "debugger": "ON",
                        "file_count": 1,
                        "files": {"vm.S": hashlib.sha256(b"/* android pregen */\n").hexdigest()},
                    }
                ),
                encoding="utf-8",
            )
            with self.assertRaisesRegex(ValueError, "expected debugger=OFF"):
                verify_sdk_receipt.verify(android_sdk, "android-ndk", commit)


class TurboHistoryTests(unittest.TestCase):
    def test_replay_preserves_order_and_body(self) -> None:
        ident = b"author A <a@example.org> 1 +0800\ncommitter B <b@example.org> 2 -0700"
        body = b"\n\nMerge\n\nparent left\nCo-authored-by: C <c@example.org>\n"
        raw = b"tree t\nparent left\nparent right\n" + ident + b"\ngpgsig begin\n data\n end" + body
        expected = b"tree t\nparent L\nparent R\n" + ident + body
        self.assertEqual(turbo_history.replay(raw, {"left": "L", "right": "R"}), expected)

    def test_replay_rejects_unmapped_parents_and_headers(self) -> None:
        for header in (b"parent other", b"mergetag custom\n signature"):
            with self.assertRaises(ValueError):
                turbo_history.replay(b"tree t\n" + header + b"\n\nmessage", {})

    def test_turbo4_history_bundle(self) -> None:
        root = Path(__file__).resolve().parents[2]
        source = "c5b166d0f82a008276bae89a282cc04f43ddedd8"
        expected = "cb6c692beac5d25c7e3855cebeb9d75ef49813ee"
        if (
            not shutil.which("git")
            or subprocess.run(
                ["git", "cat-file", "-e", source], cwd=root, stderr=subprocess.DEVNULL
            ).returncode
            or turbo_history.git(root, "rev-parse", "--is-shallow-repository").strip() != b"false"
        ):
            self.skipTest("requires full original turbo.4 history")
        with tempfile.TemporaryDirectory() as tmp:
            bundle = Path(tmp) / "turbo.bundle"
            subprocess.run(
                [sys.executable, "-B", turbo_history.__file__, source, "--bundle", str(bundle)],
                cwd=root,
                check=True,
                stdout=subprocess.PIPE,
            )
            self.assertEqual(
                turbo_history.git(root, "bundle", "list-heads", str(bundle)).decode().split(),
                [expected, "refs/heads/turbo-history"],
            )


if __name__ == "__main__":
    unittest.main()
