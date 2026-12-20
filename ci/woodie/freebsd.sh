#!/bin/sh
set -eu

export MAKE=gmake
export PATH="/usr/local/bin:${PATH}"
export CPPFLAGS="-I/usr/local/include ${CPPFLAGS:-}"
export LDFLAGS="-L/usr/local/lib ${LDFLAGS:-}"

if test -n "${CI_COMMIT_SHA:-}"; then
  test "$(git rev-parse HEAD)" = "${CI_COMMIT_SHA}"
fi

freebsd-version -ku
pg_config --version
python3 --version

./autogen.sh
./configure \
  --with-pgconfig=/usr/local/bin/pg_config \
  --with-libiconv-prefix=/usr/local \
  --with-raster \
  --with-topology \
  --with-sfcgal \
  --with-protobuf
gmake -j1

# Clear inherited libpq client variables (especially PGHOSTADDR) before
# starting a socket-only private PostgreSQL instance.
unset PGHOST PGHOSTADDR PGPORT PGDATABASE PGUSER PGPASSWORD PGPASSFILE \
  PGSERVICE PGSERVICEFILE PGREALM PGOPTIONS PGAPPNAME \
  PGSSLMODE PGREQUIRESSL PGSSLCOMPRESSION PGSSLCERT PGSSLKEY \
  PGSSLROOTCERT PGSSLCRL PGSSLCRLDIR PGSSLSNI PGREQUIREPEER \
  PGKRBSRVNAME PGGSSLIB PGGSSDELEGATION PGCONNECT_TIMEOUT \
  PGCLIENTENCODING PGTARGETSESSIONATTRS PGCHANNELBINDING \
  PGDATESTYLE PGTZ PGGEOOFFSET
for pg_var in $(env | awk -F= '/^PG[A-Za-z0-9_]*=/ {print $1}'); do
  unset "${pg_var}"
done

pgroot=$(mktemp -d /tmp/postgis-freebsd.XXXXXX)
pgctl=$(command -v pg_ctl)
pguser="$(id -un)"
export PGDATA="${pgroot}/data" PGHOST="${pgroot}/socket" PGPORT=55491
export PGUSER="${pguser}" PGDATABASE=postgres PGIS_REG_TMPDIR="${pgroot}/regress"

cleanup() {
  rc=$?
  trap - EXIT HUP INT TERM
  if test "${rc}" -ne 0; then
    if test -s "${pgroot}/postgres.log"; then
      printf '\n---- %s (tail) ----\n' "${pgroot}/postgres.log"
      tail -n 100 "${pgroot}/postgres.log" || true
    fi
    if test -d "${PGIS_REG_TMPDIR:-}"; then
      find "${PGIS_REG_TMPDIR}" -name '*_diff' -type f | while IFS= read -r diff_file; do
        test -s "${diff_file}" || continue
        printf '\n---- %s (tail) ----\n' "${diff_file}"
        tail -n 100 "${diff_file}" || true
      done
    fi
  fi
  if test -n "${PGDATA:-}" && test -s "${PGDATA}/postmaster.pid" &&
     ! "${pgctl}" -D "${PGDATA}" -m fast -w stop &&
     ! "${pgctl}" -D "${PGDATA}" -m immediate -w stop; then
    echo "PostgreSQL did not stop; retaining ${pgroot}" >&2
    exit 1
  fi
  if test -n "${pgroot:-}" && test -d "${pgroot}"; then
    chmod -R u+w -- "${pgroot}" 2>/dev/null || true
    rm -rf -- "${pgroot}"
  fi
  exit "${rc}"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

mkdir -p "${PGHOST}" "${PGIS_REG_TMPDIR}"

# Preserve the package layout so PostgreSQL relocates its own paths.
pgprefix="${pgroot}/install"
pgbin=$(pg_config --bindir)
pgshare=$(pg_config --sharedir)
pglib=$(pg_config --pkglibdir)
mkdir -p "${pgprefix}${pgbin}" "${pgprefix}${pgshare}" "${pgprefix}${pglib}"
for tool in postgres initdb pg_ctl pg_config psql createdb dropdb pg_dump pg_restore; do
  cp "${pgbin}/${tool}" "${pgprefix}${pgbin}/"
done
cp -R "${pgshare}/." "${pgprefix}${pgshare}/"
cp -R "${pglib}/." "${pgprefix}${pglib}/"
rm -f "${pgprefix}${pgshare}"/extension/postgis* "${pgprefix}${pglib}"/postgis*
rm -rf "${pgprefix}${pgshare}"/contrib/postgis-*
gmake -j1 DESTDIR="${pgprefix}" install
pgbin="${pgprefix}${pgbin}"
pgctl="${pgbin}/pg_ctl"
export PATH="${pgbin}:${PATH}"
test "$(pg_config --sharedir)" = "${pgprefix}${pgshare}"
test "$(pg_config --pkglibdir)" = "${pgprefix}${pglib}"

initdb -D "${PGDATA}" --no-locale --encoding=UTF8 -A trust

# FreeBSD sh(1) implements ulimit -v natively.
# shellcheck disable=SC3045
ulimit -v 8000000

"${pgctl}" -D "${PGDATA}" -l "${pgroot}/postgres.log" -o "-h '' -k ${PGHOST} -p ${PGPORT}" -w start

# Regression makefiles prepend PGSQL_BINDIR to PATH.
gmake -j1 PGSQL_BINDIR="${pgbin}" check installcheck-base installcheck-upgrade
