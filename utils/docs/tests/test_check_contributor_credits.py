#!/usr/bin/env python3

import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock


sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from check_contributor_credits import (
    CreditValidationError,
    news_non_person_attribution_names,
    normalized_name,
    credit_list_issues,
    fix_credit_lists,
    split_news_people,
    validate,
)


CREDITS_TEMPLATE = """\
<chapter xmlns="http://docbook.org/ns/docbook"
         xmlns:xlink="http://www.w3.org/1999/xlink"
         xml:id="postgis_credits">
  <section xml:id="psc"><variablelist>{terms}</variablelist></section>
  <section xml:id="credits_core_present"><variablelist/></section>
  <section xml:id="credits_core_past"><variablelist/></section>
  <section xml:id="credits_other_contributors">
    <simplelist>{members}</simplelist>
  </section>
</chapter>
"""


class ContributorCreditFixture:
    def __init__(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.repo = Path(self.temporary_directory.name)
        (self.repo / "doc").mkdir()
        self.git("init", "--initial-branch=main")
        self.git("config", "gc.auto", "0")
        self.git("config", "maintenance.auto", "false")
        self.git("config", "user.name", "Fixture Committer")
        self.git("config", "user.email", "committer@example.com")

    def close(self):
        self.temporary_directory.cleanup()

    def git(self, *args, env=None):
        subprocess.run(
            ["git", *args],
            cwd=self.repo,
            env=env,
            check=True,
            text=True,
            capture_output=True,
        )

    def write_credits(self, *names):
        members = "".join(f"<member>{name}</member>" for name in names)
        (self.repo / "doc" / "credits.xml").write_text(
            CREDITS_TEMPLATE.format(terms="", members=members),
            encoding="utf-8",
        )

    def write_news(self, current_credit="Bob News"):
        (self.repo / "NEWS").write_text(
            textwrap.dedent(
                f"""\
                PostGIS 9.9.0dev
                2099/xx/xx

                * Enhancements *

                 - Add a fixture ({current_credit})

                PostGIS 9.8.0
                2025/01/01

                 - Historical syntax note (--without-fixture)
                """
            ),
            encoding="utf-8",
        )

    def initial_commit(
        self,
        *credits,
        mailmap=True,
        message="fixture",
        mailmap_entries="",
        news_credit="Bob News",
    ):
        self.write_credits(*credits)
        self.write_news(news_credit)
        (self.repo / ".mailmap").write_text(
            (
                "Alice Example <alice@example.com> "
                "Alice Alias <alias@example.com>\n"
                + mailmap_entries
                if mailmap
                else ""
            ),
            encoding="utf-8",
        )
        self.git("add", ".")
        env = os.environ.copy()
        env.update(
            {
                "GIT_AUTHOR_NAME": "Alice Alias",
                "GIT_AUTHOR_EMAIL": "alias@example.com",
                "GIT_COMMITTER_NAME": "Fixture Committer",
                "GIT_COMMITTER_EMAIL": "committer@example.com",
            }
        )
        self.git("commit", "-m", message, env=env)


class ContributorCreditValidationTest(unittest.TestCase):
    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("contributor credit unit tests require git on PATH")
        patcher = mock.patch.dict(
            os.environ,
            {k: v for k, v in os.environ.items() if not k.startswith("GIT_")},
            clear=True,
        )
        patcher.start()
        self.addCleanup(patcher.stop)
        self.fixture = ContributorCreditFixture()

    def tearDown(self):
        self.fixture.close()

    def test_mailmapped_author_and_unreleased_news_credit_pass(self):
        self.fixture.initial_commit("Alice Example", "Bob News")
        result = validate(self.fixture.repo)
        self.assertEqual([], result.missing)
        self.assertEqual(1, result.git_authors)
        self.assertEqual(1, result.news_contributors)

    def test_credit_duplicate_and_order_are_reported_and_fix_is_idempotent(self):
        path = self.fixture.repo / "doc" / "credits.xml"
        path.write_text(
            '<chapter xmlns="http://docbook.org/ns/docbook" xmlns:xlink="http://www.w3.org/1999/xlink">\n'
            '<section xml:id="credits_other_contributors"><simplelist>\n'
            '<member>Bob Example</member>\n<member>Alice Example</member>\n'
            '<member>Bob Example</member>\n</simplelist></section></chapter>\n',
            encoding="utf-8",
        )
        self.assertTrue(any("duplicate person" in issue for issue in credit_list_issues(path)))
        self.assertTrue(any("out of order" in issue for issue in credit_list_issues(path)))
        fix_credit_lists(path)
        fixed = path.read_bytes()
        self.assertEqual([], credit_list_issues(path))
        fix_credit_lists(path)
        self.assertEqual(fixed, path.read_bytes())

    def test_richer_github_alias_is_kept_when_fixing_duplicate_person(self):
        path = self.fixture.repo / "doc" / "credits.xml"
        path.write_text(
            '<chapter xmlns="http://docbook.org/ns/docbook" xmlns:xlink="http://www.w3.org/1999/xlink">\n'
            '<section xml:id="credits_other_contributors"><simplelist>\n'
            '<member>Alice Example</member>\n'
            '<member><link xlink:href="https://github.com/alice-handle">@alice-handle</link> (GitHub user: Alice Example)</member>\n'
            '</simplelist></section></chapter>\n', encoding="utf-8")
        issues = credit_list_issues(path)
        duplicate = next(issue for issue in issues if "duplicate person" in issue)
        self.assertRegex(duplicate, r"lines \d+ and \d+")
        fix_credit_lists(path)
        fixed = path.read_text(encoding="utf-8")
        self.assertIn("https://github.com/alice-handle", fixed)
        self.assertNotIn("<member>Alice Example</member>", fixed)
        self.assertEqual([], credit_list_issues(path))

    def test_organization_duplicates_and_order_are_fixed(self):
        path = self.fixture.repo / "doc" / "credits.xml"
        path.write_text(
            '<chapter xmlns="http://docbook.org/ns/docbook">\n'
            '<section xml:id="credits_other_contributors"><variablelist><varlistentry>\n'
            '<term>Corporate Sponsors</term><listitem><para><itemizedlist>\n'
            '<listitem><simpara>Zulu Organization</simpara></listitem>\n'
            '<listitem><simpara>Alpha Organization</simpara></listitem>\n'
            '<listitem><simpara>Zulu Organization</simpara></listitem>\n'
            '</itemizedlist></para></listitem></varlistentry></variablelist></section></chapter>\n',
            encoding="utf-8",
        )
        issues = credit_list_issues(path)
        self.assertTrue(any("duplicate organization" in issue for issue in issues))
        self.assertTrue(any("out of order organization" in issue for issue in issues))
        fix_credit_lists(path)
        self.assertEqual([], credit_list_issues(path))

    def test_missing_git_author_fails(self):
        self.fixture.initial_commit("Bob News")
        result = validate(self.fixture.repo)
        self.assertEqual(["Alice Example"], [item.name for item in result.missing])

    def test_subdirectory_is_rejected_as_worktree_root(self):
        self.fixture.initial_commit("Alice Example", "Bob News")
        with self.assertRaisesRegex(CreditValidationError, "not the Git worktree root"):
            validate(self.fixture.repo / "doc")

    def test_missing_mailmap_alias_fails(self):
        self.fixture.initial_commit("Alice Example", "Bob News", mailmap=False)
        result = validate(self.fixture.repo)
        self.assertEqual(["Alice Alias"], [item.name for item in result.missing])

    def test_missing_unreleased_news_contributor_fails(self):
        self.fixture.initial_commit("Alice Example")
        result = validate(self.fixture.repo)
        self.assertEqual(["Bob News"], [item.name for item in result.missing])

    def test_missing_handle_only_news_contributor_fails(self):
        self.fixture.initial_commit("Alice Example", news_credit="public_handle")
        result = validate(self.fixture.repo)
        self.assertEqual(["public_handle"], [item.name for item in result.missing])

    def test_partial_name_github_credit_is_an_explicit_alias(self):
        self.fixture.initial_commit(
            (
                '<link xlink:href="https://github.com/alice-handle">'
                "@alice-handle</link> (GitHub user: Alice Example)"
            ),
            news_credit="alice-handle",
        )
        result = validate(self.fixture.repo)
        self.assertEqual([], result.missing)

    def test_linked_github_user_is_an_explicit_handle_credit(self):
        self.fixture.initial_commit(
            "Alice Example",
            (
                '<link xlink:href="https://github.com/public-handle">'
                "@public-handle</link> (GitHub user)"
            ),
            news_credit="public-handle",
        )
        result = validate(self.fixture.repo)
        self.assertEqual([], result.missing)

    def test_ticket_is_not_a_contributor_profile(self):
        self.fixture.initial_commit("Alice Example", "osgeoap", news_credit="osgeoap")
        self.assertEqual([], validate(self.fixture.repo).missing)
        for url in (
            "https://trac.osgeo.org/postgis/ticket/4402",
            "https://trac.osgeo.org/postgis/ticket/osgeoap",
            "https://gitlab.com/project/repo/-/merge_requests/42?view=inline",
            "https://gitea.osgeo.org/postgis/postgis/pulls/1207#issuecomment-1",
            "https://github.com/postgis/postgis/issues/1106",
        ):
            with self.subTest(url=url):
                self.fixture.write_credits(
                    "Alice Example", f'<link xlink:href="{url}">osgeoap</link>'
                )
                with self.assertRaisesRegex(CreditValidationError, "osgeoap.*profile"):
                    validate(self.fixture.repo)

    def test_osgeo_profile_link(self):
        self.fixture.initial_commit(
            "Alice Example",
            '<link xlink:href="https://gitea.osgeo.org/cymed">cymed</link>',
            news_credit="cymed",
        )
        self.assertEqual([], validate(self.fixture.repo).missing)

    def test_github_mention_must_link_to_its_profile(self):
        self.fixture.initial_commit(
            "Alice Example",
            (
                '<link xlink:href="https://github.com/someone-else">'
                "@public-handle</link> (GitHub user)"
            ),
            news_credit="public-handle",
        )
        with self.assertRaisesRegex(
            CreditValidationError,
            "GitHub mention @public-handle must link to",
        ):
            validate(self.fixture.repo)

    def test_bare_linked_github_handle_is_rejected(self):
        self.fixture.initial_commit(
            "Alice Example",
            (
                '<link xlink:href="https://github.com/public-handle">'
                "@public-handle</link>"
            ),
            news_credit="public-handle",
        )
        with self.assertRaisesRegex(
            CreditValidationError,
            "must use '@handle \\(GitHub user\\)'",
        ):
            validate(self.fixture.repo)

    def test_name_first_github_credit_is_rejected(self):
        self.fixture.initial_commit(
            (
                'Alice Example (<link xlink:href="https://github.com/alice-handle">'
                "@alice-handle</link>)"
            ),
            news_credit="alice-handle",
        )
        with self.assertRaisesRegex(
            CreditValidationError,
            "must use '@handle \\(GitHub user\\)'",
        ):
            validate(self.fixture.repo)

    def test_longer_name_does_not_credit_a_different_identity(self):
        self.fixture.initial_commit("Alice Example Jr", "Bob News")
        result = validate(self.fixture.repo)
        self.assertEqual(["Alice Example"], [item.name for item in result.missing])

    def test_missing_coauthor_is_reported(self):
        self.fixture.initial_commit(
            "Alice Example",
            "Bob News",
            message="fixture\n\nCo-authored-by: Carol Helper <carol@example.com>",
        )
        result = validate(self.fixture.repo)
        self.assertEqual(["Carol Helper"], [item.name for item in result.missing])

    def test_mailmapped_coauthor_alias_passes(self):
        self.fixture.initial_commit(
            "Alice Example",
            "Bob News",
            "Carol Helper",
            message="fixture\n\nCo-authored-by: Carol Alias <carol-alias@example.com>",
            mailmap_entries=(
                "Carol Helper <carol@example.com> "
                "Carol Alias <carol-alias@example.com>\n"
            ),
        )
        result = validate(self.fixture.repo)
        self.assertEqual([], result.missing)
        self.assertEqual(1, result.git_coauthors)

    def test_coauthor_example_outside_trailer_block_is_ignored(self):
        self.fixture.initial_commit(
            "Alice Example",
            "Bob News",
            message=(
                "fixture\n\n"
                "Co-authored-by: Body Example <body@example.com>\n\n"
                "This line is not a trailer."
            ),
        )
        result = validate(self.fixture.repo)
        self.assertEqual([], result.missing)
        self.assertEqual(0, result.git_coauthors)

    def test_anthropic_model_coauthor_is_ignored(self):
        self.fixture.initial_commit(
            "Alice Example",
            "Bob News",
            message=(
                "fixture\n\n"
                "Co-authored-by: Claude Sonnet 4.6 (1M context) "
                "<noreply@anthropic.com>"
            ),
        )
        result = validate(self.fixture.repo)
        self.assertEqual([], result.missing)
        self.assertEqual(0, result.git_coauthors)

    def test_news_slash_requires_an_affiliation(self):
        self.fixture.initial_commit(
            "Alice Example", "Bborie Park", "Pierre Racine",
            news_credit="reported by Bborie Park / Pierre Racine; fixed by Alice Example",
        )
        with self.assertRaisesRegex(CreditValidationError, "Pierre Racine.*comma"):
            validate(self.fixture.repo)
        self.fixture.write_news(
            "reported by Bborie Park, Pierre Racine; fixed by Alice Example"
        )
        self.assertEqual([], validate(self.fixture.repo).missing)

    def test_non_sponsor_affiliation_preserves_other_contributors(self):
        self.fixture.initial_commit("Alice Example", "Bob News")
        for affiliation in ("Example Institute", "Unlisted (LLC)", "Maps & Data",
                            "Land and Water Lab", "Example, LLC"):
            with self.subTest(affiliation=affiliation):
                self.fixture.write_news(
                    f"reported by Alice Example / {affiliation}, Missing Name; fixed by Bob News"
                )
                result = validate(self.fixture.repo)
                self.assertEqual(["Missing Name"], [p.name for p in result.missing])

        self.assertEqual(
            ["Alice", "Pierre Racine"],
            split_news_people("Alice / Unlisted Lab and Pierre Racine"),
        )

    def test_slash_before_a_known_handle(self):
        self.fixture.initial_commit("Alice Example", "osgeoap",
                                    news_credit="Alice Example / osgeoap")
        with self.assertRaisesRegex(CreditValidationError, "osgeoap.*comma"):
            validate(self.fixture.repo)

    def test_news_affiliations(self):
        corporate_sponsors = news_non_person_attribution_names(
            Path(__file__).resolve().parents[3] / "doc" / "credits.xml"
        )
        self.assertIn(
            normalized_name("PlanetScale"),
            corporate_sponsors,
        )
        self.assertIn(normalized_name("Jirotech"), corporate_sponsors)
        self.assertIn(normalized_name("LISAsoft"), corporate_sponsors)
        self.assertEqual(
            ["Sven Klemm", "Aleksander Alekseev", "Darafei Praliaskouski"],
            split_news_people(
                "reported by Sven Klemm / Tiger Data; "
                "fixed by Aleksander Alekseev / Tiger Data, Darafei Praliaskouski"
            ),
        )
        self.assertEqual(
            ["Dan Baston"],
            split_news_people("Dan Baston / City of Helsinki"),
        )
        self.assertEqual(
            ["Dennis Tighe"],
            split_news_people("Dennis Tighe, Google"),
        )
        self.assertEqual(
            ["Dennis Tighe"],
            split_news_people("Dennis Tighe from Google"),
        )
        self.assertEqual(
            ["Jan Katins", "Regina Obe"],
            split_news_people("Jan Katins of Aiven, Regina Obe"),
        )
        self.assertEqual(
            ["Eric Ridge", "Darafei Praliaskouski"],
            split_news_people(
                "reported by Eric Ridge, PlanetScale; "
                "fixed by Darafei Praliaskouski"
            ),
        )

    def test_separators_inside_affiliations(self):
        for sponsor in (
            "ISciences, LLC",
            "Norwegian Forest and Landscape Institute",
            "Logical Tracking & Tracing International AG",
            "AUEB (Athens University of Economics and Business)",
        ):
            with self.subTest(sponsor=sponsor):
                self.assertEqual(
                    ["Alice", "Bob"],
                    split_news_people(f"Alice / {sponsor}, Bob / Tiger Data"),
                )

    def test_oxford_comma_preserves_fixer_names(self):
        self.assertEqual(
            ["Sven Klemm", "Aleksander Alekseev", "Darafei Praliaskouski"],
            split_news_people("reported by Sven Klemm, Tiger Data; fixed by Aleksander Alekseev, Tiger Data, and Darafei Praliaskouski"),
        )

    def test_bare_organization_needs_an_affiliation_separator(self):
        self.fixture.initial_commit(
            "Alice Example",
            "Bob News",
            news_credit="Alice Example, Example Company",
        )

        with self.assertRaisesRegex(
            CreditValidationError,
            "Example Company.*Name / Organization",
        ):
            validate(self.fixture.repo)

    def test_released_news_parentheses_are_not_attributions(self):
        self.fixture.initial_commit("Alice Example", "Bob News")
        result = validate(self.fixture.repo)
        self.assertNotIn(("without", "fixture"), result.contributors)
        self.assertEqual([], result.missing)

    def test_technical_news_parentheses_are_not_attributions(self):
        self.fixture.initial_commit("Alice Example", "Bob News")
        self.fixture.write_news("ST_Fixture_Helper")
        self.fixture.git("add", "NEWS")
        env = os.environ.copy()
        env.update(
            {
                "GIT_AUTHOR_NAME": "Alice Alias",
                "GIT_AUTHOR_EMAIL": "alias@example.com",
                "GIT_COMMITTER_NAME": "Fixture Committer",
                "GIT_COMMITTER_EMAIL": "committer@example.com",
            }
        )
        self.fixture.git("commit", "-m", "technical NEWS fixture", env=env)
        result = validate(self.fixture.repo)
        self.assertNotIn(("st", "fixture", "helper"), result.contributors)
        self.assertEqual([], result.missing)

    def test_unicode_names_are_normalized_without_losing_the_script(self):
        self.assertEqual(("евгении", "пример"), normalized_name("Евгений Пример"))
        self.assertEqual(("public", "handle"), normalized_name("public_handle"))

    def test_shallow_history_is_rejected(self):
        self.fixture.initial_commit("Alice Example", "Bob News")
        shallow_file = self.fixture.repo / ".git" / "shallow"
        shallow_file.write_text(
            subprocess.check_output(
                ["git", "rev-parse", "HEAD"],
                cwd=self.fixture.repo,
                text=True,
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(CreditValidationError, "non-shallow"):
            validate(self.fixture.repo)


if __name__ == "__main__":
    unittest.main()
