#!/usr/bin/env python3
"""New-item preservation pilot. Only VitaForge may write; inventory is read-only."""
from __future__ import annotations

import argparse
import csv
import hashlib
import html
import json
import os
import re
import tempfile
import time
import unicodedata
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path
from urllib.parse import urlparse, quote, unquote

import requests

from scripts.archive_backup_batch import (
    Deferred, ROOT, download_source, expected_filename, existing_file,
    git_publish, load_policy, policy_entry, public_url, save_canonical,
    stream_download, now_utc, HARD_MAX_FILE,
)
from scripts.archive_backup_batch_preview import (
    catalog_current_asset, upload_map, archive_id, item_owned_by_account,
)
from scripts.archive_owner_preflight import fetch_item_metadata
from scripts.catalog_schema_v2 import to_v1
from scripts.sync_release_updates import select_current_download, app_repositories, normalized_repo

PILOT = "vitaforge"
STATE = Path("data/archive_item_creation_jobs.json")
LOG = Path("scripts/archive_upload_log.csv")
MAX_MEDIA = 8 * 1024 * 1024
PILOT_SHA256 = "fa5a0990bd6858c0cf6d40714f74d520ebc20967ce4820efcfbb23df62c80504"


def archive_link_candidates(app):
    """Return linked Archive.org VPK, Game Files and Data Files identifiers.

    VPK links take priority, followed by Game Files and then Data Files.
    Artwork references are recorded separately and never used as VPK targets.
    """
    vpks, game_items, data_items = set(), set(), set()
    for link in app.get("links", []):
        if not isinstance(link, dict):
            continue
        url = link.get("url")
        if not isinstance(url, str):
            continue
        identifier = archive_id(url)
        if not identifier:
            continue
        kind = str(link.get("type", "")).strip().casefold()
        filename = unquote(urlparse(url).path.rsplit("/", 1)[-1]).casefold()
        if kind == "download" and filename.endswith(".vpk"):
            vpks.add(identifier)
        elif kind == "game files":
            game_items.add(identifier)
        elif kind == "data files":
            data_items.add(identifier)
    return {"vpk": vpks, "game": game_items, "data": data_items}


def archive_hints(app, known):
    """All Archive.org references count, including Game Files and Data Files."""
    urls = [app.get("icon"), *(app.get("screenshots") or [])]
    urls.extend(link.get("url") for link in app.get("links", []) if isinstance(link, dict))
    hints = set(known.get(app["id"], set()))
    for url in urls:
        if not isinstance(url, str):
            continue
        host = (urlparse(url).hostname or "").lower()
        if host == "archive.org" or host.endswith(".archive.org"):
            hints.add(archive_id(url) or "unresolved-archive-reference")
    return hints


def inventory(root):
    known = upload_map(root / LOG)
    apps = [to_v1(json.loads(p.read_text("utf-8")))
            for p in sorted((root / "apps").glob("*.json"))]
    counts = Counter(str(a.get("title_id") or "").upper() for a in apps)
    policy = load_policy(root)
    rows = []
    for app in apps:
        if app.get("status") not in {"Verified", "Legacy", "Archive"}:
            continue
        linked = archive_link_candidates(app)
        # Game/Data Files and artwork do not prove that the VPK is preserved.
        if known.get(app["id"]) or linked["vpk"]:
            continue
        asset, reason = catalog_current_asset(app)
        status = "DISCOVERY_REQUIRED" if asset else "SOURCE_REVIEW"
        if not app.get("title_id") or counts[str(app["title_id"]).upper()] != 1:
            status, reason = "PENDING_MANUAL", "missing or duplicate Title ID"
        elif policy_entry(policy, app["id"]).get("enabled") is not True:
            status, reason = "EXCLUDED", "existing exclusion policy"
        rows.append({"app_id": app["id"], "title_id": app.get("title_id"),
                     "status": status, "reason": reason,
                     "version": app.get("version"), "size": app.get("size")})
    return rows


def lookup(identifier):
    try:
        data = fetch_item_metadata(identifier)
    except Exception:
        raise Deferred("WAITING_ARCHIVE", "Metadata unavailable; absence not confirmed") from None
    if data == {}:
        return None
    if not isinstance(data.get("metadata"), dict) or not isinstance(data.get("files"), list):
        raise Deferred("WAITING_ARCHIVE", "Incomplete metadata; absence not confirmed")
    return data


