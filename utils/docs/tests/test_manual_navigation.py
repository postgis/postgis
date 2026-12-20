import sys
import tempfile
import unittest
from pathlib import Path
from textwrap import dedent
from urllib.parse import unquote
from xml.etree import ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from manual_navigation import add_languages, build_index


class TestManualLanguages(unittest.TestCase):
    def test_uses_enabled_translations_and_their_publication_settings(self):
        with tempfile.TemporaryDirectory() as temp:
            doc = Path(temp)
            for locale, suffix in (("pt_BR", "br"), ("nl", "nl"), ("be", "be"), ("unused", "unused")):
                folder = doc / "po" / locale
                folder.mkdir(parents=True)
                custom = "XML_LANG = pt-BR\n" if locale == "pt_BR" else ""
                (folder / "Makefile.in").write_text(f"DOCSUFFIX=-{suffix}\n{custom}")
                (folder / "postgis-manual.po").write_text('msgid ""\nmsgstr ""\n')
            (doc / "po/pt_BR/postgis-manual.po").write_text(
                'msgid ""\nmsgstr ""\n'
                '"Language-Team: Portuguese (Brazil) <https://weblate.osgeo.org/projects/"\n'
                '"postgis/postgis-manual/pt_BR/>\\n"\n'
            )

            def entries(*translations):
                index = ET.Element("pages")
                add_languages(index, doc, translations)
                return [(l.get("dir"), l.get("tag"), l.get("weblate"), l.text)
                        for l in index.findall("languages/language")]

            english = ("en", "en", "en", "English")
            brazil = ("br", "pt-BR", "pt_BR", "Portuguese (Brazil)")
            dutch = ("nl", "nl", "nl", "nl")
            self.assertEqual(entries("pt_BR"), [english, brazil])
            self.assertEqual(entries("pt_BR", "nl"), [english, dutch, brazil])
            self.assertEqual(entries("nl"), [english, dutch])
            self.assertEqual(entries("be"), [english, ("be", "be", "be", "беларуская")])


