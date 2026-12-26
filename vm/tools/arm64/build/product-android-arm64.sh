#!/usr/bin/env bash
# Android NDK arm64-v8a (ANDROID_ARM64 native ASM VM) SDK builder. MIT.
#
# Usage:
#   bash vm/tools/arm64/build/product-android-arm64.sh [build_root] [out_dir] [--api 24] [--debugger] [--baseline-jit|--no-baseline-jit] [--portable]
#
# For multi-ABI Android NDK SDK builds and full ELF/JNI/QEMU verification, run:
#   python3 -B vm/ci/build_android_ndk.py --build build/android --out out/sdk-android
set -euo pipefail

task_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
task_repo=$(dirname -- "$task_root")
build_root="$task_repo/build/android-arm64"
out_dir="$task_repo/out/sdk-android-arm64"
api="${ANDROID_API:-24}"
debugger="OFF"
baseline_jit="AUTO"
backend="ANDROID_ARM64"

pos=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --api)
            api="$2"
            shift 2
            ;;
        --debugger)
            debugger="ON"
            shift
            ;;
        --baseline-jit)
            baseline_jit="ON"
            shift
            ;;
        --no-baseline-jit)
            baseline_jit="OFF"
            shift
            ;;
        --portable)
            backend="PORTABLE"
            shift
            ;;
        *)
            pos=$((pos + 1))
            if [ "$pos" -eq 1 ]; then
                build_root="$1"
            elif [ "$pos" -eq 2 ]; then
                out_dir="$1"
            else
                printf 'Unexpected argument: %s\n' "$1" >&2
                exit 2
            fi
            shift
            ;;
    esac
done

ndk="${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_ROOT:-${ANDROID_NDK:-}}}}"
if [ -z "$ndk" ] || [ ! -f "$ndk/build/cmake/android.toolchain.cmake" ]; then
    printf 'Set ANDROID_NDK_HOME (or ANDROID_NDK_LATEST_HOME) to a valid Android NDK root.\n' >&2
    exit 2
fi

if [ "$baseline_jit" = "ON" ] && [ "$backend" != "ANDROID_ARM64" ]; then
    printf 'warning: --baseline-jit requested without ANDROID_ARM64 native TVM; JIT will be disabled\n' >&2
fi
jobs="${QJS_BUILD_JOBS:-4}"
cmake -S "$task_root" -B "$build_root" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM="android-$api" \
    -DCMAKE_BUILD_TYPE=Release \
    -DQJS_FRAME_BACKEND="$backend" \
    -DQJS_PROPERTY_IC=ON \
    -DQJS_DEBUGGER="$debugger" \
    -DQJS_BASELINE_JIT="$baseline_jit" \
    -DQJS_BUILD_CLI=OFF \
    -DQJS_ENABLE_INSTALL=ON \
    -DCMAKE_INSTALL_PREFIX="$out_dir"
python3 -c 'import json,sys; d=json.load(open(sys.argv[1],encoding="utf-8")); assert d["effective"]==sys.argv[2], d' \
    "$build_root/interpreter-backend.json" "$backend"
cmake --build "$build_root" --parallel "$jobs"
cmake --install "$build_root"
if [ "$backend" = "ANDROID_ARM64" ]; then
    python3 -B "$task_root/tools/common/export-pregen.py" \
        --source "$task_root" \
        --build "$build_root" \
        --output "$out_dir/share/quickjs-turbo/pregen"
fi
printf 'Android arm64-v8a (%s, API %s, debugger=%s, baseline_jit=%s) SDK installed: %s\n' \
    "$backend" "$api" "$debugger" "$baseline_jit" "$out_dir"
