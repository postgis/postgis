#!/usr/bin/env python3
"""Unit tests for utils/docs/check_po_xml.py covering historical PO failure modes."""

from __future__ import annotations

from contextlib import redirect_stderr
import io
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

DOCS_UTILS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = Path(__file__).resolve().parents[3]
if str(DOCS_UTILS_DIR) not in sys.path:
    sys.path.insert(0, str(DOCS_UTILS_DIR))

import check_po_xml  # noqa: E402


SAMPLE_PO = """msgid ""
msgstr ""
"Content-Type: text/plain; charset=UTF-8\\n"

msgid "Valid <emphasis>text</emphasis> &amp; more."
msgstr "Верный <emphasis>текст</emphasis> &amp; ещё."

msgid "Link to <link xlink:href=\\"https://example.com\\">docs</link>."
msgstr "Ссылка <link xlink:href=«https://example.com»>docs</link>."

msgid "Right quote <link xlink:href=\\"https://example.com\\">docs</link>."
msgstr "Кавычка <link xlink:href=”https://example.com”>docs</link>."

msgid "Version < 3.6.0 check."
msgstr "Версия <3.6.0 проверка."

msgid "Entity &last_release_version; ref."
msgstr "Версия &last_release_version ; ref."

msgid "Spaced leading entity &last_release_version;."
msgstr "Версия & last_release_version; ref."

msgid "Translated entity &last_release_version;."
msgstr "Версия &последняя_версия; ref."

msgid "Closing <emphasis>tag</emphasis>."
msgstr "Закрытие <emphasis>тега<emphasis>."

msgid "Keep <emphasis>known</emphasis> tag."
msgstr "Неизвестный <ссылка>тег</ссылка>."

msgid "URI nbsp <link xlink:href=\\"http://example.com\\">link</link>."
msgstr "Пробел <link xlink:href=\\"http\u202f://example.com\\">ссылка</link>."

msgid "Bad linkend <xref linkend=\\"ST_Buffer\\"/>."
msgstr "Ссылка <xref linkend=\\"ST_Несуществующая\\"/>."

#, fuzzy
msgid "Fuzzy <xref linkend=\\"ST_Buffer\\"/> ref."
msgstr "Нечёткий <link xlink:href=«bad»>ссылка</link>."

msgid "Broken PO quote <emphasis>one</emphasis>."
msgstr "Неэкранированная <link xlink:href="https://bad.example">кавычка</link>."

msgid "Unterminated PO <emphasis>two</emphasis>."
msgstr "Незакрытая строка

msgid "Keep trailing <literal>ok</literal>."
msgstr "Хвост <literal>нормальный</literal>."
"""


class CheckPoXmlTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.doc_dir = REPO_ROOT / "doc"
        cls.doctype = check_po_xml.load_doctype(cls.doc_dir / "postgis.xml")
        cls.valid_tags = check_po_xml.load_valid_tags(cls.doc_dir)
        cls.valid_ids = check_po_xml.load_valid_ids(cls.doc_dir)

    def test_validate_and_sanitize_preserves_valid_and_drops_broken(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            src = tmp_dir / "test.po"
            dst = tmp_dir / "sanitized.po"
            src.write_text(SAMPLE_PO, encoding="utf-8")

            errors = check_po_xml.validate_po_files([src], self.doctype, self.valid_tags, self.valid_ids)
            self.assertEqual(len(errors), 13, errors)
            self.assertTrue(any("mismatched tag" in e for e in errors))
            self.assertTrue(any("undefined entity" in e for e in errors))
            self.assertTrue(any("unknown DocBook element <ссылка>" in e for e in errors))
            self.assertTrue(any("whitespace in href URI" in e for e in errors))
            self.assertTrue(any("unknown linkend ID 'ST_Несуществующая'" in e for e in errors))
            self.assertEqual(sum(1 for e in errors if "invalid PO string" in e), 2, errors)

            stderr_buf = io.StringIO()
            with redirect_stderr(stderr_buf):
                dropped = check_po_xml.sanitize_po_file(src, dst, self.doctype, self.valid_tags, self.valid_ids)

            self.assertEqual(dropped, 13)
            self.assertIn("falling back to English", stderr_buf.getvalue())
            self.assertEqual(check_po_xml.validate_po_files([dst], self.doctype, self.valid_tags, self.valid_ids), [])

            out_text = dst.read_text(encoding="utf-8")
            self.assertIn('msgstr "Верный <emphasis>текст</emphasis> &amp; ещё."', out_text)
            self.assertIn('msgstr "Хвост <literal>нормальный</literal>."', out_text)
            for bad in ("«https://example.com»", "<3.6.0", "&last_release_version ;", "& last_release_version;", "<ссылка>", "http\u202f://example.com", "ST_Несуществующая", "bad.example", "Незакрытая строка"):
                self.assertNotIn(bad, out_text)

    def test_po2xml_produces_valid_xml_from_sanitized_po(self) -> None:
        po2xml = shutil.which("po2xml")
        if po2xml is None:
            self.skipTest("po2xml not installed")
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            xml_in = tmp_dir / "manual.xml"
            po_in = tmp_dir / "manual.po"
            po_clean = tmp_dir / "manual.sanitized.po"

            xml_in.write_text(
                '<?xml version="1.0" encoding="UTF-8"?>\n'
                '<book xmlns="http://docbook.org/ns/docbook" xmlns:xlink="http://www.w3.org/1999/xlink">'
                '<para>Valid <emphasis>text</emphasis> &amp; more.</para>'
                '<para>Link to <link xlink:href="https://example.com">docs</link>.</para>'
                '<para>Bad linkend <xref linkend="ST_Buffer"/>.</para>'
                '<para>Fuzzy <xref linkend="ST_Buffer"/> ref.</para>'
                '<para>Broken PO quote <emphasis>one</emphasis>.</para>'
                '<para>Unterminated PO <emphasis>two</emphasis>.</para>'
                '<para>Keep trailing <literal>ok</literal>.</para>'
                "</book>\n",
                encoding="utf-8",
            )
            po_in.write_text(SAMPLE_PO, encoding="utf-8")

            with redirect_stderr(io.StringIO()):
                check_po_xml.sanitize_po_file(po_in, po_clean, self.doctype, self.valid_tags, self.valid_ids)

            res = subprocess.run([po2xml, str(xml_in), str(po_clean)], capture_output=True, text=True, check=True)
            normalized = " ".join(res.stdout.split())
            self.assertIn("Верный", res.stdout)
            self.assertIn("Хвост", res.stdout)
            self.assertIn('xlink:href="https://example.com"', res.stdout)
            self.assertIn('Bad linkend <xref linkend="ST_Buffer"/>', res.stdout)
            self.assertIn("Fuzzy <xref", res.stdout)
            self.assertIn("Broken PO quote <emphasis", normalized)
            self.assertIn("Unterminated PO <emphasis", normalized)
            import xml.etree.ElementTree as ET
            ET.fromstring(res.stdout)

    def test_sanitize_multiple_multiline_blocks_does_not_shift_offsets(self) -> None:
        po_src = (
            'msgid ""\n'
            'msgstr ""\n'
            '"Content-Type: text/plain; charset=UTF-8\\n"\n\n'
            'msgid "First"\n'
            'msgstr ""\n'
            '"Многострочный первый <emphasis>сломанный"\n'
            '" блок</para>"\n\n'
            'msgid "Second"\n'
            'msgstr ""\n'
            '"Многострочный второй <link xlink:href=«bad»>"\n'
            '"блок</link>"\n\n'
            'msgid "Third"\n'
            'msgstr ""\n'
            '"Третий <emphasis>нормальный</emphasis> "\n'
            '"перевод"\n'
        )
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "multi.po"
            dst = Path(tmp) / "multi.clean.po"
            src.write_text(po_src, encoding="utf-8")
            with redirect_stderr(io.StringIO()):
                dropped = check_po_xml.sanitize_po_file(src, dst, self.doctype, self.valid_tags, self.valid_ids)
            self.assertEqual(dropped, 2)
            self.assertEqual(check_po_xml.validate_po_files([dst], self.doctype, self.valid_tags, self.valid_ids), [])
            cleaned = dst.read_text(encoding="utf-8")
            self.assertIn('msgid "Second"\nmsgstr ""\n\nmsgid "Third"\nmsgstr ""\n"Третий <emphasis>нормальный</emphasis> "\n"перевод"', cleaned)


if __name__ == "__main__":
    unittest.main()
