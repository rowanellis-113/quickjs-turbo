#!/usr/bin/env bash
# Build the current Linux native development backend using ordinary CMake.
set -eu
task_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../../.." && pwd)
task_repo=$(dirname -- "$task_root")
task_build=${1:-"$task_repo/build/linux-gcc-native"}
task_prefix=${2:-"$task_build/install"}
task_build=$(realpath -m -- "$task_build")
task_prefix=$(realpath -m -- "$task_prefix")
configure_linux() {
    cmake -S "$task_root" -B "$1" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DCMAKE_EXE_LINKER_FLAGS=-pie -DCMAKE_INSTALL_LIBDIR=lib \
        -DQJS_FRAME_BACKEND=LINUX_X86_64 \
        -DQJS_FRAME_BUILD_TESTS=ON -DQJS_ENABLE_TURBO_CORE_OVERLAY=ON \
        -DQJS_FRAME_EXPERIMENTAL_COMPARE=ON \
        -DQJS_BACKPORT_COMPUTED_ASSIGN=ON -DQJS_BACKPORT_VALUE64_INIT=ON \
        -DQJS_BACKPORT_MIXED_NUMBERS=ON -DQJS_BACKPORT_MAP_POINTER_HASH=ON \
        -DQJS_PROPERTY_IC=ON -DQJS_BACKPORT_PORTABLE_REGEXP=ON \
        -DCMAKE_INSTALL_PREFIX="$task_prefix" "${@:2}"
}
configure_linux "$task_build"
cmake --build "$task_build" --parallel "${QJS_BUILD_JOBS:-1}"
ctest --test-dir "$task_build" --output-on-failure --parallel 1
cmake --install "$task_build"
# Release SDKs carry a second, independently measured CET profile. Leave
# the installed binaries and their original build receipt untouched.
if [[ -n "${3:-}" ]]; then
    export_pregen="$task_root/tools/common/export-pregen.py"
    python3 -B "$export_pregen" --source "$task_root" --build "$task_build" --output "$3"
    primary=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["compiler_features"]["cet"])' \
        "$task_build/generated/linux-abi/layout.json")
    case "$primary" in
        0)
            other=3
            mode=full
            ;;
        3)
            other=0
            mode=none
            ;;
        *)
            echo "Unsupported SDK base CET profile: $primary" >&2
            exit 1
            ;;
    esac
    alternate="$task_build-cet$other"
    configure_linux "$alternate" "-DCMAKE_C_FLAGS=${CFLAGS:-} -fcf-protection=$mode"
    cmake --build "$alternate" --parallel "${QJS_BUILD_JOBS:-1}" --target qjs_exe
    python3 -B "$export_pregen" --source "$task_root" --build "$alternate" --output "$3/cet$other"
fi
printf '%s\n' "Linux native build/tests/install finished: $task_prefix" \
    'Backend scope, validation and release status: docs/architecture/x86/linux/LINUX-PORT.md.'
