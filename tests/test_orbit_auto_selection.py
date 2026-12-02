import copy
import json
import tempfile
import unittest
from pathlib import Path
from scripts import orbit_auto_selection as auto

NOTICE="""MIT License
Copyright (c) 2020 dev
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files, to deal in the Software without restriction.
The above copyright notice and this permission notice shall be included.
THE SOFTWARE IS PROVIDED AS IS, WITHOUT WARRANTY OF ANY KIND."""

class AutomaticTests(unittest.TestCase):
    def setUp(self):
        self.entry={"key":"gh:123","platform":"github","project":"dev/demo","project_type":"homebrew",
                    "author_profile":"https://github.com/dev","app_draft":{"id":"demo","name":"demo","version_date":"2020-01-01","description":"A homebrew demo."}}
        self.result={"state":"inspected","title":{"state":"high","suggestion":"DEMO00001"},
                     "vpk":{"state":"verified","crc_checked":True,"title_id":"DEMO00001","sha256":"a"*64,
                            "bytes_read":100,"artwork":{"icon":{"path":"sce_sys/icon0.png"}}},
                     "category":{"state":"suggested","category_id":"demos","subcategory_ids":["other"],"classifier_revision":auto.MIN_CLASSIFIER_REVISION},
                     "author":{"state":"draft"},"requirements":{"state":"no_data","value":"- no data"}}
        self.policy={"excluded_projects":[],"allowed_categories":["demos"],"min_release_age_days":365}
        self.retired={"apps":{"ids":[],"title_ids":[]},"authors":{"ids":[]}}

    def rows(self,entry=None,result=None,existing=(),fingerprint=None):
        entry=entry or self.entry
        state={"schema_version":1,"records":{entry["key"]:{"fingerprint":fingerprint or auto.fingerprint(entry),"result":result or self.result}}}
        return auto.eligible_rows({entry["key"]:entry},state,self.policy,list(existing),self.retired)

    def test_select_without_individual_approval(self):
        self.assertEqual(len(self.rows()),1)

    def test_vpk_limit_matches_importer(self):
        from scripts import import_orbit_discoveries as imp
        self.assertEqual(auto.MAX_VPK_BYTES, imp.MAX_VPK)
        result = copy.deepcopy(self.result)
        for size in (64 * 1024 * 1024 + 1, 96 * 1024 * 1024):
            result["vpk"]["bytes_read"] = size
            self.assertEqual(len(self.rows(result=result)), 1)
        result["vpk"]["bytes_read"] += 1
        self.assertEqual(self.rows(result=result), [])

    def test_reject_old_or_unversioned_classification(self):
        for revision in (None, 9, auto.MIN_CLASSIFIER_REVISION - 1, "10", True):
            result = copy.deepcopy(self.result)
            result["category"]["classifier_revision"] = revision
            self.assertEqual(self.rows(result=result), [])
        self.assertEqual(len(self.rows()), 1)

    def test_reject_stale_evidence_title_and_source_collision(self):
        self.assertEqual(self.rows(fingerprint="stale"),[])
        self.assertEqual(self.rows(existing=[{"id":"other","title_id":"DEMO00001"}]),[])
        self.assertEqual(self.rows(existing=[{"id":"other","source_url":"https://github.com/dev/demo"}]),[])

    def test_require_verified_binary_icon_category_and_author(self):
        for field,value in (("title",{"state":"ambiguous"}),("category",{"state":"missing"}),("author",{"state":"review"}),
                            ("vpk",{"state":"verified","title_id":"DEMO00001"})):
            r={**self.result,field:value}
            self.assertEqual(self.rows(result=r),[])

    def test_missing_native_icon_is_not_a_publication_gate(self):
        result = copy.deepcopy(self.result)
        result["vpk"]["artwork"] = {"icon": None}
        self.assertEqual(len(self.rows(result=result)), 1)
        result["vpk"]["crc_checked"] = False
        self.assertEqual(self.rows(result=result), [])

    def test_recent_release_can_be_registered_for_preservation(self):
        from datetime import date
        self.assertEqual(len(self.rows(entry={**self.entry,"app_draft":{**self.entry["app_draft"],"version_date":date.today().isoformat()}})),1)

    def test_future_fork_and_explicit_repository_exclusions(self):
        for update in ({"lineage_is_fork":True},
                       {"app_draft":{**self.entry["app_draft"],"version_date":"2099-01-01"}}):
            self.assertEqual(self.rows(entry={**self.entry,**update}),[])
        self.policy["excluded_projects"] = ["dev/demo"]
        self.assertEqual(self.rows(), [])

    def test_catalog_selection_does_not_gate_on_content_keywords(self):
        # The catalog links upstream packages; text alone cannot establish rights.
        for text in ("Does not include the original game data.",
                     "This software does NOT contain original game code.",
                     "Includes original commercial game files"):
            with self.subTest(text=text):
                for field in ("description", "long_description", "requirements"):
                    entry = copy.deepcopy(self.entry)
                    result = copy.deepcopy(self.result)
                    if field == "requirements":
                        result["requirements"] = {"state": "detected", "value": text}
                    else:
                        entry["app_draft"][field] = text
                    self.assertEqual(len(self.rows(entry=entry, result=result)), 1)
        # Removing text filtering does not waive binary or identity verification.
        self.assertEqual(self.rows(result={**self.result, "vpk": {"state": "missing"}}), [])

    def test_separate_runtime_data_is_not_a_publication_blocker(self):
        for requirement in ("Requires original game files", "Bring your own BIOS and ROMs", "Requires commercial game data"):
            entry={**self.entry,"app_draft":{**self.entry["app_draft"],"description":requirement}}
            self.assertEqual(len(self.rows(entry=entry)),1)

    def test_local_description_filter(self):
        entry = {**self.entry, "app_draft": {**self.entry["app_draft"], "description": ""}}
        self.assertEqual(self.rows(entry=entry), [])

    def test_feedback_cooldown_and_evidence_invalidation(self):
        from datetime import datetime, timedelta, timezone
        now = datetime(2026, 11, 27, tzinfo=timezone.utc)
        row = self.rows()[0]
        feedback = {}
        auto.defer_candidate(feedback, row, ValueError("Upstream HTTP 404"), now)
        self.assertEqual(feedback[row[0]]["reason"], "upstream_missing")
        self.assertTrue(auto.is_deferred(feedback, row, now + timedelta(days=6)))
        self.assertFalse(auto.is_deferred(feedback, row, now + timedelta(days=7)))
        changed = (row[0], row[1], {**row[2], "vpk": {**row[2]["vpk"], "sha256": "b"*64}})
        self.assertFalse(auto.is_deferred(feedback, changed, now))
        self.assertFalse(auto.is_deferred({}, row, now))

    def test_ready_hint_is_bound_to_current_evidence(self):
        row = self.rows()[0]
        state = {"publication_queue": {"records": {row[0]: {
            "state": "READY_TO_PUBLISH", "fingerprint": auto.fingerprint(row[1]), "sha256": "a"*64}}}}
        self.assertTrue(auto.prepared_priority(row, state))
        state["publication_queue"]["records"][row[0]]["sha256"] = "b"*64
        self.assertFalse(auto.prepared_priority(row, state))
        self.assertFalse(auto.prepared_priority(row, {}))

    def test_v2_requires_current_source_proof(self):
        from datetime import datetime, timedelta, timezone
        now = datetime.now(timezone.utc)
        row = self.rows()[0]
        asset = {"state": "selected", "size": 100, "tag": "v1", "url": "https://github.com/dev/demo/releases/download/v1/demo.vpk", "asset_id": 123}
        proof = {"state": "verified", "checked_at": now.isoformat(), "asset": asset}
        row = (row[0], row[1], {**row[2], "vpk": {**row[2]["vpk"], "tag": "v1", "url": asset["url"], "asset_id": 123}, "publication_preflight": proof})
        state = {"schema_version": 1, "records": {row[0]: {"fingerprint": auto.fingerprint(row[1]), "result": row[2]}},
                 "publication_queue": {"schema_version": 2, "records": {row[0]: {
                     "state": "READY_TO_PUBLISH", "fingerprint": auto.fingerprint(row[1]), "sha256": "a"*64}}}}
        self.assertTrue(auto.source_preflight_ready(row, state, now))
        self.assertEqual(len(auto.eligible_rows({row[0]: row[1]}, state, self.policy, [], self.retired)), 1)
        self.assertFalse(auto.source_preflight_ready(row, state, now + timedelta(hours=25)))
        state["publication_queue"]["records"][row[0]]["state"] = "PROMISING"
        self.assertEqual(auto.eligible_rows({row[0]: row[1]}, state, self.policy, [], self.retired), [])
        self.assertTrue(auto.source_preflight_ready(row, {}, now))

    def test_ready_deferral_diagnostics_do_not_bypass_policy(self):
        entry = self.entry
        key = entry["key"]
        state = {"schema_version": 1, "records": {key: {"fingerprint": auto.fingerprint(entry),
                 "result": {**self.result, "category": {"state": "missing"}}}},
                 "publication_queue": {"schema_version": 2, "records": {key: {
                     "state": "READY_TO_PUBLISH", "fingerprint": auto.fingerprint(entry), "sha256": "a"*64}}}}
        diagnostics, details = {}, {}
        rows = auto.eligible_rows({key: entry}, state, self.policy, [], self.retired,
                                  diagnostics, ready_deferrals=details)
        self.assertEqual(rows, [])
        self.assertEqual(details, {key: "category review"})
        self.assertEqual(diagnostics, {"category review": 1})

    def test_license_at_exact_tag(self):
        def api(repo,path):
            self.assertEqual(path,"license?ref=v1")
            return {"license":{"spdx_id":"MIT"},"path":"LICENSE"}
        def raw(url,limit):
            self.assertEqual(url,"https://raw.githubusercontent.com/dev/demo/v1/LICENSE")
            return NOTICE.encode()
        self.assertEqual(auto.mit_notice("dev/demo","v1",api,raw),NOTICE)
        with self.assertRaises(ValueError):
            auto.mit_notice("dev/demo","v1",lambda *a:{"license":{"spdx_id":"NOASSERTION"}},raw)
        with self.assertRaises(ValueError):
            auto.mit_notice("dev/demo","v1",api,lambda *a:(NOTICE+"\nNon-commercial only").encode())

    def test_create_verified_owner_profile_and_reuse(self):
        meta={"fork":False,"owner":{"login":"dev","id":123,"type":"User"}}
        profile={"id":123,"login":"dev","type":"User","html_url":"https://github.com/dev","name":"Dev"}
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            (root/"authors").mkdir()
            reader=lambda *a,**k:json.dumps(profile).encode()
            ids,author=auto.owner_author(root,self.entry,self.result,meta,reader,self.retired,NOTICE)
            self.assertEqual(ids,["dev"])
            self.assertEqual(author["id"],"dev")
            (root/"authors/dev.json").write_text(json.dumps(author))
            self.assertEqual(auto.owner_author(root,self.entry,self.result,meta,reader,self.retired,NOTICE),(["dev"],None))
            self.assertEqual(auto.owner_author(root,self.entry,self.result,meta,reader,self.retired,None),(["dev"],None))
            with self.assertRaises(ValueError):
                auto.owner_author(root,{**self.entry,"author_profile":"https://github.com/other"},self.result,meta,reader,self.retired)

    def test_prefer_verified_account_profile_without_merging_credits(self):
        meta = {"fork": False, "owner": {"login": "dev", "id": 123, "type": "User"}}
        profile = {"id": 123, "login": "dev", "type": "User", "html_url": "https://github.com/dev"}
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root/"authors").mkdir()
            for aid, name in (("dev", "Dev"), ("collaborator", "Collaborator")):
                (root/"authors"/(aid+".json")).write_text(json.dumps(
                    {"id": aid, "name": name, "links": [{"url": profile["html_url"]}]}))
            reader = lambda *a, **k: json.dumps(profile).encode()
            self.assertEqual(auto.owner_author(root,self.entry,self.result,meta,reader,self.retired),(["dev"],None))
            (root/"authors/dev.json").unlink()
            (root/"authors/another.json").write_text(json.dumps(
                {"id":"another","name":"Another","links":[{"url":profile["html_url"]}]}))
            with self.assertRaises(ValueError):
                auto.owner_author(root,self.entry,self.result,meta,reader,self.retired)

if __name__=="__main__":
    unittest.main()
