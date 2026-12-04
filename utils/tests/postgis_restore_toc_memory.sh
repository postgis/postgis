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
