#!/usr/bin/env python3
"""Bounded automatic initial preservation for canonical GitHub releases.

The original VitaForge checkpoint stays untouched. All transfers reuse the
tested per-file checkpoint and batched verification functions. Other apps
are selected independently, without waiting for any other app to publish.
"""
from __future__ import annotations

import argparse
import csv
import html
import json
import os
import re
import struct
import time
import tempfile
import zipfile
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path
from urllib.parse import unquote, urlparse, quote

import requests

from scripts import archive_item_creation as initial
from scripts.archive_backup_batch import (
    ROOT, Deferred, HARD_MAX_FILE, download_source, expected_filename,
    official_asset_metadata,
    git_publish, load_policy, policy_entry, now_utc, public_url, save_canonical, stream_download,
)
from scripts.archive_backup_batch_preview import catalog_current_asset, upload_map
from scripts.archive_media_backup import resolve_image, safe_media_url, catalog_artwork_provider, category_fallback_artwork
from scripts.catalog_schema_v2 import to_v1
from scripts.sync_release_updates import select_current_download, normalized_repo, app_repositories, newer_version

LOG = initial.LOG
STATE_DIR = Path("data/archive_new_item_jobs")
APPROVED = {
    "tntv": {
        "title_id": "NTET00001", "name": "TNTV - The New Tetris", "search_title": "TNTV",
        "version": "1.05", "repo": "T64NCollection/TNTV", "creator": "T64NCollection",
        "tag": "v1.05", "asset": "TNTV_v1.05.vpk", "size": 746058,
        "sha256": "cb299a5fe87660da4f4879a41b717333f61216ec6236d727f14c9f817719ca0f",
    },
    "vitatwitch": {
        "title_id": "VTWI00001", "name": "VitaTwitch", "search_title": "VitaTwitch",
        "version": "1.32", "repo": "Dexlei/VitaTwitch", "creator": "Dexlei",
        "tag": "v1.32", "asset": "VitaTwitch.vpk", "size": 2221609,
        "sha256": "bffce9ac4a96c30cb4b2e9125edc279ae467e80b1c4257bc5f3e54b037d91c1e",
    },
    "mofa-vita": {
        "title_id": "KNIF00540", "name": "mofa-vita - Witch on the Holy Night", "search_title": "mofa-vita",
        "version": "1.20", "repo": "ATSPwang618/mofa-vita", "creator": "ATSPwang618, SpriteLisen, DeQxJ00",
        "tag": "1.20", "asset": "mofa-vita-1.20.vpk", "size": 4938904,
        "sha256": "06a0701c21f5ddccc3570359f10c4a77f86278789fed8c545e441dc9fc43d402",
    },
    "supertuxkart-vita": {
        "title_id": "STKV00001", "name": "SuperTuxKart Vita", "search_title": "SuperTuxKart Vita",
        "version": "1.02", "repo": "edgarlugo/stk-code", "creator": "edgarlugo, Rinnegatamante, SuperTuxKart contributors",
        "tag": "vita-1.02", "asset": "supertuxkart.vpk", "size": 12251364,
        "sha256": "d2359fd4bf98d4dca75d31014f5f2a76bfb7d07f782023453d9b4a85e790a74d",
    },
}
MAX_NEW = 6
MAX_RESUME = 8  # per-run checks, not a cap on outstanding jobs
MAX_VPK_BYTES = 400 * 1024 * 1024  # separate budget per lane
AUTO_SECONDS = 24 * 60
RESUME_SECONDS = 10 * 60
MAX_PREFLIGHT = 20
STOP_BATCH = {"CATALOG_PUSH_BLOCKED", "BATCH_ABORTED"}


def source_url(spec):
    return spec.get("url") or f"https://github.com/{spec['repo']}/releases/download/{spec['tag']}/{spec['asset']}"


def check_candidate(app, app_id, spec, counts):
    if (app.get("id") != app_id or app.get("title_id") != spec["title_id"]
            or app.get("name") != spec["name"] or app.get("status") not in {"Verified", "Legacy"}
            or counts[spec["title_id"].upper()] != 1):
        raise Deferred("PENDING_MANUAL", "App identity/status or Title ID conflict")
    asset, reason = catalog_current_asset(app)
    if asset is None:
        raise Deferred("SOURCE_REVIEW", reason)
    if (asset["version"] != spec["version"] or asset["url"] != source_url(spec)
            ):
        raise Deferred("PENDING_MANUAL", "Current release differs from reviewed release")
    return asset


def source_artwork(url, spec):
    if not safe_media_url(url):
        return False
    u = urlparse(url)
    if u.query or u.fragment or not u.path.lower().startswith("/" + spec["repo"].lower() + "/"):
        return False
    if u.hostname == "raw.githubusercontent.com":
        return True
    # Official release artwork from the SAME upstream repo; the existing
    # bounded image downloader independently validates every redirect/format.
    return (u.hostname == "github.com"
            and len([p for p in u.path.split("/") if p]) == 6
            and u.path.split("/")[3:5] == ["releases", "download"]
            and u.path.lower().endswith((".png", ".jpg", ".jpeg", ".webp")))


