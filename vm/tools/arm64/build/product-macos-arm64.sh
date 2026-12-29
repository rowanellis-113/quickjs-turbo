#!/usr/bin/env bash
# Build, test, and install the macOS ARM64 native backend using CMake and Ninja.
set -eu
task_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
task_repo=$(dirname -- "$task_root")
task_build=${1:-"$task_repo/build/macos-arm64-native"}
task_prefix=${2:-"$task_build/install"}
task_build=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$task_build")
task_prefix=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$task_prefix")
jobs=${QJS_BUILD_JOBS:-$(sysctl -n hw.logicalcpu 2> /dev/null || echo 4)}

cmake -S "$task_root" -B "$task_build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DQJS_FRAME_BACKEND=MACOS_ARM64 \
    -DQJS_FRAME_BUILD_TESTS=ON \
    -DQJS_ENABLE_TURBO_CORE_OVERLAY=ON \
    -DQJS_PROPERTY_IC=ON \
    -DCMAKE_INSTALL_PREFIX="$task_prefix"
cmake --build "$task_build" --parallel "$jobs"
ctest --test-dir "$task_build" --no-tests=error --output-on-failure --parallel "$jobs"
cmake --install "$task_build"
printf '%s\n' "macOS ARM64 native build/tests/install finished: $task_prefix"
