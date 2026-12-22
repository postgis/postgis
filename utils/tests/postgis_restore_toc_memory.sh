#!/bin/sh
set -eu

restore=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir "$tmp/bin"

cat > "$tmp/bin/pg_dump" <<'MOCK'
#!/bin/sh
if [ "${1-}" = --version ]; then
    echo 'pg_dump (PostgreSQL) 19.0'
    exit 0
fi
exit 1
MOCK
cat > "$tmp/bin/pg_restore" <<'MOCK'
#!/bin/sh
if [ "${1-}" = --version ]; then
    echo 'pg_restore (PostgreSQL) 19.0'
fi
exit 0
MOCK
chmod +x "$tmp/bin/pg_dump" "$tmp/bin/pg_restore"

# Native Windows Perl cannot execute extensionless #!/bin/sh scripts and would
# fall through PATH to the real pg_restore.exe; provide .exe/.cmd mocks too.
case "$(uname -s 2>/dev/null || true)" in
    MINGW*|MSYS*|CYGWIN*)
        is_windows=1 ;;
    *)
        is_windows=${OS:-}
        [ "$is_windows" = "Windows_NT" ] && is_windows=1 || is_windows=0 ;;
esac

if [ "$is_windows" = 1 ]; then
    cat > "$tmp/bin/pg_dump.cmd" <<'MOCK'
@echo off
if "%~1"=="--version" (
    echo pg_dump (PostgreSQL) 19.0
    exit /b 0
)
exit /b 1
MOCK
    cat > "$tmp/bin/pg_restore.cmd" <<'MOCK'
@echo off
if "%~1"=="--version" echo pg_restore (PostgreSQL) 19.0
exit /b 0
MOCK
    cc_bin=
    for candidate in "${CC:-}" cc gcc clang; do
        if [ -n "$candidate" ] && command -v "$candidate" >/dev/null 2>&1; then
            cc_bin=$candidate
            break
        fi
    done
    if [ -n "$cc_bin" ]; then
        cat > "$tmp/pg_dump.c" <<'EOF'
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--version") == 0) {
        puts("pg_dump (PostgreSQL) 19.0");
        return 0;
    }
    return 1;
}
EOF
        cat > "$tmp/pg_restore.c" <<'EOF'
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--version") == 0)
        puts("pg_restore (PostgreSQL) 19.0");
    return 0;
}
EOF
        "$cc_bin" -O0 "$tmp/pg_dump.c" -o "$tmp/bin/pg_dump.exe" 2>/dev/null || true
        "$cc_bin" -O0 "$tmp/pg_restore.c" -o "$tmp/bin/pg_restore.exe" 2>/dev/null || true
    fi
fi

touch "$tmp/dump"
perl -e 'print ";", ("x" x 1022), "\n" for 1..80000' > "$tmp/toc"

# A streamed TOC stays below this cap; retaining all 80,000 entries does not.
if ! (ulimit -v 73728; PATH="$tmp/bin:$PATH" "$restore" -L "$tmp/toc" -s app "$tmp/dump" >/dev/null); then
    echo 'postgis_restore exceeded the memory cap with an explicit schema' >&2
    exit 1
fi
if ! (ulimit -v 73728; PATH="$tmp/bin:$PATH" "$restore" -L "$tmp/toc" "$tmp/dump" >/dev/null); then
    echo 'postgis_restore exceeded the memory cap while inferring the schema' >&2
    exit 1
fi
