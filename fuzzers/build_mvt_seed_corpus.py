#!/usr/bin/env python3
"""Build deterministic Mapbox Vector Tile fuzzer seeds using wire encoding."""

import math
import struct
import sys
import zipfile
from pathlib import Path


def varint(n: int) -> bytes:
    n &= 0xFFFFFFFFFFFFFFFF
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def zigzag(n: int) -> int:
    if n >= 0:
        return (n << 1) & 0xFFFFFFFFFFFFFFFF
    return (((-n) << 1) - 1) & 0xFFFFFFFFFFFFFFFF


def field_varint(num: int, val: int) -> bytes:
    return varint((num << 3) | 0) + varint(val)


def field_bytes(num: int, data: bytes) -> bytes:
    return varint((num << 3) | 2) + varint(len(data)) + data


def field_packed_uint32(num: int, vals: list[int]) -> bytes:
    payload = b"".join(varint(v & 0xFFFFFFFF) for v in vals)
    return field_bytes(num, payload)


def field_fixed32(num: int, val: float) -> bytes:
    return varint((num << 3) | 5) + struct.pack("<f", val)


def field_fixed64(num: int, val: float) -> bytes:
    return varint((num << 3) | 1) + struct.pack("<d", val)


def cmd(cid: int, count: int) -> int:
    return (cid & 7) | (count << 3)


def encode_points(pts: list[tuple[int, int]]) -> list[int]:
    out = [cmd(1, len(pts))]
    px = py = 0
    for x, y in pts:
        out.append(zigzag(x - px))
        out.append(zigzag(y - py))
        px, py = x, y
    return out


def encode_lines(lines: list[list[tuple[int, int]]]) -> list[int]:
    out = []
    px = py = 0
    for line in lines:
        out.append(cmd(1, 1))
        x0, y0 = line[0]
        out.append(zigzag(x0 - px))
        out.append(zigzag(y0 - py))
        px, py = x0, y0
        out.append(cmd(2, len(line) - 1))
        for x, y in line[1:]:
            out.append(zigzag(x - px))
            out.append(zigzag(y - py))
            px, py = x, y
    return out


def encode_rings(rings: list[list[tuple[int, int]]]) -> list[int]:
    out = []
    px = py = 0
    for ring in rings:
        out.append(cmd(1, 1))
        x0, y0 = ring[0]
        out.append(zigzag(x0 - px))
        out.append(zigzag(y0 - py))
        px, py = x0, y0
        out.append(cmd(2, len(ring) - 1))
        for x, y in ring[1:]:
            out.append(zigzag(x - px))
            out.append(zigzag(y - py))
            px, py = x, y
        out.append(cmd(7, 1))
    return out


def encode_feature(
    geom_type: int,
    geom: list[int],
    fid: int | None = None,
    tags: list[int] | None = None,
) -> bytes:
    parts = []
    if fid is not None:
        parts.append(field_varint(1, fid))
    if tags:
        parts.append(field_packed_uint32(2, tags))
    parts.append(field_varint(3, geom_type))
    if geom:
        parts.append(field_packed_uint32(4, geom))
    return b"".join(parts)


def encode_layer(
    name: str,
    features: list[bytes],
    keys: list[str] | None = None,
    values: list[bytes] | None = None,
    extent: int | None = 4096,
    version: int = 2,
) -> bytes:
    parts = [field_bytes(1, name.encode("utf-8"))]
    for feat in features:
        parts.append(field_bytes(2, feat))
    for key in keys or []:
        parts.append(field_bytes(3, key.encode("utf-8")))
    for val in values or []:
        parts.append(field_bytes(4, val))
    if extent is not None:
        parts.append(field_varint(5, extent))
    parts.append(field_varint(15, version))
    return b"".join(parts)


def encode_tile(layers: list[bytes]) -> bytes:
    return b"".join(field_bytes(3, layer) for layer in layers)


