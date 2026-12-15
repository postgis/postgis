import json
import io
from itertools import permutations
import pathlib
import subprocess
import sys
import tempfile
import unittest
import urllib.error
from unittest import mock


sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))

from ci_status import report as CI_STATUS


CONFIG_PATH = pathlib.Path(CI_STATUS.__file__).with_name("config.json")


def check(name, status, *, required=True, url=None):
    result = {
        "branch": "stable-synthetic",
        "branch_label": "Synthetic",
        "check": name,
        "provider": "synthetic",
        "required": required,
        "status": status,
    }
    if url:
        result["url"] = url
    return result


class CIStatusTest(unittest.TestCase):
    def test_current_success_cache_skips_provider(self):
        config = {
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        cached_result = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "status": CI_STATUS.SUCCESS,
            "revision": "a" * 40,
            "message": "build 7",
        }
        cache = CI_STATUS.index_status_cache({
            "generated_at": "2026-07-25T12:00:00+00:00",
            "branches": [{
                "name": "master",
                "checks": [cached_result],
            }],
        })
        provider = mock.Mock()

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(
                CI_STATUS,
                "resolve_cache_heads",
                return_value={"master": "a" * 40},
            ),
        ):
            data = CI_STATUS.collect_status(config, cache=cache)

        provider.assert_not_called()
        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.SUCCESS, result["status"])
        self.assertTrue(result["cached"])
        self.assertEqual("2026-07-25T12:00:00+00:00", result["cached_at"])
        self.assertEqual("build 7 (cached; unchanged revision)", result["message"])

    def test_jenkins_history_gap_survives_a_missing_remote_head(self):
        branch = {"name": "stable-3.4", "label": "3.4"}
        worker = {
            "name": "Jenkins / Bessie",
            "provider": "jenkins",
            "branch_parameter": "reference",
            "job_url": "https://example.test/job/worker/label=bessie/",
        }
        config = {
            "branches": [branch],
            "checks": [worker],
            "cache_head_remote": "https://example.test/repo.git",
            "stale_after_hours": 168,
        }
        revision = "a" * 40
        green = CI_STATUS.make_result(
            worker, branch, CI_STATUS.SUCCESS, revision=revision,
            url=worker["job_url"] + "7/", message="build 7",
            completed_at="2020-01-01T00:00:00Z",
        )
        badge = '<svg xmlns="http://www.w3.org/2000/svg"><text>not run</text></svg>'

        def refresh(prior, head, builds=None, queued=None):
            heads = {branch["name"]: head} if head else {}
            cache = CI_STATUS.index_status_cache({
                "generated_at": "2026-07-25T12:00:00+00:00" if prior is green else "2026-07-26T12:00:00+00:00",
                "branches": [{"name": branch["name"], "checks": [prior]}],
            })
            with (
                mock.patch.object(CI_STATUS, "resolve_cache_heads", return_value=heads),
                mock.patch.object(CI_STATUS, "git_commit_distance", return_value=None),
                mock.patch.object(CI_STATUS, "jenkins_queued_check", return_value=queued),
                mock.patch.object(CI_STATUS, "jenkins_builds", return_value=builds or []),
                mock.patch.object(CI_STATUS, "http_text", return_value=badge),
            ):
                data = CI_STATUS.collect_status(config, cache=cache)
            return json.loads(json.dumps(data))["branches"][0]["checks"][0]

        # Jenkins has discarded the run. An unavailable remote cannot prove
        # that the old revision is still current, even for repeated refreshes.
        gap = refresh(green, None)
        self.assertEqual(CI_STATUS.UNKNOWN, gap["status"])
        self.assertNotIn("revision", gap)
        again = refresh(gap, None)
        self.assertEqual(gap, again)

        recovered = refresh(again, revision)
        self.assertEqual(CI_STATUS.SUCCESS, recovered["status"])
        self.assertEqual(green["url"], recovered["url"])
        self.assertEqual(revision, recovered["revision"])
        self.assertTrue(recovered["cached"])
        self.assertEqual("2026-07-25T12:00:00+00:00", recovered["cached_at"])

        changed = refresh(gap, "b" * 40)
        self.assertEqual(CI_STATUS.UNKNOWN, changed["status"])
        self.assertNotIn("last_success", changed)
        self.assertEqual("No matching build", changed["status_label"])

        failed = {
            "number": 8, "result": "FAILURE", "url": worker["job_url"] + "8/",
            "actions": [{"parameters": [
                {"name": "reference", "value": "refs/heads/stable-3.4"},
                {"name": "after", "value": revision},
            ]}],
        }
        with mock.patch.object(CI_STATUS, "jenkins_matrix_details", return_value=None):
            result = refresh(gap, None, [failed])
        self.assertEqual(CI_STATUS.FAILURE, result["status"])
        self.assertNotIn("last_success", result)

        # A rerun of the same commit takes precedence over a cached pass.
        with mock.patch.object(CI_STATUS, "jenkins_matrix_details", return_value=None):
            for status, expected in [
                ("FAILURE", CI_STATUS.FAILURE),
                ("ABORTED", CI_STATUS.UNKNOWN),
                ("NOT_BUILT", CI_STATUS.UNKNOWN),
                (None, CI_STATUS.IN_PROGRESS),
            ]:
                build = dict(failed, result=status, building=status is None)
                with self.subTest(status=status):
                    result = refresh(green, revision, [build])
                    self.assertEqual(expected, result["status"])
                    self.assertNotIn("last_success", result)
            # A cancelled run can have no revision at all.
            failed["actions"][0]["parameters"].pop()
            aborted = refresh(gap, revision, [dict(failed, result="ABORTED")])
            self.assertEqual(CI_STATUS.UNKNOWN, aborted["status"])
            self.assertNotIn("last_success", aborted)

        queued = CI_STATUS.make_result(worker, branch, CI_STATUS.IN_PROGRESS, revision=revision)
        self.assertEqual(CI_STATUS.IN_PROGRESS, refresh(green, revision, queued=queued)["status"])
        other_job = dict(green, url="https://example.test/job/other/7/")
        self.assertEqual(CI_STATUS.UNKNOWN, refresh(other_job, revision)["status"])

    def test_exact_remote_success_does_not_need_local_history(self):
        branch = {"name": "stable-3.4", "label": "3.4"}
        config = {"branches": [branch], "stale_after_hours": 168}
        worker = {"name": "Jenkins / Bessie", "provider": "jenkins"}
        old = CI_STATUS.make_result(
            worker, branch, CI_STATUS.SUCCESS, revision="a" * 40,
            completed_at="2020-01-01T00:00:00Z",
        )
        with mock.patch.object(CI_STATUS, "git_commit_distance", return_value=None):
            for head, expected in [("a" * 40, CI_STATUS.SUCCESS), ("b" * 40, CI_STATUS.STALE_PASSED)]:
                with self.subTest(head=head):
                    result = CI_STATUS.apply_staleness(old, config, worker, {branch["name"]: head})
                    self.assertEqual(expected, result["status"])

    def test_cache_does_not_hide_new_revision_result(self):
        config = {
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        cache = CI_STATUS.index_status_cache({
            "generated_at": "2026-07-25T12:00:00+00:00",
            "branches": [{
                "name": "master",
                "checks": [{
                    "branch": "master",
                    "branch_label": "master",
                    "check": "Synthetic CI",
                    "provider": "synthetic",
                    "required": True,
                    "status": CI_STATUS.SUCCESS,
                    "revision": "a" * 40,
                }],
            }],
        })
        live_result = check("Synthetic CI", CI_STATUS.FAILURE)
        live_result.update({"branch": "master", "branch_label": "master"})
        provider = mock.Mock(return_value=live_result)

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(
                CI_STATUS,
                "resolve_cache_heads",
                return_value={"master": "b" * 40},
            ),
        ):
            data = CI_STATUS.collect_status(config, cache=cache)

        provider.assert_called_once()
        self.assertEqual(CI_STATUS.FAILURE, data["branches"][0]["checks"][0]["status"])

    def test_cache_rejects_non_success_revisionless_and_changed_provider_results(self):
        config = {
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        branch = config["branches"][0]
        check_config = config["checks"][0]
        base = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "status": CI_STATUS.SUCCESS,
            "revision": "a" * 40,
        }
        rejected = [
            {**base, "status": CI_STATUS.FAILURE},
            {**base, "status": CI_STATUS.IN_PROGRESS},
            {**base, "status": CI_STATUS.UNKNOWN},
            {key: value for key, value in base.items() if key != "revision"},
            {**base, "branch": "stable-3.6"},
            {**base, "check": "Other CI"},
            {**base, "provider": "other"},
            {**base, "required": False},
        ]

        for cached in rejected:
            with self.subTest(cached=cached):
                cache = CI_STATUS.index_status_cache({
                    "branches": [{"name": "master", "checks": [cached]}],
                })
                self.assertIsNone(
                    CI_STATUS.cached_success_result(
                        branch,
                        check_config,
                        cache,
                        {"master": "a" * 40},
                    )
                )

    def test_cache_uses_fresh_remote_head_not_stale_local_ref(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        cache = CI_STATUS.index_status_cache({
            "branches": [{
                "name": "master",
                "checks": [{
                    "branch": "master",
                    "branch_label": "master",
                    "check": "Synthetic CI",
                    "provider": "synthetic",
                    "required": True,
                    "status": CI_STATUS.SUCCESS,
                    "revision": "a" * 40,
                }],
            }],
        })
        live_result = check("Synthetic CI", CI_STATUS.FAILURE)
        live_result.update({"branch": "master", "branch_label": "master"})
        provider = mock.Mock(return_value=live_result)

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(CI_STATUS, "git_commit_distance", return_value=0),
            mock.patch.object(
                CI_STATUS,
                "resolve_cache_heads",
                return_value={"master": "b" * 40},
            ),
        ):
            data = CI_STATUS.collect_status(config, cache=cache)

        provider.assert_called_once()
        self.assertEqual(CI_STATUS.FAILURE, data["branches"][0]["checks"][0]["status"])

    def test_collect_status_exact_remote_head_marks_stale_running_unknown_despite_zero_distance(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        provider = mock.Mock(return_value={
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "e" * 40,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8178; running: Winnie",
        })

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(CI_STATUS, "git_commit_distance", return_value=0),
            mock.patch.object(
                CI_STATUS,
                "resolve_cache_heads",
                return_value={"master": "b" * 40},
            ),
        ):
            data = CI_STATUS.collect_status(config)

        provider.assert_called_once()
        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual(CI_STATUS.IN_PROGRESS, result["stale_base_status"])
        self.assertEqual("Stale running", result["status_label"])
        self.assertNotIn("revision_distance", result)
        self.assertIn("not at master head", result["message"])

    def test_collect_status_running_result_fails_closed_when_branch_head_missing(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        provider = mock.Mock(return_value={
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "f" * 40,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8180; running: Winnie",
        })

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(CI_STATUS, "git_commit_distance", return_value=0),
            mock.patch.object(CI_STATUS, "resolve_cache_heads", return_value={}),
        ):
            data = CI_STATUS.collect_status(config)

        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual(CI_STATUS.IN_PROGRESS, result["stale_base_status"])
        self.assertEqual("Stale running", result["status_label"])
        self.assertIn("branch head unavailable", result["message"])

    def test_collect_status_running_result_fails_closed_when_revision_unavailable(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        provider = mock.Mock(return_value={
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "badge: running",
        })

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(CI_STATUS, "resolve_cache_heads", return_value={"master": "f" * 40}),
        ):
            data = CI_STATUS.collect_status(config)

        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual(CI_STATUS.IN_PROGRESS, result["stale_base_status"])
        self.assertIn("running revision unavailable", result["message"])

    def test_collect_status_running_mismatch_uses_canonical_sha_distance_only(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "Synthetic CI",
                "provider": "synthetic",
                "required": True,
            }],
        }
        provider = mock.Mock(return_value={
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "e" * 40,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8178; running: Winnie",
        })

        def fake_distance(revision, ref):
            if ref == "b" * 40:
                return 7
            return 999

        with (
            mock.patch.dict(CI_STATUS.PROVIDERS, {"synthetic": provider}),
            mock.patch.object(CI_STATUS, "git_commit_distance", side_effect=fake_distance),
            mock.patch.object(
                CI_STATUS,
                "resolve_cache_heads",
                return_value={"master": "b" * 40},
            ),
        ):
            data = CI_STATUS.collect_status(config)

        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual(7, result["revision_commits_behind"])
        self.assertEqual("7 commits behind master", result["revision_distance"])
        self.assertIn("7 commits behind master", result["message"])

    def test_cache_head_lookup_queries_remote_once_for_all_branches(self):
        config = {"cache_head_remote": "https://example.test/postgis.git"}
        branches = [
            {"name": "master", "label": "master"},
            {"name": "stable-3.6", "label": "3.6"},
        ]
        work = [(branch, {"name": "Synthetic CI"}) for branch in branches]
        cache = CI_STATUS.index_status_cache({
            "branches": [
                {
                    "name": branch["name"],
                    "checks": [{
                        "check": "Synthetic CI",
                        "status": CI_STATUS.SUCCESS,
                    }],
                }
                for branch in branches
            ],
        })
        completed = subprocess.CompletedProcess(
            args=[],
            returncode=0,
            stdout=(
                f"{'a' * 40}\trefs/heads/master\n"
                f"{'b' * 40}\trefs/heads/stable-3.6\n"
            ),
            stderr="",
        )

        with mock.patch.object(CI_STATUS.subprocess, "run", return_value=completed) as run:
            heads = CI_STATUS.resolve_cache_heads(config, work, cache, timeout=7)

        self.assertEqual({"master": "a" * 40, "stable-3.6": "b" * 40}, heads)
        run.assert_called_once_with(
            [
                "git",
                "ls-remote",
                "--exit-code",
                "--heads",
                "--",
                "https://example.test/postgis.git",
                "refs/heads/master",
                "refs/heads/stable-3.6",
            ],
            check=True,
            capture_output=True,
            text=True,
            timeout=7,
        )

    def test_cache_head_lookup_rejects_option_like_remote(self):
        config = {"cache_head_remote": "--upload-pack=sh"}
        work = [({"name": "master", "label": "master"}, {"name": "Synthetic CI"})]
        cache = CI_STATUS.index_status_cache({
            "branches": [{
                "name": "master",
                "checks": [{
                    "check": "Synthetic CI",
                    "status": CI_STATUS.SUCCESS,
                }],
            }],
        })

        with self.assertRaises(CI_STATUS.ConfigError):
            CI_STATUS.resolve_cache_heads(config, work, cache, timeout=7)

    def test_branch_table_counts_all_stale_statuses_as_unknown(self):
        branch = {
            "name": "stable-synthetic",
            "label": "Synthetic",
            "status": CI_STATUS.UNKNOWN,
            "checks": [
                check("Required / Unknown", CI_STATUS.UNKNOWN),
                check("Required / Stale", CI_STATUS.STALE),
                check("Required / Passed", CI_STATUS.STALE_PASSED),
                check("Required / Failed", CI_STATUS.STALE_FAILED),
            ],
        }

        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            CI_STATUS.print_branch_table([branch], use_color=False)

        self.assertIn("  4  ", stdout.getvalue())

    def test_missing_optional_status_cache_starts_empty(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            missing = pathlib.Path(tmpdir) / "status.json"
            self.assertIsNone(CI_STATUS.load_status_cache(missing))

    def test_woodpecker_covers_supported_release_branches(self):
        config = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
        woodpecker = next(check for check in config["checks"] if check["name"] == "Woodpecker")

        supported = [branch["name"] for branch in config["branches"] if not branch["eol"]]
        self.assertEqual(supported, woodpecker["branches"])

    def test_retired_badges_record_current_non_gating_reason(self):
        config = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
        serialized = json.dumps(config)

        self.assertNotIn("bessie32", serialized.lower())

        checks = {check["name"]: check for check in config["checks"]}
        self.assertIn("api.cirrus-ci.com", checks["Cirrus CI"]["message"])
        self.assertIn("fails TLS", checks["Cirrus CI"]["message"])
        # GitLab.com mirror jobs have no compute minutes; it was retired in
        # July, re-enabled in November and failed again. Keep it retired
        # until a funded runner exists.
        self.assertEqual("disabled", checks["GitLab mirror"]["provider"])
        self.assertIn("compute minutes", checks["GitLab mirror"]["message"])
        self.assertIn("portability armhf", checks["GitLab mirror"]["message"])
        self.assertIn("stale failed mirror results", checks["INAF GitLab mirror"]["message"])

    def test_apply_staleness_labels_passed_and_failed_results(self):
        config = {
            "stale_after_hours": 168,
            "branches": [{"name": "stable-synthetic", "label": "Synthetic"}],
        }
        stale_check = {"name": "Synthetic CI"}
        base = {
            "branch": "stable-synthetic",
            "branch_label": "Synthetic",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "0" * 40,
        }

        with mock.patch.object(CI_STATUS, "result_revision_distance", return_value=(3, "stable-synthetic")):
            failed = CI_STATUS.apply_staleness({
                **base,
                "status": CI_STATUS.FAILURE,
                "message": "build 1",
            }, config, stale_check)
            passed = CI_STATUS.apply_staleness({
                **base,
                "status": CI_STATUS.SUCCESS,
                "completed_at": "2026-07-01T00:00:00Z",
                "message": "build 2",
            }, config, stale_check)
            recent_passed = CI_STATUS.apply_staleness({
                **base,
                "status": CI_STATUS.SUCCESS,
                "completed_at": CI_STATUS.utc_now().isoformat(),
                "message": "build 3",
            }, config, stale_check)

        self.assertEqual(CI_STATUS.STALE_FAILED, failed["status"])
        self.assertEqual(CI_STATUS.FAILURE, failed["stale_base_status"])
        self.assertEqual("Stale fail", failed["status_label"])
        self.assertIn("3 commits behind stable-synthetic", failed["message"])

        self.assertEqual(CI_STATUS.STALE_PASSED, passed["status"])
        self.assertEqual(CI_STATUS.SUCCESS, passed["stale_base_status"])
        self.assertEqual("Stale passed", passed["status_label"])
        self.assertEqual(CI_STATUS.STALE_PASSED, recent_passed["status"])
        self.assertIn("3 commits behind stable-synthetic", recent_passed["message"])

    def test_apply_staleness_marks_running_result_from_old_revision_unknown(self):
        config = {
            "stale_after_hours": 168,
            "branches": [{"name": "master", "label": "master"}],
        }
        stale_check = {"name": "Synthetic CI"}
        running = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "1" * 40,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8178; running: Winnie",
        }

        with mock.patch.object(CI_STATUS, "result_revision_distance", return_value=(467, "master")):
            stale = CI_STATUS.apply_staleness(running, config, stale_check)

        self.assertEqual(CI_STATUS.UNKNOWN, stale["status"])
        self.assertEqual(CI_STATUS.IN_PROGRESS, stale["stale_base_status"])
        self.assertEqual("Stale running", stale["status_label"])
        self.assertEqual(467, stale["revision_commits_behind"])
        self.assertEqual("467 commits behind master", stale["revision_distance"])
        self.assertIn("467 commits behind master", stale["message"])

    def test_apply_staleness_keeps_running_result_at_branch_head(self):
        config = {
            "stale_after_hours": 168,
            "branches": [{"name": "master", "label": "master"}],
        }
        stale_check = {"name": "Synthetic CI"}
        running = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "2" * 40,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8185; running: Winnie",
        }

        with mock.patch.object(CI_STATUS, "result_revision_distance", return_value=(0, "master")):
            current = CI_STATUS.apply_staleness(running, config, stale_check, {"master": "2" * 40})

        self.assertEqual(CI_STATUS.IN_PROGRESS, current["status"])
        self.assertNotIn("stale_base_status", current)
        self.assertNotIn("revision_distance", current)

    def test_apply_staleness_keeps_running_result_at_branch_head_case_insensitively(self):
        config = {
            "stale_after_hours": 168,
            "branches": [{"name": "master", "label": "master"}],
        }
        stale_check = {"name": "Synthetic CI"}
        running = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "ab" * 20,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8186; running: Winnie",
        }

        with mock.patch.object(CI_STATUS, "result_revision_distance", return_value=(0, "master")):
            current = CI_STATUS.apply_staleness(running, config, stale_check, {"master": ("AB" * 20)})

        self.assertEqual(CI_STATUS.IN_PROGRESS, current["status"])
        self.assertNotIn("stale_base_status", current)
        self.assertNotIn("revision_distance", current)

    def test_apply_staleness_marks_running_result_unknown_when_exact_head_differs(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "stale_after_hours": 168,
            "branches": [{"name": "master", "label": "master"}],
        }
        stale_check = {"name": "Synthetic CI"}
        running = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "revision": "3" * 40,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "build 8178; running: Winnie",
        }

        with mock.patch.object(CI_STATUS, "git_commit_distance", return_value=None):
            stale = CI_STATUS.apply_staleness(running, config, stale_check, {"master": "4" * 40})

        self.assertEqual(CI_STATUS.UNKNOWN, stale["status"])
        self.assertEqual(CI_STATUS.IN_PROGRESS, stale["stale_base_status"])
        self.assertEqual("Stale running", stale["status_label"])
        self.assertNotIn("revision_distance", stale)
        self.assertIn("not at master head", stale["message"])

    def test_apply_staleness_marks_running_result_unknown_when_revision_unavailable(self):
        config = {
            "cache_head_remote": "https://example.test/postgis.git",
            "stale_after_hours": 168,
            "branches": [{"name": "master", "label": "master"}],
        }
        stale_check = {"name": "Synthetic CI"}
        running = {
            "branch": "master",
            "branch_label": "master",
            "check": "Synthetic CI",
            "provider": "synthetic",
            "required": True,
            "status": CI_STATUS.IN_PROGRESS,
            "message": "badge: running",
        }

        stale = CI_STATUS.apply_staleness(running, config, stale_check, {"master": "4" * 40})

        self.assertEqual(CI_STATUS.UNKNOWN, stale["status"])
        self.assertEqual(CI_STATUS.IN_PROGRESS, stale["stale_base_status"])
        self.assertEqual("Stale running", stale["status_label"])
        self.assertIn("running revision unavailable", stale["message"])

    def test_github_actions_requests_history_for_the_named_workflow(self):
        check_config = {
            "name": "GitHub Actions / Linux",
            "provider": "github_actions",
            "required": True,
            "workflow": "ci.yml",
        }
        branch = {"name": "master", "label": "master"}
        current = {
            "head_sha": "a" * 40,
            "status": "completed",
            "conclusion": "success",
            "html_url": "https://github.example.test/actions/runs/42",
            "display_title": "current Linux run",
        }

        with mock.patch.object(CI_STATUS, "http_json", return_value={"workflow_runs": [current]}) as http_json:
            result = CI_STATUS.github_actions_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.SUCCESS, result["status"])
        self.assertEqual("a" * 40, result["revision"])
        self.assertEqual(
            "https://api.github.com/repos/postgis/postgis/actions/workflows/ci.yml/runs?branch=master&event=push&per_page=100",
            http_json.call_args.args[0],
        )

    def test_github_actions_orders_same_second_runs_by_run_number(self):
        check = {"name": "GitHub Actions / FreeBSD", "provider": "github_actions", "workflow": "ci-freebsd.yml"}
        branch = {"name": "stable-3.7", "label": "3.7"}
        first = {
            "created_at": "2026-12-14T12:20:54Z",
            "workflow_id": 291379921,
            "path": ".github/workflows/ci-freebsd.yml",
            "event": "push",
            "head_repository": {"full_name": "postgis/postgis"},
            "head_branch": branch["name"],
            "head_sha": "a" * 40,
            "run_number": 4104,
            "status": "completed",
            "conclusion": "cancelled",
            "html_url": "https://github.example.test/actions/runs/49284916848",
        }
        newest = dict(first, run_number=4105, html_url="https://github.example.test/actions/runs/49284916918")
        for status, conclusion, expected in (
            ("completed", "success", CI_STATUS.SUCCESS),
            ("queued", None, CI_STATUS.IN_PROGRESS),
            ("completed", "failure", CI_STATUS.FAILURE),
            ("completed", "cancelled", CI_STATUS.UNKNOWN),
        ):
            run = dict(newest, status=status, conclusion=conclusion)
            older_success = dict(first, run_number=4103, conclusion="success")
            for runs in ([first, older_success, run], [run, first, older_success], [older_success, run, first]):
                with self.subTest(status=status, conclusion=conclusion, leading_run=runs[0]["run_number"]):
                    with mock.patch.object(CI_STATUS, "http_json", return_value={"workflow_runs": runs}):
                        result = CI_STATUS.github_actions_check(check, branch, timeout=5)
                    self.assertEqual(expected, result["status"])
                    self.assertEqual(newest["html_url"], result["url"])
                    self.assertEqual(first["head_sha"], result["revision"])

        for key, other_value in (
            ("created_at", "2026-12-14T12:20:53Z"),
            ("workflow_id", 291379922),
            ("path", ".github/workflows/other-jobs.yml"),
            ("event", "pull_request"),
            ("head_repository", {"full_name": "fork/postgis"}),
            ("head_branch", "master"),
            ("head_sha", "b" * 40),
        ):
            unrelated = dict(newest, conclusion="success", **{key: other_value})
            with self.subTest(different_field=key):
                with mock.patch.object(CI_STATUS, "http_json", return_value={"workflow_runs": [first, unrelated]}):
                    result = CI_STATUS.github_actions_check(check, branch, timeout=5)
                self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
                self.assertEqual(first["html_url"], result["url"])

    def test_github_actions_orders_previous_completed_runs(self):
        check = {"name": "GitHub Actions / Linux", "provider": "github_actions", "workflow": "ci.yml"}
        branch = {"name": "master", "label": "master"}
        success = {
            "id": 41,
            "created_at": "2026-12-14T12:20:54Z",
            "workflow_id": 42,
            "path": ".github/workflows/ci.yml",
            "event": "push",
            "head_repository": {"full_name": "postgis/postgis"},
            "head_branch": branch["name"],
            "head_sha": "a" * 40,
            "run_number": 4104,
            "status": "completed",
            "conclusion": "success",
            "html_url": "https://github.example.test/actions/runs/41",
        }
        failure = dict(success, id=43, run_number=4105, conclusion="failure",
                       html_url="https://github.example.test/actions/runs/43")
        pending = dict(failure, id=44, run_number=4106, run_attempt=2, status="queued", conclusion=None,
                       html_url="https://github.example.test/actions/runs/44")
        next_push = dict(pending, id=45, run_number=4107, head_sha="b" * 40,
                         created_at="2026-12-14T12:21:01Z",
                         html_url="https://github.example.test/actions/runs/45")
        unrelated = dict(success, id=46, run_number=4106, head_sha="c" * 40,
                         html_url="https://github.example.test/actions/runs/46")
        completed_attempt = dict(pending, run_attempt=1, status="completed", conclusion="success")
        histories = [
            *permutations((success, failure, pending)),
            (next_push, success, failure),
            (next_push, failure, success),
            (next_push, success, unrelated, failure),
            (pending, completed_attempt, success, failure),
        ]
        for runs in histories:
            with self.subTest(runs=[(run["id"], run["status"], run["head_sha"][0]) for run in runs]):
                current = next(run for run in runs if run["status"] == "queued")
                with mock.patch.object(CI_STATUS, "http_json", return_value={"workflow_runs": runs}):
                    result = CI_STATUS.github_actions_check(check, branch, timeout=5)
                self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
                self.assertEqual(current["html_url"], result["url"])
                self.assertEqual(current["head_sha"], result["revision"])
                self.assertEqual(CI_STATUS.FAILURE, result["previous_completed_status"])
                self.assertEqual(failure["html_url"], result["previous_completed_url"])
                self.assertEqual(failure["head_sha"], result["previous_completed_revision"])

        with mock.patch.object(CI_STATUS, "http_json", return_value={"workflow_runs": [pending, completed_attempt]}):
            result = CI_STATUS.github_actions_check(check, branch, timeout=5)
        self.assertNotIn("previous_completed_status", result)

    def test_github_actions_rate_limit_uses_exact_head_cached_result(self):
        check_config = {
            "name": "GitHub Actions / Linux",
            "provider": "github_actions",
            "required": True,
            "workflow": "ci.yml",
        }
        branch = {"name": "master", "label": "master"}
        revision = "a" * 40
        cached = {
            "branch": "master",
            "branch_label": "master",
            "check": check_config["name"],
            "provider": "github_actions",
            "required": True,
            "status": CI_STATUS.SUCCESS,
            "revision": revision,
            "message": "current Linux run",
        }
        headers = {"X-RateLimit-Remaining": "0"}
        error = urllib.error.HTTPError("https://api.github.com", 403, "forbidden", headers, io.BytesIO(b"{}"))
        with mock.patch.object(CI_STATUS, "github_runs_for_workflow", side_effect=error):
            result = CI_STATUS.github_actions_check(check_config, branch, timeout=5, cached_result=cached)

        self.assertEqual(CI_STATUS.SUCCESS, result["status"])
        self.assertEqual(revision, result["revision"])
        self.assertTrue(result["cached"])
        self.assertIn("rate limit exceeded", result["message"])

    def test_github_actions_ordinary_forbidden_does_not_use_cache(self):
        check_config = {
            "name": "GitHub Actions / Linux",
            "provider": "github_actions",
            "required": True,
            "workflow": "ci.yml",
        }
        branch = {"name": "master", "label": "master"}
        error = urllib.error.HTTPError(
            "https://api.github.com", 403, "forbidden", {"X-RateLimit-Remaining": "1"}, io.BytesIO(b"{}")
        )
        badge = {"status": CI_STATUS.FAILURE, "message": "badge: failing"}
        with (
            mock.patch.object(CI_STATUS, "github_runs_for_workflow", side_effect=error),
            mock.patch.object(CI_STATUS, "github_badge_check", return_value=badge) as fallback,
        ):
            result = CI_STATUS.github_actions_check(check_config, branch, timeout=5, cached_result={"revision": "a" * 40})

        fallback.assert_called_once()
        self.assertEqual(badge, result)

    def test_github_actions_does_not_share_one_hundred_runs_between_workflows(self):
        branch = {"name": "master", "label": "master"}
        linux = {"name": "GitHub Actions / Linux", "provider": "github_actions", "required": True, "workflow": "ci.yml"}
        codeql = {"name": "GitHub Actions / CodeQL", "provider": "github_actions", "required": True, "workflow": "codeql.yml"}
        linux_run = {"head_sha": "a" * 40, "status": "completed", "conclusion": "success", "html_url": "https://github.example.test/actions/runs/1"}
        codeql_run = {"head_sha": "b" * 40, "status": "completed", "conclusion": "success", "html_url": "https://github.example.test/actions/runs/2"}

        with mock.patch.object(
            CI_STATUS,
            "http_json",
            side_effect=[{"workflow_runs": [linux_run]}, {"workflow_runs": [codeql_run]}],
        ) as http_json:
            linux_result = CI_STATUS.github_actions_check(linux, branch, timeout=5)
            codeql_result = CI_STATUS.github_actions_check(codeql, branch, timeout=5)

        self.assertEqual("a" * 40, linux_result["revision"])
        self.assertEqual("b" * 40, codeql_result["revision"])
        self.assertEqual(2, http_json.call_count)

    def test_github_actions_cache_does_not_survive_a_new_collection(self):
        config = {
            "branches": [{"name": "master", "label": "master"}],
            "checks": [{
                "name": "GitHub Actions / Linux",
                "provider": "github_actions",
                "required": True,
                "workflow": "ci.yml",
            }],
        }
        old_run = {
            "head_sha": "a" * 40,
            "status": "completed",
            "conclusion": "success",
            "html_url": "https://github.example.test/actions/runs/1",
        }
        new_run = {**old_run, "head_sha": "b" * 40, "html_url": "https://github.example.test/actions/runs/2"}

        with (
            mock.patch.object(
                CI_STATUS,
                "http_json",
                side_effect=[{"workflow_runs": [old_run]}, {"workflow_runs": [new_run]}],
            ) as http_json,
        ):
            first = CI_STATUS.collect_status(config, timeout=5)
            second = CI_STATUS.collect_status(config, timeout=5)

        self.assertEqual("a" * 40, first["branches"][0]["checks"][0]["revision"])
        self.assertEqual("b" * 40, second["branches"][0]["checks"][0]["revision"])
        self.assertEqual(2, http_json.call_count)

    def test_jenkins_matrix_failure_names_failing_axis(self):
        check_config = {
            "name": "Jenkins / Winnie",
            "provider": "jenkins",
            "required": True,
            "job_url": "https://ci.example.test/job/PostGIS_trunk/",
        }
        branch = {
            "name": "master",
            "label": "master",
            "version_or_trunk": "trunk",
        }
        current = {
            "number": 5284,
            "result": "FAILURE",
            "url": "https://ci.example.test/job/PostGIS_trunk/5284/",
            "timestamp": 1784791530000,
            "actions": [
                {"lastBuiltRevision": {"SHA1": "a" * 40}},
            ],
        }
        matrix = [
            {
                "name": "PG_VER=15,OS_BUILD=64",
                "lastBuild": {
                    "number": 5279,
                    "result": "SUCCESS",
                    "url": "https://ci.example.test/job/PostGIS_trunk/PG_VER=15/5279/",
                },
            },
            {
                "name": "PG_VER=19,OS_BUILD=64",
                "lastBuild": {
                    "number": 5284,
                    "result": "FAILURE",
                    "url": "https://ci.example.test/job/PostGIS_trunk/PG_VER=19/5284/",
                },
            },
        ]

        child_console = (
            "Waiting for the completion of PostGIS_2_windows_PGVERSION_winnie\n"
            "PostGIS_2_windows_PGVERSION_winnie #20003 completed. Result was FAILURE\n"
        )
        with (
            mock.patch.object(CI_STATUS, "jenkins_queued_check", return_value=None),
            mock.patch.object(CI_STATUS, "jenkins_builds", return_value=[current]),
            mock.patch.object(CI_STATUS, "jenkins_matrix_configurations", return_value=matrix),
            mock.patch.object(CI_STATUS, "http_text", side_effect=[child_console, "Finished: FAILURE\n"]),
        ):
            result = CI_STATUS.jenkins_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.FAILURE, result["status"])
        self.assertEqual("build 5284; failed: PG19", result["message"])
        self.assertEqual("https://ci.example.test/job/PostGIS_2_windows_PGVERSION_winnie/20003/", result["url"])
        self.assertEqual(
            "https://ci.example.test/job/PostGIS_2_windows_PGVERSION_winnie/20003/console",
            result["console_url"],
        )
        self.assertEqual(result["console_url"], CI_STATUS.result_url(result))
        self.assertEqual(
            "PG19: PostGIS_2_windows_PGVERSION_winnie #20003",
            result["failure_details"][0]["label"],
        )
        self.assertEqual("a" * 40, result["revision"])

    def test_jenkins_single_configuration_matrix_keeps_parent_message(self):
        check_config = {
            "name": "Jenkins / Make Dist",
            "provider": "jenkins",
            "required": True,
            "job_url": "https://ci.example.test/job/PostGIS_Make_Dist/",
        }
        branch = {
            "name": "master",
            "label": "master",
            "version_or_trunk": "trunk",
        }
        current = {
            "number": 7808,
            "building": True,
            "result": None,
            "url": "https://ci.example.test/job/PostGIS_Make_Dist/7808/",
        }
        matrix = [
            {
                "name": "label=debbie",
                "lastBuild": {
                    "number": 7808,
                    "building": True,
                    "result": None,
                    "url": "https://ci.example.test/job/PostGIS_Make_Dist/label=debbie/7808/",
                },
            },
        ]

        with (
            mock.patch.object(CI_STATUS, "jenkins_queued_check", return_value=None),
            mock.patch.object(CI_STATUS, "jenkins_builds", return_value=[current]),
            mock.patch.object(CI_STATUS, "jenkins_matrix_configurations", return_value=matrix),
        ):
            result = CI_STATUS.jenkins_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual("build 7808", result["message"])
        self.assertEqual("https://ci.example.test/job/PostGIS_Make_Dist/7808/", result["url"])

    def test_jenkins_downstream_parse_failure_keeps_matrix_build(self):
        build_url = "https://ci.example.test/job/PostGIS_3.5/PG_VER=17/208/"
        with mock.patch.object(CI_STATUS, "http_text", return_value="unstructured failure"):
            result = CI_STATUS.jenkins_terminal_failures(build_url, timeout=5)

        self.assertIsNone(result)

    def test_jenkins_downstream_failure_fanout_keeps_each_leaf_console(self):
        build_url = "https://ci.example.test/job/PostGIS_3.5/PG_VER=17/208/"
        parent_console = (
            "PostGIS_2_windows_PGVERSION_winnie #20003 completed. Result was FAILURE\n"
            "PostGIS_EDB_Regress_winnie #23462 completed. Result was FAILURE\n"
        )
        leaf_console = "Finished: FAILURE\n"
        with mock.patch.object(
            CI_STATUS, "http_text", side_effect=[parent_console, leaf_console, leaf_console]
        ):
            failures = CI_STATUS.jenkins_terminal_failures(build_url, timeout=5)

        self.assertEqual(2, len(failures))
        self.assertEqual(
            "https://ci.example.test/job/PostGIS_2_windows_PGVERSION_winnie/20003/console",
            failures[0]["console_url"],
        )
        self.assertEqual(
            "https://ci.example.test/job/PostGIS_EDB_Regress_winnie/23462/console",
            failures[1]["console_url"],
        )

    def test_jenkins_matrix_ignores_another_parent_build(self):
        check_config = {
            "name": "Jenkins / Debbie main",
            "provider": "jenkins",
            "required": True,
            "job_url": "https://ci.example.test/job/PostGIS_trunk/",
        }
        branch = {
            "name": "master",
            "label": "master",
            "version_or_trunk": "trunk",
        }
        current = {
            "number": 5212,
            "building": True,
            "result": None,
            "url": "https://ci.example.test/job/PostGIS_trunk/5212/",
        }
        matrix = [
            {
                "name": "PG_VER=14,OS_BUILD=64",
                "lastBuild": {
                    "number": 5208,
                    "result": "FAILURE",
                    "url": "https://ci.example.test/job/PostGIS_trunk/PG_VER=14/5208/",
                },
            },
            {
                "name": "PG_VER=18,OS_BUILD=64",
                "lastBuild": {
                    "number": 5212,
                    "building": True,
                    "result": None,
                    "url": "https://ci.example.test/job/PostGIS_trunk/PG_VER=18/5212/",
                },
            },
        ]

        with (
            mock.patch.object(CI_STATUS, "jenkins_queued_check", return_value=None),
            mock.patch.object(CI_STATUS, "jenkins_builds", return_value=[current]),
            mock.patch.object(CI_STATUS, "jenkins_matrix_configurations", return_value=matrix),
        ):
            result = CI_STATUS.jenkins_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual("build 5212; running: PG18", result["message"])
        self.assertEqual(
            "https://ci.example.test/job/PostGIS_trunk/PG_VER=18/5212/",
            result["url"],
        )

    def test_jenkins_queue_prefers_current_branch_revision(self):
        check_config = {
            "name": "Jenkins / Synthetic worker",
            "provider": "jenkins",
            "required": True,
            "job_url": "https://ci.example.test/job/PostGIS_Worker_Run/label=synthetic/",
            "branch_parameter": "reference",
        }
        branch = {
            "name": "master",
            "label": "master",
        }
        old_revision = "7" * 40
        current_revision = "4" * 40
        queued = [
            {
                "id": 108699,
                "task": {"url": "https://ci.example.test/job/PostGIS_Worker_Run/"},
                "why": "Build #8,030 is already in progress",
                "inQueueSince": 1784820000000,
                "actions": [{"parameters": [
                    {"name": "reference", "value": "refs/heads/master"},
                    {"name": "after", "value": old_revision},
                ]}],
            },
            {
                "id": 108746,
                "task": {"url": "https://ci.example.test/job/PostGIS_Worker_Run/"},
                "why": "Build #8,030 is already in progress",
                "inQueueSince": 1784821000000,
                "actions": [{"parameters": [
                    {"name": "reference", "value": "refs/heads/master"},
                    {"name": "after", "value": current_revision},
                ]}],
            },
        ]

        def fake_distance(revision, ref):
            return 0 if revision == current_revision else 26

        with (
            mock.patch.object(CI_STATUS, "jenkins_queue_items", return_value=queued),
            mock.patch.object(CI_STATUS, "git_commit_distance", side_effect=fake_distance),
        ):
            result = CI_STATUS.jenkins_queued_check(
                check_config,
                branch,
                "https://ci.example.test/job/PostGIS_Worker_Run/label=synthetic/",
                timeout=5,
            )

        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual(current_revision, result["revision"])
        self.assertEqual("queued item 108746: Build #8,030 is already in progress", result["message"])

    def test_jenkins_reports_exact_head_queue_ahead_of_stale_running_build(self):
        branch = {"name": "master", "label": "master"}
        check_config = {
            "name": "Jenkins / Make Dist",
            "provider": "jenkins",
            "job_url": "https://ci.example.test/view/PostGIS/job/PostGIS_Make_Dist/label=debbie/",
            "branch_parameter": "reference",
        }
        config = {
            "branches": [branch],
            "checks": [check_config],
            "cache_head_remote": "https://example.test/postgis.git",
        }
        head, older, stale = "a" * 40, "b" * 40, "c" * 40

        def parameters(revision, ref="master"):
            return [{"parameters": [
                {"name": "reference", "value": f"refs/heads/{ref}"},
                {"name": "after", "value": revision},
            ]}]

        queued = {
            "id": 142545,
            "task": {"url": "https://ci.example.test/job/PostGIS_Make_Dist/"},
            "inQueueSince": 1797319501381,
            "actions": parameters(head),
            "why": "Build #8,701 is already in progress",
        }
        other_branch = dict(queued, id=142546, actions=parameters(head, "stable-3.7"))
        off_head_queue = dict(queued, id=142547, actions=parameters(older), inQueueSince=1797319501382)
        running = {
            "number": 8701, "url": check_config["job_url"] + "8701/", "building": True,
            "actions": parameters(stale),
        }
        completed = {
            "number": 8700, "url": check_config["job_url"] + "8700/", "result": "SUCCESS",
            "actions": parameters(older),
        }
        cutoff = CI_STATUS.dt.datetime.fromtimestamp(1797319800, CI_STATUS.dt.timezone.utc)

        def collect(items, build, heads=None, cache=None):
            with (
                mock.patch.object(CI_STATUS, "resolve_cache_heads", return_value=heads or {}),
                mock.patch.object(CI_STATUS, "utc_now", return_value=cutoff),
                mock.patch.object(CI_STATUS, "jenkins_queue_items", return_value=items),
                mock.patch.object(CI_STATUS, "jenkins_builds", return_value=[build, completed]),
                mock.patch.object(CI_STATUS, "jenkins_matrix_details", return_value=None),
                mock.patch.object(CI_STATUS, "git_commit_distance", side_effect=lambda rev, ref: 0 if rev == older else 110),
            ):
                return CI_STATUS.collect_status(config, cache=cache)["branches"][0]["checks"][0]

        heads = {"master": head}
        result = collect([queued, off_head_queue, other_branch], running, heads)
        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual("Queued", result["status_label"])
        self.assertEqual(head, result["revision"])
        self.assertIn("queued item 142545", result["message"])
        self.assertEqual(completed["url"], result["previous_completed_url"])

        for items, exact in (([off_head_queue, other_branch], heads), ([queued], {})):
            with self.subTest(exact=exact):
                result = collect(items, running, exact)
                self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
                self.assertEqual("Stale running", result["status_label"])
                self.assertEqual(running["url"], result["url"])

        result = collect([queued], dict(running, actions=parameters(head)), heads)
        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual(running["url"], result["url"])
        self.assertNotIn("status_label", result)

        missing_sha = dict(queued, actions=parameters(""))
        self.assertEqual(running["url"], collect([missing_sha], running, heads)["url"])

        head_build = dict(completed, number=8702, url=check_config["job_url"] + "8702/", actions=parameters(head))
        cached_pass = CI_STATUS.make_result(
            check_config, branch, CI_STATUS.SUCCESS, url=head_build["url"] + "old/", revision=head,
        )
        cache = CI_STATUS.index_status_cache({"branches": [{"name": "master", "checks": [cached_pass]}]})
        for conclusion, status in (("SUCCESS", CI_STATUS.SUCCESS), ("FAILURE", CI_STATUS.FAILURE)):
            build = dict(head_build, result=conclusion)
            for items in ([], [off_head_queue, other_branch], [missing_sha]):
                with self.subTest(conclusion=conclusion, queued=items):
                    result = collect(items, build, heads, cache)
                    self.assertEqual(status, result["status"])
                    self.assertEqual(head_build["url"], result["url"])
                    self.assertNotIn("cached", result)

            rerun = collect([off_head_queue, queued], build, heads, cache)
            self.assertEqual(CI_STATUS.IN_PROGRESS, rerun["status"])
            self.assertEqual(head, rerun["revision"])
            self.assertEqual(status, rerun["previous_completed_status"])
            self.assertEqual(head_build["url"], rerun["previous_completed_url"])

        for items, build, known in (
            ([off_head_queue], head_build, {}),
            ([off_head_queue], completed, heads),
        ):
            result = collect(items, build, known)
            self.assertIn("queued item 142547", result["message"])
            self.assertEqual(build["url"], result["previous_completed_url"])

    def test_jenkins_old_queue_item_is_labeled_stale(self):
        queued = {
            "id": 108746,
            "inQueueSince": 1784821000000,
        }

        now = CI_STATUS.dt.datetime.fromtimestamp(1784840000, CI_STATUS.dt.timezone.utc)
        with mock.patch.object(CI_STATUS, "utc_now", return_value=now):
            self.assertEqual("Queued stale", CI_STATUS.jenkins_queued_status_label(queued))

    def test_woodpecker_failure_names_single_failed_workflow(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "master", "label": "master"}
        pipeline = {
            "number": 5430,
            "event": "push",
            "branch": "master",
            "ref": "refs/heads/master",
            "status": "killed",
            "commit": "a" * 40,
            "message": "opaque commit message",
        }
        pipeline_detail = {
            **pipeline,
            "workflows": [
                {"pid": 1, "id": 24450, "name": "regress", "state": "success"},
                {"pid": 18, "id": 24467, "name": "regress", "state": "killed"},
                {"pid": 27, "id": 24476, "name": "tools", "state": "success"},
            ],
        }

        with mock.patch.object(CI_STATUS, "http_json", side_effect=([pipeline], pipeline_detail)) as http_json:
            result = CI_STATUS.woodpecker_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual("unknown: regress/18", result["message"])
        self.assertEqual("https://woodie.example.test/repos/30/pipeline/5430/18", result["url"])
        self.assertEqual("a" * 40, result["revision"])
        self.assertEqual(
            "https://woodie.example.test/api/repos/30/pipelines/5430",
            http_json.call_args_list[1].args[0],
        )

    def test_gitlab_rate_limit_uses_exact_head_cached_result(self):
        check_config = {
            "name": "GitLab mirror",
            "provider": "gitlab",
            "required": False,
            "project": "postgis/postgis",
            "api_url": "https://gitlab.example.test/api/v4",
        }
        branch = {"name": "master", "label": "master"}
        revision = "b" * 40
        cached = {
            "branch": "master",
            "branch_label": "master",
            "check": check_config["name"],
            "provider": "gitlab",
            "required": False,
            "status": CI_STATUS.IN_PROGRESS,
            "revision": revision,
            "message": "pipeline 42",
        }
        error = urllib.error.HTTPError(
            "https://gitlab.example.test/api/v4/projects/postgis%2Fpostgis/pipelines",
            429,
            "too many requests",
            {"Retry-After": "60"},
            io.BytesIO(b"{}"),
        )
        cache = CI_STATUS.index_status_cache({
            "generated_at": "2026-11-28T10:00:00+00:00",
            "branches": [{"name": "master", "checks": [cached]}],
        })
        config = {"branches": [branch], "checks": [check_config]}
        with (
            mock.patch.object(CI_STATUS, "http_json", side_effect=error),
            mock.patch.object(CI_STATUS, "resolve_cache_heads", return_value={"master": revision}),
        ):
            data = CI_STATUS.collect_status(config, cache=cache)

        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual(revision, result["revision"])
        self.assertTrue(result["cached"])
        self.assertIn("GitLab API rate limit exceeded", result["message"])

    def test_gitlab_rate_limit_without_cache_is_reported(self):
        check_config = {
            "name": "GitLab mirror",
            "provider": "gitlab",
            "required": False,
            "project": "postgis/postgis",
            "api_url": "https://gitlab.example.test/api/v4",
        }
        branch = {"name": "master", "label": "master"}
        error = urllib.error.HTTPError(
            "https://gitlab.example.test/api/v4/projects/postgis%2Fpostgis/pipelines",
            429,
            "too many requests",
            {"Retry-After": "60"},
            io.BytesIO(b"{}"),
        )
        with mock.patch.object(CI_STATUS, "http_json", side_effect=error):
            data = CI_STATUS.collect_status({"branches": [branch], "checks": [check_config]})

        result = data["branches"][0]["checks"][0]
        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertIn("HTTP Error 429", result["message"])

    def test_woodpecker_failure_names_single_failed_workflow_child_step(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "stable-3.6", "label": "3.6"}
        pipeline = {
            "number": 5431,
            "event": "push",
            "branch": "stable-3.6",
            "ref": "refs/heads/stable-3.6",
            "status": "failure",
            "commit": "b" * 40,
            "message": "opaque commit message",
        }
        pipeline_detail = {
            **pipeline,
            "workflows": [
                {"pid": 9, "id": 24470, "name": "regress", "state": "success"},
                {
                    "pid": 29,
                    "id": 24477,
                    "name": "regress",
                    "state": "failure",
                    "children": [
                        {"pid": 100, "name": "test-upgrades", "state": "failure"},
                    ],
                },
            ],
        }

        with mock.patch.object(CI_STATUS, "http_json", side_effect=([pipeline], pipeline_detail)) as http_json:
            result = CI_STATUS.woodpecker_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.FAILURE, result["status"])
        self.assertEqual("failed: regress/29 (test-upgrades)", result["message"])
        self.assertEqual("https://woodie.example.test/repos/30/pipeline/5431/29", result["url"])
        self.assertEqual("b" * 40, result["revision"])
        self.assertEqual(
            "https://woodie.example.test/api/repos/30/pipelines/5431",
            http_json.call_args_list[1].args[0],
        )

    def test_woodpecker_error_without_workflows_shows_error_message(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "master", "label": "master"}
        pipeline = {
            "number": 5733,
            "event": "push",
            "branch": "master",
            "ref": "refs/heads/master",
            "status": "error",
            "commit": "c" * 40,
            "message": "opaque commit message",
            "errors": [{"message": "step 'html-ja' depends on unknown step 'html-de'"}],
        }

        with mock.patch.object(CI_STATUS, "http_json", return_value=[pipeline]) as http_json:
            result = CI_STATUS.woodpecker_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.FAILURE, result["status"])
        self.assertEqual("Config error", result["status_label"])
        self.assertEqual("step 'html-ja' depends on unknown step 'html-de'", result["message"])
        http_json.assert_called_once()

    def test_woodpecker_killed_zero_exit_steps_are_agent_loss(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "stable-3.6", "label": "3.6"}
        pipeline = {
            "number": 5696,
            "event": "pull_request",
            "branch": "stable-3.6",
            "ref": "refs/heads/stable-3.6",
            "status": "failure",
            "commit": "d" * 40,
            "message": "opaque commit message",
        }
        pipeline_detail = {
            **pipeline,
            "workflows": [
                {
                    "pid": 1,
                    "name": "docs",
                    "state": "failure",
                    "children": [
                        {"pid": 4, "name": "clone", "state": "killed", "exit_code": 0},
                        {"pid": 5, "name": "prepare", "state": "killed", "exit_code": 0},
                        {"pid": 6, "name": "check-xml", "state": "killed", "exit_code": 0},
                    ],
                },
            ],
        }

        with mock.patch.object(CI_STATUS, "http_json", side_effect=([pipeline], pipeline_detail)):
            result = CI_STATUS.woodpecker_check(
                {**check_config, "event": "pull_request"},
                branch,
                timeout=5,
            )

        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual("Agent lost", result["status_label"])
        self.assertEqual("agent lost: 3 steps stopped at exit 0 (clone, prepare, check-xml)", result["message"])

    def test_woodpecker_killed_pipeline_with_deadline_exceeded_is_agent_loss(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "stable-3.6", "label": "3.6"}
        pipeline = {
            "number": 6852,
            "event": "push",
            "branch": "stable-3.6",
            "ref": "refs/heads/stable-3.6",
            "status": "killed",
            "commit": "e" * 40,
            "workflows": [
                {
                    "pid": 1,
                    "name": "regress",
                    "state": "killed",
                    "children": [{
                        "pid": 4,
                        "name": "test-upgrades",
                        "state": "failure",
                        "exit_code": 0,
                        "error": "Post docker.sock/wait: context deadline exceeded",
                    }],
                },
            ],
        }

        with mock.patch.object(CI_STATUS, "http_json", return_value=[pipeline]):
            result = CI_STATUS.woodpecker_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.UNKNOWN, result["status"])
        self.assertEqual("Agent lost", result["status_label"])

    def test_woodpecker_killed_pipeline_with_nonzero_failure_is_failure(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "master", "label": "master"}
        pipeline = {
            "number": 6874,
            "event": "push",
            "branch": "master",
            "ref": "refs/heads/master",
            "status": "killed",
            "commit": "f" * 40,
            "workflows": [
                {
                    "pid": 1,
                    "name": "tools",
                    "state": "failure",
                    "children": [{"pid": 4, "name": "build", "state": "failure", "exit_code": 2}],
                },
            ],
        }

        with mock.patch.object(CI_STATUS, "http_json", return_value=[pipeline]):
            result = CI_STATUS.woodpecker_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.FAILURE, result["status"])
        self.assertEqual("failed: tools (build)", result["message"])

    def test_woodpecker_running_workflows_are_summarized(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "stable-3.6", "label": "3.6"}
        pipeline = {
            "number": 5434,
            "event": "pull_request",
            "branch": "stable-3.6",
            "ref": "refs/heads/stable-3.6",
            "status": "running",
            "commit": "b" * 40,
            "workflows": [
                {"pid": 1, "id": 24484, "name": "docs", "state": "success"},
                {"pid": 2, "id": 24485, "name": "regress", "state": "running"},
                {"pid": 3, "id": 24486, "name": "tools", "state": "success"},
            ],
        }

        with mock.patch.object(CI_STATUS, "http_json", return_value=[pipeline]):
            result = CI_STATUS.woodpecker_check(
                {**check_config, "event": "pull_request"},
                branch,
                timeout=5,
            )

        self.assertEqual(CI_STATUS.IN_PROGRESS, result["status"])
        self.assertEqual("running: regress", result["message"])
        self.assertEqual("https://woodie.example.test/repos/30/pipeline/5434/2", result["url"])

    def test_woodpecker_uses_newest_pipeline_when_api_order_is_unstable(self):
        check_config = {
            "name": "Woodpecker",
            "provider": "woodpecker",
            "required": True,
            "api_url": "https://woodie.example.test/api/repos/30/pipelines",
            "web_url": "https://woodie.example.test/repos/30",
        }
        branch = {"name": "stable-3.4", "label": "3.4"}
        older_failed = {
            "number": 5415,
            "event": "push",
            "branch": "stable-3.4",
            "ref": "refs/heads/stable-3.4",
            "status": "failure",
            "commit": "5" * 40,
            "created": 1784787793,
            "started": 1784787796,
            "finished": 1784794269,
            "message": "older failed pipeline",
        }
        newer_success = {
            "number": 5425,
            "event": "push",
            "branch": "stable-3.4",
            "ref": "refs/heads/stable-3.4",
            "status": "success",
            "commit": "5" * 40,
            "created": 1784806066,
            "started": 1784806067,
            "finished": 1784812852,
            "message": "newer successful pipeline",
        }

        with mock.patch.object(CI_STATUS, "http_json", side_effect=([older_failed, newer_success], newer_success)):
            result = CI_STATUS.woodpecker_check(check_config, branch, timeout=5)

        self.assertEqual(CI_STATUS.SUCCESS, result["status"])
        self.assertEqual("https://woodie.example.test/repos/30/pipeline/5425", result["url"])
        self.assertEqual("newer successful pipeline", result["message"])
        self.assertEqual(CI_STATUS.FAILURE, result["previous_completed_status"])
        self.assertEqual("https://woodie.example.test/repos/30/pipeline/5415", result["previous_completed_url"])

    def test_stale_summary_distinguishes_passed_and_failed(self):
        branch = {
            "name": "stable-synthetic",
            "label": "Synthetic",
            "status": CI_STATUS.UNKNOWN,
            "failures": 0,
            "checks": [
                check("Required / Passed", CI_STATUS.STALE_PASSED),
                check("Required / Failed", CI_STATUS.STALE_FAILED),
                check("Required / Unknown", CI_STATUS.UNKNOWN),
            ],
        }
        branch["checks"][0]["stale_base_status"] = CI_STATUS.SUCCESS
        branch["checks"][0]["status_label"] = "Stale passed"
        branch["checks"][1]["stale_base_status"] = CI_STATUS.FAILURE
        branch["checks"][1]["status_label"] = "Stale fail"

        self.assertEqual(
            "no known failures; 1 unknown, 1 stale-passed, 1 stale-fail",
            CI_STATUS.summary_text(branch),
        )


if __name__ == "__main__":
    unittest.main()