def legacy_identifier_options(app_id):
    """Read-only compatibility names used before Title ID was added."""
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", str(app_id or "")):
        raise Deferred("PENDING_MANUAL", "Invalid application ID for Archive.org identifier")
    base = "psvitaalive-" + app_id
    return (base, base + "-psvita", base + "-homebrew", base + "-archive")


def identifier_options(app_id, title_id):
    """New Archive.org destinations always include the canonical PS Vita Title ID."""
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", str(app_id or "")):
        raise Deferred("PENDING_MANUAL", "Invalid application ID for Archive.org identifier")
    if (not isinstance(title_id, str)
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,31}", title_id.strip())):
        raise Deferred("PENDING_MANUAL", "Missing or unsafe Title ID for new Archive.org item")
    base = "psvitaalive-" + app_id + "-" + title_id.strip().lower()
    options = [base] if len(base) <= 100 else []
    for suffix in ("-psvita", "-homebrew", "-archive"):
        candidate = base + suffix
        if len(candidate) <= 100:
            options.append(candidate)
    if not options:
        raise Deferred("PENDING_MANUAL", "Application and Title ID exceed Archive.org identifier limit")
    return tuple(options)


def recognized_identifier_options(app_id, title_id=None):
    """Accept both generations when locating/resuming; only the modern set is creatable."""
    modern = identifier_options(app_id, title_id) if title_id is not None else ()
    return tuple(dict.fromkeys((*modern, *legacy_identifier_options(app_id))))


def safe_search_title(name):
    """Bounded Unicode title phrase for account-scoped search, not app identity.

    Preserve letters, combining marks and numbers from every script. Strip
    query syntax and reject control/format/surrogate characters. Never modify
    the canonical display name or use this phrase as a filesystem identifier.
    """
    if not isinstance(name, str) or any(unicodedata.category(c) in {"Cc", "Cf", "Cs"} for c in name):
        return ""
    name = unicodedata.normalize("NFC", name)
    title = "".join(c if unicodedata.category(c)[0] in {"L", "M", "N"} or c in " ._()-" else " "
                    for c in name)
    title = title.strip()[:100].strip()
    return title if any(c.isalnum() for c in title) else ""


