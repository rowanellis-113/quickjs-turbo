"""Repeatable macOS merge gate covering header search, conditional interfaces, target options, Debug/pregen ABI, consumer run, and XCFramework staging."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import tempfile
import time

DEFAULT_NDEBUG_ABI_ERRORS = (
    "Pregen bundle requires debug_build=OFF (NDEBUG defined, 24-byte JSString)",
    "effective NDEBUG ABI does not match pregen bundle",
    "MACOS_ARM64 requires NDEBUG (24-byte JSString ABI)",
    "MACOS_X86_64 requires NDEBUG (24-byte JSString layout)",
    "macOS size: JSString",
    "aarch64 size: JSString",
)
ARM64_FORBIDDEN_OPT_ERRORS = (
    "MACOS_ARM64 forbidden compile option '-fno-signed-zeros'",
    "MACOS_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics",
)
X86_FORBIDDEN_OPT_ERRORS = (
    "MACOS_X86_64 forbidden compile option '-fno-signed-zeros'",
    "MACOS_X86_64 requires IEEE double arithmetic, signed zero and NaN semantics",
)
_DIAG_LINE_RE = re.compile(
    r"(?:^|\s)(?:fatal\s+)?error:|static_assert failed|CMake Error|MACOS_(?:ARM64|X86_64) forbidden compile option",
    re.IGNORECASE,
)


def _run(cmd, *, cwd=None, env=None):
    return subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True)


def _deploy_target(arch):
    return "12.0" if arch == "arm64" else "13.0"


def _extract_diagnostic_lines(output: str) -> list[str]:
    return [line for line in output.splitlines() if _DIAG_LINE_RE.search(line)]


def _write_parent_case(
    case_dir: Path,
    *,
    vm_source: Path,
    pregen_dir: Path | None,
    backend: str,
    debugger: str,
    setup_cmake: str,
    headers: dict[str, str],
    with_consumer: bool = False,
    use_pregen: bool = True,
    post_cmake: str = "",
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
    pregen_lines = ""
    if use_pregen:
        assert pregen_dir is not None
        pregen_lines = (
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        )
    else:
        pregen_lines = 'set(QJS_USE_PREGEN_ASM OFF CACHE BOOL "" FORCE)\n'
    (src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        f"project(gate_{case_dir.name} LANGUAGES C)\n"
        f"{setup_cmake}\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        f"{pregen_lines}"
        f'set(QJS_FRAME_BACKEND "{backend}" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        f"{post_cmake}\n"
        f"{consumer_block}",
        encoding="utf-8",
    )
    return src, case_dir / "bld"


def _check_case(
    work: Path,
    *,
    name: str,
    vm_source: Path,
    pregen_dir: Path | None,
    arch: str,
    backend: str,
    debugger: str,
    setup_cmake: str,
    headers: dict[str, str],
    expect_build_ok: bool,
    expect_err_substrs: tuple[str, ...] = DEFAULT_NDEBUG_ABI_ERRORS,
    target: str = "qjs",
    with_consumer: bool = False,
    generator: str = "Ninja",
    config: str = "Release",
    extra_cmake: tuple[str, ...] = (),
    use_pregen: bool = True,
    expected_effective: str | None = None,
    allow_configure_reject: bool = False,
    post_cmake: str = "",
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
        use_pregen=use_pregen,
        post_cmake=post_cmake,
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
        if not expect_build_ok and allow_configure_reject:
            cfg_collapsed = " ".join((cfg.stdout + " " + cfg.stderr).split())
            if not any(substr in cfg_collapsed for substr in expect_err_substrs):
                raise AssertionError(
                    f"[{arch}/{name}] configure rejected without expected ABI diagnostic {expect_err_substrs!r}:\n"
                    f"{cfg.stdout}\n{cfg.stderr}"
                )
            return bld
        raise AssertionError(
            f"[{arch}/{name}] unexpected configure failure:\n{cfg.stdout}\n{cfg.stderr}"
        )
    backend_info = json.loads((bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    want_effective = expected_effective if expected_effective is not None else backend
    if backend_info["effective"] != want_effective:
        raise AssertionError(
            f"[{arch}/{name}] expected backend {want_effective}, got {backend_info}"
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
                f"[{arch}/{name}] expected build rejection matching {expect_err_substrs!r}, but build succeeded"
            )
        diag_lines = _extract_diagnostic_lines(combined)
        if not any(substr in line for line in diag_lines for substr in expect_err_substrs):
            raise AssertionError(
                f"[{arch}/{name}] expected diagnostic line matching {expect_err_substrs!r}, "
                f"got diagnostic lines {diag_lines!r}\nFull output:\n{combined}"
            )
    return bld


def check_header_and_conditional_matrix(
    work: Path, vm_source: Path, pregen_dir: Path, arch: str, backend: str, debugger: str
):
    # Self-test: unrelated compiler failure MUST NOT be misclassified as an ABI diagnostic pass.
    unrelated_masked = False
    try:
        _check_case(
            work,
            name="selftest_unrelated_error",
            vm_source=vm_source,
            pregen_dir=pregen_dir,
            arch=arch,
            backend=backend,
            debugger=debugger,
            setup_cmake=(
                'include_directories("${CMAKE_CURRENT_SOURCE_DIR}/inc")\n'
                "add_compile_options(-include application_config.h)"
            ),
            headers={"inc/application_config.h": "#error UNRELATED_COMPILE_FAILURE"},
            expect_build_ok=False,
        )
        unrelated_masked = True
    except AssertionError as exc:
        if "expected diagnostic line matching" not in str(exc):
            raise
    if unrelated_masked:
        raise AssertionError(
            f"[{arch}] gate falsely accepted #error UNRELATED_COMPILE_FAILURE as an ABI error"
        )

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
        allow_configure_reject=True,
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
        allow_configure_reject=True,
    )
    # Late-attached INTERFACE -UNDEBUG (after add_subdirectory) must still be caught at build time.
    _check_case(
        work,
        name="cond_iface_late_release_undef",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        post_cmake=(
            "add_library(late_undef INTERFACE)\n"
            "target_compile_options(late_undef INTERFACE $<$<CONFIG:Release>:-UNDEBUG>)\n"
            "target_link_libraries(qjs PRIVATE late_undef)"
        ),
        headers={},
        expect_build_ok=False,
        allow_configure_reject=False,
    )
    # Optional $<TARGET_NAME_IF_EXISTS:...> carrying -UNDEBUG must be caught on common pregen entry.
    _check_case(
        work,
        name="cond_iface_opt_dep_release_undef",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(opt_undef INTERFACE)\n"
            "target_compile_options(opt_undef INTERFACE -UNDEBUG)\n"
            "link_libraries($<TARGET_NAME_IF_EXISTS:opt_undef> $<TARGET_NAME_IF_EXISTS:missing_opt_target>)"
        ),
        headers={},
        expect_build_ok=False,
        allow_configure_reject=True,
    )
    print(f"MERGE_GATE_HEADERS_AND_COND_IFACE_OK arch={arch} backend={backend}")


def check_macos_interface_fp_options(
    work: Path, vm_source: Path, pregen_dir: Path, arch: str, backend: str, debugger: str
):
    pfx = "arm64" if arch == "arm64" else "x86"
    flags_check_lib = f"qjs-macos-{pfx}-flags-check-lib"
    forbidden_opt_errors = (
        ARM64_FORBIDDEN_OPT_ERRORS if backend == "MACOS_ARM64" else X86_FORBIDDEN_OPT_ERRORS
    )
    # Verify forbidden FP flags (e.g. -fno-signed-zeros) passed via parent INTERFACE
    # libraries (unconditional, conditional Release, transitive) are rejected on BOTH
    # qjs-core and qjs, while Debug-only conditional flags remain accepted in Release.
    for target in ("qjs-core", "qjs"):
        _check_case(
            work,
            name=f"{pfx}_iface_nsz_{target.replace('-', '_')}",
            vm_source=vm_source,
            pregen_dir=pregen_dir,
            arch=arch,
            backend=backend,
            debugger=debugger,
            setup_cmake=(
                "add_library(fp_cfg INTERFACE)\n"
                "target_compile_options(fp_cfg INTERFACE -fno-signed-zeros)\n"
                "link_libraries(fp_cfg)"
            ),
            headers={},
            expect_build_ok=False,
            allow_configure_reject=True,
            expect_err_substrs=forbidden_opt_errors,
            target=target,
        )
    _check_case(
        work,
        name=f"{pfx}_iface_nsz_release_cond",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(leaf_fp INTERFACE)\n"
            "target_compile_options(leaf_fp INTERFACE $<$<CONFIG:Release>:-fno-signed-zeros>)\n"
            "add_library(mid_fp INTERFACE)\n"
            "target_link_libraries(mid_fp INTERFACE $<$<CONFIG:Release>:leaf_fp>)\n"
            "link_libraries(mid_fp)"
        ),
        headers={},
        expect_build_ok=False,
        allow_configure_reject=True,
        expect_err_substrs=forbidden_opt_errors,
        target="qjs",
    )
    _check_case(
        work,
        name=f"{pfx}_iface_nsz_debug_only_ok",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(fp_cfg INTERFACE)\n"
            "target_compile_options(fp_cfg INTERFACE $<$<CONFIG:Debug>:-fno-signed-zeros>)\n"
            "link_libraries(fp_cfg)"
        ),
        headers={},
        expect_build_ok=True,
        target="qjs",
    )
    # Legal target-type-gated -Wall (via both INTERFACE target and direct add_compile_options)
    # must succeed through CMake generate and compile on both qjs-core (OBJECT) and qjs (STATIC).
    _check_case(
        work,
        name=f"{pfx}_target_type_wall_iface_ok",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_library(warn_cfg INTERFACE)\n"
            "target_compile_options(warn_cfg INTERFACE $<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,STATIC_LIBRARY>:-Wall>)\n"
            "link_libraries(warn_cfg)"
        ),
        headers={},
        expect_build_ok=True,
        target="qjs",
    )
    _check_case(
        work,
        name=f"{pfx}_target_type_wall_dir_ok",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=(
            "add_compile_options($<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,STATIC_LIBRARY>:-Wall>)"
        ),
        headers={},
        expect_build_ok=True,
        target="qjs",
    )
    # Directory-scoped non-GLOBAL IMPORTED target created inside an sdk/ subdirectory
    # injecting -fno-signed-zeros must be caught on BOTH qjs-core and qjs.
    for target in ("qjs-core", "qjs"):
        case_dir = work / f"{pfx}_sdk_imported_nsz_{target.replace('-', '_')}"
        src = case_dir / "src"
        sdk_dir = src / "sdk"
        sdk_dir.mkdir(parents=True, exist_ok=True)
        (src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            f"project(gate_{case_dir.name} LANGUAGES C)\n"
            "add_subdirectory(sdk)\n",
            encoding="utf-8",
        )
        (sdk_dir / "CMakeLists.txt").write_text(
            "add_library(sdk_fp INTERFACE IMPORTED)\n"
            "set_target_properties(sdk_fp PROPERTIES INTERFACE_COMPILE_OPTIONS -fno-signed-zeros)\n"
            "link_libraries(sdk_fp)\n"
            'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
            f'set(QJS_FRAME_BACKEND "{backend}" CACHE STRING "" FORCE)\n'
            f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n',
            encoding="utf-8",
        )
        bld = case_dir / "bld"
        cfg = _run(
            [
                "cmake",
                "-S",
                str(src),
                "-B",
                str(bld),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                f"-DCMAKE_OSX_ARCHITECTURES={arch}",
                f"-DCMAKE_OSX_DEPLOYMENT_TARGET={_deploy_target(arch)}",
            ]
        )
        if cfg.returncode != 0:
            cfg_collapsed = " ".join((cfg.stdout + " " + cfg.stderr).split())
            if any(substr in cfg_collapsed for substr in forbidden_opt_errors):
                continue
            raise AssertionError(
                f"[{arch}/{case_dir.name}] unexpected configure failure:\n{cfg.stdout}\n{cfg.stderr}"
            )
        res = _run(["cmake", "--build", str(bld), "--parallel", "4", "--target", target])
        combined = res.stdout + "\n" + res.stderr
        if res.returncode == 0:
            raise AssertionError(
                f"[{arch}/{case_dir.name}] expected SDK IMPORTED -fno-signed-zeros rejection on {target}, but build succeeded"
            )
        diag_lines = _extract_diagnostic_lines(combined)
        if not any(substr in line for line in diag_lines for substr in forbidden_opt_errors):
            raise AssertionError(
                f"[{arch}/{case_dir.name}] expected diagnostic line matching {forbidden_opt_errors!r}, "
                f"got {diag_lines!r}\nFull output:\n{combined}"
            )
    # Per-source-file -fno-signed-zeros on dtoa.c alone must be caught on qjs.
    _check_case(
        work,
        name=f"{pfx}_per_source_dtoa_nsz",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        post_cmake=(
            f'set_source_files_properties("{(vm_source.parent / "dtoa.c").as_posix()}" '
            "TARGET_DIRECTORY qjs PROPERTIES COMPILE_OPTIONS -fno-signed-zeros)"
        ),
        headers={},
        expect_build_ok=False,
        expect_err_substrs=forbidden_opt_errors,
        target="qjs",
    )
    # Paired direct vs @flags.rsp response file on the exact same source file (extra.c):
    # both MUST fail BEFORE producing extra.c.o, while a legal @ok.rsp (-Wall) passes.
    bld_direct = _check_case(
        work,
        name=f"{pfx}_cond_source_release_nsz",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        post_cmake=(
            "target_sources(qjs PRIVATE $<$<CONFIG:Release>:${CMAKE_CURRENT_SOURCE_DIR}/extra.c>)\n"
            'set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/extra.c" '
            "TARGET_DIRECTORY qjs PROPERTIES COMPILE_OPTIONS -fno-signed-zeros)"
        ),
        headers={"extra.c": "int qjs_extra_tu(void) { return 1; }"},
        expect_build_ok=False,
        expect_err_substrs=forbidden_opt_errors,
        target="qjs",
    )
    if list(bld_direct.rglob("*extra.c.o")):
        raise AssertionError("Direct -fno-signed-zeros produced extra.c.o despite rejection")

    bld_rsp = _check_case(
        work,
        name=f"{pfx}_rsp_file_nsz",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        post_cmake=(
            "target_sources(qjs PRIVATE $<$<CONFIG:Release>:${CMAKE_CURRENT_SOURCE_DIR}/extra.c>)\n"
            'set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/extra.c" '
            'TARGET_DIRECTORY qjs PROPERTIES COMPILE_OPTIONS "@${CMAKE_CURRENT_SOURCE_DIR}/flags.rsp")'
        ),
        headers={
            "extra.c": "int qjs_extra_tu(void) { return 1; }",
            "flags.rsp": "-fno-signed-zeros",
        },
        expect_build_ok=False,
        expect_err_substrs=forbidden_opt_errors,
        target="qjs",
    )
    if list(bld_rsp.rglob("*extra.c.o")):
        raise AssertionError("@flags.rsp -fno-signed-zeros produced extra.c.o despite rejection")
    # Also verify the standalone CheckCompileOptions.cmake custom target itself rejects @flags.rsp
    # (independent of the compile-launcher wrapper check-c-compile-options.sh).
    rsp_check_only = _run(["cmake", "--build", str(bld_rsp), "--target", flags_check_lib])
    rsp_check_out = rsp_check_only.stdout + "\n" + rsp_check_only.stderr
    if rsp_check_only.returncode == 0:
        raise AssertionError(
            "Standalone CheckCompileOptions target unexpectedly succeeded on @flags.rsp -fno-signed-zeros"
        )
    rsp_diag_lines = _extract_diagnostic_lines(rsp_check_out)
    if not any(substr in line for line in rsp_diag_lines for substr in forbidden_opt_errors):
        raise AssertionError(
            f"Standalone CheckCompileOptions target failed with unexpected diagnostics: {rsp_diag_lines!r}\n"
            f"Full output:\n{rsp_check_out}"
        )

    _check_case(
        work,
        name=f"{pfx}_rsp_file_wall_ok",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        post_cmake=(
            "target_sources(qjs PRIVATE $<$<CONFIG:Release>:${CMAKE_CURRENT_SOURCE_DIR}/extra.c>)\n"
            'set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/extra.c" '
            'TARGET_DIRECTORY qjs PROPERTIES COMPILE_OPTIONS "@${CMAKE_CURRENT_SOURCE_DIR}/ok.rsp")'
        ),
        headers={
            "extra.c": "int qjs_extra_tu(void) { return 1; }",
            "ok.rsp": "-Wall",
        },
        expect_build_ok=True,
        target="qjs",
    )
    # Relative @sdk-flags.rsp shadowing check under Ninja: Ninja runs clang from the
    # top-level build directory, NOT the VM subdirectory (qjs_sub/).
    # - Case A: top-level sdk-flags.rsp has -Wall, qjs_sub/sdk-flags.rsp has -fno-signed-zeros
    #   -> BOTH standalone CheckCompileOptions and full qjs build MUST SUCCEED.
    # - Case B (swapped): top-level has -fno-signed-zeros, qjs_sub/ has -Wall
    #   -> standalone CheckCompileOptions MUST REJECT AND full qjs build MUST FAIL before extra.c.o.
    for rel_name, top_rsp, sub_rsp, expect_ok in (
        (f"{pfx}_rel_rsp_top_wall_sub_nsz_ok", "-Wall\n", "-fno-signed-zeros\n", True),
        (f"{pfx}_rel_rsp_top_nsz_sub_wall_reject", "-fno-signed-zeros\n", "-Wall\n", False),
    ):
        src_rel, bld_rel = _write_parent_case(
            work / rel_name,
            vm_source=vm_source,
            pregen_dir=pregen_dir,
            backend=backend,
            debugger=debugger,
            setup_cmake="",
            post_cmake=(
                "target_sources(qjs PRIVATE $<$<CONFIG:Release>:${CMAKE_CURRENT_SOURCE_DIR}/extra.c>)\n"
                'set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/extra.c" '
                'TARGET_DIRECTORY qjs PROPERTIES COMPILE_OPTIONS "@sdk-flags.rsp")'
            ),
            headers={"extra.c": "int qjs_extra_tu(void) { return 1; }"},
            with_consumer=False,
        )
        cfg_rel = _run(
            [
                "cmake",
                "-S",
                str(src_rel),
                "-B",
                str(bld_rel),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                f"-DCMAKE_OSX_ARCHITECTURES={arch}",
                f"-DCMAKE_OSX_DEPLOYMENT_TARGET={_deploy_target(arch)}",
            ]
        )
        if cfg_rel.returncode != 0:
            raise AssertionError(
                f"[{arch}/{rel_name}] unexpected configure failure:\n{cfg_rel.stdout}\n{cfg_rel.stderr}"
            )
        (bld_rel / "sdk-flags.rsp").write_text(top_rsp, encoding="utf-8")
        (bld_rel / "qjs_sub" / "sdk-flags.rsp").write_text(sub_rsp, encoding="utf-8")
        chk_rel = _run(["cmake", "--build", str(bld_rel), "--target", flags_check_lib])
        chk_out = chk_rel.stdout + "\n" + chk_rel.stderr
        if expect_ok:
            if chk_rel.returncode != 0:
                raise AssertionError(
                    f"[{arch}/{rel_name}] standalone precheck wrongly rejected top=-Wall sub=-fno-signed-zeros:\n{chk_out}"
                )
            bld_r = _run(["cmake", "--build", str(bld_rel), "--parallel", "4", "--target", "qjs"])
            if bld_r.returncode != 0:
                raise AssertionError(
                    f"[{arch}/{rel_name}] qjs build failed despite top=-Wall:\n{bld_r.stdout}\n{bld_r.stderr}"
                )
        else:
            if chk_rel.returncode == 0:
                raise AssertionError(
                    f"[{arch}/{rel_name}] standalone precheck wrongly accepted top=-fno-signed-zeros sub=-Wall"
                )
            rel_diags = _extract_diagnostic_lines(chk_out)
            if not any(substr in line for line in rel_diags for substr in forbidden_opt_errors):
                raise AssertionError(
                    f"[{arch}/{rel_name}] standalone precheck failed with unexpected diagnostics: {rel_diags!r}\n{chk_out}"
                )
            bld_r = _run(["cmake", "--build", str(bld_rel), "--parallel", "4", "--target", "qjs"])
            if bld_r.returncode == 0:
                raise AssertionError(
                    f"[{arch}/{rel_name}] qjs build unexpectedly succeeded with top=-fno-signed-zeros"
                )
            if list(bld_rel.rglob("*extra.c.o")):
                raise AssertionError(
                    f"[{arch}/{rel_name}] produced extra.c.o despite top=-fno-signed-zeros"
                )
    _check_case(
        work,
        name=f"{pfx}_cond_source_debug_only_ok",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake="",
        post_cmake=(
            "target_sources(qjs PRIVATE $<$<CONFIG:Debug>:${CMAKE_CURRENT_SOURCE_DIR}/extra.c>)\n"
            'set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/extra.c" '
            "TARGET_DIRECTORY qjs PROPERTIES COMPILE_OPTIONS -fno-signed-zeros)"
        ),
        headers={"extra.c": "int qjs_extra_tu(void) { return 1; }"},
        expect_build_ok=True,
        target="qjs",
    )
    print(
        f"MERGE_GATE_{pfx.upper()}_IFACE_FP_OK rejects=unconditional,release-transitive,sdk-imported,per-source-dtoa,cond-source-release,rsp-file accepts=debug-only,target-type-wall,cond-source-debug,rsp-wall"
    )


def check_x86_debug_and_pregen_ndebug(
    work: Path,
    vm_source: Path,
    pregen_dir: Path,
    debugger: str,
    run_native: bool,
):
    # 1. Default Debug source build + AUTO -> falls back to PORTABLE and runs 21 * 2 == 42
    bld_auto = _check_case(
        work,
        name="x86_src_debug_auto_portable",
        vm_source=vm_source,
        pregen_dir=None,
        arch="x86_64",
        backend="AUTO",
        expected_effective="PORTABLE",
        debugger=debugger,
        setup_cmake="",
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Debug",
        use_pregen=False,
    )
    exe_auto = bld_auto / "gate_consumer"
    archs = _run(["lipo", "-archs", str(exe_auto)]).stdout.strip()
    if archs != "x86_64":
        raise AssertionError(f"Expected Debug PORTABLE consumer arch x86_64, got {archs!r}")
    if run_native:
        out = _run([str(exe_auto)])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Debug PORTABLE consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r} err={out.stderr!r}"
            )

    # 2. Default Debug source build + explicit MACOS_X86_64 -> fails fast at configure time
    src_exp, bld_exp = _write_parent_case(
        work / "x86_src_debug_explicit_reject",
        vm_source=vm_source,
        pregen_dir=None,
        backend="MACOS_X86_64",
        debugger=debugger,
        setup_cmake="",
        headers={},
        with_consumer=False,
        use_pregen=False,
    )
    cfg_exp = _run(
        [
            "cmake",
            "-S",
            str(src_exp),
            "-B",
            str(bld_exp),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    cfg_exp_text = " ".join((cfg_exp.stdout + " " + cfg_exp.stderr).split())
    if (
        cfg_exp.returncode == 0
        or "MACOS_X86_64 requires NDEBUG (24-byte JSString layout)" not in cfg_exp_text
    ):
        raise AssertionError(
            f"Expected explicit MACOS_X86_64 Debug source configure rejection:\n{cfg_exp.stdout}\n{cfg_exp.stderr}"
        )

    # 3. Single-config Debug + -DNDEBUG + Release pregen -> selects MACOS_X86_64 and returns 42
    bld_dbg_nd = _check_case(
        work,
        name="x86_pregen_debug_with_ndebug",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="AUTO",
        expected_effective="MACOS_X86_64",
        debugger=debugger,
        setup_cmake="",
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Debug",
        extra_cmake=("-DCMAKE_C_FLAGS=-DNDEBUG",),
        use_pregen=True,
    )
    exe_dbg_nd = bld_dbg_nd / "gate_consumer"
    archs = _run(["lipo", "-archs", str(exe_dbg_nd)]).stdout.strip()
    if archs != "x86_64":
        raise AssertionError(f"Expected Debug+NDEBUG consumer arch x86_64, got {archs!r}")
    if run_native:
        out = _run([str(exe_dbg_nd)])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Debug+NDEBUG consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r} err={out.stderr!r}"
            )

    # 4. Single-config Debug + -DNDEBUG overridden by INTERFACE -UNDEBUG -> rejected with ABI diagnostic
    for target in ("qjs-core", "qjs"):
        _check_case(
            work,
            name=f"x86_pregen_debug_ndebug_iface_undef_{target.replace('-', '_')}",
            vm_source=vm_source,
            pregen_dir=pregen_dir,
            arch="x86_64",
            backend="MACOS_X86_64",
            debugger=debugger,
            setup_cmake=(
                "add_library(undef_cfg INTERFACE)\n"
                "target_compile_options(undef_cfg INTERFACE -UNDEBUG)\n"
                "link_libraries(undef_cfg)"
            ),
            headers={},
            expect_build_ok=False,
            allow_configure_reject=True,
            target=target,
            config="Debug",
            extra_cmake=("-DCMAKE_C_FLAGS=-DNDEBUG",),
            use_pregen=True,
        )

    # 5. Single-config Debug + NDEBUG defined via parent INTERFACE library -> accepted by both
    # MACOS_X86_64 and common pregen, builds consumer and runs 21 * 2 == 42
    bld_iface_nd = _check_case(
        work,
        name="x86_pregen_debug_iface_ndebug",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="AUTO",
        expected_effective="MACOS_X86_64",
        debugger=debugger,
        setup_cmake=(
            "add_library(ndebug_cfg INTERFACE)\n"
            "target_compile_definitions(ndebug_cfg INTERFACE NDEBUG)\n"
            "link_libraries(ndebug_cfg)"
        ),
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Debug",
        use_pregen=True,
    )
    exe_iface_nd = bld_iface_nd / "gate_consumer"
    archs = _run(["lipo", "-archs", str(exe_iface_nd)]).stdout.strip()
    if archs != "x86_64":
        raise AssertionError(f"Expected Debug+INTERFACE NDEBUG consumer arch x86_64, got {archs!r}")
    if run_native:
        out = _run([str(exe_iface_nd)])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Debug+INTERFACE NDEBUG consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r} err={out.stderr!r}"
            )

    # 6. Default Debug + target-type-gated -Wall (both direct and INTERFACE) MUST keep AUTO on PORTABLE
    for slug, setup in (
        (
            "dir",
            "add_compile_options($<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,STATIC_LIBRARY>:-Wall>)",
        ),
        (
            "iface",
            "add_library(warn_cfg INTERFACE)\n"
            "target_compile_options(warn_cfg INTERFACE $<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,STATIC_LIBRARY>:-Wall>)\n"
            "link_libraries(warn_cfg)",
        ),
    ):
        bld_warn = _check_case(
            work,
            name=f"x86_src_debug_target_type_wall_{slug}",
            vm_source=vm_source,
            pregen_dir=None,
            arch="x86_64",
            backend="AUTO",
            expected_effective="PORTABLE",
            debugger=debugger,
            setup_cmake=setup,
            headers={},
            expect_build_ok=True,
            target="gate_consumer",
            with_consumer=True,
            config="Debug",
            use_pregen=False,
        )
        if run_native:
            out = _run([str(bld_warn / "gate_consumer")])
            if out.returncode != 0 or out.stdout.strip() != "42":
                raise AssertionError(
                    f"Debug+target-type-Wall ({slug}) consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
                )

    # 7. Default Debug source build + sdk/ directory-scoped non-GLOBAL IMPORTED target defining NDEBUG
    sdk_case = work / "x86_src_debug_sdk_imported_ndebug"
    sdk_src = sdk_case / "src"
    (sdk_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sdk_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_sdk_ndebug LANGUAGES C)\n"
        "add_subdirectory(sdk)\n",
        encoding="utf-8",
    )
    (sdk_src / "sdk/CMakeLists.txt").write_text(
        "add_library(sdk_ndebug INTERFACE IMPORTED)\n"
        "set_target_properties(sdk_ndebug PROPERTIES INTERFACE_COMPILE_DEFINITIONS NDEBUG)\n"
        "link_libraries(sdk_ndebug)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n',
        encoding="utf-8",
    )
    sdk_bld = sdk_case / "bld"
    cfg_sdk = _run(
        [
            "cmake",
            "-S",
            str(sdk_src),
            "-B",
            str(sdk_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_sdk.returncode != 0:
        raise AssertionError(
            f"[x86_64/sdk_imported_ndebug] unexpected configure failure:\n{cfg_sdk.stdout}\n{cfg_sdk.stderr}"
        )
    sdk_backend = json.loads((sdk_bld / "sdk/qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if sdk_backend["effective"] != "MACOS_X86_64":
        raise AssertionError(f"Expected MACOS_X86_64 with sdk IMPORTED NDEBUG, got {sdk_backend}")
    bld_sdk = _run(["cmake", "--build", str(sdk_bld), "--parallel", "4", "--target", "qjs"])
    if bld_sdk.returncode != 0:
        raise AssertionError(
            f"[x86_64/sdk_imported_ndebug] build failed:\n{bld_sdk.stdout}\n{bld_sdk.stderr}"
        )
    # 8. Sibling sdk/ subdirectory using a PARENT FUNCTION (must NEVER be re-executed by
    # NdebugProbe!) and exporting a private non-GLOBAL IMPORTED warning-only target:
    # - Must NOT use CMake 3.21+ IMPORTED_TARGETS property.
    # - Under AUTO: safely falls back to PORTABLE (opaque private dep) and returns 42.
    # - Under explicit MACOS_X86_64: defers to real qjs-core/qjs macro assertions and returns 42.
    ndebug_probe_text = (vm_source / "cmake/common/NdebugProbe.cmake").read_text(encoding="utf-8")
    if "IMPORTED_TARGETS" in ndebug_probe_text:
        raise AssertionError("NdebugProbe.cmake must not use CMake 3.21+ IMPORTED_TARGETS property")

    sib_consumer_src = (
        '#include "quickjs.h"\n'
        "#include <stdio.h>\n"
        "int main(void) {\n"
        "    JSRuntime *rt = JS_NewRuntime();\n"
        "    JSContext *ctx = JS_NewContext(rt);\n"
        '    JSValue v = JS_Eval(ctx, "21 * 2", 6, "<sib>", JS_EVAL_TYPE_GLOBAL);\n'
        "    int32_t out = -1;\n"
        "    if (JS_IsException(v) || JS_ToInt32(ctx, &out, v) != 0) return 2;\n"
        '    printf("%d\\n", (int)out);\n'
        "    JS_FreeValue(ctx, v);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "    return out == 42 ? 0 : 3;\n"
        "}\n"
    )
    for req_backend, exp_backend in (("AUTO", "PORTABLE"), ("MACOS_X86_64", "MACOS_X86_64")):
        sib_case = work / f"x86_sibling_sdk_parent_fn_{req_backend.lower()}"
        sib_src = sib_case / "src"
        (sib_src / "sdk").mkdir(parents=True, exist_ok=True)
        (sib_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
        (sib_src / "sdk/CMakeLists.txt").write_text(
            "add_library(sdk::priv_warn INTERFACE IMPORTED)\n"
            "parent_apply_sdk_warn(sdk::priv_warn)\n"
            "add_library(sdk_pub INTERFACE)\n"
            "target_link_libraries(sdk_pub INTERFACE $<$<CONFIG:Release>:sdk::priv_warn>)\n",
            encoding="utf-8",
        )
        (sib_src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            f"project(gate_x86_sib_{req_backend.lower()} LANGUAGES C)\n"
            "function(parent_apply_sdk_warn tgt)\n"
            "    set_target_properties(${tgt} PROPERTIES INTERFACE_COMPILE_OPTIONS -Wall)\n"
            "endfunction()\n"
            "add_subdirectory(sdk)\n"
            "link_libraries(sdk_pub)\n"
            'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
            f'set(QJS_FRAME_BACKEND "{req_backend}" CACHE STRING "" FORCE)\n'
            f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
            "add_executable(gate_consumer consumer.c)\n"
            "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
            encoding="utf-8",
        )
        sib_bld = sib_case / "bld"
        cfg_sib = _run(
            [
                "cmake",
                "-S",
                str(sib_src),
                "-B",
                str(sib_bld),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCMAKE_OSX_ARCHITECTURES=x86_64",
                "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
            ]
        )
        if cfg_sib.returncode != 0:
            raise AssertionError(
                f"[x86_64/sibling_sdk_parent_fn_{req_backend}] configure failed:\n{cfg_sib.stdout}\n{cfg_sib.stderr}"
            )
        sib_backend = json.loads((sib_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
        if sib_backend["effective"] != exp_backend:
            raise AssertionError(
                f"Expected {exp_backend} for sibling SDK parent-fn ({req_backend}), got {sib_backend}"
            )
        bld_sib = _run(
            ["cmake", "--build", str(sib_bld), "--parallel", "4", "--target", "gate_consumer"]
        )
        if bld_sib.returncode != 0:
            raise AssertionError(
                f"[x86_64/sibling_sdk_parent_fn_{req_backend}] build failed:\n{bld_sib.stdout}\n{bld_sib.stderr}"
            )
        if run_native:
            out = _run([str(sib_bld / "gate_consumer")])
            if out.returncode != 0 or out.stdout.strip() != "42":
                raise AssertionError(
                    f"Sibling SDK parent-fn ({req_backend}) consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
                )

    # 9. Optional $<TARGET_NAME_IF_EXISTS:...> interface dependencies:
    # 9A: Debug + $<TARGET_NAME_IF_EXISTS:opt_ndebug> (defines NDEBUG) -> AUTO selects MACOS_X86_64 & returns 42
    bld_opt_nd = _check_case(
        work,
        name="x86_opt_dep_debug_ndebug",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="AUTO",
        expected_effective="MACOS_X86_64",
        debugger=debugger,
        setup_cmake=(
            "add_library(opt_ndebug INTERFACE)\n"
            "target_compile_definitions(opt_ndebug INTERFACE NDEBUG)\n"
            "link_libraries($<TARGET_NAME_IF_EXISTS:opt_ndebug>)"
        ),
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Debug",
        use_pregen=True,
    )
    if run_native:
        out = _run([str(bld_opt_nd / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Optional TARGET_NAME_IF_EXISTS NDEBUG consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )
    # 9B: Release + $<TARGET_NAME_IF_EXISTS:opt_undef> (-UNDEBUG) -> AUTO falls back to PORTABLE & returns 42
    bld_opt_ud = _check_case(
        work,
        name="x86_opt_dep_release_undef_auto",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="AUTO",
        expected_effective="PORTABLE",
        debugger=debugger,
        setup_cmake=(
            "add_library(opt_undef INTERFACE)\n"
            "target_compile_options(opt_undef INTERFACE -UNDEBUG)\n"
            "link_libraries($<TARGET_NAME_IF_EXISTS:opt_undef>)"
        ),
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Release",
        use_pregen=True,
    )
    if run_native:
        out = _run([str(bld_opt_ud / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Optional TARGET_NAME_IF_EXISTS -UNDEBUG AUTO consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )
    # 9C: Release + $<TARGET_NAME_IF_EXISTS:opt_undef> + explicit MACOS_X86_64 -> rejected with ABI diagnostic
    _check_case(
        work,
        name="x86_opt_dep_release_undef_explicit",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="MACOS_X86_64",
        debugger=debugger,
        setup_cmake=(
            "add_library(opt_undef INTERFACE)\n"
            "target_compile_options(opt_undef INTERFACE -UNDEBUG)\n"
            "link_libraries($<TARGET_NAME_IF_EXISTS:opt_undef>)"
        ),
        headers={},
        expect_build_ok=False,
        allow_configure_reject=True,
        config="Release",
        use_pregen=True,
    )
    # 10. Sibling sdk/ private IMPORTED target controlled by a PARENT VARIABLE:
    # 10A: Parent variable enables -UNDEBUG on private sdk::priv_undef:
    # - Release AUTO MUST safely fall back to PORTABLE (and return 42).
    # - Explicit MACOS_X86_64 MUST fail at compile time on real qjs-core/qjs with ABI diagnostic.
    sib_u_case = work / "x86_sibling_sdk_parent_var_undef_auto"
    sib_u_src = sib_u_case / "src"
    (sib_u_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sib_u_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (sib_u_src / "sdk/CMakeLists.txt").write_text(
        "add_library(sdk::priv_undef INTERFACE IMPORTED)\n"
        "if(PARENT_DISABLE_NDEBUG)\n"
        "    set_target_properties(sdk::priv_undef PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
        "endif()\n"
        "add_library(sdk_pub INTERFACE)\n"
        "target_link_libraries(sdk_pub INTERFACE sdk::priv_undef)\n",
        encoding="utf-8",
    )
    (sib_u_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_sib_undef LANGUAGES C)\n"
        "set(PARENT_DISABLE_NDEBUG ON)\n"
        "add_subdirectory(sdk)\n"
        "link_libraries(sdk_pub)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    sib_u_bld = sib_u_case / "bld"
    cfg_su = _run(
        [
            "cmake",
            "-S",
            str(sib_u_src),
            "-B",
            str(sib_u_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_su.returncode != 0:
        raise AssertionError(
            f"[x86_64/sibling_sdk_parent_var_undef_auto] configure failed:\n{cfg_su.stdout}\n{cfg_su.stderr}"
        )
    su_backend = json.loads((sib_u_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if su_backend["effective"] != "PORTABLE":
        raise AssertionError(
            f"Expected PORTABLE fallback when sibling SDK private target uses parent var -UNDEBUG, got {su_backend}"
        )
    bld_su = _run(
        ["cmake", "--build", str(sib_u_bld), "--parallel", "4", "--target", "gate_consumer"]
    )
    if bld_su.returncode != 0:
        raise AssertionError(
            f"[x86_64/sibling_sdk_parent_var_undef_auto] build failed:\n{bld_su.stdout}\n{bld_su.stderr}"
        )
    if run_native:
        out = _run([str(sib_u_bld / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Sibling SDK parent-var -UNDEBUG PORTABLE consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )

    sib_ue_case = work / "x86_sibling_sdk_parent_var_undef_explicit"
    sib_ue_src = sib_ue_case / "src"
    (sib_ue_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sib_ue_src / "sdk/CMakeLists.txt").write_text(
        (sib_u_src / "sdk/CMakeLists.txt").read_text(encoding="utf-8"), encoding="utf-8"
    )
    (sib_ue_src / "CMakeLists.txt").write_text(
        (sib_u_src / "CMakeLists.txt")
        .read_text(encoding="utf-8")
        .replace('QJS_FRAME_BACKEND "AUTO"', 'QJS_FRAME_BACKEND "MACOS_X86_64"')
        .replace("add_executable(gate_consumer consumer.c)\n", "")
        .replace("target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n", ""),
        encoding="utf-8",
    )
    sib_ue_bld = sib_ue_case / "bld"
    cfg_sue = _run(
        [
            "cmake",
            "-S",
            str(sib_ue_src),
            "-B",
            str(sib_ue_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_sue.returncode != 0:
        raise AssertionError(
            f"[x86_64/sibling_sdk_parent_var_undef_explicit] unexpected configure failure:\n{cfg_sue.stdout}\n{cfg_sue.stderr}"
        )
    bld_sue = _run(["cmake", "--build", str(sib_ue_bld), "--parallel", "4", "--target", "qjs"])
    sue_combined = bld_sue.stdout + "\n" + bld_sue.stderr
    if bld_sue.returncode == 0:
        raise AssertionError(
            "[x86_64/sibling_sdk_parent_var_undef_explicit] expected real target ABI rejection, but build succeeded"
        )
    sue_diags = _extract_diagnostic_lines(sue_combined)
    if not any(substr in line for line in sue_diags for substr in DEFAULT_NDEBUG_ABI_ERRORS):
        raise AssertionError(
            f"[x86_64/sibling_sdk_parent_var_undef_explicit] missing ABI diagnostic, got {sue_diags!r}"
        )

    # 10B: Private sdk::priv_ndebug defines NDEBUG -> Debug + explicit MACOS_X86_64 + Release pregen
    # defers to real qjs-core/qjs macro assertions, compiles cleanly, and returns 42.
    sib_n_case = work / "x86_sibling_sdk_private_ndebug"
    sib_n_src = sib_n_case / "src"
    (sib_n_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sib_n_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (sib_n_src / "sdk/CMakeLists.txt").write_text(
        "add_library(sdk::priv_ndebug INTERFACE IMPORTED)\n"
        "set_target_properties(sdk::priv_ndebug PROPERTIES INTERFACE_COMPILE_DEFINITIONS NDEBUG)\n"
        "add_library(sdk_pub INTERFACE)\n"
        "target_link_libraries(sdk_pub INTERFACE sdk::priv_ndebug)\n",
        encoding="utf-8",
    )
    (sib_n_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_sib_ndebug LANGUAGES C)\n"
        "add_subdirectory(sdk)\n"
        "link_libraries(sdk_pub)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "MACOS_X86_64" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    sib_n_bld = sib_n_case / "bld"
    cfg_sn = _run(
        [
            "cmake",
            "-S",
            str(sib_n_src),
            "-B",
            str(sib_n_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_sn.returncode != 0:
        raise AssertionError(
            f"[x86_64/sibling_sdk_private_ndebug] configure failed:\n{cfg_sn.stdout}\n{cfg_sn.stderr}"
        )
    sn_backend = json.loads((sib_n_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if sn_backend["effective"] != "MACOS_X86_64":
        raise AssertionError(
            f"Expected MACOS_X86_64 when explicit native defers to real target macro assertions, got {sn_backend}"
        )
    bld_sn = _run(
        ["cmake", "--build", str(sib_n_bld), "--parallel", "4", "--target", "gate_consumer"]
    )
    if bld_sn.returncode != 0:
        raise AssertionError(
            f"[x86_64/sibling_sdk_private_ndebug] build failed:\n{bld_sn.stdout}\n{bld_sn.stderr}"
        )
    if run_native:
        out = _run([str(sib_n_bld / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Sibling SDK private NDEBUG consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )

    # 11. $<TARGET_EXISTS:...> visibility (visible GLOBAL vs absent vs sibling PRIVATE non-GLOBAL):
    # 11A: SDK::feature exists globally -> NOT $<TARGET_EXISTS> does NOT emit -UNDEBUG -> MACOS_X86_64
    bld_te_ok = _check_case(
        work,
        name="x86_target_exists_feature_present",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="AUTO",
        expected_effective="MACOS_X86_64",
        debugger=debugger,
        setup_cmake=(
            "add_library(SDK::feature INTERFACE IMPORTED GLOBAL)\n"
            "add_library(sdk_feat_cfg INTERFACE)\n"
            "target_compile_options(sdk_feat_cfg INTERFACE $<$<NOT:$<TARGET_EXISTS:SDK::feature>>:-UNDEBUG>)\n"
            "link_libraries(sdk_feat_cfg)"
        ),
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Release",
        use_pregen=True,
    )
    if run_native:
        out = _run([str(bld_te_ok / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"TARGET_EXISTS present consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )
    # 11B: SDK::missing does NOT exist -> NOT $<TARGET_EXISTS> emits -UNDEBUG -> AUTO falls back to PORTABLE
    _check_case(
        work,
        name="x86_target_exists_feature_absent",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="x86_64",
        backend="AUTO",
        expected_effective="PORTABLE",
        debugger=debugger,
        setup_cmake=(
            "add_library(sdk_feat_cfg INTERFACE)\n"
            "target_compile_options(sdk_feat_cfg INTERFACE $<$<NOT:$<TARGET_EXISTS:SDK::missing>>:-UNDEBUG>)\n"
            "link_libraries(sdk_feat_cfg)"
        ),
        headers={},
        expect_build_ok=True,
        target="qjs",
        config="Release",
        use_pregen=True,
    )
    # 11C: Sibling sdk/ defines a PRIVATE non-GLOBAL IMPORTED target sdk::priv_only (NOT visible to caller):
    # $<TARGET_EXISTS:sdk::priv_only> MUST evaluate to 0 in caller scope -> Intel Release AUTO stays MACOS_X86_64!
    sib_te_case = work / "x86_target_exists_sibling_private_invisible"
    sib_te_src = sib_te_case / "src"
    (sib_te_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sib_te_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (sib_te_src / "sdk/CMakeLists.txt").write_text(
        "add_library(sdk::priv_only INTERFACE IMPORTED)\n"
        "add_library(sdk_te_pub INTERFACE)\n"
        "target_compile_options(sdk_te_pub INTERFACE $<$<TARGET_EXISTS:sdk::priv_only>:-UNDEBUG>)\n",
        encoding="utf-8",
    )
    (sib_te_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_sib_te LANGUAGES C)\n"
        "add_subdirectory(sdk)\n"
        "link_libraries(sdk_te_pub)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    sib_te_bld = sib_te_case / "bld"
    cfg_ste = _run(
        [
            "cmake",
            "-S",
            str(sib_te_src),
            "-B",
            str(sib_te_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_ste.returncode != 0:
        raise AssertionError(
            f"[x86_64/target_exists_sibling_private] configure failed:\n{cfg_ste.stdout}\n{cfg_ste.stderr}"
        )
    ste_backend = json.loads((sib_te_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if ste_backend["effective"] != "MACOS_X86_64":
        raise AssertionError(
            f"Expected MACOS_X86_64 when sibling private target is invisible to $<TARGET_EXISTS:...>, got {ste_backend}"
        )
    bld_ste = _run(
        ["cmake", "--build", str(sib_te_bld), "--parallel", "4", "--target", "gate_consumer"]
    )
    if bld_ste.returncode != 0:
        raise AssertionError(
            f"[x86_64/target_exists_sibling_private] build failed:\n{bld_ste.stdout}\n{bld_ste.stderr}"
        )
    if run_native:
        out = _run([str(sib_te_bld / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"TARGET_EXISTS sibling-private consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )

    # 12: Sibling sdk/ passes -UNDEBUG through $<TARGET_NAME_IF_EXISTS:Hidden::opts> on an
    # SDK interface target: AUTO MUST fall back cleanly to PORTABLE for BOTH source and pregen!
    for mode_label, use_pg in (("src", False), ("pregen", True)):
        opt_hid_case = work / f"x86_sib_opt_hidden_undef_{mode_label}"
        opt_hid_src = opt_hid_case / "src"
        (opt_hid_src / "sdk").mkdir(parents=True, exist_ok=True)
        (opt_hid_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
        (opt_hid_src / "sdk/CMakeLists.txt").write_text(
            "add_library(Hidden::opts INTERFACE IMPORTED)\n"
            "set_target_properties(Hidden::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
            "add_library(sdk_opt_pub INTERFACE)\n"
            "add_library(SDK::opt_pub ALIAS sdk_opt_pub)\n"
            "target_link_libraries(sdk_opt_pub INTERFACE $<TARGET_NAME_IF_EXISTS:Hidden::opts>)\n",
            encoding="utf-8",
        )
        pg_lines = (
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
            if use_pg
            else 'set(QJS_USE_PREGEN_ASM OFF CACHE BOOL "" FORCE)\n'
        )
        (opt_hid_src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            f"project(gate_x86_sib_opt_hid_{mode_label} LANGUAGES C)\n"
            "add_subdirectory(sdk)\n"
            "link_libraries(SDK::opt_pub)\n"
            'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
            f"{pg_lines}"
            'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
            f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
            "add_executable(gate_consumer consumer.c)\n"
            "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
            encoding="utf-8",
        )
        opt_hid_bld = opt_hid_case / "bld"
        cfg_oh = _run(
            [
                "cmake",
                "-S",
                str(opt_hid_src),
                "-B",
                str(opt_hid_bld),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCMAKE_OSX_ARCHITECTURES=x86_64",
                "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
            ]
        )
        if cfg_oh.returncode != 0:
            raise AssertionError(
                f"[x86_64/sib_opt_hidden_undef_{mode_label}] configure failed:\n{cfg_oh.stdout}\n{cfg_oh.stderr}"
            )
        oh_backend = json.loads(
            (opt_hid_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8")
        )
        if oh_backend["effective"] != "PORTABLE":
            raise AssertionError(
                f"Expected PORTABLE when sibling SDK links $<TARGET_NAME_IF_EXISTS:Hidden::opts> (-UNDEBUG) ({mode_label}), got {oh_backend}"
            )
        bld_oh = _run(
            ["cmake", "--build", str(opt_hid_bld), "--parallel", "4", "--target", "gate_consumer"]
        )
        if bld_oh.returncode != 0:
            raise AssertionError(
                f"[x86_64/sib_opt_hidden_undef_{mode_label}] build failed:\n{bld_oh.stdout}\n{bld_oh.stderr}"
            )
        if run_native:
            out = _run([str(opt_hid_bld / "gate_consumer")])
            if out.returncode != 0 or out.stdout.strip() != "42":
                raise AssertionError(
                    f"Sibling optional hidden-undef ({mode_label}) consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
                )

    # 12B: Negative control — top-level link_libraries($<TARGET_NAME_IF_EXISTS:Hidden::opts>)
    # CANNOT see sibling sdk/'s private Hidden::opts, so Intel Release AUTO stays MACOS_X86_64.
    top_opt_case = work / "x86_top_opt_hidden_invisible"
    top_opt_src = top_opt_case / "src"
    (top_opt_src / "sdk").mkdir(parents=True, exist_ok=True)
    (top_opt_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (top_opt_src / "sdk/CMakeLists.txt").write_text(
        "add_library(Hidden::opts INTERFACE IMPORTED)\n"
        "set_target_properties(Hidden::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n",
        encoding="utf-8",
    )
    (top_opt_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_top_opt_hid LANGUAGES C)\n"
        "add_subdirectory(sdk)\n"
        "link_libraries($<TARGET_NAME_IF_EXISTS:Hidden::opts>)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    top_opt_bld = top_opt_case / "bld"
    cfg_to = _run(
        [
            "cmake",
            "-S",
            str(top_opt_src),
            "-B",
            str(top_opt_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_to.returncode != 0:
        raise AssertionError(
            f"[x86_64/top_opt_hidden_invisible] configure failed:\n{cfg_to.stdout}\n{cfg_to.stderr}"
        )
    to_backend = json.loads((top_opt_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if to_backend["effective"] != "MACOS_X86_64":
        raise AssertionError(
            f"Expected MACOS_X86_64 when top-level $<TARGET_NAME_IF_EXISTS:Hidden::opts> cannot see sibling private target, got {to_backend}"
        )

    # 13: Plain system library link_libraries(sqlite3) vs link_libraries(-lsqlite3) in Release + AUTO:
    # BOTH MUST select MACOS_X86_64 and produce a working consumer calling sqlite3_libversion() + JS 21 * 2 == 42!
    sqlite_consumer_src = (
        "#include <stdio.h>\n"
        "#include <sqlite3.h>\n"
        '#include "quickjs.h"\n'
        "int main(void) {\n"
        "    if (!sqlite3_libversion()) return 10;\n"
        "    JSRuntime *rt = JS_NewRuntime();\n"
        "    JSContext *ctx = JS_NewContext(rt);\n"
        '    JSValue v = JS_Eval(ctx, "21 * 2", 6, "<gate>", JS_EVAL_TYPE_GLOBAL);\n'
        "    int32_t out = -1;\n"
        "    if (JS_IsException(v) || JS_ToInt32(ctx, &out, v) != 0) return 2;\n"
        '    printf("%d\\n", out);\n'
        "    JS_FreeValue(ctx, v);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "    return out == 42 ? 0 : 3;\n"
        "}\n"
    )
    for link_label, link_arg in (("bare_sqlite3", "sqlite3"), ("flag_lsqlite3", "-lsqlite3")):
        sq_case = work / f"x86_syslib_{link_label}"
        sq_src = sq_case / "src"
        sq_src.mkdir(parents=True, exist_ok=True)
        (sq_src / "consumer.c").write_text(sqlite_consumer_src, encoding="utf-8")
        (sq_src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            f"project(gate_x86_{link_label} LANGUAGES C)\n"
            f"link_libraries({link_arg})\n"
            'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
            'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
            f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
            "add_executable(gate_consumer consumer.c)\n"
            "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
            encoding="utf-8",
        )
        sq_bld = sq_case / "bld"
        cfg_sq = _run(
            [
                "cmake",
                "-S",
                str(sq_src),
                "-B",
                str(sq_bld),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCMAKE_OSX_ARCHITECTURES=x86_64",
                "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
            ]
        )
        if cfg_sq.returncode != 0:
            raise AssertionError(
                f"[x86_64/{link_label}] configure failed:\n{cfg_sq.stdout}\n{cfg_sq.stderr}"
            )
        sq_backend = json.loads((sq_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
        if sq_backend["effective"] != "MACOS_X86_64":
            raise AssertionError(
                f"Expected MACOS_X86_64 for top-level link_libraries({link_arg}), got {sq_backend}"
            )
        bld_sq = _run(
            ["cmake", "--build", str(sq_bld), "--parallel", "4", "--target", "gate_consumer"]
        )
        if bld_sq.returncode != 0:
            raise AssertionError(
                f"[x86_64/{link_label}] build failed:\n{bld_sq.stdout}\n{bld_sq.stderr}"
            )
        if run_native:
            out = _run([str(sq_bld / "gate_consumer")])
            if out.returncode != 0 or out.stdout.strip() != "42":
                raise AssertionError(
                    f"System sqlite3 ({link_arg}) consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
                )

    # 14: Sibling sdk/ passes -UNDEBUG via (A) a private ALIAS (bare name without "::")
    # and (B) a private IMPORTED target literally named "sqlite3":
    # AUTO MUST conservatively fall back to PORTABLE (both source and pregen) and run returning 42!
    priv_cases = [
        (
            "sib_priv_alias_src",
            False,
            "add_library(Hidden::opts INTERFACE IMPORTED)\n"
            "set_target_properties(Hidden::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
            "add_library(priv_alias ALIAS Hidden::opts)\n"
            "add_library(SDK::alias_pub INTERFACE IMPORTED GLOBAL)\n"
            'set_target_properties(SDK::alias_pub PROPERTIES INTERFACE_LINK_LIBRARIES "$<TARGET_NAME_IF_EXISTS:priv_alias>")\n',
            "link_libraries(SDK::alias_pub)\n",
        ),
        (
            "sib_priv_alias_pregen",
            True,
            "add_library(Hidden::opts INTERFACE IMPORTED)\n"
            "set_target_properties(Hidden::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
            "add_library(priv_alias ALIAS Hidden::opts)\n"
            "add_library(SDK::alias_pub INTERFACE IMPORTED GLOBAL)\n"
            'set_target_properties(SDK::alias_pub PROPERTIES INTERFACE_LINK_LIBRARIES "priv_alias")\n',
            "link_libraries(SDK::alias_pub)\n",
        ),
        (
            "sib_priv_named_sqlite3_pregen",
            True,
            "add_library(sqlite3 INTERFACE IMPORTED)\n"
            "set_target_properties(sqlite3 PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
            "add_library(sdk_sq_pub INTERFACE)\n"
            "target_link_libraries(sdk_sq_pub INTERFACE sqlite3)\n",
            "link_libraries(sdk_sq_pub)\n",
        ),
        (
            "sib_shadowed_same_name_sdk_opts",
            True,
            "add_library(SDK::opts INTERFACE IMPORTED)\n"
            "set_target_properties(SDK::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
            "add_library(sdk_sh_pub INTERFACE)\n"
            "target_link_libraries(sdk_sh_pub INTERFACE SDK::opts)\n",
            "add_library(SDK::opts INTERFACE IMPORTED)\n"
            "set_target_properties(SDK::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -Wall)\n"
            "link_libraries(sdk_sh_pub)\n",
        ),
        (
            "sib_shadowed_same_name_both_linked",
            False,
            "add_library(SDK::opts INTERFACE IMPORTED)\n"
            "set_target_properties(SDK::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
            "add_library(sdk_sh2_pub INTERFACE)\n"
            "target_link_libraries(sdk_sh2_pub INTERFACE SDK::opts)\n",
            "add_library(SDK::opts INTERFACE IMPORTED)\n"
            "set_target_properties(SDK::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -Wall)\n"
            "link_libraries(SDK::opts sdk_sh2_pub)\n",
        ),
    ]
    for pname, use_pg, sdk_cm, root_link in priv_cases:
        pcase = work / f"x86_{pname}"
        psrc = pcase / "src"
        (psrc / "sdk").mkdir(parents=True, exist_ok=True)
        (psrc / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
        (psrc / "sdk/CMakeLists.txt").write_text(sdk_cm, encoding="utf-8")
        pg_lines = (
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
            if use_pg
            else 'set(QJS_USE_PREGEN_ASM OFF CACHE BOOL "" FORCE)\n'
        )
        (psrc / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            f"project(gate_x86_{pname} LANGUAGES C)\n"
            "add_subdirectory(sdk)\n"
            f"{root_link}"
            'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
            f"{pg_lines}"
            'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
            f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
            "add_executable(gate_consumer consumer.c)\n"
            "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
            encoding="utf-8",
        )
        pbld = pcase / "bld"
        cfg_p = _run(
            [
                "cmake",
                "-S",
                str(psrc),
                "-B",
                str(pbld),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCMAKE_OSX_ARCHITECTURES=x86_64",
                "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
            ]
        )
        if cfg_p.returncode != 0:
            raise AssertionError(
                f"[x86_64/{pname}] configure failed:\n{cfg_p.stdout}\n{cfg_p.stderr}"
            )
        p_backend = json.loads((pbld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
        if p_backend["effective"] != "PORTABLE":
            raise AssertionError(
                f"Expected PORTABLE for sibling private target/alias ({pname}), got {p_backend}"
            )
        bld_p = _run(
            ["cmake", "--build", str(pbld), "--parallel", "4", "--target", "gate_consumer"]
        )
        if bld_p.returncode != 0:
            raise AssertionError(f"[x86_64/{pname}] build failed:\n{bld_p.stdout}\n{bld_p.stderr}")
        if run_native:
            out = _run([str(pbld / "gate_consumer")])
            if out.returncode != 0 or out.stdout.strip() != "42":
                raise AssertionError(
                    f"Sibling private target/alias ({pname}) consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
                )

    # 15A: Same SDK source directory configured into TWO build directories (sdk_a private
    # SDK::opts -UNDEBUG linked by sdk_pub; sdk_b IMPORTED GLOBAL SDK::opts -Wall):
    # BINARY_DIR identity MUST distinguish the two instances so Release AUTO falls back to PORTABLE!
    dup_case = work / "x86_same_src_two_blds"
    dup_src = dup_case / "src"
    (dup_src / "sdk").mkdir(parents=True, exist_ok=True)
    (dup_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (dup_src / "sdk/CMakeLists.txt").write_text(
        "if(SDK_MAKE_GLOBAL)\n"
        "  add_library(SDK::opts INTERFACE IMPORTED GLOBAL)\n"
        "  set_target_properties(SDK::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -Wall)\n"
        "else()\n"
        "  add_library(SDK::opts INTERFACE IMPORTED)\n"
        "  set_target_properties(SDK::opts PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
        "  add_library(sdk_dup_pub INTERFACE)\n"
        "  target_link_libraries(sdk_dup_pub INTERFACE SDK::opts)\n"
        "endif()\n",
        encoding="utf-8",
    )
    (dup_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_same_src_two_blds LANGUAGES C)\n"
        "set(SDK_MAKE_GLOBAL OFF)\n"
        "add_subdirectory(sdk sdk_a)\n"
        "set(SDK_MAKE_GLOBAL ON)\n"
        "add_subdirectory(sdk sdk_b)\n"
        "link_libraries(sdk_dup_pub)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    dup_bld = dup_case / "bld"
    cfg_dup = _run(
        [
            "cmake",
            "-S",
            str(dup_src),
            "-B",
            str(dup_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_dup.returncode != 0:
        raise AssertionError(
            f"[x86_64/same_src_two_blds] configure failed:\n{cfg_dup.stdout}\n{cfg_dup.stderr}"
        )
    dup_backend = json.loads((dup_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if dup_backend["effective"] != "PORTABLE":
        raise AssertionError(
            f"Expected PORTABLE when same SDK source is added to two build dirs, got {dup_backend}"
        )
    bld_dup = _run(
        ["cmake", "--build", str(dup_bld), "--parallel", "4", "--target", "gate_consumer"]
    )
    if bld_dup.returncode != 0:
        raise AssertionError(
            f"[x86_64/same_src_two_blds] build failed:\n{bld_dup.stdout}\n{bld_dup.stderr}"
        )
    if run_native:
        out = _run([str(dup_bld / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Same-src two-blds consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )

    # 15B: Parent interface in root/ references $<TARGET_NAME_IF_EXISTS:Sub::opts> declared
    # ONLY as a private IMPORTED target in child sub/ (enclosing qjs_sub/) with NDEBUG:
    # Debug AUTO MUST NOT mistake Sub::opts as visible in root/ and MUST fall back to PORTABLE!
    pchild_case = work / "x86_parent_opt_child_priv"
    pchild_src = pchild_case / "src"
    (pchild_src / "sub").mkdir(parents=True, exist_ok=True)
    (pchild_src / "sub/consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (pchild_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_x86_parent_opt_child_priv LANGUAGES C)\n"
        "add_library(parent_opt_iface INTERFACE)\n"
        "target_link_libraries(parent_opt_iface INTERFACE $<TARGET_NAME_IF_EXISTS:Sub::opts>)\n"
        "link_libraries(parent_opt_iface)\n"
        "add_subdirectory(sub)\n",
        encoding="utf-8",
    )
    (pchild_src / "sub/CMakeLists.txt").write_text(
        "add_library(Sub::opts INTERFACE IMPORTED)\n"
        "set_target_properties(Sub::opts PROPERTIES INTERFACE_COMPILE_DEFINITIONS NDEBUG)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    pchild_bld = pchild_case / "bld"
    cfg_pc = _run(
        [
            "cmake",
            "-S",
            str(pchild_src),
            "-B",
            str(pchild_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DCMAKE_OSX_ARCHITECTURES=x86_64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0",
        ]
    )
    if cfg_pc.returncode != 0:
        raise AssertionError(
            f"[x86_64/parent_opt_child_priv] configure failed:\n{cfg_pc.stdout}\n{cfg_pc.stderr}"
        )
    pc_backend = json.loads(
        (pchild_bld / "sub/qjs_sub/interpreter-backend.json").read_text("utf-8")
    )
    if pc_backend["effective"] != "PORTABLE":
        raise AssertionError(
            f"Expected PORTABLE when parent interface references child-only private Sub::opts, got {pc_backend}"
        )
    bld_pc = _run(
        ["cmake", "--build", str(pchild_bld), "--parallel", "4", "--target", "gate_consumer"]
    )
    if bld_pc.returncode != 0:
        raise AssertionError(
            f"[x86_64/parent_opt_child_priv] build failed:\n{bld_pc.stdout}\n{bld_pc.stderr}"
        )
    if run_native:
        out = _run([str(pchild_bld / "sub/gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"Parent-opt child-priv consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )

    print(
        f"MERGE_GATE_X86_DEBUG_ABI_OK executed={run_native} iface_ndebug=OK target_type_wall=OK sibling_sdk_parent_fn_var=OK opt_dep=OK target_exists_visibility=OK sib_opt_hidden=OK syslib_sqlite3=OK sib_priv_alias_and_sqlite3=OK same_src_two_blds=OK parent_opt_child_priv=OK"
    )


def check_apple_non_macos_jit_gate(
    work: Path,
    vm_source: Path,
    pregen_dir: Path,
    arch: str,
    backend: str,
    debugger: str,
):
    # Verify Mac Catalyst via add_compile_options(-target <arch>-apple-ios14.0-macabi) + explicit
    # QJS_BASELINE_JIT=ON keeps native Mach-O TVM active while compiling out 100% of TJIT+RJIT,
    # and that passing a macOS baseline_jit=ON pregen bundle cleanly falls back to PORTABLE under AUTO
    # (and fails fast with an actionable diagnostic when the Mach-O backend is explicitly forced).
    macabi_triple = f"{arch}-apple-ios14.0-macabi"
    cat_bld = _check_case(
        work,
        name="catalyst_dir_opt_jit_off",
        vm_source=vm_source,
        pregen_dir=None,
        arch=arch,
        backend="AUTO",
        debugger=debugger,
        setup_cmake=f"add_compile_options(-target {macabi_triple})",
        headers={},
        expect_build_ok=True,
        extra_cmake=("-DQJS_BASELINE_JIT=ON",),
        use_pregen=False,
        expected_effective=backend,
    )
    bp = json.loads((cat_bld / "qjs_sub/generated/backports/BACKPORTS.json").read_text("utf-8"))
    if bp.get("baseline_jit") is not False:
        raise AssertionError(f"[{arch}] Expected Mac Catalyst baseline_jit=False, got {bp}")
    nm_out = _run(["nm", str(cat_bld / "qjs_sub/libqjs.a")]).stdout
    for forbidden_sym in ("tjit_compile_function", "rjit_compile", "pthread_jit_write_protect_np"):
        if forbidden_sym in nm_out:
            raise AssertionError(
                f"[{arch}] Forbidden JIT symbol {forbidden_sym!r} leaked into Mac Catalyst libqjs.a"
            )

    # AUTO + macOS baseline_jit=ON pregen bundle on Mac Catalyst MUST fall back cleanly to PORTABLE
    _check_case(
        work,
        name="catalyst_pregen_jit_on_auto_portable",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend="AUTO",
        debugger=debugger,
        setup_cmake=f"add_compile_options(-target {macabi_triple})",
        headers={},
        expect_build_ok=True,
        use_pregen=True,
        expected_effective="PORTABLE",
    )

    # Explicit Mach-O backend + macOS baseline_jit=ON pregen bundle on Mac Catalyst MUST fail fast
    _check_case(
        work,
        name="catalyst_pregen_jit_on_explicit_reject",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch=arch,
        backend=backend,
        debugger=debugger,
        setup_cmake=f"add_compile_options(-target {macabi_triple})",
        headers={},
        expect_build_ok=False,
        expect_err_substrs=("pregen bundle has baseline_jit=ON",),
        use_pregen=True,
        allow_configure_reject=True,
    )

    # Sysroot path under /xren/watchman/... MUST NOT false-positive as xros/watchos on pure macOS
    sdk_res = _run(["xcrun", "--show-sdk-path"])
    if sdk_res.returncode == 0 and sdk_res.stdout.strip():
        tricky_parent = work / "xren" / "watchman"
        tricky_parent.mkdir(parents=True, exist_ok=True)
        tricky_sdk = tricky_parent / "MacOSX.sdk"
        if not tricky_sdk.exists():
            os.symlink(sdk_res.stdout.strip(), tricky_sdk)
        tricky_bld = _check_case(
            work,
            name="macos_sysroot_xr_watch_no_false_positive",
            vm_source=vm_source,
            pregen_dir=pregen_dir,
            arch=arch,
            backend="AUTO",
            debugger=debugger,
            setup_cmake="",
            headers={},
            expect_build_ok=True,
            extra_cmake=(f"-DCMAKE_OSX_SYSROOT={tricky_sdk.as_posix()}",),
            use_pregen=True,
            expected_effective=backend,
        )
        if not (tricky_bld / "qjs_sub/libqjs.a").is_file():
            raise AssertionError(f"[{arch}] Missing libqjs.a in tricky sysroot case")
    print(f"MERGE_GATE_APPLE_JIT_BOUNDARY_OK arch={arch} backend={backend}")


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
    # Row 4: Real product-ios-arm64.sh failure/SIGTERM (during build AND while blocked on publish lock)
    # preservation + concurrent native/portable slice isolation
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
        "(out / 'manifest.json').write_text(json.dumps(slices, sort_keys=True))\n"
        "done_marker = os.environ.get('FAKE_XCB_DONE')\n"
        "if done_marker:\n"
        "    Path(done_marker).write_text('done')\n",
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
    r_fail = _run(
        ["bash", str(script), str(build_root), str(out_dir), "--with-macos"], env=env_fail
    )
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
    env_sig = dict(base_env, FAKE_XCB_PAUSE="10", FAKE_XCB_READY=str(ready), FAKE_RUN_ID="sigterm")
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
        raise AssertionError("Old XCFramework lost after SIGTERM during xcodebuild")
    if list(out_dir.glob(".QuickJSTurbo.xcframework.stage.*")) or list(
        build_root.glob(".apple-arm64.stage.*")
    ):
        raise AssertionError("Leftover staging directory after SIGTERM during xcodebuild")

    # 4C: SIGTERM while blocked waiting on publish lock -> cancelled publish MUST NOT replace old bundle
    lock_path = out_dir / ".QuickJSTurbo.xcframework.lock"
    xcb_done = work / "lock_wait_xcb_done"
    with open(lock_path, "a+") as lock_fd:
        fcntl.flock(lock_fd.fileno(), fcntl.LOCK_EX)
        env_lock = dict(base_env, FAKE_XCB_DONE=str(xcb_done), FAKE_RUN_ID="cancelled_lock_wait")
        proc_lock = subprocess.Popen(
            ["bash", str(script), str(build_root), str(out_dir), "--with-macos"],
            env=env_lock,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        deadline = time.time() + 10
        while not xcb_done.exists() and time.time() < deadline:
            time.sleep(0.05)
        if not xcb_done.exists():
            proc_lock.kill()
            raise AssertionError(
                "Simulated xcodebuild never finished before lock-wait SIGTERM test"
            )
        # Allow script to enter Python flock wait while we hold LOCK_EX.
        time.sleep(0.3)
        if proc_lock.poll() is not None:
            raise AssertionError(
                f"Publish process exited unexpectedly while lock was held: rc={proc_lock.returncode}"
            )
        proc_lock.send_signal(signal.SIGTERM)
        rc_lock = proc_lock.wait(timeout=10)
        if rc_lock == 0:
            raise AssertionError("Cancelled publish process unexpectedly returned 0")
    # Lock is now released; give any stray child a moment to reveal a race if it survived.
    time.sleep(0.2)
    if (
        not (xcf / "sentinel.txt").exists()
        or (xcf / "sentinel.txt").read_text("utf-8").strip() != "OLD_BUNDLE"
    ):
        raise AssertionError("Cancelled XCFramework publish replaced old bundle after lock release")
    if (xcf / "manifest.json").exists():
        raise AssertionError("Cancelled XCFramework publish leaked new manifest into old bundle")
    if list(out_dir.glob(".QuickJSTurbo.xcframework.stage.*")) or list(
        build_root.glob(".apple-arm64.stage.*")
    ):
        raise AssertionError("Leftover staging directory after lock-wait SIGTERM")

    # 4D: Concurrent native + portable builds sharing the exact same build_root & out_dir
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
    print(f"MERGE_GATE_XCFRAMEWORK_OK origin={next(iter(origins))} slices=3 lock_cancel=OK")


def check_arm64_pregen_ndebug_probe(
    work: Path,
    vm_source: Path,
    pregen_dir: Path,
    debugger: str,
    run_native: bool,
):
    ndebug_probe_text = (vm_source / "cmake/common/NdebugProbe.cmake").read_text(encoding="utf-8")
    if "IMPORTED_TARGETS" in ndebug_probe_text:
        raise AssertionError("NdebugProbe.cmake must not use CMake 3.21+ IMPORTED_TARGETS property")

    sib_consumer_src = (
        '#include "quickjs.h"\n'
        "#include <stdio.h>\n"
        "int main(void) {\n"
        "    JSRuntime *rt = JS_NewRuntime();\n"
        "    JSContext *ctx = JS_NewContext(rt);\n"
        '    JSValue v = JS_Eval(ctx, "21 * 2", 6, "<sib>", JS_EVAL_TYPE_GLOBAL);\n'
        "    int32_t out = -1;\n"
        "    if (JS_IsException(v) || JS_ToInt32(ctx, &out, v) != 0) return 2;\n"
        '    printf("%d\\n", (int)out);\n'
        "    JS_FreeValue(ctx, v);\n"
        "    JS_FreeContext(ctx);\n"
        "    JS_FreeRuntime(rt);\n"
        "    return out == 42 ? 0 : 3;\n"
        "}\n"
    )
    # 1. Sibling sdk/ subdirectory with parent function + private non-GLOBAL IMPORTED warning target
    for req_backend, exp_backend in (("AUTO", "PORTABLE"), ("MACOS_ARM64", "MACOS_ARM64")):
        sib_case = work / f"arm64_sibling_sdk_parent_fn_{req_backend.lower()}"
        sib_src = sib_case / "src"
        (sib_src / "sdk").mkdir(parents=True, exist_ok=True)
        (sib_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
        (sib_src / "sdk/CMakeLists.txt").write_text(
            "add_library(sdk::priv_warn INTERFACE IMPORTED)\n"
            "parent_apply_sdk_warn(sdk::priv_warn)\n"
            "add_library(sdk_pub INTERFACE)\n"
            "target_link_libraries(sdk_pub INTERFACE $<$<CONFIG:Release>:sdk::priv_warn>)\n",
            encoding="utf-8",
        )
        (sib_src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            f"project(gate_arm64_sib_{req_backend.lower()} LANGUAGES C)\n"
            "function(parent_apply_sdk_warn tgt)\n"
            "    set_target_properties(${tgt} PROPERTIES INTERFACE_COMPILE_OPTIONS -Wall)\n"
            "endfunction()\n"
            "add_subdirectory(sdk)\n"
            "link_libraries(sdk_pub)\n"
            'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
            'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
            'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
            f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
            f'set(QJS_FRAME_BACKEND "{req_backend}" CACHE STRING "" FORCE)\n'
            f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
            "add_executable(gate_consumer consumer.c)\n"
            "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
            encoding="utf-8",
        )
        sib_bld = sib_case / "bld"
        cfg_sib = _run(
            [
                "cmake",
                "-S",
                str(sib_src),
                "-B",
                str(sib_bld),
                "-G",
                "Ninja",
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCMAKE_OSX_ARCHITECTURES=arm64",
                f"-DCMAKE_OSX_DEPLOYMENT_TARGET={_deploy_target('arm64')}",
            ]
        )
        if cfg_sib.returncode != 0:
            raise AssertionError(
                f"[arm64/sibling_sdk_parent_fn_{req_backend}] configure failed:\n{cfg_sib.stdout}\n{cfg_sib.stderr}"
            )
        sib_backend = json.loads((sib_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
        if sib_backend["effective"] != exp_backend:
            raise AssertionError(
                f"Expected {exp_backend} for arm64 sibling SDK parent-fn ({req_backend}), got {sib_backend}"
            )
        bld_sib = _run(
            ["cmake", "--build", str(sib_bld), "--parallel", "4", "--target", "gate_consumer"]
        )
        if bld_sib.returncode != 0:
            raise AssertionError(
                f"[arm64/sibling_sdk_parent_fn_{req_backend}] build failed:\n{bld_sib.stdout}\n{bld_sib.stderr}"
            )
        if run_native:
            out = _run([str(sib_bld / "gate_consumer")])
            if out.returncode != 0 or out.stdout.strip() != "42":
                raise AssertionError(
                    f"ARM64 sibling SDK parent-fn ({req_backend}) consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
                )

    # 2. Release + $<TARGET_NAME_IF_EXISTS:opt_undef> (-UNDEBUG): AUTO -> PORTABLE, explicit -> reject
    bld_opt_ud = _check_case(
        work,
        name="arm64_opt_dep_release_undef_auto",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="arm64",
        backend="AUTO",
        expected_effective="PORTABLE",
        debugger=debugger,
        setup_cmake=(
            "add_library(opt_undef INTERFACE)\n"
            "target_compile_options(opt_undef INTERFACE -UNDEBUG)\n"
            "link_libraries($<TARGET_NAME_IF_EXISTS:opt_undef>)"
        ),
        headers={},
        expect_build_ok=True,
        target="gate_consumer",
        with_consumer=True,
        config="Release",
        use_pregen=True,
    )
    if run_native:
        out = _run([str(bld_opt_ud / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"ARM64 TARGET_NAME_IF_EXISTS -UNDEBUG AUTO consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )
    _check_case(
        work,
        name="arm64_opt_dep_release_undef_explicit",
        vm_source=vm_source,
        pregen_dir=pregen_dir,
        arch="arm64",
        backend="MACOS_ARM64",
        debugger=debugger,
        setup_cmake=(
            "add_library(opt_undef INTERFACE)\n"
            "target_compile_options(opt_undef INTERFACE -UNDEBUG)\n"
            "link_libraries($<TARGET_NAME_IF_EXISTS:opt_undef>)"
        ),
        headers={},
        expect_build_ok=False,
        allow_configure_reject=True,
        config="Release",
        use_pregen=True,
    )

    # 3. Sibling sdk/ parent-var -UNDEBUG: AUTO -> PORTABLE, explicit -> real-target ABI rejection
    sib_u_case = work / "arm64_sibling_sdk_parent_var_undef_auto"
    sib_u_src = sib_u_case / "src"
    (sib_u_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sib_u_src / "consumer.c").write_text(sib_consumer_src, encoding="utf-8")
    (sib_u_src / "sdk/CMakeLists.txt").write_text(
        "add_library(sdk::priv_undef INTERFACE IMPORTED)\n"
        "if(PARENT_DISABLE_NDEBUG)\n"
        "    set_target_properties(sdk::priv_undef PROPERTIES INTERFACE_COMPILE_OPTIONS -UNDEBUG)\n"
        "endif()\n"
        "add_library(sdk_pub INTERFACE)\n"
        "target_link_libraries(sdk_pub INTERFACE sdk::priv_undef)\n",
        encoding="utf-8",
    )
    (sib_u_src / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(gate_arm64_sib_undef LANGUAGES C)\n"
        "set(PARENT_DISABLE_NDEBUG ON)\n"
        "add_subdirectory(sdk)\n"
        "link_libraries(sdk_pub)\n"
        'set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)\n'
        'set(QJS_PROPERTY_IC ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_DEBUGGER {debugger} CACHE BOOL "" FORCE)\n'
        'set(QJS_USE_PREGEN_ASM ON CACHE BOOL "" FORCE)\n'
        f'set(QJS_PREGEN_DIR "{pregen_dir.as_posix()}" CACHE PATH "" FORCE)\n'
        'set(QJS_FRAME_BACKEND "AUTO" CACHE STRING "" FORCE)\n'
        f'add_subdirectory("{vm_source.as_posix()}" qjs_sub)\n'
        "add_executable(gate_consumer consumer.c)\n"
        "target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n",
        encoding="utf-8",
    )
    sib_u_bld = sib_u_case / "bld"
    cfg_su = _run(
        [
            "cmake",
            "-S",
            str(sib_u_src),
            "-B",
            str(sib_u_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=arm64",
            f"-DCMAKE_OSX_DEPLOYMENT_TARGET={_deploy_target('arm64')}",
        ]
    )
    if cfg_su.returncode != 0:
        raise AssertionError(
            f"[arm64/sibling_sdk_parent_var_undef_auto] configure failed:\n{cfg_su.stdout}\n{cfg_su.stderr}"
        )
    su_backend = json.loads((sib_u_bld / "qjs_sub/interpreter-backend.json").read_text("utf-8"))
    if su_backend["effective"] != "PORTABLE":
        raise AssertionError(
            f"Expected PORTABLE fallback for arm64 sibling SDK parent-var -UNDEBUG, got {su_backend}"
        )
    bld_su = _run(
        ["cmake", "--build", str(sib_u_bld), "--parallel", "4", "--target", "gate_consumer"]
    )
    if bld_su.returncode != 0:
        raise AssertionError(
            f"[arm64/sibling_sdk_parent_var_undef_auto] build failed:\n{bld_su.stdout}\n{bld_su.stderr}"
        )
    if run_native:
        out = _run([str(sib_u_bld / "gate_consumer")])
        if out.returncode != 0 or out.stdout.strip() != "42":
            raise AssertionError(
                f"ARM64 sibling SDK parent-var -UNDEBUG PORTABLE consumer 21 * 2 != 42: rc={out.returncode} out={out.stdout!r}"
            )
    sib_ue_case = work / "arm64_sibling_sdk_parent_var_undef_explicit"
    sib_ue_src = sib_ue_case / "src"
    (sib_ue_src / "sdk").mkdir(parents=True, exist_ok=True)
    (sib_ue_src / "sdk/CMakeLists.txt").write_text(
        (sib_u_src / "sdk/CMakeLists.txt").read_text(encoding="utf-8"), encoding="utf-8"
    )
    (sib_ue_src / "CMakeLists.txt").write_text(
        (sib_u_src / "CMakeLists.txt")
        .read_text(encoding="utf-8")
        .replace('QJS_FRAME_BACKEND "AUTO"', 'QJS_FRAME_BACKEND "MACOS_ARM64"')
        .replace("add_executable(gate_consumer consumer.c)\n", "")
        .replace("target_link_libraries(gate_consumer PRIVATE quickjs-turbo::qjs)\n", ""),
        encoding="utf-8",
    )
    sib_ue_bld = sib_ue_case / "bld"
    cfg_sue = _run(
        [
            "cmake",
            "-S",
            str(sib_ue_src),
            "-B",
            str(sib_ue_bld),
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_OSX_ARCHITECTURES=arm64",
            f"-DCMAKE_OSX_DEPLOYMENT_TARGET={_deploy_target('arm64')}",
        ]
    )
    if cfg_sue.returncode != 0:
        raise AssertionError(
            f"[arm64/sibling_sdk_parent_var_undef_explicit] unexpected configure failure:\n{cfg_sue.stdout}\n{cfg_sue.stderr}"
        )
    bld_sue = _run(["cmake", "--build", str(sib_ue_bld), "--parallel", "4", "--target", "qjs"])
    sue_combined = bld_sue.stdout + "\n" + bld_sue.stderr
    if bld_sue.returncode == 0:
        raise AssertionError(
            "[arm64/sibling_sdk_parent_var_undef_explicit] expected real target ABI rejection, but build succeeded"
        )
    sue_diags = _extract_diagnostic_lines(sue_combined)
    if not any(substr in line for line in sue_diags for substr in DEFAULT_NDEBUG_ABI_ERRORS):
        raise AssertionError(
            f"[arm64/sibling_sdk_parent_var_undef_explicit] missing ABI diagnostic, got {sue_diags!r}"
        )
    print("MERGE_GATE_ARM64_NDEBUG_PROBE_OK sibling_sdk=OK opt_dep=OK parent_var_undef=OK")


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
        check_macos_interface_fp_options(
            work, vm_source, pregen_dir, args.arch, args.backend, args.debugger
        )
        if args.arch == "arm64":
            check_arm64_pregen_ndebug_probe(
                work, vm_source, pregen_dir, args.debugger, args.run_consumer
            )
        else:
            check_x86_debug_and_pregen_ndebug(
                work, vm_source, pregen_dir, args.debugger, args.run_consumer
            )
        check_consumer(
            work, vm_source, pregen_dir, args.arch, args.backend, args.debugger, args.run_consumer
        )
        check_apple_non_macos_jit_gate(
            work, vm_source, pregen_dir, args.arch, args.backend, args.debugger
        )
        if args.check_xcframework:
            check_xcframework_publish(work, vm_source)


if __name__ == "__main__":
    main()
