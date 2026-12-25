# Shared option parsing, parallelism, and tool checks for static-analysis scripts.

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JOBS=""
CDB_PATH=""
CPPCHECK_FLAGS=()

sa_parse_args() {
	local allow_cdb="$1"
	local usage_fn="$2"
	shift 2

	while [ "$#" -gt 0 ]; do
		case "$1" in
		--repo)
			[ "$#" -ge 2 ] || { echo "ERROR: --repo requires a path argument" >&2; exit 2; }
			REPO_DIR="$(cd "$2" && pwd)"
			shift 2
			;;
		--repo=*)
			REPO_DIR="$(cd "${1#*=}" && pwd)"
			shift
			;;
		-j | --jobs)
			[ "$#" -ge 2 ] || { echo "ERROR: $1 requires a job count" >&2; exit 2; }
			JOBS="$2"
			shift 2
			;;
		--jobs=*)
			JOBS="${1#*=}"
			shift
			;;
		-j*)
			JOBS="${1#-j}"
			shift
			;;
		-D* | -I*)
			[ "${allow_cdb}" = "0" ] || { echo "ERROR: unknown option: $1" >&2; exit 2; }
			if [ "$1" = "-D" ] || [ "$1" = "-I" ]; then
				case "${2:-}" in
				"" | -*)
					echo "ERROR: $1 requires an argument" >&2
					exit 2
					;;
				esac
				CPPCHECK_FLAGS+=("$1$2")
				shift 2
			else
				CPPCHECK_FLAGS+=("$1")
				shift
			fi
			;;
		--cdb)
			[ "${allow_cdb}" = "1" ] && [ "$#" -ge 2 ] || { echo "ERROR: invalid option: $1" >&2; "${usage_fn}" >&2; exit 2; }
			CDB_PATH="$2"
			shift 2
			;;
		--cdb=*)
			[ "${allow_cdb}" = "1" ] || { echo "ERROR: unknown option: $1" >&2; "${usage_fn}" >&2; exit 2; }
			CDB_PATH="${1#*=}"
			shift
			;;
		-h | --help)
			"${usage_fn}"
			exit 0
			;;
		*)
			echo "ERROR: unknown option: $1" >&2
			"${usage_fn}" >&2
			exit 2
			;;
		esac
	done
}

sa_init_env() {
	local tool
	for tool in "$@"; do
		command -v "${tool}" >/dev/null 2>&1 || { echo "ERROR: ${tool} not found in PATH" >&2; exit 1; }
	done
	if [ -z "${JOBS}" ]; then
		if [ -r "${REPO_DIR}/ci/parallel-jobs.sh" ]; then
			JOBS="$(sh "${REPO_DIR}/ci/parallel-jobs.sh")"
		elif command -v nproc >/dev/null 2>&1; then
			JOBS="$(nproc)"
		else
			JOBS=1
		fi
	fi
}
