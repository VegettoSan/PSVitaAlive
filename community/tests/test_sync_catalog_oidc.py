import hashlib
import os
import unittest
import urllib.parse
from unittest.mock import patch

from community.production import sync_catalog_oidc as sync


class OidcSyncTests(unittest.TestCase):
    def test_short_lived_token_audience_and_fixed_destination(self):
        identity_url = "https://pipelines.actions.githubusercontent.com/id?api-version=2&audience=ignored"
        with patch.dict(os.environ, {"ACTIONS_ID_TOKEN_REQUEST_URL": identity_url,
                                    "ACTIONS_ID_TOKEN_REQUEST_TOKEN": "request-token"}, clear=True), \
                patch.object(sync, "fetch_json", side_effect=[{"value": "header.claims.signature"},
                   {"ok": True, "new_apps": 1, "missing_stats": 1, "skipped": 0}]) as call:
            sync.invoke([("homebrew-test", "TESTR0001")], "fixture-revision", False)
        oidc, worker = call.call_args_list
        aud = urllib.parse.parse_qs(urllib.parse.urlsplit(oidc.args[0]).query)["audience"]
        self.assertEqual(aud, [sync.AUDIENCE])
        self.assertEqual(worker.args[0], sync.SYNC_URL)
        self.assertEqual(worker.args[1], "header.claims.signature")
        self.assertFalse(worker.args[2]["apply"])

    def test_no_auth_token_to_an_untrusted_host(self):
        with patch.dict(os.environ, {"ACTIONS_ID_TOKEN_REQUEST_URL":
                    "https://actions.githubusercontent.com.example.test/id",
                    "ACTIONS_ID_TOKEN_REQUEST_TOKEN": "request-token"}, clear=True), \
                patch.object(sync, "fetch_json") as remote:
            with self.assertRaises(ValueError):
                sync.get_identity()
            remote.assert_not_called()

    def test_does_not_follow_redirects_with_credentials(self):
        self.assertIsNone(sync.NoRedirect().redirect_request())

    def test_cli_revision_matches_worker_order_across_catalog_feeds(self):
        refs = {"z-homebrew": "ZZZZ00001", "psp.test": "catalog:psp.test", "100": "NUM000100"}
        expected = hashlib.sha256(
            b'{"100":"NUM000100","psp.test":"catalog:psp.test","z-homebrew":"ZZZZ00001"}'
        ).hexdigest()
        with patch("sys.argv", ["sync_catalog_oidc", "--verify-only"]), \
                patch.object(sync, "catalog", return_value=refs), \
                patch.object(sync, "invoke", return_value={"new_apps": 0, "missing_stats": 0, "skipped": 0}) as invoke:
            sync.main()
        invoke.assert_called_once_with(sorted(refs.items()), expected, False)