def automatic_identity(app, app_id, counts):
    """Local eligibility; never consult a guessed latest release."""
    if (not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", app_id)
            or app.get("id") != app_id or app.get("status") not in {"Verified", "Legacy", "Archive"}):
        raise Deferred("SOURCE_REVIEW", "Unsupported app identity or status")
    tid = app.get("title_id")
    if not isinstance(tid, str) or not tid or counts[tid.upper()] != 1:
        raise Deferred("PENDING_MANUAL", "Missing or duplicate Title ID")
    asset, reason = catalog_current_asset(app)
    if asset is None:
        raise Deferred("SOURCE_REVIEW", reason)
    expected_filename({"app_id": app_id, "version": asset["version"]})
    parts = [unquote(p) for p in urlparse(asset["url"]).path.split("/") if p]
    repo = normalized_repo(asset["url"])
    if len(parts) != 6 or not repo or "/".join(parts[:2]).lower() != repo:
        raise Deferred("SOURCE_REVIEW", "Unsupported GitHub asset identity")
    name = app.get("name")
    if not isinstance(name, str) or not name.strip():
        raise Deferred("SOURCE_REVIEW", "Missing application name")
    title = initial.safe_search_title(name)
    if not title:
        raise Deferred("SOURCE_REVIEW", "Title requires safe account-search normalization")
    return {"automatic": True, "title_id": tid, "name": name, "search_title": title,
            "version": asset["version"], "repo": "/".join(parts[:2]), "tag": parts[4],
            "asset": parts[5], "url": asset["url"]}


def author_credit(root, app):
    authors = app.get("author_ids")
    if not isinstance(authors, list) or not authors:
        raise Deferred("SOURCE_REVIEW", "Missing canonical author profiles")
    names = []
    for aid in authors:
        if not isinstance(aid, str) or not re.fullmatch(r"[a-zA-Z0-9_.-]+", aid) or aid in {".", ".."}:
            raise Deferred("SOURCE_REVIEW", "Invalid author ID")
        path = root / "authors" / (aid + ".json")
        if not path.is_file():
            raise Deferred("SOURCE_REVIEW", "Missing canonical author profile")
        author = to_v1(json.loads(path.read_text("utf-8")))
        name = author.get("name")
        if not isinstance(name, str) or not name.strip():
            raise Deferred("SOURCE_REVIEW", "Missing author name")
        names.append(name)
    return ", ".join(dict.fromkeys(names))


def artwork_download_url(url, spec):
    """Resolve canonical upstream and narrowly reviewed catalog artwork; keep provenance."""
    if not spec.get("automatic"):
        return url if source_artwork(url, spec) else None
    if not safe_media_url(url):
        return None
    if catalog_artwork_provider(url):
        return url
    u = urlparse(url)
    repos = (spec["repo"].lower(), "vegettosan/psvitaalive")
    if not any(u.path.lower().startswith("/" + repo + "/") for repo in repos):
        return None
    if u.hostname == "github.com" and u.query == "raw=true":
        parts = u.path.split("/")
        if len(parts) >= 6 and parts[3] == "blob":
            return "https://raw.githubusercontent.com/" + "/".join(parts[1:3] + parts[4:])
        return None
    if source_artwork(url, spec):
        return url
    if u.hostname == "raw.githubusercontent.com" and not u.query and not u.fragment:
        return url
    return None


def read_vpk_title_id(path):
    """Read and validate the embedded Title ID without extracting archive entries."""
    try:
        with zipfile.ZipFile(path) as z:
            if z.namelist().count("sce_sys/param.sfo") != 1 or z.namelist().count("eboot.bin") != 1:
                raise ValueError()
            entry = z.getinfo("sce_sys/param.sfo")
            if not 20 <= entry.file_size <= 65536:
                raise ValueError()
            with z.open(entry) as src:
                data = src.read(65537)
        if len(data) != entry.file_size or data[:4] != b"\x00PSF":
            raise ValueError()
        _, _, keys, values, count = struct.unpack_from("<4sIIII", data)
        if not 0 < count <= 512 or not 20 + count * 16 <= keys <= values <= len(data):
            raise ValueError()
        ids = []
        for i in range(count):
            keyoff, fmt, length, maximum, offset = struct.unpack_from("<HHIII", data, 20 + i*16)
            start = keys + keyoff
            if not keys <= start < values:
                raise ValueError()
            end = data.find(b"\x00", start, values)
            if end < 0:
                raise ValueError()
            if data[start:end] != b"TITLE_ID":
                continue
            if fmt != 0x0204 or not 1 <= length <= maximum or values + offset + length > len(data):
                raise ValueError()
            ids.append(data[values+offset:values+offset+length].rstrip(b"\x00").decode("ascii"))
        if (len(ids) != 1
                or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,31}", ids[0])):
            raise ValueError()
        return ids[0]
    except (ValueError, UnicodeError, struct.error, OSError, RuntimeError, zipfile.BadZipFile, NotImplementedError):
        raise Deferred("PENDING_MANUAL", "VPK Title ID/structure does not match canonical record") from None


def validate_vpk_title(path, expected):
    if read_vpk_title_id(path).upper() != expected.upper():
        raise Deferred("PENDING_MANUAL", "VPK Title ID/structure does not match canonical record")


