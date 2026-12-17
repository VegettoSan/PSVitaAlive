#!/usr/bin/env python3
"""One explicitly authorized multilingual preservation: Daggerfall Unity Vita 0.4.2.

The normal unique-VPK rules remain unchanged. Never mirror its Game Files.
"""
from __future__ import annotations

import csv
import json
import os
import re
import tempfile
import time
import zipfile
from collections import Counter
from email.utils import parsedate_to_datetime
from pathlib import Path

from scripts import archive_item_creation as initial
from scripts import archive_new_items_batch as fresh
from scripts.archive_backup_batch import (
    ROOT, Deferred, load_policy, policy_entry, source_matches_approved,
    official_asset_metadata, stream_download, existing_file, owned_metadata,
    git_publish, public_url, now_utc,
)
from scripts.archive_backup_batch_preview import upload_map
from scripts.archive_media_backup import LOG, resolve_image, reviewed_artwork, rewrite_media
from scripts.catalog_schema_v2 import to_v1

APP = "daggerfall-unity-vita"
TID = "DFUV00001"
VERSION = "0.4.2"
REPO = "GalvarinoDev/daggerfall-unity-vita"
PREFIX = "https://github.com/" + REPO + "/releases/download/v" + VERSION + "/"
LANGS = ("en", "es", "pt", "it", "fr", "de", "zh")
VPKS = {PREFIX + "DFU-" + lang + ".vpk": "DFU-" + lang + "-v" + VERSION + ".vpk"
        for lang in LANGS}
ICON = "https://raw.githubusercontent.com/" + REPO + "/master/Assets/Resources/DFUIcon.png"
SHOTS = ["https://i.imgur.com/" + name + ".jpeg" for name in
         ("C6yFEvb", "lpTJaLS", "8gP2bIF", "ZSSOew6", "OUN90oC")]
ART = [ICON, *SHOTS]
STATE = Path("data/archive_daggerfall_v042.json")
MAX_VPK = 600 * 1024**2


def read(path):
    return json.loads(path.read_text("utf-8"))


def canonical(root):
    path = root / "apps" / (APP + ".json")
    raw = read(path)
    app = to_v1(raw)
    counts = Counter(str(to_v1(read(p)).get("title_id", "")).upper()
                     for p in (root / "apps").glob("*.json"))
    urls = [l.get("url") for l in app.get("links", [])
            if l.get("type", "").casefold() == "download"]
    if (app.get("id") != APP or app.get("title_id") != TID or counts[TID] != 1
            or app.get("version") != VERSION or app.get("status") != "Verified"
            or len(urls) != len(VPKS) or set(urls) != set(VPKS)
            or app.get("icon") != ICON or app.get("screenshots") != SHOTS
            or policy_entry(load_policy(root), APP).get("enabled") is not True):
        raise Deferred("SOURCE_REVIEW", "Pinned multilingual catalog identity changed")
    return path, raw, app


def persist(root, job, paths=(), validate=False):
    path = root / STATE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(job, ensure_ascii=False, indent=2) + "\n", "utf-8")
    git_publish(root, [str(STATE), *paths], "chore: Daggerfall multilingual preservation checkpoint",
                validate=validate)


def rewrite(raw, destinations):
    """Replace exact seven URLs and six artwork URLs; never alter Game Files."""
    field = "l" if "l" in raw else "links"
    links = [dict(l) for l in raw[field]]
    seen = set()
    for l in links:
        k = "u" if "u" in l else "url"
        src = l.get(k)
        if str(l.get("t", l.get("type", ""))).casefold() == "download" and src in VPKS:
            if src in seen:
                raise Deferred("PENDING_MANUAL", "Duplicate language VPK")
            seen.add(src)
            l[k] = destinations[src]
    if seen != set(VPKS):
        raise Deferred("PENDING_MANUAL", "Incomplete language VPK set")
    result = {**raw, field: links}
    for src in ART:
        result = rewrite_media(result, src, destinations[src])
    return result


def validate_package(path):
    fresh.validate_vpk_title(path, TID)
    try:
        with zipfile.ZipFile(path) as z:
            entries = z.infolist()
            if not entries or len(entries) > 100000 or sum(e.file_size for e in entries) > 4 * 1024**3:
                raise ValueError()
            for e in entries:
                n = e.filename.replace("\\", "/")
                if (n.startswith("/") or ":" in n or ".." in n.split("/")
                        or e.flag_bits & 1 or (e.external_attr >> 16) & 0o170000 == 0o120000):
                    raise ValueError()
            if z.testzip() is not None:
                raise ValueError()
    except (OSError, ValueError, RuntimeError, NotImplementedError, zipfile.BadZipFile):
        raise Deferred("SOURCE_REVIEW", "VPK ZIP validation failed") from None


