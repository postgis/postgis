#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=utils/static_analysis_common.sh
. "${SCRIPT_DIR}/static_analysis_common.sh"

usage() {
	cat <<EOF
Usage: $(basename "$0") [--repo PATH] [-j JOBS|--jobs JOBS] [--cdb PATH] [--help]

Run clang-tidy and clang-analyzer checks over PostGIS-owned C sources.
If --cdb is omitted and compile_commands.json does not exist in --repo,
a temporary compilation database is generated via intercept-build.
EOF
}

sa_parse_args 1 usage "$@"
sa_init_env clang-tidy run-clang-tidy python3

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/postgis-clang-tidy.XXXXXX")"
cleanup() { rm -rf "${TMP_DIR}"; }
trap cleanup EXIT

cd "${REPO_DIR}"

if [ -z "${CDB_PATH}" ] && [ -f "${REPO_DIR}/compile_commands.json" ]; then
	CDB_PATH="${REPO_DIR}/compile_commands.json"
fi

if [ -z "${CDB_PATH}" ]; then
	sa_init_env intercept-build
	[ -f "${REPO_DIR}/GNUmakefile" ] || { echo "ERROR: ${REPO_DIR}/GNUmakefile missing; run ./configure first" >&2; exit 1; }

	RAW_CDB="${TMP_DIR}/raw_compile_commands.json"
	BUILD_DIRS=(liblwgeom libpgcommon postgis loader)
	grep -q '^SUBDIRS.*topology' "${REPO_DIR}/GNUmakefile" && BUILD_DIRS+=(topology)
	grep -q '^HAVE_SFCGAL=yes' "${REPO_DIR}/GNUmakefile" && BUILD_DIRS+=(sfcgal)
	grep -q '^SUBDIRS.*raster' "${REPO_DIR}/GNUmakefile" && BUILD_DIRS+=(raster)

	for d in "${BUILD_DIRS[@]}"; do
		make -C "${d}" clean >/dev/null
	done

	intercept-build --cdb "${RAW_CDB}" bash -c '
		set -euo pipefail
		jobs="$1"; shift
		for d in "$@"; do
			make -j"${jobs}" -C "${d}" >/dev/null
		done
		for cunit_dir in liblwgeom/cunit postgis/cunit loader/cunit raster/test/cunit; do
			if [ -f "${cunit_dir}/Makefile" ] && grep -q "^cu_tester" "${cunit_dir}/Makefile"; then
				make -j"${jobs}" -C "${cunit_dir}" clean >/dev/null
				make -j"${jobs}" -C "${cunit_dir}" cu_tester >/dev/null
			fi
		done
	' _ "${JOBS}" "${BUILD_DIRS[@]}"
	CDB_PATH="${RAW_CDB}"
fi

FILTERED_DIR="${TMP_DIR}/filtered"
mkdir -p "${FILTERED_DIR}"

python3 - "${REPO_DIR}" "${CDB_PATH}" "${FILTERED_DIR}/compile_commands.json" <<'PY'
import json, os, sys

repo_real = os.path.realpath(sys.argv[1])
src_path, dst_path = sys.argv[2], sys.argv[3]
with open(src_path, "r", encoding="utf-8") as f:
    cdb = json.load(f)

excludes = ("deps/", "lwin_wkt_lex.c", "lwin_wkt_parse.c",
            "loader/shpopen.c", "loader/dbfopen.c", "loader/safileio.c", ".pb-c.c")

seen = set()
filtered = []
for entry in cdb:
    directory = entry.get("directory", repo_real)
    raw_file = entry.get("file", "")
    abs_file = os.path.realpath(raw_file if os.path.isabs(raw_file) else os.path.join(directory, raw_file))
    if not abs_file.endswith(".c"):
        continue
    rel = os.path.relpath(abs_file, repo_real).replace(os.sep, "/")
    if rel.startswith("../") or any(ex in rel for ex in excludes):
        continue
    key = (os.path.realpath(directory), abs_file)
    if key not in seen:
        seen.add(key)
        filtered.append(entry)

if not filtered:
    print(f"ERROR: No PostGIS C translation units found in {src_path}", file=sys.stderr)
    sys.exit(1)

with open(dst_path, "w", encoding="utf-8") as f:
    json.dump(filtered, f, indent=2)
PY

run-clang-tidy -j "${JOBS}" -quiet -p "${FILTERED_DIR}"
