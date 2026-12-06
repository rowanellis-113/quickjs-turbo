"""Repeatable macOS merge gate covering header search, conditional interfaces, consumer run, and XCFramework staging."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def _run(cmd, *, cwd=None, env=None):
    return subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True)


def _deploy_target(arch):
    return "12.0" if arch == "arm64" else "13.0"


def _write_parent_case(
    case_dir: Path,
    *,
    vm_source: Path,
    pregen_dir: Path,
    backend: str,
    debugger: str,
    setup_cmake: str,
    headers: dict[str, str],
    with_consumer: bool = False,
):
    src = case_dir / "src"
    src.mkdir(parents=True, exist_ok=True)
    for rel, content in headers.items():
        hp = src / rel
        hp.parent.mkdir(parents=True, exist_ok=True)
        hp.write_text(content + "\n", encoding="utf-8")
    consumer_block = ""
    if with_consumer:
        (src / "consumer.c").write_text(
            '#include "quickjs.h"\n'
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    JSRuntime *rt = JS_NewRuntime();\n"
            "    JSContext *ctx = JS_NewContext(rt);\n"
            '    JSValue v = JS_Eval(ctx, "21 * 2", 6, "<gate>", JS_EVAL_TYPE_GLOBAL);\n'
            "    int32_t out = -1;\n"
            "    if (JS_IsException(v) || JS_ToInt32(ctx, &out, v) != 0) return 2;\n"
            '    printf("%d\\n", (int)out);\n'
            "    JS_FreeValue(ctx, v);\n"
            "    JS_FreeContext(ctx);\n"
            "    JS_FreeRuntime(rt);\n"
            "    return out == 42 ? 0 : 3;\n"
            "}\n",
            encoding="utf-8",
        )
        consumer_block = (
            "add_executable(gate_consumer consumer.c)\n"
            "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n"
        )
    (src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        f"project(gate_{case_dir.name} LANGUAGES C)\n"
        f"{setup_cmake}\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        f'set(QJS_FRAME_BACKEND "{backend}" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        f"{consumer_block}",
        encoding="utf-8",
    )
    return src, case_dir / "bld"


def _check_case(
    work: Path,
    *,
    name: str,
    vm_source: Path,
    pregen_dir: Path,
    arch: str,
    backend: str,
    debugger: str,
    setup_cmake: str,
    headers: dict[str, str],
    expect_build_ok: bool,
    expect_err_substr: str = "NDEBUG",
    target: str = "qjs",
    with_consumer: bool = False,
    generator: str = "Ninja",
    config: str = "Release",
    extra_cmake: tuple[str, ...] = (),
):
    src, bld = _write_parent_case(
        work / name,
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        backend=backend,
        debugger=debugger,
        setup_cmake=setup_cmake,
        headers=headers,
        with_consumer=with_consumer,
    )
    cfg_cmd = [
        "cmake",
        "-S",
        str(src),
        "-B",
        str(bld),
        "-G",
        generator,
        f"-DCMAKE_OSX_ARCHITECTURES={arch}",
        f"-DCMAKE_OSX_DEPLOYMENT_TARGET={_deploy_target(arch)}",
        *extra_cmake,
    ]
    if generator == "Ninja":
        cfg_cmd.append(f"-DCMAKE_BUILD_TYPE={config}")
    cfg = _run(cfg_cmd)
    if cfg.returncode != 0:
        raise AssertionError(
            f"[{arch}/{name}] unexpected configure failure:\n{cfg.stdout}\n{cfg.stderr}"
        )
    backend_info = json.loads((bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if backend_info["effective"] != backend:
        raise AssertionError(
            f"[{arch}/{name}] expected backend {backend}, got {backend_info}"
        )
    bld_cmd = ["cmake", "--build", str(bld), "--parallel", "4", "--target", target]
    if generator != "Ninja":
        bld_cmd.extend(["--config", config])
    res = _run(bld_cmd)
    combined = res.stdout + "\n" + res.stderr
    if expect_build_ok:
        if res.returncode != 0:
            raise AssertionError(f"[{arch}/{name}] expected build success:\n{combined}")
    else:
        if res.returncode == 0:
            raise AssertionError(
                f"[{arch}/{name}] expected build rejection with {expect_err_substr!r}, but build succeeded"
            )
        if expect_err_substr not in combined:
            raise AssertionError(
                f"[{arch}/{name}] expected {expect_err_substr!r} in build error:\n{combined}"
            )
    return bld


def check_header_and_conditional_matrix(
    work: Path, vm_source: Path, pregen_dir: Path, arch: str, backend: str, debugger: str
):
    # Row 1: Header search (two normal dirs, SYSTEM + normal dir, mixed dir + INTERFACE target)
    _check_case(
        work,
        name="hdr_two_normal_reject",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/inc_a")\n'
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/inc_b")\n'
            "add_compile_options(-include application_config.h)"
        ),
        headers={
            "inc_a/application_config.h": "#undef NDEBUG",
            "inc_b/application_config.h": "#define NDEBUG 1",
        },
        expect_build_ok=False,
    )
    _check_case(
        work,
        name="hdr_two_normal_accept",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/inc_a")\n'
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/inc_b")\n'
            "add_compile_options(-include application_config.h)"
        ),
        headers={
            "inc_a/application_config.h": "#define NDEBUG 1",
            "inc_b/application_config.h": "#undef NDEBUG",
        },
        expect_build_ok=True,
    )
    _check_case(
        work,
        name="hdr_sys_then_normal_reject",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            'include_directories(SYSTEM "${CMAKE_CURRENT_SOURCE_DIR}/sys_inc")\n'
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/usr_inc")\n'
            "add_compile_options(-include application_config.h)"
        ),
        headers={
            "sys_inc/application_config.h": "#define NDEBUG 1",
            "usr_inc/application_config.h": "#undef NDEBUG",
        },
        expect_build_ok=False,
    )
    _check_case(
        work,
        name="hdr_sys_then_normal_accept",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            'include_directories(SYSTEM "${CMAKE_CURRENT_SOURCE_DIR}/sys_inc")\n'
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/usr_inc")\n'
            "add_compile_options(-include application_config.h)"
        ),
        headers={
            "sys_inc/application_config.h": "#undef NDEBUG",
            "usr_inc/application_config.h": "#define NDEBUG 1",
        },
        expect_build_ok=True,
    )
    _check_case(
        work,
        name="hdr_dir_and_iface_reject",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(sys_cfg INTERFACE)\n"
            'target_include_directories(sys_cfg SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/sys_inc")\n'
            "target_compile_options(sys_cfg INTERFACE -include application_config.h)\n"
            "link_libraries(sys_cfg)\n"
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/usr_inc")'
        ),
        headers={
            "sys_inc/application_config.h": "#define NDEBUG 1",
            "usr_inc/application_config.h": "#undef NDEBUG",
        },
        expect_build_ok=False,
    )
    _check_case(
        work,
        name="hdr_dir_and_iface_accept",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(sys_cfg INTERFACE)\n"
            'target_include_directories(sys_cfg SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/sys_inc")\n'
            "target_compile_options(sys_cfg INTERFACE -include application_config.h)\n"
            "link_libraries(sys_cfg)\n"
            'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/usr_inc")'
        ),
        headers={
            "sys_inc/application_config.h": "#undef NDEBUG",
            "usr_inc/application_config.h": "#define NDEBUG 1",
        },
        expect_build_ok=True,
    )

    # Row 2: Conditional interface dependencies (-UNDEBUG in Release, Debug-only, unconditional)
    _check_case(
        work,
        name="cond_iface_release_undef",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(cond_cfg INTERFACE)\n"
            "target_compile_options(cond_cfg INTERFACE $<$<CONFIG:Release>:-UNDEBUG>)\n"
            "link_libraries(cond_cfg)"
        ),
        headers={},
        expect_build_ok=False,
    )
    _check_case(
        work,
        name="cond_iface_debug_only_undef",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(cond_cfg INTERFACE)\n"
            "target_compile_options(cond_cfg INTERFACE $<$<CONFIG:Debug>:-UNDEBUG>)\n"
            "link_libraries(cond_cfg)"
        ),
        headers={},
        expect_build_ok=True,
    )
    _check_case(
        work,
        name="cond_iface_unconditional_undef",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(cond_cfg INTERFACE)\n"
            "target_compile_options(cond_cfg INTERFACE -UNDEBUG)\n"
            "link_libraries(cond_cfg)"
        ),
        headers={},
        expect_build_ok=False,
    )
    print(f"MERGE_GATE_HEADERS_AND_COND_IFACE_OK arch={arch} backend={backend}")


def check_consumer(
    work: Path,
    vm_source: Path,
    pregen_dir: Path,
    arch: str,
    backend: str,
    debugger: str,
    run_native: bool,
):
    # Row 3: Minimal consumer build, link, arch check, and native 21 * 2 == 42 execution
    bld = _check_case(
        work,
        name="consumer_42",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
    )
    exe = bld / "gate_consumer"
    archs = _run(["lipo", "-archs", str(exe)]).stdout.strip()
    if archs != arch:
        raise AssertionError(f"Expected consumer arch {arch}, got {archs!r}")
    if run_native:
        out = _run([str(exe)])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Consumer 21 * 2 != 42 on {arch}: rc={out.returncode} out={out.stdout!r} err={out.stderr!r}"
            )
    print(f"MERGE_GATE_CONSUMER_OK arch={arch} backend={backend} executed={run_native}")


def check_xcframework_publish(work: Path, vm_source: Path):
    # Row 4: Real product-ios-arm64.sh failure/SIGTERM preservation + concurrent native/portable slice isolation
    script = vm_source / "tools/arm64/build/product-ios-arm64.sh"
    fakebin = work / "xcf_fakebin"
    fakebin.mkdir(parents=True, exist_ok=True)
    fake_cmake = fakebin / "cmake"
    fake_cmake.write_text(
        "#!/usr/bin/env python3\n"
        "import json, os, sys, time\n"
        "from pathlib import Path\n"
        "args = sys.argv[1:]\n"
        "if args and args[0] == '--build':\n"
        "    time.sleep(float(os.environ.get('FAKE_SLICE_SLEEP', '0.02')))\n"
        "    sys.exit(0)\n"
        "if args and args[0] == '--install':\n"
        "    bdir = Path(args[1])\n"
        "    meta = json.loads((bdir / 'meta.json').read_text())\n"
        "    pdir = Path(meta['prefix'])\n"
        "    (pdir / 'lib').mkdir(parents=True, exist_ok=True)\n"
        "    (pdir / 'include').mkdir(parents=True, exist_ok=True)\n"
        "    tag = f\"{meta['backend']}:{os.environ.get('FAKE_RUN_ID', 'run')}:{meta['slice']}\"\n"
        "    (pdir / 'lib/libqjs.a').write_text(tag + '\\n')\n"
        "    (pdir / 'include/quickjs.h').write_text(f'/* {tag} */\\n')\n"
        "    (pdir / 'include/quickjs-turbo.h').write_text(f'/* {tag} */\\n')\n"
        "    sys.exit(0)\n"
        "bdir = prefix = backend = None\n"
        "i = 0\n"
        "while i < len(args):\n"
        "    if args[i] == '-B':\n"
        "        bdir = Path(args[i + 1]); i += 2; continue\n"
        "    if args[i].startswith('-DCMAKE_INSTALL_PREFIX='):\n"
        "        prefix = args[i].split('=', 1)[1]\n"
        "    elif args[i].startswith('-DQJS_FRAME_BACKEND='):\n"
        "        backend = args[i].split('=', 1)[1]\n"
        "    i += 1\n"
        "bdir.mkdir(parents=True, exist_ok=True)\n"
        "(bdir / 'interpreter-backend.json').write_text(json.dumps({'effective': backend}))\n"
        "(bdir / 'meta.json').write_text(json.dumps({'prefix': prefix, 'backend': backend, 'slice': bdir.name}))\n",
        encoding="utf-8",
    )
    fake_cmake.chmod(0o755)

    fake_xcbuild = fakebin / "xcodebuild"
    fake_xcbuild.write_text(
        "#!/usr/bin/env python3\n"
        "import json, os, shutil, sys, time\n"
        "from pathlib import Path\n"
        "args = sys.argv[1:]\n"
        "if os.environ.get('FAKE_XCB_PAUSE'):\n"
        "    marker = os.environ.get('FAKE_XCB_READY')\n"
        "    if marker:\n"
        "        Path(marker).write_text('ready')\n"
        "    time.sleep(float(os.environ['FAKE_XCB_PAUSE']))\n"
        "if os.environ.get('FAKE_XCB_FAIL'):\n"
        "    sys.exit(int(os.environ['FAKE_XCB_FAIL']))\n"
        "libs, out = [], None\n"
        "i = 0\n"
        "while i < len(args):\n"
        "    if args[i] == '-library':\n"
        "        libs.append(Path(args[i + 1])); i += 2; continue\n"
        "    if args[i] == '-output':\n"
        "        out = Path(args[i + 1]); i += 2; continue\n"
        "    i += 1\n"
        "out.mkdir(parents=True, exist_ok=False)\n"
        "slices = {}\n"
        "for lib in libs:\n"
        "    slice_name = lib.parent.parent.name\n"
        "    slices[slice_name] = lib.read_text().strip()\n"
        "    dst = out / slice_name\n"
        "    dst.mkdir(parents=True, exist_ok=True)\n"
        "    shutil.copy2(lib, dst / 'libqjs.a')\n"
        "(out / 'manifest.json').write_text(json.dumps(slices, sort_keys=True))\n",
        encoding="utf-8",
    )
    fake_xcbuild.chmod(0o755)

    base_env = os.environ.copy()
    base_env["PATH"] = f"{fakebin}:{base_env['PATH']}"

    build_root = work / "xcf_build"
    out_dir = work / "xcf_out"
    xcf = out_dir / "QuickJSTurbo.xcframework"
    xcf.mkdir(parents=True)
    (xcf / "sentinel.txt").write_text("OLD_BUNDLE\n", encoding="utf-8")

    # 4A: xcodebuild returns 65 -> old bundle preserved, zero stage dirs left
    env_fail = dict(base_env, FAKE_XCB_FAIL="65", FAKE_RUN_ID="fail65")
    r_fail = _run(["bash", str(script), str(build_root), str(out_dir), "--with-macos"], env=env_fail)
    if r_fail.returncode != 65:
        raise AssertionError(f"Expected exit 65, got {r_fail.returncode}: {r_fail.stderr}")
    if (xcf / "sentinel.txt").read_text("utf-8").strip() != "OLD_BUNDLE":
        raise AssertionError("Old XCFramework lost after xcodebuild exit 65")
    if list(out_dir.glob(".QuickJSTurbo.xcframework.stage.*")) or list(
        build_root.glob(".apple-arm64.stage.*")
    ):
        raise AssertionError("Leftover staging directory after failure")

    # 4B: SIGTERM during xcodebuild -> old bundle preserved, zero stage dirs left
    ready = work / "sigterm_ready"
    env_sig = dict(
        base_env, FAKE_XCB_PAUSE="10", FAKE_XCB_READY=str(ready), FAKE_RUN_ID="sigterm"
    )
    proc = subprocess.Popen(
        ["bash", str(script), str(build_root), str(out_dir), "--with-macos"],
        env=env_sig,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    deadline = time.time() + 10
    while not ready.exists() and time.time() < deadline:
        time.sleep(0.05)
    if not ready.exists():
        proc.kill()
        raise AssertionError("Simulated xcodebuild never reached pause point")
    proc.send_signal(signal.SIGTERM)
    proc.wait(timeout=10)
    if (xcf / "sentinel.txt").read_text("utf-8").strip() != "OLD_BUNDLE":
        raise AssertionError("Old XCFramework lost after SIGTERM")
    if list(out_dir.glob(".QuickJSTurbo.xcframework.stage.*")) or list(
        build_root.glob(".apple-arm64.stage.*")
    ):
        raise AssertionError("Leftover staging directory after SIGTERM")

    # 4C: Concurrent native + portable builds sharing the exact same build_root & out_dir
    def publish(idx: int, portable: bool):
        env = dict(
            base_env,
            FAKE_RUN_ID=f"run{idx}",
            FAKE_SLICE_SLEEP="0.05",
        )
        cmd = ["bash", str(script), str(build_root), str(out_dir), "--with-macos"]
        if portable:
            cmd.append("--portable")
        res = _run(cmd, env=env)
        if res.returncode != 0:
            raise AssertionError(
                f"Concurrent publish {idx} (portable={portable}) failed:\n{res.stdout}\n{res.stderr}"
            )

    with ThreadPoolExecutor(max_workers=4) as pool:
        futs = [pool.submit(publish, i, bool(i % 2)) for i in range(4)]
        for f in futs:
            f.result()

    if (xcf / "QuickJSTurbo.xcframework").exists():
        raise AssertionError("Nested QuickJSTurbo.xcframework created under concurrent publish")
    if list(out_dir.glob(".QuickJSTurbo.xcframework.stage.*")) or list(
        build_root.glob(".apple-arm64.stage.*")
    ):
        raise AssertionError("Leftover staging directory after concurrent publish")
    manifest = json.loads((xcf / "manifest.json").read_text("utf-8"))
    expected_slices = {"iphoneos-arm64", "iphonesimulator-arm64", "macosx-arm64"}
    if set(manifest) != expected_slices:
        raise AssertionError(f"Expected slices {expected_slices}, got {manifest}")
    origins = {(v.split(":")[0], v.split(":")[1]) for v in manifest.values()}
    if len(origins) != 1:
        raise AssertionError(f"Mixed slices from different builds in XCFramework: {manifest}")
    print(f"MERGE_GATE_XCFRAMEWORK_OK origin={next(iter(origins))} slices=3")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--arch", choices=("arm64", "x86_64"), required=True)
    ap.add_argument("--backend", choices=("MACOS_ARM64", "MACOS_X86_64"), required=True)
    ap.add_argument("--pregen", type=Path, required=True)
    ap.add_argument("--debugger", choices=("ON", "OFF"), default="OFF")
    ap.add_argument("--run-consumer", action="store_true")
    ap.add_argument("--check-xcframework", action="store_true")
    args = ap.parse_args()

    vm_source = args.source.resolve()
    pregen_dir = args.pregen.resolve()
    with tempfile.TemporaryDirectory(prefix=f"qjs-merge-gate-{args.arch}-") as tmp:
        work = Path(tmp)
        check_header_and_conditional_matrix(
            work, vm_source, pregen_dir, args.arch, args.backend, args.debugger
        )
        check_consumer(
            work, vm_source, pregen_dir, args.arch, args.backend, args.debugger, args.run_consumer
        )
        if args.check_xcframework:
            check_xcframework_publish(work, vm_source)


if __name__ == "__main__":
    main()