def search_pilot(owner, app_id=PILOT, title="VitaForge", title_id=None):
    # Scope search to configured account; check exact identifier occupancy separately.
    owner = owner.strip()
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,90}", app_id) or not title or safe_search_title(title) != title:
        raise Deferred("PENDING_MANUAL", "Unsafe search identity")
    if not re.fullmatch(r"[A-Za-z0-9._%+!-]+@[A-Za-z0-9.-]+", owner):
        raise Deferred("PENDING_MANUAL", "Configured uploader is not a supported email")
    # Keep the previous ASCII title phrase as an additional search for
    # mixed-script names, so previously discovered owned items are not lost.
    phrases = [title]
    legacy = re.sub(r"[^A-Za-z0-9 ._()-]", " ", title).strip()[:100].strip()
    if legacy != title and any(c.isalnum() for c in legacy):
        phrases.append(legacy)
    identity_terms = [f"identifier:*{app_id}*"]
    if title_id is not None:
        if (not isinstance(title_id, str)
                or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,31}", title_id.strip())):
            raise Deferred("PENDING_MANUAL", "Unsafe Title ID search identity")
        identity_terms.append(f"identifier:*{title_id.strip().lower()}*")
    terms = " OR ".join([f'title:"{phrase}"' for phrase in phrases] + identity_terms)
    try:
        r = requests.get("https://archive.org/advancedsearch.php", params={
            "q": f'uploader:"{owner}" AND ({terms})',
            "fl[]": "identifier", "rows": 100, "output": "json",
        }, timeout=(15, 30), allow_redirects=False)
        r.raise_for_status()
        if r.status_code != 200:
            raise ValueError()
        result = r.json()["response"]
        docs, count = result["docs"], result["numFound"]
        if not isinstance(docs, list) or type(count) is not int or count < 0:
            raise ValueError()
        print(f"Archive discovery: account-scoped search returned {count} results", flush=True)
        if count > 100:
            raise Deferred("PENDING_MANUAL", "Too many account-scoped search results; review required")
        if len(docs) != count:
            raise ValueError()
        ids = [doc["identifier"] for doc in docs]
        if any(not isinstance(i, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,99}", i) for i in ids):
            raise ValueError()
        if len(set(ids)) != count:
            raise ValueError()
        return sorted(ids)
    except Deferred:
        raise
    except Exception:
        raise Deferred("WAITING_ARCHIVE", "Account search unavailable; do not create") from None


def vpk_name_family(name):
    """Compare only trailing numeric version labels, not arbitrary substrings."""
    return re.sub(r"[-_. ]+v?\d+(?:[._-]\d+)*$", "", name[:-4].casefold())


def catalog_search_exclusions(root, app, *, verify_other_vpks=None):
    """Recognize search hits already assigned to a different canonical VPK.

    A title substring or an uploader match alone is not identity. Require an
    unambiguous canonical Download/VPK reference and its actual remote file.
    Unknown, shared, conflicting or multi-package items stay under review.
    This never authorizes reuse of the other item's identifier.
    """
    indexed = {}
    target_tid = str(app.get("title_id") or "").casefold()
    target_repos = app_repositories(app)
    target_link, _ = select_current_download(app.get("links"))
    target_file = unquote(urlparse(target_link["url"]).path.rsplit("/", 1)[-1]).casefold() if target_link and isinstance(target_link.get("url"), str) else ""
    def title_key(value):
        return " ".join(re.findall(r"\w+", str(value or "").casefold()))
    for path in sorted((root / "apps").glob("*.json")):
        other = to_v1(json.loads(path.read_text("utf-8")))
        link, _ = select_current_download(other.get("links"))
        url = link.get("url") if link else None
        ident = archive_id(url)
        if not ident:
            continue
        name = unquote(urlparse(url).path.rsplit("/", 1)[-1])
        if not name.casefold().endswith(".vpk"):
            continue
        indexed.setdefault(ident, []).append((other, name))

    def unrelated(identifier, md):
        records = indexed.get(identifier, [])
        if len(records) != 1:
            # A broad account-search hit may be an older, separate PS Vita
            # port that is no longer represented in apps/. Do not infer that
            # it is the current package from a matching display title. Require
            # every VPK in the owned item to have the same embedded Title ID,
            # and prove that ID differs from the current catalog Title ID.
            if records or verify_other_vpks is None or not target_tid:
                return False
            metadata = md.get("metadata", {})
            for field in ("title_id", "titleid", "psvita_title_id"):
                value = metadata.get(field)
                values = value if isinstance(value, list) else [value]
                if any(str(v or "").casefold() == target_tid for v in values):
                    return False
            source = metadata.get("source")
            sources = source if isinstance(source, list) else [source]
            if any(normalized_repo(v) in target_repos for v in sources):
                return False
            files = md.get("files", [])
            if not isinstance(files, list):
                return False
            entries = [f for f in files if isinstance(f, dict)
                       and isinstance(f.get("name"), str)
                       and f["name"].casefold().endswith(".vpk")]
            return verify_other_vpks(identifier, entries, "!different:" + target_tid)
        other, name = records[0]
        other_tid = str(other.get("title_id") or "").casefold()
        if (not target_tid or not other_tid or target_tid == other_tid
                or other.get("id") == app.get("id")
                or target_repos & app_repositories(other)):
            return False
        metadata = md.get("metadata", {})
        if title_key(metadata.get("title")) == title_key(app.get("name")):
            return False
        for field in ("title_id", "titleid", "psvita_title_id"):
            value = metadata.get(field)
            values = value if isinstance(value, list) else [value]
            if any(str(v or "").casefold() == target_tid for v in values):
                return False
        source = metadata.get("source")
        sources = source if isinstance(source, list) else [source]
        if any(normalized_repo(v) in target_repos for v in sources):
            return False
        files = md.get("files", [])
        if not isinstance(files, list):
            return False
        vpks = [f["name"] for f in files if isinstance(f, dict)
                and isinstance(f.get("name"), str) and f["name"].casefold().endswith(".vpk")]
        if name not in vpks or any(target_tid in v.casefold() for v in vpks):
            return False
        if all(v.casefold() != target_file and vpk_name_family(v) == vpk_name_family(name) for v in vpks):
            return True
        # Older and newer builds can have different filenames. Treat the
        # candidate as unrelated only after checking every embedded Title ID.
        if verify_other_vpks is None:
            return False
        entries = [f for f in files if isinstance(f, dict) and f.get("name") in vpks]
        return verify_other_vpks(identifier, entries, other_tid)

    return unrelated


def catalog_search_matches(app, *, verify_vpks=None):
    """Recognize an owned search hit as the same package only from every VPK's embedded Title ID.

    This is called only for account-scoped search hits that would otherwise block
    creation; it never scans the account inventory.
    """
    target_tid = str(app.get("title_id") or "").strip()
    if (verify_vpks is None
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,31}", target_tid)):
        return lambda _identifier, _md: False

    def matches(identifier, md):
        metadata = md.get("metadata", {})
        if not isinstance(metadata, dict):
            return False
        for field in ("title_id", "titleid", "psvita_title_id"):
            value = metadata.get(field)
            values = value if isinstance(value, list) else [value]
            if any(str(v or "").strip().casefold() != target_tid.casefold()
                   for v in values if v not in (None, "")):
                return False
        files = md.get("files", [])
        if not isinstance(files, list):
            return False
        entries = [row for row in files if isinstance(row, dict)
                   and isinstance(row.get("name"), str)
                   and row["name"].casefold().endswith(".vpk")]
        return verify_vpks(identifier, entries, target_tid)

    return matches


def select_destination(app_id, owner, *, title_id, fetch=lookup, search=None, unrelated=None, same_package=None):
    """Choose a free Title-ID-qualified item; previous names remain lookup-only.

    Legacy identifiers are inspected before a new item is created. An old item
    owned by this account stops creation so it can be reconciled explicitly
    instead of silently creating a second copy.
    """
    options = identifier_options(app_id, title_id)
    legacy_options = legacy_identifier_options(app_id)
    checked = {}
    free = []
    for candidate in (*options, *legacy_options):
        md = fetch(candidate)
        checked[candidate] = md
        if md is None:
            if candidate in options:
                print(f"Archive discovery: {candidate} available", flush=True)
                free.append(candidate)
            continue
        if item_owned_by_account(md, owner)[0]:
            if same_package is not None and same_package(candidate, md):
                print(f"Archive discovery: {candidate} contains the requested Title ID; reusing owned item", flush=True)
                return candidate
            raise Deferred("PENDING_MANUAL", f"Existing own candidate: {candidate}")
        uploader = md.get("metadata", {}).get("uploader")
        if not isinstance(uploader, str) or not uploader.strip():
            raise Deferred("PENDING_MANUAL", f"Unknown owner: {candidate}")
        print(f"Archive discovery: {candidate} occupied by another account", flush=True)
    matches = (search(owner) if search is not None
               else search_pilot(owner, app_id, title_id=title_id))
    print(f"Archive discovery: {len(matches)} account search identifiers: {', '.join(matches) or 'none'}", flush=True)
    exact_options = set(options) | set(legacy_options)
    for candidate in matches:
        md = checked[candidate] if candidate in checked else fetch(candidate)
        if md is None:
            raise Deferred("WAITING_ARCHIVE", f"Search metadata not visible: {candidate}")
        uploader = md.get("metadata", {}).get("uploader")
        if not isinstance(uploader, str) or not uploader.strip():
            raise Deferred("PENDING_MANUAL", f"Unknown owner: {candidate}")
        if item_owned_by_account(md, owner)[0]:
            # Reuse only after every VPK in this one conflicting search hit
            # has been downloaded, integrity-checked and matched by embedded
            # Title ID. This also safely handles an occupied exact identifier.
            if same_package is not None and same_package(candidate, md):
                print(f"Archive discovery: {candidate} contains the requested Title ID; reusing owned item", flush=True)
                return candidate
            # A verified different package may be ignored only for broad
            # search hits; exact modern and legacy identities stay protected.
            if candidate not in exact_options and unrelated is not None and unrelated(candidate, md):
                print(f"Archive discovery: {candidate} belongs to a different canonical VPK; ignoring search hit", flush=True)
                continue
            raise Deferred("PENDING_MANUAL", f"Existing own candidate: {candidate}")
        print(f"Archive discovery: {candidate} belongs to another account", flush=True)
    if not free:
        raise Deferred("PENDING_MANUAL", "All Title-ID-qualified identifier options are occupied")
    print(f"Archive discovery: selected {free[0]}", flush=True)
    return free[0]


def load_job(root):
    path = root / STATE
    if not path.exists():
        return {}
    data = json.loads(path.read_text("utf-8"))
    if not isinstance(data, dict):
        raise Deferred("PENDING_MANUAL", "Invalid creation checkpoint")
    return data


def persist(root, job):
    path = root / STATE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(job, indent=2, ensure_ascii=False) + "\n", "utf-8")
    git_publish(root, [str(STATE)], "chore: checkpoint VitaForge archive creation", validate=False)


