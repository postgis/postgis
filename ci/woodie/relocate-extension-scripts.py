#!/usr/bin/env python3
"""Point privately installed extension scripts at their private libraries."""

import pathlib
import re
import sys


def relocate_dir(directory: pathlib.Path, libdir: str) -> None:
    for script in directory.iterdir():
        if script.is_symlink() or not script.is_file():
            continue
        if script.suffix not in (".control", ".sql"):
            continue
        text = script.read_text(encoding="utf-8")
        new_text = re.sub(r"\$libdir(?=/|$)", lambda _: libdir, text)
        if new_text != text:
            script.write_text(new_text, encoding="utf-8")


def main(argv: list[str]) -> int:
    if len(argv) < 3:
        sys.stderr.write(f"Usage: {argv[0]} <dir> [<dir> ...] <libdir>\n")
        return 2
    libdir = argv[-1]
    for dir_arg in argv[1:-1]:
        relocate_dir(pathlib.Path(dir_arg), libdir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
