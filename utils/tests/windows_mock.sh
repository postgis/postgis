# Shared Windows mock compiler helper for utils/tests/*.sh.

is_windows_host() {
    case "$(uname -s 2>/dev/null || true)" in
        MINGW*|MSYS*|CYGWIN*)
            return 0 ;;
    esac
    [ "${OS:-}" = "Windows_NT" ]
}

compile_windows_mock() {
    src=$1
    out=$2
    tried=""
    for candidate in "${CC:-}" x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc cc gcc clang; do
        [ -n "$candidate" ] || continue
        if command -v "$candidate" >/dev/null 2>&1; then
            tried="${tried}${tried:+, }${candidate}"
            if "$candidate" -O0 "$src" -o "$out" && [ -s "$out" ]; then
                return 0
            fi
            continue
        fi
        # shellcheck disable=SC2086
        set -- $candidate
        if [ "$#" -gt 1 ] && command -v "$1" >/dev/null 2>&1; then
            tried="${tried}${tried:+, }${candidate}"
            if "$@" -O0 "$src" -o "$out" && [ -s "$out" ]; then
                return 0
            fi
        fi
    done
    echo "ERROR: failed to compile Windows mock $out (tried: ${tried:-none}; CC='${CC:-}')" >&2
    return 1
}
