#!/usr/bin/env bash
set -eu

system="${MSYS2_SYSTEM:?MSYS2_SYSTEM is required}"
cc=gcc
cxx=g++
compiler_pkg=gcc

case "${system}" in
  mingw64)
    msystem=MINGW64
    pkg_prefix=mingw-w64-x86_64
    ;;
  ucrt64)
    msystem=UCRT64
    pkg_prefix=mingw-w64-ucrt-x86_64
    ;;
  clang64)
    msystem=CLANG64
    pkg_prefix=mingw-w64-clang-x86_64
    cc=clang
    cxx=clang++
    compiler_pkg=clang
    ;;
  *)
    echo "unsupported MSYS2_SYSTEM: ${system}" >&2
    exit 2
    ;;
esac
prefix="${MSYS2_PREFIX:-/${system}}"

export MSYSTEM="${msystem}"
export CHERE_INVOKING=1
export MSYS2_PATH_TYPE=inherit
export PATH="${prefix}/bin:/usr/bin:${PATH}"

uname_s="$(uname -s)"
case "${uname_s}" in
  MINGW*_NT*) ;;
  *)
    echo "expected native MSYS2 on Windows, got uname -s=${uname_s}" >&2
    exit 1
    ;;
esac

require_cmd() {
  local cmd="$1"
  if ! command -v "${cmd}" >/dev/null 2>&1; then
    echo "missing required tool in PATH: ${cmd}" >&2
    exit 1
  fi
}

for tool in pacman cygpath git make bison autoconf automake libtoolize pkg-config; do
  require_cmd "${tool}"
done

for tool in "${cc}" "${cxx}" pg_config initdb pg_ctl psql projsync; do
  if [ ! -x "${prefix}/bin/${tool}" ]; then
    echo "missing required MSYS2 tool: ${prefix}/bin/${tool}" >&2
    exit 1
  fi
done

missing_pkgs=()
for pkg in "${compiler_pkg}" geos proj gdal sfcgal json-c cunit libxml2 postgresql; do
  if ! pacman -Q "${pkg_prefix}-${pkg}" >/dev/null 2>&1; then
    missing_pkgs+=("${pkg_prefix}-${pkg}")
  fi
done
if ! pacman -Q "${pkg_prefix}-gettext" >/dev/null 2>&1 && ! pacman -Q "${pkg_prefix}-gettext-runtime" >/dev/null 2>&1; then
  missing_pkgs+=("${pkg_prefix}-gettext")
fi
if [ "${#missing_pkgs[@]}" -gt 0 ]; then
  echo "missing required MSYS2 packages: ${missing_pkgs[*]}" >&2
  exit 1
fi

echo "native Windows proof: uname -s=${uname_s}"
echo "MSYS2 system: ${MSYSTEM}"
echo "MSYS2 prefix: ${prefix}"
pacman --version | sed -n '1,2p'
"${prefix}/bin/pg_config" --version
export CC="${prefix}/bin/${cc}"
export CXX="${prefix}/bin/${cxx}"
compiler_target="$("${CC}" -dumpmachine)"
case "${compiler_target}" in
  x86_64-w64-mingw32|x86_64-w64-windows-gnu) ;;
  *)
    echo "expected a MinGW compiler target, got ${compiler_target}" >&2
    exit 1
    ;;
esac
configure_triplet=x86_64-w64-mingw32
echo "MinGW compiler target: ${compiler_target}"
echo "GNU configure triplet: ${configure_triplet}"

# Match the GitHub Actions MSYS2 job: clear MSYSTEM for each tool invocation
# without unsetting it in the running MSYS2 shell. Unsetting it changes
# uname/config.guess to x86_64-pc-msys; a one-command empty assignment retains
# the native MinGW runtime identity while keeping MSYSTEM away from PostgreSQL
# and the build tools.

# The local backend exports CI_WORKSPACE as a native Windows path. Passing that
# through Perl's regression harness makes the shell consume its backslashes
# (C:\foo becomes C:foo). pwd is the same workspace expressed in MSYS POSIX
# form, which every tool in this script understands.
work_tmp="$(pwd)/.tmp/msys2-${system}"
pgdata="${work_tmp}/psql"
pgis_tmp="${work_tmp}/pgis_reg"
pgis_tmp_native="$(cygpath -m "${pgis_tmp}")"
proj_tmp="${work_tmp}/proj"

read_pg_pid() {
  if [ -s "${pgdata}/postmaster.pid" ]; then
    sed -n '1p' "${pgdata}/postmaster.pid" | tr -d '\r\n'
  fi
}