def build_seeds() -> list[tuple[str, bytes]]:
    # Tile-space rings: CW is exterior, CCW is interior hole.
    outer = [(0, 0), (100, 0), (100, 100), (0, 100)]
    hole = [(20, 20), (20, 80), (80, 80), (80, 20)]
    outer2 = [(200, 200), (300, 200), (300, 300), (200, 300)]

    all_values = [
        field_bytes(1, b"hello"),
        field_fixed32(2, 1.25),
        field_fixed64(3, -0.125),
        field_varint(4, (-1) & 0xFFFFFFFFFFFFFFFF),
        field_varint(5, zigzag(-2)),
        field_varint(6, 0xFFFFFFFFFFFFFFFF),
        field_varint(7, 1),
    ]
    all_keys = ["text", "float", "double", "int", "sint", "uint", "bool"]
    all_tags = []
    for idx in range(len(all_keys)):
        all_tags.extend((idx, idx))

    return [
        ("01_empty_tile.mvt", b""),
        ("02_point.mvt", encode_tile([encode_layer("pts", [encode_feature(1, encode_points([(16, 20)]), fid=1)])])),
        (
            "03_multipoint.mvt",
            encode_tile([encode_layer("mpts", [encode_feature(1, encode_points([(1, 2), (3, 4), (5, 6)]), fid=2)])]),
        ),
        (
            "04_linestring.mvt",
            encode_tile([encode_layer("lines", [encode_feature(2, encode_lines([[(0, 0), (10, 10), (20, 0)]]))])]),
        ),
        (
            "05_multilinestring.mvt",
            encode_tile(
                [
                    encode_layer(
                        "mlines",
                        [encode_feature(2, encode_lines([[(0, 0), (5, 5)], [(10, 10), (15, 15)]]))],
                    )
                ]
            ),
        ),
        ("06_polygon.mvt", encode_tile([encode_layer("poly", [encode_feature(3, encode_rings([outer]))])])),
        (
            "07_polygon_with_hole.mvt",
            encode_tile([encode_layer("poly_hole", [encode_feature(3, encode_rings([outer, hole]))])]),
        ),
        (
            "08_multipolygon.mvt",
            encode_tile([encode_layer("mpoly", [encode_feature(3, encode_rings([outer, hole, outer2]))])]),
        ),
        (
            "09_multilayer_extents.mvt",
            encode_tile(
                [
                    encode_layer("hi", [encode_feature(1, encode_points([(1024, 2048)]), fid=1)], extent=4096),
                    encode_layer("lo", [encode_feature(1, encode_points([(64, 128)]), fid=2)], extent=256),
                ]
            ),
        ),
        (
            "10_negative_buffered.mvt",
            encode_tile(
                [
                    encode_layer(
                        "buf",
                        [encode_feature(2, encode_lines([[(-512, -256), (4608, 4352)]]), fid=3)],
                        extent=4096,
                    )
                ]
            ),
        ),
        (
            "11_all_values_uint64.mvt",
            encode_tile(
                [
                    encode_layer(
                        "attrs",
                        [encode_feature(1, encode_points([(25, 17)]), fid=0xFFFFFFFFFFFFFFFF, tags=all_tags)],
                        keys=all_keys,
                        values=all_values,
                    )
                ]
            ),
        ),
        ("12_empty_layer.mvt", encode_tile([encode_layer("empty", [], extent=4096)])),
        (
            "13_malformed_geom_cmds.mvt",
            encode_tile(
                [
                    encode_layer(
                        "bad_geom",
                        [
                            encode_feature(1, [cmd(1, 5), 0, 0]),
                            encode_feature(2, [cmd(1, 2), 0, 0, 2, 2]),
                            encode_feature(3, [cmd(1, 1), 0, 0, cmd(2, 2), 4, 0, 0, 4]),
                            encode_feature(0, [cmd(1, 1), 0, 0]),
                        ],
                    )
                ]
            ),
        ),
        (
            "14_malformed_tags_and_hole.mvt",
            encode_tile(
                [
                    encode_layer(
                        "bad_tags",
                        [
                            encode_feature(3, encode_rings([hole]), tags=[0, 0, 1]),
                            encode_feature(1, encode_points([(1, 1)]), tags=[99, 0]),
                            encode_feature(1, encode_points([(2, 2)]), tags=[0, 1]),
                        ],
                        keys=["k"],
                        values=[field_fixed32(2, math.nan), field_bytes(1, b"ok")],
                    ),
                    encode_layer("v1", [encode_feature(1, encode_points([(0, 0)]))], version=1),
                ]
            ),
        ),
    ]


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_mvt_seed_corpus.py SOURCE_DIR OUTPUT_ZIP")

    output = Path(sys.argv[2])
    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in build_seeds():
            info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            archive.writestr(info, data)


if __name__ == "__main__":
    main()
