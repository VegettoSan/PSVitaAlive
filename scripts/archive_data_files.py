#!/usr/bin/env python3
"""Automatically preserve eligible official Data Files ZIPs in existing owned items.

No item creation, no Game Files, no VPK, no generated catalog edits.
Existing preservation exclusions, official source metadata and verified bytes apply.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import tempfile
import time
import zipfile
from collections import Counter
from pathlib import Path
from urllib.parse import urlparse, unquote

from scripts.archive_backup_batch import (
    ROOT, Deferred, VALID_ID, load_policy, policy_entry, source_matches_approved,
    owned_metadata, existing_file, stream_download, git_publish, public_url, now_utc,
    official_asset_metadata,
)
from scripts.archive_backup_batch_preview import upload_map
from scripts.archive_media_backup import LOG, resolve_target
from scripts.archive_item_creation import put_file, verify_remote
from scripts.catalog_schema_v2 import to_v1

APPROVALS = Path("config/archive_data_files_approved.json")
STATE = Path("data/archive_data_files_jobs.json")
MAX_BYTES = 200 * 1024 * 1024


def read_json(path):
    return json.loads(path.read_text("utf-8"))


def load_approvals(root):
    obj = read_json(root / APPROVALS)
    if obj.get("schema_version") != 1 or not isinstance(obj.get("apps"), dict):
        raise Deferred("PENDING_MANUAL", "Invalid Data Files approval configuration")
    return obj["apps"]


def load_state(root):
    path = root / STATE
    if not path.exists():
        return {"schema_version": 1, "pending": {}, "completed": {}}
    obj = read_json(path)
    if (obj.get("schema_version") != 1 or not isinstance(obj.get("pending"), dict)
            or not isinstance(obj.get("completed"), dict)):
        raise Deferred("PENDING_MANUAL", "Invalid Data Files checkpoint")
    return obj


def write_state(root, state):
    path = root / STATE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(state, ensure_ascii=False, indent=2) + "\n", "utf-8")


def job_key(app_id, url):
    return hashlib.sha256((app_id + "\n" + url).encode()).hexdigest()


def eligible_link(link):
    return isinstance(link, dict) and str(link.get("type", "")).strip().lower() == "data files"


def archive_hosted(url):
    try:
        u = urlparse(url)
        return (u.scheme == "https" and u.netloc.lower() in {"archive.org", "www.archive.org"}
                and u.path.startswith("/download/"))
    except (ValueError, TypeError, AttributeError):
        return False


def official_zip_url(url):
    try:
        u = urlparse(url)
        parts = [unquote(p) for p in u.path.split("/")[1:]]
        return (u.scheme == "https" and u.netloc.lower() == "github.com"
                and not u.query and not u.fragment and len(parts) == 6
                and parts[2:4] == ["releases", "download"]
                and all(p and p not in {".", ".."} and "/" not in p
                        and "\\" not in p and not any(ord(c) < 32 for c in p) for p in parts)
                and parts[-1].lower().endswith(".zip"))
    except (TypeError, ValueError, AttributeError):
        return False


def approval_for(approvals, app_id, source):
    entries = approvals.get(app_id, {})
    record = entries.get(source) if isinstance(entries, dict) else None
    if not isinstance(record, dict):
        return None
    size, digest, evidence = record.get("size"), record.get("sha256"), record.get("redistribution_evidence")
    if (type(size) is not int or not 0 < size <= MAX_BYTES
            or not isinstance(digest, str) or not re.fullmatch(r"[a-f0-9]{64}", digest)
            or not isinstance(evidence, str) or not evidence.strip()):
        return None
    return {"size": size, "sha256": digest, "redistribution_evidence": evidence}


def rewrite_link(raw, source, destination):
    """Preserve name, extraction paths, size, order and all other fields."""
    field = "l" if "l" in raw else "links"
    if not isinstance(raw.get(field), list):
        raise Deferred("PENDING_MANUAL", "Missing canonical links")
    links = [dict(link) for link in raw[field]]
    matches = [link for link in links
               if str(link.get("t", link.get("type", ""))).strip().lower() == "data files"
               and link.get("u", link.get("url")) == source]
    if len(matches) != 1:
        raise Deferred("PENDING_MANUAL", "Data Files link missing or ambiguous")
    link = matches[0]
    link["u" if "u" in link else "url"] = destination
    return {**raw, field: links}


def validate_zip(path):
    # No extraction or execution. Bound the central directory and expanded size.
    try:
        with zipfile.ZipFile(path) as z:
            entries = z.infolist()
            if not entries or len(entries) > 50000:
                raise ValueError()
            if sum(e.file_size for e in entries) > 2 * 1024**3:
                raise ValueError()
            for e in entries:
                name = e.filename.replace("\\", "/")
                if (name.startswith("/") or ":" in name or ".." in name.split("/")
                        or e.flag_bits & 1 or (e.external_attr >> 16) & 0o170000 == 0o120000):
                    raise ValueError()
            if not any(not e.is_dir() for e in entries) or z.testzip() is not None:
                raise ValueError()
    except (OSError, ValueError, RuntimeError, NotImplementedError, zipfile.BadZipFile):
        raise Deferred("SOURCE_REVIEW", "Invalid, unsafe or unsupported Data Files ZIP") from None


def candidate(root, path, app, source, policy, approvals, known, counts):
    app_id = path.stem
    if (app.get("id") != app_id or not VALID_ID.fullmatch(app_id)
            or not app.get("title_id") or counts[str(app["title_id"]).upper()] != 1
            or app.get("status") not in {"Verified", "Legacy", "Archive"}):
        raise Deferred("PENDING_MANUAL", "Canonical identity is ambiguous")
    if policy_entry(policy, app_id).get("enabled") is not True:
        raise Deferred("EXCLUDED", "Existing preservation policy")
    if not official_zip_url(source):
        raise Deferred("SOURCE_REVIEW", "Not an exact official GitHub release ZIP")
    if sum(eligible_link(l) and l.get("url") == source for l in app.get("links", [])) != 1:
        raise Deferred("PENDING_MANUAL", "Ambiguous canonical Data Files link")
    proof = approval_for(approvals, app_id, source)
    entries = approvals.get(app_id, {})
    if not isinstance(entries, dict) or (source in entries and proof is None):
        raise Deferred("SOURCE_REVIEW", "Invalid explicit asset override")
    identifier, _ = resolve_target(app, known)
    if not identifier:
        raise Deferred("ITEM_REVIEW", "No unambiguous managed destination")
    if not source_matches_approved({"app_id": app_id, "source_url": source,
                                    "archive_identifier": identifier}, policy, app):
        raise Deferred("SOURCE_REVIEW", "Asset not from the canonical upstream repository")
    return identifier, proof


def run_one(root, path, raw, source, identifier, proof, state, creds):
    # Identity and existing preservation policy have been checked under the
    # shared publisher lock. Check canonical bytes again immediately before writes.
    if read_json(path) != raw:
        raise Deferred("PENDING_MANUAL", "Canonical app changed")
    key = job_key(path.stem, source)
    pending = state["pending"].get(key)
    completed = state["completed"].get(key)
    saved = pending or completed
    md = owned_metadata(identifier, creds[2])
    with tempfile.TemporaryDirectory(prefix="psva_data_") as tmp:
        folder = Path(tmp)
        if saved:
            size, sha = saved.get("size"), saved.get("sha256")
            if (type(size) is not int or not 0 < size <= MAX_BYTES
                    or not isinstance(sha, str) or not re.fullmatch(r"[a-f0-9]{64}", sha)):
                raise Deferred("PENDING_MANUAL", "Invalid Data Files checkpoint")
            name = "data_" + sha + ".zip"
            record = {"app_id": path.stem, "source_url": source, "identifier": identifier,
                      "filename": name, "size": size, "sha256": sha}
            if any(saved.get(k) != v for k, v in record.items()) or (
                    proof and (proof["size"] != size or proof["sha256"] != sha)):
                raise Deferred("PENDING_MANUAL", "Checkpoint conflicts with source or override")
            info = saved.get("info", {})
            if (info.get("size") != size or info.get("sha256") != sha
                    or not re.fullmatch(r"[a-f0-9]{32}", str(info.get("md5", "")))):
                raise Deferred("PENDING_MANUAL", "Invalid Data Files checkpoint digest")
            # No upstream read or repeated PUT after a durable checkpoint.
            if existing_file(md, name) is None:
                raise Deferred("VERIFYING", "Prior transfer not visible; no repeat PUT")
        else:
            expected_size, expected_sha = official_asset_metadata(
                {"source_url": source}, extension=".zip")
            if not 0 < expected_size <= MAX_BYTES:
                raise Deferred("TOO_LARGE_PENDING", "Official Data Files ZIP exceeds limit")
            if proof:
                if proof["size"] != expected_size or (expected_sha and proof["sha256"] != expected_sha):
                    raise Deferred("SOURCE_REVIEW", "Explicit override differs from official metadata")
                expected_sha = proof["sha256"]
            local = folder / "source.tmp"
            size, md5, sha = stream_download(source, local, expected_size,
                                            deadline=time.monotonic() + 180)
            if size != expected_size or (expected_sha and sha != expected_sha):
                raise Deferred("SOURCE_REVIEW", "Source differs from official size or SHA-256")
            validate_zip(local)
            info = {"size": size, "md5": md5, "sha256": sha}
            name = "data_" + sha + ".zip"
            local.rename(folder / name)
            record = {"app_id": path.stem, "source_url": source, "identifier": identifier,
                      "filename": name, "size": size, "sha256": sha}
            md = owned_metadata(identifier, creds[2])
            if existing_file(md, name) is None:
                if any(r.get("identifier") == identifier and r.get("filename") == name
                       for r in (*state["pending"].values(), *state["completed"].values())):
                    raise Deferred("VERIFYING", "Previous transfer not visible; no repeat PUT")
                if read_json(path) != raw:
                    raise Deferred("PENDING_MANUAL", "Canonical app changed")
                state["pending"][key] = dict(record, info=info, created_at=now_utc())
                write_state(root, state)
                git_publish(root, [str(STATE)], f"chore: checkpoint Data Files for {path.stem}",
                            validate=False)
                put_file(identifier, name, folder, creds)
                md = owned_metadata(identifier, creds[2])
        verify_remote(identifier, name, info, md, folder)
        if read_json(path) != raw:
            raise Deferred("PENDING_MANUAL", "Canonical app changed after transfer")
        updated = rewrite_link(raw, source, public_url(identifier, name))
        original = path.read_text("utf-8")
        formatting = {"separators": (",", ":")} if original.count("\n") <= 1 else {"indent": 2}
        path.write_text(json.dumps(updated, ensure_ascii=False, **formatting) + "\n", "utf-8")
        state["pending"].pop(key, None)
        state["completed"][key] = dict(record, info=info, completed_at=now_utc())
        write_state(root, state)
        git_publish(root, [str(path.relative_to(root)), str(STATE)],
                    f"chore: preserve verified Data Files for {path.stem}", validate=True)
    return "PUBLISHED_VERIFIED"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=ROOT)
    p.add_argument("--execute", action="store_true")
    p.add_argument("--report", type=Path, default=Path("archive-batch-report/data-files.json"))
    args = p.parse_args()
    root = args.root.resolve()
    creds = tuple(os.environ.get(k, "") for k in ("IA_ACCESS_KEY", "IA_SECRET_KEY", "IA_EXPECTED_UPLOADER"))
    if args.execute and (os.environ.get("GITHUB_REPOSITORY") != "VegettoSan/PSVitaAlive"
                         or os.environ.get("GITHUB_REF") != "refs/heads/main" or not all(creds)):
        p.error("Official main and configured secrets required")
    approvals, policy, state = load_approvals(root), load_policy(root), load_state(root)
    known = upload_map(root / LOG)
    apps = [(path, read_json(path)) for path in sorted((root / "apps").glob("*.json"))]
    apps = [(path, raw, to_v1(raw)) for path, raw in apps]
    counts = Counter(str(app.get("title_id", "")).upper() for _, _, app in apps)
    rows, tasks = [], []
    for path, raw, app in apps:
        for link in app.get("links", []):
            if not eligible_link(link):
                continue
            source = link.get("url")
            if archive_hosted(source):
                rows.append({"app_id": path.stem, "status": "ALREADY_HOSTED"})
                continue
            try:
                identifier, proof = candidate(root, path, app, source, policy, approvals, known, counts)
            except Deferred as exc:
                rows.append({"app_id": path.stem, "status": exc.status, "detail": exc.reason})
                continue
            key = job_key(path.stem, source)
            tasks.append((key not in state["pending"], path, raw, source, identifier, proof))
    tasks.sort(key=lambda t: (t[0], str(t[1]), t[3]))
    for i, (_, path, raw, source, identifier, proof) in enumerate(tasks):
        detail = ""
        if not args.execute:
            status = "PREVIEW"
        elif i >= 1:
            status = "DEFERRED"
        else:
            try:
                status = run_one(root, path, raw, source, identifier, proof, state, creds)
            except Deferred as exc:
                status, detail = exc.status, exc.reason
            except Exception:
                status, detail = "PENDING_MANUAL", "Unexpected Data Files error; batch stopped"
        rows.append({"app_id": path.stem, "identifier": identifier, "status": status, "detail": detail})
    report = {"mode": "EXECUTE" if args.execute else "DRY_RUN", "rows": rows,
              "counts": dict(Counter(r["status"] for r in rows))}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2) + "\n", "utf-8")
    print("Data Files preservation:", report["counts"], flush=True)
    return 1 if any(r["status"] == "CATALOG_PUSH_BLOCKED" for r in rows) else 0


if __name__ == "__main__":
    raise SystemExit(main())
