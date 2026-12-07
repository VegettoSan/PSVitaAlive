"""Synchronize the official catalog via a single-purpose D1-bound Worker."""
import argparse
import base64
import datetime
import json
import hashlib
import hmac
import re
import time
import os
import urllib.error
import urllib.parse
import urllib.request

from community.production.sync_accounts_catalog import ROOT, catalog
from community.scripts.sync_catalog import revision_for

AUDIENCE = "urn:psvitaalive:catalog-sync"
SYNC_URL = "https://psvitaalive-catalog-sync.juanpinzon500.workers.dev/sync"


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def fetch_json(url, bearer, payload=None, step="request", scoped_headers=None):
    data = None if payload is None else (payload if isinstance(payload, bytes) else json.dumps(payload, separators=(",", ":")).encode())
    headers = {"Accept": "application/json", "User-Agent": "PSVitaAlive-catalog-sync"}
    if bearer is not None:
        headers["Authorization"] = "Bearer " + bearer
    if scoped_headers:
        headers.update(scoped_headers)
    if data is not None:
        headers["Content-Type"] = "application/json"
    request = urllib.request.Request(url, data=data, headers=headers)
    try:
        with urllib.request.build_opener(NoRedirect).open(request, timeout=45) as response:
            if response.status != 200:
                raise RuntimeError(f"{step} failed (HTTP {response.status})")
            body = response.read(8193)
    except urllib.error.HTTPError as error:
        # The credential and all response bodies must stay out of Actions logs.
        reason = ""
        if url == SYNC_URL:
            try:
                code = json.loads(error.read(2048)).get("error")
                if code in {"issuer_keys_unavailable", "signature_verification_unavailable",
                            "unknown_signing_key", "invalid_token_signature", "invalid_token_claims",
                            "invalid_scoped_signature", "invalid_catalog", "invalid_database_scope", "database_scan_limit",
                            "catalog_change_limit", "catalog_sync_failed"}:
                    reason = f": {code}"
            except (ValueError, AttributeError):
                pass
        raise RuntimeError(f"{step} failed (HTTP {error.code}){reason}") from None
    except urllib.error.URLError:
        raise RuntimeError(f"{step} could not reach its service") from None
    if len(body) > 8192:
        raise ValueError(f"{step} returned too much data")
    return json.loads(body)


def get_identity():
    url = urllib.parse.urlsplit(os.environ["ACTIONS_ID_TOKEN_REQUEST_URL"])
    if (url.scheme != "https" or not url.hostname or url.username or url.password or url.port
            or (url.hostname != "actions.githubusercontent.com" and
                not url.hostname.endswith(".actions.githubusercontent.com"))):
        raise ValueError("Unexpected GitHub OIDC host")
    query = urllib.parse.parse_qsl(url.query)
    query = [(key, value) for key, value in query if key != "audience"]
    query.append(("audience", AUDIENCE))
    request_url = urllib.parse.urlunsplit(url._replace(query=urllib.parse.urlencode(query)))
    token = fetch_json(request_url, os.environ["ACTIONS_ID_TOKEN_REQUEST_TOKEN"], step="GitHub OIDC").get("value")
    if not isinstance(token, str) or len(token) > 12000 or token.count(".") != 2:
        raise ValueError("Invalid GitHub OIDC response")
    return token


def invoke(rows, revision, apply):
    payload = {"rows": rows, "revision": revision, "apply": apply}
    signing_key = os.environ.get("PSVA_CATALOG_SYNC_SIGNING_KEY", "")
    token = None
    signed = None
    if signing_key:
        if not re.fullmatch(r"[0-9a-f]{64}", signing_key):
            raise ValueError("Invalid dedicated sync key")
        payload = json.dumps(payload, separators=(",", ":")).encode()
        stamp = str(int(time.time()))
        prefix = ("psvitaalive-accounts-catalog-sync-v1\n" + stamp + "\n").encode()
        signature = hmac.new(bytes.fromhex(signing_key), prefix + payload, hashlib.sha256).hexdigest()
        signed = {"X-PSVA-Sync-Signature": signature, "X-PSVA-Sync-Time": stamp}
    else:
        token = get_identity()
    try:
        if signed:
            result = fetch_json(SYNC_URL, token, payload, "Accounts catalog sync", signed)
        else:
            result = fetch_json(SYNC_URL, token, payload, "Accounts catalog sync")
    except RuntimeError as exc:
        if token and "(HTTP 401)" in str(exc):
            # Only public repository metadata and boolean clock checks; never print the JWT,
            # signature, IDs of actors, or any other Authorization material.
            def decode_meta(segment):
                return json.loads(base64.urlsafe_b64decode(segment + "=" * (-len(segment) % 4)))
            header, claims, _ = token.split(".")
            h, c = decode_meta(header), decode_meta(claims)
            now = datetime.datetime.now(datetime.timezone.utc).timestamp()
            short = ("iss", "aud", "repository", "repository_id", "ref", "workflow_ref", "event_name")
            print("OIDC metadata:", {k: c.get(k) for k in short}, "algorithm:", h.get("alg"),
                  "clock checks:", {k: (round(c[k] - now) if type(c.get(k)) is int else None)
                                    for k in ("iat", "nbf", "exp")}, flush=True)
        raise
    if not isinstance(result, dict) or result.get("ok") is not True:
        raise RuntimeError("Accounts catalog sync did not verify")
    for field in ("new_apps", "missing_stats", "skipped"):
        if type(result.get(field)) is not int or result[field] < 0:
            raise ValueError("Invalid catalog sync counts")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    refs = catalog(ROOT)
    rows = sorted(refs.items())
    # The Worker hashes a JSON object in ASCII ID order. Use the same order
    # for the checksum regardless of the order of the separate catalog feeds.
    revision = revision_for(dict(rows))
    result = invoke(rows, revision, False)
    print(f"Validated {len(rows)} identities. Missing apps: {result['new_apps']}; missing stats: "
          f"{result['missing_stats']}; conflicts/inactive left untouched: {result['skipped']}.")
    if not args.verify_only and (result["new_apps"] or result["missing_stats"]):
        # D1 Time Travel can recover a precise UTC timestamp. Record it before
        # the separately authenticated and still additive-only apply call.
        print("Pre-write recovery time (UTC):", datetime.datetime.now(datetime.timezone.utc).isoformat(), flush=True)
        applied = invoke(rows, revision, True)
        if applied.get("applied") is not True and (applied["new_apps"] or applied["missing_stats"]):
            raise RuntimeError("Additive catalog writes were not confirmed")
        print(f"Verified catalog additions: {applied['new_apps']} apps, {applied['missing_stats']} stats entries.")
    else:
        print("No changes made.")


if __name__ == "__main__":
    main()
