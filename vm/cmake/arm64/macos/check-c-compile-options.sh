#!/bin/sh
# Reject forbidden C compile options on MACOS_ARM64 targets (qjs-core, qjs)
# before any C object file can be produced (works on CMake 3.20+ first build
# without modifying compile_commands.json).
set -eu

target="$1"
shift

is_c=0
prev=""
for arg in "$@"; do
    if [ "$prev" = "-c" ]; then
        case "$arg" in
            *.s | *.S) is_c=0 ;;
            *) is_c=1 ;;
        esac
    fi
    prev="$arg"
done

if [ "$is_c" -eq 1 ]; then
    prev=""
    for arg in "$@"; do
        if [ "$prev" = "-target" ] || [ "$prev" = "--target" ]; then
            case "$arg" in
                arm64e | arm64e-*)
                    printf 'MACOS_ARM64 forbidden compile option '\''%s'\'' active on target %s: MACOS_ARM64 does not qualify arm64e (pointer authentication)\n' "$arg" "$target" >&2
                    exit 1
                    ;;
            esac
        fi
        case "$arg" in
            -O0)
                printf 'MACOS_ARM64 forbidden compile option '\''%s'\'' active on target %s: MACOS_ARM64 requires optimized code generation\n' "$arg" "$target" >&2
                exit 1
                ;;
            -mabi=* | -fpack-struct* | -fshort-enums | -fsanitize* | -mbranch-protection=*)
                printf 'MACOS_ARM64 forbidden compile option '\''%s'\'' active on target %s: MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags\n' "$arg" "$target" >&2
                exit 1
                ;;
            arm64e | -target=arm64e | -target=arm64e-* | --target=arm64e | --target=arm64e-*)
                printf 'MACOS_ARM64 forbidden compile option '\''%s'\'' active on target %s: MACOS_ARM64 does not qualify arm64e (pointer authentication)\n' "$arg" "$target" >&2
                exit 1
                ;;
            -Ofast | -ffast-math | -ffinite-math-only | -funsafe-math-optimizations | -fno-signed-zeros | -freciprocal-math | -fassociative-math | -fno-trapping-math | -fsingle-precision-constant | -ffp-contract=fast | -fno-honor-nans | -fno-honor-infinities)
                printf 'MACOS_ARM64 forbidden compile option '\''%s'\'' active on target %s: MACOS_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics\n' "$arg" "$target" >&2
                exit 1
                ;;
        esac
        prev="$arg"
    done
fi

exec "$@"
