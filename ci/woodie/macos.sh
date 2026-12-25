#!/usr/bin/env bash

set -Eeuo pipefail

SRCDIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "${SRCDIR}"

if python3 ci/ci_need_suite.py github-ci; then
  :
else
  gate_status=$?
  if [[ "${gate_status}" -eq 78 ]]; then
    exit 0
  fi
  exit "${gate_status}"
fi

if [[ "$(id -u)" -eq 0 ]]; then
  echo "PostGIS macOS CI must run as an unprivileged user" >&2
  exit 1
fi

if [[ "$(uname -s)" != Darwin || "$(uname -m)" != arm64 ]]; then
  echo "PostGIS macOS CI requires native Darwin arm64" >&2
  exit 1
fi

readonly HOMEBREW_PREFIX="${HOMEBREW_PREFIX:-/opt/homebrew}"
readonly PG_HOME="${HOMEBREW_PREFIX}/opt/postgresql@18"
readonly PG_CONFIG="${PG_HOME}/bin/pg_config"
readonly INITDB="${PG_HOME}/bin/initdb"
readonly POSTGRES="${PG_HOME}/bin/postgres"
readonly PG_CTL="${PG_HOME}/bin/pg_ctl"
readonly PG_ISREADY="${PG_HOME}/bin/pg_isready"
readonly BUILD_JOBS="${POSTGIS_BUILD_JOBS:-4}"

