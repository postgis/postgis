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