def stage(source, folder, app, identifier, policy, *, root=ROOT):
    local = folder / "source.tmp"
    if source in VPKS:
        if not source_matches_approved({"app_id": APP, "source_url": source,
                                        "archive_identifier": identifier}, policy, app):
            raise Deferred("SOURCE_REVIEW", "Official repository policy mismatch")
        size, expected = official_asset_metadata({"source_url": source})
        if not 0 < size <= MAX_VPK:
            raise Deferred("TOO_LARGE_PENDING", "Language VPK exceeds exception limit")
        actual, md5, sha = stream_download(source, local, size, deadline=time.monotonic()+600)
        if actual != size or (expected and sha != expected):
            raise Deferred("SOURCE_REVIEW", "Language VPK differs from release metadata")
        validate_package(local)
        info, name = {"size": actual, "md5": md5, "sha256": sha}, VPKS[source]
    else:
        info, ext = resolve_image(root, APP, source, local)
        name = "media_" + info["sha256"] + ext
    local.rename(folder / name)
    return name, info



def process_asset(root, path, raw, app, identifier, policy, job, creds, metadata, source):
    """Return only source/verification deferrals; ownership, PUT uncertainty
    and checkpoint conflicts remain global hard stops."""
    files = job["files"]
    with tempfile.TemporaryDirectory(prefix="psva_dfu_") as td:
        folder = Path(td)
        saved = files.get(source)
        if saved:
            name, info = saved["filename"], saved["info"]
            ext_ok = bool(re.fullmatch(r"media_[a-f0-9]{64}\.(png|jpg|webp)", name))
            if (source in VPKS and name != VPKS[source]) or (source in ART and not ext_ok):
                raise Deferred("PENDING_MANUAL", "Unexpected checkpoint filename")
            if (not re.fullmatch(r"[a-f0-9]{64}", str(info.get("sha256", "")))
                    or not re.fullmatch(r"[a-f0-9]{32}", str(info.get("md5", "")))
                    or type(info.get("size")) is not int or not 0 < info["size"] <= MAX_VPK):
                raise Deferred("PENDING_MANUAL", "Invalid checkpoint hashes")
            if saved.get("verified") is True:
                # Already verified exact public bytes on a prior run.
                md = owned_metadata(identifier, creds[2])
                remote = existing_file(md, name)
                if (remote is None or str(remote.get("size")) != str(info["size"])
                        or str(remote.get("md5", "")).lower() != info["md5"]):
                    raise Deferred("PENDING_MANUAL", "Verified remote file changed")
                return None
        else:
            try:
                name, info = stage(source, folder, app, identifier, policy, root=root)
            except Deferred as exc:
                if exc.status in {"WAITING_SOURCE", "SOURCE_REVIEW", "TOO_LARGE_PENDING"}:
                    return exc
                raise
            create = not files
            if create:
                if initial.lookup(identifier) is not None:
                    raise Deferred("PENDING_MANUAL", "Identifier became occupied")
            else:
                md = owned_metadata(identifier, creds[2])
                if existing_file(md, name) is not None:
                    # Content-identical artwork may use an existing filename.
                    same = [r for r in files.values() if r.get("filename") == name
                            and r.get("info") == info and r.get("verified") is True]
                    if not same:
                        raise Deferred("PENDING_MANUAL", "Unplanned existing remote filename")
                    initial.verify_remote(identifier, name, info, md, folder)
                    files[source] = {"filename": name, "info": info, "verified": True}
                    persist(root, job)
                    return None
            if read(path) != raw:
                raise Deferred("PENDING_MANUAL", "Catalog changed")
            files[source] = {"filename": name, "info": info, "verified": False}
            persist(root, job)
            initial.put_file(identifier, name, folder, creds, metadata if create else None)
            if create:
                initial.wait_owned_item(identifier, creds[2])
        md = owned_metadata(identifier, creds[2])
        try:
            initial.verify_remote(identifier, name, info, md, folder)
        except Deferred as exc:
            if exc.status in {"VERIFYING", "WAITING_ARCHIVE", "WAITING_SOURCE"}:
                return exc
            raise
        files[source]["verified"] = True
        persist(root, job)
        print(f"Daggerfall: verified {name} ({len([r for r in files.values() if r['verified']])}/13)", flush=True)
        return None


def rate_limit_deadline(exc, now):
    """Respect Retry-After seconds or HTTP-date, with a 30-minute minimum."""
    value = getattr(exc, "retry_after", None)
    try:
        if isinstance(value, str) and value.strip().isdigit():
            return max(now + 1800, now + int(value.strip()))
        if value:
            return max(now + 1800, int(parsedate_to_datetime(value).timestamp()))
    except (ValueError, TypeError, OverflowError, OSError):
        pass
    return now + 1800