def digest(path):
    data = path.read_bytes()
    return {"size": len(data), "md5": hashlib.md5(data).hexdigest(),
            "sha256": hashlib.sha256(data).hexdigest()}


def image_asset(url, folder):
    # Pilot artwork is pinned to an explicit upstream GitHub tag. No arbitrary
    # hosts, redirects, local-network requests, or unbounded download.
    u = urlparse(url)
    if (u.scheme != "https" or u.netloc != "raw.githubusercontent.com"
            or not u.path.lower().startswith("/josephinoo/vitaforge/")
            or u.query or u.fragment):
        raise Deferred("SOURCE_REVIEW", "Unsupported artwork source")
    path = folder / "artwork.tmp"
    try:
        with requests.get(url, stream=True, timeout=(15, 30), allow_redirects=False) as r:
            if r.status_code != 200:
                raise Deferred("WAITING_SOURCE", "Artwork not available")
            size = 0
            with path.open("wb") as out:
                for chunk in r.iter_content(65536):
                    size += len(chunk)
                    if size > MAX_MEDIA:
                        raise Deferred("TOO_LARGE_PENDING", "Artwork exceeds limit")
                    out.write(chunk)
    except requests.RequestException:
        raise Deferred("WAITING_SOURCE", "Artwork download interrupted") from None
    with path.open("rb") as f:
        magic = f.read(12)
    if magic.startswith(b"\x89PNG\r\n\x1a\n"):
        ext = ".png"
    elif magic.startswith(b"\xff\xd8\xff"):
        ext = ".jpg"
    elif magic.startswith(b"RIFF") and magic[8:12] == b"WEBP":
        ext = ".webp"
    else:
        raise Deferred("SOURCE_REVIEW", "Artwork is not a recognized image")
    return path, ext