def verify_archive_search_vpks(identifier, entries, other_title_id, *, download=None):
    """Bounded read-only fallback for an owned, canonically indexed search hit."""
    if download is None:
        download = stream_download
    per_file = 32 * 1024 * 1024
    if not 1 <= len(entries) <= 8:
        return False
    different_target = other_title_id.startswith("!different:")
    expected_title_id = other_title_id.split(":", 1)[1] if different_target else other_title_id
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,31}", expected_title_id):
        return False
    observed_title_ids = set()
    files = {}
    for row in entries:
        name, size, md5 = row.get("name"), str(row.get("size")), row.get("md5")
        if (not isinstance(name, str) or not re.fullmatch(r"[^/\\\x00-\x1f]+\.vpk", name, re.I)
                or name.casefold() in files or not re.fullmatch(r"[0-9]{1,10}", size)
                or not 0 < int(size) <= per_file
                or not isinstance(md5, str) or not re.fullmatch(r"[0-9a-fA-F]{32}", md5)):
            return False
        files[name.casefold()] = (name, int(size), md5.lower())
    if sum(size for _, size, _ in files.values()) > 96 * 1024 * 1024:
        return False
    deadline = time.monotonic() + 45
    try:
        with tempfile.TemporaryDirectory(prefix="owned-vpk-identity-") as folder:
            local = Path(folder) / "asset.vpk"
            for name, size, md5 in files.values():
                got_size, got_md5, _ = download(public_url(identifier, name), local, size,
                                                archive=True, deadline=deadline)
                if (got_size, got_md5) != (size, md5):
                    return False
                actual_title_id = read_vpk_title_id(local).upper()
                if different_target:
                    if actual_title_id == expected_title_id.upper():
                        return False
                    observed_title_ids.add(actual_title_id)
                elif actual_title_id != expected_title_id.upper():
                    return False
    except (Deferred, OSError):
        return False
    # A multi-version item is considered one distinct package only when all
    # of its VPKs agree on the same non-target Title ID.
    return not different_target or len(observed_title_ids) == 1


def first_upload_rollover(job, identity, app_id, *, now=None):
    """Retain every uncertain first upload while safely advancing a newer VPK."""
    saved = job.get("source_spec")
    if (job.get("status") != "CREATING" or not isinstance(saved, dict)
            or saved.get("automatic") is not True
            or saved.get("title_id") != identity["title_id"]
            or str(saved.get("repo", "")).casefold() != identity["repo"].casefold()
            or not newer_version(saved.get("version"), identity["version"])
            or not newer_version(saved.get("tag"), identity["tag"])
            or saved.get("url") != job.get("source_url")
            or normalized_repo(str(saved.get("url", ""))) != identity["repo"].casefold()
            or saved.get("url") == identity["url"]):
        return None
    try:
        created = datetime.fromisoformat(job["created_at"])
        if created.tzinfo is None or ((now or datetime.now(timezone.utc)) - created).total_seconds() < 7200:
            return None
        old_name = expected_filename({"app_id": app_id, "version": saved["version"]})
        new_name = expected_filename({"app_id": app_id, "version": identity["version"]})
        attempted = job.get("attempted")
        # The VPK and optional SOURCES.txt may both have uncertain PUTs.
        # Never roll over unknown filenames or a name reused by the new VPK.
        if (not isinstance(attempted, list) or old_name not in attempted
                or len(set(attempted)) != len(attempted)
                or any(n not in {old_name, "SOURCES.txt"} for n in attempted)
                or old_name.casefold() == new_name.casefold()):
            return None
        prior = job.get("previous_first_uploads", {})
        if not isinstance(prior, dict) or any(
                n.casefold() in {old_name.casefold(), new_name.casefold()} for n in prior):
            return None
        retained = dict(prior)
        for name in attempted:
            info = job["files"][name]
            if (not isinstance(info, dict) or type(info.get("size")) is not int
                    or not 0 < info["size"] <= (HARD_MAX_FILE if name == old_name else initial.MAX_MEDIA)
                    or not re.fullmatch(r"[0-9a-f]{32}", str(info.get("md5", "")))
                    or not re.fullmatch(r"[0-9a-f]{64}", str(info.get("sha256", "")))):
                return None
            if name == old_name and (info["size"] != saved["size"]
                                     or info["sha256"] != saved["sha256"]):
                return None
            retained[name] = {k: info[k] for k in ("size", "md5", "sha256")}
        return retained
    except (Deferred, KeyError, TypeError, ValueError):
        return None


def rolled_item_exists(identifier, owner, old_uploads, new_files, folder):
    """Reuse only our item after verifying the previous VPK and every visible old PUT."""
    public = initial.lookup(identifier)
    if public is None:
        return False
    initial.require_owner(public, owner)
    if any(initial.existing_file(public, name) is not None for name in new_files):
        raise Deferred("PENDING_MANUAL", "New manifest would overwrite an existing Archive filename")
    verified_old_vpk = False
    for name, info in old_uploads.items():
        if initial.existing_file(public, name) is not None:
            initial.verify_remote(identifier, name, info, public, folder)
            if name.casefold().endswith(".vpk"):
                verified_old_vpk = True
    if not verified_old_vpk:
        raise Deferred("WAITING_ARCHIVE", "Reserved item exists but previous VPK is not publicly verifiable")
    return True


