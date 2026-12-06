from datetime import date
import copy
import hashlib
import io
import json
import struct
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch
from PIL import Image

from scripts import import_orbit_discoveries as imp
from scripts.catalog_schema_v2 import to_v1, to_v2


def png(color):
    b=io.BytesIO()
    Image.new("RGB",(128,128),color).save(b,"PNG")
    return b.getvalue()


def sfo(tid):
    key=b"TITLE_ID\0\0\0\0"
    value=tid.encode()+b"\0\0\0"
    return struct.pack("<4sIIII",b"\0PSF",0x101,36,36+len(key),1)+struct.pack("<HHIII",0,0x204,10,12,0)+key+value


class ImportTests(unittest.TestCase):
    def setUp(self):
        self.spec={"candidate_key":"gh:123","project":"dev/demo","id":"demo",
                   "title_id":"DEMO00001","tag":"v1.0","status":"Legacy"}
        self.entry={"key":"gh:123","project":"dev/demo","platform":"github"}
        self.asset={"name":"demo.vpk","state":"uploaded","size":123,
                    "browser_download_url":"https://github.com/dev/demo/releases/download/v1.0/demo.vpk"}
        self.release={"draft":False,"prerelease":False,"tag_name":"v1.0",
                      "published_at":"2020-01-01T00:00:00Z","assets":[self.asset]}

    def test_release_version_label_preserves_non_numeric_tags(self):
        for tag, expected in (("VPK", "VPK"), ("v1.0", "1.0"), ("V2", "2"),
                              ("Vita", "Vita"), ("Final", "Final"), ("v0.1.49", "0.1.49")):
            self.assertEqual(imp.release_version_label(tag), expected)

    def test_automatic_policy_requires_bounded_time_and_vpk_bytes(self):
        maximum = imp.MAX_AUTOMATIC_VPK_BYTES
        for seconds, size in ((1, imp.MAX_VPK), (480, maximum)):
            imp.validate_automatic_limits({"time_budget_seconds": seconds, "vpk_budget_bytes": size})
        for seconds, size in ((0, maximum), (481, maximum), (480, imp.MAX_VPK-1),
                              (480, maximum+1), (True, maximum), (480, True),
                              ("480", maximum), (480, None)):
            with self.subTest(seconds=seconds, size=size), self.assertRaises(ValueError):
                imp.validate_automatic_limits({"time_budget_seconds": seconds, "vpk_budget_bytes": size})

    def run_batch(self, sizes, expected_counts, *, capacity=None, seconds=480, stage_seconds=0, large_indices=()):
        # Exercise the production import loop and new-run retry behavior.
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            policy_path = root / imp.POLICY
            policy_path.parent.mkdir(parents=True)
            policy_path.write_text(json.dumps({"schema_version": 1, "approved": [],
                "automatic": {"enabled": True, "time_budget_seconds": seconds,
                              "vpk_budget_bytes": capacity or imp.MAX_AUTOMATIC_VPK_BYTES}}))
            (root / "registry").mkdir()
            (root / "registry/retired_ids.json").write_text("{}")
            inventory = {f"gh:{100+i}": {} for i in range(len(sizes))}
            published = []
            elapsed = 0
            def eligible(*args, **kwargs):
                return [(key, {}, {"vpk": {"bytes_read": size, **({"expanded_bytes": 528_600_445}
                          if index in large_indices else {})}})
                        for index, (key, size) in enumerate(zip(inventory, sizes)) if key not in published]
            def spec(root, row, *args):
                return {"key": row[0]}, None
            def stage(root, spec, *args):
                nonlocal elapsed
                elapsed += stage_seconds
                published.append(spec["key"])
                return True
            with patch.object(imp, "ROOT", root), \
                 patch("sys.argv", ["import_orbit_discoveries", "--stage"]), \
                 patch.object(imp, "resolve_orbit_revision", return_value="a"*40), \
                 patch.object(imp, "read_orbit_json", side_effect=lambda rev, name, *args:
                              inventory if name == "candidates.json" else {}), \
                 patch.object(imp.auto, "canonical_records", return_value=[]), \
                 patch.object(imp.auto, "eligible_rows", side_effect=eligible), \
                 patch.object(imp.auto, "prepared_priority", return_value=True), \
                 patch.object(imp.auto, "is_deferred", return_value=False), \
                 patch.object(imp.auto, "automatic_spec", side_effect=spec), \
                 patch.object(imp, "stage_one", side_effect=stage), \
                 patch.object(imp.time, "monotonic", side_effect=lambda: elapsed):
                for count in expected_counts:
                    self.assertEqual(imp.main(), 0)
                    self.assertEqual(len(published), count)
                cursor = json.loads((root / imp.auto.CURSOR).read_text())
                self.assertEqual(cursor["feedback"], {})
            return published

    def test_batch_can_stage_more_than_ten_verified_candidates(self):
        self.run_batch([100]*37, [37, 37])

    def test_byte_budget_tries_smaller_candidates_and_retries_larger_next_run(self):
        m = 1024 * 1024
        self.assertEqual(self.run_batch([64*m, 70*m, 32*m], [2, 3], capacity=96*m),
                         ["gh:100", "gh:102", "gh:101"])

    def test_time_budget_resumes_unattempted_candidates(self):
        self.run_batch([100]*23, [12, 23], seconds=12, stage_seconds=1)

    def test_expanded_package_uses_one_reserved_slot_then_rotates(self):
        self.assertEqual(self.run_batch([100, 200, 300, 400], [3, 4], large_indices=(1, 3)),
                         ["gh:101", "gh:100", "gh:102", "gh:103"])

    def test_expanded_package_requires_exact_enrichment_evidence(self):
        with tempfile.TemporaryDirectory() as d, patch.object(imp, "MAX_UNPACKED", 64):
            path = Path(d) / "test.vpk"
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("sce_sys/param.sfo", sfo("DEMO00001"))
                z.writestr("eboot.bin", b"x"*100)
                total = sum(i.file_size for i in z.infolist())
            with self.assertRaisesRegex(ValueError, "expands beyond"):
                imp.full_package(path, "DEMO00001")
            with self.assertRaisesRegex(ValueError, "expanded size changed"):
                imp.full_package(path, "DEMO00001", expected_expanded_bytes=total+1)
            with self.assertRaisesRegex(ValueError, "Invalid expanded VPK evidence"):
                imp.full_package(path, "DEMO00001", expected_expanded_bytes=imp.auto.MAX_LARGE_EXPANDED+1)
            imp.full_package(path, "DEMO00001", expected_expanded_bytes=total)

    def test_select_release_accepts_96_mib_but_not_one_extra_byte(self):
        limit = 96 * 1024 * 1024
        self.assertEqual(imp.MAX_VPK, limit)
        self.assertEqual(imp.MAX_UNPACKED, 256 * 1024 * 1024)
        for size in (64 * 1024 * 1024 + 1, limit):
            asset = {**self.asset, "size": size}
            self.assertEqual(imp.select_release(self.spec, {**self.release, "assets": [asset]})[0], asset)
        with self.assertRaisesRegex(ValueError, "VPK size"):
            imp.select_release(self.spec, {**self.release, "assets": [{**self.asset, "size": limit+1}]})

    def test_orbit_snapshot_pins_both_files(self):
        sha = "a"*40
        raw = b'{"schema_version":1}'
        with patch.object(imp, "api_json", return_value={
                "ref": "refs/heads/main", "object": {"type": "commit", "sha": sha}}) as api, \
                patch.object(imp, "public_bytes", return_value=raw) as fetch:
            revision = imp.resolve_orbit_revision()
            self.assertEqual(revision, sha)
            api.assert_called_once_with(imp.ORBIT_REPO, "git/ref/heads/main")
            digest = hashlib.sha256(raw).hexdigest()
            self.assertEqual(imp.read_orbit_json(revision, "candidates.json", 100, digest), {"schema_version":1})
            imp.read_orbit_json(revision, "enrichment_state.json", 100, digest)
            self.assertEqual([call.args[0] for call in fetch.call_args_list], [
                imp.ORBIT_BASE + sha + "/data/discovery/candidates.json",
                imp.ORBIT_BASE + sha + "/data/discovery/enrichment_state.json"])

    def test_orbit_event_revision_and_hash_fail_closed(self):
        sha = "b"*40
        with patch.object(imp, "api_json") as api, patch.object(imp, "public_bytes", return_value=b"{}"):
            self.assertEqual(imp.resolve_orbit_revision(sha), sha)
            api.assert_not_called()
            for invalid in ("main", "../main", "https://example.org", "a"*39):
                with self.assertRaisesRegex(ValueError, "checkpoint SHA"):
                    imp.resolve_orbit_revision(invalid)
            with self.assertRaisesRegex(ValueError, "hash mismatch"):
                imp.read_orbit_json(sha, "candidates.json", 100, "c"*64)
            with self.assertRaisesRegex(ValueError, "snapshot file"):
                imp.read_orbit_json(sha, "../config.json", 100)

    def test_candidate_and_status_policy(self):
        imp.validate_approval(self.spec,self.entry)
        for change in ({"status":"Verified"},{"project":"other/demo"},{"id":"../demo"}):
            with self.assertRaises(ValueError):
                imp.validate_approval({**self.spec,**change},self.entry)

    def test_current_release_requires_exact_unique_official_vpk(self):
        asset,when=imp.select_release(self.spec,self.release)
        self.assertEqual(asset,self.asset)
        self.assertEqual(when,"2020-01-01")
        for change in ({"draft":True},{"prerelease":True},{"tag_name":"v2.0"},
                       {"published_at":"2026-01-01T00:00:00Z"},
                       {"assets":[self.asset,self.asset]},
                       {"assets":[{**self.asset,"browser_download_url":"https://example.org/demo.vpk"}]}):
            with self.assertRaises(ValueError):
                imp.select_release(self.spec,{**self.release,**change})

    def test_verified_vpk_recovers_native_media(self):
        with tempfile.TemporaryDirectory() as temp:
            path=Path(temp)/"demo.vpk"
            with zipfile.ZipFile(path,"w") as z:
                z.writestr("sce_sys/param.sfo",sfo("DEMO00001"))
                z.writestr("eboot.bin",b"synthetic test fixture")
                z.writestr("sce_sys/icon0.png",png("red"))
                z.writestr("sce_sys/pic0.png",png("blue"))
                z.writestr("sce_sys/livearea/contents/bg.png",png("blue"))
            imp.full_package(path,"DEMO00001")
            icon,shots,media=imp.native_media(path,"demo")
            self.assertTrue(icon.startswith(imp.CANONICAL+"apps/media/demo/"))
            self.assertEqual(len(shots),1)
            self.assertEqual(len(media),2)
            with self.assertRaises(Exception):
                imp.full_package(path,"OTHER0001")

    def test_missing_icon_and_category_raw_fallback(self):
        from scripts.archive_media_backup import category_fallback_artwork, external_urls
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            package = root/"demo.vpk"
            with zipfile.ZipFile(package, "w") as z:
                z.writestr("sce_sys/param.sfo", sfo("DEMO00001"))
                z.writestr("eboot.bin", b"fixture")
            imp.full_package(package, "DEMO00001")
            self.assertEqual(imp.native_media(package, "demo", allow_missing_icon=True), (None, [], {}))
            with self.assertRaises(ValueError):
                imp.native_media(package, "demo")
            with patch.object(imp, "api_json", return_value={"tree": []}), \
                 patch.object(imp, "public_bytes", side_effect=ValueError("404")):
                self.assertEqual(imp.repository_icon("dev/demo", "v1", "demo"), (None, {}))
            (root/"categories/icons").mkdir(parents=True)
            (root/"categories/icons/games.png").write_bytes(png("red"))
            url = imp.category_icon(root, {"icon":"icons/games.png"})
            self.assertEqual(url, imp.CANONICAL+"categories/icons/games.png")
            self.assertTrue(category_fallback_artwork(url))
            self.assertEqual(external_urls({"icon":url}), [])
            with self.assertRaises(ValueError):
                imp.category_icon(root, {"icon":"https://example.com/icon.png"})

    def test_repository_icon_uses_validated_raw_image(self):
        with patch.object(imp, "api_json", return_value={"tree": []}), \
             patch.object(imp, "public_bytes", return_value=png("red")) as reader:
            icon, media = imp.repository_icon("dev/demo", "v1", "demo")
        self.assertTrue(icon.startswith(imp.CANONICAL+"apps/media/demo/"))
        self.assertEqual(len(media), 1)
        self.assertTrue(reader.call_args.args[0].startswith("https://raw.githubusercontent.com/dev/demo/v1/"))

    @staticmethod
    def screenshot_blob(path, raw):
        return {"path": path, "type": "blob", "mode": "100644", "size": len(raw),
                "sha": hashlib.sha1(f"blob {len(raw)}\0".encode() + raw).hexdigest()}

    def test_repository_gallery_variants_and_only_verified_bytes(self):
        img = io.BytesIO()
        Image.new("RGB", (320, 180), "yellow").save(img, "JPEG")
        jpg = img.getvalue()
        web = io.BytesIO()
        Image.new("RGB", (320, 180), "purple").save(web, "WEBP")
        webp = web.getvalue()
        gallery = {"README.md": b"![Gameplay](docs/images/scene.png)",
                   "docs/screenshots/bay-city.jpg": jpg, "media/Vita-Screens/nivel 1.webp": webp,
                   "Screens/duplicate.jpeg": jpg, "docs/images/scene.png": png("blue"),
                   "docs/screenshots/banner.png": png("red"), "tests/screenshots/no.png": png("white"),
                   "sce_sys/livearea/contents/bg.png": png("gray"),
                   "docs/screenshots/broken.png": b"<html>not an image</html>"}
        tree = {"tree": [self.screenshot_blob(path, raw) for path, raw in gallery.items()]}
        from urllib.parse import unquote
        root = "https://raw.githubusercontent.com/dev/demo/v1.0/"
        def fetch(url, limit):
            self.assertTrue(url.startswith(root))
            return gallery[unquote(url.removeprefix(root))]
        hints = [root + "docs/images/scene.png",
                 "https://raw.githubusercontent.com/other/repo/v1.0/screenshot.png"]
        with patch.object(imp, "api_json", return_value=tree) as api, \
             patch.object(imp, "public_bytes", side_effect=fetch) as reader:
            shots, media = imp.repository_screenshots("dev/demo", "v1.0", "demo", "main", hints)
        self.assertEqual({p.suffix for p in media}, {".jpg", ".webp", ".png"})
        self.assertEqual(len(shots), 3)
        self.assertEqual(set(media.values()), {jpg, webp, gallery["docs/images/scene.png"]})
        api.assert_called_once_with("dev/demo", "git/trees/v1.0?recursive=1")
        self.assertNotIn(root + "docs/screenshots/banner.png", [x.args[0] for x in reader.call_args_list])

    def test_readme_only_captures_require_context_and_matching_source(self):
        raw = """# Proyecto
![Decoración sin contexto](../resources/intro.png)
![Logo del port](../resources/mark.png)
## Capturas de pantalla
![](../resources/step%201.jpg)
<img alt="Gameplay" src="../media/step2.webp">
![Partida][good]
![Logo](../screens/gallery-picture.png)
<img alt="badge" src="../resources/build.png">
![](https://elsewhere.example/step.png)
![](https://raw.githubusercontent.com/dev/demo/v1.0/media/stage.png)
### Sponsor
![](../media/sponsor.png)
## Instalación
![](../resources/example.png)
[good]: ../photos/stage.jpg
"""
        captures, decorated = imp.readme_gallery_evidence(raw.encode(), "docs/README.es.md", "dev/demo", "v1.0")
        self.assertEqual(captures, {"resources/step 1.jpg", "media/step2.webp",
                                   "photos/stage.jpg", "media/stage.png"})
        self.assertEqual(decorated, {"resources/mark.png", "screens/gallery-picture.png",
                                    "resources/build.png", "media/sponsor.png"})

    def test_orbit_hints_alone_do_not_promote_arbitrary_readme_images(self):
        raw = png("green")
        tree = {"tree": [self.screenshot_blob("docs/hero.png", raw),
                          self.screenshot_blob("docs/screenshots/frame.png", raw)]}
        prefix = "https://raw.githubusercontent.com/dev/demo/v1.0/"
        with patch.object(imp, "api_json", return_value=tree), \
             patch.object(imp, "public_bytes", return_value=raw) as reader:
            shots, media = imp.repository_screenshots("dev/demo", "v1.0", "demo",
                                                       orbit_hints=[prefix + "docs/hero.png"])
        self.assertEqual(len(shots), 1)
        reader.assert_called_once_with(prefix + "docs/screenshots/frame.png", imp.MAX_MEDIA)

    def test_default_branch_when_release_captures_unavailable(self):
        raw = png("blue")
        good = {"tree": [self.screenshot_blob("assets/gameplay-01.png", raw)]}
        bad = {"tree": [self.screenshot_blob("screens/a.png", png("red"))]}
        with patch.object(imp, "api_json", side_effect=[bad, good]) as api, \
             patch.object(imp, "public_bytes", return_value=raw) as fetch:
            shots, media = imp.repository_screenshots("dev/demo", "v1.0", "demo", "main")
        self.assertEqual(len(shots), 1)
        self.assertEqual(list(media.values()), [raw])
        self.assertIn("/main/", fetch.call_args.args[0])
        self.assertEqual(api.call_count, 2)
        with patch.object(imp, "api_json", side_effect=imp.GitHubResourceNotFound("missing")):
            self.assertEqual(imp.repository_screenshots("dev/demo", "v1.0", "demo", "main"), ([], {}))

    def test_multilingual_vpk_title_survives_import_and_archive_identity(self):
        # Use a real synthetic VPK/SFO and execute the full staging path.
        title = "云音"
        tid = "PF2A47F97"
        keys = b"TITLE_ID\0TITLE\0"
        tv, nv = tid.encode() + b"\0", title.encode("utf-8") + b"\0"
        raw = struct.pack("<4sIIII", b"\0PSF", 0x101, 52, 52+len(keys), 2)
        raw += struct.pack("<HHIII", 0, 0x204, len(tv), len(tv), 0)
        raw += struct.pack("<HHIII", 9, 0x204, len(nv), len(nv), len(tv)) + keys + tv + nv
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as z:
            z.writestr("sce_sys/param.sfo", raw)
            z.writestr("eboot.bin", b"fixture")
            z.writestr("sce_sys/icon0.png", png("red"))
            z.writestr("sce_sys/livearea/contents/bg.png", png("black"))
        payload = buffer.getvalue()
        digest = hashlib.sha256(payload).hexdigest()
        spec = {**self.spec, "id": "yunyin", "title_id": tid, "name": "YUNYIN",
                "description": "Music player", "long_description": "Music player",
                "author_ids": ["dev"], "category_id": "media", "subcategory_ids": ["music-player"],
                "requirements": "- no data", "automatic": True,
                "expected_url": self.asset["browser_download_url"], "expected_sha256": digest,
                "expected_bytes": len(payload)}
        entry = {**self.entry, "app_draft": {"links": [{"type": "Download", "url": spec["expected_url"]}]}}
        release = {**self.release, "assets": [{**self.asset, "size": len(payload)}]}
        def download(item, target, **kwargs):
            target.write_bytes(payload)
            return len(payload), digest
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for d in ("apps", "registry", "authors", "categories"):
                (root/d).mkdir()
            (root/"registry/retired_ids.json").write_text(json.dumps({"apps":{"ids":[],"title_ids":[]},"authors":{"ids":[]}}))
            (root/"authors/dev.json").write_text(json.dumps({"id":"dev","name":"dev"}))
            (root/"categories/media.json").write_text(json.dumps({"id":"media","subcategories":[{"id":"music-player"}]}))
            upstream = png("blue")
            tree = {"tree": [self.screenshot_blob("docs/screenshots/goals.png", upstream)]}
            with patch.object(imp, "api_json", side_effect=[{"id":123,"full_name":"dev/demo"},release,tree]), \
                 patch.object(imp, "official_asset_metadata", return_value=(len(payload), digest)), \
                 patch.object(imp, "public_bytes", return_value=upstream), \
                 patch.object(imp, "download_source", side_effect=download):
                app, media = imp.plan_one(root, spec, entry)
            self.assertEqual(set(media.values()), {png("red"), upstream})
            self.assertEqual(app["screenshots"], [imp.CANONICAL + "apps/media/yunyin/" +
                                                  hashlib.sha256(upstream).hexdigest() + ".png"])
            with patch.object(imp, "api_json", side_effect=[{"id":123,"full_name":"dev/demo"},release,{"tree":[]}]), \
                 patch.object(imp, "official_asset_metadata", return_value=(len(payload), digest)), \
                 patch.object(imp, "download_source", side_effect=download):
                fallback, fallback_media = imp.plan_one(root, spec, entry)
            self.assertEqual(set(fallback_media.values()), {png("red"), png("black")})
            self.assertEqual(fallback["icon"], app["icon"])
            self.assertEqual(len(fallback["screenshots"]), 1)
            with patch.object(imp, "api_json", side_effect=[{"id":123,"full_name":"dev/demo"},release]), \
                 patch.object(imp, "download_source") as forbidden_download:
                with self.assertRaisesRegex(ValueError, "Enrichment and current release differ"):
                    imp.plan_one(root, {**spec, "expected_bytes": len(payload)-1}, entry)
                forbidden_download.assert_not_called()
            self.assertEqual(app["name"], title)
            self.assertEqual(to_v2(app)["n"], title)
            self.assertEqual(app["title_id"], tid)
            self.assertEqual(app["id"], "yunyin")
            self.assertEqual(app["subcategory_ids"], ["music-player"])
            self.assertTrue(media)

    def test_refuse_duplicate_title_and_never_overwrite(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            for d in ("apps","registry"):
                (root/d).mkdir()
            (root/"registry/retired_ids.json").write_text(json.dumps({"apps":{"ids":[],"title_ids":[]},"authors":{"ids":[]}}))
            (root/"apps/other.json").write_text(json.dumps({"id":"other","tid":"DEMO00001"}))
            with self.assertRaisesRegex(ValueError,"Title ID already registered"):
                imp.plan_one(root,self.spec,self.entry)
            (root/"apps/other.json").unlink()
            prior={"id":"demo","title_id":"DEMO00001","source_name":"Orbit","source_id":"gh:123"}
            (root/"apps/demo.json").write_text(json.dumps(to_v2(prior)))
            self.assertEqual(imp.plan_one(root,self.spec,{}),(None,{}))
            self.assertEqual(to_v1(json.loads((root/"apps/demo.json").read_text())),prior)

    def test_license_notice_must_match_reviewed_release(self):
        notice="Copyright Example\nPermission is hereby granted"
        policy={"approved":[{**self.spec,"license":"MIT","license_path":"LICENSE","license_text":notice}]}
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            (root/"config").mkdir()
            (root/imp.POLICY).write_text(json.dumps(policy))
            with patch.object(imp,"public_bytes",return_value=notice.encode()):
                self.assertEqual(imp.reviewed_license(root,"demo","dev/demo","v1.0"),notice)
            with patch.object(imp,"public_bytes",return_value=b"changed"):
                with self.assertRaises(ValueError):
                    imp.reviewed_license(root,"demo","dev/demo","v1.0")
            with self.assertRaises(ValueError):
                imp.reviewed_license(root,"demo","dev/demo","v2.0")



class InitialReleaseChecks(unittest.TestCase):
    def setUp(self):
        self.pre = {"automatic": True, "project": "dev/demo", "tag": "v0.2", "release_channel": "prerelease_only"}
        self.stable = {**self.pre, "release_channel": "stable"}
        self.asset = {"id": 43, "size": 120, "name": "demo.vpk", "state": "uploaded",
                      "browser_download_url": "https://github.com/dev/demo/releases/download/v0.2/demo.vpk"}
        self.release = {"draft": False, "prerelease": True, "tag_name": "v0.2",
                        "published_at": f"{date.today().isoformat()}T00:00:00Z", "assets": [self.asset]}

    def test_independent_check_only_falls_back_on_verified_missing_stable(self):
        with patch.object(imp, "api_json", side_effect=[imp.GitHubResourceNotFound("404"), [self.release]]) as api:
            selected = imp.current_release(self.pre)
            self.assertEqual(imp.select_release(self.pre, selected)[0], self.asset)
            self.assertEqual([c.args[1] for c in api.call_args_list], ["releases/latest", imp.PRERELEASE_QUERY])
        for spec, error in ((self.stable, imp.GitHubResourceNotFound("404")), (self.pre, ValueError("403"))):
            with patch.object(imp, "api_json", side_effect=error) as api, self.assertRaises(type(error)):
                imp.current_release(spec)
            self.assertEqual(api.call_count, 1)

    def test_reject_stable_appearing_or_beta_replaced_or_multiple_vpks(self):
        for metadata in ({**self.release, "prerelease": False}, {**self.release, "tag_name": "v0.3"},
                         {**self.release, "assets": [self.asset, self.asset]}):
            with self.subTest(metadata=metadata), self.assertRaises(ValueError):
                imp.select_release(self.pre, metadata)
        with self.assertRaises(ValueError):
            imp.select_release(self.stable, self.release)

if __name__=="__main__":
    unittest.main()