stop_postgres() {
  local rc=0
  local pid=""
  if [ ! -s "${pgdata}/postmaster.pid" ]; then
    return 0
  fi
  pid="$(read_pg_pid)"
  MSYSTEM='' "${prefix}/bin/pg_ctl" -D "${pgdata}" -m fast -w stop || rc=$?
  if [ "${rc}" -eq 0 ]; then
    return 0
  fi
  echo "ERROR: pg_ctl -m fast stop failed (rc=${rc}); escalating cleanup for PID ${pid:-unknown}" >&2
  MSYSTEM='' "${prefix}/bin/pg_ctl" -D "${pgdata}" -m immediate -w stop || true
  if [ -n "${pid}" ] && kill -0 "${pid}" 2>/dev/null; then
    kill -TERM "${pid}" 2>/dev/null || true
    for _ in 1 2 3 4 5; do
      if ! kill -0 "${pid}" 2>/dev/null; then
        break
      fi
      sleep 1
    done
    if kill -0 "${pid}" 2>/dev/null; then
      kill -KILL "${pid}" 2>/dev/null || true
      if command -v taskkill >/dev/null 2>&1; then
        taskkill //PID "${pid}" //T //F >/dev/null 2>&1 || true
      fi
    fi
  fi
  rm -f "${pgdata}/postmaster.pid"
  return "${rc}"
}

cleanup_exit() {
  local main_rc=$?
  local stop_rc=0
  trap - EXIT INT TERM HUP
  set +e
  if [ -s "${pgdata}/postmaster.pid" ]; then
    stop_postgres
    stop_rc=$?
  fi
  rm -rf "${work_tmp}"
  if [ "${main_rc}" -ne 0 ]; then
    exit "${main_rc}"
  fi
  if [ "${stop_rc}" -ne 0 ]; then
    exit "${stop_rc}"
  fi
  exit 0
}

cleanup_signal() {
  local sig="$1"
  local sig_rc=1
  trap - EXIT INT TERM HUP
  set +e
  case "${sig}" in
    INT) sig_rc=130 ;;
    TERM) sig_rc=143 ;;
    HUP) sig_rc=129 ;;
  esac
  echo "Interrupted by SIG${sig}; stopping PostgreSQL and cleaning workspace" >&2
  stop_postgres || true
  rm -rf "${work_tmp}"
  kill -s "${sig}" "$$" 2>/dev/null || true
  exit "${sig_rc}"
}

trap cleanup_exit EXIT
trap 'cleanup_signal INT' INT
trap 'cleanup_signal TERM' TERM
trap 'cleanup_signal HUP' HUP

# Clean up any leftover cluster from an aborted prior run on the shared runner.
if [ -s "${pgdata}/postmaster.pid" ]; then
  stop_postgres || true
fi
rm -rf "${work_tmp}"
mkdir -p "${pgis_tmp}" "${proj_tmp}"

# Keep the regression grid in the job workspace on the shared runner.
MSYSTEM='' "${prefix}/bin/projsync" --target-dir "${proj_tmp}" --file de_adv_BETA2007.tif
proj_tmp_native="$(cygpath -m "${proj_tmp}")"
proj_share_native="$(cygpath -m "${prefix}/share/proj")"
export PROJ_DATA="${proj_tmp_native};${proj_share_native}"

for pg_env in "${!PG@}"; do
  unset "${pg_env}"
done
export PGHOST=127.0.0.1 PGUSER=postgres

MSYSTEM='' "${prefix}/bin/initdb" -D "${pgdata}" -A trust --encoding=UTF8 -U "${PGUSER}"
# PostgreSQL reserves the port when it starts. Retry if another workflow or
# service took the candidate, including another run of the same matrix job.
started=0
for ((attempt = 1; attempt <= 20; attempt++)); do
  export PGPORT=$((20000 + RANDOM % 40000))
  printf 'PostgreSQL start attempt %d/20\n' "${attempt}"
  if MSYSTEM='' "${prefix}/bin/pg_ctl" -D "${pgdata}" -l "${work_tmp}/postgresql.log" -o "-h 127.0.0.1 -p ${PGPORT}" start; then
    started=1
    break
  fi
done
if [ "${started}" -ne 1 ]; then
  cat "${work_tmp}/postgresql.log" >&2 || true
  exit 1
fi

MSYSTEM='' ./autogen.sh
MSYSTEM='' ./configure \
  --build="${configure_triplet}" \
  --host="${configure_triplet}" \
  --with-pgconfig="${prefix}/bin/pg_config" \
  --without-protobuf
MSYSTEM='' make -j1
# run_test.pl uses this path both from MSYS processes and in server-side COPY.
# The mixed C:/ form is valid to both; /c/... is not a Windows server path.
MSYSTEM='' PGIS_REG_TMPDIR="${pgis_tmp_native}" make check || {
  status=$?
  echo "Regression diffs:"
  find "${pgis_tmp}" -name 'test_*_out' -o -name 'test_*_diff' | sort | while IFS= read -r diff_file; do
    [ -f "${diff_file}" ] || continue
    echo "===== ${diff_file} ====="
    sed -n '1,400p' "${diff_file}"
  done
  if [ -f "${pgis_tmp}/regress_log.tmp" ]; then
    echo "===== regress_log.tmp ====="
    cat "${pgis_tmp}/regress_log.tmp"
  fi
  if [ -f "${work_tmp}/postgresql.log" ]; then
    echo "===== PostgreSQL server logfile ====="
    cat "${work_tmp}/postgresql.log"
  fi
  exit "${status}"
}
