"""Run identical, seeded JS programs against a model, product controls and optional reference."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import shutil
import subprocess
import tempfile

from optimization_programs import FAMILIES, program


CONTROLS = {
    "default": {},
    "property-ic-off": {"QJS_DISABLE_PROPERTY_IC": "1"},
    "construct-off": {"QJS_DISABLE_FRAME_CONSTRUCT_CONTINUATION": "1"},
    "apply-off": {"QJS_DISABLE_FRAME_APPLY_DIRECT": "1"},
    "register-off": {"QJS_DISABLE_REGISTER_INTERP": "1"},
}
TJIT_CONTROLS = {
    "tjit-off": {"QJS_BASELINE_JIT": "0"},
    "tjit-t16": {"QJS_BASELINE_JIT": "1", "QJS_BASELINE_JIT_THRESHOLD": "16"},
    "tjit-t2": {"QJS_BASELINE_JIT": "1", "QJS_BASELINE_JIT_THRESHOLD": "2"},
    "tjit-t1": {"QJS_BASELINE_JIT": "1", "QJS_BASELINE_JIT_THRESHOLD": "1"},
}
LOADER = """const bytes = std.loadFile('program.qbc', {binary: true});
const fn = bjson.read(bytes.buffer, bytes.byteOffset, bytes.byteLength, bjson.READ_OBJ_BYTECODE);
std.evalScript(fn, {eval_function: true});
"""


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(command, directory, env):
    output = subprocess.run(
        command,
        cwd=directory,
        env=env,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
    )
    if output.returncode:
        raise RuntimeError(f"exit {output.returncode}\n{output.stdout}\n{output.stderr}")
    return output


def compile_aot_binary(args, c_src, out_bin, directory, env):
    stem = Path(args.aot_cc).stem.lower()
    is_cl = stem in ("cl", "clang-cl")
    archives = [str(p) for p in (args.aot_libqjs_libc, args.aot_libqjs) if p and p.exists()]
    includes = [str(args.aot_upstream_dir)] if args.aot_upstream_dir else []
    if is_cl:
        rt_map = {
            "MultiThreaded": "/MT",
            "MultiThreadedDebug": "/MTd",
            "MultiThreadedDLL": "/MD",
            "MultiThreadedDebugDLL": "/MDd",
        }
        rt_flag = rt_map.get(args.aot_cl_rt or "", "/MD")
        c11 = ["/experimental:c11atomics"] if stem == "cl" else []
        sh_defs = ["/DUSING_QJS_SHARED"] if args.aot_shared else []
        if args.aot_shared and args.aot_libqjs_libc and args.aot_libqjs_libc.exists():
            sh_defs.append("/DQUICKJS_NG_BUILD")
        cmd = [
            args.aot_cc,
            "/nologo",
            "/O1",
            rt_flag,
            "/std:c11",
            *c11,
            "/utf-8",
            "/D_CRT_SECURE_NO_WARNINGS",
            "/DWIN32_LEAN_AND_MEAN",
            *sh_defs,
            *[f"/I{inc}" for inc in includes],
            str(c_src),
            *archives,
            *(["/fsanitize=address"] if args.aot_asan else []),
            f"/Fe:{out_bin}",
            "/link",
            "/STACK:8388608",
        ]
    else:
        sh_defs = ["-DUSING_QJS_SHARED"] if args.aot_shared else []
        if os.name == "nt":
            if args.aot_shared and args.aot_libqjs_libc and args.aot_libqjs_libc.exists():
                sh_defs.append("-DQUICKJS_NG_BUILD")
            sys_libs = ["-Wl,--stack,8388608", "-static-libgcc", "-lm", "-lpthread"]
            if not args.aot_shared:
                sys_libs.insert(1, "-static")
        elif args.aot_system_name == "Darwin":
            sys_libs = ["-lm", "-lpthread"]
            if args.aot_shared and args.aot_shlib_dir:
                sys_libs.append(f"-Wl,-rpath,{args.aot_shlib_dir}")
        else:
            sys_libs = ["-lm", "-lpthread", "-ldl"]
            if args.aot_shared and args.aot_shlib_dir:
                sys_libs.append(f"-Wl,-rpath,{args.aot_shlib_dir}")
        san = []
        if args.aot_asan:
            san += ["-fsanitize=address", "-fno-sanitize-recover=all"]
        if args.aot_ubsan:
            san += ["-include", "stddef.h", "-fsanitize=undefined", "-fno-sanitize-recover=all"]
        cmd = [
            args.aot_cc,
            "-O1",
            "-std=gnu11",
            *sh_defs,
            *[f"-I{inc}" for inc in includes],
            str(c_src),
            *archives,
            *sys_libs,
            *san,
            "-o",
            str(out_bin),
        ]
    run(cmd, directory, env)


def observe(args, seed, directory, env, entry):
    rng = random.Random(f"turbo-witness-v1/{seed}")
    shapes = rng.randint(8, 12)
    delta = rng.randint(1, 17)
    rounds = rng.randint(80, 140)
    cases = []
    if args.family in (None, "properties"):
        cases.append(
            (
                "transitions",
                "QJS_DISABLE_PROPERTY_IC",
                shapes,
                None,
                f"""
            function assignFields(v) {{ this.x=v; this.y=v+{delta}; this.z=v+2; }}
            const ctors=[], anchors=[];
            for(let i=0;i<{shapes};i++) {{
                const C=Function('v','assignFields.call(this,v)');
                C.prototype={{constructor:C}}; ctors.push(C); anchors.push(new C(i));
            }}
            let ok=true;
            for(let n=0;n<4;n++) for(let i=0;i<ctors.length;i++) {{
                const o=new ctors[i](i); ok=ok && o.x===i && o.y===i+{delta} && o.z===i+2;
            }}
            ok;""",
            )
        )
    if args.observe_arguments and args.family in (None, "constructors"):
        cases.append(
            (
                "arguments",
                "QJS_DISABLE_FRAME_ARGUMENTS_CONSTRUCTOR",
                rounds,
                rounds,
                f"""
            function Box(x) {{ this.value=arguments[0]; }}
            function check() {{
                let ok=true;
                for(let i=0;i<{rounds};i++) {{
                    const o=new Box(i+{delta}); ok=ok && o.value===i+{delta};
                }}
                return ok;
            }}
            check();""",
            )
        )
    for route, switch, lower, upper, source in cases:
        observations = entry.setdefault("observations", {}).setdefault(route, {})
        for mode in ("default", "disabled"):
            entry["running"] = f"{route}-{mode}"
            controls = {"QJS_OBSERVE_FRAME_ARGUMENTS": "1"} if route == "arguments" else {}
            if mode == "disabled":
                controls[switch] = "1"
            (directory / "witness.js").write_bytes(source.encode())
            value = int(
                run([*args.runner, args.observer, route, source], directory, env | controls).stdout
            )
            observations[mode] = value
            minimum, maximum = (0, 0) if mode == "disabled" else (lower, upper)
            if value < minimum or (maximum is not None and value > maximum):
                raise ValueError(
                    f"{route}/{mode}: observed {value}, expected [{minimum}, {maximum}]"
                )


def check(args, directory, summary):
    env = {k: v for k, v in os.environ.items() if not k.startswith("QJS_")}
    exe = [*args.runner, str(args.exe)]
    js = directory / "program.js"
    (directory / "load.js").write_text(LOADER, encoding="utf-8")
    for seed in range(args.seed, args.seed + args.count):
        for name in (
            "witness.js",
            "program.qbc",
            "program_aot.qbc",
            "program_aot.c",
            "program_aot",
            "program_aot.exe",
        ):
            (directory / name).unlink(missing_ok=True)
        source, expected = program(seed, args.family)
        js.write_bytes(source.encode("utf-8"))
        entry = {"seed": seed, "source_sha256": digest(js), "passed": []}
        summary["cases"].append(entry)
        modes = [(name, [*exe, "program.js"], env | control) for name, control in CONTROLS.items()]
        if args.baseline_jit:
            modes.extend(
                (name, [*exe, "-d", "program.js"], env | control)
                for name, control in TJIT_CONTROLS.items()
            )
        if args.reference:
            modes.append(("reference", [*args.runner, str(args.reference), "program.js"], env))
        if args.qjsc:
            entry["running"] = "compile-bytecode"
            run(
                [
                    *args.runner,
                    str(args.qjsc),
                    "-b",
                    "-C",
                    "-n",
                    "program.js",
                    "-o",
                    "program.qbc",
                    "program.js",
                ],
                directory,
                env,
            )
            modes.append(("bytecode", [*exe, "--std", "load.js"], env))
            if args.baseline_jit:
                modes.append(
                    (
                        "bytecode-tjit-t1",
                        [*exe, "--std", "-d", "load.js"],
                        env | {"QJS_BASELINE_JIT": "1", "QJS_BASELINE_JIT_THRESHOLD": "1"},
                    )
                )
            if args.talaria_aot:
                entry["running"] = "compile-talaria-qbc"
                aot_qbc = directory / "program_aot.qbc"
                run(
                    [
                        *args.runner,
                        str(args.qjsc),
                        "--aot",
                        "-b",
                        "-C",
                        "-n",
                        "program.js",
                        "-o",
                        str(aot_qbc),
                        "program.js",
                    ],
                    directory,
                    env | {"TALARIA_STRESS_ADMISSION": "1"},
                )
                modes.append(
                    (
                        "talaria-qbc-tier-a",
                        [*exe, "-d", str(aot_qbc)],
                        env | {"QJS_BASELINE_JIT": "0", "TALARIA_TBC_INTERP_ONLY": "1"},
                    )
                )
                modes.append(
                    (
                        "talaria-qbc-tvm",
                        [*exe, "-d", str(aot_qbc)],
                        env | {"QJS_BASELINE_JIT": "0", "TALARIA_TBC_INTERP_ONLY": "0"},
                    )
                )
                if args.baseline_jit:
                    modes.append(
                        (
                            "talaria-qbc-tjit-t1",
                            [*exe, "-d", str(aot_qbc)],
                            env
                            | {
                                "QJS_BASELINE_JIT": "1",
                                "QJS_BASELINE_JIT_THRESHOLD": "1",
                                "TALARIA_TBC_INTERP_ONLY": "0",
                            },
                        )
                    )
            if args.talaria_aot and args.aot_cc and args.aot_libqjs:
                entry["running"] = "compile-talaria-aot"
                aot_c = directory / "program_aot.c"
                sfx = ".exe" if (os.name == "nt" or args.aot_system_name == "Windows") else ""
                aot_bin = directory / f"program_aot{sfx}"
                run(
                    [
                        *args.runner,
                        str(args.qjsc),
                        "--aot",
                        "-e",
                        "-C",
                        "-n",
                        "program.js",
                        "-o",
                        str(aot_c),
                        "program.js",
                    ],
                    directory,
                    env | {"TALARIA_STRESS_ADMISSION": "1"},
                )
                compile_aot_binary(args, aot_c, aot_bin, directory, env)
                aot_exec_env = dict(env)
                if args.aot_shared and args.aot_shlib_dir:
                    sh_s = str(args.aot_shlib_dir)
                    for ek in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH", "PATH"):
                        prev = aot_exec_env.get(ek, "")
                        aot_exec_env[ek] = f"{sh_s}{os.pathsep}{prev}" if prev else sh_s
                modes.append(
                    (
                        "talaria-aot-tvm",
                        [*args.runner, str(aot_bin)],
                        aot_exec_env | {"QJS_BASELINE_JIT": "0"},
                    )
                )
                if args.baseline_jit:
                    modes.append(
                        (
                            "talaria-aot-tjit-t1",
                            [*args.runner, str(aot_bin)],
                            aot_exec_env
                            | {"QJS_BASELINE_JIT": "1", "QJS_BASELINE_JIT_THRESHOLD": "1"},
                        )
                    )
        for name, command, mode_env in modes:
            entry["running"] = name
            result = run(command, directory, mode_env)
            if "-d" in command and (
                "leak" in result.stderr.lower() or "leaks:" in result.stdout.lower()
            ):
                raise RuntimeError(f"Leak detected in {name} seed {seed}:\n{result.stderr}")
            raw_trace = (
                result.stdout.splitlines()[0]
                if "-d" in command and result.stdout
                else result.stdout
            )
            try:
                actual = json.loads(raw_trace)
            except ValueError as exc:
                raise RuntimeError(
                    f"Expected one JS observation trace\n{result.stdout}\n{result.stderr}"
                ) from exc
            # JSON spellings preserve the distinction between bools and numbers in Python.
            if json.dumps(actual) != json.dumps(expected):
                (directory / "actual.json").write_text(json.dumps(actual), encoding="utf-8")
                (directory / "expected.json").write_text(json.dumps(expected), encoding="utf-8")
                raise ValueError(f"Observation mismatch in {name} with seed {seed}")
            entry["passed"].append(name)
        if args.observer:
            observe(args, seed, directory, env, entry)
        del entry["running"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--qjsc", type=Path)
    parser.add_argument("--reference", type=Path, default=os.environ.get("QJS_OPT_TEST_REFERENCE"))
    parser.add_argument("--observer", type=Path)
    parser.add_argument("--observe-arguments", action="store_true")
    parser.add_argument("--baseline-jit", action="store_true")
    parser.add_argument("--talaria-aot", action="store_true")
    parser.add_argument("--aot-cc")
    parser.add_argument("--aot-libqjs", type=Path)
    parser.add_argument("--aot-libqjs-libc", type=Path)
    parser.add_argument("--aot-upstream-dir", type=Path)
    parser.add_argument("--aot-system-name", default="")
    parser.add_argument("--aot-cl-rt", default="")
    parser.add_argument("--aot-shared", action="store_true")
    parser.add_argument("--aot-shlib-dir", type=Path)
    parser.add_argument("--aot-asan", action="store_true")
    parser.add_argument("--aot-ubsan", action="store_true")
    parser.add_argument("--backend-receipt", type=Path)
    parser.add_argument("--toolchain")
    parser.add_argument("--seed", type=int, default=os.environ.get("QJS_OPT_TEST_SEED", "17000"))
    parser.add_argument("--count", type=int, default=os.environ.get("QJS_OPT_TEST_COUNT", "4"))
    parser.add_argument("--family", choices=[f.__name__ for f in FAMILIES])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--runner", nargs=argparse.REMAINDER, default=[])
    args = parser.parse_args()
    if args.count < 1:
        parser.error("--count must be positive")
    if args.observe_arguments and not args.observer:
        parser.error("--observe-arguments requires --observer")
    args.output.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="run-", dir=args.output)).resolve()
    images = {}
    for key in ("exe", "reference", "qjsc", "observer"):
        path = getattr(args, key)
        if path:
            path = path.resolve(strict=True)
            setattr(args, key, path)
            images[key] = {"path": str(path), "sha256": digest(path)}
    summary = {
        "images": images,
        "runner": args.runner,
        "controls": (CONTROLS | TJIT_CONTROLS) if args.baseline_jit else CONTROLS,
        "backend": json.loads(args.backend_receipt.read_text(encoding="utf-8"))["effective"]
        if args.backend_receipt
        else None,
        "toolchain": args.toolchain,
        "generator_sha256": digest(Path(__file__).with_name("optimization_programs.py")),
        "families": [args.family] if args.family else [f.__name__ for f in FAMILIES],
        "cases": [],
        "status": "failed",
    }
    with tempfile.TemporaryDirectory(prefix="work-", dir=out) as directory:
        try:
            check(args, Path(directory), summary)
            summary["status"] = "passed"
        except Exception as exc:
            summary["error"] = str(exc)
            raise
        finally:
            if summary["status"] == "failed":
                shutil.copytree(directory, out / "replay")
            (out / "report.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
            print(f"Optimization semantic report: {out / 'report.json'}", flush=True)


if __name__ == "__main__":
    main()
