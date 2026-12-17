import unittest
import json
import tempfile
from pathlib import Path
from unittest.mock import patch
from scripts import archive_item_creation as a
from scripts.archive_backup_batch import Deferred


class CreationTests(unittest.TestCase):
    def test_search_also_uses_title_id_for_discovery(self):
        with patch.object(a.requests, "get") as get:
            get.return_value.status_code = 200
            get.return_value.json.return_value = {"response": {"numFound": 0, "docs": []}}
            self.assertEqual(a.search_pilot("owner@example.org", "alice-app", "Alice", title_id="ALICE1001"), [])
            query = get.call_args.kwargs["params"]["q"]
            self.assertIn("identifier:*alice-app*", query)
            self.assertIn("identifier:*alice1001*", query)

    def test_unicode_account_search_is_scoped_and_safe(self):
        for title in ("云音", "日本語ゲーム", "테스트 게임", "Музыкальный плеер", "Música", "العربية", "Descent ディセント"):
            with self.subTest(title=title), patch.object(a.requests, "get") as get:
                get.return_value.status_code = 200
                get.return_value.json.return_value = {"response": {"numFound": 0, "docs": []}}
                self.assertEqual(a.search_pilot("owner@example.org", "demo", title), [])
                query = get.call_args.kwargs["params"]["q"]
                self.assertTrue(query.startswith('uploader:"owner@example.org" AND ('))
                self.assertIn(f'title:"{title}"', query)
                self.assertIn("identifier:*demo*", query)
                if title == "Descent ディセント":
                    self.assertIn('title:"Descent"', query)
        for title in ('" OR *:*', "a\\b", "x:y", "x\u202e", "x\n", "!!!", "", "a"*101):
            with self.subTest(title=title), patch.object(a.requests, "get") as get:
                with self.assertRaises(Deferred):
                    a.search_pilot("owner@example.org", "demo", title)
                get.assert_not_called()
        self.assertEqual(a.safe_search_title('Jeu: "Étoile"'), "Jeu   Étoile")
        self.assertEqual(a.safe_search_title("Cafe\u0301"), "Café")

    def test_missing_metadata_only_empty_object(self):
        with patch.object(a, "fetch_item_metadata", return_value={}):
            self.assertIsNone(a.lookup("psvitaalive-vitaforge"))
        with patch.object(a, "fetch_item_metadata", return_value={"metadata": {}}):
            with self.assertRaises(Deferred):
                a.lookup("psvitaalive-vitaforge")
        with patch.object(a, "fetch_item_metadata", side_effect=TimeoutError):
            with self.assertRaises(Deferred):
                a.lookup("psvitaalive-vitaforge")

    def test_archive_hints_include_game_and_data_files(self):
        app = {"id": "vitaforge", "links": [
            {"type": "Game Files", "url": "https://archive.org/download/game-item/game.zip"},
            {"type": "Data Files", "url": "https://archive.org/download/data-item/data.zip"}]}
        self.assertEqual(a.archive_hints(app, {}), {"game-item", "data-item"})
        self.assertEqual(a.archive_link_candidates(app), {
            "vpk": set(), "game": {"game-item"}, "data": {"data-item"}})
        app["links"].append({"type": "Download", "name": "VPK",
                             "url": "https://archive.org/download/vpk-item/app.vpk"})
        self.assertEqual(a.archive_link_candidates(app), {
            "vpk": {"vpk-item"}, "game": {"game-item"}, "data": {"data-item"}})
        app["icon"] = "https://archive.org/download/media-item/icon.png"
        self.assertEqual(a.archive_hints(app, {}), {
            "game-item", "data-item", "vpk-item", "media-item"})

    def test_existing_item_checkpoint_manifest_contains_only_vpk(self):
        item = {"app_id": "demo", "version": "1.0",
                "source_url": "https://github.com/owner/repo/releases/download/v1/app.vpk",
                "size_bytes": 123}
        vpk = a.expected_filename(item)
        info = {"size": 123, "md5": "b" * 32, "sha256": "a" * 64}
        job = {"source_url": item["source_url"], "files": {vpk: info},
               "media": {}, "attempted": [], "existing_item": True}
        files, media = a.validate_job(job, {"icon": None, "screenshots": []},
                                      item, expected_sha="a" * 64)
        self.assertEqual(files, {vpk: info})
        self.assertEqual(media, {})

    def test_checkpoint_allows_optional_artwork_to_be_omitted(self):
        app = {"id": "optional-artwork", "icon": "https://unsupported.example/icon.png",
               "screenshots": ["https://unsupported.example/shot.png"]}
        item = {"app_id": app["id"], "version": "1.0",
                "source_url": "https://github.com/owner/repo/releases/download/v1/app.vpk",
                "size_bytes": 123, "archive_identifier": "psvitaalive-optional-artwork"}
        vpk = a.expected_filename(item)
        files = {
            vpk: {"size": 123, "md5": "b" * 32, "sha256": "a" * 64},
            "SOURCES.txt": {"size": 20, "md5": "c" * 32, "sha256": "d" * 64},
        }
        job = {"source_url": item["source_url"], "files": files,
               "media": {}, "attempted": []}
        validated_files, media = a.validate_job(job, app, item, expected_sha="a" * 64)
        self.assertEqual(validated_files, files)
        self.assertEqual(media, {})

    def test_new_identifiers_include_title_id_and_legacy_names_are_lookup_only(self):
        modern = a.identifier_options("american-mcgees-alice", "ALICE1001")
        self.assertEqual(modern[0], "psvitaalive-american-mcgees-alice-alice1001")
        self.assertTrue(all("alice1001" in item for item in modern))
        self.assertEqual(a.legacy_identifier_options("american-mcgees-alice"), (
            "psvitaalive-american-mcgees-alice",
            "psvitaalive-american-mcgees-alice-psvita",
            "psvitaalive-american-mcgees-alice-homebrew",
            "psvitaalive-american-mcgees-alice-archive"))
        self.assertTrue(set(a.legacy_identifier_options("american-mcgees-alice")).issubset(
            a.recognized_identifier_options("american-mcgees-alice", "ALICE1001")))
        with self.assertRaises(Deferred):
            a.identifier_options("american-mcgees-alice", "../ALICE1001")

    def test_owned_legacy_identifier_blocks_duplicate_new_creation(self):
        legacy = a.legacy_identifier_options("vitaforge")[0]
        own = {"metadata": {"uploader": "expected"}, "files": []}
        with self.assertRaisesRegex(Deferred, "Existing own candidate"):
            a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
                fetch=lambda item: own if item == legacy else None,
                search=lambda _: [])

    def test_legacy_names_are_never_selected_for_new_items(self):
        third_party = {"metadata": {"uploader": "another-account"}, "files": []}
        selected = a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
            fetch=lambda item: third_party if item in a.legacy_identifier_options("vitaforge") else None,
            search=lambda _: [])
        self.assertEqual(selected, a.identifier_options("vitaforge", "VITAFORGE")[0])

    def test_history_prevents_creation(self):
        self.assertEqual(a.archive_hints({"id": "vitaforge"}, {"vitaforge": {"old-item"}}),
                         {"old-item"})

    def test_no_unowned_item(self):
        with self.assertRaises(Deferred):
            a.require_owner({"metadata": {"uploader": "other"}}, "expected")

    def test_absent_remote_no_repeat(self):
        with self.assertRaises(Deferred) as ctx:
            a.verify_remote("psvitaalive-vitaforge", "x.vpk", {}, {"files": []}, None)
        self.assertEqual(ctx.exception.status, "VERIFYING")


    def test_third_party_match_does_not_block_free_identifier(self):
        data = {"metadata": {"uploader": "other"}, "files": []}
        options = a.identifier_options("vitaforge", "VITAFORGE")
        selected = a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
            fetch=lambda i: data if i == "unrelated-vitaforge" else None,
            search=lambda owner: ["unrelated-vitaforge"])
        self.assertEqual(selected, options[0])

    def test_owned_alternate_identifier_blocks_creation(self):
        data = {"metadata": {"uploader": "expected"}, "files": []}
        with self.assertRaisesRegex(Deferred, "Existing own candidate: old-vitaforge"):
            a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
                fetch=lambda i: data if i == "old-vitaforge" else None,
                search=lambda owner: ["old-vitaforge"])

    def test_verified_matching_title_id_search_hit_reuses_owned_item(self):
        app = {"id": "target-app", "title_id": "TARG00001", "name": "Target App"}
        identifier = "legacy-similar-item"
        remote = {"metadata": {"uploader": "expected"},
                  "files": [{"name": "Target-App-old.vpk", "size": "123", "md5": "a" * 32}]}
        checked = []
        selected = a.select_destination(
            app["id"], "expected", title_id=app["title_id"],
            fetch=lambda candidate: remote if candidate == identifier else None,
            search=lambda _owner: [identifier],
            same_package=lambda candidate, metadata: checked.append((candidate, metadata)) or True)
        self.assertEqual(selected, identifier)
        self.assertEqual(checked, [(identifier, remote)])

        exact = a.identifier_options(app["id"], app["title_id"])[0]
        self.assertEqual(a.select_destination(
            app["id"], "expected", title_id=app["title_id"],
            fetch=lambda candidate: remote if candidate == exact else None,
            search=lambda _owner: [],
            same_package=lambda _candidate, _metadata: True), exact)

        with self.assertRaisesRegex(Deferred, "Existing own candidate"):
            a.select_destination(
                app["id"], "expected", title_id=app["title_id"],
                fetch=lambda candidate: remote if candidate == identifier else None,
                search=lambda _owner: [identifier],
                same_package=lambda *_: False)

    def test_distinct_canonical_vpk_ignores_false_title_match(self):
        app = {"id": "descent-vita", "title_id": "DSCT00001", "name": "Descent ディセント",
               "links": [{"type": "Download", "name": "VPK", "url": "https://github.com/dev/descent/releases/download/1.0.3/Descent1.0.3.vpk"}]}
        other = {"id": "amnesia-the-dark-descent", "title_id": "AMNE00001", "name": "Amnesia: The Dark Descent",
                 "links": [{"type": "Download", "name": "VPK", "url": "https://archive.org/download/amnesia-the-dark-descent_202608/Amnesia-Vita-01.50.vpk"}]}
        ident = "amnesia-the-dark-descent_202608"
        md = {"metadata": {"uploader": "expected", "title": other["name"]},
              "files": [{"name": "Amnesia-Vita-01.50.vpk"}, {"name": "Amnesia-Vita-01.00.vpk"}, {"name": "Game Files.zip"}]}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "apps").mkdir()
            (root / "apps" / "amnesia.json").write_text(json.dumps(other), encoding="utf-8")
            def verify_other(identifier, entries, title_id):
                return (title_id == "AMNE00001"
                        and {entry["name"] for entry in entries} == {
                            "Amnesia-Vita-01.50.vpk", "Amnesia-Vita-01.00.vpk"})
            unrelated = a.catalog_search_exclusions(root, app, verify_other_vpks=verify_other)
            def select(candidate_md):
                return a.select_destination(app["id"], "expected", title_id=app["title_id"],
                    fetch=lambda i: candidate_md if i == ident else None,
                    search=lambda owner: [ident], unrelated=unrelated)
            self.assertEqual(select(md), "psvitaalive-descent-vita-dsct00001")
            for ambiguous in (
                {**md, "files": []},
                {**md, "files": md["files"] + [{"name": "Descent1.0.3.vpk"}]},
                {**md, "files": md["files"] + [{"name": "unidentified.vpk"}]},
            ):
                with self.subTest(ambiguous=ambiguous):
                    with self.assertRaisesRegex(Deferred, "Existing own candidate"):
                        select(ambiguous)
            # Stale Archive.org title metadata cannot override the verified VPK identity.
            for stale_metadata in (
                {**md, "metadata": {**md["metadata"], "title_id": app["title_id"]}},
                {**md, "metadata": {**md["metadata"], "title": app["name"],
                                    "source": "https://github.com/dev/descent"}},
            ):
                self.assertEqual(select(stale_metadata), "psvitaalive-descent-vita-dsct00001")
            # A second canonical VPK reference makes the association ambiguous.
            (root / "apps" / "shared.json").write_text(json.dumps({**other, "id": "shared", "title_id": "OTHER0001"}), encoding="utf-8")
            unrelated = a.catalog_search_exclusions(root, app)
            with self.assertRaisesRegex(Deferred, "Existing own candidate"):
                select(md)

    def test_kart_variants_require_binary_identity_before_ignoring_search_hit(self):
        target = {"id": "srb2-vita", "title_id": "SRBV00001", "name": "Sonic Robo Blast 2",
                  "links": [{"type": "Download", "name": "VPK", "url": "https://github.com/dev/srb2/releases/download/0.5.1/srb2.vpk"}]}
        ident = "sonic-robo-blast-2-kart-psvita"
        other = {"id": "srb2-kart", "title_id": "SRB2KART0", "name": "Sonic Robo Blast 2 Kart",
                 "links": [{"type": "Download", "name": "VPK",
                            "url": f"https://archive.org/download/{ident}/srb2kart-modern-vitagl.vpk"}]}
        entries = [{"name": "srb2kart-modern-vitagl.vpk"}, {"name": "srb2kart-2019-vitagl.vpk"}]
        md = {"metadata": {"uploader": "expected", "title": other["name"]}, "files": entries}
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "apps").mkdir()
            (root / "apps" / "kart.json").write_text(json.dumps(other), encoding="utf-8")
            seen = []
            def verify(identifier, files, title_id):
                seen.append((identifier, files, title_id))
                return True
            checker = a.catalog_search_exclusions(root, target, verify_other_vpks=verify)
            self.assertEqual(a.select_destination("srb2-vita", "expected", title_id="SRBV00001",
                fetch=lambda x: md if x == ident else None, search=lambda _: [ident],
                unrelated=checker), "psvitaalive-srb2-vita-srbv00001")
            self.assertEqual(seen, [(ident, entries, "srb2kart0")])
            self.assertTrue(checker(ident, {**md, "metadata": {**md["metadata"], "title_id": "SRBV00001"}}))
            self.assertFalse(a.catalog_search_exclusions(root, target,
                verify_other_vpks=lambda *_: False)(ident, md))

    def test_unindexed_owned_legacy_vpk_can_be_excluded_by_embedded_title_id(self):
        app = {"id": "american-mcgees-alice", "title_id": "ALICE1001",
               "name": "American McGee's Alice",
               "links": [{"type": "Download", "name": "VPK",
                          "url": "https://github.com/Anezium/Alice/releases/download/v2/Alice.vpk"}]}
        identifier = "american-mcgees-alice-psvita-aliceru01"
        md = {"metadata": {"uploader": "expected", "title": app["name"],
                           "source": "https://github.com/Anezium/Alice"},
              "files": [{"name": "Alice-old.vpk", "size": "123", "md5": "a" * 32}]}
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "apps").mkdir()
            seen = []
            def verify(candidate, entries, title_id):
                seen.append((candidate, entries, title_id))
                return title_id == "!different:alice1001"
            unrelated = a.catalog_search_exclusions(root, app, verify_other_vpks=verify)
            selected = a.select_destination(
                app["id"], "expected", title_id=app["title_id"],
                fetch=lambda candidate: md if candidate == identifier else None,
                search=lambda _: [identifier], unrelated=unrelated)
            self.assertEqual(selected, a.identifier_options(app["id"], app["title_id"])[0])
            self.assertEqual(seen[0][0], identifier)
            self.assertEqual(seen[0][2], "!different:alice1001")

            with self.assertRaisesRegex(Deferred, "Existing own candidate"):
                a.select_destination(
                    app["id"], "expected", title_id=app["title_id"],
                    fetch=lambda candidate: md if candidate == identifier else None,
                    search=lambda _: [identifier],
                    unrelated=a.catalog_search_exclusions(
                        root, app, verify_other_vpks=lambda *_: False))

    def test_exact_destination_never_ignored_by_search_exclusion(self):
        with self.assertRaisesRegex(Deferred, "Existing own candidate"):
            a.select_destination("descent-vita", "expected", title_id="DSCT00001",
                fetch=lambda i: {"metadata": {"uploader": "expected"}, "files": []} if i == "psvitaalive-descent-vita-dsct00001" else None,
                search=lambda owner: [], unrelated=lambda candidate, md: True)

    def test_three_occupied_options_select_fourth(self):
        data = {"metadata": {"uploader": "other"}, "files": []}
        options = a.identifier_options("vitaforge", "VITAFORGE")
        self.assertEqual(a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
            fetch=lambda i: data if i in options[:3] else None,
            search=lambda owner: []), options[3])

    def test_all_four_occupied_stop(self):
        data = {"metadata": {"uploader": "other"}, "files": []}
        with self.assertRaisesRegex(Deferred, "All Title-ID-qualified"):
            a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
                fetch=lambda i: data, search=lambda owner: [])

    def test_owned_later_option_blocks_even_if_first_free(self):
        data = {"metadata": {"uploader": "expected"}, "files": []}
        last = a.identifier_options("vitaforge", "VITAFORGE")[-1]
        with self.assertRaisesRegex(Deferred, "Existing own candidate"):
            a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
                fetch=lambda i: data if i == last else None, search=lambda owner: [])

    def test_unknown_owner_blocks_creation(self):
        with self.assertRaisesRegex(Deferred, "Unknown owner"):
            a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
                fetch=lambda i: {"metadata": {}, "files": []} if i == "other-vitaforge" else None,
                search=lambda owner: ["other-vitaforge"])

    def test_metadata_outage_does_not_choose_other_identifier(self):
        with self.assertRaisesRegex(Deferred, "unavailable"):
            a.select_destination("vitaforge", "expected", title_id="VITAFORGE",
                fetch=lambda i: (_ for _ in ()).throw(Deferred("WAITING_ARCHIVE", "unavailable")),
                search=lambda owner: [])


    def test_transfer_all_without_public_verification(self):
        files = {"app.vpk": {}, "icon.png": {}, "shot.png": {}}
        job = {"attempted": []}
        calls, snapshots = [], []
        md = {"metadata": {"uploader": "expected"}, "files": []}
        def fetch(identifier):
            return md if calls else None
        def upload(identifier, name, folder, creds, metadata):
            self.assertEqual(snapshots[-1][-1], name)
            calls.append((name, metadata is not None))
        with patch.object(a, "verify_remote", side_effect=AssertionError("public verify during transfer")):
            a.transfer_batch(None, {"name": "Test"}, "item", files, None, job,
                             ("key", "secret", "expected"), fetch=fetch,
                             checkpoint=lambda root, j: snapshots.append(list(j["attempted"])),
                             upload=upload, sleep=lambda n: None)
        self.assertEqual(calls, [("app.vpk", True), ("icon.png", False), ("shot.png", False)])
        self.assertEqual(job["attempted"], list(files))

    def test_resume_old_checkpoint_sends_only_new_file(self):
        files = {"app.vpk": {}, "icon.png": {}, "SOURCES.txt": {}}
        job = {"attempted": ["app.vpk", "icon.png"]}
        md = {"metadata": {"uploader": "expected"}, "files": []}
        calls = []
        a.transfer_batch(None, {}, "item", files, None, job,
                         ("key", "secret", "expected"), fetch=lambda _: md,
                         checkpoint=lambda *_: None,
                         upload=lambda ident, name, *args: calls.append(name),
                         sleep=lambda _: None)
        self.assertEqual(calls, ["SOURCES.txt"])

    def test_uncertain_put_stops_and_retains_intent(self):
        files, job, snapshots = {"a.vpk": {}, "b.png": {}}, {"attempted": []}, []
        def fail(*args):
            raise Deferred("UPLOAD_RESULT_UNCERTAIN", "uncertain")
        with self.assertRaises(Deferred):
            a.transfer_batch(None, {"name": "Test"}, "item", files, None, job,
                             ("key", "secret", "expected"), fetch=lambda _: None,
                             checkpoint=lambda root, j: snapshots.append(list(j["attempted"])),
                             upload=fail)
        self.assertEqual(snapshots, [["a.vpk"]])
        self.assertEqual(job["attempted"], ["a.vpk"])

    def test_wait_for_item_owner_not_file_visibility(self):
        md = {"metadata": {"uploader": "expected"}, "files": []}
        responses = iter([None, {"metadata": {}, "files": []}, md])
        self.assertEqual(a.wait_owned_item("item", "expected", fetch=lambda _: next(responses),
                                           sleep=lambda _: None), md)

    def test_wrong_owner_never_sends_remaining_files(self):
        job = {"attempted": ["a.vpk"]}
        md = {"metadata": {"uploader": "other"}, "files": []}
        with self.assertRaises(Deferred):
            a.transfer_batch(None, {}, "item", {"a.vpk": {}, "b.png": {}}, None, job,
                             ("key", "secret", "expected"), fetch=lambda _: md,
                             checkpoint=lambda *_: self.fail("checkpoint"),
                             upload=lambda *_: self.fail("upload"))

    def test_verify_all_visible_files_even_if_first_missing(self):
        info = {"md5": "hash", "size": 1}
        files = {"a.vpk": info, "b.png": info, "c.png": info}
        md = {"metadata": {"uploader": "expected"}, "files": [
            {"name": "b.png", **info}, {"name": "c.png", **info}]}
        calls = []
        with self.assertRaisesRegex(Deferred, "a.vpk"):
            a.verify_batch("item", files, None, {"attempted": list(files)}, "expected",
                           fetch=lambda _: md, verify=lambda ident, name, *args: calls.append(name))
        self.assertEqual(calls, ["b.png", "c.png"])

    def test_public_delay_does_not_block_other_verifications(self):
        info = {"md5": "hash", "size": 1}
        files = {"a.vpk": info, "b.png": info}
        md = {"metadata": {"uploader": "expected"}, "files": [
            {"name": name, **info} for name in files]}
        calls = []
        def verify(ident, name, *args):
            calls.append(name)
            if name == "a.vpk":
                raise Deferred("WAITING_ARCHIVE", "not public")
        with self.assertRaisesRegex(Deferred, "a.vpk"):
            a.verify_batch("item", files, None, {"attempted": list(files)}, "expected",
                           fetch=lambda _: md, verify=verify)
        self.assertEqual(calls, list(files))

    def test_verification_conflict_is_not_ignored(self):
        info = {"md5": "hash", "size": 1}
        md = {"metadata": {"uploader": "expected"}, "files": [{"name": "a.vpk", **info}]}
        def verify(*args):
            raise Deferred("PENDING_MANUAL", "hash conflict")
        with self.assertRaisesRegex(Deferred, "hash conflict"):
            a.verify_batch("item", {"a.vpk": info}, None, {"attempted": ["a.vpk"]},
                           "expected", fetch=lambda _: md, verify=verify)


if __name__ == "__main__":
    unittest.main()
