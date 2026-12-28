#!/bin/sh
# Reject forbidden C compile options on MACOS_ARM64 targets (qjs-core, qjs)
# before any C object file can be produced (works on CMake 3.20+ first build
# without modifying compile_commands.json, including @response-file arguments).
set -eu

target="$1"
shift

fail_flag() {
    printf 'MACOS_ARM64 forbidden compile option '\''%s'\'' active on target %s: %s\n' "$1" "$target" "$2" >&2
    exit 1
}

check_token() {
    tok="$1"
    prev_tok="$2"
    is_cc1="${3:-0}"
    if [ "$prev_tok" = "-target" ] || [ "$prev_tok" = "--target" ] || [ "$prev_tok" = "-triple" ]; then
        case "$tok" in
            arm64e | arm64e-*)
                fail_flag "$tok" "MACOS_ARM64 does not qualify arm64e (pointer authentication)"
                ;;
        esac
    fi
    case "$tok" in
        -O0)
            fail_flag "$tok" "MACOS_ARM64 requires optimized code generation"
            ;;
        -mabi=* | -fpack-struct* | -fshort-enums | -mbranch-protection=*)
            fail_flag "$tok" "MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
            ;;
        -fsanitize*)
            if [ "${QJS_SANITIZE_NATIVE_VM:-0}" != "1" ]; then
                fail_flag "$tok" "MACOS_ARM64 does not admit ABI-altering, BTI/PAC, or sanitizer/fuzz flags"
            fi
            if [ "$is_cc1" = "1" ]; then
                case "$tok" in
                    -fsanitize-system-ignorelist=* | -fsanitize-ignorelist=*)
                        ;;
                    *thread* | *memory* | *fuzzer* | *hwaddress* | *dataflow* | *cfi* | *safe-stack* | *shadow-call-stack* | -fsanitize-coverage*)
                        fail_flag "$tok" "MACOS_ARM64 QJS_SANITIZE_NATIVE_VM only admits ASan/UBSan flags"
                        ;;
                esac
            else
                case "$tok" in
                    -fsanitize=address | -fsanitize=undefined | -fsanitize=address,undefined | -fsanitize=undefined,address | -fsanitize-trap=undefined | -fsanitize-address-* | -fsanitize=alignment*)
                        ;;
                    *)
                        fail_flag "$tok" "MACOS_ARM64 QJS_SANITIZE_NATIVE_VM only admits ASan/UBSan flags"
                        ;;
                esac
            fi
            ;;
        arm64e | -target=arm64e | -target=arm64e-* | --target=arm64e | --target=arm64e-*)
            fail_flag "$tok" "MACOS_ARM64 does not qualify arm64e (pointer authentication)"
            ;;
        -Ofast | -ffast-math | -ffinite-math-only | -funsafe-math-optimizations | -fno-signed-zeros | -freciprocal-math | -fassociative-math | -fno-trapping-math | -fsingle-precision-constant | -ffp-contract=fast | -fno-honor-nans | -fno-honor-infinities | -ffp-model=fast* | -ffp-model=aggressive* | -fapprox-func | -menable-no-infs | -menable-no-nans | -menable-unsafe-fp-math | -mreassociate)
            fail_flag "$tok" "MACOS_ARM64 requires IEEE double arithmetic, signed zero and NaN semantics"
            ;;
    esac
}

# Tokenize a Clang/GCC response file safely without shell eval, one token per line.
tokenize_rsp() {
    awk '
    {
        line = $0
        n = length(line)
        i = 1
        while (i <= n) {
            while (i <= n && substr(line, i, 1) ~ /[ \t\r\n]/) i++
            if (i > n) break
            tok = ""
            while (i <= n) {
                ch = substr(line, i, 1)
                if (ch ~ /[ \t\r\n]/) break
                if (ch == "\\" && i < n) {
                    i++
                    tok = tok substr(line, i, 1)
                    i++
                } else if (ch == "\"") {
                    i++
                    while (i <= n) {
                        c2 = substr(line, i, 1)
                        if (c2 == "\\" && i < n) {
                            i++
                            tok = tok substr(line, i, 1)
                            i++
                        } else if (c2 == "\"") {
                            i++
                            break
                        } else {
                            tok = tok c2
                            i++
                        }
                    }
                } else if (ch == "\047") {
                    i++
                    while (i <= n) {
                        c2 = substr(line, i, 1)
                        if (c2 == "\047") {
                            i++
                            break
                        }
                        tok = tok c2
                        i++
                    }
                } else {
                    tok = tok ch
                    i++
                }
            }
            if (length(tok) > 0) print tok
        }
    }
    ' "$1"
}

