#!/usr/bin/env python3
"""Add missing official catalog identities to production Accounts; never mutate existing rows."""
import argparse
import json
import os
from pathlib import Path

from community.production.seed_game_catalogs import GUARD, ID, refs_for
from community.scripts.sync_catalog import D1, identities, revision_for, unique_object

DB_NAME = "psvitaalive-accounts"
DATABASE_ID = "908af517-0abd-4213-85e2-fad67bdbc037"
PAGE = 500
CHUNK = 25
MAX_CHANGES = 300
ROOT = Path(__file__).resolve().parents[2]


def catalog(root):
    official = json.loads((root / "catalog.json").read_text(encoding="utf-8"), object_pairs_hook=unique_object)
    homebrew = identities(official)
    if any(not ID.fullmatch(ident) for ident in homebrew):
        raise ValueError("Homebrew contains an unsupported API ID")
    games = refs_for(root)
    combined = {**homebrew, **games}
    if len(combined) != len(homebrew) + len(games) or len({x.upper() for x in combined.values()}) != len(combined):
        raise ValueError("Ambiguous identity in the supplied catalogs")
    return combined


def changes(refs, existing):
    by_title = {row["title_id"].upper(): row["id"] for row in existing.values()}
    new, stats, skipped = [], [], []
    for ident, title in sorted(refs.items()):
        row = existing.get(ident)
        if row and (row["title_id"].upper() != title.upper() or row["active"] != 1):
            # Never remap or automatically reactivate an explicitly inactive app.
            skipped.append(ident)
        elif row:
            if not row["has_stats"]:
                stats.append(ident)
        elif title.upper() in by_title:
            skipped.append(ident)
        else:
            new.append(ident)
            stats.append(ident)
    return new, stats, skipped


def groups(ids):
    for i in range(0, len(ids), CHUNK):
        yield ids[i:i + CHUNK]


def statements(refs, new, stats):
    revision = revision_for(refs)
    for group in groups(new):
        values = ",".join("(?,?)" for _ in group)
        yield (
            f"WITH candidates(id,title_id) AS (VALUES {values}) "
            "INSERT INTO apps(id,title_id,catalog_revision,active) "
            f"SELECT id,title_id,?,1 FROM candidates WHERE {GUARD} ON CONFLICT DO NOTHING",
            [value for key in group for value in (key, refs[key])] + [revision]
        )
    for group in groups(stats):
        values = ",".join("(?,?)" for _ in group)
        yield (
            f"WITH candidates(id,title_id) AS (VALUES {values}) "
            "INSERT INTO app_stats(app_id) "
            "SELECT a.id FROM candidates c JOIN apps a ON a.id=c.id AND a.title_id=c.title_id COLLATE NOCASE "
            f"WHERE a.active=1 AND {GUARD} ON CONFLICT(app_id) DO NOTHING",
            [value for key in group for value in (key, refs[key])]
        )


def paging(db):
    cursor = ""
    while True:
        rows = db.query(
            "SELECT a.id,a.title_id,a.active,s.app_id IS NOT NULL AS has_stats "
            "FROM apps a LEFT JOIN app_stats s ON s.app_id=a.id WHERE a.id>? ORDER BY a.id LIMIT ?",
            (cursor, PAGE)
        )
        yield from rows
        if len(rows) < PAGE:
            return
        cursor = rows[-1]["id"]


class Accounts(D1):
    def preflight(self):
        if os.environ.get("CLOUDFLARE_D1_DATABASE_ID") != DATABASE_ID:
            raise ValueError("refusing to synchronize an unapproved D1 database")
        meta = self.request()
        if meta.get("name") != DB_NAME or meta.get("uuid") != DATABASE_ID:
            raise ValueError("D1 metadata does not identify the production Accounts database")
        marker = self.query("SELECT purpose FROM accounts_scope WHERE singleton=1")
        if marker != [{"purpose": "production-accounts-v1"}]:
            raise ValueError("production Accounts scope marker missing")


def synchronize(db, refs, apply=False):
    db.preflight()
    before = {row["id"]: row for row in paging(db)}
    new, stats, skipped = changes(refs, before)
    print(f"Catalog identities: {len(refs)}; new: {len(new)}; missing stats: {len(stats)}; review only: {len(skipped)}")
    if skipped:
        print("Unchanged conflicts or inactive IDs: " + ", ".join(skipped))
    if len(stats) > MAX_CHANGES:
        raise ValueError("too many missing identities or counters; review the catalog before applying")
    if not apply or not stats:
        return len(stats)
    for sql, args in statements(refs, new, stats):
        db.query(sql, args)
    # The initial scan validates global identity conflicts. After the additive
    # writes, re-read only the IDs we planned to add/repair, with the same checks.
    after = {}
    for group in groups(stats):
        slots = ",".join("?" for _ in group)
        rows = db.query(
            "SELECT a.id,a.title_id,a.active,s.app_id IS NOT NULL AS has_stats "
            f"FROM apps a LEFT JOIN app_stats s ON s.app_id=a.id WHERE a.id IN ({slots})",
            group,
        )
        after.update({row["id"]: row for row in rows})
    remaining = [i for i in stats if i not in after or not after[i]["has_stats"] or
                 after[i]["active"] != 1 or after[i]["title_id"].upper() != refs[i].upper()]
    if remaining:
        raise RuntimeError("Accounts synchronization could not verify: " + ", ".join(remaining))
    print(f"Verified {len(stats)} new or repaired Accounts entries.")
    if new:
        print("Activated: " + ", ".join(new))
    return len(stats)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    mode = cli.add_mutually_exclusive_group(required=True)
    mode.add_argument("--validate", action="store_true")
    mode.add_argument("--preview", action="store_true")
    mode.add_argument("--apply", action="store_true")
    args = cli.parse_args()
    refs = catalog(ROOT)
    if args.validate:
        print(f"Validated {len(refs)} official catalog identities.")
    else:
        count = synchronize(Accounts(), refs, args.apply)
        if output := os.environ.get("GITHUB_OUTPUT"):
            with open(output, "a", encoding="utf-8") as handle:
                handle.write(f"needs_write={'true' if count else 'false'}\n")


if __name__ == "__main__":
    main()
