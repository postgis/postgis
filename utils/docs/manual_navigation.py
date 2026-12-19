"""Index English source lines and Weblate searches for the manual's HTML chunks."""

from collections import Counter
import json
from pathlib import Path
import re
import sys
from urllib.parse import quote
from xml.etree import ElementTree as ET
from xml.parsers import expat


def catalog_messages(path):
    """Read singular source strings from the gettext template."""
    messages = {}
    parts = []
    for line in path.read_text(encoding="utf-8").splitlines() + [""]:
        if line.startswith("msgid "):
            parts = [json.loads(line[6:])]
        elif parts and line.startswith('"'):
            parts.append(json.loads(line))
        elif parts:
            source = "".join(parts)
            if source:
                messages[" ".join(source.split())] = source
            parts = []
    return messages


def source_tree(path):
    builder = ET.TreeBuilder()
    lines, files, references = {}, {}, []
    parser = expat.ParserCreate()
    parser.UseForeignDTD(True)
    parser.CharacterDataHandler = builder.data
    parser.EndElementHandler = builder.end

    def start(tag, attrs):
        lines[builder.start(tag, attrs)] = parser.CurrentLineNumber

    def entity(name, parameter, _value, _base, system, _public, _notation):
        if not parameter and system and re.fullmatch(r"[\w-]+\.xml", system):
            files[name] = system

    def skipped(name, parameter):
        if not parameter:
            references.append(name)
            builder.data(f"&{name};")

    # Keep literal and undefined entity references without loading a DTD or
    # opening external entities. Expat reports declared external refs here.
    def default(text):
        if re.fullmatch(r"&[\w.-]+;", text):
            skipped(text[1:-1], False)

    parser.StartElementHandler = start
    parser.EntityDeclHandler = entity
    parser.DefaultHandler = default
    parser.SkippedEntityHandler = skipped
    with path.open("rb") as source:
        parser.ParseFile(source)
    return builder.close(), lines, files, references


def catalog_match(element, catalog):
    if element is None or (not len(element) and not element.text):
        return ""
    # Use the readable text to screen out labels like "Basic" and formulas.
    prose = " ".join("".join(element.itertext()).split())
    if len(prose) < 8 or not prose[0].isalpha():
        return ""
    # Keep inline markup and named entity spelling as used in the POT.
    content = ET.tostring(element, encoding="unicode", method="xml")
    content = content.partition(">")[2].rsplit("</", 1)[0]
    content = re.sub(r"&amp;([\w.-]+;)", r"&\1", content).replace(" />", "/>")
    content = " ".join(content.split())
    # xml2pot sometimes retains the outer element. Query the full original msgid.
    wrapped = f"<{element.tag}>{content}</{element.tag}>"
    return catalog.get(content) or catalog.get(wrapped, "")


def exact_query(source):
    if not source or any(c in source for c in "\\\r\n\t"):
        return ""
    for delimiter in ('"', "'"):
        if delimiter not in source:
            return quote(f"source:={delimiter}{source}{delimiter}", safe="")
    return ""


def build_index(directory):
    catalog = catalog_messages(directory / "po/templates/postgis-manual.pot")
    book = directory / "postgis.xml"
    root, lines, files, references = source_tree(book)
    trees = [(book, root, lines)]
    seen = {book.name}
    for name in references:
        if name in files and files[name] not in seen:
            seen.add(files[name])
            path = directory / files[name]
            root, lines, _, includes = source_tree(path)
            trees.append((path, root, lines))
            references.extend(includes)

    pages = {}
    occurrences = Counter()
    for path, root, lines in trees:
        parents = {child: parent for parent in root.iter() for child in parent}
        for node in root.iter():
            if node.tag == "book":
                page_id = "index"
            elif node.tag in {"chapter", "appendix", "refentry"}:
                page_id = node.get("xml:id")
            else:
                continue
            if not page_id:
                continue

            if node.tag == "refentry":
                title = node.find("refnamediv/refpurpose")
                paragraphs = node.findall("refsection/para")
            else:
                title = node.find("title")
                paragraphs = node.findall("para") + node.findall("info/abstract/para")
            primary = catalog_match(title, catalog)
            body = [catalog_match(p, catalog) for p in paragraphs if not p.get("role")]
            ancestors = []
            parent = parents.get(node)
            while parent is not None:
                if parent.tag == "section":
                    ancestors.append(catalog_match(parent.find("title"), catalog))
                parent = parents.get(parent)
            occurrences.update({primary, *body} - {""})
            if page_id in pages:
                raise ValueError(f"Duplicate manual page: {page_id} in {path}")
            pages[page_id] = (path.name, lines[node], primary, body, ancestors)

    result = ET.Element("pages")
    for page_id, (file, line, primary, body, ancestors) in pages.items():
        page = ET.SubElement(result, "page", id=page_id, file=file, line=str(line))
        distinct = [text for text in [primary, *body] if occurrences[text] == 1]
        # A shared refpurpose is still a real translation unit on this page.
        # Use the enclosing section only when the page has no usable entry.
        for options, section in (([*distinct, primary], False), (ancestors, True)):
            query = next((query for source in options if (query := exact_query(source))), "")
            if query:
                page.set("query", query)
                if section:
                    page.set("section", "true")
                break
    return result


if __name__ == "__main__":
    ET.ElementTree(build_index(Path(sys.argv[1]))).write(
        sys.stdout.buffer, encoding="utf-8", xml_declaration=True
    )
