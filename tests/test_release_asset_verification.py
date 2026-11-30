"""Regression coverage for the enhanced release planner; no network needed."""
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from scripts.release_asset_verification import ReleaseInspector
from scripts.sync_release_updates import plan_changes, release_update, archive_update_allowed
from test_sync_release_updates import app, release, REPO, NEW


def asset(name):
    return {"name": name, "size": 400,
            "download_url": "https://github.com/example/vita-app/releases/download/v1.1/" + name}


def proof(title="VITA00001", digest="a"):
    return {"title_id": title, "sha256": digest * 64, "size": 400}, "verified"


class TestEnhancedReleaseVerification(unittest.TestCase):
    def test_identical_aliases_select_versioned_name(self):
        inspector = ReleaseInspector()
        assets = [asset("vita-latest.vpk"), asset("vita-v1.1.vpk")]
        with patch.object(inspector, "inspect", return_value=proof()):
            result, reason = release_update(app(), release(assets=assets), REPO,
                                            enhanced=True, inspector=inspector)
        self.assertEqual(reason, "ready")
        self.assertEqual(result["links"][0]["url"], assets[1]["download_url"])

    def test_different_variants_without_policy_stay_pending(self):
        inspector = ReleaseInspector()
        assets = [asset("vita.vpk"), asset("vita-debug.vpk")]
        with patch.object(inspector, "inspect", side_effect=[proof(), proof(digest="b")]):
            result, reason = release_update(app(), release(assets=assets), REPO,
                                            enhanced=True, inspector=inspector)
        self.assertIsNone(result)
        self.assertIn("multiple distinct", reason)

    def test_wrong_title_id_never_updates(self):
        inspector = ReleaseInspector()
        with patch.object(inspector, "inspect", return_value=proof("OTHER0001")):
            result, reason = release_update(app(), release(), REPO,
                                            enhanced=True, inspector=inspector)
        self.assertIsNone(result)
        self.assertIn("Title ID", reason)

    def test_failed_second_inspection_never_guesses(self):
        inspector = ReleaseInspector()
        with patch.object(inspector, "inspect", side_effect=[proof(), (None, "budget")]):
            result, reason = release_update(app(), release(assets=[asset("a.vpk"), asset("b.vpk")]),
                                            REPO, enhanced=True, inspector=inspector)
        self.assertIsNone(result)
        self.assertEqual(reason, "budget")

    def test_shared_repo_matches_only_corresponding_title(self):
        inspector = ReleaseInspector()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            first = app()
            second = dict(app(), id="other", title_id="OTHER0001")
            for obj in (first, second):
                (root / "apps" / (obj["id"] + ".json")).write_text(json.dumps(obj))
            assets = [asset("a.vpk"), asset("b.vpk")]
            def inspect(a, platform):
                return proof("VITA00001" if a["name"] == "a.vpk" else "OTHER0001")
            with patch.object(inspector, "inspect", side_effect=inspect):
                changes, _ = plan_changes(root, {"schema_version": 1, "releases": [release(assets=assets)]},
                                          enhanced=True, inspector=inspector)
        self.assertEqual(len(changes), 2)
        self.assertEqual({x[1]["id"]: x[1]["links"][0]["url"] for x in changes},
                         {"vita-app": assets[0]["download_url"], "other": assets[1]["download_url"]})

    def test_import_date_exception_requires_pinned_old_version_and_binary(self):
        obj = dict(app(), source_name="NeoVitaDB", version_date="2026-11-20")
        self.assertIsNone(release_update(obj, release(), REPO)[0])
        inspector = ReleaseInspector()
        with patch.object(inspector, "inspect", return_value=proof()):
            updated, _ = release_update(obj, release(), REPO, enhanced=True, inspector=inspector)
            obj["links"][0]["url"] = "https://archive.org/download/old/old.vpk"
            blocked, _ = release_update(obj, release(), REPO, enhanced=True, inspector=inspector)
        self.assertEqual(updated["version_date"], "2026-11-09")
        self.assertIsNone(blocked)

    def test_archive_receipt_is_required_and_status_preserved(self):
        obj = dict(app(), status="Archive", source_name="Orbit", source_id="gh:123")
        inspector = ReleaseInspector()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "data/orbit_imports").mkdir(parents=True)
            self.assertFalse(archive_update_allowed(root, obj, REPO))
            (root / "data/orbit_imports/vita-app.json").write_text(json.dumps({
                "schema_version": 1, "app_id": "vita-app", "repo": REPO,
                "candidate_key": "gh:123", "sha256": "a"*64}))
            self.assertTrue(archive_update_allowed(root, obj, REPO))
            with patch.object(inspector, "inspect", return_value=proof()):
                updated, _ = release_update(obj, release(), REPO, enhanced=True,
                                            archive_allowed=True, inspector=inspector)
        self.assertEqual(updated["status"], "Archive")

    def test_older_non_vita_stable_does_not_flag_current_pinned_vita_release(self):
        original = app()
        latest = release(tag="v1.0", published="2026-10-01T00:00:00Z", prerelease=True,
                         assets=[{"name": "vita.vpk", "download_url": original["links"][0]["url"]}],
                         stable_release=release(tag="v1.1", published="2026-09-01T00:00:00Z",
                                                assets=[{"name": "windows.zip"}]))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "apps").mkdir()
            (root / "apps/vita-app.json").write_text(json.dumps(original))
            changes, skipped = plan_changes(root, {"schema_version": 1, "releases": [latest]},
                                            enhanced=True)
        self.assertEqual((changes, skipped), ([], []))

    def test_vagachat_release_is_alpha_despite_numeric_tag(self):
        from scripts.sync_release_updates import effective_release_version
        self.assertEqual(effective_release_version({"repo": "Frxn5J/VagaChatVITA",
                         "tag": "0.1.0", "release_id": "383486972"}), "Alpha 0.1.0")
        self.assertEqual(effective_release_version({"repo": "Frxn5J/VagaChatVITA",
                         "tag": "0.1.0", "release_id": "999"}), "0.1.0")

    def test_mh4u_legacy_layout_is_pinned(self):
        from scripts.archive_zip_publication import proposed_app
        from scripts.archive_backup_batch import Deferred
        original = dict(app(), id="monster-hunter-4-ultimate", title_id="MH4UVITA0")
        inspector = ReleaseInspector()
        with patch.object(inspector, "inspect", side_effect=AssertionError("must not fetch")):
            updated, reason = release_update(original, release(), REPO,
                                            enhanced=True, inspector=inspector)
        self.assertIsNone(updated)
        self.assertIn("legacy data layout pinned", reason)
        with self.assertRaisesRegex(Deferred, "legacy data layout pinned"):
            proposed_app(original, REPO, "1.1", "2026-11-09", 400,
                         "https://archive.org/download/example/vita.vpk")
        # The lock is limited to the restored title ID, not other apps
        # or an eventual deliberately migrated standalone title.
        from scripts.sync_release_updates import legacy_mh4u_layout_locked
        self.assertFalse(legacy_mh4u_layout_locked(dict(original, title_id="AZAHMH4UB")))
        self.assertFalse(legacy_mh4u_layout_locked(app()))

    def test_reviewed_scratch_transition_requires_binary(self):
        from scripts.sync_release_updates import reviewed_transition
        obj = dict(app(), id="scratch-everywhere", version="Beta Build 40")
        repo = "scratcheverywhere/scratcheverywhere"
        obj["source_url"] = "https://github.com/" + repo
        obj["links"][0]["url"] = "https://archive.org/download/scratch/scratch.vpk"
        item = release(repo=repo, tag="1.3", assets=[{
            "name": "scratch-vita.vpk", "size": 400,
            "download_url": "https://github.com/" + repo + "/releases/download/1.3/scratch-vita.vpk"}])
        self.assertTrue(reviewed_transition(obj, item, repo))
        self.assertIsNone(release_update(obj, item, repo, enhanced=True)[0])
        inspector = ReleaseInspector()
        with patch.object(inspector, "inspect", return_value=proof()):
            result, reason = release_update(obj, item, repo, enhanced=True, inspector=inspector)
        self.assertEqual(reason, "ready")
        self.assertEqual(result["version"], "1.3")
        self.assertFalse(reviewed_transition(dict(obj, id="other"), item, repo))

    def test_known_game_files_migrations_hold(self):
        from scripts.sync_release_updates import data_layout_review
        obj = dict(app(), id="real-racing-3")
        obj["links"].append({"type": "Game Files", "name": "Data", "url": "https://archive.org/download/data/data.zip"})
        repo = "chuta7x/real-racing-3-port-release"
        self.assertTrue(data_layout_review(obj, repo))
        self.assertIn("Game Files manual review", release_update(obj, release(), repo, enhanced=True)[1])
        self.assertIsNone(data_layout_review(dict(obj, id="other"), repo))

    def test_scummvm_requires_official_digest_and_title(self):
        from scripts.sync_release_updates import SCUMMVM_APPROVED
        inspector = ReleaseInspector()
        obj = dict(app(), id="scummvm", title_id="VSCU00001", version="2026.3.0")
        obj["links"][0]["url"] = "https://archive.org/download/scummvm/old.vpk"
        repo = "scummvm/scummvm"
        item = release(repo=repo, tag="v2026.4.0", assets=[])
        with patch.object(inspector, "inspect", return_value=({"title_id": "VSCU00001", "sha256": SCUMMVM_APPROVED["sha256"], "size": 400}, "verified")):
            result, reason = release_update(obj, item, repo, enhanced=True, inspector=inspector)
        self.assertEqual(reason, "ready")
        self.assertEqual(result["links"][0]["url"], SCUMMVM_APPROVED["url"])
        with patch.object(inspector, "inspect", return_value=proof("VSCU00001")):
            self.assertIsNone(release_update(obj, item, repo, enhanced=True, inspector=inspector)[0])

    def test_no_trusted_url_never_downloads(self):
        inspector = ReleaseInspector()
        with patch.object(inspector, "inspect", side_effect=AssertionError("must not fetch")):
            bad = dict(asset("a.vpk"), download_url="https://example.com/a.vpk")
            result, _ = release_update(app(), release(assets=[bad]), REPO,
                                        enhanced=True, inspector=inspector)
        self.assertIsNone(result)


if __name__ == "__main__":
    unittest.main()
