#!/usr/bin/env python3
"""Build seed inputs covering #5563, GEOS#968, subnormals, and extreme cancellations."""

import struct
import sys
import zipfile
from pathlib import Path


def pack_raw(mode: int, *vals: float) -> bytes:
    padded = list(vals) + [0.0] * (8 - len(vals))
    return struct.pack("<B8d", mode, *padded[:8])


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("usage: build_distance2d_seed_corpus.py SOURCE_DIR OUTPUT_ZIP")

    output = Path(sys.argv[2])
    output.parent.mkdir(parents=True, exist_ok=True)

    seeds = {
        # Trac #5563 near-collinear midpoint offset
        "trac_5563_pt_seg.bin": pack_raw(
            0, 1000000.0 + 1e-10, 1000000.0, 0.0, 0.0, 2000000.0, 2000000.0, 0.0, 0.0
        ),
        # GEOS#968 / TestOverlayPLPrec
        "geos_968_pt_seg.bin": pack_raw(
            0, 1.0, 2.0, 0.0, 0.0, 3.0, 6.0 + 1e-15, 0.0, 0.0
        ),
        # Exact zero on diagonal segment
        "exact_zero_pt_seg.bin": pack_raw(
            0, 3.0, 3.0, 0.0, 0.0, 10.0, 10.0, 5.0, 5.0
        ),
        # 2^-120 cancellation defeating 106-bit double-double
        "cancel_120bit_pt_seg.bin": pack_raw(
            0, 1.0, 1.0 + 2.0**-120, 0.0, 0.0, 2.0, 2.0, 0.0, 0.0
        ),
        # 2^-400 exponent gap across terms
        "gap_400bit_pt_seg.bin": pack_raw(
            0, 1.0, 1.0 + 2.0**-400, 0.0, 0.0, 2.0, 2.0, 0.0, 0.0
        ),
        # 1e200 and 1e-200 extreme scales + 1e-100 squared underflow boundary
        "scale_1e200.bin": pack_raw(
            0, 1e200, 2e200, 0.0, 0.0, 2e200, 4e200, 1e200, 3e200
        ),
        "scale_1e_200.bin": pack_raw(
            0, 1e-200, 2e-200, 0.0, 0.0, 2e-200, 4e-200, 1e-200, 3e-200
        ),
        "scale_1e_100_sqr.bin": pack_raw(
            0, 0.0, 1e-100, 0.0, 0.0, 1.0, 0.0, 1.0, 1e-100
        ),
        # Degenerate zero-length segments
        "degenerate_pt_seg.bin": pack_raw(
            0, 5.0, 7.0, 5.0, 7.0, 5.0, 7.0, 5.0, 7.0
        ),
        # Nearly collinear crossing seg-seg
        "near_collinear_seg_seg.bin": pack_raw(
            0, 0.5, 0.5 + 2.0**-120, 0.0, 0.0, 1.0, 1.0, 0.5, 0.5 - 2.0**-120
        ),
        # Mode 1/2/3 adversarial seeds (raw 65 bytes + mode tag)
        "mode1_collinear.bin": struct.pack("<B8dB", 1, 0.0, 0.0, 1e6, 1e6 + 1.0, 0.5, 0.25, 0.0, 0.0, 140)[:65],
        "mode2_seg_seg.bin": struct.pack("<B8d", 2, -1e6, -1e6, 1e6, 1e6 + 1.0, 0.3, 0.7, 0.6, 0.8),
        "mode3_cluster.bin": struct.pack("<B8d", 3, 1e9, -1e9, 0.25, -0.75, 0.5, 0.125, 0.75, 0.0),
    }

    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, payload in seeds.items():
            archive.writestr(name, payload)


if __name__ == "__main__":
    main()
