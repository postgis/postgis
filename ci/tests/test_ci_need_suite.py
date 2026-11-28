from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ci_need_suite


class NeedForSuiteTest(unittest.TestCase):
    def test_dist_runs_for_release_relevant_inputs(self):
        for path in (
            "liblwgeom/lwgeom.c",
            "postgis/geography.sql.in",
            "doc/reference_constructor.xml",
            "make_dist.sh",
            "regress/core/affine.sql",
            "utils/docs/check_news.sh",
            "doc/xsl/postgis_gardentest.sql.xsl",
            "spatial_ref_sys.sql",
            ".woodpecker/dist.yml",
        ):
            with self.subTest(path=path):
                need, reason = ci_need_suite.need_for_suite(
                    [path],
                    "dist",
                    "",
                    "none",
                )

                self.assertTrue(need)
                self.assertIn(path, reason)

    def test_dist_skips_unrelated_pull_request_inputs(self):
        need, reason = ci_need_suite.need_for_suite(
            ["NEWS", "AGENTS.md", "doc/development/testing/ci-gating.md"],
            "dist",
            "",
            "none",
        )

        self.assertFalse(need)
        self.assertEqual("no source distribution input changed", reason)


if __name__ == "__main__":
    unittest.main()
