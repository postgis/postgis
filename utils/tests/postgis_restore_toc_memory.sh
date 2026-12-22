#!/bin/sh
set -eu

restore=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir "$tmp/bin"

cat > "$tmp/bin/pg_dump" <<'MOCK'
#!/bin/sh
if [ "${1-}" = --version ]; then
    echo 'pg_dump (PostGIS mock) 19.0'
    exit 0
fi
exit 1
MOCK
cat > "$tmp/bin/pg_restore" <<'MOCK'
#!/bin/sh
if [ "${1-}" = --version ]; then
    echo 'pg_restore (PostGIS mock) 19.0'
fi
exit 0
MOCK
chmod +x "$tmp/bin/pg_dump" "$tmp/bin/pg_restore"

# Native Windows Perl cannot execute extensionless #!/bin/sh scripts and would
# fall through PATH to the real pg_restore.exe; provide .exe/.cmd mocks too.
# shellcheck source=utils/tests/windows_mock.sh
. "$(dirname "$0")/windows_mock.sh"

if is_windows_host; then
    cat > "$tmp/bin/pg_dump.cmd" <<'MOCK'
@echo off
if "%~1"=="--version" (
    echo pg_dump (PostGIS mock) 19.0
    exit /b 0
)
exit /b 1
MOCK
    cat > "$tmp/bin/pg_restore.cmd" <<'MOCK'
@echo off
if "%~1"=="--version" echo pg_restore (PostGIS mock) 19.0
exit /b 0
MOCK
    cat > "$tmp/pg_dump.c" <<'EOF'
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--version") == 0) {
        puts("pg_dump (PostGIS mock) 19.0");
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
        puts("pg_restore (PostGIS mock) 19.0");
    return 0;
}
EOF
    compile_windows_mock "$tmp/pg_dump.c" "$tmp/bin/pg_dump.exe"
    compile_windows_mock "$tmp/pg_restore.c" "$tmp/bin/pg_restore.exe"
fi

# Convert Windows TMPDIR drive paths (e.g. E:/...) so colon-delimited POSIX PATH
# does not split on the drive colon.
mock_bin=$(posix_path "$tmp/bin")
verify_mock_tools "$mock_bin"

touch "$tmp/dump"
perl -e 'print ";", ("x" x 1022), "\n" for 1..80000' > "$tmp/toc"

# A streamed TOC stays below this cap; retaining all 80,000 entries does not.
if ! (ulimit -v 73728; PATH="$mock_bin:$PATH" "$restore" -L "$tmp/toc" -s app "$tmp/dump" >/dev/null); then
    echo 'postgis_restore exceeded the memory cap with an explicit schema' >&2
    exit 1
fi
if ! (ulimit -v 73728; PATH="$mock_bin:$PATH" "$restore" -L "$tmp/toc" "$tmp/dump" >/dev/null); then
    echo 'postgis_restore exceeded the memory cap while inferring the schema' >&2
    exit 1
fi
