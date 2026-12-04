#!/usr/bin/env python3
"""Synchronize only official Homebrew identities into D1; dry run by default."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys
from urllib.request import Request, urlopen, HTTPRedirectHandler, build_opener
from urllib.error import HTTPError, URLError

ROOT = Path(__file__).resolve().parents[2]
DB_NAME = "psvitaalive-community-dev"
CHUNK = 25  # 3 bound values per identity, below D1's 100-param limit.
EXPECTED_TABLES = {"apps", "app_stats", "users", "sessions", "comments",
                   "ratings", "download_events", "reports", "moderation_logs"}

def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON object key")
        result[key] = value
    return result

def identities(raw):
    if not isinstance(raw, list) or not raw:
        raise ValueError("catalog must be a nonempty array")
    refs, tids = {}, set()
    for row in raw:
        if not isinstance(row, dict):
            raise ValueError("invalid catalog entry")
        ident, tid = row.get("id"), row.get("tid", row.get("title_id"))
        if "tid" in row and "title_id" in row and row["tid"] != row["title_id"]:
            raise ValueError("conflicting Title ID aliases")
        if (not isinstance(ident, str) or not 1 <= len(ident) <= 128 or
                ident != ident.strip() or any(ord(c) < 32 or ord(c) == 127 for c in ident)):
            raise ValueError("invalid app ID")
        if (not isinstance(tid, str) or not tid.strip() or
                not tid.isascii() or any(ord(c) < 32 or ord(c) == 127 for c in tid)):
            raise ValueError("invalid Title ID")
        # Legacy official Title IDs can contain spaces. Preserve exact source;
        # compare ASCII case-insensitively as D1 COLLATE NOCASE does.
        if ident in refs or tid.upper() in tids:
            raise ValueError("duplicate app ID or Title ID")
        refs[ident] = tid
        tids.add(tid.upper())
    return dict(sorted(refs.items()))

def revision_for(refs):
    return hashlib.sha256(json.dumps(refs, ensure_ascii=False, separators=(",", ":")).encode()).hexdigest()

def plan(refs, existing):
    old = {r["id"]: r for r in existing}
    by_tid = {r["title_id"].upper(): r["id"] for r in existing}
    for ident, tid in refs.items():
        if ident in old and old[ident]["title_id"].upper() != tid.upper():
            raise ValueError(f"Title ID changed for {ident}; explicit identity review required")
        if tid.upper() in by_tid and by_tid[tid.upper()] != ident:
            raise ValueError(f"Title ID collision for {ident}; explicit identity review required")
    new = [i for i in refs if i not in old]
    reactivate = [i for i in refs if i in old and old[i]["active"] == 0]
    absent = sorted(i for i, r in old.items() if r["active"] == 1 and i not in refs)
    return new, reactivate, absent

def chunks(items):
    for i in range(0, len(items), CHUNK):
        yield items[i:i + CHUNK]

def statements(refs, ids, revision):
    for group in chunks(ids):
        values = ",".join(["(?,?,?,1)"] * len(group))
        params = [v for i in group for v in (i, refs[i], revision)]
        # Never replace identity, delete history, or reset an aggregate.
        yield ("INSERT INTO apps(id,title_id,catalog_revision,active) VALUES " + values +
               " ON CONFLICT(id) DO UPDATE SET active=1,catalog_revision=excluded.catalog_revision,"
               " synced_at=unixepoch() WHERE apps.title_id=excluded.title_id COLLATE NOCASE AND apps.active=0", params)
    yield ("INSERT INTO app_stats(app_id) SELECT id FROM apps WHERE active=1 AND NOT EXISTS "
           "(SELECT 1 FROM app_stats WHERE app_stats.app_id=apps.id)", [])

class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None

class D1:
    def __init__(self):
        account = os.environ.get("CLOUDFLARE_ACCOUNT_ID", "")
        database = os.environ.get("CLOUDFLARE_D1_DATABASE_ID", "")
        self.token = os.environ.get("CLOUDFLARE_API_TOKEN", "")
        if (not re.fullmatch(r"[0-9a-fA-F]{32}", account) or not
                re.fullmatch(r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}", database)
                or not self.token):
            raise ValueError("missing or invalid D1 credentials in environment")
        self.url = f"https://api.cloudflare.com/client/v4/accounts/{account}/d1/database/{database}"
        self.opener = build_opener(NoRedirect())
    def request(self, suffix="", payload=None):
        data = None if payload is None else json.dumps(payload).encode()
        req = Request(self.url + suffix, data=data, headers={
            "Authorization": "Bearer " + self.token, "Content-Type": "application/json"})
        try:
            with self.opener.open(req, timeout=45) as response:
                result = json.load(response)
        except HTTPError as e:
            raise RuntimeError(f"Cloudflare HTTP {e.code}; inspect credentials, limits and target database") from None
        except (URLError, TimeoutError, OSError, ValueError):
            raise RuntimeError("Cloudflare request failed; no automatic write retry; rerun after review") from None
        if result.get("success") is not True:
            raise RuntimeError("Cloudflare API rejected request")
        return result["result"]
    def query(self, sql, params=()):
        result = self.request("/query", {"sql": sql, "params": list(params)})
        if len(result) != 1 or result[0].get("success") is not True:
            raise RuntimeError("D1 query failed")
        return result[0].get("results", [])
    def preflight(self):
        if self.request().get("name") != DB_NAME:
            raise ValueError("target is not the approved development database")
        tables = {r["name"] for r in self.query("SELECT name FROM sqlite_master WHERE type='table'")}
        if not EXPECTED_TABLES <= tables:
            raise ValueError("required schema not installed")
        columns = {r["name"] for r in self.query("PRAGMA table_info(comments)")}
        if "parent_comment_id" not in columns:
            raise ValueError("comment replies migration missing")
        triggers = {r["name"] for r in self.query("SELECT name FROM sqlite_master WHERE type='trigger'")}
        if not {"comments_reply_root_insert", "comments_identity_immutable"} <= triggers:
            raise ValueError("comment protection triggers missing")
        if self.query("PRAGMA foreign_key_check"):
            raise ValueError("foreign key check failed")
    def existing(self):
        return self.query("SELECT id,title_id,active FROM apps ORDER BY id")

def sync(db, refs, apply=False):
    db.preflight()
    new, reactivate, absent = plan(refs, db.existing())
    print(f"New: {len(new)}; reactivate: {len(reactivate)}; absent (review only): {len(absent)}")
    if absent:
        print("Absent IDs (not changed): " + ", ".join(json.dumps(i, ensure_ascii=True) for i in absent))
    if not apply:
        return
    for sql, params in statements(refs, new + reactivate, revision_for(refs)):
        db.query(sql, params)
    after = {r["id"]: r for r in db.existing()}
    if any(i not in after or after[i]["title_id"].upper() != tid.upper() or after[i]["active"] != 1
           for i, tid in refs.items()):
        raise RuntimeError("post-sync identity verification failed")
    missing_stats = db.query("SELECT count(*) AS total FROM apps WHERE active=1 AND NOT EXISTS "
                             "(SELECT 1 FROM app_stats WHERE app_stats.app_id=apps.id)")
    if missing_stats[0]["total"] or db.query("PRAGMA foreign_key_check"):
        raise RuntimeError("post-sync integrity check failed")
    print(f"Verified {len(refs)} catalog identities; all active references have stats.")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", type=Path, default=ROOT / "catalog.json")
    parser.add_argument("--remote-preview", action="store_true")
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    refs = identities(json.loads(args.catalog.read_text(encoding="utf-8"), object_pairs_hook=unique_object))
    print(f"Valid Homebrew identities: {len(refs)}; identity revision: {revision_for(refs)}")
    legacy = {i: t for i, t in refs.items() if " " in t}
    if legacy:
        print("Legacy Title IDs containing spaces, preserved verbatim: " + json.dumps(legacy, ensure_ascii=True))
    if args.apply or args.remote_preview:
        sync(D1(), refs, apply=args.apply)
    else:
        print("Local preview only: no Cloudflare credentials or writes.")

if __name__ == "__main__":
    try:
        main()
    except (ValueError, RuntimeError, OSError, KeyError, TypeError) as e:
        # JSON-escape all messages: never emit raw catalog-derived workflow commands.
        print("Community sync failed: " + json.dumps(str(e), ensure_ascii=True), file=sys.stderr)
        sys.exit(1)
