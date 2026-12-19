#!/usr/bin/env python3
"""Build COLLADA importer seeds from XML fixtures in the repo tests."""

import re
import sys
import zipfile
from pathlib import Path


def _extract_c_string_literals(text: str) -> list[bytes]:
    seeds = []
    # Match concatenated C string literals containing "<COLLADA".
    pattern = re.compile(r'(?:\s*"(?:[^"\\]|\\.)*"\s*)+', re.S)
    for match in pattern.finditer(text):
        block = match.group(0)
        if "<COLLADA" not in block:
            continue
        parts = re.findall(r'"((?:[^"\\]|\\.)*)"', block)
        joined = "".join(parts)
        joined = (
            joined.replace('\\"', '"')
            .replace("\\n", "\n")
            .replace("\\t", "\t")
            .replace("\\\\", "\\")
        )
        if "<COLLADA" in joined:
            seeds.append(joined.encode("utf-8"))
    return seeds


def _extract_sql_collada_literals(text: str) -> list[bytes]:
    seeds = []
    pattern = re.compile(r"'((?:[^']|'')*<COLLADA(?:[^']|'')*)'", re.S)
    for match in pattern.finditer(text):
        seeds.append(match.group(1).replace("''", "'").encode("utf-8"))
    return seeds


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_collada_seed_corpus.py SOURCE_DIR OUTPUT_ZIP")

    src = Path(sys.argv[1])
    output = Path(sys.argv[2])

    seeds: list[bytes] = []
    cu_in = src / "liblwgeom/cunit/cu_in_collada.c"
    if cu_in.exists():
        seeds.extend(_extract_c_string_literals(cu_in.read_text(encoding="utf-8")))
    reg_sql = src / "regress/core/collada.sql"
    if reg_sql.exists():
        seeds.extend(_extract_sql_collada_literals(reg_sql.read_text(encoding="utf-8")))

    # Add compact canonical structural seeds if none/few extracted or to ensure broad tag coverage.
    seeds.extend(
        [
            b'<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">'
            b"<library_geometries><geometry id=\"g\"><mesh>"
            b'<source id="s"><float_array id="a" count="9">0 0 0 1 0 0 0 1 0</float_array>'
            b'<technique_common><accessor source="#a" count="3" stride="3">'
            b'<param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/>'
            b"</accessor></technique_common></source>"
            b'<vertices id="v"><input semantic="POSITION" source="#s"/></vertices>'
            b'<triangles count="1"><input semantic="VERTEX" source="#v" offset="0"/><p>0 1 2</p></triangles>'
            b"</mesh></geometry></library_geometries></COLLADA>",
            b'<COLLADA xmlns="http://www.collada.org/2008/03/COLLADASchema" version="1.5.0">'
            b"<library_geometries><geometry id=\"g\"><mesh>"
            b'<source id="s"><float_array id="a" count="12">0 0 0 1 0 0 1 1 0 0 1 0</float_array>'
            b'<technique_common><accessor source="#a" count="4" stride="3">'
            b'<param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/>'
            b"</accessor></technique_common></source>"
            b'<vertices id="v"><input semantic="POSITION" source="#s"/></vertices>'
            b'<polylist count="1"><input semantic="VERTEX" source="#v" offset="0"/>'
            b"<vcount>4</vcount><p>0 1 2 3</p></polylist>"
            b"</mesh></geometry></library_geometries>"
            b"<library_nodes><node id=\"n\"><translate>10 20 30</translate>"
            b'<instance_geometry url="#g"/></node></library_nodes>'
            b'<library_visual_scenes><visual_scene id="vs">'
            b'<node><instance_node url="#n"/></node>'
            b"</visual_scene></library_visual_scenes></COLLADA>",
            b"<!DOCTYPE COLLADA [<!ENTITY x SYSTEM \"file:///etc/passwd\">]><COLLADA/>",
        ]
    )

    dedup: list[bytes] = []
    seen: set[bytes] = set()
    for item in seeds:
        if item and item not in seen:
            seen.add(item)
            dedup.append(item)

    if not dedup:
        raise SystemExit("no COLLADA seeds generated")

    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for index, value in enumerate(dedup):
            archive.writestr(f"collada_{index:03d}.dae", value)


if __name__ == "__main__":
    main()
