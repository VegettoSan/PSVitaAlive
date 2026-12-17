import hashlib
import io
import struct
import unittest
import zipfile

from PIL import Image
from scripts.archive_external_source import (
    ExternalArchiveSourceError, inspect_external_item, parse_direct_download_url,
    redistribution_is_approved, verify_image_bytes, verify_vpk_bytes,
)


class ExternalArchiveSourceTests(unittest.TestCase):
    def source(self, name="game.vpk"):
        return parse_direct_download_url(f"https://archive.org/download/community-item/{name}", kind="vpk")

    def test_only_direct_safe_archive_download_urls_are_accepted(self):
        self.assertEqual(self.source()["identifier"], "community-item")
        for url in (
            "http://archive.org/download/item/game.vpk",
            "https://archive.org/details/item",
            "https://archive.org/download/item/../game.vpk",
            "https://archive.org/download/item/game.vpk?download=1",
            "https://archive.org.evil.test/download/item/game.vpk",
            "https://user@archive.org/download/item/game.vpk",
            "https://archive.org/download/item/image.png",
        ):
            with self.subTest(url=url), self.assertRaises(ExternalArchiveSourceError):
                parse_direct_download_url(url, kind="vpk")

    def test_item_manifest_distinguishes_external_and_owned_and_requires_exact_file(self):
        source = self.source()
        md = {"metadata": {"uploader": "community-user"}, "files": [
            {"name": "game.vpk", "size": "123", "md5": "a" * 32}]}
        self.assertEqual(inspect_external_item(md, source, expected_uploader="ours@example.org")["uploader_class"], "EXTERNAL")
        owned = {**md, "metadata": {"uploader": "OURS@example.org"}}
        self.assertEqual(inspect_external_item(owned, source, expected_uploader="ours@example.org")["uploader_class"], "OWNED")
        for files in ([], md["files"] * 2, [{"name": "game.vpk", "size": "0", "md5": "a" * 32}],
                      [{"name": "game.vpk", "size": "123", "md5": "bad"}]):
            with self.subTest(files=files), self.assertRaises(ExternalArchiveSourceError):
                inspect_external_item({"metadata": md["metadata"], "files": files}, source,
                                      expected_uploader="ours@example.org")

    def make_vpk(self, title_id="TEST00001"):
        value = title_id.encode("ascii") + b"\\0"
        keys = b"TITLE_ID\\0"
        sfo = struct.pack("<4sIIII", b"\\0PSF", 0x101, 36, 36 + len(keys), 1)
        sfo += struct.pack("<HHIII", 0, 0x0204, len(value), len(value), 0) + keys + value
        output = io.BytesIO()
        with zipfile.ZipFile(output, "w") as archive:
            archive.writestr("sce_sys/param.sfo", sfo)
            archive.writestr("eboot.bin", b"binary")
        return output.getvalue()

    def test_vpk_bytes_require_matching_hash_structure_and_title_id(self):
        data = self.make_vpk()
        manifest = {"size": len(data), "md5": hashlib.md5(data).hexdigest(),
                    "sha1": hashlib.sha1(data).hexdigest()}
        self.assertEqual(verify_vpk_bytes(data, manifest, expected_title_id="TEST00001")["title_id"], "TEST00001")
        for payload, record, title in ((data, manifest, "OTHER0001"),
                                       (data + b"x", manifest, "TEST00001"),
                                       (data, {**manifest, "md5": "0" * 32}, "TEST00001")):
            with self.subTest(title=title), self.assertRaises(ExternalArchiveSourceError):
                verify_vpk_bytes(payload, record, expected_title_id=title)

    def test_image_bytes_require_matching_hash_and_real_image(self):
        image = Image.new("RGB", (16, 12))
        output = io.BytesIO()
        image.save(output, format="PNG")
        data = output.getvalue()
        manifest = {"size": len(data), "md5": hashlib.md5(data).hexdigest()}
        self.assertEqual((verify_image_bytes(data, manifest, filename="icon.png")["width"],
                          verify_image_bytes(data, manifest, filename="icon.png")["height"]), (16, 12))
        with self.assertRaises(ExternalArchiveSourceError):
            verify_image_bytes(data, manifest, filename="icon.jpg")

    def test_redistribution_requires_exact_explicit_maintainer_approval(self):
        source = "https://archive.org/download/community-item/game.vpk"
        approvals = {"schema_version": 1, "approved_sources": {"demo": {
            "redistribution_authorized": True, "source_url": source,
            "authorization_evidence": "https://github.com/VegettoSan/PSVitaAlive/pull/123",
            "reviewed_by": "maintainer", "reviewed_at": "2026-12-17"}}}
        self.assertTrue(redistribution_is_approved("demo", source, approvals))
        self.assertFalse(redistribution_is_approved("demo", source + ".bak", approvals))
        approvals["approved_sources"]["demo"]["redistribution_authorized"] = False
        self.assertFalse(redistribution_is_approved("demo", source, approvals))


if __name__ == "__main__":
    unittest.main()
