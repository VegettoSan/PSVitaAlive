import unittest
import json
import hashlib
import io
import struct
import tempfile
import zipfile
from pathlib import Path
from unittest.mock import patch
from collections import Counter
from datetime import datetime, timezone
from types import SimpleNamespace
from scripts import archive_new_items_batch as b
from scripts.archive_backup_batch import Deferred


class NewItemsBatchTests(unittest.TestCase):
    def app(self, app_id):
        s = b.APPROVED[app_id]
        return {"id": app_id, "title_id": s["title_id"], "name": s["name"],
                "version": s["version"], "status": "Verified", "size": s["size"],
                "links": [{"type": "Download", "name": "VPK", "url": b.source_url(s)},
                          {"type": "Repository", "name": "Source", "url": "https://github.com/" + s["repo"]}]}

    def test_approved_exact_sources(self):
        for app_id, spec in b.APPROVED.items():
            self.assertEqual(b.check_candidate(self.app(app_id), app_id, spec,
                Counter({spec["title_id"]: 1}))["size"], spec["size"])

    def test_changed_version_blocks_but_estimate_does_not(self):
        s = b.APPROVED["tntv"]
        app = self.app("tntv")
        app["version"] = "1.06"
        with self.assertRaises(Deferred):
            b.check_candidate(app, "tntv", s, Counter({s["title_id"]: 1}))
        for estimate in (1, s["size"] + 1048576, None):
            app = self.app("tntv")
            app["size"] = estimate
            b.check_candidate(app, "tntv", s, Counter({s["title_id"]: 1}))

    def test_release_artwork_same_repo_only(self):
        s = b.APPROVED["supertuxkart-vita"]
        self.assertTrue(b.source_artwork("https://github.com/edgarlugo/stk-code/releases/download/vita-1.0/screenshot-1.png", s))
        self.assertFalse(b.source_artwork("https://github.com/other/stk-code/releases/download/vita-1.0/screenshot-1.png", s))
        self.assertFalse(b.source_artwork("https://github.com/edgarlugo/stk-code/releases/download/vita-1.0/game.zip", s))

    def test_reuses_owned_game_files_item_for_missing_vpk(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "apps").mkdir()
            app = self.app("tntv")
            app["links"].append({"type": "Game Files", "name": "Game Files",
                                 "url": "https://archive.org/download/psvitaalive-tntv/Game%20Files.zip"})
            (root / "apps" / "tntv.json").write_text(json.dumps(app), encoding="utf-8")
            counts = Counter({"NTET00001": 1})
            remote = {"metadata": {"uploader": "owner@example.org"}, "files": []}
            info = {"size": 123, "md5": "b" * 32, "sha256": "a" * 64}
            def fake_stage(current_app, item, folder, spec, root):
                return {b.expected_filename(item): info, "SOURCES.txt": info}, {}
            with patch.object(b, "load_policy", return_value={}), \
                 patch.object(b, "policy_entry", return_value={"enabled": True}), \
                 patch.object(b, "catalog_current_asset", return_value=({
                     "version": "1.05", "url": b.source_url(b.APPROVED["tntv"])}, "catalog Download/VPK")), \
                 patch.object(b, "reserved_identifiers", return_value=set()), \
                 patch.object(b.initial, "lookup", return_value=remote), \
                 patch.object(b.initial, "require_owner"), \
                 patch.object(b.initial, "existing_file", return_value=None), \
                 patch.object(b, "stage", side_effect=fake_stage), \
                 patch.object(b, "checkpoint"), \
                 patch.object(b.initial, "transfer_batch") as transfer, \
                 patch.object(b.initial, "verify_batch"), \
                 patch.object(b, "publish"), \
                 patch("scripts.archive_zip_publication.pending_creation", return_value=False), \
                 patch.object(b.initial, "select_destination") as select:
                outcome = b.run_one(root, "tntv", b.APPROVED["tntv"],
                                    ("access", "secret", "owner@example.org"), counts)
            self.assertEqual(outcome, "PUBLISHED_VERIFIED")
            self.assertEqual(transfer.call_args.args[2], "psvitaalive-tntv")
            self.assertEqual(set(transfer.call_args.args[3]), {b.expected_filename({
                "app_id": "tntv", "version": "1.05"})})
            self.assertTrue(transfer.call_args.kwargs["existing_item"])
            select.assert_not_called()

    def test_matching_title_id_search_hit_is_reused_for_initial_preservation(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "apps").mkdir()
            app = self.app("tntv")
            (root / "apps" / "tntv.json").write_text(json.dumps(app), encoding="utf-8")
            counts = Counter({"NTET00001": 1})
            identifier = "legacy-tntv-same-title-id"
            remote = {"metadata": {"uploader": "owner@example.org",
                                         "title_id": "OLD000001",
                                         "source": "https://github.com/T64NCollection/TNTV"},
                      "files": [{"name": "TNTV-old.vpk", "size": "123",
                                 "md5": "a" * 32}]}
            info = {"size": 123, "md5": "b" * 32, "sha256": "c" * 64}

            def fetch_metadata(candidate):
                return remote if candidate == identifier else {}

            def fake_stage(current_app, item, folder, spec, root):
                return {b.expected_filename(item): info, "SOURCES.txt": info}, {}

            with patch.object(b, "load_policy", return_value={}), \
                 patch.object(b, "policy_entry", return_value={"enabled": True}), \
                 patch.object(b, "catalog_current_asset", return_value=({
                     "version": "1.05", "url": b.source_url(b.APPROVED["tntv"])}, "catalog Download/VPK")), \
                 patch.object(b, "reserved_identifiers", return_value=set()), \
                 patch.object(b.initial, "fetch_item_metadata", side_effect=fetch_metadata), \
                 patch.object(b.initial, "search_pilot", return_value=[identifier]), \
                 patch.object(b, "verify_archive_search_vpks", return_value=True) as verify_vpks, \
                 patch.object(b.initial, "require_owner"), \
                 patch.object(b.initial, "existing_file", return_value=None), \
                 patch.object(b, "stage", side_effect=fake_stage), \
                 patch.object(b, "checkpoint"), \
                 patch.object(b.initial, "transfer_batch") as transfer, \
                 patch.object(b.initial, "verify_batch"), \
                 patch.object(b, "publish"), \
                 patch("scripts.archive_zip_publication.pending_creation", return_value=False):
                outcome = b.run_one(root, "tntv", b.APPROVED["tntv"],
                                    ("access", "secret", "owner@example.org"), counts)

            self.assertEqual(outcome, "PUBLISHED_VERIFIED")
            self.assertEqual(verify_vpks.call_args.args[0], identifier)
            self.assertEqual(verify_vpks.call_args.args[2], "NTET00001")
            self.assertEqual(transfer.call_args.args[2], identifier)
            self.assertEqual(set(transfer.call_args.args[3]), {
                b.expected_filename({"app_id": "tntv", "version": "1.05"})})
            self.assertTrue(transfer.call_args.kwargs["existing_item"])

    def test_duplicate_title_id_blocks(self):
        s = b.APPROVED["tntv"]
        with self.assertRaises(Deferred):
            b.check_candidate(self.app("tntv"), "tntv", s, Counter({s["title_id"]: 2}))

    def test_state_paths_are_isolated(self):
        self.assertNotEqual(b.job_path("tntv"), b.job_path("vitatwitch"))
        with self.assertRaises(Deferred):
            b.job_path("vitaforge")

    def test_artwork_requires_same_repository(self):
        s = b.APPROVED["tntv"]
        self.assertTrue(b.source_artwork("https://raw.githubusercontent.com/T64NCollection/TNTV/v1.05/sce_sys/icon0.png", s))
        self.assertFalse(b.source_artwork("https://raw.githubusercontent.com/other/TNTV/main/icon.png", s))
        self.assertFalse(b.source_artwork("https://github.com/T64NCollection/TNTV/blob/main/icon.png", s))

    def test_metadata_keeps_correct_creator_and_source(self):
        for app_id, spec in b.APPROVED.items():
            md = b.metadata(self.app(app_id), spec)
            self.assertEqual(md["creator"], spec["creator"])
            self.assertEqual(md["source"], "https://github.com/" + spec["repo"])


    def test_automatic_identity_does_not_use_approximate_size(self):
        app = self.app("tntv")
        app["size"] = 1
        spec = b.automatic_identity(app, "tntv", Counter({"NTET00001": 1}))
        self.assertEqual(spec["url"], b.source_url(b.APPROVED["tntv"]))
        self.assertNotIn("size", spec)

    def test_automatic_identity_preserves_multilingual_names(self):
        for name in ("云音", "日本語", "테스트 게임", "Музыкальный плеер", "Música", "العربية", "Descent ディセント"):
            with self.subTest(name=name):
                app = self.app("tntv")
                app["name"] = name
                spec = b.automatic_identity(app, "tntv", Counter({app["title_id"]: 1}))
                self.assertEqual(spec["name"], name)
                self.assertEqual(spec["search_title"], name)
                self.assertEqual(app["name"], name)
                with self.assertRaises(Deferred):
                    b.automatic_identity(app, "tntv", Counter({app["title_id"]: 2}))
        for name in ("", "!!!", "x\u202e", "x\x00"):
            app = self.app("tntv")
            app["name"] = name
            with self.assertRaises(Deferred):
                b.automatic_identity(app, "tntv", Counter({app["title_id"]: 1}))

    def queue_fixture(self, root, pending_count=5):
        (root / "apps").mkdir()
        (root / b.STATE_DIR).mkdir(parents=True)
        ids = [f"pending-{i}" for i in range(pending_count)] + ["new-a", "new-b"]
        counts = Counter()
        for i, app_id in enumerate(ids):
            app = self.app("tntv")
            app.update(id=app_id, title_id=f"APP{i:06d}", name=app_id)
            counts[app["title_id"]] = 1
            (root / "apps" / (app_id + ".json")).write_text(json.dumps(app))
            if app_id.startswith("pending"):
                b.write_job(root, app_id, {"app_id": app_id, "status": "CREATING",
                                           "identifier": "psvitaalive-" + app_id})
        return counts

    def test_pending_and_unfinished_pilots_do_not_block_new_apps(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            counts = self.queue_fixture(root, pending_count=9)
            def run_one(root, app_id, spec, creds, counts):
                if app_id.startswith("pending"):
                    raise Deferred("VERIFYING", "still processing")
                b.write_job(root, app_id, {"app_id": app_id, "status": "CREATING"})
                return "VERIFYING"
            with patch.object(b, "load_policy", return_value={"*": {"enabled": True}}), \
                 patch.object(b, "upload_map", return_value={}), \
                 patch.object(b, "auto_spec", return_value={"size": b.MAX_VPK_BYTES // b.MAX_RESUME}), \
                 patch.object(b, "run_one", side_effect=run_one) as run:
                rows = b.automatic_queue(root, (), counts, execute=True)
            called = [c.args[1] for c in run.call_args_list]
            self.assertEqual(len([x for x in called if x.startswith("pending")]), b.MAX_RESUME)
            self.assertIn("new-a", called)
            self.assertIn("new-b", called)
            self.assertFalse(any(r["status"] == "PHASE_PENDING" for r in rows))

    def test_six_new_items_in_same_run_without_waiting_for_verification(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            counts = self.queue_fixture(root, pending_count=0)
            for i in range(7):
                app_id = f"extra-{i}"
                app = self.app("tntv")
                app.update(id=app_id, title_id=f"EXTRA{i:04d}", name=app_id)
                counts[app["title_id"]] = 1
                (root / "apps" / (app_id + ".json")).write_text(json.dumps(app))
            def run_one(root, app_id, spec, creds, counts):
                b.write_job(root, app_id, {"app_id": app_id, "status": "CREATING"})
                raise Deferred("VERIFYING", "not public yet")
            with patch.object(b, "load_policy", return_value={"*": {"enabled": True}}), \
                 patch.object(b, "upload_map", return_value={}), \
                 patch.object(b, "auto_spec", return_value={"size": 1024}), \
                 patch.object(b, "run_one", side_effect=run_one) as run:
                rows = b.automatic_queue(root, (), counts, execute=True)
            self.assertEqual(run.call_count, 6)
            self.assertEqual(sum(r["status"] == "VERIFYING" for r in rows), 6)
            self.assertEqual(sum(r["status"] == "DEFERRED" for r in rows), 3)

    def test_twenty_new_items_drain_over_multiple_runs(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            counts = self.queue_fixture(root, pending_count=0)
            for i in range(18):
                app_id = f"extra-{i:02d}"
                app = self.app("tntv")
                app.update(id=app_id, title_id=f"EXTRA{i:04d}", name=app_id)
                counts[app["title_id"]] = 1
                (root / "apps" / (app_id + ".json")).write_text(json.dumps(app))
            started, resumed = set(), set()
            def run_one(root, app_id, spec, creds, counts):
                if b.read_job(root, app_id):
                    self.assertIn(app_id, started)
                    resumed.add(app_id)
                    b.write_job(root, app_id, {"app_id": app_id, "status": "PUBLISHED_VERIFIED"})
                    return "PUBLISHED_VERIFIED"
                self.assertNotIn(app_id, started)
                started.add(app_id)
                b.write_job(root, app_id, {"app_id": app_id, "status": "CREATING"})
                raise Deferred("VERIFYING", "waiting for public verification")
            with patch.object(b, "load_policy", return_value={"*": {"enabled": True}}), \
                 patch.object(b, "upload_map", return_value={}), \
                 patch.object(b, "auto_spec", return_value={"size": 1024}), \
                 patch.object(b, "run_one", side_effect=run_one):
                for n, expected in enumerate((6, 12, 18, 20, 20)):
                    with patch.dict(b.os.environ, {"GITHUB_RUN_NUMBER": str(100+n)}):
                        b.automatic_queue(root, (), counts, execute=True)
                    self.assertEqual(len(started), expected)
                self.assertEqual(resumed, started)
                self.assertTrue(all(b.read_job(root, app_id)["status"] == "PUBLISHED_VERIFIED"
                                    for app_id in started))

    def test_same_hour_runs_rotate_pending_checks(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            counts = self.queue_fixture(root, pending_count=17)
            def run_one(root, app_id, spec, creds, counts):
                raise Deferred("VERIFYING", "not visible yet")
            with patch.object(b, "load_policy", return_value={"*": {"enabled": True}}), \
                 patch.object(b, "upload_map", return_value={}), \
                 patch.object(b, "auto_spec", return_value={"size": 1024}), \
                 patch.object(b.time, "time", return_value=360000), \
                 patch.object(b, "run_one", side_effect=run_one) as run:
                visited = set()
                for n in (100, 101):
                    with patch.dict(b.os.environ, {"GITHUB_RUN_NUMBER": str(n)}):
                        b.automatic_queue(root, (), counts, execute=True)
                    current = {call.args[1] for call in run.call_args_list
                               if call.args[1].startswith("pending-")}
                    self.assertEqual(len(current), b.MAX_RESUME)
                    self.assertFalse(visited & current)
                    visited |= current
                    run.reset_mock()
                self.assertEqual(len(visited), 2*b.MAX_RESUME)

    def test_individual_uncertain_and_unavailable_do_not_stop_next(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            counts = self.queue_fixture(root, pending_count=2)
            def run_one(root, app_id, spec, creds, counts):
                if app_id == "pending-0":
                    raise Deferred("UPLOAD_RESULT_UNCERTAIN", "checkpoint retained")
                if app_id == "pending-1":
                    raise Deferred("WAITING_ARCHIVE", "not visible")
                return "VERIFYING"
            with patch.object(b, "load_policy", return_value={"*": {"enabled": True}}), \
                 patch.object(b, "upload_map", return_value={}), \
                 patch.object(b, "auto_spec", return_value={"size": 1}), \
                 patch.object(b, "run_one", side_effect=run_one) as run:
                b.automatic_queue(root, (), counts, execute=True)
            self.assertEqual(set(c.args[1] for c in run.call_args_list),
                             {"pending-0", "pending-1", "new-a", "new-b"})

    def test_git_failure_still_stops_all_writes(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            counts = self.queue_fixture(root, pending_count=1)
            with patch.object(b, "load_policy", return_value={"*": {"enabled": True}}), \
                 patch.object(b, "upload_map", return_value={}), \
                 patch.object(b, "auto_spec", return_value={"size": 1}), \
                 patch.object(b, "run_one", side_effect=Deferred("CATALOG_PUSH_BLOCKED", "git failed")) as run:
                rows = b.automatic_queue(root, (), counts, execute=True)
            self.assertEqual(run.call_count, 1)
            self.assertEqual(rows[-1]["status"], "CATALOG_PUSH_BLOCKED")

    def test_other_checkpoint_reserves_identifier_even_if_not_public(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            self.queue_fixture(root, pending_count=1)
            with patch.object(b.initial, "load_job", return_value={"identifier": "psvitaalive-vitaforge"}), \
                 patch.object(b, "upload_map", return_value={}):
                self.assertIn("psvitaalive-pending-0", b.reserved_identifiers(root, "new-a"))
                self.assertNotIn("psvitaalive-pending-0", b.reserved_identifiers(root, "pending-0"))

    def test_auto_checkpoint_uses_pinned_sha_not_new_api_call(self):
        app = self.app("tntv")
        count = Counter({"NTET00001": 1})
        spec = dict(b.automatic_identity(app, "tntv", count),
                    size=123, sha256="a"*64, creator="Author")
        with patch.object(b, "official_asset_metadata") as api:
            self.assertEqual(b.auto_spec(Path("."), app, "tntv", count, {"source_spec": spec}), spec)
            api.assert_not_called()
        app["version"] = "2.0"
        with self.assertRaises(Deferred):
            b.auto_spec(Path("."), app, "tntv", count, {"source_spec": spec})

    def test_legacy_ascii_checkpoint_preserves_pinned_identity(self):
        app = self.app("tntv")
        app["name"] = "Demo 日本語"
        count = Counter({app["title_id"]: 1})
        spec = dict(b.automatic_identity(app, "tntv", count),
                    search_title="Demo", size=123, sha256="a"*64, creator="Author")
        with patch.object(b, "official_asset_metadata") as api:
            self.assertEqual(b.auto_spec(Path("."), app, "tntv", count, {"source_spec": spec}), spec)
            for changed in ({"search_title": "Unrelated"}, {"tag": "changed"}, {"name": "Other"}):
                with self.assertRaises(Deferred):
                    b.auto_spec(Path("."), app, "tntv", count, {"source_spec": {**spec, **changed}})
            api.assert_not_called()

    def rollover_fixture(self):
        app = self.app("tntv")
        app.update(id="rollover-vita", source_name="Orbit", source_id="gh:123",
                   creator="Author")
        counts = Counter({app["title_id"]: 1})
        old = dict(b.automatic_identity(app, app["id"], counts),
                   size=123, sha256="a" * 64, creator="Author")
        old_name = b.expected_filename({"app_id": app["id"], "version": old["version"]})
        info = {"size": 123, "md5": "b" * 32, "sha256": "a" * 64}
        job = {"app_id": app["id"], "identifier": "psvitaalive-rollover-vita",
               "status": "CREATING", "created_at": "2026-12-04T10:00:00+00:00",
               "source_url": old["url"], "source_spec": old, "attempted": [old_name],
               "files": {old_name: info}}
        app["version"] = "1.06"
        app["links"][0]["url"] = old["url"].replace("/v1.05/", "/v1.06/")
        return app, counts, job, old_name

    def test_newer_release_keeps_reserved_identifier_and_old_first_put(self):
        app, counts, job, old_name = self.rollover_fixture()
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            from scripts.orbit_auto_selection import RECEIPTS
            receipt = root / RECEIPTS / (app["id"] + ".json")
            receipt.parent.mkdir(parents=True)
            receipt.write_text(json.dumps({"schema_version": 1, "app_id": app["id"],
                "repo": job["source_spec"]["repo"], "candidate_key": app["source_id"],
                "tag": "v1.05", "sha256": "a" * 64, "license_notice": "only older release"}))
            with patch.object(b, "official_asset_metadata", return_value=(321, "c" * 64)), \
                 patch.object(b, "author_credit", return_value="Author"):
                spec = b.auto_spec(root, app, app["id"], counts, job)
            self.assertEqual((spec["sha256"], spec["size"]), ("c" * 64, 321))
            self.assertNotIn("license_notice", spec)
            (root / "apps").mkdir()
            (root / "apps" / (app["id"] + ".json")).write_text(json.dumps(app))
            b.write_job(root, app["id"], job)
            current_name = b.expected_filename({"app_id": app["id"], "version": app["version"]})
            new_files = {current_name: {"size": 321, "md5": "d" * 32, "sha256": "c" * 64}}
            with patch.object(b, "stage", return_value=(new_files, {})), \
                 patch.object(b, "load_policy", return_value={}), patch.object(b, "policy_entry", return_value={"enabled": True}), \
                 patch.object(b, "reserved_identifiers", return_value=set()), \
                 patch.object(b.initial, "select_destination", return_value=job["identifier"]), \
                 patch.object(b.initial, "lookup", return_value={"metadata": {"uploader": "o"},
                     "files": [{"name": old_name}]}), \
                 patch.object(b.initial, "verify_remote"), \
                 patch.object(b.initial, "catalog_search_exclusions", return_value=None), \
                 patch.object(b.initial, "transfer_batch") as transfer, \
                 patch.object(b.initial, "verify_batch"), patch.object(b, "publish"):
                outcome = b.run_one(root, app["id"], spec, ("a", "s", "o"), counts)
            self.assertEqual(outcome, "PUBLISHED_VERIFIED")
            self.assertEqual(transfer.call_args.args[2], job["identifier"])
            self.assertEqual(set(transfer.call_args.args[3]), {current_name})
            self.assertEqual(transfer.call_args.args[5]["attempted"], [])
            self.assertEqual(transfer.call_args.args[5]["previous_first_uploads"], job["files"])
            self.assertNotIn(old_name, transfer.call_args.args[3])
            self.assertTrue(transfer.call_args.kwargs["existing_item"])

    def test_rollover_blocks_recent_multiple_attempts_and_changes_of_identity(self):
        app, counts, job, old_name = self.rollover_fixture()
        identity = b.automatic_identity(app, app["id"], counts)
        recent = datetime.fromisoformat("2026-12-04T11:00:00+00:00")
        self.assertIsNone(b.first_upload_rollover(job, identity, app["id"], now=recent))
        for change in ({"repo": "other/repo"}, {"tag": "v1.03"}, {"title_id": "OTHER0001"}):
            self.assertIsNone(b.first_upload_rollover(job, {**identity, **change}, app["id"]))
        with_sources = {**job, "attempted": [old_name, "SOURCES.txt"],
                        "files": {**job["files"], "SOURCES.txt": {
                            "size": 20, "md5": "c" * 32, "sha256": "d" * 64}}}
        retained = b.first_upload_rollover(with_sources, identity, app["id"])
        self.assertEqual(set(retained), {old_name, "SOURCES.txt"})
        unsafe = {**with_sources, "attempted": [old_name, "unexpected.bin"]}
        self.assertIsNone(b.first_upload_rollover(unsafe, identity, app["id"]))

    def test_public_previous_vpk_requires_owner_hash_and_no_overwrite(self):
        app, counts, job, old_name = self.rollover_fixture()
        remote = {"metadata": {"uploader": "owner"}, "files": [{"name": old_name}]}
        current = {"new.vpk": {}}
        with patch.object(b.initial, "lookup", return_value=remote), \
             patch.object(b.initial, "verify_remote") as verify:
            self.assertTrue(b.rolled_item_exists(job["identifier"], "owner", job["files"], current, Path(".")))
            verify.assert_called_once()
            with self.assertRaises(Deferred):
                b.rolled_item_exists(job["identifier"], "other", job["files"], current, Path("."))
            remote["files"].append({"name": "new.vpk"})
            with self.assertRaises(Deferred):
                b.rolled_item_exists(job["identifier"], "owner", job["files"], current, Path("."))

    def test_auto_artwork_blob_and_host_restrictions(self):
        app = self.app("tntv")
        spec = b.automatic_identity(app, "tntv", Counter({"NTET00001": 1}))
        self.assertEqual(b.artwork_download_url("https://github.com/T64NCollection/TNTV/blob/main/icon.png?raw=true", spec),
                         "https://raw.githubusercontent.com/T64NCollection/TNTV/main/icon.png")
        self.assertIsNone(b.artwork_download_url("https://github.com/other/repo/blob/main/icon.png?raw=true", spec))
        self.assertIsNone(b.artwork_download_url("https://127.0.0.1/icon.png", spec))

    def test_catalog_artwork_adapters_are_narrow(self):
        spec = {"automatic": True, "repo": "owner/upstream"}
        from scripts.archive_media_backup import safe_media_url
        digest = "a" * 64
        urls = [
            f"https://raw.githubusercontent.com/DrDecki/VitaDBtoo-db/main/icons/{digest}.png",
            f"https://www.rinnegatamante.eu/vitadb/screenshots/{digest}.png",
            "https://raw.githubusercontent.com/robin994/NeoVitaDB-Catalog/main/icons_vita/1095-halo-2d.png",
        ]
        for url in urls:
            self.assertEqual(b.artwork_download_url(url, spec), url)
        for url in [urls[0].replace("/icons/", "/arbitrary/"), urls[1] + "?x=1",
                    urls[1].replace("www.rinnegatamante.eu", "www.rinnegatamante.eu.evil.test"),
                    urls[1].replace("/vitadb/", "/other/"),
                    urls[2].replace("/icons_vita/", "/other/")]:
            self.assertIsNone(b.artwork_download_url(url, spec))
        self.assertTrue(safe_media_url(urls[1]))
        self.assertFalse(safe_media_url("https://www.rinnegatamante.eu/other/image.png"))

    def test_unsupported_optional_artwork_does_not_block_vpk_candidate(self):
        app = self.app("tntv")
        app["icon"] = "https://dlhb.gamebrew.org/vitahomebrews/images/icon.png"
        app["screenshots"] = ["https://i.redd.it/example.jpeg"]
        with tempfile.TemporaryDirectory() as td, \
                patch.object(b, "official_asset_metadata", return_value=(123, "a" * 64)), \
                patch.object(b, "author_credit", return_value="Author"):
            spec = b.auto_spec(Path(td), app, "tntv", Counter({"NTET00001": 1}))
        self.assertEqual(spec["url"], b.source_url(b.APPROVED["tntv"]))
        self.assertEqual(spec["size"], 123)

    def test_stage_skips_unsupported_optional_artwork_and_records_sources(self):
        app = self.app("tntv")
        app.update(id="optional-artwork", name="Optional Artwork",
                   icon="https://unsupported.example/icon.png",
                   screenshots=["https://unsupported.example/shot.png"])
        item = {"app_id": app["id"], "version": "1.0",
                "source_url": "https://github.com/owner/repo/releases/download/v1/app.vpk",
                "size_bytes": 123}
        spec = {"automatic": False, "sha256": None, "repo": "owner/repo",
                "tag": "v1", "creator": "Author"}
        def fake_download(_item, target, max_file):
            with zipfile.ZipFile(target, "w") as archive:
                archive.writestr("sce_sys/param.sfo", b"stub")
                archive.writestr("eboot.bin", b"stub")
            data = target.read_bytes()
            return hashlib.md5(data).hexdigest(), hashlib.sha256(data).hexdigest()
        with tempfile.TemporaryDirectory() as td, \
                patch.object(b, "download_source", side_effect=fake_download), \
                patch.object(b, "resolve_image", side_effect=AssertionError("unsupported image fetched")):
            folder = Path(td)
            files, media = b.stage(app, item, folder, spec, root=folder)
            self.assertEqual(media, {})
            self.assertEqual(set(files), {b.expected_filename(item), "SOURCES.txt"})
            sources = (folder / "SOURCES.txt").read_text(encoding="utf-8")
            self.assertIn("Artwork not mirrored (optional): https://unsupported.example/icon.png", sources)
            self.assertIn("Artwork not mirrored (optional): https://unsupported.example/shot.png", sources)

    def test_stale_creation_checkpoint_keeps_original_identifier_and_never_retries(self):
        job = {"created_at": "2026-11-27T20:00:00+00:00", "attempted": ["app.vpk"]}
        now = datetime(2026, 11, 27, 23, 0, tzinfo=timezone.utc)
        with patch.object(b.initial, "put_file") as put:
            with self.assertRaises(Deferred) as err:
                b.initial.resume_owned_item("item", "owner", job, fetch=lambda _: None, now=now)
            self.assertEqual(err.exception.status, "UPLOAD_REVIEW_REQUIRED")
            md = {"metadata": {"uploader": "owner"}, "files": []}
            self.assertEqual(b.initial.resume_owned_item("item", "owner", job, fetch=lambda _: md, now=now), md)
            put.assert_not_called()
        self.assertEqual(job["attempted"], ["app.vpk"])

    def test_missing_vpk_audit_never_treats_zip_as_vpk(self):
        app = {"source_url": "https://github.com/a/b", "links": [
            {"type": "Official Website", "url": "https://github.com/a/b/releases/tag/v1"}]}
        zip_asset = {"name": "CrossCraft-Vita.zip", "state": "uploaded", "size": 1024,
                     "browser_download_url": "https://github.com/a/b/releases/download/v1/CrossCraft-Vita.zip"}
        foreign = {"name": "foreign.vpk", "state": "uploaded", "size": 100,
                   "browser_download_url": "https://github.com/other/b/releases/download/v1/foreign.vpk"}
        data = {"tag_name": "v1", "draft": False, "prerelease": False, "assets": [zip_asset, foreign]}
        with patch.object(b.requests, "get", return_value=SimpleNamespace(status_code=200, json=lambda: data)) as get:
            result = b.inspect_missing_vpk_release(app)
            self.assertEqual(result["status"], "ZIP_PACKAGE_REVIEW")
            self.assertEqual(result["vpk_assets"], [])
            self.assertEqual(result["vita_zip_assets"][0]["name"], "CrossCraft-Vita.zip")
            self.assertTrue(get.call_args.args[0].endswith("/releases/tags/v1"))
            self.assertFalse(get.call_args.kwargs["allow_redirects"])
        app["links"].append({"type": "Official Website", "url": "https://github.com/a/b/releases/tag/v2"})
        with patch.object(b.requests, "get") as get:
            self.assertEqual(b.inspect_missing_vpk_release(app)["status"], "RELEASE_SOURCE_REVIEW")
            get.assert_not_called()

    def test_title_id_checks_real_bounded_sfo(self):
        value = b"NTET00001\x00"
        keys = b"TITLE_ID\x00"
        payload = struct.pack("<4sIIII", b"\x00PSF", 0x101, 36, 36+len(keys), 1)
        payload += struct.pack("<HHIII", 0, 0x0204, len(value), len(value), 0) + keys + value
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "test.vpk"
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("sce_sys/param.sfo", payload)
                z.writestr("eboot.bin", b"binary")
            b.validate_vpk_title(path, "NTET00001")
            with self.assertRaises(Deferred):
                b.validate_vpk_title(path, "OTHER0001")

    def test_archive_hit_vpks_require_bounded_verified_title_ids(self):
        def make_vpk(tid):
            value = tid.encode() + b"\x00"
            keys = b"TITLE_ID\x00"
            sfo = struct.pack("<4sIIII", b"\x00PSF", 0x101, 36, 36+len(keys), 1)
            sfo += struct.pack("<HHIII", 0, 0x0204, len(value), len(value), 0) + keys + value
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                z.writestr("sce_sys/param.sfo", sfo)
                z.writestr("eboot.bin", b"binary")
            return buf.getvalue()
        files = {"modern.vpk": make_vpk("SRB2KART0"), "classic.vpk": make_vpk("SRB2KART0")}
        def entries():
            return [{"name": n, "size": str(len(data)), "md5": hashlib.md5(data).hexdigest()}
                    for n, data in files.items()]
        calls = []
        def download(url, path, maximum, *, archive, deadline):
            self.assertTrue(archive)
            data = files[url.rsplit("/", 1)[-1]]
            self.assertEqual(maximum, len(data))
            calls.append(url)
            path.write_bytes(data)
            return len(data), hashlib.md5(data).hexdigest(), None
        self.assertTrue(b.verify_archive_search_vpks("kart", entries(), "SRB2KART0", download=download))
        files["classic.vpk"] = make_vpk("SRBV00001")
        self.assertFalse(b.verify_archive_search_vpks("kart", entries(), "SRB2KART0", download=download))
        calls.clear()
        self.assertFalse(b.verify_archive_search_vpks("kart", [{**entries()[0], "size": "99999999"}],
                                                    "SRB2KART0", download=download))
        self.assertEqual(calls, [])
        self.assertFalse(b.verify_archive_search_vpks("kart", [{**entries()[0], "md5": "0"*32}],
                                                    "SRB2KART0", download=download))

    def test_archive_search_proves_legacy_title_id_is_distinct(self):
        def make_vpk(tid):
            value = tid.encode() + b"\x00"
            keys = b"TITLE_ID\x00"
            sfo = struct.pack("<4sIIII", b"\x00PSF", 0x101, 36, 36+len(keys), 1)
            sfo += struct.pack("<HHIII", 0, 0x0204, len(value), len(value), 0) + keys + value
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                z.writestr("sce_sys/param.sfo", sfo)
                z.writestr("eboot.bin", b"binary")
            return buf.getvalue()

        files = {"Alice-old.vpk": make_vpk("ALICELG01")}
        def manifest():
            return [{"name": name, "size": str(len(data)),
                     "md5": hashlib.md5(data).hexdigest()}
                    for name, data in files.items()]
        def download(url, path, maximum, *, archive, deadline):
            data = files[url.rsplit("/", 1)[-1]]
            self.assertTrue(archive)
            self.assertEqual(maximum, len(data))
            path.write_bytes(data)
            return len(data), hashlib.md5(data).hexdigest(), None

        self.assertTrue(b.verify_archive_search_vpks(
            "alice-legacy", manifest(), "!different:ALICE1001", download=download))
        files["Alice-old.vpk"] = make_vpk("ALICE1001")
        self.assertFalse(b.verify_archive_search_vpks(
            "alice-legacy", manifest(), "!different:ALICE1001", download=download))
        files["Alice-old.vpk"] = make_vpk("OTHER0001")
        files["Alice-another.vpk"] = make_vpk("THIRD0001")
        self.assertFalse(b.verify_archive_search_vpks(
            "alice-legacy", manifest(), "!different:ALICE1001", download=download))

    def test_dynamic_checkpoint_paths_safe(self):
        self.assertEqual(b.job_path("new-app").name, "new-app.json")
        for app_id in ("../escape", "a/b", "vitaforge"):
            with self.assertRaises(Deferred):
                b.job_path(app_id)

    def test_imgur_direct_artwork_in_automatic_creation(self):
        spec = {"automatic": True, "repo": "owner/project"}
        url = "https://i.imgur.com/C6yFEvb.jpeg"
        self.assertEqual(b.artwork_download_url(url, spec), url)
        self.assertIsNone(b.artwork_download_url("https://imgur.com/a/C6yFEvb", spec))


if __name__ == "__main__":
    unittest.main()
