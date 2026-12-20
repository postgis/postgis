#!/usr/bin/env python3
"""Validate and sanitize DocBook XML fragments and entities in gettext .po files."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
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
TAG_NAME_RE = re.compile(r"<([A-Za-z_][A-Za-z0-9._:-]*)[\s/>]")
ID_ATTR_RE = re.compile(r'\b(?:xml:)?id="([^"]+)"')
NEEDS_XML_RE = re.compile(r"[&<\x00-\x08\x0b\x0c\x0e-\x1f]|\]\]>")
MSGSTR_RE = re.compile(r"^(msgstr(?:\[\d+\])?)\s+(.*)$")


@dataclass
class MsgstrBlock:
    start: int
    end: int
    keyword: str
    text: str
    parse_error: str | None = None


def load_doctype(doc_xml: Path) -> str:
    names = sorted(set(ENTITY_DECL_RE.findall(doc_xml.read_text(encoding="utf-8"))) - BUILTIN_ENTITIES)
    decls = "\n".join(f'<!ENTITY {name} "x">' for name in names)
    return f"<!DOCTYPE root [\n{decls}\n]>\n" if decls else ""


def load_valid_tags(doc_dir: Path) -> frozenset[str]:
    tags: set[str] = set()
    for xml_path in sorted(doc_dir.glob("*.xml")):
        for name in TAG_NAME_RE.findall(xml_path.read_text(encoding="utf-8", errors="ignore")):
            tags.add(name.split(":")[-1])
    return frozenset(tags)


def load_valid_ids(doc_dir: Path) -> frozenset[str]:
    ids: set[str] = set()
    for pattern in ("*.xml", "xsl/*.xsl"):
        for src_path in sorted(doc_dir.glob(pattern)):
            ids.update(ID_ATTR_RE.findall(src_path.read_text(encoding="utf-8", errors="ignore")))
    return frozenset(ids)


def check_xml_fragment(
    text: str,
    doctype: str,
    valid_tags: frozenset[str] | None = None,
    valid_ids: frozenset[str] | None = None,
) -> str | None:
    if not NEEDS_XML_RE.search(text):
        return None
    parser = xml.parsers.expat.ParserCreate(namespace_separator=" ")
    parser.UseForeignDTD(False)
    semantic_err: str | None = None
    if valid_tags or valid_ids or "<" in text:

        def on_start(name: str, attrs: dict[str, str]) -> None:
            nonlocal semantic_err
            if semantic_err is not None:
                return
            local = name.split(" ")[-1]
            if local == "root":
                return
            if valid_tags and local not in valid_tags:
                semantic_err = f"unknown DocBook element <{local}>"
                return
            for attr_name, attr_val in attrs.items():
                attr_local = attr_name.split(" ")[-1]
                if attr_local in ("href", "url") and any(ch.isspace() for ch in attr_val):
                    semantic_err = f"whitespace in {attr_local} URI: {attr_val!r}"
                    return
                if valid_ids and attr_local == "linkend" and attr_val not in valid_ids:
                    semantic_err = f"unknown linkend ID {attr_val!r}"
                    return

        parser.StartElementHandler = on_start
    try:
        parser.Parse(f"{doctype}{DOCBOOK_WRAPPER}{text}</root>", True)
    except xml.parsers.expat.ExpatError as exc:
        return xml.parsers.expat.ErrorString(exc.code)
    return semantic_err


def iter_msgstr_blocks(lines: list[str]):
    in_msgstr = False
    in_msgid = False
    is_header = False
    has_msgctxt = False
    start = 0
    end = 0
    keyword = "msgstr"
    parts: list[str] = []
    parse_error: str | None = None

    def flush():
        if in_msgstr and not is_header:
            text = "".join(parts)
            if text or parse_error is not None:
                yield MsgstrBlock(start=start, end=end, keyword=keyword, text=text, parse_error=parse_error)

    for idx, raw in enumerate(lines):
        line = raw.strip()
        if not line or line.startswith("#"):
            yield from flush()
            in_msgstr = False
            in_msgid = False
            parts = []
            parse_error = None
            if not line:
                has_msgctxt = False
                is_header = False
            continue
        if line.startswith("msgctxt "):
            yield from flush()
            in_msgstr = False
            in_msgid = False
            has_msgctxt = True
            parts = []
            parse_error = None
        elif line.startswith("msgid "):
            yield from flush()
            in_msgstr = False
            in_msgid = True
            _, _, lit = line.partition(" ")
            try:
                val = json.loads(lit.lstrip())
            except json.JSONDecodeError:
                val = line
            is_header = not has_msgctxt and val == ""
            parts = []
            parse_error = None
        elif line.startswith("msgid_plural "):
            yield from flush()
            in_msgstr = False
            in_msgid = False
            is_header = False
            parts = []
            parse_error = None
        elif (match := MSGSTR_RE.match(line)) is not None:
            yield from flush()
            in_msgstr = True
            in_msgid = False
            start = idx
            end = idx + 1
            keyword = match.group(1)
            parse_error = None
            try:
                parts = [json.loads(match.group(2).lstrip())]
            except json.JSONDecodeError:
                parts = []
                parse_error = "invalid PO string"
        elif line.startswith('"'):
            if in_msgstr:
                end = idx + 1
                if parse_error is None:
                    try:
                        parts.append(json.loads(line))
                    except json.JSONDecodeError:
                        parts = []
                        parse_error = "invalid PO string"
            else:
                try:
                    val = json.loads(line)
                except json.JSONDecodeError:
                    if in_msgid:
                        is_header = False
                    continue
                if in_msgid and val:
                    is_header = False
        elif in_msgstr and parse_error is not None:
            end = idx + 1
        else:
            yield from flush()
            in_msgstr = False
            in_msgid = False
            parts = []
            parse_error = None
    yield from flush()


def iter_msgstrs(path: Path, errors: list[str]):
    lines = path.read_text(encoding="utf-8").splitlines()
    for block in iter_msgstr_blocks(lines):
        if block.parse_error is not None:
            errors.append(f"{path}:{block.start + 1}: {block.parse_error}")
        elif block.text:
            yield block.start + 1, block.text


def validate_po_files(
    paths: list[Path],
    doctype: str,
    valid_tags: frozenset[str] | None,
    valid_ids: frozenset[str] | None = None,
) -> list[str]:
    errors: list[str] = []
    for path in paths:
        if not path.is_file():
            errors.append(f"{path}:1: file not found")
            continue
        for lineno, text in iter_msgstrs(path, errors):
            err = check_xml_fragment(text, doctype, valid_tags, valid_ids)
            if err:
                errors.append(f"{path}:{lineno}: {err}")
    return errors


def sanitize_po_file(
    input_path: Path,
    output_path: Path,
    doctype: str,
    valid_tags: frozenset[str] | None,
    valid_ids: frozenset[str] | None = None,
) -> int:
    lines = input_path.read_text(encoding="utf-8").splitlines(keepends=True)
    out_lines = list(lines)
    to_drop: list[tuple[MsgstrBlock, str]] = []
    for block in iter_msgstr_blocks(lines):
        err = block.parse_error or check_xml_fragment(block.text, doctype, valid_tags, valid_ids)
        if err is not None:
            print(
                f"WARNING: {input_path}:{block.start + 1}: dropping invalid XML translation (falling back to English): {err}",
                file=sys.stderr,
            )
            to_drop.append((block, err))
    for block, _err in reversed(to_drop):
        out_lines[block.start:block.end] = [f'{block.keyword} ""\n']
    output_path.write_text("".join(out_lines), encoding="utf-8")
    return len(to_drop)


def parse_args(argv: list[str]) -> argparse.Namespace:
    default_doc = Path(__file__).resolve().parents[2] / "doc"
    parser = argparse.ArgumentParser(description="Validate or sanitize DocBook XML in .po translation files.")
    parser.add_argument("--doc-dir", type=Path, default=default_doc, help="Path to DocBook XML source directory")
    parser.add_argument(
        "--sanitize",
        nargs=2,
        metavar=("INPUT_PO", "OUTPUT_PO"),
        help="Write a sanitized copy of INPUT_PO to OUTPUT_PO, dropping broken XML translations to English",
    )
    parser.add_argument("files", nargs="*", help="PO files to validate in check mode")
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    doc_dir = args.doc_dir
    doctype = load_doctype(doc_dir / "postgis.xml")
    valid_tags = load_valid_tags(doc_dir)
    valid_ids = load_valid_ids(doc_dir)

    if args.sanitize is not None:
        input_path = Path(args.sanitize[0])
        output_path = Path(args.sanitize[1])
        sanitize_po_file(input_path, output_path, doctype, valid_tags, valid_ids)
        return 0

    paths = [Path(arg) for arg in args.files] if args.files else sorted((doc_dir / "po").glob("*/*.po"))
    if not paths:
        print("no PO files found", file=sys.stderr)
        return 1

    errors = validate_po_files(paths, doctype, valid_tags, valid_ids)
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        return 1

    print(f"OK: {len(paths)} PO file(s) passed XML check")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