class TestManualNavigation(unittest.TestCase):
    def index(self, files, messages):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            pot = directory / "po/templates/postgis-manual.pot"
            pot.parent.mkdir(parents=True)
            pot.write_text(dedent(messages).lstrip(), encoding="utf-8")
            for name, source in files.items():
                (directory / name).write_text(dedent(source).lstrip(), encoding="utf-8")
            return {page.get("id"): page.attrib for page in build_index(directory)}

    def test_indexes_only_included_sources_with_original_opening_lines(self):
        rows = self.index({
            "postgis.xml": """\
                <!DOCTYPE book SYSTEM "unreachable.dtd" [
                  <!ENTITY intro SYSTEM "intro.xml">
                  <!ENTITY unused SYSTEM "unused.xml">
                  <!ENTITY outside SYSTEM "../outside.xml">
                ]>
                <book><title>PostGIS Manual</title>&intro;&outside;</book>
            """,
            "intro.xml": """\
                <chapter xml:id="intro">
                  <title>Getting Started</title>
                  <para>Updated for &version;.</para>
                </chapter>
            """,
            "unused.xml": "<bad",
        }, """\
            msgid "Getting Started"
            msgstr ""
        """)

        self.assertEqual(set(rows), {"index", "intro"})
        self.assertEqual(rows["index"], {"id": "index", "file": "postgis.xml", "line": "6"})
        self.assertEqual(rows["intro"]["line"], "1")
        self.assertEqual(rows["intro"]["query"], "source%3A%3D%22Getting%20Started%22")

    def test_prefers_distinct_messages_and_falls_back_to_section(self):
        rows = self.index({
            "postgis.xml": """\
                <!DOCTYPE book SYSTEM "unreachable.dtd" [
                  <!ENTITY reference SYSTEM "reference.xml">
                  <!ENTITY types SYSTEM "types.xml">
                ]>
                <book><title>PostGIS Manual</title>&reference;</book>
            """,
            "reference.xml": """\
                <chapter xml:id="reference"><title>Function Reference</title>&types;</chapter>
            """,
            "types.xml": """\
                <section>
                  <title>Geometry Types</title>
                  <refentry xml:id="uni"><refnamediv>
                    <refpurpose>Returns <varname>géométrie</varname> values.</refpurpose>
                  </refnamediv></refentry>
                  <refentry xml:id="duplicate_a"><refnamediv>
                    <refpurpose>Returns a geometry.</refpurpose>
                  </refnamediv><refsection>
                    <para role="availability">Available in version 2.0.</para>
                    <para>Builds a geometry from the given coordinates.</para>
                  </refsection></refentry>
                  <refentry xml:id="duplicate_b"><refnamediv>
                    <refpurpose>Returns a geometry.</refpurpose>
                  </refnamediv></refentry>
                  <refentry xml:id="new"><refnamediv>
                    <refpurpose>New text not yet in the catalog.</refpurpose>
                  </refnamediv></refentry>
                </section>
            """,
        }, """\
            msgid "Geometry Types"
            msgstr ""

            msgid ""
            "Returns <varname>géométrie</varname> "
            "values."
            msgstr ""

            msgid "Returns a geometry."
            msgstr ""

            msgid "Available in version 2.0."
            msgstr ""

            msgid "Builds a geometry from the given coordinates."
            msgstr ""
        """)

        self.assertEqual(rows["uni"]["file"], "types.xml")
        self.assertEqual(rows["uni"]["line"], "3")
        self.assertEqual(
            unquote(rows["uni"]["query"]),
            'source:="Returns <varname>géométrie</varname> values."',
        )
        self.assertEqual(
            unquote(rows["duplicate_a"]["query"]),
            'source:="Builds a geometry from the given coordinates."',
        )
        self.assertEqual(unquote(rows["duplicate_b"]["query"]), 'source:="Returns a geometry."')
        self.assertEqual(unquote(rows["new"]["query"]), 'source:="Geometry Types"')
        self.assertNotIn("section", rows["duplicate_b"])
        self.assertEqual(rows["new"]["section"], "true")

    def test_long_description_stays_on_the_page(self):
        purpose = "Returns the closest value in the given raster band. " * 4
        purpose = purpose.strip()
        rows = self.index({
            "postgis.xml": f'<book><refentry xml:id="r"><refnamediv><refpurpose>{purpose}</refpurpose>'
                           '</refnamediv></refentry></book>'
        }, f'msgid "{purpose}"')
        self.assertEqual(unquote(rows["r"]["query"]), f'source:="{purpose}"')

    def test_preserves_wrappers_markup_and_query_quoting(self):
        rows = self.index({
            "postgis.xml": """\
                <book><title>PostGIS Manual</title>
                  <section><title>Basic</title>
                    <refentry xml:id="wrapped"><refnamediv>
                      <refpurpose>Reads &lt;tag&gt; with a <xref linkend="ref"/>.</refpurpose>
                    </refnamediv></refentry>
                    <refentry xml:id="body"><refsection>
                      <para>Returns a geometry from the given coordinates.</para>
                    </refsection></refentry>
                    <refentry xml:id="unquotable"><refnamediv>
                      <refpurpose>The user's "tag" from input.</refpurpose>
                    </refnamediv></refentry>
                  </section>
                </book>
            """,
        }, r"""
            msgid ""
            "<refpurpose>Reads &lt;tag&gt; with a "
            "<xref linkend=\"ref\"/>.</refpurpose>"
            msgstr ""

            msgid "<para>Returns a geometry from the given coordinates.</para>"
            msgstr ""

            msgid "The user's \"tag\" from input."
            msgstr ""

            msgid "Basic"
            msgstr ""
        """)

        self.assertEqual(
            unquote(rows["wrapped"]["query"]),
            """source:='<refpurpose>Reads &lt;tag&gt; with a <xref linkend="ref"/>.</refpurpose>'""",
        )
        self.assertEqual(
            unquote(rows["body"]["query"]),
            'source:="<para>Returns a geometry from the given coordinates.</para>"',
        )
        self.assertNotIn("query", rows["unquotable"])
        self.assertNotIn("section", rows["unquotable"])


if __name__ == "__main__":
    unittest.main()