def stage(app, item, folder):
    name = expected_filename(item)
    vpk = folder / name
    md5, sha256 = download_source(item, vpk, max_file=HARD_MAX_FILE)
    if app["version"] == "0.1.15" and sha256 != PILOT_SHA256:
        raise Deferred("PENDING_MANUAL", "VitaForge release digest mismatch")
    files = {name: {"size": item["size_bytes"], "md5": md5, "sha256": sha256}}
    media = {}
    media_digests = {}
    entries = [("icon0", app.get("icon"))] + [
        (f"shot_{i:02}", url) for i, url in enumerate(app.get("screenshots") or [], 1)]
    for prefix, url in entries:
        if not url or url in media:
            continue
        temp, ext = image_asset(url, folder)
        info = digest(temp)
        if info["sha256"] in media_digests:
            media[url] = media_digests[info["sha256"]]
            temp.unlink()
            continue
        filename = prefix + ext
        temp.rename(folder / filename)
        files[filename] = info
        media_digests[info["sha256"]] = filename
        media[url] = filename
    source = folder / "SOURCES.txt"
    tag = item["source_url"].split("/releases/download/", 1)[1].split("/", 1)[0]
    source.write_text(
        "VitaForge - preserved by PSVitaAlive\n"
        "Original developer: josephinoo\n"
        f"Original binary: {item['source_url']}\n"
        f"Corresponding source: https://github.com/josephinoo/vitaForge/tree/{tag}\n"
        f"Source archive: https://github.com/josephinoo/vitaForge/archive/refs/tags/{tag}.tar.gz\n"
        + "".join(f"{filename}: {url}\n" for url, filename in media.items()),
        encoding="utf-8")
    files[source.name] = digest(source)
    return files, media


def require_owner(md, owner):
    if not item_owned_by_account(md, owner)[0]:
        raise Deferred("PENDING_MANUAL", "Item ownership not confirmed")


def verify_remote(identifier, name, info, md, folder):
    remote = existing_file(md, name)
    if remote is None:
        raise Deferred("VERIFYING", "Checkpointed file not visible; no duplicate PUT")
    if str(remote.get("size")) != str(info["size"]) or remote.get("md5", "").lower() != info["md5"]:
        raise Deferred("PENDING_MANUAL", "Remote filename/checksum conflict")
    target = folder / "public-verification.tmp"
    size, _, sha = stream_download(public_url(identifier, name), target, info["size"], archive=True)
    if size != info["size"] or sha != info["sha256"]:
        raise Deferred("PENDING_MANUAL", "Public bytes differ from source")
    target.unlink()


def put_file(identifier, name, folder, creds, metadata=None):
    import internetarchive
    kwargs = {"key": name, "access_key": creds[0], "secret_key": creds[1],
              "verify": True, "retries": 0, "queue_derive": False,
              "verbose": False, "request_kwargs": {"timeout": 110}}
    if metadata is not None:
        kwargs["metadata"] = metadata
    try:
        response = internetarchive.get_item(identifier).upload_file(str(folder / name), **kwargs)
        if getattr(response, "status_code", None) not in (200, 201, 204):
            raise ValueError()
    except Exception:
        raise Deferred("UPLOAD_RESULT_UNCERTAIN", "PUT may have completed; checkpoint retained") from None