def run_assets(job, attempt, checkpoint, *, now=time.time, clock=time.monotonic,
               budget_seconds=52 * 60, has_alternative=lambda source: False):
    """A source-specific deferral cannot block other assets or trigger repeat PUT."""
    deadline = clock() + budget_seconds
    files = job["files"]
    # Reconcile the icon first. Try Imgur once per cooldown, then proceed
    # to VPKs regardless of image-source failures. Pending files can be
    # checked during cooldown because verification reads Archive.org only.
    for source in [*ART, *VPKS]:
        if clock() + (660 if source in VPKS else 120) > deadline:
            print("Daggerfall: time budget reached; checkpoint retained", flush=True)
            break
        if (source in SHOTS and source not in files
                and now() < job.get("imgur_not_before", 0)
                and not has_alternative(source)):
            print("Daggerfall: Imgur cooldown; screenshot deferred", flush=True)
            continue
        exc = attempt(source)
        if exc is None:
            continue
        print(f"Daggerfall: {source.rsplit('/', 1)[-1]}: {exc.status}: {exc.reason}", flush=True)
        if (source in SHOTS and source not in files and exc.status == "WAITING_SOURCE"
                and "HTTP 429" in exc.reason):
            job["imgur_not_before"] = rate_limit_deadline(exc, int(now()))
            checkpoint()
            print("Daggerfall: Imgur rate-limited; continuing independent VPK lane", flush=True)


def main():
    if (os.environ.get("GITHUB_REPOSITORY") != "VegettoSan/PSVitaAlive"
            or os.environ.get("GITHUB_REF") != "refs/heads/main"):
        raise SystemExit("Official main only")
    creds = tuple(os.environ.get(k, "") for k in ("IA_ACCESS_KEY", "IA_SECRET_KEY", "IA_EXPECTED_UPLOADER"))
    if not all(creds):
        raise SystemExit("Missing Archive.org credentials")
    root = ROOT
    policy = load_policy(root)
    job = read(root / STATE) if (root / STATE).exists() else None
    if job and job.get("status") == "PUBLISHED_VERIFIED":
        print("Daggerfall multilingual preservation already complete")
        return 0
    path, raw, app = canonical(root)
    known = upload_map(root / LOG)
    if initial.archive_hints(app, known):
        raise Deferred("PENDING_MANUAL", "Existing archive reference requires reconciliation")
    from scripts.archive_zip_publication import pending_creation
    if fresh.read_job(root, APP) or pending_creation(root, APP):
        raise Deferred("PENDING_MANUAL", "Other creation checkpoint exists")
    reserved = fresh.reserved_identifiers(root, APP)
    if job is None:
        identifier = initial.select_destination(APP, creds[2], title_id=app["title_id"],
            search=lambda owner: initial.search_pilot(
                owner, APP, app["name"], title_id=app["title_id"]),
            unrelated=initial.catalog_search_exclusions(root, app))
        job = {"schema_version": 1, "app_id": APP, "version": VERSION, "title_id": TID,
               "identifier": identifier, "created_at": now_utc(), "files": {}, "status": "CREATING"}
    identifier = job.get("identifier")
    files = job.get("files")
    if (job.get("schema_version") != 1 or job.get("app_id") != APP
            or job.get("title_id") != TID or job.get("version") != VERSION
            or identifier not in initial.recognized_identifier_options(APP, TID)
            or identifier.casefold() in reserved or not isinstance(files, dict)
            or not set(files) <= set(ART) | set(VPKS)):
        raise Deferred("PENDING_MANUAL", "Invalid or conflicting Daggerfall checkpoint")
    if files:
        initial.resume_owned_item(identifier, creds[2], job)
    else:
        if initial.lookup(identifier) is not None:
            raise Deferred("PENDING_MANUAL", "Selected destination became occupied")
    metadata = fresh.metadata(app, {"creator": fresh.author_credit(root, app),
                                    "search_title": app["name"], "repo": REPO})
    run_assets(job, lambda source: process_asset(root, path, raw, app, identifier,
                   policy, job, creds, metadata, source), lambda: persist(root, job),
               has_alternative=lambda source: reviewed_artwork(root, APP, source) is not None)
    if set(files) != set(ART) | set(VPKS) or not all(r.get("verified") is True for r in files.values()):
        raise Deferred("VERIFYING", "All thirteen files must be verified before publishing")
    if read(path) != raw:
        raise Deferred("PENDING_MANUAL", "Catalog changed before final publication")
    updated = rewrite(raw, {src: public_url(identifier, rec["filename"]) for src, rec in files.items()})
    path.write_text(json.dumps(updated, ensure_ascii=False, indent=2) + "\n", "utf-8")
    with (root / LOG).open("a", newline="", encoding="utf-8") as f:
        csv.writer(f).writerow([APP, identifier, "ok", VPKS[next(iter(VPKS))], VERSION,
                                "https://archive.org/details/" + identifier])
    job["status"] = "PUBLISHED_VERIFIED"
    job["completed_at"] = now_utc()
    persist(root, job, [str(path.relative_to(root)), str(LOG)], validate=True)
    print("Daggerfall: PUBLISHED_VERIFIED (7 VPKs, 6 images)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Deferred as exc:
        print(f"Daggerfall: {exc.status}: {exc.reason}", flush=True)
        raise SystemExit(1 if exc.status == "CATALOG_PUSH_BLOCKED" else 0)
