import unittest
from pathlib import Path
from unittest.mock import Mock, patch
from scripts import archive_daggerfall_multilingual as d
from scripts.archive_backup_batch import Deferred


class DaggerfallMultilingualTests(unittest.TestCase):
    def fixture(self):
        return {"id": d.APP, "v": d.VERSION, "ic": d.ICON, "ss": list(d.SHOTS),
                "l": [{"t": "Game Files", "u": "https://archive.org/download/example/data.zip",
                       "xp": "ux0:data/", "ips": ["example"], "rec": True},
                      *[{"t": "Download", "n": name, "u": url, "sz": 123}
                        for url, name in d.VPKS.items()],
                      {"t": "Repository", "u": "https://github.com/" + d.REPO}]}

    def test_exact_seven_variants_and_six_images(self):
        self.assertEqual(len(d.VPKS), 7)
        self.assertEqual(len(d.ART), 6)
        raw = self.fixture()
        destinations = {url: "archive:" + str(i) for i, url in enumerate([*d.VPKS, *d.ART])}
        updated = d.rewrite(raw, destinations)
        self.assertEqual(updated["l"][0], raw["l"][0])
        self.assertEqual(updated["l"][-1], raw["l"][-1])
        self.assertEqual(updated["l"][1:8], [{**link, "u": destinations[link["u"]]}
                                            for link in raw["l"][1:8]])
        self.assertEqual(updated["ic"], destinations[d.ICON])
        self.assertEqual(updated["ss"], [destinations[u] for u in d.SHOTS])
        self.assertEqual(raw["ic"], d.ICON)

    def test_missing_or_duplicate_variant_refused(self):
        raw = self.fixture()
        destinations = {url: "archived" for url in [*d.VPKS, *d.ART]}
        raw["l"].pop(1)
        with self.assertRaises(Deferred):
            d.rewrite(raw, destinations)
        raw = self.fixture()
        raw["l"].append(dict(raw["l"][1]))
        with self.assertRaises(Deferred):
            d.rewrite(raw, destinations)


    def test_imgur_rate_limit_does_not_block_seven_vpks(self):
        job = {"files": {}}
        exc = Deferred("WAITING_SOURCE", "Media returned HTTP 429")
        exc.retry_after = "3600"
        attempt = Mock(side_effect=lambda source: exc if source in d.SHOTS else None)
        checkpoint = Mock()
        d.run_assets(job, attempt, checkpoint, now=lambda: 1000, clock=lambda: 0)
        self.assertEqual([call.args[0] for call in attempt.call_args_list],
                         [d.ICON, d.SHOTS[0], *d.VPKS])
        self.assertEqual(job["imgur_not_before"], 4600)
        checkpoint.assert_called_once()

    def test_persisted_cooldown_skips_only_unattempted_imgur(self):
        job = {"files": {d.SHOTS[2]: {"verified": False}}, "imgur_not_before": 5000}
        attempt = Mock(return_value=None)
        checkpoint = Mock()
        d.run_assets(job, attempt, checkpoint, now=lambda: 2000, clock=lambda: 0)
        self.assertEqual([call.args[0] for call in attempt.call_args_list],
                         [d.ICON, d.SHOTS[2], *d.VPKS])
        checkpoint.assert_not_called()
        attempt.reset_mock()
        d.run_assets(job, attempt, checkpoint, now=lambda: 5000, clock=lambda: 0)
        self.assertEqual([call.args[0] for call in attempt.call_args_list],
                         [*d.ART, *d.VPKS])

    def test_retry_after_date_and_default(self):
        exc = Deferred("WAITING_SOURCE", "Media returned HTTP 429")
        self.assertEqual(d.rate_limit_deadline(exc, 1000), 2800)
        exc.retry_after = "Thu, 01 Jan 1970 02:00:00 GMT"
        self.assertEqual(d.rate_limit_deadline(exc, 1000), 7200)
        exc.retry_after = "invalid"
        self.assertEqual(d.rate_limit_deadline(exc, 1000), 2800)

    def test_pending_asset_verification_never_reuploads(self):
        source = next(iter(d.VPKS))
        job = {"files": {source: {"filename": d.VPKS[source],
                "info": {"size": 42, "md5": "a" * 32, "sha256": "b" * 64},
                "verified": False}}}
        exc = Deferred("VERIFYING", "Checkpointed file not visible")
        with patch.object(d, "owned_metadata", return_value={}), \
                patch.object(d.initial, "verify_remote", side_effect=exc), \
                patch.object(d.initial, "put_file") as put, \
                patch.object(d, "stage") as stage, \
                patch.object(d, "persist") as persist:
            result = d.process_asset(Path("."), Path("unused"), {}, {}, "item", {},
                                     job, ("a", "b", "owner"), {}, source)
        self.assertIs(result, exc)
        self.assertFalse(job["files"][source]["verified"])
        stage.assert_not_called()
        put.assert_not_called()
        persist.assert_not_called()

    def test_unsafe_errors_still_stop_all_transfers(self):
        for status in ("PENDING_MANUAL", "UPLOAD_RESULT_UNCERTAIN", "CATALOG_PUSH_BLOCKED"):
            attempt = Mock(side_effect=Deferred(status, "hard stop"))
            with self.assertRaises(Deferred) as raised:
                d.run_assets({"files": {}}, attempt, Mock(), clock=lambda: 0)
            self.assertEqual(raised.exception.status, status)
            attempt.assert_called_once_with(d.ICON)


    def test_reviewed_copy_can_be_used_during_imgur_cooldown(self):
        job = {"files": {}, "imgur_not_before": 5000}
        attempt = Mock(return_value=None)
        d.run_assets(job, attempt, Mock(), now=lambda: 2000, clock=lambda: 0,
                     has_alternative=lambda source: source == d.SHOTS[1])
        self.assertEqual([call.args[0] for call in attempt.call_args_list],
                         [d.ICON, d.SHOTS[1], *d.VPKS])


if __name__ == "__main__":
    unittest.main()
