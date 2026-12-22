# Shared Windows mock compiler helper for utils/tests/*.sh.

is_windows_host() {
    case "$(uname -s 2>/dev/null || true)" in
        MINGW*|MSYS*|CYGWIN*)
            return 0 ;;
    esac
    [ "${OS:-}" = "Windows_NT" ]
}

posix_path() {
    if command -v cygpath >/dev/null 2>&1; then
        cygpath -u "$1"
        return $?
    fi
    case "$1" in
        [A-Za-z]:|[A-Za-z]:[\\/]*)
            drive=$(printf '%s' "${1%%:*}" | tr '[:upper:]' '[:lower:]')
            rest=$(printf '%s' "${1#?:}" | tr '\\' '/')
            if [ -d "/cygdrive/$drive" ]; then
                printf '/cygdrive/%s%s\n' "$drive" "$rest"
            else
                printf '/%s%s\n' "$drive" "$rest"
            fi
            ;;
        *)
            printf '%s\n' "$1"
            ;;
    esac
}

verify_mock_tools() {
    mock_dir=$1
    for tool in pg_dump pg_restore; do
        version_out=$(PATH="$mock_dir:$PATH" "$tool" --version 2>&1) || {
            echo "ERROR: mock $tool --version failed (PATH=$mock_dir:$PATH): $version_out" >&2
            return 1
        }
        case "$version_out" in
            *'PostGIS mock'*) ;;
            *)
                echo "ERROR: $tool resolved outside mock_bin ($mock_dir): $version_out (PATH=$PATH)" >&2
                return 1 ;;
        esac
    done
}

compile_windows_mock() {
    src=$1
    out=$2
    tried=""
    for candidate in "${CC:-}" x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc cc gcc clang; do
        [ -n "$candidate" ] || continue
        if command -v "$candidate" >/dev/null 2>&1; then
            tried="${tried}${tried:+, }${candidate}"
            rm -f "$out"
            if "$candidate" -O0 "$src" -o "$out" && [ -s "$out" ]; then
                if ! is_windows_host || "$out" --version >/dev/null 2>&1; then
                    return 0
                fi
                rm -f "$out"
            fi
            continue
        fi
        # shellcheck disable=SC2086
        set -- $candidate
        if [ "$#" -gt 1 ] && command -v "$1" >/dev/null 2>&1; then
            tried="${tried}${tried:+, }${candidate}"
            rm -f "$out"
            if "$@" -O0 "$src" -o "$out" && [ -s "$out" ]; then
                if ! is_windows_host || "$out" --version >/dev/null 2>&1; then
                    return 0
                fi
                rm -f "$out"
            fi
        fi
    done
    echo "ERROR: failed to compile Windows mock $out (tried: ${tried:-none}; CC='${CC:-}')" >&2
    return 1
}
