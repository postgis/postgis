#!/usr/bin/env python3
"""Validate DocBook XML fragments and entities in gettext .po translation files."""

from __future__ import annotations

import json
from pathlib import Path
import re
import sys
import xml.parsers.expat

DOCBOOK_WRAPPER = (
    '<root xmlns="http://docbook.org/ns/docbook"'
    ' xmlns:xlink="http://www.w3.org/1999/xlink"'
    ' xmlns:mml="http://www.w3.org/1998/Math/MathML"'
    ' xmlns:xi="http://www.w3.org/2001/XInclude"'
    ' xmlns:gml="http://www.opengis.net/gml">'
)
BUILTIN_ENTITIES = {"amp", "lt", "gt", "quot", "apos"}
ENTITY_DECL_RE = re.compile(r"<!ENTITY\s+([A-Za-z_][A-Za-z0-9._-]*)\s+")
NEEDS_XML_RE = re.compile(r"[&<\x00-\x08\x0b\x0c\x0e-\x1f]|\]\]>")


def load_doctype(doc_xml: Path) -> str:
    names = sorted(set(ENTITY_DECL_RE.findall(doc_xml.read_text(encoding="utf-8"))) - BUILTIN_ENTITIES)
    decls = "\n".join(f'<!ENTITY {name} "x">' for name in names)
    return f"<!DOCTYPE root [\n{decls}\n]>\n" if decls else ""


def check_xml_fragment(text: str, doctype: str) -> str | None:
    if not NEEDS_XML_RE.search(text):
        return None
    parser = xml.parsers.expat.ParserCreate(namespace_separator=" ")
    parser.UseForeignDTD(False)
    try:
        parser.Parse(f"{doctype}{DOCBOOK_WRAPPER}{text}</root>", True)
    except xml.parsers.expat.ExpatError as exc:
        return xml.parsers.expat.ErrorString(exc.code)
    return None


def iter_msgstrs(path: Path, errors: list[str]):
    in_msgstr = False
    is_header = False
    has_msgctxt = False
    start_line = 0
    parts: list[str] = []

    def flush():
        if in_msgstr and not is_header and parts:
            text = "".join(parts)
            if text:
                yield start_line, text

    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            yield from flush()
            in_msgstr = False
            parts = []
            if not line:
                has_msgctxt = False
            continue
        if line.startswith("msgctxt "):
            yield from flush()
            in_msgstr = False
            has_msgctxt = True
            parts = []
        elif line.startswith("msgid "):
            yield from flush()
            in_msgstr = False
            is_header = not has_msgctxt and line == 'msgid ""'
            parts = []
        elif line.startswith("msgid_plural "):
            yield from flush()
            in_msgstr = False
            parts = []
        elif line.startswith("msgstr"):
            yield from flush()
            in_msgstr = True
            start_line = lineno
            _, _, lit = line.partition(" ")
            try:
                parts = [json.loads(lit.lstrip())]
            except json.JSONDecodeError:
                errors.append(f"{path}:{lineno}: invalid PO string")
                in_msgstr = False
                parts = []
        elif line.startswith('"'):
            try:
                val = json.loads(line)
            except json.JSONDecodeError:
                errors.append(f"{path}:{lineno}: invalid PO string")
                in_msgstr = False
                parts = []
                continue
            if in_msgstr:
                parts.append(val)
            elif val:
                is_header = False
    yield from flush()


def main(argv: list[str]) -> int:
    root = Path(__file__).resolve().parents[2]
    doctype = load_doctype(root / "doc" / "postgis.xml")
    paths = [Path(arg) for arg in argv] if argv else sorted((root / "doc" / "po").glob("*/*.po"))
    if not paths:
        print("no PO files found", file=sys.stderr)
        return 1

    errors: list[str] = []
    for path in paths:
        if not path.is_file():
            errors.append(f"{path}:1: file not found")
            continue
        for lineno, text in iter_msgstrs(path, errors):
            err = check_xml_fragment(text, doctype)
            if err:
                errors.append(f"{path}:{lineno}: {err}")

    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        return 1

    print(f"OK: {len(paths)} PO file(s) passed XML check")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
