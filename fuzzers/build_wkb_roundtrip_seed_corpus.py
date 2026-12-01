#!/usr/bin/env python3
"""Build WKB fuzzer seeds from the maintained NURBS WKB regression inputs."""

from pathlib import Path
import re
import sys
import zipfile

source = Path(sys.argv[1])
output = Path(sys.argv[2])
sql = (source / "regress/core/nurbs_wkb.sql").read_text()
hex_values = re.findall(r"decode\('([0-9a-fA-F]+)',\s*'hex'\)", sql)
if not hex_values:
    raise SystemExit("no WKB regression literals found")

output.parent.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
    for index, value in enumerate(hex_values):
        archive.writestr(f"wkb_{index:03d}", bytes.fromhex(value))