def auto_spec(root, app, app_id, counts, job=None):
    identity = automatic_identity(app, app_id, counts)
    if job:
        saved = job.get("source_spec")
        # Earlier checkpoints stored an ASCII-only search phrase. It was
        # never package identity. Accept exactly that historical derivation
        # without changing the pinned spec, asset, digest or destination.
        legacy = re.sub(r"[^A-Za-z0-9 ._()-]", " ", identity["name"]).strip()[:100].strip()
        compatible = dict(identity)
        if isinstance(saved, dict) and legacy and saved.get("search_title") == legacy:
            compatible["search_title"] = legacy
        if (not isinstance(saved, dict) or any(saved.get(k) != v for k, v in compatible.items())
                or type(saved.get("size")) is not int or not 0 < saved["size"] <= HARD_MAX_FILE
                or not isinstance(saved.get("sha256"), str) or not re.fullmatch(r"[0-9a-f]{64}", saved["sha256"])
                or not isinstance(saved.get("creator"), str) or not saved["creator"].strip()):
            if first_upload_rollover(job, identity, app_id) is None:
                raise Deferred("PENDING_MANUAL", "Automatic checkpoint source identity changed")
        else:
            return dict(saved)
    size, sha = official_asset_metadata({"source_url": identity["url"]})
    if not 0 < size <= HARD_MAX_FILE:
        raise Deferred("TOO_LARGE_PENDING", "Official VPK exceeds limit")
    spec = dict(identity, size=size, sha256=sha, creator=author_credit(root, app))
    if app.get("source_name") == "Orbit":
        # Apply the existing preservation exclusion policy, not a second MIT-only gate.
        # A receipt pins the package identity; it is not a grant of copyright.
        from scripts.orbit_auto_selection import RECEIPTS
        receipt_path = root / RECEIPTS / (app_id + ".json")
        if receipt_path.is_file():
            try:
                receipt = json.loads(receipt_path.read_text("utf-8"))
                expected = receipt.get("sha256")
                if (receipt.get("schema_version") != 1 or receipt.get("app_id") != app_id
                        or str(receipt.get("repo", "")).casefold() != identity["repo"].casefold()
                        or not isinstance(expected, str) or not re.fullmatch(r"[0-9a-f]{64}", expected)):
                    raise ValueError("Automatic import receipt identity or digest mismatch")
                if receipt.get("tag") == identity["tag"]:
                    if sha and sha != expected:
                        raise ValueError("Automatic import receipt identity or digest mismatch")
                    spec["sha256"] = expected
                    if isinstance(receipt.get("license_notice"), str) and receipt["license_notice"].strip():
                        spec["license_notice"] = receipt["license_notice"]
                elif (receipt.get("candidate_key") != app.get("source_id")
                        or not re.fullmatch(r"gh:\d+", str(receipt.get("candidate_key", "")))
                        or not newer_version(receipt.get("tag"), identity["tag"])):
                    raise ValueError("Automatic import receipt identity or digest mismatch")
                # A same-project older import receipt is provenance, not the
                # current release checksum or license notice.
            except (ValueError, OSError, KeyError) as exc:
                raise Deferred("SOURCE_REVIEW", str(exc)) from None
        else:
            # Keep the original reviewed pilot's notice, when present.
            from scripts.import_orbit_discoveries import reviewed_license
            try:
                spec["license_notice"] = reviewed_license(root, app_id, identity["repo"], identity["tag"])
            except Exception:
                pass
    # Artwork is optional. Unsupported image hosts must not prevent preserving
    # an otherwise verified VPK; stage() records omitted artwork in SOURCES.txt.
    return spec


def stage(app, item, folder, spec, *, root=ROOT):
    name = expected_filename(item)
    target = folder / name
    md5, sha = download_source(item, target, max_file=HARD_MAX_FILE)
    if spec["sha256"] is not None and sha != spec["sha256"]:
        raise Deferred("PENDING_MANUAL", "Official GitHub VPK SHA-256 mismatch")
    if spec.get("automatic"):
        validate_vpk_title(target, spec["title_id"])
        # Older GitHub releases may have no official hash; pin the measured
        # SHA-256 before any PUT, after real size and VPK identity checks.
        spec["sha256"] = sha
    try:
        with zipfile.ZipFile(target) as z:
            if "sce_sys/param.sfo" not in z.namelist() or "eboot.bin" not in z.namelist():
                raise ValueError()
    except (ValueError, zipfile.BadZipFile):
        raise Deferred("PENDING_MANUAL", "Source is not a complete VPK") from None
    files = {name: {"size": item["size_bytes"], "md5": md5, "sha256": sha}}
    media, by_hash, skipped_artwork = {}, {}, []
    entries = [("icon0", app.get("icon"))] + [
        (f"shot_{i:02}", u) for i, u in enumerate(app.get("screenshots") or [], 1)]
    if len(entries) > 6:
        raise Deferred("PENDING_MANUAL", "Too many screenshots")
    for prefix, url in entries:
        if not url or url in media or category_fallback_artwork(url):
            continue
        download_url = artwork_download_url(url, spec)
        if download_url is None:
            skipped_artwork.append(url)
            continue
        local = folder / "artwork.tmp"
        try:
            info, ext = resolve_image(root, app['id'], url, local, download_url=download_url)
        except Deferred:
            # A failed optional image is not a reason to lose the verified VPK.
            skipped_artwork.append(url)
            if local.exists():
                local.unlink()
            continue
        if info["sha256"] in by_hash:
            media[url] = by_hash[info["sha256"]]
            local.unlink()
            continue
        filename = prefix + ext
        local.rename(folder / filename)
        files[filename] = info
        by_hash[info["sha256"]] = filename
        media[url] = filename
    repo = "https://github.com/" + spec["repo"]
    source = folder / "SOURCES.txt"
    source.write_text(
        f"{app['name']} - preserved by PSVitaAlive\n"
        f"Original developer: {spec['creator']}\n"
        f"Original binary: {item['source_url']}\n"
        f"Upstream release: {repo}/releases/tag/{spec['tag']}\n"
        f"Upstream source: {repo}/tree/{spec['tag']}\n"
        + "".join(f"{filename}: {url}\n" for url, filename in media.items())
        + "".join(f"Artwork not mirrored (optional): {url}\n" for url in skipped_artwork)
        + ("\nOriginal license notice:\n" + spec["license_notice"] + "\n" if spec.get("license_notice") else ""), "utf-8")
    files[source.name] = initial.digest(source)
    return files, media


