"""Offline regression tests for the owned-item Archive.org batch backup engine."""
import io
import hashlib
import json
import os
import tempfile
import subprocess
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from scripts.archive_backup_batch import (
    Deferred, expected_filename, source_matches_approved, candidate_proposal,
    save_canonical, existing_file, safe_host, stream_download, run_one, load_state, MIB,
    git_publish, write_state, public_url, verify_public_download, load_policy, policy_entry, should_stop_batch,
    enqueue_deferred, persist_deferred_queue, mark_checkpoint_checked,
    checkpoint_matches_item, checkpoint_recheck_due,
)
from scripts.archive_backup_batch_preview import prioritize_deferred


def release_app():
    return {
        "id": "fmvita", "title_id": "FMVITA001", "name": "FMVita",
        "version": "0.6.2", "version_date": "2026-11-01", "size": 2071824,
        "status": "Legacy", "source_url": "https://github.com/WolffsRoom/FMVita",
        "links": [
            {"type": "Download", "name": "VPK",
             "url": "https://github.com/WolffsRoom/FMVita/releases/download/v0.6.2/FileManager_v0.6.2.vpk",
             "recommended": True},
            {"type": "Game Files", "name": "Game Files",
             "url": "https://archive.org/download/foreign-third-party/assets.zip"},
            {"type": "Repository", "name": "Repository",
             "url": "https://github.com/WolffsRoom/FMVita"},
        ],
    }


def candidate(kind="SAME_VERSION_BACKFILL"):
    return {
        "app_id": "fmvita", "title_id": "FMVITA001", "version": "0.6.2",
        "kind": kind, "size_bytes": 2071824,
        "archive_identifier": "psvitaalive-fmvita",
        "source_url": release_app()["links"][0]["url"],
    }


def policy():
    return {"fmvita": {"enabled": True, "github_repo": "WolffsRoom/FMVita",
                       "spdx_id": "GPL-3.0"}}


class DownloadFake:
    def __init__(self, status=200, content=b"PK\x03\x04data", location=None):
        self.status_code = status
        self.headers = {"Content-Length": str(len(content))}
        if location:
            self.headers["Location"] = location
        self.content = content
        self.closed = False

    def iter_content(self, chunk_size):
        yield self.content

    def close(self):
        self.closed = True


