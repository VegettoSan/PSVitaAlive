#!/usr/bin/env python3
"""Emit reviewed, binding-specific SQL for the canonical homebrew catalog. No network or writes."""
import argparse
import json
from pathlib import Path
import re
from community.scripts.sync_catalog import identities, revision_for, unique_object

REPO = Path(__file__).resolve().parents[2]


def quote(value):
    return "'" + value.replace("'", "''") + "'"


def seed_statements(refs):
    revision = revision_for(refs)
    if not all(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", ident) for ident in refs):
        raise ValueError("catalog contains an unsupported API app ID")
    # Missing or false marker cannot insert app/stats rows into a shared binding.
    guard = "EXISTS(SELECT 1 FROM accounts_scope WHERE singleton=1 AND purpose='production-accounts-v1')"
    for ident, tid in refs.items():
        fields = ",".join(quote(s) for s in (ident, tid, revision))
        yield (
            f"INSERT INTO apps(id,title_id,catalog_revision,active) SELECT {fields},1 WHERE {guard}"
            " ON CONFLICT(id) DO UPDATE SET active=1,catalog_revision=excluded.catalog_revision"
            " WHERE apps.title_id=excluded.title_id COLLATE NOCASE;"
        )
    yield (
        "INSERT INTO app_stats(app_id) SELECT id FROM apps WHERE active=1"
        f" AND {guard} ON CONFLICT(app_id) DO NOTHING;"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", type=Path, default=REPO / "catalog.json")
    args = parser.parse_args()
    raw = json.loads(args.catalog.read_text(encoding="utf-8"), object_pairs_hook=unique_object)
    refs = identities(raw)
    print(f"-- PSVitaAlive Accounts identities: {len(refs)}; revision {revision_for(refs)}.")
    print("\n".join(seed_statements(refs)))


if __name__ == "__main__":
    main()