def metadata(app, spec):
    return {"title": app["name"], "creator": spec["creator"],
            "description": html.escape(app.get("long_description") or app.get("description") or "")
            + '<br><br>Preserved by <a href="https://vegettosan.github.io/PSVitaAlive/">PSVitaAlive</a>.',
            "mediatype": "software", "subject": ["PS Vita", "Homebrew", "PSVitaAlive", spec["search_title"]],
            "date": app.get("version_date"), "source": "https://github.com/" + spec["repo"]}


def job_path(app_id):
    if app_id == initial.PILOT or not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", app_id):
        raise Deferred("PENDING_MANUAL", "Invalid or reserved app checkpoint identity")
    return STATE_DIR / (app_id + ".json")


def read_job(root, app_id):
    path = root / job_path(app_id)
    if not path.exists():
        return {}
    job = json.loads(path.read_text("utf-8"))
    if not isinstance(job, dict) or job.get("app_id") != app_id:
        raise Deferred("PENDING_MANUAL", "Invalid batch checkpoint")
    return job


def write_job(root, app_id, job):
    path = root / job_path(app_id)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(job, ensure_ascii=False, indent=2) + "\n", "utf-8")


def checkpoint(root, app_id, job):
    write_job(root, app_id, job)
    git_publish(root, [str(job_path(app_id))], f"chore: checkpoint initial preservation for {app_id}", validate=False)


def publish(root, path, raw, app, item, files, media, job):
    app_id = item["app_id"]
    identifier = item["archive_identifier"]
    if json.loads(path.read_text("utf-8")) != raw:
        raise Deferred("PENDING_MANUAL", "Canonical record changed")
    linked = initial.archive_link_candidates(app)
    if linked["vpk"] and linked["vpk"] != {identifier}:
        raise Deferred("PENDING_MANUAL", "A different Archive.org VPK item appeared during publication")
    link, _ = select_current_download(app["links"])
    if not link or link["url"] != item["source_url"]:
        raise Deferred("PENDING_MANUAL", "Primary source changed")
    link["url"] = public_url(identifier, expected_filename(item))
    if app.get("icon") in media and not category_fallback_artwork(app.get("icon")):
        app["icon"] = public_url(identifier, media[app["icon"]])
    app["screenshots"] = [public_url(identifier, media[u]) if u in media else u
                          for u in app.get("screenshots", [])]
    save_canonical(path, app, "tid" in raw and "title_id" not in raw)
    with (root / LOG).open("a", newline="", encoding="utf-8") as f:
        csv.writer(f).writerow([app_id, identifier, "ok", ";".join(files), "",
                               "https://archive.org/details/" + identifier])
    job.update(status="PUBLISHED_VERIFIED", completed_at=now_utc())
    write_job(root, app_id, job)
    git_publish(root, [str(path.relative_to(root)), str(LOG), str(job_path(app_id))],
                f"chore: publish verified initial preservation for {app_id}", validate=True)


def reserved_identifiers(root, app_id):
    """Protect identifiers even before an uncertain PUT becomes publicly visible."""
    reserved = set()
    old = initial.load_job(root)
    if old.get("identifier"):
        reserved.add(old["identifier"].casefold())
    for path in (root / STATE_DIR).glob("*.json"):
        if path.stem == app_id:
            continue
        try:
            job = read_job(root, path.stem)
            identifier = job.get("identifier")
            if not isinstance(identifier, str) or not identifier:
                raise ValueError()
            reserved.add(identifier.casefold())
        except Exception:
            raise Deferred("BATCH_ABORTED", "Cannot establish other checkpoint identifier reservations") from None
    # ZIP-derived first creations also reserve identifiers before their first PUT.
    from scripts.archive_zip_publication import load_jobs
    for record in load_jobs(root)["jobs"].values():
        if record.get("app_id") != app_id:
            reserved.add(record["identifier"].casefold())
    for other, ids in upload_map(root / LOG).items():
        if other != app_id:
            reserved.update(i.casefold() for i in ids)
    return reserved