def publish_complete(root, app, raw, item, files, media, job):
    path = root / "apps" / (PILOT + ".json")
    current = json.loads(path.read_text("utf-8"))
    if current != raw:
        raise Deferred("PENDING_MANUAL", "Canonical record changed during preservation")
    link, _ = select_current_download(app["links"])
    link["url"] = public_url(item["archive_identifier"], expected_filename(item))
    if app.get("icon") in media:
        app["icon"] = public_url(item["archive_identifier"], media[app["icon"]])
    app["screenshots"] = [public_url(item["archive_identifier"], media[u]) if u in media else u
                          for u in app.get("screenshots", [])]
    save_canonical(path, app, "tid" in raw and "title_id" not in raw)
    with (root / LOG).open("a", newline="", encoding="utf-8") as f:
        csv.writer(f).writerow([PILOT, item["archive_identifier"], "ok",
                               ";".join(files), "",
                               "https://archive.org/details/" + item["archive_identifier"]])
    job["status"] = "PUBLISHED_VERIFIED"
    job["completed_at"] = now_utc()
    (root / STATE).write_text(json.dumps(job, indent=2, ensure_ascii=False) + "\n", "utf-8")
    git_publish(root, [str(path.relative_to(root)), str(LOG), str(STATE)],
                "chore: publish verified VitaForge preservation item", validate=True)


def validate_job(job, app, item, expected_sha=PILOT_SHA256):
    """Validate old and new checkpoints before using their saved digests."""
    files, media, attempted = job.get("files"), job.get("media"), job.get("attempted")
    if (not isinstance(files, dict) or not isinstance(media, dict)
            or not isinstance(attempted, list)
            or any(not isinstance(n, str) for n in attempted)
            or len(set(attempted)) != len(attempted)
            or not set(attempted) <= set(files)):
        raise Deferred("PENDING_MANUAL", "Invalid creation checkpoint manifest")
    vpk = expected_filename(item)
    expected_urls = {u for u in [app.get("icon"), *(app.get("screenshots") or [])] if u}
    existing_item = job.get("existing_item") is True
    expected_files = {vpk} if existing_item else {vpk, "SOURCES.txt", *media.values()}
    if (job.get("source_url") != item["source_url"]
            or not set(media) <= expected_urls
            or (existing_item and media)
            or any(not isinstance(n, str) or not re.fullmatch(r"(?:icon0|shot_[0-9]{2})\.(?:png|jpg|webp)", n)
                   for n in media.values())
            or set(files) != expected_files):
        raise Deferred("PENDING_MANUAL", "Creation checkpoint does not match current source")
    for name, info in files.items():
        if (not isinstance(info, dict) or type(info.get("size")) is not int
                or not 0 < info["size"] <= (HARD_MAX_FILE if name == vpk else MAX_MEDIA)
                or not isinstance(info.get("md5"), str)
                or not re.fullmatch(r"[0-9a-f]{32}", info["md5"])
                or not isinstance(info.get("sha256"), str)
                or not re.fullmatch(r"[0-9a-f]{64}", info["sha256"])):
            raise Deferred("PENDING_MANUAL", "Invalid creation checkpoint digest")
    if files[vpk]["size"] != item["size_bytes"] or files[vpk]["sha256"] != expected_sha:
        raise Deferred("PENDING_MANUAL", "Checkpoint VPK differs from approved release")
    return files, media


def creation_metadata(app):
    description = html.escape(app.get("long_description") or app.get("description") or "")
    description += '<br><br>Preserved by <a href="https://vegettosan.github.io/PSVitaAlive/">PSVitaAlive</a>.'
    return {"title": app["name"], "creator": "josephinoo",
            "description": description, "mediatype": "software",
            "subject": ["PS Vita", "Homebrew", "PSVitaAlive", "VitaForge"],
            "date": app.get("version_date"), "source": "https://github.com/josephinoo/vitaForge"}


