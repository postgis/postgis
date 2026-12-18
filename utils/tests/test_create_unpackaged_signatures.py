#!/usr/bin/env python3
"""Exercise multiline routine signatures in unpackaged conversion."""

import pathlib
import subprocess
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "create_unpackaged.pl"


class RoutineSignatures(unittest.TestCase):
    def test_nested_defaults_and_following_arguments(self):
        sql = """\
CREATE OR REPLACE PROCEDURE example(
 a integer DEFAULT greatest(1, 2),
 b text DEFAULT 'a,b'
) LANGUAGE plpgsql AS $$ BEGIN NULL; END $$;
CREATE OR REPLACE FUNCTION another(
 a integer DEFAULT greatest(3, 4),
 b text DEFAULT 'c,d'
) RETURNS integer LANGUAGE sql AS $$ SELECT 1 $$;
"""
        result = subprocess.run(
            ["perl", str(SCRIPT), "postgis"], input=sql, text=True,
            capture_output=True, check=True,
        ).stdout
        normalized = " ".join(result.split())
        self.assertIn("'example ( a integer , b text )'", normalized)
        self.assertIn("'another ( a integer , b text )'", normalized)
        self.assertIn("p.prokind", result)
        self.assertIn("WHEN 'p' THEN 'PROCEDURE'", result)
        self.assertIn("WHEN 'a' THEN 'AGGREGATE'", result)
        self.assertIn("ALTER %s %s OWNER TO %I", result)

    def test_same_line_body_is_not_part_of_signature(self):
        sql = "CREATE PROCEDURE sample(a int) LANGUAGE SQL AS $$ SELECT greatest(1,2) $$;\n"
        result = subprocess.run(
            ["perl", str(SCRIPT), "postgis"], input=sql, text=True,
            capture_output=True, check=True,
        ).stdout
        self.assertIn("'sample (a int)'", result)
        self.assertNotIn("sample (a int) LANGUAGE", result)
        with tempfile.NamedTemporaryFile(mode="w", suffix=".sql") as source:
            source.write(sql)
            source.flush()
            uninstall = subprocess.run(
                ["perl", str(SCRIPT.with_name("create_uninstall.pl")), source.name, "3.8"],
                text=True, capture_output=True, check=True,
            ).stdout
        self.assertIn("DROP PROCEDURE IF EXISTS sample (a int);", uninstall)

    def test_is_default_quoted_parens_and_inline_comments(self):
        sql = """\
CREATE OR REPLACE FUNCTION quoted_and_commented(
 is_default boolean DEFAULT false, -- note with ) and 'unclosed
 label text DEFAULT '(a)'
) RETURNS boolean LANGUAGE sql AS $$ SELECT true $$;
CREATE OR REPLACE PROCEDURE proc_quoted_and_commented(
 is_default boolean, -- another ) comment
 label text DEFAULT 'it''s ) ok'
) LANGUAGE plpgsql AS $$ BEGIN NULL; END $$;
"""
        result = subprocess.run(
            ["perl", str(SCRIPT), "postgis"], input=sql, text=True,
            capture_output=True, check=True,
        ).stdout
        normalized = " ".join(result.split())
        self.assertIn("'quoted_and_commented ( is_default boolean , label text )'", normalized)
        self.assertIn("'proc_quoted_and_commented ( is_default boolean, label text )'", normalized)
        with tempfile.NamedTemporaryFile(mode="w", suffix=".sql") as source:
            source.write(sql)
            source.flush()
            uninstall = subprocess.run(
                ["perl", str(SCRIPT.with_name("create_uninstall.pl")), source.name, "3.8"],
                text=True, capture_output=True, check=True,
            ).stdout
        norm_uninst = " ".join(uninstall.split())
        self.assertIn("DROP FUNCTION IF EXISTS quoted_and_commented ( is_default boolean , label text );", norm_uninst)
        self.assertIn("DROP PROCEDURE IF EXISTS proc_quoted_and_commented ( is_default boolean, label text );", norm_uninst)

    def test_incomplete_signature_fails(self):
        result = subprocess.run(
            ["perl", str(SCRIPT), "postgis"],
            input="CREATE PROCEDURE broken(\n a integer\n", text=True,
            capture_output=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unexpected end of input", result.stderr)


if __name__ == "__main__":
    unittest.main()
