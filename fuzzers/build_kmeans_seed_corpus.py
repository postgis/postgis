#!/usr/bin/env python3
"""Build KMeans point seeds from numeric points in the liblwgeom CUnit tests."""

import re
import struct
import sys
import zipfile
from pathlib import Path


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_kmeans_seed_corpus.py SOURCE_DIR OUTPUT_ZIP")

    source = Path(sys.argv[1]) / "liblwgeom/cunit/cu_algorithm.c"
    output = Path(sys.argv[2])
    text = source.read_text(encoding="utf-8")
    values = re.findall(
        r"lwpoint_make2d\(SRID_UNKNOWN,\s*([-+0-9.eE]+),\s*([-+0-9.eE]+)\)",
        text,
    )
    points = [(float(x), float(y)) for x, y in values]
    if len(points) < 2:
        raise SystemExit(f"fewer than two fixed KMeans points found in {source}")

    # Each CUnit pair becomes a MultiPoint WKB collection for the fuzzer.
    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        point_wkb = [struct.pack("<BIdd", 1, 1, x, y) for x, y in points]
        for index in range(len(point_wkb) - 1):
            members = point_wkb[index : index + 2]
            collection = struct.pack("<BII", 1, 4, len(members))
            archive.writestr(f"kmeans_{index:02d}.wkb", collection + b"".join(members))


if __name__ == "__main__":
    main()
