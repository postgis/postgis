#!/bin/sh
# Exercise the hard-upgrade utility against an actual custom-format archive.
set -eu

restore=$1
staged_sql=$2
fixtures=$3
tmpdir=${PGIS_REG_TMPDIR:-${TMPDIR:-/tmp}}
mkdir -p "$tmpdir"
work=$(mktemp -d "$tmpdir/restore_typmod.XXXXXXXX")
name=pgis_typmod_${work##*.}
source_db=${name}_source
plain_db=${name}_plain
converted_db=${name}_converted

cleanup()
{
    dropdb --if-exists "$converted_db"
    dropdb --if-exists "$plain_db"
    dropdb --if-exists "$source_db"
    rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

sql()
{
    psql -XqAt -v ON_ERROR_STOP=1 "$@"
}

createdb "$plain_db"
sql -d "$plain_db" -f "$staged_sql/postgis.sql" -f "$staged_sql/spatial_ref_sys.sql"
createdb -T "$plain_db" "$source_db"
createdb -T "$plain_db" "$converted_db"
sql -d "$source_db" -f "$fixtures/restore_typmod_source.sql"

archive="$work/constraint columns.dump"
pg_dump -Fc -f "$archive" "$source_db"
for db in "$plain_db" "$converted_db"; do
    set --
    if [ "$db" = "$converted_db" ]; then
        set -- --convert-to-typmod
    fi
    "$restore" "$@" "$archive" > "$work/restored.sql"
    sql -d "$db" -f "$work/restored.sql"
    sql -d "$db" -v converted="$([ "$#" -eq 1 ] && echo true || echo false)" \
        -f "$fixtures/restore_typmod_check.sql"
done
echo 'ok - postgis_restore custom archive typmod conversion'