tmp_tokens=$(mktemp "${TMPDIR:-/tmp}/qjs-arm64-flags.XXXXXX")
cleanup_tmp() {
    rm -f "$tmp_tokens"
}
trap cleanup_tmp EXIT

has_rsp=0

expand_rsp_file() {
    rsp_path="$1"
    depth="$2"
    if [ "$depth" -gt 16 ] || [ ! -f "$rsp_path" ]; then
        return 0
    fi
    rsp_dir=$(dirname "$rsp_path")
    tokenize_rsp "$rsp_path" | while IFS= read -r tok; do
        case "$tok" in
            @*)
                nested="${tok#@}"
                case "$nested" in
                    /*) nested_path="$nested" ;;
                    *)
                        if [ -f "$nested" ]; then
                            nested_path="$nested"
                        else
                            nested_path="$rsp_dir/$nested"
                        fi
                        ;;
                esac
                if [ -f "$nested_path" ]; then
                    expand_rsp_file "$nested_path" $((depth + 1))
                else
                    printf '%s\n' "$tok" >> "$tmp_tokens"
                fi
                ;;
            *)
                printf '%s\n' "$tok" >> "$tmp_tokens"
                ;;
        esac
    done
}

for arg in "$@"; do
    case "$arg" in
        @*)
            has_rsp=1
            rsp_file="${arg#@}"
            if [ -f "$rsp_file" ]; then
                expand_rsp_file "$rsp_file" 0
            else
                printf '%s\n' "$arg" >> "$tmp_tokens"
            fi
            ;;
        *)
            printf '%s\n' "$arg" >> "$tmp_tokens"
            ;;
    esac
done

is_c=0
prev=""
while IFS= read -r tok; do
    if [ "$prev" = "-c" ]; then
        case "$tok" in
            *.s | *.S) is_c=0 ;;
            *) is_c=1 ;;
        esac
    fi
    prev="$tok"
done < "$tmp_tokens"

if [ "$is_c" -eq 1 ]; then
    prev=""
    while IFS= read -r tok; do
        check_token "$tok" "$prev"
        prev="$tok"
    done < "$tmp_tokens"

    # When response files are used, also verify Clang's own expanded -cc1 frontend
    # invocation so any driver-specific response-file escaping or expansion is checked.
    if [ "$has_rsp" -eq 1 ]; then
        cc_tmp=$(mktemp "${TMPDIR:-/tmp}/qjs-arm64-cc1.XXXXXX")
        (
            while [ "$#" -gt 0 ]; do
                case "$(basename "$1")" in
                    python* | pypy*)
                        while [ "$#" -gt 0 ]; do
                            cur="$1"
                            shift
                            if [ "$cur" = "--" ]; then
                                break
                            fi
                        done
                        ;;
                    ccache | sccache | distcc)
                        shift
                        ;;
                    *)
                        break
                        ;;
                esac
            done
            if [ "$#" -gt 0 ]; then
                cc_bin="$1"
                shift
                "$cc_bin" -### "$@" > "$cc_tmp" 2>&1 || true
            fi
        )
        cc1_line=$(grep '"-cc1"' "$cc_tmp" | head -n 1 || true)
        rm -f "$cc_tmp"
        if [ -n "$cc1_line" ]; then
            cc1_toks=$(mktemp "${TMPDIR:-/tmp}/qjs-arm64-cc1toks.XXXXXX")
            printf '%s\n' "$cc1_line" > "$cc1_toks"
            prev=""
            tokenize_rsp "$cc1_toks" | while IFS= read -r tok; do
                check_token "$tok" "$prev" 1
                prev="$tok"
            done || {
                rm -f "$cc1_toks"
                exit 1
            }
            rm -f "$cc1_toks"
        fi
    fi
fi

rm -f "$tmp_tokens"
trap - EXIT
exec "$@"
