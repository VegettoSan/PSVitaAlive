#!/usr/bin/env python3
"""Prepare additive production Accounts SQL for official games, no networking."""
import argparse
import json
import re
from pathlib import Path
from community.production.seed_catalog import quote
from community.scripts.sync_catalog import revision_for, unique_object

PLATFORMS = ("psvita", "psp", "ps1")
ID = re.compile(r"[a-zA-Z0-9][a-zA-Z0-9._-]{0,127}", re.ASCII)
TID = re.compile(r"[A-Z0-9]{9}", re.ASCII)
GUARD = "EXISTS(SELECT 1 FROM accounts_scope WHERE singleton=1 AND purpose='production-accounts-v1')"


def refs_for(root):
    homebrew = json.loads((root / "catalog.json").read_text(encoding="utf-8"), object_pairs_hook=unique_object)
    reserved = tuple(platform + "." for platform in PLATFORMS)
    if any(row["id"].lower().startswith(reserved) for row in homebrew):
        raise ValueError("Homebrew conflicts with a reserved platform namespace")
    refs = {}
    for platform in PLATFORMS:
        rows = json.loads((root / f"catalog_{platform}_games.json").read_text(encoding="utf-8"), object_pairs_hook=unique_object)
        if not isinstance(rows, list) or not rows:
            raise ValueError(f"empty or invalid {platform} catalog")
        for row in rows:
            slug, variants = row.get("id"), row.get("tids")
            if not isinstance(slug, str) or not ID.fullmatch(slug) or not isinstance(variants, dict) or not variants:
                raise ValueError(f"invalid {platform} entry")
            if not all(isinstance(tid, str) and TID.fullmatch(tid) for tid in variants.values()):
                raise ValueError(f"invalid {platform} title variants")
            key = f"{platform}.{slug}"
            if not ID.fullmatch(key) or key in refs:
                raise ValueError(f"duplicate or invalid scoped ID: {key}")
            # The regional codes are not globally unique. Preserve the existing
            # NOT NULL/UNIQUE title_id using an internal marker, not a real code.
            refs[key] = f"catalog:{key}"
    return dict(sorted(refs.items()))


def batches(refs, size=120):
    entries = list(refs.items())
    revision = revision_for(refs)
    for start in range(0, len(entries), size):
        group = entries[start:start + size]
        rows = ",\n".join(f"({quote(key)},{quote(identity)})" for key, identity in group)
        ids = ",".join(quote(key) for key, _ in group)
        yield (
            f"WITH catalog(id, title_id) AS (VALUES\n{rows})\n"
            "INSERT INTO apps(id,title_id,catalog_revision,active) "
            f"SELECT id,title_id,{quote(revision)},1 FROM catalog WHERE {GUARD} "
            "ON CONFLICT(id) DO NOTHING;\n"
            f"INSERT INTO app_stats(app_id) SELECT id FROM apps WHERE {GUARD} "
            f"AND active=1 AND title_id='catalog:'||id AND id IN ({ids}) "
            "ON CONFLICT(app_id) DO NOTHING;\n"
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--out-dir", type=Path, help="Write one SQL file per bounded batch; otherwise print SQL to stdout")
    options = parser.parse_args()
    refs = refs_for(options.repo)
    if options.out_dir is None:
        print(f"-- {len(refs)} official game identities, revision {revision_for(refs)}")
    else:
        options.out_dir.mkdir(parents=True, exist_ok=True)
    for i, sql in enumerate(batches(refs), 1):
        if options.out_dir:
            (options.out_dir / f"{i:03}.sql").write_text(sql, encoding="utf-8")
        else:
            print(sql, end="")


if __name__ == "__main__":
    main()