def wait_owned_item(identifier, owner, *, fetch=None, sleep=None):
    """Only the first creation needs to wait for ownership, not file visibility."""
    fetch = fetch or lookup
    sleep = sleep or time.sleep
    for delay in (0, 4, 8, 16, 24):
        if delay:
            sleep(delay)
        md = fetch(identifier)
        if md is None:
            continue
        # A temporarily incomplete uploader field is not proof of ownership.
        uploader = md.get("metadata", {}).get("uploader")
        if not isinstance(uploader, str) or not uploader.strip():
            continue
        require_owner(md, owner)
        return md
    raise Deferred("VERIFYING", "Item ownership not visible yet; remaining files stay pending")


def resume_owned_item(identifier, owner, job, *, fetch=None, sleep=None, now=None):
    """Aged uncertain first PUTs need explicit review, not repeated PUTs.
    
    Every later run may still recover automatically if ownership becomes
    visible. Never reset a checkpoint or choose a different identifier.
    """
    fetch = fetch or lookup
    now = now or datetime.now(timezone.utc)
    try:
        created = datetime.fromisoformat(job["created_at"])
        stale = created.tzinfo is not None and (now - created).total_seconds() >= 7200
    except (KeyError, TypeError, ValueError):
        stale = False
    if not stale:
        return wait_owned_item(identifier, owner, fetch=fetch, sleep=sleep)
    md = fetch(identifier)
    uploader = md.get("metadata", {}).get("uploader") if md else None
    if not isinstance(uploader, str) or not uploader.strip():
        raise Deferred("UPLOAD_REVIEW_REQUIRED",
                       "First PUT checkpoint is over 2h old; ownership still unconfirmed. "
                       "Check the original item and upload/task history; no repeat PUT.")
    require_owner(md, owner)
    return md


def transfer_batch(root, app, identifier, files, folder, job, creds,
                   *, fetch=None, checkpoint=None, upload=None, sleep=None, metadata_factory=creation_metadata,
                   existing_item=False):
    """Send never-attempted files; do not wait for public verification per PUT.

    Each PUT still has its own durable intent. An uncertain PUT is never
    retried automatically, and stops this transfer phase.
    """
    fetch = fetch or lookup
    checkpoint = checkpoint or persist
    upload = upload or put_file
    owner = creds[2]
    for name in files:
        if name in job["attempted"]:
            print(f"Creation transfer: {name} previously attempted; no repeat PUT", flush=True)
            continue
        create = not existing_item and not job["attempted"]
        if create:
            if fetch(identifier) is not None:
                raise Deferred("PENDING_MANUAL", "Identifier became occupied")
            md = None
        else:
            md = wait_owned_item(identifier, owner, fetch=fetch, sleep=sleep)
            if existing_file(md, name) is not None:
                raise Deferred("PENDING_MANUAL", f"Unplanned existing remote filename: {name}")
        job["attempted"].append(name)
        checkpoint(root, job)
        upload(identifier, name, folder, creds, metadata_factory(app) if create else None)
        print(f"Creation transfer: {name} accepted", flush=True)


def verify_batch(identifier, files, folder, job, owner, *, fetch=None, verify=None):
    """Read all files using a shared manifest; report all pending filenames."""
    fetch = fetch or lookup
    verify = verify or verify_remote
    md = fetch(identifier)
    if md is None:
        raise Deferred("VERIFYING", "Item not visible yet; all attempted files protected")
    require_owner(md, owner)
    pending = []
    for name, info in files.items():
        remote = existing_file(md, name)
        if name not in job["attempted"]:
            if remote is not None:
                raise Deferred("PENDING_MANUAL", f"Unplanned existing remote filename: {name}")
            pending.append(name)
            continue
        if remote is None or not remote.get("md5") or remote.get("size") is None:
            pending.append(name)
            continue
        try:
            verify(identifier, name, info, md, folder)
        except Deferred as exc:
            if exc.status not in {"VERIFYING", "WAITING_ARCHIVE"}:
                raise
            pending.append(name)
            continue
        print(f"Creation verification: {name} verified", flush=True)
    if pending:
        raise Deferred("VERIFYING", "Awaiting public verification: " + ", ".join(pending))


