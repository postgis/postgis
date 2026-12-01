#!/usr/bin/env python3
"""Build WKT importer seeds from the labeled regression geometry fixtures."""

import sys
import zipfile
from pathlib import Path


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_wkt_seed_corpus.py SOURCE_DIR OUTPUT_ZIP")

    source = Path(sys.argv[1]) / "fuzzers/gserialized_seed_corpus.in"
    output = Path(sys.argv[2])
    values = []
    for line in source.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#") or "|" not in line:
            continue
        values.append(line.split("|", 1)[1].encode("utf-8"))
    if not values:
        raise SystemExit(f"no labeled WKT inputs found in {source}")

    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for index, value in enumerate(values):
            archive.writestr(f"wkt_{index:03d}", value)


if __name__ == "__main__":
    main()
