#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=utils/static_analysis_common.sh
. "${SCRIPT_DIR}/static_analysis_common.sh"

usage() {
	cat <<EOF
Usage: $(basename "$0") [--repo PATH] [-j JOBS|--jobs JOBS] [--help]

Run cppcheck static analysis (including the postgis-noGoto and postgis-noStatementMacro addon rules) across PostGIS C sources.
EOF
}

sa_parse_args 0 usage "$@"
sa_init_env cppcheck python3

CFG_DIR="${SCRIPT_DIR}/cppcheck"
pb_defs=()
if command -v "${CC:-cc}" >/dev/null 2>&1; then
	while IFS= read -r line; do
		pb_defs+=("${line}")
	done < <(
		printf '#include <protobuf-c/protobuf-c.h>\n' | "${CC:-cc}" -E -dM - 2>/dev/null |
			awk '/^#define (PROTOBUF_C_VERSION_NUMBER|PROTOBUF_C_MIN_COMPILER_VERSION)[ \t]/ { print "-D" $2 "=" $3 }'
	)
fi
if [ "${#pb_defs[@]}" -eq 0 ]; then
	pb_defs=(-DPROTOBUF_C_VERSION_NUMBER=1005001 -DPROTOBUF_C_MIN_COMPILER_VERSION=1000000)
fi

cd "${REPO_DIR}"

exec cppcheck \
	-j"${JOBS}" \
	--quiet \
	--max-configs=12 \
	--library="${CFG_DIR}/postgis.cfg" \
	--addon="${CFG_DIR}/postgis.py" \
	--enable=warning,performance,portability,information \
	--inline-suppr \
	--suppressions-list="${CFG_DIR}/suppressions.txt" \
	--error-exitcode=1 \
	-UWIN32 \
	-U_WIN32 \
	"${pb_defs[@]}" \
	-i deps \
	-i liblwgeom/lwin_wkt_lex.c \
	-i liblwgeom/lwin_wkt_parse.c \
	-i loader/shpopen.c \
	-i loader/dbfopen.c \
	-i loader/safileio.c \
	-i postgis/geobuf.pb-c.c \
	-i postgis/vector_tile.pb-c.c \
	-I . -I liblwgeom -I libpgcommon -I postgis \
	-I raster/rt_core -I raster/rt_pg -I topology -I sfcgal -I loader \
	liblwgeom libpgcommon postgis raster topology sfcgal loader
