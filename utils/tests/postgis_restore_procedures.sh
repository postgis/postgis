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
while [ "$#" -gt 0 ]; do
    if [ "$1" = "-L" ]; then
        cp "$2" "$RESTORE_MANIFEST"
        exit 0
    fi
    shift
done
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
:loop
if "%~1"=="" exit /b 0
if "%~1"=="-L" (
    copy /y "%~2" "%RESTORE_MANIFEST%" >nul
    exit /b 0
)
shift
goto loop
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
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    int i;
    char buf[4096];
    size_t n;
    if (argc > 1 && strcmp(argv[1], "--version") == 0)
        puts("pg_restore (PostgreSQL) 19.0");
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) {
            const char *dst = getenv("RESTORE_MANIFEST");
            FILE *in = fopen(argv[i + 1], "rb");
            FILE *out = dst ? fopen(dst, "wb") : NULL;
            if (!in || !out)
                return 1;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
                if (fwrite(buf, 1, n, out) != n)
                    return 1;
            }
            fclose(in);
            fclose(out);
            return 0;
        }
    }
    return 0;
}
EOF
        "$cc_bin" -O0 "$tmp/pg_dump.c" -o "$tmp/bin/pg_dump.exe" 2>/dev/null || true
        "$cc_bin" -O0 "$tmp/pg_restore.c" -o "$tmp/bin/pg_restore.exe" 2>/dev/null || true
    fi
fi

touch "$tmp/dump"
cat > "$tmp/toc" <<'TOC'
100; 0 0 COMMENT public PROCEDURE _addrasterconstraints(rastschema name, rasttable name, rastcolumn name, commit_between_constraints boolean, INOUT added boolean, VARIADIC constraints text[]) postgres
101; 0 0 COMMENT public PROCEDURE addrasterconstraintsinsteps(rastschema name, rasttable name, rastcolumn name, commit_between_constraints boolean, VARIADIC constraints text[]) postgres
102; 0 0 COMMENT public FUNCTION st_band(rast raster, OUT skipped text, nband integer) postgres
103; 0 0 COMMENT public PROCEDURE user_custom_proc(a integer) postgres
104; 0 0 COMMENT public FUNCTION _st_convolve(rast raster, nband integer, matrix double precision[], pixeltype text, normalized boolean) postgres
105; 0 0 FUNCTION public st_moonposition(public.geometry, timestamp with time zone) postgres
106; 0 0 COMMENT public FUNCTION st_moonposition(geom public.geometry, dt timestamp with time zone) postgres
107; 0 0 FUNCTION public st_sunposition(public.raster, timestamp with time zone) postgres
TOC

RESTORE_MANIFEST="$tmp/dump.lst" PATH="$tmp/bin:$PATH" "$restore" -L "$tmp/toc" -s public "$tmp/dump" >/dev/null

if grep -q 'addrasterconstraints' "$tmp/dump.lst"; then
    echo 'postgis_restore failed to skip PostGIS PROCEDURE comment lines' >&2
    exit 1
fi
if grep -q 'st_band' "$tmp/dump.lst"; then
    echo 'postgis_restore failed to skip FUNCTION comment with OUT before IN parameter' >&2
    exit 1
fi
if grep -q '_st_convolve' "$tmp/dump.lst"; then
    echo 'postgis_restore failed to skip FUNCTION with multidimensional array arg' >&2
    exit 1
fi
if grep -q 'st_moonposition' "$tmp/dump.lst" || grep -q 'st_sunposition' "$tmp/dump.lst"; then
    echo 'postgis_restore failed to skip timestamptz function or comment lines' >&2
    exit 1
fi
if ! grep -q 'user_custom_proc' "$tmp/dump.lst"; then
    echo 'postgis_restore wrongly dropped user PROCEDURE comment' >&2
    exit 1
fi