class DeferredQueuePriorityTests(unittest.TestCase):
    def test_fifo_deferrals_persist_and_precede_newer_candidates(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            state = load_state(root)
            queue = {}
            older = dict(candidate(), app_id="older-deferred", version="0.1")
            newer = dict(candidate(), app_id="newer-deferred", version="0.2")
            fresh = dict(candidate(), app_id="fresh-release", version="9.0")
            enqueue_deferred(queue, older, "DEFERRED")
            enqueue_deferred(queue, newer, "TIME_BUDGET_PENDING")
            persist_deferred_queue(root, state, queue, publish=lambda *a, **k: None)
            restored = load_state(root)
            ordered = prioritize_deferred([fresh, newer, older], restored)
            self.assertEqual([row["app_id"] for row in ordered],
                             ["fresh-release", "older-deferred", "newer-deferred"])
            self.assertEqual([row["app_id"] for row in restored["deferred"]],
                             ["older-deferred", "newer-deferred"])

    def test_transient_failure_rotates_to_fifo_tail_without_losing_age(self):
        first = dict(candidate(), app_id="first-pending")
        second = dict(candidate(), app_id="second-pending")
        queue = {}
        enqueue_deferred(queue, first, "DEFERRED")
        enqueue_deferred(queue, second, "DEFERRED")
        original_queued_at = queue["first-pending"]["queued_at"]
        enqueue_deferred(queue, first, "VERIFYING", move_to_end=True)
        self.assertEqual(list(queue), ["second-pending", "first-pending"])
        self.assertEqual(queue["first-pending"]["queued_at"], original_queued_at)
        self.assertEqual(queue["first-pending"]["last_status"], "VERIFYING")

    def test_stale_queue_entries_are_ignored_and_inflight_checks_rotate(self):
        fresh = dict(candidate(), app_id="fresh-release")
        pending = [dict(candidate(), app_id=f"checkpoint-{index}") for index in range(6)]
        state = {
            "deferred": [{
                "app_id": "no-longer-eligible", "version": "1",
                "source_url": "https://github.com/owner/repo/releases/download/v1/app.vpk",
                "queued_at": "2026-12-01T00:00:00+00:00", "last_status": "DEFERRED",
            }],
            "inflight": {
                row["app_id"]: {
                    "version": row["version"], "source_url": row["source_url"],
                    "archive_identifier": row["archive_identifier"],
                    "created_at": f"2026-12-{index + 1:02d}T00:00:00+00:00",
                }
                for index, row in enumerate(pending)
            },
        }
        items = [fresh, *pending]
        first = prioritize_deferred(items, state)
        self.assertEqual([row["app_id"] for row in first[:5]],
                         ["fresh-release", "checkpoint-0", "checkpoint-1",
                          "checkpoint-2", "checkpoint-3"])
        for index in range(4):
            state["inflight"][f"checkpoint-{index}"]["last_checked_at"] = "2026-12-15T12:00:00+00:00"
        second = prioritize_deferred(items, state)
        self.assertEqual([row["app_id"] for row in second[:3]],
                         ["fresh-release", "checkpoint-4", "checkpoint-5"])
        self.assertNotIn("no-longer-eligible", [row["app_id"] for row in second])

    def test_checkpoint_reconciliation_timestamp_is_recorded(self):
        state = {"inflight": {"fmvita": {"version": "0.6.2"}}}
        self.assertTrue(mark_checkpoint_checked(state, "fmvita"))
        self.assertTrue(state["inflight"]["fmvita"]["last_checked_at"])
        self.assertFalse(mark_checkpoint_checked(state, "missing"))

    def test_checkpoint_match_and_three_hour_backoff(self):
        checkpoint = {
            "version": "0.6.2", "source_url": candidate()["source_url"],
            "archive_identifier": candidate()["archive_identifier"],
            "title_id": "FMVITA001",
        }
        self.assertTrue(checkpoint_matches_item(checkpoint, candidate()))
        self.assertFalse(checkpoint_matches_item(checkpoint, dict(candidate(), version="0.6.3")))
        recent = {"last_checked_at": "2026-12-16T10:00:00+00:00"}
        self.assertFalse(checkpoint_recheck_due(
            recent, now=__import__("datetime").datetime.fromisoformat("2026-12-16T12:59:00+00:00")))
        self.assertTrue(checkpoint_recheck_due(
            recent, now=__import__("datetime").datetime.fromisoformat("2026-12-16T13:00:00+00:00")))


class GitPublicationTests(unittest.TestCase):
    def test_workflow_defers_only_proven_main_movement(self):
        from scripts.archive_workflow_step import main as workflow_lane

        with tempfile.TemporaryDirectory() as tmp:
            report = Path(tmp) / "main-moved.json"
            env_file = Path(tmp) / "github-env"
            env_file.touch()
            with patch.dict(os.environ, {"GITHUB_ENV": str(env_file)}), \
                 patch("scripts.archive_workflow_step.Path", return_value=report), \
                 patch("scripts.archive_workflow_step.subprocess.run") as run:
                run.return_value.returncode = 1
                self.assertEqual(workflow_lane(["archive_backup_batch", "--execute"]), 1)
                self.assertFalse(report.exists())
                self.assertEqual(env_file.read_text(), "")
                run.return_value.returncode = 75
                self.assertEqual(workflow_lane(["archive_backup_batch", "--execute"]), 0)
                self.assertEqual(json.loads(report.read_text())["status"], "DEFERRED_MAIN_MOVED")
                self.assertEqual(env_file.read_text(), "PSVA_ARCHIVE_BATCH_DEFERRED=1\n")

    def test_transient_push_rejection_with_unchanged_main(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root,
                                               stderr=subprocess.STDOUT, text=True).strip()
            git("init", "--bare", "origin.git")
            git("clone", "origin.git", "worker")
            worker = root / "worker"
            def run(*args):
                return subprocess.check_output(["git", *args], cwd=worker,
                                               stderr=subprocess.STDOUT, text=True).strip()
            run("checkout", "-b", "main")
            run("config", "user.name", "Test")
            run("config", "user.email", "test@example.invalid")
            (worker / "base.txt").write_text("base")
            run("add", ".")
            run("commit", "-m", "base")
            run("push", "origin", "main")
            (worker / "checkpoint.json").write_text("{}")
            real_run = subprocess.run
            rejected = []
            def flaky(command, *args, **kwargs):
                if command[:2] == ["git", "push"] and not rejected:
                    rejected.append(True)
                    return subprocess.CompletedProcess(command, 1, "", "transient rejection")
                return real_run(command, *args, **kwargs)
            with patch("scripts.archive_backup_batch.subprocess.run", side_effect=flaky), \
                 patch("scripts.archive_backup_batch.time.sleep"):
                git_publish(worker, ["checkpoint.json"], "checkpoint", validate=False)
            self.assertEqual(len(rejected), 1)
            self.assertEqual(run("rev-parse", "HEAD"),
                             run("ls-remote", "origin", "refs/heads/main").split()[0])

    def test_concurrent_main_changes(self):
        for remote_paths, should_retry in (
            ((".github/discord/state.json",), True),
            (("docs/SMART_DOWNLOAD_QUEUE_PENDING_20261128.md",), True),
            (("Client PSVitaAlive/include/installer/download_queue.hpp",
              "Client PSVitaAlive/source/installer/install_controller.cpp",
              "tests/test_queue_coordinator.cpp", "docs/queue.md"), True),
            (("Client PSVitaAlive/CMakeLists.txt", "Client PSVitaAlive/docs/guide.md"), True),
            (("apps/demo.json",), False),
            (("authors/demo.json",), False),
            (("categories/demo.json",), False),
            (("config/archive_backup_approved_apps.json",), False),
            (("data/archive_backup_jobs.json",), False),
            (("scripts/archive_upload_log.csv",), False),
            (("scripts/archive_backup_batch.py",), False),
            ((".github/workflows/validate.yml",), False),
            (("catalog.json",), False),
            (("docs/queue.md", "apps/demo.json"), False),
            (("tests/test_archive_backup_batch.py",), False),
            (("Client PSVitaAlive/config/catalog.json",), False),
            (("docs/config.json",), False),
            (("unknown.txt",), False),
        ):
            with self.subTest(remote_paths=remote_paths), tempfile.TemporaryDirectory() as tmp:
                parent = Path(tmp)
                def git(root, *args):
                    return subprocess.check_output(["git", *args], cwd=root,
                                                   stderr=subprocess.STDOUT, text=True).strip()
                git(parent, "init", "--bare", "origin.git")
                git(parent, "clone", "origin.git", "worker")
                worker = parent / "worker"
                git(worker, "checkout", "-b", "main")
                for key, value in (("user.name", "Test"), ("user.email", "test@example.invalid")):
                    git(worker, "config", key, value)
                (worker / "base.txt").write_text("base")
                git(worker, "add", ".")
                git(worker, "commit", "-m", "base")
                git(worker, "push", "origin", "main")
                git(parent, "clone", "-b", "main", "origin.git", "other")
                other = parent / "other"
                git(other, "config", "user.name", "Test")
                git(other, "config", "user.email", "test@example.invalid")
                for remote_path in remote_paths:
                    path = other / remote_path
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text("concurrent change")
                git(other, "add", ".")
                git(other, "commit", "-m", "concurrent update")
                git(other, "push", "origin", "main")
                (worker / "checkpoint.json").write_text("{}")
                if should_retry:
                    git_publish(worker, ["checkpoint.json"], "checkpoint", validate=False)
                    git(other, "pull", "--ff-only")
                    self.assertEqual((other / "checkpoint.json").read_text(), "{}")
                    for remote_path in remote_paths:
                        self.assertEqual((other / remote_path).read_text(), "concurrent change")
                else:
                    with self.assertRaises(Deferred) as exc:
                        git_publish(worker, ["checkpoint.json"], "checkpoint", validate=False)
                    self.assertEqual(exc.exception.status, "CATALOG_PUSH_BLOCKED")
                    (worker / "checkpoint.json").write_text('{"next": true}')
                    with patch.dict(os.environ, {"PSVA_ARCHIVE_DEFER_MAIN_MOVED": "1"}), \
                         self.assertRaises(SystemExit) as deferred:
                        git_publish(worker, ["checkpoint.json"], "checkpoint retry", validate=False)
                    self.assertEqual(deferred.exception.code, 75)
                    self.assertFalse((other / "checkpoint.json").exists())
                    self.assertEqual(git(other, "rev-parse", "HEAD"),
                                     git(other, "ls-remote", "origin", "refs/heads/main").split()[0])


class BatchTests(unittest.TestCase):
    def test_public_url_and_versioned_name_are_deterministic(self):
        self.assertEqual(expected_filename(candidate()), "fmvita v0.6.2.vpk")
        self.assertEqual(expected_filename(dict(candidate(), version="v.0.8")), "fmvita v.0.8.vpk")
        self.assertEqual(public_url("psvitaalive-fmvita", "fmvita v0.6.2.vpk"),
                         "https://archive.org/download/psvitaalive-fmvita/fmvita%20v0.6.2.vpk")
        bad = dict(candidate(), version="../../foo")
        with self.assertRaises(Deferred):
            expected_filename(bad)

    def test_preserves_nonstandard_version_labels_safely(self):
        labels = ["Alpha 0.1.0", "Nightly", "Beta Build 40", "r4", "2026-08-06",
                  "1.08switchgit-vita/switch-rsn8887", "#04d791c", "0.1f",
                  "v.1.3.7.3-1", "日本語", "a"*300]
        names = [expected_filename(dict(candidate(), version=v)) for v in labels]
        for version, name in zip(labels, names):
            self.assertEqual(name, expected_filename(dict(candidate(), version=version)))
            self.assertTrue(name.endswith(".vpk"))
            self.assertNotIn("/", name)
            self.assertNotIn("\\", name)
            self.assertLess(len(name), 230)
        self.assertEqual(len(set(n.casefold() for n in names)), len(names))
        self.assertNotEqual(expected_filename(dict(candidate(), version="Beta/1")).casefold(),
                            expected_filename(dict(candidate(), version="Beta-1")).casefold())
        self.assertNotEqual(expected_filename(dict(candidate(), version="Beta")).casefold(),
                            expected_filename(dict(candidate(), version="beta")).casefold())
        for bad in ("", "../foo", "x/../y", "a\nb", "x\x00y"):
            with self.assertRaises(Deferred):
                expected_filename(dict(candidate(), version=bad))

    def test_only_exact_enabled_approved_repo_is_eligible(self):
        self.assertTrue(source_matches_approved(candidate(), policy(), release_app()))
        disallowed = policy()
        disallowed["fmvita"]["enabled"] = False
        self.assertFalse(source_matches_approved(candidate(), disallowed, release_app()))
        foreign = dict(candidate(), source_url="https://github.com/foreign/malware/releases/download/x/a.vpk")
        self.assertFalse(source_matches_approved(foreign, policy(), release_app()))
        self.assertFalse(source_matches_approved(candidate(), policy(),
                        {**release_app(), "source_url": "https://github.com/other/app"}))

    def test_media_owned_item_without_psvitaalive_prefix_is_allowed_only_for_canonical_source(self):
        app = release_app()
        item = dict(candidate(), kind="CATALOG_BACKFILL",
                    archive_identifier="dragon-ball-z-budokai-tenkaichi-3-ps-vita")
        self.assertTrue(source_matches_approved(item, {"*": {"enabled": True}}, app))
        self.assertFalse(source_matches_approved(
            dict(item, archive_identifier="https://archive.org/evil"),
            {"*": {"enabled": True}}, app))
        self.assertFalse(source_matches_approved(
            dict(item, archive_identifier="../escape"),
            {"*": {"enabled": True}}, app))
        self.assertFalse(source_matches_approved(
            dict(item, source_url="https://github.com/foreign/app/releases/download/v1.0/a.vpk"),
            {"*": {"enabled": True}}, app))
        self.assertFalse(source_matches_approved(
            item, {"*": {"enabled": True}, "fmvita": {"enabled": False}}, app))

    def test_target_collision_any_case_never_overwrites(self):
        files = [{"name": "FMVITA V0.6.2.VPK", "size": "0"}]
        with self.assertRaises(Deferred):
            existing_file({"files": files}, "fmvita v0.6.2.vpk")

    def test_archive_and_github_redirects_reject_external_hosts(self):
        self.assertTrue(safe_host("https://ia123.us.archive.org/file", archive=True))
        self.assertFalse(safe_host("https://archive.org.evil.test/file", archive=True))
        self.assertFalse(safe_host("http://ia123.us.archive.org/file", archive=True))
        self.assertTrue(safe_host("https://release-assets.githubusercontent.com/file"))
        self.assertFalse(safe_host("https://127.0.0.1/file"))
        result = []

        class Session:
            def get(self, url, **kwargs):
                result.append(url)
                return DownloadFake(status=302, location="https://evil.test/exfil")

            def close(self):
                pass

        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(Deferred):
                stream_download(candidate()["source_url"], Path(tmp) / "file",
                                5 * 1024 * 1024, session=Session())
        self.assertEqual(len(result), 1, "Never contact an untrusted redirected host")

    def test_size_and_digest_of_public_download_are_checked(self):
        data = b"PK\x03\x04more-archive-content"
        md5 = hashlib.md5(data).hexdigest()
        sha = hashlib.sha256(data).hexdigest()

        class Session:
            def get(self, url, **kwargs):
                return DownloadFake(content=data)

            def close(self):
                pass

        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "asset.vpk"
            self.assertEqual(stream_download("https://archive.org/download/identifier/file.vpk",
                                             target, len(data), archive=True, session=Session()),
                             (len(data), md5, sha))
            with self.assertRaises(Deferred):
                stream_download("https://archive.org/download/identifier/file.vpk",
                                target, len(data) - 1, archive=True, session=Session())

    def test_same_version_catalog_mutation_only_changes_main_vpk(self):
        app = release_app()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(app), encoding="utf-8")
            target, proposal, compact = candidate_proposal(root, candidate(), {})
            self.assertEqual(target, path)
            self.assertFalse(compact)
            self.assertEqual(proposal["links"][1], app["links"][1])
            self.assertEqual(proposal["version"], app["version"])
            self.assertTrue(proposal["links"][0]["url"].startswith("https://archive.org/download/psvitaalive-fmvita/"))
            save_canonical(path, proposal, compact)
            after = json.loads(path.read_text("utf-8"))
            self.assertEqual(after["links"][1], app["links"][1])

    def test_catalog_backfill_never_changes_approved_version_or_other_links(self):
        app = release_app()
        app["status"] = "Archive"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(app), encoding="utf-8")
            input_candidate = dict(candidate(), kind="CATALOG_BACKFILL")
            output_path, updated, compact = candidate_proposal(root, input_candidate, {})
            self.assertEqual(output_path, path)
            self.assertFalse(compact)
            self.assertEqual(updated["status"], "Archive")
            self.assertEqual(updated["version"], app["version"])
            self.assertEqual(updated["version_date"], app["version_date"])
            self.assertEqual(updated["links"][1:], app["links"][1:])
            self.assertEqual(
                updated["links"][0]["url"],
                public_url("psvitaalive-fmvita", "fmvita v0.6.2.vpk"),
            )

    def test_new_release_cannot_use_unrelated_proposal(self):
        app = release_app()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(app), encoding="utf-8")
            new = dict(candidate("NEW_RELEASE"), version="0.6.3")
            with self.assertRaises(Deferred):
                candidate_proposal(root, new, {})
            proposal = json.loads(json.dumps(app))
            proposal["version"], proposal["version_date"], proposal["size"] = "0.6.3", "2026-11-22", 2071824
            proposal["links"][0]["url"] = new["source_url"]
            _, updated, _ = candidate_proposal(root, new, {path: proposal})
            self.assertEqual(updated["version"], "0.6.3")
            self.assertEqual(updated["version_date"], "2026-11-22")
            self.assertEqual(updated["links"][1], app["links"][1])

    def test_processing_404_does_not_abort_other_jobs(self):
        self.assertFalse(should_stop_batch("VERIFYING"))
        self.assertFalse(should_stop_batch("PUBLISHED_VERIFIED"))
        self.assertFalse(should_stop_batch("WAITING_ARCHIVE"))
        self.assertTrue(should_stop_batch("UPLOAD_RESULT_UNCERTAIN"))
        self.assertTrue(should_stop_batch("CATALOG_PUSH_BLOCKED"))

    def test_state_persists_for_recovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            state = load_state(root)
            state["inflight"]["fmvita"] = {"version": "0.6.2", "status": "TRANSFER_PREPARED"}
            write_state(root, state)
            self.assertEqual(load_state(root)["inflight"]["fmvita"]["status"], "TRANSFER_PREPARED")

    def test_media_inferred_item_requires_private_owner_check_before_download(self):
        app = release_app()
        app["icon"] = "https://archive.org/download/battle-for-bikini-bottom-vita/icon0.png"
        app["screenshots"] = [
            "https://archive.org/download/battle-for-bikini-bottom-vita/shot0.png",
            "https://archive.org/download/battle-for-bikini-bottom-vita/shot1.png",
        ]
        app["links"].append({
            "type": "Game Files", "name": "Game Files other item",
            "url": "https://archive.org/download/foreign-assets/data.zip",
        })
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            (root / "apps/fmvita.json").write_text(json.dumps(app), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n", encoding="utf-8")
            with patch("scripts.archive_backup_batch.load_policy",
                       return_value={"*": {"enabled": True}}), \
                 patch("scripts.archive_backup_batch.owned_metadata",
                       side_effect=Deferred("PENDING_MANUAL", "wrong uploader")) as owner, \
                 patch("scripts.archive_backup_batch.download_source") as download, \
                 patch("scripts.archive_backup_batch.attempt_upload") as upload:
                with self.assertRaises(Deferred) as caught:
                    run_one(root, dict(candidate(), kind="CATALOG_BACKFILL",
                                       archive_identifier="battle-for-bikini-bottom-vita"), {},
                            {"schema_version": 1, "inflight": {}},
                            ("ACCESS", "SECRET", "owner@example.test"), max_file=10*MIB)
            self.assertEqual(caught.exception.status, "PENDING_MANUAL")
            owner.assert_called_once_with("battle-for-bikini-bottom-vita", "owner@example.test")
            download.assert_not_called()
            upload.assert_not_called()

    def test_unconfirmed_checkpoint_is_read_only_and_does_not_block_others(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            (root / "apps/fmvita.json").write_text(json.dumps(release_app()), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\n", encoding="utf-8")
            state = {"schema_version": 1, "inflight": {
                "fmvita": {
                    "version": "0.6.2", "filename": "fmvita v0.6.2.vpk",
                    "source_url": candidate()["source_url"],
                    "archive_identifier": candidate()["archive_identifier"],
                    "size_bytes": 2071824, "title_id": "FMVITA001",
                    "sha256": "b" * 64, "md5": "a" * 32,
                    "status": "TRANSFER_PREPARED",
                }}}
            mock_md = {"metadata": {"uploader": "owner@example.test"}, "files": []}
            with (
                patch("scripts.archive_backup_batch.load_policy", return_value=policy()),
                patch("scripts.archive_backup_batch.owned_metadata", return_value=mock_md),
                patch("scripts.archive_backup_batch.verify_public_download",
                      side_effect=Deferred("VERIFYING", "public file not visible")) as public,
                patch("scripts.archive_backup_batch.download_source") as download,
                patch("scripts.archive_backup_batch.attempt_upload") as upload,
            ):
                with self.assertRaises(Deferred) as caught:
                    run_one(root, candidate(), {}, state, ("ACCESS", "SECRET", "owner@example.test"),
                            max_file=10 * MIB)
            self.assertEqual(caught.exception.status, "VERIFYING")
            public.assert_called_once()
            download.assert_not_called()
            upload.assert_not_called()
            self.assertEqual(state["inflight"]["fmvita"]["reconcile_checks"], 1)
            self.assertFalse(should_stop_batch("VERIFYING"))

    def test_public_file_can_complete_checkpoint_when_manifest_lags(self):
        name = "fmvita v0.6.2.vpk"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(release_app()), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\n", encoding="utf-8")
            state = {"schema_version": 1, "inflight": {"fmvita": {
                "version": "0.6.2", "filename": name,
                "source_url": candidate()["source_url"],
                "archive_identifier": "psvitaalive-fmvita",
                "status": "TRANSFER_PREPARED", "size_bytes": 2071824,
                "title_id": "FMVITA001", "sha256": "b" * 64, "md5": "a" * 32,
            }}}
            md = {"metadata": {"uploader": "owner@example.test"}, "files": []}
            with (
                patch("scripts.archive_backup_batch.load_policy", return_value=policy()),
                patch("scripts.archive_backup_batch.owned_metadata", return_value=md),
                patch("scripts.archive_backup_batch.verify_public_download") as verify_public,
                patch("scripts.archive_backup_batch.download_source") as download,
                patch("scripts.archive_backup_batch.attempt_upload") as upload,
            ):
                status, _ = run_one(
                    root, dict(candidate(), kind="CATALOG_BACKFILL"), {},
                    state, ("ACCESS", "SECRET", "owner@example.test"),
                    max_file=10 * MIB, publish=lambda *args, **kwargs: None)
            self.assertEqual(status, "PUBLISHED_VERIFIED")
            verify_public.assert_called_once_with(
                "psvitaalive-fmvita", name, 2071824, "b" * 64)
            download.assert_not_called()
            upload.assert_not_called()
            self.assertNotIn("fmvita", state["inflight"])
            updated = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(updated["links"][0]["url"], public_url("psvitaalive-fmvita", name))

    def test_spaced_checkpoint_checks_make_identical_retry_ready(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            (root / "apps/fmvita.json").write_text(json.dumps(release_app()), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\n", encoding="utf-8")
            checkpoint = {
                "version": "0.6.2", "filename": "fmvita v0.6.2.vpk",
                "source_url": candidate()["source_url"],
                "archive_identifier": "psvitaalive-fmvita",
                "status": "TRANSFER_PREPARED", "size_bytes": 2071824,
                "title_id": "FMVITA001", "sha256": "b" * 64, "md5": "a" * 32,
                "reconcile_checks": 2, "retry_uploads": 0,
            }
            state = {"schema_version": 1, "inflight": {"fmvita": checkpoint}}
            md = {"metadata": {"uploader": "owner@example.test"}, "files": []}
            with (
                patch("scripts.archive_backup_batch.load_policy", return_value=policy()),
                patch("scripts.archive_backup_batch.owned_metadata", return_value=md),
                patch("scripts.archive_backup_batch.verify_public_download",
                      side_effect=Deferred("VERIFYING", "not published")),
            ):
                with self.assertRaises(Deferred) as caught:
                    run_one(root, candidate(), {}, state,
                            ("ACCESS", "SECRET", "owner@example.test"), max_file=10 * MIB)
            self.assertEqual(caught.exception.status, "VERIFYING")
            self.assertEqual(checkpoint["reconcile_checks"], 3)
            self.assertEqual(checkpoint["recovery_status"], "RETRY_READY")

    def test_retry_ready_reuploads_only_the_same_checkpointed_version_and_bytes(self):
        name = "fmvita v0.6.2.vpk"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(release_app()), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\\n", encoding="utf-8")
            checkpoint = {
                "version": "0.6.2", "filename": name,
                "source_url": candidate()["source_url"],
                "archive_identifier": "psvitaalive-fmvita",
                "status": "TRANSFER_PREPARED", "size_bytes": 2071824,
                "title_id": "FMVITA001", "sha256": "b" * 64, "md5": "a" * 32,
                "reconcile_checks": 3, "retry_uploads": 0,
                "recovery_status": "RETRY_READY",
            }
            state = {"schema_version": 1, "inflight": {"fmvita": checkpoint}}
            md = {"metadata": {"uploader": "owner@example.test"}, "files": []}
            uploaded = []
            def upload(item, *_args):
                uploaded.append((item["version"], item["source_url"]))
                self.assertEqual(state["inflight"]["fmvita"]["retry_uploads"], 1)
            persisted = []
            def publish(*args, **kwargs):
                persisted.append(json.loads(json.dumps(state)))
            with (
                patch("scripts.archive_backup_batch.load_policy", return_value=policy()),
                patch("scripts.archive_backup_batch.owned_metadata", return_value=md),
                patch("scripts.archive_backup_batch.download_source",
                      return_value=("a" * 32, "b" * 64)) as download,
                patch("scripts.archive_backup_batch.verify_file_metadata"),
                patch("scripts.archive_backup_batch.verify_public_download"),
                patch("scripts.archive_backup_batch.attempt_upload", side_effect=upload) as attempt,
            ):
                status, _ = run_one(
                    root, candidate(), {}, state, ("ACCESS", "SECRET", "owner@example.test"),
                    max_file=10 * MIB, publish=publish)
            self.assertEqual(status, "PUBLISHED_VERIFIED")
            self.assertEqual(uploaded, [("0.6.2", candidate()["source_url"])])
            download.assert_called_once()
            attempt.assert_called_once()
            self.assertTrue(persisted)
            self.assertEqual(persisted[0]["inflight"]["fmvita"]["retry_uploads"], 1)
            self.assertNotIn("fmvita", state["inflight"])

    def test_existing_checkpoint_verifies_remote_and_publishes_without_second_put(self):
        app = release_app()
        name = "fmvita v0.6.2.vpk"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(app), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\n", encoding="utf-8")
            state = {"schema_version": 1, "inflight": {"fmvita": {
                "version": "0.6.2", "filename": name,
                "source_url": candidate()["source_url"],
                "archive_identifier": "psvitaalive-fmvita",
                "status": "TRANSFER_PREPARED", "size_bytes": 2071824,
                "title_id": "FMVITA001", "sha256": "b" * 64, "md5": "a" * 32,
                "reconcile_checks": 0, "retry_uploads": 0,
            }}}
            md = {"metadata": {"uploader": "owner@example.test"},
                  "files": [{"name": name, "size": "2071824",
                             "md5": "a" * 32}]}
            with patch("scripts.archive_backup_batch.load_policy",
                       return_value=policy()), \
                 patch("scripts.archive_backup_batch.owned_metadata",
                       return_value=md), \
                 patch("scripts.archive_backup_batch.download_source",
                       return_value=("a" * 32, "b" * 64)) as download, \
                 patch("scripts.archive_backup_batch.verify_file_metadata") as verify_md, \
                 patch("scripts.archive_backup_batch.verify_public_download") as verify_public, \
                 patch("scripts.archive_backup_batch.attempt_upload") as upload:
                published = []
                status, detail = run_one(
                    root, dict(candidate(), kind="CATALOG_BACKFILL"), {},
                    state, ("ACCESS", "SECRET", "owner@example.test"),
                    max_file=10 * MIB, publish=lambda *args, **kwargs: published.append(args)
                )
            self.assertEqual(status, "PUBLISHED_VERIFIED")
            download.assert_not_called()
            verify_md.assert_not_called()
            verify_public.assert_called_once_with(
                "psvitaalive-fmvita", name, 2071824, "b" * 64)
            upload.assert_not_called()
            self.assertNotIn("fmvita", state["inflight"])
            self.assertEqual(len(published), 1)
            updated = json.loads(path.read_text("utf-8"))
            self.assertEqual(updated["version"], app["version"])
            self.assertEqual(updated["version_date"], app["version_date"])
            self.assertEqual(updated["links"][1:], app["links"][1:])
            self.assertEqual(updated["links"][0]["url"], public_url(
                "psvitaalive-fmvita", name))

    def test_newer_version_retires_uncertain_checkpoint_and_preserves_new_vpk(self):
        app = release_app()
        item = dict(candidate(), kind="CATALOG_BACKFILL")
        old = {"version": "0.6.1", "filename": "fmvita v0.6.1.vpk",
               "source_url": item["source_url"].replace("0.6.2", "0.6.1"),
               "archive_identifier": item["archive_identifier"],
               "status": "TRANSFER_PREPARED"}
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            path = root / "apps/fmvita.json"
            path.write_text(json.dumps(app), encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\n", encoding="utf-8")
            state = {"schema_version": 1, "inflight": {"fmvita": old}}
            md = {"files": []}
            snapshots = []
            def publish(*args, **kwargs):
                snapshots.append(load_state(root))
            def upload_new(item, *args):
                self.assertEqual(item["version"], "0.6.2")
                persisted = load_state(root)
                self.assertEqual(persisted["inflight"]["fmvita"]["version"], "0.6.2")
                self.assertEqual(persisted["superseded"]["fmvita"][old["filename"]]["version"], "0.6.1")
            with patch("scripts.archive_backup_batch.load_policy", return_value=policy()), \
                 patch("scripts.archive_backup_batch.owned_metadata", return_value=md), \
                 patch("scripts.archive_backup_batch.download_source",
                       return_value=("a"*32, "b"*64)), \
                 patch("scripts.archive_backup_batch.verify_file_metadata"), \
                 patch("scripts.archive_backup_batch.verify_public_download"), \
                 patch("scripts.archive_backup_batch.attempt_upload", side_effect=upload_new) as upload:
                status, _ = run_one(root, item, {}, state, ("a", "s", "owner"),
                                    max_file=10*MIB, publish=publish)
            self.assertEqual(status, "PUBLISHED_VERIFIED")
            upload.assert_called_once()
            self.assertEqual(len(snapshots), 3)
            self.assertNotIn("fmvita", snapshots[0]["inflight"])
            self.assertEqual(snapshots[0]["superseded"]["fmvita"][old["filename"]]["recovery_status"],
                             "SUPERSEDED_ABANDONED")
            self.assertNotIn("fmvita", state["inflight"])
            self.assertEqual(json.loads(path.read_text())["version"], "0.6.2")

    def test_superseded_reconciliation_is_read_only_and_does_not_downgrade(self):
        from scripts.archive_backup_batch import reconcile_historical
        app = release_app()
        old = {"version": "0.6.1", "filename": "fmvita v0.6.1.vpk",
               "source_url": candidate()["source_url"].replace("0.6.2", "0.6.1"),
               "archive_identifier": candidate()["archive_identifier"]}
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "scripts").mkdir()
            path = root / "apps/fmvita.json"
            before = json.dumps(app)
            path.write_text(before, encoding="utf-8")
            (root / "scripts/archive_upload_log.csv").write_text(
                "app_id,identifier,status,files,error,url\n"
                "fmvita,psvitaalive-fmvita,ok,old.vpk,,\n", encoding="utf-8")
            md = {"files": [{"name": old["filename"], "size": "1234", "md5": "a"*32}]}
            with patch("scripts.archive_backup_batch.load_policy", return_value=policy()), \
                 patch("scripts.archive_backup_batch.owned_metadata", return_value=md), \
                 patch("scripts.archive_backup_batch.download_source",
                       return_value=("a"*32, "b"*64)), \
                 patch("scripts.archive_backup_batch.stream_download",
                       return_value=(1234, "a"*32, "b"*64)), \
                 patch("scripts.archive_backup_batch.attempt_upload") as upload:
                status, _ = reconcile_historical(root, "fmvita", old["filename"], old,
                                                 "owner", max_file=10*MIB)
            self.assertEqual(status, "HISTORICAL_VERIFIED")
            upload.assert_not_called()
            self.assertEqual(path.read_text(), before)

    def test_historical_rechecks_are_bounded_and_preserve_checkpoint(self):
        from scripts.archive_backup_batch import recover_one_historical
        old = {"version": "0.6.1", "recovery_status": "NOT_VISIBLE", "checks": 0}
        state = {"schema_version": 1, "inflight": {},
                 "superseded": {"fmvita": {"fmvita v0.6.1.vpk": old}}}
        with tempfile.TemporaryDirectory() as tmp, \
             patch("scripts.archive_backup_batch.reconcile_historical",
                   side_effect=Deferred("VERIFYING", "not visible")) as check:
            root = Path(tmp)
            publish = lambda *args, **kwargs: None
            for attempt in range(3):
                if attempt:
                    old["last_checked_at"] = "2020-01-01T00:00:00+00:00"
                result = recover_one_historical(root, state, "owner",
                                                max_file=10*MIB, publish=publish)
                self.assertIsNotNone(result)
                if attempt == 0:
                    self.assertIsNone(recover_one_historical(root, state, "owner",
                                                             max_file=10*MIB, publish=publish))
            self.assertEqual(check.call_count, 3)
            self.assertEqual(old["recovery_status"], "PENDING_MANUAL")
            self.assertEqual(load_state(root)["superseded"]["fmvita"]["fmvita v0.6.1.vpk"]["checks"], 3)
            self.assertIsNone(recover_one_historical(root, state, "owner",
                                                     max_file=10*MIB, publish=publish))

    def test_older_or_equal_checkpoint_cannot_replace_active_transfer(self):
        from scripts.archive_backup_batch import retire_older_checkpoint
        old = {"version": "0.6.3", "filename": "fmvita v0.6.3.vpk",
               "archive_identifier": candidate()["archive_identifier"]}
        state = {"schema_version": 1, "inflight": {"fmvita": old}}
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(Deferred):
                retire_older_checkpoint(Path(tmp), candidate(), state, {"files": []})
        self.assertEqual(state["inflight"]["fmvita"], old)

    def test_all_nonexcluded_apps_are_autoeligible_without_spdx(self):
        default_policy = {"*": {"enabled": True}}
        app = release_app()
        self.assertTrue(source_matches_approved(candidate(), default_policy, app))
        another = dict(candidate(), app_id="another-psvita-app")
        self.assertTrue(source_matches_approved(another, default_policy, app))
        disabled = {**default_policy, "fmvita": {"enabled": False}}
        self.assertFalse(source_matches_approved(candidate(), disabled, app))
        foreign = dict(candidate(), source_url="https://github.com/stranger/repo/releases/download/a/file.vpk")
        self.assertFalse(source_matches_approved(foreign, default_policy, app))

    def test_policy_v2_defaults_on_and_explicit_exclusions(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "config").mkdir()
            policy_file = root / "config/archive_backup_approved_apps.json"
            policy_file.write_text(json.dumps({
                "schema_version": 2, "default_enabled": True,
                "excluded_apps": ["blocked-game"],
            }), encoding="utf-8")
            rules = load_policy(root)
            self.assertTrue(policy_entry(rules, "fmvita")["enabled"])
            self.assertFalse(policy_entry(rules, "blocked-game")["enabled"])
            policy_file.write_text(json.dumps({
                "schema_version": 2, "default_enabled": True,
                "excluded_apps": ["blocked-game", "blocked-game"],
            }), encoding="utf-8")
            with self.assertRaises(ValueError):
                load_policy(root)



    def test_official_size_not_catalog_estimate(self):
        from scripts.archive_backup_batch import official_asset_metadata
        item = dict(candidate(), size_bytes=123)
        asset = {"name": "FileManager_v0.6.2.vpk", "state": "uploaded",
                 "size": 2071824, "digest": "sha256:" + "a"*64,
                 "browser_download_url": item["source_url"]}
        response = SimpleNamespace(status_code=200,
            json=lambda: {"tag_name": "v0.6.2", "draft": False, "assets": [asset]})
        self.assertEqual(official_asset_metadata(item, get=lambda *a, **k: response),
                         (2071824, "a"*64))
        self.assertEqual(item["size_bytes"], 123)

    def test_missing_official_metadata_blocks(self):
        from scripts.archive_backup_batch import official_asset_metadata
        with self.assertRaises(Deferred):
            official_asset_metadata(candidate(), get=lambda *a, **k: SimpleNamespace(status_code=404))

    def test_source_digest_and_exact_real_size_still_required(self):
        from scripts.archive_backup_batch import download_source
        data = b"PK\x03\x04actual bytes"
        with tempfile.TemporaryDirectory() as td:
            target = Path(td) / "app.vpk"
            def download(url, path, limit):
                path.write_bytes(data)
                return len(data), hashlib.md5(data).hexdigest(), hashlib.sha256(data).hexdigest()
            with patch("scripts.archive_backup_batch.stream_download", side_effect=download):
                item = dict(candidate(), size_bytes=len(data), source_sha256=hashlib.sha256(data).hexdigest())
                download_source(item, target, max_file=100)
                with self.assertRaises(Deferred):
                    download_source(dict(item, source_sha256="b"*64), target, max_file=100)
                with self.assertRaises(Deferred):
                    download_source(dict(item, size_bytes=1), target, max_file=100)


class HostedOwnershipAuditTests(unittest.TestCase):
    def test_audit_classifies_manifest_without_authorizing_uploads(self):
        from scripts.archive_backup_batch import audit_existing_hosted
        from scripts.archive_backup_batch_preview import candidates
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            for app_id in ("alpha", "bravo", "charlie"):
                record = {"id": app_id, "title_id": app_id.upper() + "0000", "status": "Legacy",
                          "links": [{"type": "Download", "name": "VPK",
                                     "url": f"https://archive.org/download/{app_id}/app.vpk"}]}
                (root / "apps" / (app_id + ".json")).write_text(json.dumps(record))
            queue, reviews = candidates(root)
            self.assertEqual(queue, [])
            self.assertEqual(len(reviews), 3)
            def fetch(identifier):
                owner = {"alpha": "private@example.test", "bravo": "external@example.test", "charlie": ""}[identifier]
                return {"metadata": {"uploader": owner}, "files": [{"name": "app.vpk"}]}
            audit = audit_existing_hosted(root, reviews, "private@example.test", fetch=fetch)
            self.assertEqual(audit["checked"], 3)
            self.assertEqual([r["status"] for r in audit["rows"]],
                             ["HOSTED_OWNED", "HOSTED_EXTERNAL", "HOSTED_OWNER_UNKNOWN"])
            self.assertTrue(all(r["file_status"] == "PRESENT" for r in audit["rows"]))
            self.assertNotIn("@example.test", json.dumps(audit))
            self.assertEqual(audit_existing_hosted(root, reviews, "", fetch=fetch)["checked"], 0)
            first = audit_existing_hosted(root, reviews, "private@example.test", fetch=fetch, max_items=1, run_number=1)
            second = audit_existing_hosted(root, reviews, "private@example.test", fetch=fetch, max_items=1, run_number=2)
            self.assertNotEqual(first["rows"][0]["app_id"], second["rows"][0]["app_id"])


if __name__ == "__main__":
    unittest.main()