def run_pilot(root, creds):
    raw = json.loads((root / "apps" / (PILOT + ".json")).read_text("utf-8"))
    app = to_v1(raw)
    job = load_job(root)
    if job.get("status") == "PUBLISHED_VERIFIED":
        return "ALREADY_PUBLISHED"
    if policy_entry(load_policy(root), PILOT).get("enabled") is not True:
        raise Deferred("EXCLUDED", "Existing exclusion policy")
    if app.get("id") != PILOT or app.get("title_id") != "VITAFORGE":
        raise Deferred("PENDING_MANUAL", "Pilot identity mismatch")
    if sum(to_v1(json.loads(p.read_text("utf-8"))).get("title_id", "").upper() == "VITAFORGE"
           for p in (root / "apps").glob("*.json")) != 1:
        raise Deferred("PENDING_MANUAL", "Duplicate pilot Title ID")
    if archive_hints(app, upload_map(root / LOG)):
        raise Deferred("PENDING_MANUAL", "Existing archive reference; no new item")
    asset, reason = catalog_current_asset(app)
    if asset is None:
        raise Deferred("SOURCE_REVIEW", reason)
    if asset["version"] != "0.1.15":
        raise Deferred("PENDING_MANUAL", "Pilot is pinned to reviewed release 0.1.15")
    identifier = job.get("identifier") if job else select_destination(
        PILOT, creds[2], title_id=app["title_id"],
        search=lambda owner: search_pilot(owner, PILOT, app["name"], title_id=app["title_id"]))
    if identifier not in recognized_identifier_options(PILOT, app["title_id"]):
        raise Deferred("PENDING_MANUAL", "Invalid creation checkpoint identifier")
    item = {"app_id": PILOT, "version": asset["version"], "source_url": asset["url"],
            "size_bytes": 6353031, "archive_identifier": identifier}  # pinned official VitaForge bytes
    if job:
        files, media = validate_job(job, app, item)
        # Already-attempted files are reconciled from saved digests. Do not
        # depend on upstream availability once every PUT has been attempted.
        if set(job["attempted"]) == set(files):
            with tempfile.TemporaryDirectory(prefix="psva_create_verify_") as td:
                verify_batch(identifier, files, Path(td), job, creds[2])
            publish_complete(root, app, raw, item, files, media, job)
            return "PUBLISHED_VERIFIED"
        if job["attempted"]:
            wait_owned_item(identifier, creds[2])
    with tempfile.TemporaryDirectory(prefix="psva_create_") as td:
        folder = Path(td)
        staged_files, staged_media = stage(app, item, folder)
        if job:
            if files != staged_files or media != staged_media:
                raise Deferred("PENDING_MANUAL", "Source payload changed since checkpoint")
        else:
            identifier = select_destination(
                PILOT, creds[2], title_id=app["title_id"],
                search=lambda owner: search_pilot(owner, PILOT, app["name"], title_id=app["title_id"]))
            item["archive_identifier"] = identifier
            files, media = staged_files, staged_media
            job = {"identifier": identifier, "source_url": asset["url"],
                   "files": files, "media": media, "attempted": [],
                   "status": "CREATING", "created_at": now_utc()}
        transfer_batch(root, app, identifier, files, folder, job, creds)
        # Separate verification phase: no public checks between transfers.
        verify_batch(identifier, files, folder, job, creds[2])
        publish_complete(root, app, raw, item, files, media, job)
    return "PUBLISHED_VERIFIED"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=ROOT)
    p.add_argument("--execute", action="store_true")
    p.add_argument("--report", type=Path, default=Path("archive-batch-report/new-items.json"))
    args = p.parse_args()
    root = args.root.resolve()
    rows = inventory(root)
    report = {"inventory": rows, "counts": dict(Counter(r["status"] for r in rows)),
              "pilot": PILOT, "status": "PREVIEW", "mode": "EXECUTE" if args.execute else "DRY_RUN"}
    if args.execute:
        creds = tuple(os.environ.get(k, "") for k in ("IA_ACCESS_KEY", "IA_SECRET_KEY", "IA_EXPECTED_UPLOADER"))
        if (os.environ.get("GITHUB_REPOSITORY") != "VegettoSan/PSVitaAlive"
                or os.environ.get("GITHUB_REF") != "refs/heads/main" or not all(creds)):
            p.error("Official main and configured secrets required")
        try:
            report["status"] = run_pilot(root, creds)
        except Deferred as exc:
            report.update(status=exc.status, detail=exc.reason)
        except Exception:
            report.update(status="PENDING_MANUAL", detail="Unexpected pilot error; checkpoint retained")
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", "utf-8")
    summary = f"New Archive.org items: VitaForge — {report['status']}; inventory: {report['counts']}"
    print(summary, flush=True)
    if report.get("detail"):
        print("Pilot detail: " + report["detail"], flush=True)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as f:
            f.write("## " + summary + "\n")
            if report.get("detail"):
                f.write(report["detail"] + "\n")
    return 1 if report["status"] == "CATALOG_PUSH_BLOCKED" else 0


if __name__ == "__main__":
    raise SystemExit(main())
