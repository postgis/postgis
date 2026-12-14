import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_news_entries import check_blank_list, check_credit, check_layout, check_ticket


class EntryRules(unittest.TestCase):
    def test_ticket_reference(self):
        self.assertFalse(check_ticket([" - #1234, Fix (Name)"]))
        self.assertTrue(check_ticket([" - Fix (Name)"]))

    def test_single_credit_group(self):
        self.assertFalse(check_credit([" - #1234, Fix (Name)"]))
        self.assertTrue(check_credit([" - #1234, Fix (reported by Name) (fixed by Other)"]))
        self.assertTrue(check_credit([" - #1234, Fix ST_Foo(Name)"]))
        self.assertTrue(check_credit([" - #1234, Fix without credit"]))

    def test_parentheses_outside_the_credit_group(self):
        self.assertFalse(check_credit([" - #1234, Faster (87 s to 0.1 s) on wide strips (Name)"]))
        self.assertFalse(check_credit([" - #1234, Fix ST_Foo(record) (Name)"]))
        self.assertFalse(check_credit([
            " - #1234, Fix (reported by A / AUEB (Athens University of Economics",
            "          and Business); fixed by B)",
        ]))

    def test_slash_marks_affiliation(self):
        entry = [
            " - #1048, Add raster aggregates",
            "          (reported by Bborie Park / Pierre Racine; fixed by",
            "          Darafei Praliaskouski)",
        ]
        self.assertIn("comma", check_credit(entry)[0])
        entry[1] = entry[1].replace(" / ", ", ")
        self.assertFalse(check_credit(entry))

    def test_unlisted_affiliation_keeps_duplicate_check(self):
        self.assertFalse(check_credit([" - #1048, Fix (Alice / Example Institute, Bob)"]))
        self.assertIn("more than once", check_credit([
            " - #1048, Fix (Alice / Example Institute, Alice)",
        ])[0])
        self.assertTrue(check_credit([" - #1048, Fix (Alice / )"]))

    def test_reporter_and_fixer_credit(self):
        self.assertFalse(check_credit([" - #1234, Fix (reported by Reporter; fixed by Author)"]))
        self.assertTrue(check_credit([" - #1234, Fix (reported by Reporter)"]))
        self.assertFalse(check_credit([" - #1234, Add (requested by Asker; implemented by Author)"]))
        self.assertTrue(check_credit([" - #1234, Add (requested by Asker; fixed by Author)"]))

    def test_duplicate_person(self):
        self.assertTrue(check_credit([" - #1234, Fix (Name, Name)"]))
        self.assertFalse(check_credit([" - #1234, Fix (Name, Other)"]))

    def test_line_length(self):
        self.assertFalse(check_layout([" - #1, Fix (Name)"]))
        self.assertTrue(check_layout([" - #1, " + "x" * 80 + " (Name)"]))

    def test_continuation_indent(self):
        self.assertFalse(check_layout([" - #1, Fix (Name)", "          details"]))
        self.assertTrue(check_layout([" - #1, Fix (Name)", "   details"]))

    def test_blank_inside_entry_list(self):
        self.assertFalse(check_blank_list([" - one", " - two"]))
        self.assertTrue(check_blank_list([" - one", "", " - two"]))


if __name__ == "__main__":
    unittest.main()
