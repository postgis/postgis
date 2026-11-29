#!/bin/sh
# Check files required to regenerate vendored FlatGeobuf headers are shipped.
set -eu

srcdir=${1:-.}

for path in \
	postgis/vector_tile.proto \
	deps/flatgeobuf/feature.fbs \
	deps/flatgeobuf/header.fbs \
	deps/flatgeobuf/include/flatbuffers/reflection.fbs \
	deps/flatgeobuf/LICENSE \
	deps/flatgeobuf/include/flatbuffers/LICENSE \
	postgis/vector_tile.LICENSE
do
	test -s "$srcdir/$path" || {
		echo "Missing source distribution file: $path" >&2
		exit 1
	}
done

grep -q '^// SPDX-License-Identifier: CC-BY-3.0-US$' \
	"$srcdir/postgis/vector_tile.proto"