def run_one(root, app_id, spec, creds, counts):
    path = root / "apps" / (app_id + ".json")
    raw = json.loads(path.read_text("utf-8"))
    app = to_v1(raw)
    job = read_job(root, app_id)
    from scripts.archive_zip_publication import pending_creation
    if pending_creation(root, app_id):
        raise Deferred("VERIFYING", "ZIP first creation already reserved; no duplicate item")
    if job.get("status") == "PUBLISHED_VERIFIED":
        return "ALREADY_PUBLISHED"
    if policy_entry(load_policy(root), app_id).get("enabled") is not True:
        raise Deferred("EXCLUDED", "Existing exclusion policy")
    linked = initial.archive_link_candidates(app)
    vpk_ids, game_ids, data_ids = linked["vpk"], linked["game"], linked["data"]
    linked_ids = vpk_ids if vpk_ids else (game_ids if game_ids else data_ids)
    if len(linked_ids) > 1:
        raise Deferred("PENDING_MANUAL", "Multiple linked Archive.org items at the same priority; destination is ambiguous")
    linked_identifier = next(iter(linked_ids), None)
    existing_item = bool(job.get("existing_item") is True)
    if not job and linked_identifier:
        linked_metadata = initial.lookup(linked_identifier)
        if linked_metadata is None:
            raise Deferred("WAITING_ARCHIVE", "Linked Archive.org item not visible; no duplicate creation")
        initial.require_owner(linked_metadata, creds[2])
        existing_item = True
    if spec.get("automatic"):
        identity = automatic_identity(app, app_id, counts)
        if any(spec.get(k) != v for k, v in identity.items()):
            raise Deferred("PENDING_MANUAL", "Canonical source changed during selection")
        asset, _ = catalog_current_asset(app)
    else:
        asset = check_candidate(app, app_id, spec, counts)
    reserved = reserved_identifiers(root, app_id)
    reused_search_identifiers = set()
    same_package = initial.catalog_search_matches(
        app, verify_vpks=verify_archive_search_vpks)

    def mark_same_package(candidate, metadata):
        matched = same_package(candidate, metadata)
        if matched:
            reused_search_identifiers.add(candidate.casefold())
        return matched

    def choose():
        candidate = initial.select_destination(app_id, creds[2], title_id=app["title_id"],
            search=lambda owner: initial.search_pilot(
                owner, app_id, spec["search_title"], title_id=app["title_id"]),
            unrelated=initial.catalog_search_exclusions(root, app, verify_other_vpks=verify_archive_search_vpks),
            same_package=mark_same_package)
        if candidate.casefold() in reserved:
            raise Deferred("PENDING_MANUAL", "Identifier reserved by another app checkpoint")
        return candidate
    identifier = job.get("identifier") if job else (linked_identifier if existing_item else choose())
    if isinstance(identifier, str) and identifier.casefold() in reused_search_identifiers:
        existing_item = True
    if ((not existing_item and identifier not in initial.recognized_identifier_options(app_id, app["title_id"]))
            or not isinstance(identifier, str) or identifier.casefold() in reserved):
        raise Deferred("PENDING_MANUAL", "Invalid or reserved checkpoint identifier")
    item = {"app_id": app_id, "version": asset["version"], "source_url": asset["url"],
            "size_bytes": spec["size"], "archive_identifier": identifier}
    old_uploads = None
    if job and spec.get("automatic") and job.get("source_url") != item["source_url"]:
        old_uploads = first_upload_rollover(job, identity, app_id)
        if old_uploads is None:
            raise Deferred("PENDING_MANUAL", "Unsafe automatic checkpoint rollover")
    if job and old_uploads is None:
        files, media = initial.validate_job(job, app, item, spec["sha256"])
        if set(job["attempted"]) == set(files):
            with tempfile.TemporaryDirectory(prefix="psva_verify_") as td:
                initial.verify_batch(identifier, files, Path(td), job, creds[2])
            publish(root, path, raw, app, item, files, media, job)
            return "PUBLISHED_VERIFIED"
        if job["attempted"]:
            initial.resume_owned_item(identifier, creds[2], job)
    with tempfile.TemporaryDirectory(prefix="psva_new_") as td:
        folder = Path(td)
        staged_files, staged_media = stage(app, item, folder, spec, root=root)
        if existing_item:
            # Reuse the owned item but add/reconcile only the VPK. Existing
            # Game Files, Data Files and their filenames are never overwritten.
            vpk_name = expected_filename(item)
            staged_files = {vpk_name: staged_files[vpk_name]}
            staged_media = {}
            remote_md = initial.lookup(identifier)
            if remote_md is None:
                raise Deferred("WAITING_ARCHIVE", "Owned linked item disappeared before VPK reconciliation")
            initial.require_owner(remote_md, creds[2])
            if initial.existing_file(remote_md, vpk_name) is not None:
                initial.verify_remote(identifier, vpk_name, staged_files[vpk_name], remote_md, folder)
                files, media = staged_files, {}
                job = {"app_id": app_id, "identifier": identifier, "source_url": asset["url"],
                       "files": files, "media": media, "attempted": [vpk_name],
                       "status": "CREATING", "created_at": now_utc(), "existing_item": True}
                checkpoint(root, app_id, job)
                initial.verify_batch(identifier, files, folder, job, creds[2])
                publish(root, path, raw, app, item, files, media, job)
                return "PUBLISHED_VERIFIED"
        if old_uploads is not None:
            # A rollover reuses the old item but adds only the new VPK. The old
            # SOURCES.txt and previous VPK remain intact and are never replaced.
            vpk_name = expected_filename(item)
            staged_files = {vpk_name: staged_files[vpk_name]}
            staged_media = {}
            files, media = staged_files, staged_media
            existing_item = rolled_item_exists(identifier, creds[2], old_uploads, files, folder)
            if not existing_item:
                raise Deferred("WAITING_ARCHIVE", "Previous checkpoint item is not visible; no replacement item will be created")
            job = {"app_id": app_id, "identifier": identifier, "source_url": asset["url"],
                   "files": files, "media": media, "attempted": [], "status": "CREATING",
                   "created_at": now_utc(), "source_spec": dict(spec),
                   "previous_first_uploads": old_uploads, "existing_item": True}
            print(f"Creation rollover: {app_id} now targets {asset['version']}; old first PUT retained", flush=True)
        elif job:
            if files != staged_files or media != staged_media:
                raise Deferred("PENDING_MANUAL", "Source bytes changed since checkpoint")
        else:
            if not existing_item:
                identifier = choose()
            item["archive_identifier"] = identifier
            files, media = staged_files, staged_media
            job = {"app_id": app_id, "identifier": identifier, "source_url": asset["url"],
                   "files": files, "media": media, "attempted": [], "status": "CREATING",
                   "created_at": now_utc()}
            if existing_item:
                job["existing_item"] = True
            if spec.get("automatic"):
                job["source_spec"] = dict(spec)
        initial.transfer_batch(root, app, identifier, files, folder, job, creds,
            checkpoint=lambda r, j: checkpoint(r, app_id, j),
            metadata_factory=lambda a: metadata(a, spec),
            existing_item=existing_item or job.get("existing_item") is True)
        initial.verify_batch(identifier, files, folder, job, creds[2])
        publish(root, path, raw, app, item, files, media, job)
    return "PUBLISHED_VERIFIED"