if [[ ! "${BUILD_JOBS}" =~ ^[0-9]+$ ]] || (( 10#${BUILD_JOBS} < 1 )); then
  echo "POSTGIS_BUILD_JOBS must be a positive integer" >&2
  exit 2
fi

for command_path in "${PG_CONFIG}" "${INITDB}" "${POSTGRES}" "${PG_CTL}" "${PG_ISREADY}"; do
  if [[ ! -x "${command_path}" ]]; then
    echo "Required PostgreSQL 18 command is missing: ${command_path}" >&2
    exit 1
  fi
done

unset PGHOST PGPORT PGUSER PGDATABASE PGDATA PGHOSTADDR PGOPTIONS \
  PGSERVICE PGSERVICEFILE PGPASSFILE PGSSLMODE PSQLRC PGCLIENTENCODING || true

if locale -a 2>/dev/null | grep -qx 'C.UTF-8'; then
  export LC_ALL=C.UTF-8 LANG=C.UTF-8
else
  export LC_ALL=C LANG=C
fi

PGROOT="$(mktemp -d "${TMPDIR:-/tmp}/postgis-macos-ci.XXXXXXXX")"
PGDATA="${PGROOT}/data"
# Keep the socket path short to stay within macOS sun_path limits, falling back
# to TMPDIR when a sandbox blocks direct writes to /tmp.
PGHOST="$(mktemp -d /tmp/pgis-sock.XXXXXX 2>/dev/null || mktemp -d "${TMPDIR:-/tmp}/pgs.XXXXXX")"
PGIS_REG_TMPDIR="${PGROOT}/regress"
BUILDDIR="${PGROOT}/build"
PGPORT=20000
PG_PID=
INSTALLROOT="${PGROOT}/install"
EXTENSION_SHARE="${INSTALLROOT}$(${PG_CONFIG} --sharedir)"
EXTENSION_LIB="${INSTALLROOT}$(${PG_CONFIG} --pkglibdir)"

reap_stale_macos_pg_ipc() {
  local pg_user pg_uid line pid cmd data_dir shmid
  local orphan_pids=""
  local -a orphan_pid_list=()
  local still_alive sent_kill attempt
  local pg_re='(^|[[:space:]/])postgres[[:space:]]+-D[[:space:]]+([^[:space:]]*postgis-macos-ci\.[^[:space:]/]+/data)([[:space:]]|$)'

  pg_user="$(id -un)"
  pg_uid="$(id -u)"

  while IFS= read -r line; do
    if [[ "${line}" =~ ^[[:space:]]*([0-9]+)[[:space:]]+(.+)$ ]]; then
      pid="${BASH_REMATCH[1]}"
      cmd="${BASH_REMATCH[2]}"
      if [[ "${pid}" == "$$" ]]; then
        continue
      fi
      if [[ "${cmd}" =~ ${pg_re} ]]; then
        data_dir="${BASH_REMATCH[2]}"
        if [[ ! -d "${data_dir}" ]]; then
          echo "Stopping orphaned postgres pid=${pid} with missing data dir ${data_dir}" >&2
          kill -TERM "${pid}" 2>/dev/null || true
          orphan_pids="${orphan_pids:+${orphan_pids} }${pid}"
        fi
      fi
    fi
  done < <(ps -u "${pg_uid}" -o pid=,command= 2>/dev/null || true)

  if [[ -n "${orphan_pids}" ]]; then
    read -r -a orphan_pid_list <<< "${orphan_pids}"
    for ((attempt = 0; attempt < 5; attempt++)); do
      still_alive=0
      for pid in "${orphan_pid_list[@]}"; do
        if kill -0 "${pid}" 2>/dev/null; then
          still_alive=1
          break
        fi
      done
      if [[ "${still_alive}" -eq 0 ]]; then
        break
      fi
      sleep 1
    done
    sent_kill=0
    for pid in "${orphan_pid_list[@]}"; do
      if kill -0 "${pid}" 2>/dev/null; then
        echo "Orphaned postgres pid=${pid} did not exit after SIGTERM; sending SIGKILL" >&2
        kill -KILL "${pid}" 2>/dev/null || true
        sent_kill=1
      fi
    done
    if [[ "${sent_kill}" -eq 1 ]]; then
      sleep 1
    fi
  fi

  while IFS= read -r shmid; do
    [[ -n "${shmid}" ]] || continue
    echo "Reaping unattached SysV shared memory segment id=${shmid} owned by ${pg_user}" >&2
    ipcrm -m "${shmid}" 2>/dev/null || true
  done < <(
    ipcs -mob 2>/dev/null | awk -v user="${pg_user}" '
      $1 == "m" && NF >= 8 && $2 ~ /^[0-9]+$/ && $5 == user && $7 ~ /^[0-9]+$/ && ($7 + 0) == 0 {
        print $2
      }
    ' || true
  )
}

cleanup() {
  local status=$?
  trap - EXIT INT TERM HUP
  if [[ -n "${PG_PID}" ]]; then
    if [[ -s "${PGDATA}/postmaster.pid" ]]; then
      if ! "${PG_CTL}" -D "${PGDATA}" -m fast -w stop >/dev/null 2>&1; then
        echo "PostgreSQL stop failed for ${PGDATA}" >&2
        if [[ "${status}" -eq 0 ]]; then
          status=1
        fi
      fi
    fi
    if kill -0 "${PG_PID}" 2>/dev/null; then
      kill -TERM "${PG_PID}" 2>/dev/null || true
    fi
    wait "${PG_PID}" 2>/dev/null || true
  fi
  rm -rf "${PGROOT}" "${PGHOST}"
  reap_stale_macos_pg_ipc || true
  exit "${status}"
}
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
trap cleanup EXIT

export PGHOST PGPORT
PGUSER="$(id -un)"
export PGUSER
export PGDATABASE=postgres
export PGIS_REG_TMPDIR
export PGIS_REG_SHAREDIR="${EXTENSION_SHARE}"

export PATH="${PG_HOME}/bin:${HOMEBREW_PREFIX}/bin:${HOMEBREW_PREFIX}/sbin:${HOMEBREW_PREFIX}/opt/ccache/libexec:${PATH}"
export PGCONFIG="${PG_CONFIG}"
export CFLAGS="-I${HOMEBREW_PREFIX}/opt/gettext/include -I${PG_HOME}/include -I${HOMEBREW_PREFIX}/include -Wno-nullability-completeness"
export LDFLAGS="-L${HOMEBREW_PREFIX}/opt/gettext/lib -L${PG_HOME}/lib"
export CXXFLAGS="-std=c++17"
if command -v ccache >/dev/null 2>&1; then
  export CC="ccache clang"
  export CXX="ccache clang++"
  export CCACHE_DIR="${PGROOT}/ccache"
  export CCACHE_MAXSIZE=1G
  ccache --max-size="${CCACHE_MAXSIZE}"
else
  export CC="clang"
  export CXX="clang++"
fi
./autogen.sh

mkdir -p "${BUILDDIR}"
cd "${BUILDDIR}"
"${SRCDIR}/configure" \
  --without-interrupt-tests \
  --with-topology \
  --without-raster \
  --with-sfcgal \
  --with-pgconfig="${PGCONFIG}"

# Each workflow uses its own Unix socket directory and data directory. TCP is
# disabled, so the port only selects a filename in the private socket directory.
reap_stale_macos_pg_ipc
if "${INITDB}" -D "${PGDATA}" -A trust --no-sync --encoding=UTF8 --locale=C; then
  :
else
  initdb_status=$?
  echo "initdb failed (status ${initdb_status}); macOS SysV IPC and process diagnostics:" >&2
  sysctl kern.sysv.shmmni kern.sysv.shmmax >&2 || true
  ipcs -mob >&2 || true
  ps -u "$(id -u)" -o pid,ppid,etime,command >&2 || true
  exit "${initdb_status}"
fi
"${POSTGRES}" -D "${PGDATA}" -F -h '' -p "${PGPORT}" -k "${PGHOST}" \
  -c fsync=off -c full_page_writes=off -c synchronous_commit=off \
  -c "extension_control_path=${EXTENSION_SHARE}:\$system" \
  -c "dynamic_library_path=${EXTENSION_LIB}:$(${PG_CONFIG} --pkglibdir)" \
  > "${PGROOT}/postgresql.log" 2>&1 &
PG_PID=$!

postgres_ready=0
for ((attempt = 0; attempt < 300; attempt++)); do
  if "${PG_ISREADY}" -q -h "${PGHOST}" -p "${PGPORT}" -d template1 -U "${PGUSER}"; then
    postgres_ready=1
    break
  fi
  if ! kill -0 "${PG_PID}" 2>/dev/null; then
    break
  fi
  sleep 1
done
if [[ "${postgres_ready}" -ne 1 ]]; then
  echo "PostgreSQL 18 did not become ready" >&2
  cat "${PGROOT}/postgresql.log" >&2
  exit 1
fi
psql -XAt -d template1 -c 'SELECT version()'

# Install only into the workflow directory. PostgreSQL 18 can discover the
# private extension controls; their module paths must also point at this build.
# Build C libraries in parallel, then finish top-level all/extensions at -j1
# to avoid extension script generation races (extensions/postgis/Makefile.in).
make -j1 postgis_revision.h
for subdir in liblwgeom deps libpgcommon postgis topology sfcgal; do
  if [[ -f "${subdir}/Makefile" ]]; then
    make -j"${BUILD_JOBS}" -C "${subdir}" all
  fi
done
make -j1
make install DESTDIR="${INSTALLROOT}"
relocate_dirs=("${EXTENSION_SHARE}/extension")
for contrib_dir in "${EXTENSION_SHARE}/contrib"/postgis-*; do
  if [[ -d "${contrib_dir}" ]]; then
    relocate_dirs+=("${contrib_dir}")
  fi
done
python3 "${SRCDIR}/ci/woodie/relocate-extension-scripts.py" "${relocate_dirs[@]}" "${EXTENSION_LIB}"
if make check RUNTESTFLAGS="-v --extension --dumprestore"; then
  :
else
  status=$?
  show_regression_diffs() {
    local found=0
    local diff_file
    for diff_file in "${PGIS_REG_TMPDIR}"/*_diff; do
      [[ -f "${diff_file}" ]] || continue
      if [[ "${found}" -eq 0 ]]; then
        echo "---- BEGIN REGRESSION DIFFS (${PGIS_REG_TMPDIR}) ----"
      fi
      found=1
      echo "---- ${diff_file} ----"
      cat "${diff_file}"
    done
    if [[ "${found}" -eq 0 ]]; then
      echo "No regression diff files found in ${PGIS_REG_TMPDIR}"
    else
      echo "---- END REGRESSION DIFFS ----"
    fi
  }
  show_regression_diffs
  exit "${status}"
fi
