import hashlib
import json
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from scripts import archive_data_files as a
from scripts.archive_backup_batch import Deferred

SOURCE = "https://github.com/owner/repo/releases/download/v1/data.zip"
DEST = "https://archive.org/download/item/data.zip"
PROOF = {"size": 100, "sha256": "a" * 64, "redistribution_evidence": "Test fixture"}


class DataFilesTests(unittest.TestCase):
    def test_only_data_files(self):
        self.assertTrue(a.eligible_link({"type": "Data Files"}))
        for kind in ("Game Files", "Download", "Mirror", "Mod"):
            self.assertFalse(a.eligible_link({"type": kind}))

    def test_exact_release_url(self):
        self.assertTrue(a.official_zip_url(SOURCE))
        for url in (SOURCE + "?x=1", SOURCE.replace("github.com", "github.com.evil.test"),
                    SOURCE.replace("github.com", "github.com:443"),
                    SOURCE.replace("data.zip", "data.vpk"),
                    SOURCE.replace("v1", "%2e%2e"),
                    SOURCE.replace("data.zip", "a%2fb.zip"),
                    SOURCE.replace("https:", "http:")):
            self.assertFalse(a.official_zip_url(url))

    def test_exact_approval(self):
        approval = {"app": {SOURCE: PROOF}}
        self.assertEqual(a.approval_for(approval, "app", SOURCE), PROOF)
        self.assertIsNone(a.approval_for(approval, "app", SOURCE.replace("v1", "v2")))
        self.assertIsNone(a.approval_for({"app": {SOURCE: dict(PROOF, redistribution_evidence="")}},
                                         "app", SOURCE))
        self.assertIsNone(a.approval_for({"app": {SOURCE: dict(PROOF, size=a.MAX_BYTES + 1)}},
                                         "app", SOURCE))

    def test_rewrite_compact_preserves_install_metadata(self):
        data = {"t": "Data Files", "n": "Extra", "u": SOURCE, "xp": "ux0:data/",
                "ips": ["folder"], "sz": 99, "rec": True}
        game = {"t": "Game Files", "u": SOURCE}
        raw = {"id": "app", "v": "1", "l": [game, data]}
        self.assertEqual(a.rewrite_link(raw, SOURCE, DEST),
                         {**raw, "l": [game, {**data, "u": DEST}]})
        self.assertEqual(data["u"], SOURCE)
        with self.assertRaises(Deferred):
            a.rewrite_link({"l": [data, data]}, SOURCE, DEST)

    def test_rewrite_verbose(self):
        raw = {"links": [{"type": "Data Files", "url": SOURCE, "extract_path": "ux0:data/"}]}
        self.assertEqual(a.rewrite_link(raw, SOURCE, DEST)["links"][0],
                         {"type": "Data Files", "url": DEST, "extract_path": "ux0:data/"})

    def test_zip_checks(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "data.zip"
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("folder/file.txt", b"hello")
            a.validate_zip(path)
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("../escape", b"hello")
            with self.assertRaises(Deferred):
                a.validate_zip(path)
            path.write_bytes(b"<html>Error</html>")
            with self.assertRaises(Deferred):
                a.validate_zip(path)

    def test_pending_missing_remote_never_repeats_put(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            path = root / "app.json"
            raw = {"id": "app", "l": [{"t": "Data Files", "u": SOURCE}]}
            path.write_text(json.dumps(raw))
            key = a.job_key("app", SOURCE)
            saved = {"app_id": "app", "source_url": SOURCE, "identifier": "item",
                     "filename": "data_" + PROOF["sha256"] + ".zip",
                     "size": PROOF["size"], "sha256": PROOF["sha256"],
                     "info": {"size": PROOF["size"], "sha256": PROOF["sha256"], "md5": "b" * 32}}
            state = {"pending": {key: saved}, "completed": {}}
            with patch.object(a, "owned_metadata", return_value={"files": []}), \
                    patch.object(a, "existing_file", return_value=None), \
                    patch.object(a, "put_file") as put, \
                    patch.object(a, "stream_download") as download:
                with self.assertRaises(Deferred) as raised:
                    a.run_one(root, path, raw, SOURCE, "item", PROOF, state, ("a", "b", "c"))
                self.assertEqual(raised.exception.status, "VERIFYING")
                put.assert_not_called()
                download.assert_not_called()
                self.assertEqual(json.loads(path.read_text()), raw)


    def test_already_hosted_direct_links_only(self):
        self.assertTrue(a.archive_hosted(DEST))
        self.assertTrue(a.archive_hosted("https://www.archive.org/download/item/data.zip"))
        for url in (SOURCE, "https://archive.org.evil.test/download/item/data.zip",
                    "https://archive.org/details/item", None):
            self.assertFalse(a.archive_hosted(url))

    def test_automatic_candidate_without_manual_approval(self):
        app = {"id": "app", "title_id": "EXAM00001", "status": "Verified",
               "source_url": "https://github.com/owner/repo",
               "links": [{"type": "Data Files", "url": SOURCE}]}
        policy = {"*": {"enabled": True}}
        with patch.object(a, "resolve_target", return_value=("item", "known")):
            self.assertEqual(a.candidate(Path("."), Path("app.json"), app, SOURCE,
                                         policy, {}, {}, {"EXAM00001": 1}), ("item", None))
            with self.assertRaises(Deferred):
                a.candidate(Path("."), Path("app.json"), app, SOURCE,
                            {"*": {"enabled": False}}, {}, {}, {"EXAM00001": 1})

    def test_automatic_transfer_pins_sha_and_rewrites_only_after_verification(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            path = root / "app.json"
            raw = {"id": "app", "l": [{"t": "Data Files", "u": SOURCE, "xp": "ux0:data/"}]}
            path.write_text(json.dumps(raw))
            fixture = root / "fixture.zip"
            with zipfile.ZipFile(fixture, "w") as z:
                z.writestr("folder/file.txt", b"hello")
            payload = fixture.read_bytes()
            sha = hashlib.sha256(payload).hexdigest()
            md5 = hashlib.md5(payload).hexdigest()
            size = len(payload)
            state = {"schema_version": 1, "pending": {}, "completed": {}}
            key = a.job_key("app", SOURCE)
            def download(url, target, maximum, **kw):
                self.assertEqual(maximum, size)
                target.write_bytes(payload)
                return size, md5, sha
            def put(*args):
                self.assertEqual(state["pending"][key]["sha256"], sha)
                self.assertEqual(json.loads(path.read_text()), raw)
            def verify(*args):
                self.assertEqual(json.loads(path.read_text()), raw)
            with patch.object(a, "official_asset_metadata", return_value=(size, None)) as metadata, \
                    patch.object(a, "stream_download", side_effect=download), \
                    patch.object(a, "owned_metadata", return_value={"files": []}), \
                    patch.object(a, "existing_file", return_value=None), \
                    patch.object(a, "git_publish"), \
                    patch.object(a, "put_file", side_effect=put) as upload, \
                    patch.object(a, "verify_remote", side_effect=verify) as verified:
                self.assertEqual(a.run_one(root, path, raw, SOURCE, "item", None, state,
                                           ("a", "b", "c")), "PUBLISHED_VERIFIED")
                metadata.assert_called_once_with({"source_url": SOURCE}, extension=".zip")
                upload.assert_called_once()
                verified.assert_called_once()
            self.assertEqual(state["completed"][key]["sha256"], sha)
            self.assertEqual(json.loads(path.read_text())["l"][0]["xp"], "ux0:data/")
            self.assertEqual(json.loads(path.read_text())["l"][0]["u"],
                             "https://archive.org/download/item/data_" + sha + ".zip")



if __name__ == "__main__":
    unittest.main()