def automatic_queue(root, creds, counts, *, execute):
    rows = []
    known = upload_map(root / LOG)
    policy = load_policy(root)
    pending, fresh = [], []
    safe_rollovers = set()
    for path in sorted((root / "apps").glob("*.json")):
        app_id = path.stem
        if app_id in APPROVED or app_id == initial.PILOT:
            continue
        app = to_v1(json.loads(path.read_text("utf-8")))
        if app.get("status") not in {"Verified", "Legacy", "Archive"}:
            continue
        try:
            if not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", app_id):
                continue
            job = read_job(root, app_id)
            if job.get("status") == "PUBLISHED_VERIFIED":
                continue
            linked = initial.archive_link_candidates(app)
            if not job and (known.get(app_id) or linked["vpk"]):
                continue
            if policy_entry(policy, app_id).get("enabled") is not True:
                raise Deferred("EXCLUDED", "Existing exclusion policy")
            identity = automatic_identity(app, app_id, counts)
            if job and first_upload_rollover(job, identity, app_id) is not None:
                safe_rollovers.add(app_id)
            (pending if job else fresh).append((app_id, app, job))
        except Deferred as e:
            rows.append({"app_id": app_id, "status": e.status, "detail": e.reason})
    # Report vanished checkpoint sources rather than losing them silently.
    for p in (root / STATE_DIR).glob("*.json"):
        if not (root / "apps" / p.name).is_file():
            rows.append({"app_id": p.stem, "status": "PENDING_MANUAL", "detail": "Canonical app removed; checkpoint retained"})
    if not execute:
        return rows + [{"app_id": a, "status": "RESUME_PREVIEW" if j else "DISCOVERY_REQUIRED"}
                       for a, _, j in pending + fresh]
    # Separate budgets prevent waiting jobs from exhausting new-item capacity.
    # Rotate BOTH lanes so a permanently pending early job cannot starve later ones.
    # A second workflow in the same hour must not always start at the same
    # checkpoint. Use the official run number when available; keep the hourly
    # fallback for local previews/tests. No persistent transfer state is reset.
    hour = int(time.time() // 3600)
    run_number = os.environ.get("GITHUB_RUN_NUMBER", "")
    run_number = int(run_number) if run_number.isdigit() else 0
    for lane, seconds, max_checks in ((pending, RESUME_SECONDS, MAX_RESUME),
                                      (fresh, AUTO_SECONDS, MAX_PREFLIGHT)):
        if lane:
            offset = (hour + run_number * max_checks) % len(lane)
            lane = lane[offset:] + lane[:offset]
            if max_checks == MAX_RESUME:
                # Expedite one superseded release without starving ordinary resumes.
                first_rollover = next((i for i, row in enumerate(lane) if row[0] in safe_rollovers), None)
                if first_rollover is not None:
                    lane.insert(0, lane.pop(first_rollover))
        deadline = time.monotonic() + seconds
        started = checked = used = 0
        for app_id, app, job in lane:
            if (time.monotonic() + 120 >= deadline or checked >= max_checks
                    or (not job and started >= MAX_NEW)):
                rows.append({"app_id": app_id, "status": "DEFERRED",
                             "detail": "Per-run lane budget; retry on later run"})
                continue
            checked += 1
            try:
                spec = auto_spec(root, app, app_id, counts, job)
                if used + spec["size"] > MAX_VPK_BYTES:
                    rows.append({"app_id": app_id, "status": "DEFERRED", "detail": "Real VPK byte budget for lane"})
                    continue
                used += spec["size"]
                status = run_one(root, app_id, spec, creds, counts)
                detail = ""
                if not job and read_job(root, app_id):
                    started += 1
            except Deferred as e:
                status, detail = e.status, e.reason
                # An uncertain PUT has a durable checkpoint and counts against
                # this run's creation quota, but does not stop unrelated apps.
                if not job and status not in STOP_BATCH and read_job(root, app_id):
                    started += 1
            except Exception:
                rows.append({"app_id": app_id, "status": "BATCH_ABORTED",
                             "detail": "Unexpected error; Git/checkpoint state may be unsafe"})
                return rows
            row = {"app_id": app_id, "status": status, "detail": detail}
            rows.append(row)
            print("Automatic initial preservation: " + json.dumps(row), flush=True)
            if status in STOP_BATCH:
                return rows
    return rows

def inspect_missing_vpk_release(app, *, get=None):
    """Read-only exact-tag discovery. ZIPs and candidate VPKs are not published."""
    get = get or requests.get
    refs = [app.get("release_page")] + [link.get("url") for link in app.get("links", [])
                                      if isinstance(link, dict)]
    repos = app_repositories(app)
    tags = set()
    for ref in refs:
        if not isinstance(ref, str):
            continue
        try:
            u = urlparse(ref)
            parts = [unquote(p) for p in u.path.split("/") if p]
            repo = normalized_repo(ref)
            if (u.scheme == "https" and u.netloc.lower() == "github.com"
                    and not u.query and not u.fragment and repo in repos and len(parts) == 5
                    and parts[2:4] == ["releases", "tag"] and parts[4]):
                tags.add((repo, parts[4]))
        except ValueError:
            continue
    if len(tags) != 1 or any(isinstance(link, dict) and
                             str(link.get("type", "")).lower() == "download"
                             for link in app.get("links", [])):
        return {"status": "RELEASE_SOURCE_REVIEW", "detail": "No unique explicit GitHub release tag or existing Download links"}
    repo, tag = next(iter(tags))
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "PSVitaAlive-Release-Audit"}
    if os.environ.get("GH_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GH_TOKEN"]
    try:
        response = get(f"https://api.github.com/repos/{repo}/releases/tags/{quote(tag, safe='')}",
                       headers=headers, timeout=(10, 20), allow_redirects=False)
        if response.status_code != 200:
            return {"status": "RELEASE_METADATA_UNAVAILABLE", "detail": f"HTTP {response.status_code}"}
        release = response.json()
        if release.get("tag_name") != tag or release.get("draft") is not False or release.get("prerelease") is not False:
            return {"status": "RELEASE_SOURCE_REVIEW", "detail": "Exact stable release identity not confirmed"}
        vpks, zips = [], []
        for asset in release.get("assets", []):
            if not isinstance(asset, dict) or asset.get("state") != "uploaded":
                continue
            name, url, size = asset.get("name"), asset.get("browser_download_url"), asset.get("size")
            if not isinstance(name, str) or not isinstance(url, str) or type(size) is not int or not 0 < size <= HARD_MAX_FILE:
                continue
            u = urlparse(url)
            parts = [unquote(p) for p in u.path.split("/") if p]
            if (u.scheme != "https" or u.netloc.lower() != "github.com" or u.query or u.fragment
                    or normalized_repo(url) != repo or parts[2:] != ["releases", "download", tag, name]):
                continue
            record = {"name": name, "url": url, "size": size}
            if name.lower().endswith(".vpk"):
                vpks.append(record)
            elif name.lower().endswith(".zip") and re.search(r"(?:^|[-_.])(?:psvita|vita)(?:[-_.]|$)", name, re.I):
                zips.append(record)
        status = "DIRECT_VPK_REVIEW" if vpks else "ZIP_PACKAGE_REVIEW" if zips else "NO_VITA_ASSET"
        return {"status": status, "repo": repo, "tag": tag, "vpk_assets": vpks, "vita_zip_assets": zips}
    except Exception:
        return {"status": "RELEASE_METADATA_UNAVAILABLE", "detail": "Release metadata could not be verified"}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=ROOT)
    p.add_argument("--execute", action="store_true")
    p.add_argument("--automatic", action="store_true", help="Enable independent bounded automatic selection")
    p.add_argument("--report", type=Path, default=Path("archive-batch-report/new-items-batch.json"))
    args = p.parse_args()
    root = args.root.resolve()
    creds = tuple(os.environ.get(k, "") for k in ("IA_ACCESS_KEY", "IA_SECRET_KEY", "IA_EXPECTED_UPLOADER"))
    if args.execute and (os.environ.get("GITHUB_REPOSITORY") != "VegettoSan/PSVitaAlive"
                         or os.environ.get("GITHUB_REF") != "refs/heads/main" or not all(creds)):
        p.error("Official main and configured secrets required")
    counts = Counter(str(to_v1(json.loads(path.read_text("utf-8"))).get("title_id") or "").upper()
                     for path in (root / "apps").glob("*.json"))
    rows = []
    for app_id, spec in APPROVED.items():
        try:
            if args.execute:
                status = run_one(root, app_id, spec, creds, counts)
            else:
                status = "ALREADY_PUBLISHED" if read_job(root, app_id).get("status") == "PUBLISHED_VERIFIED" else "PREVIEW"
            detail = ""
        except Deferred as exc:
            status, detail = exc.status, exc.reason
        except Exception:
            status, detail = "BATCH_ABORTED", "Unexpected batch error; stop safely"
            rows.append({"app_id": app_id, "status": status, "detail": detail})
            break
        row = {"app_id": app_id, "status": status, "detail": detail}
        rows.append(row)
        print("Initial preservation: " + json.dumps(row), flush=True)
        if status in STOP_BATCH:
            break
    if args.automatic and not any(r["status"] in STOP_BATCH for r in rows):
        rows.extend(automatic_queue(root, creds, counts, execute=args.execute))
    args.report.parent.mkdir(parents=True, exist_ok=True)
    discovery = []
    if args.execute and args.automatic and not any(r["status"] in STOP_BATCH for r in rows):
        missing = [r for r in rows if r["status"] == "SOURCE_REVIEW"
                   and r.get("detail") == "no unique Download button named VPK: manual review"]
        for row in missing[:8]:
            app = to_v1(json.loads((root / "apps" / (row["app_id"] + ".json")).read_text("utf-8")))
            result = dict(inspect_missing_vpk_release(app), app_id=row["app_id"])
            discovery.append(result)
            print("Missing VPK release audit: " + json.dumps(result), flush=True)
    args.report.write_text(json.dumps({"rows": rows, "release_discovery": discovery,
                                      "mode": "EXECUTE" if args.execute else "DRY_RUN"}, indent=2) + "\n", "utf-8")
    return 1 if any(r["status"] in STOP_BATCH for r in rows) else 0


if __name__ == "__main__":
    raise SystemExit(main())
