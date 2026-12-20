import tempfile
import json
from unittest.mock import patch
import unittest
from pathlib import Path
from PIL import Image
from scripts import archive_media_backup as a
from scripts.archive_backup_batch import Deferred


class MediaBackupTests(unittest.TestCase):
    def test_pending_media_cannot_consume_entire_batch(self):
        pending = [(False, True, Path("apps/old.json"), f"https://raw.githubusercontent.com/o/r/{i}.png", "old-item")
                   for i in range(3)]
        fresh = [(True, True, Path("apps/new.json"), f"https://raw.githubusercontent.com/o/r/{i}.png", "new-item")
                 for i in range(3)]
        selected = a.select_batch_tasks(pending + fresh, 3, rotation=0)
        self.assertEqual(len(selected), 3)
        self.assertEqual(sum(1 for task in selected if task[0]), 2)
        self.assertEqual(sum(1 for task in selected if not task[0]), 1)

    def test_pending_tasks_rotate_between_runs(self):
        pending = [(False, True, Path("apps/old.json"), f"https://raw.githubusercontent.com/o/r/{i}.png", "old-item")
                   for i in range(3)]
        first = a.select_batch_tasks(pending, 1, rotation=0)
        second = a.select_batch_tasks(pending, 1, rotation=1)
        self.assertNotEqual(first[0][3], second[0][3])

    def test_fresh_tasks_are_not_starved_by_pending_tasks(self):
        pending = [(False, True, Path("apps/old.json"), "https://raw.githubusercontent.com/o/r/old.png", "old-item")]
        fresh = [(True, True, Path("apps/new.json"), "https://raw.githubusercontent.com/o/r/new.png", "new-item")]
        selected = a.select_batch_tasks(pending + fresh, 3, rotation=0)
        self.assertEqual({task[3] for task in selected}, {pending[0][3], fresh[0][3]})

    def test_only_media_fields_change_and_order_preserved(self):
        raw = {"id": "test", "ic": "external", "ss": ["old", "external", "new"],
               "v": "1.0", "l": [{"t": "Download", "u": "external"}]}
        out = a.rewrite_media(raw, "external", "archived")
        self.assertEqual(out, {**raw, "ic": "archived", "ss": ["old", "archived", "new"]})
        self.assertEqual(raw["ic"], "external")

    def test_verbose_media_schema(self):
        self.assertEqual(a.rewrite_media({"icon": "a", "screenshots": ["b", "a"]}, "a", "c"),
                         {"icon": "c", "screenshots": ["b", "c"]})

    def test_external_detection_independent_of_vpk(self):
        app = {"id": "test", "icon": "https://raw.githubusercontent.com/o/r/main/icon.png",
               "screenshots": ["https://archive.org/download/item/shot.png"]}
        self.assertEqual(a.external_urls(app), [app["icon"]])
        self.assertEqual(a.resolve_target(app, {"test": {"item"}})[0], "item")

    def test_conflicting_primary_never_uses_logged_item(self):
        app = {"id": "test", "icon": "https://github.com/o/r/icon.png",
               "links": [{"type": "Download", "name": "VPK",
                          "url": "https://archive.org/download/other/test.vpk"}]}
        self.assertIsNone(a.resolve_target(app, {"test": {"item"}})[0])

    def test_corroborated_old_item_with_changed_artwork(self):
        app = {"id": "test", "icon": "https://github.com/o/r/icon.png",
               "screenshots": ["https://archive.org/download/item/shot.png"],
               "links": [{"type": "Download", "name": "VPK",
                          "url": "https://archive.org/download/item/test.vpk"}]}
        self.assertEqual(a.resolve_target(app, {})[0], "item")

    def test_unrelated_item_not_inferred_from_single_reference(self):
        app = {"id": "test", "icon": "https://github.com/o/r/icon.png",
               "links": [{"type": "Download", "name": "VPK",
                          "url": "https://archive.org/download/other/test.vpk"}]}
        self.assertIsNone(a.resolve_target(app, {})[0])

    def test_source_allowlist(self):
        self.assertTrue(a.safe_media_url("https://raw.githubusercontent.com/o/r/main/icon"))
        for url in ["http://github.com/a", "https://github.com.evil.test/a",
                    "https://github.com@127.0.0.1/a", "https://github.com:443/a",
                    "http://169.254.169.254/a"]:
            self.assertFalse(a.safe_media_url(url))

    def test_content_format_not_extension(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "extensionless"
            Image.new("RGB", (8, 8)).save(p, format="PNG")
            info, ext = a.image_info(p)
            self.assertEqual(ext, ".png")
            self.assertEqual(len(info["sha256"]), 64)
            p.write_bytes(b"<html>not artwork</html>")
            with self.assertRaises(Deferred):
                a.image_info(p)

    def test_unknown_mapping_and_game_data_ignored(self):
        app = {"id": "test", "icon": "https://github.com/o/r/icon.png",
               "links": [{"type": "Game Files", "name": "data",
                          "url": "https://archive.org/download/item/game.zip"}]}
        self.assertIsNone(a.resolve_target(app, {})[0])

    def test_imgur_direct_images_only(self):
        for ext in ("png", "jpg", "jpeg", "webp"):
            url = "https://i.imgur.com/C6yFEvb." + ext
            self.assertTrue(a.safe_media_url(url))
            self.assertEqual(a.catalog_artwork_provider(url), "Imgur")
        for url in ("https://imgur.com/a/C6yFEvb",
                    "https://i.imgur.com/C6yFEvb.gif",
                    "https://i.imgur.com/C6yFEvb.jpeg?x=1",
                    "https://i.imgur.com.evil.test/C6yFEvb.jpeg",
                    "https://i.imgur.com:443/C6yFEvb.jpeg",
                    "https://i.imgur.com@127.0.0.1/C6yFEvb.jpeg",
                    "https://i.imgur.com/a/C6yFEvb.jpeg",
                    "http://i.imgur.com/C6yFEvb.jpeg"):
            self.assertFalse(a.safe_media_url(url))

    def test_local_reviewed_artwork_is_validated_and_hash_pinned(self):
        source = "https://i.imgur.com/C6yFEvb.jpeg"
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            folder = root / a.LOCAL_ARTWORK / "test"
            folder.mkdir(parents=True)
            path = folder / "shot.png"
            Image.new("RGB", (8, 8)).save(path)
            info, ext = a.image_info(path)
            cfg = root / a.ARTWORK_SOURCES
            cfg.parent.mkdir()
            record = {"local": "shot.png", "sha256": info["sha256"],
                      "evidence": "Author supplied original screenshot (fixture)"}
            cfg.write_text(json.dumps({"schema_version": 1, "apps": {"test": {source: record}}}))
            with patch.object(a, "fetch_image") as fetch:
                self.assertEqual(a.resolve_image(root, "test", source, root / "out"), (info, ext))
                fetch.assert_not_called()
            record["sha256"] = "a" * 64
            cfg.write_text(json.dumps({"schema_version": 1, "apps": {"test": {source: record}}}))
            with self.assertRaises(Deferred):
                a.resolve_image(root, "test", source, root / "out")

    def test_reviewed_source_rejects_path_traversal_and_unpinned_mirror(self):
        source = "https://i.imgur.com/C6yFEvb.jpeg"
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            cfg = root / a.ARTWORK_SOURCES
            cfg.parent.mkdir()
            for candidate in ({"local": "../shot.png"},
                              {"url": "https://raw.githubusercontent.com/o/r/main/shot.png"},
                              {"url": "https://example.com/shot.png"}):
                record = {**candidate, "sha256": "a" * 64, "evidence": "fixture"}
                cfg.write_text(json.dumps({"schema_version": 1, "apps": {"test": {source: record}}}))
                with self.assertRaises(Deferred):
                    a.reviewed_artwork(root, "test", source)

    def test_imgur_429_does_not_try_api_or_retry(self):
        source = "https://i.imgur.com/C6yFEvb.jpeg"
        exc = Deferred("WAITING_SOURCE", "Media returned HTTP 429")
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with patch.object(a, "fetch_image", side_effect=exc) as fetch, \
                    patch.object(a, "imgur_metadata_link") as api:
                with self.assertRaises(Deferred) as raised:
                    a.resolve_image(root, "test", source, root / "out")
                self.assertIs(raised.exception, exc)
                fetch.assert_called_once()
                api.assert_not_called()

    def test_api_can_resolve_missing_extension_without_changing_identity(self):
        source = "https://i.imgur.com/C6yFEvb.jpeg"
        alternate = "https://i.imgur.com/C6yFEvb.jpg"
        info = {"sha256": "a" * 64}
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with patch.object(a, "fetch_image", side_effect=[
                    Deferred("WAITING_SOURCE", "Media returned HTTP 404"), (info, ".jpg")]) as fetch, \
                    patch.object(a, "imgur_metadata_link", return_value=alternate):
                self.assertEqual(a.resolve_image(root, "test", source, root / "out"), (info, ".jpg"))
                self.assertEqual(fetch.call_args_list[-1].args[0], alternate)


if __name__ == "__main__":
    unittest.main()
