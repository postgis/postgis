#!/usr/bin/env bash

set -euo pipefail
export LC_ALL=C

# Keep generated files and the build outside the source checkout.
srcdir=$(git rev-parse --show-toplevel)
workdir=$(mktemp -d)
trap 'rm -rf "$workdir"' EXIT
cd "$workdir"
git clone --quiet --no-checkout "$srcdir" source
git -C source checkout --quiet --detach "$(git -C "$srcdir" rev-parse HEAD)"

cd source
# Keep the packaging smoke test independent of GDAL. The regression matrix
# exercises raster builds from the Git checkout.
export CONFIGURE_ARGS="--with-pgconfig=$1 --without-raster"
export newoutdir=postgis-ci-dist
sh ./make_dist.sh
tar -xzf "$newoutdir.tar.gz" -C "$workdir"

# Mirror the intentional omissions in make_dist.sh. Check every other
# tracked path, including test data and files without a suffix.
git ls-tree -r --name-only HEAD |
  grep -Ev '^(AGENTS\.md|make_dist\.sh|\.clang-format|\.gitlab-ci\.yml|\.dron[^/]*\.yml|utils/check_releases_md5\.sh)$|^(ci|\.woodpecker|\.github|doc/(development|skills|rfc))/' |
  sort > "$workdir/tracked.files"

cd "$workdir/$newoutdir"
if test -e .git || test -L .git; then
  echo "Source distribution contains .git" >&2
  exit 1
fi
find . \( -type f -o -type l \) -printf '%P\n' | sort > "$workdir/unpacked.files"
comm -23 "$workdir/tracked.files" "$workdir/unpacked.files" > "$workdir/missing.files"
if test -s "$workdir/missing.files"; then
  echo "Tracked files missing from source distribution:" >&2
  cat "$workdir/missing.files" >&2
  exit 1
fi
echo "Source distribution includes all $(wc -l < "$workdir/tracked.files") expected tracked files."

./configure --with-pgconfig="$1" --without-raster
make
make -C liblwgeom/cunit check
if ! test -x liblwgeom/cunit/cu_tester; then
  echo "CUnit is required for the source distribution check" >&2
  exit 1
fi
make distclean
diff -qr --no-dereference "$workdir/source/$newoutdir" .
