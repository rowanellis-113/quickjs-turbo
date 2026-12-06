#!/usr/bin/env bash
# Build native ARM64 Mach-O static SDKs for iOS / iPadOS (and optional macOS ARM64)
# and package them into QuickJSTurbo.xcframework.
#
# Usage:
#   bash vm/tools/arm64/build/product-ios-arm64.sh [build_root] [out_dir] [--with-macos] [--portable]
#
# Environment overrides:
#   IOS_DEPLOYMENT_TARGET    Minimum iOS / iPadOS deployment target (default: 14.0)
#   MACOS_DEPLOYMENT_TARGET  Minimum macOS deployment target when --with-macos is set (default: 12.0)
#   QJS_BUILD_JOBS           Parallel build jobs (default: logical CPU count)
set -eu

task_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
task_repo=$(dirname -- "$task_root")
build_root="$task_repo/build/apple-arm64-sdk"
out_dir="$task_repo/out/apple-arm64-sdk"
with_macos=0
backend="MACOS_ARM64"

pos=0
for arg in "$@"; do
    case "$arg" in
        --with-macos) with_macos=1 ;;
        --portable) backend="PORTABLE" ;;
        *)
            pos=$((pos + 1))
            if [ "$pos" -eq 1 ]; then
                build_root="$arg"
            elif [ "$pos" -eq 2 ]; then
                out_dir="$arg"
            else
                printf 'Unexpected argument: %s\n' "$arg" >&2
                exit 2
            fi
            ;;
    esac
done

build_root=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$build_root")
out_dir=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$out_dir")
ios_target=${IOS_DEPLOYMENT_TARGET:-14.0}
macos_target=${MACOS_DEPLOYMENT_TARGET:-12.0}
jobs=${QJS_BUILD_JOBS:-$(sysctl -n hw.logicalcpu 2> /dev/null || echo 4)}

write_modulemap() {
    local inc_dir="$1"
    cat > "$inc_dir/module.modulemap" << 'EOF'
module QuickJSTurbo {
    header "quickjs.h"
    header "quickjs-turbo.h"
    export *
}
EOF
}

mkdir -p "$build_root" "$out_dir"
build_stage="$(mktemp -d "$build_root/.apple-arm64.stage.XXXXXX")"
xcf_stage_dir="$(mktemp -d "$out_dir/.QuickJSTurbo.xcframework.stage.XXXXXX")"
child_pid=""
cleanup_xcf_stage() {
    rm -rf "$xcf_stage_dir" "$build_stage"
}
handle_signal() {
    local sig="$1"
    if [ -n "$child_pid" ]; then
        kill -TERM "$child_pid" 2> /dev/null || true
        wait "$child_pid" 2> /dev/null || true
    fi
    cleanup_xcf_stage
    trap - "$sig" EXIT
    kill "-$sig" "$$"
}
trap cleanup_xcf_stage EXIT
trap 'handle_signal INT' INT
trap 'handle_signal TERM' TERM

build_ios_slice() {
    local name="$1"
    local sysroot="$2"
    local bdir="$build_stage/$name"
    local pdir="$xcf_stage_dir/$name"
    cmake -S "$task_root" -B "$bdir" -G Ninja \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_SYSROOT="$sysroot" \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$ios_target" \
        -DQJS_FRAME_BACKEND="$backend" \
        -DQJS_BUILD_CLI=OFF \
        -DQJS_ENABLE_INSTALL=ON \
        -DQJS_PROPERTY_IC=ON \
        -DCMAKE_INSTALL_PREFIX="$pdir"
    python3 -c 'import json,sys; d=json.load(open(sys.argv[1],encoding="utf-8")); assert d["effective"]==sys.argv[2], d' \
        "$bdir/interpreter-backend.json" "$backend"
    cmake --build "$bdir" --parallel "$jobs"
    cmake --install "$bdir"
    write_modulemap "$pdir/include"
}

build_ios_slice "iphoneos-arm64" "iphoneos"
build_ios_slice "iphonesimulator-arm64" "iphonesimulator"

xcf_args=(
    -library "$xcf_stage_dir/iphoneos-arm64/lib/libqjs.a"
    -headers "$xcf_stage_dir/iphoneos-arm64/include"
    -library "$xcf_stage_dir/iphonesimulator-arm64/lib/libqjs.a"
    -headers "$xcf_stage_dir/iphonesimulator-arm64/include"
)

if [ "$with_macos" -eq 1 ]; then
    bdir="$build_stage/macosx-arm64"
    pdir="$xcf_stage_dir/macosx-arm64"
    cmake -S "$task_root" -B "$bdir" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$macos_target" \
        -DQJS_FRAME_BACKEND="$backend" \
        -DQJS_BUILD_CLI=OFF \
        -DQJS_ENABLE_INSTALL=ON \
        -DQJS_PROPERTY_IC=ON \
        -DCMAKE_INSTALL_PREFIX="$pdir"
    python3 -c 'import json,sys; d=json.load(open(sys.argv[1],encoding="utf-8")); assert d["effective"]==sys.argv[2], d' \
        "$bdir/interpreter-backend.json" "$backend"
    cmake --build "$bdir" --parallel "$jobs"
    cmake --install "$bdir"
    write_modulemap "$pdir/include"
    xcf_args+=(
        -library "$pdir/lib/libqjs.a"
        -headers "$pdir/include"
    )
fi

xcf_out="$out_dir/QuickJSTurbo.xcframework"
xcf_tmp="$xcf_stage_dir/QuickJSTurbo.xcframework"
xcf_lock="$out_dir/.QuickJSTurbo.xcframework.lock"
xcodebuild -create-xcframework "${xcf_args[@]}" -output "$xcf_tmp" &
child_pid=$!
wait "$child_pid"
child_pid=""
python3 - "$xcf_tmp" "$xcf_out" "$xcf_lock" << 'PY' &
import ctypes
import errno
import fcntl
import os
import signal
import sys

signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGTERM, signal.SIG_DFL)

src, dst, lock_path = sys.argv[1], sys.argv[2], sys.argv[3]
libc = ctypes.CDLL(None, use_errno=True)
renamex_np = libc.renamex_np
renamex_np.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint]
renamex_np.restype = ctypes.c_int
RENAME_SWAP = 0x00000002

with open(lock_path, "a+") as lock_fd:
    fcntl.flock(lock_fd.fileno(), fcntl.LOCK_EX)
    try:
        os.rename(src, dst)
    except OSError as exc:
        if exc.errno not in (errno.EEXIST, errno.ENOTEMPTY, errno.EISDIR, errno.ENOTDIR):
            raise
        if renamex_np(os.fsencode(src), os.fsencode(dst), RENAME_SWAP) != 0:
            err = ctypes.get_errno()
            raise OSError(err, os.strerror(err), src, None, dst)
PY
child_pid=$!
wait "$child_pid"
child_pid=""
printf '%s\n' "Apple ARM64 ($backend) XCFramework created: $xcf_out"
