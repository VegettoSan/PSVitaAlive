#!/usr/bin/env python3
"""Preserve approved PSVitaAlive VPK releases in owned Archive.org items, in batches.

All eligible apps with owned existing Archive.org items can be uploaded,
except explicit opt-outs. Candidates originate from the CURRENT canonical
Download/VPK URL, without waiting for an Orbit release-snapshot match.
Existing items only; no overwrite or deletion.
Each attempted upload gets a durable Git checkpoint BEFORE IA-S3 is called.
Never touch generated catalog.json, authors.json or categories.json.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path
from urllib.parse import quote, unquote, urljoin, urlparse

import requests

from scripts.archive_backup_batch_preview import (
    candidates, item_owned_by_account, resolve_item, upload_map, archive_id,
    prioritize_deferred, MAX_CHECKPOINT_RECONCILIATIONS,
)
from scripts.archive_owner_preflight import fetch_item_metadata
from scripts.archive_upload_one_pilot import has_remote_name, safe_redirect
from scripts.catalog_schema_v2 import to_v1, to_v2
from scripts.sync_release_updates import (
    app_repositories, newer_version, normalized_repo, select_current_download,
)

ROOT = Path(__file__).resolve().parents[1]
POLICY = Path("config/archive_backup_approved_apps.json")
STATE = Path("data/archive_backup_jobs.json")
MIB = 1024 * 1024
HARD_MAX_FILE = 200 * MIB
HARD_MAX_BATCH = 800 * MIB
HARD_MAX_FILES = 12
# Used only by the workflow wrapper; other callers retain the normal failure status.
MAIN_MOVED_EXIT = 75
HISTORICAL_RETRY_SECONDS = 6 * 3600
HISTORICAL_MAX_CHECKS = 3
CHECKPOINT_RECHECK_SECONDS = 3 * 3600
CHECKPOINT_RETRY_AFTER_CHECKS = 3
CHECKPOINT_MAX_UPLOAD_RETRIES = 2
VALID_ID = re.compile(r"^[a-z0-9][a-z0-9-]{0,90}$")
VALID_VERSION = re.compile(r"^(?:v\.?)?[0-9]+(?:\.[0-9]+){0,3}(?:[-._]?(?:dev|test|alpha|beta|pre|preview|rc)[-._]?[0-9]*)?$", re.I)
REPO_PATH = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")


class Deferred(Exception):
    def __init__(self, status: str, reason: str):
        super().__init__(reason)
        self.status, self.reason = status, reason


def now_utc() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def load_policy(root: Path) -> dict:
    """Use an explicit opt-out list; no per-app license or whitelist gate.

    The asterisk is a default entry for all otherwise eligible canonical
    apps. Exclusions are deliberately preserved across release versions.
    """
    obj = json.loads((root / POLICY).read_text("utf-8"))
    excluded = obj.get("excluded_apps")
    if (obj.get("schema_version") != 2 or obj.get("default_enabled") is not True
            or not isinstance(excluded, list)
            or any(not isinstance(app_id, str) or not VALID_ID.fullmatch(app_id)
                   for app_id in excluded)
            or len(excluded) != len(set(excluded))):
        raise ValueError("Invalid automatic Archive.org upload policy")
    policy = {"*": {"enabled": True}}
    policy.update({app_id: {"enabled": False} for app_id in excluded})
    return policy


def load_state(root: Path) -> dict:
    path = root / STATE
    if not path.exists():
        return {"schema_version": 1, "inflight": {}, "deferred": []}
    obj = json.loads(path.read_text("utf-8"))
    if (not isinstance(obj, dict) or obj.get("schema_version") != 1
            or not isinstance(obj.get("inflight"), dict)
            or not isinstance(obj.get("superseded", {}), dict)
            or any(not isinstance(entries, dict) or any(not isinstance(record, dict)
                       for record in entries.values())
                   for entries in obj.get("superseded", {}).values())):
        raise ValueError("Corrupt backup checkpoint. Stop without uploads.")
    deferred = obj.setdefault("deferred", [])
    if not isinstance(deferred, list) or len(deferred) > 5000:
        raise ValueError("Corrupt deferred backup queue. Stop without uploads.")
    seen = set()
    for record in deferred:
        if not isinstance(record, dict):
            raise ValueError("Corrupt deferred backup queue. Stop without uploads.")
        app_id = record.get("app_id")
        version = record.get("version")
        source_url = record.get("source_url")
        queued_at = record.get("queued_at")
        last_status = record.get("last_status")
        try:
            stamp = datetime.fromisoformat(queued_at)
            parsed_url = urlparse(source_url)
        except (TypeError, ValueError):
            raise ValueError("Corrupt deferred backup queue. Stop without uploads.") from None
        if (not isinstance(app_id, str) or not VALID_ID.fullmatch(app_id)
                or app_id in seen
                or not isinstance(version, str) or not version.strip()
                or not isinstance(source_url, str) or parsed_url.scheme != "https"
                or not parsed_url.hostname
                or stamp.tzinfo is None
                or not isinstance(last_status, str) or not last_status.strip()):
            raise ValueError("Corrupt deferred backup queue. Stop without uploads.")
        seen.add(app_id)
    return obj


def write_state(root: Path, obj: dict) -> None:
    path = root / STATE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def enqueue_deferred(queue: dict, item: dict, status: str, *, move_to_end: bool = False) -> None:
    """Persist unfinished work in FIFO order; rotate attempted transient failures."""
    app_id = item["app_id"]
    previous = queue.get(app_id)
    if (previous and not move_to_end
            and previous.get("version") == item["version"]
            and previous.get("source_url") == item["source_url"]
            and previous.get("last_status") == status):
        return
    if move_to_end and previous is not None:
        queue.pop(app_id)
    queued_at = previous.get("queued_at") if previous else now_utc()
    queue[app_id] = {
        "app_id": app_id,
        "version": item["version"],
        "source_url": item["source_url"],
        "queued_at": queued_at,
        "last_deferred_at": now_utc(),
        "last_status": status,
    }


def checkpoint_matches_item(checkpoint: object, item: dict) -> bool:
    """True only when the active checkpoint belongs to this exact catalog release."""
    return (
        isinstance(checkpoint, dict)
        and checkpoint.get("version") == item.get("version")
        and checkpoint.get("source_url") == item.get("source_url")
        and checkpoint.get("archive_identifier") == item.get("archive_identifier")
        and (checkpoint.get("title_id") is None
             or checkpoint.get("title_id") == item.get("title_id"))
    )


def checkpoint_recheck_due(checkpoint: dict, *, now=None) -> bool:
    """Space read-only checks across workflow runs instead of polling every batch."""
    now = now or datetime.now(timezone.utc)
    stamp = checkpoint.get("last_checked_at")
    if not stamp:
        return True
    try:
        last = datetime.fromisoformat(stamp.replace("Z", "+00:00"))
        if last.tzinfo is None:
            return True
        return (now - last).total_seconds() >= CHECKPOINT_RECHECK_SECONDS
    except (AttributeError, TypeError, ValueError, OSError):
        return True


def mark_checkpoint_checked(state: dict, app_id: str) -> bool:
    """Record a completed checkpoint check so it is not repeated in each batch."""
    checkpoint = state.get("inflight", {}).get(app_id)
    if not isinstance(checkpoint, dict):
        return False
    checkpoint["last_checked_at"] = now_utc()
    return True


def persist_deferred_queue(root: Path, state: dict, queue: dict, *,
                           force: bool = False, publish=None) -> bool:
    """Commit queue/checkpoint scheduling state to main without touching catalogs."""
    records = list(queue.values())
    if not force and records == state.get("deferred", []):
        return False
    state["deferred"] = records
    write_state(root, state)
    (publish or git_publish)(
        root, [str(STATE)], "chore: persist deferred Archive.org VPK queue", validate=False)
    return True


def independent_concurrent_path(path: str) -> bool:
    """Allow only known non-catalog paths; unknown paths remain blocking."""
    if path in {".github/discord/state.json", "Client PSVitaAlive/CMakeLists.txt",
                "Client PSVitaAlive/README.md", "Client PSVitaAlive/SETUP_COPIAR.md"}:
        return True
    if path.startswith(("docs/", "Client PSVitaAlive/docs/")) and path.endswith(".md"):
        return True
    if path.startswith(("Client PSVitaAlive/include/", "Client PSVitaAlive/source/")):
        return Path(path).suffix in {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp"}
    return re.fullmatch(r"tests/test_[^/]+\.cpp", path) is not None


def git_publish(root: Path, paths: list[str], message: str, *, validate: bool) -> None:
    """No upload starts unless its checkpoint was already pushed to main."""
    def git(*args):
        return subprocess.run(["git", *args], cwd=root, text=True, capture_output=True)
    if validate:
        env = dict(os.environ, VITAHUB_SKIP_REMOTE_CHECKS="true", VITAHUB_SKIP_REMOTE_MEDIA="true")
        r = subprocess.run([sys.executable, "scripts/validate_catalog_ci.py"],
                           cwd=root, capture_output=True, text=True, env=env)
        if r.returncode:
            raise Deferred("CATALOG_PUSH_BLOCKED", "Canonical validation failed; stop batch to avoid unsafe later commits")
    r = git("add", "--", *paths)
    if r.returncode:
        raise Deferred("CATALOG_PUSH_BLOCKED", "Unable to stage canonical/checkpoint changes; stop batch")
    r = git("diff", "--cached", "--quiet")
    if r.returncode == 0:
        return
    if r.returncode != 1:
        raise Deferred("CATALOG_PUSH_BLOCKED", "Unable to inspect Git staged changes; stop batch")
    if git("commit", "-m", message).returncode:
        raise Deferred("CATALOG_PUSH_BLOCKED", "Unable to commit preservation changes")
    # The publisher lock cannot serialize independent client/documentation work.
    # Catalog inputs, policy, scripts, workflows and backup state still require
    # a fresh run because the current batch may hold stale in-memory data.
    for attempt in range(4):
        pushed = git("push", "--porcelain", "origin", "HEAD:main")
        if pushed.returncode == 0:
            return
        if attempt == 3 or git("fetch", "origin", "main").returncode:
            break
        base = git("merge-base", "HEAD", "origin/main")
        if base.returncode or not base.stdout.strip():
            break
        changed = git("diff", "--name-only", "-z", "--no-renames",
                      base.stdout.strip(), "origin/main")
        if changed.returncode:
            break
        remote_paths = set(changed.stdout.rstrip("\0").split("\0")) - {""}
        if not remote_paths:
            # A rejected push can be transient even when origin/main did not move.
            # Retry without rebasing or changing the committed checkpoint.
            print("Preservation: main unchanged after rejected push; retrying.", flush=True)
            time.sleep(2 ** attempt)
            continue
        blocked_paths = {path for path in remote_paths if not independent_concurrent_path(path)}
        if blocked_paths:
            print("Preservation: concurrent relevant paths: " + ", ".join(sorted(blocked_paths)[:20]), flush=True)
            # Classify only a non-fast-forward rejection, not another push
            # error that happened to coincide with concurrent changes.
            remote_moved = any(
                line.startswith("!\t") and line.rsplit("\t", 1)[-1] in
                {"[rejected] (fetch first)", "[rejected] (non-fast-forward)"}
                for line in pushed.stdout.splitlines()
            )
            if remote_moved and os.environ.get("PSVA_ARCHIVE_DEFER_MAIN_MOVED") == "1":
                # Exit the entire lane, even where a caller would catch Deferred and
                # continue. Earlier pushes remain the only durable checkpoints.
                raise SystemExit(MAIN_MOVED_EXIT)
            break
        clean = git("status", "--porcelain", "--untracked-files=no")
        if clean.returncode or clean.stdout.strip():
            print("Preservation: tracked working tree not clean; safe rebase refused.", flush=True)
            break
        if git("rebase", "origin/main").returncode:
            print("Preservation: independent changes rebase failed; safe stop.", flush=True)
            git("rebase", "--abort")
            break
        if validate:
            r = subprocess.run([sys.executable, "scripts/validate_catalog_ci.py"],
                               cwd=root, capture_output=True, text=True, env=env)
            if r.returncode:
                raise Deferred("CATALOG_PUSH_BLOCKED", "Canonical validation failed after concurrent state recovery")
        print("Preservation: rebased independent changes; retrying push.", flush=True)
    raise Deferred("CATALOG_PUSH_BLOCKED",
                   "GitHub main changed in relevant files or push rejected; stop batch before any other uploads")


def expected_filename(item: dict) -> str:
    app_id = item["app_id"]
    version = item["version"]
    if (not isinstance(app_id, str) or not VALID_ID.fullmatch(app_id)
            or not isinstance(version, str) or not version.strip()
            or len(version) > 4096 or any(ord(c) < 32 or ord(c) == 127 for c in version)
            or any(part in {".", ".."} for part in re.split(r"[/\\]", version))):
        raise Deferred("PENDING_MANUAL", "Invalid VPK filename identity")
    # Preserve the historical naming scheme byte-for-byte for versions
    # previously supported. All other labels get a deterministic safe name
    # and a digest of the ORIGINAL label, so sanitization cannot merge them.
    if VALID_VERSION.fullmatch(version) and len(version) <= 120:
        label = version if version.casefold().startswith("v") else "v" + version
    else:
        readable = re.sub(r"[^A-Za-z0-9 ._-]+", "-", version).strip(" ._-")
        readable = re.sub(r"\s+", " ", readable)[:80].rstrip(" ._-") or "version"
        fingerprint = hashlib.sha256(version.encode("utf-8")).hexdigest()[:24]
        label = f"{readable}--{fingerprint}"
    return f"{app_id} {label}.vpk"


def policy_entry(policy: dict, app_id: str) -> dict:
    """Absent app entries inherit the automatic default; explicit opt-outs win."""
    return policy.get(app_id, policy.get("*", {}))


def source_matches_approved(item: dict, policy: dict, app: dict) -> bool:
    """Source/ownership gates remain strict; SPDX metadata is not an upload gate."""
    entry = policy_entry(policy, item["app_id"])
    if not isinstance(entry, dict) or entry.get("enabled") is not True:
        return False
    url = item.get("source_url")
    repo = normalized_repo(url)
    if not repo or repo not in app_repositories(app):
        return False
    # Reject contradictory primary repository metadata rather than trusting a
    # stale Repository link in the same app. Missing source_url may rely on links.
    canonical_repo = normalized_repo(app.get("source_url"))
    if canonical_repo is not None and canonical_repo != repo:
        return False
    parsed = urlparse(url)
    if parsed.hostname != "github.com" or "/releases/download/" not in parsed.path:
        return False
    # A policy entry may specify one exact repository as a stricter override.
    pinned = entry.get("github_repo")
    if pinned is not None and (not isinstance(pinned, str)
                              or not REPO_PATH.fullmatch(pinned)
                              or pinned.lower() != repo):
        return False
    # Real managed items are not always named "psvitaalive-*".
    # Their identifier comes either from the unique historical upload log
    # or matching canonical icon/screenshots. Neither is sufficient to upload:
    # run_one() independently checks metadata.uploader against the PRIVATE
    # owner secret before downloading or writing anything.
    identifier = item.get("archive_identifier")
    return (isinstance(identifier, str)
            and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,100}", identifier) is not None)


def owned_metadata(identifier: str, owner: str, *, fetch=fetch_item_metadata) -> dict:
    try:
        data = fetch(identifier)
    except Exception:
        raise Deferred("WAITING_ARCHIVE", "Archive.org temporarily unavailable") from None
    valid, _ = item_owned_by_account(data, owner)
    if not valid:
        raise Deferred("PENDING_MANUAL", "Archive.org item ownership not confirmed")
    if not isinstance(data.get("files"), list):
        raise Deferred("WAITING_ARCHIVE", "Archive.org file manifest unavailable")
    return data


def existing_file(metadata: dict, filename: str) -> dict | None:
    if not has_remote_name(metadata, filename):
        return None
    exact = [f for f in metadata["files"]
             if isinstance(f, dict) and f.get("name") == filename]
    if len(exact) != 1:
        raise Deferred("PENDING_MANUAL", "Archive.org target filename collides with an existing file")
    return exact[0]


def safe_host(url: str, *, archive: bool = False) -> bool:
    try:
        obj = urlparse(url)
        host = (obj.hostname or "").lower()
        if (obj.scheme != "https" or obj.username or obj.password or obj.port
                or not host):
            return False
        return (host == "archive.org" or host.endswith(".archive.org")) if archive else safe_redirect(url)
    except ValueError:
        return False


def stream_download(url: str, filename: Path, maximum: int, *, archive: bool = False,
                    session=None, deadline=None) -> tuple[int, str, str]:
    """Validate EACH redirect before connecting to it; do not fetch arbitrary URLs."""
    sess = session or requests.Session()
    current = url
    response = None
    try:
        for _ in range(6):
            if deadline is not None and time.monotonic() >= deadline:
                raise Deferred("WAITING_SOURCE", "Download time budget exhausted")
            if not safe_host(current, archive=archive):
                raise Deferred("PENDING_MANUAL", "Untrusted asset/redirect host")
            try:
                response = sess.get(current, stream=True, allow_redirects=False,
                                    timeout=(20, 45),
                                    headers={"User-Agent": "PSVitaAlive-Archive-Batch/1.0"})
            except requests.RequestException:
                raise Deferred("WAITING_ARCHIVE" if archive else "WAITING_SOURCE",
                               "Temporary source/download connection problem") from None
            if response.status_code in (301, 302, 303, 307, 308):
                location = response.headers.get("Location")
                response.close()
                if not location:
                    raise Deferred("PENDING_MANUAL", "HTTP redirect without destination")
                current = urljoin(current, location)
                continue
            break
        else:
            raise Deferred("PENDING_MANUAL", "Too many upstream redirects")
        if response.status_code != 200:
            status = "WAITING_ARCHIVE" if archive else "WAITING_SOURCE"
            raise Deferred(status, f"Download not available: HTTP {response.status_code}")
        cl = response.headers.get("Content-Length")
        if cl and (not cl.isdigit() or int(cl) > maximum):
            raise Deferred("TOO_LARGE_PENDING", "Asset exceeds maximum download size")
        md5, sha256, size = hashlib.md5(), hashlib.sha256(), 0
        with filename.open("wb") as out:
            try:
                for chunk in response.iter_content(chunk_size=128 * 1024):
                    if deadline is not None and time.monotonic() >= deadline:
                        raise Deferred("WAITING_SOURCE", "Download time budget exhausted")
                    if not chunk:
                        continue
                    size += len(chunk)
                    if size > maximum:
                        raise Deferred("TOO_LARGE_PENDING", "Asset exceeded per-file limit")
                    out.write(chunk)
                    md5.update(chunk)
                    sha256.update(chunk)
            except requests.RequestException:
                raise Deferred("WAITING_ARCHIVE" if archive else "WAITING_SOURCE",
                               "Download interrupted") from None
        return size, md5.hexdigest(), sha256.hexdigest()
    finally:
        if response is not None:
            response.close()
        if session is None:
            sess.close()


def official_asset_metadata(item, *, get=None, extension=".vpk"):
    """Resolve the exact canonical release URL to authoritative GitHub bytes.

    Catalog size is only an estimate. API errors never authorize a blind PUT.
    """
    get = get or requests.get
    url = item["source_url"]
    repo = normalized_repo(url)
    u = urlparse(url)
    parts = [unquote(p) for p in u.path.split("/") if p]
    if (not repo or not REPO_PATH.fullmatch(repo) or u.scheme != "https"
            or u.netloc.lower() != "github.com" or len(parts) != 6
            or extension not in {".vpk", ".zip"}
            or parts[2:4] != ["releases", "download"] or not parts[-1].lower().endswith(extension)):
        raise Deferred("SOURCE_REVIEW", "No trusted release metadata endpoint")
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "PSVitaAlive-Archive-Batch"}
    token = os.environ.get("GH_TOKEN")
    if token:
        headers["Authorization"] = "Bearer " + token
    try:
        response = get(f"https://api.github.com/repos/{repo}/releases/tags/{quote(parts[4], safe='')}",
                       headers=headers, timeout=(10, 20), allow_redirects=False)
        if response.status_code != 200:
            raise Deferred("WAITING_SOURCE", f"Release metadata HTTP {response.status_code}")
        release = response.json()
        if release.get("tag_name") != parts[4] or release.get("draft") is not False:
            raise Deferred("SOURCE_REVIEW", "Release identity is not confirmed")
        matches = [a for a in release.get("assets", []) if isinstance(a, dict)
                   and a.get("name") == parts[5] and a.get("state") == "uploaded"
                   and normalized_repo(a.get("browser_download_url")) == repo
                   and urlparse(a["browser_download_url"]).netloc.lower() == "github.com"
                   and urlparse(a["browser_download_url"]).scheme == "https"
                   and [unquote(p) for p in urlparse(a["browser_download_url"]).path.split("/") if p][2:] == parts[2:]]
        if len(matches) != 1 or type(matches[0].get("size")) is not int or matches[0]["size"] <= 0:
            raise Deferred("SOURCE_REVIEW", "No unique official VPK size")
        asset = matches[0]
        digest = asset.get("digest")
        if digest is not None and not (isinstance(digest, str) and re.fullmatch(r"sha256:[0-9a-fA-F]{64}", digest)):
            raise Deferred("SOURCE_REVIEW", "Unsupported official asset digest")
        return asset["size"], digest[7:].lower() if digest else None
    except Deferred:
        raise
    except Exception:
        raise Deferred("WAITING_SOURCE", "Official release metadata unavailable") from None


def download_source(item: dict, local: Path, *, max_file: int) -> tuple[str, str]:
    size, md5, sha256 = stream_download(item["source_url"], local, max_file)
    if size != item["size_bytes"]:
        raise Deferred("PENDING_MANUAL", "Original release differs from verified source asset size")
    if item.get("source_sha256") and sha256 != item["source_sha256"]:
        raise Deferred("PENDING_MANUAL", "Original release differs from official SHA-256")
    with local.open("rb") as f:
        if f.read(4) != b"PK\x03\x04":
            raise Deferred("PENDING_MANUAL", "Source download is not a valid VPK header")
    return md5, sha256


def verify_file_metadata(identifier: str, name: str, expected_bytes: int, md5: str,
                         owner: str, *, sleep=time.sleep) -> None:
    for delay in (0, 5, 12, 20, 28):
        if delay:
            sleep(delay)
        try:
            md = owned_metadata(identifier, owner)
        except Deferred as err:
            if err.status == "WAITING_ARCHIVE":
                continue
            raise
        f = existing_file(md, name)
        if f is None:
            continue
        if (str(f.get("size")) != str(expected_bytes)
                or str(f.get("md5") or "").lower() != md5.lower()):
            raise Deferred("PENDING_MANUAL", "Archive.org target file size/checksum conflicts with source")
        return
    raise Deferred("VERIFYING", "Archive.org upload not yet visible with verified checksum")


def public_url(identifier: str, name: str) -> str:
    return f"https://archive.org/download/{identifier}/{quote(name, safe='')}"


def verify_public_download(identifier: str, name: str, size: int, sha256: str,
                           *, sleep=time.sleep) -> None:
    with tempfile.TemporaryDirectory(prefix="psva_verify_") as folder:
        target = Path(folder) / "verify.vpk"
        for i, delay in enumerate((0, 8, 18, 32, 45)):
            if delay:
                sleep(delay)
            try:
                received, _md5, final_sha = stream_download(
                    public_url(identifier, name), target, size, archive=True)
            except Deferred as err:
                if err.status == "WAITING_ARCHIVE" and i < 4:
                    continue
                if err.status == "WAITING_ARCHIVE":
                    raise Deferred("VERIFYING", "Archive.org VPK public download unavailable") from None
                raise
            if received != size or final_sha != sha256:
                raise Deferred("PENDING_MANUAL", "Public VPK bytes or SHA256 do not match upstream")
            with target.open("rb") as stream:
                if stream.read(4) != b"PK\x03\x04":
                    raise Deferred("PENDING_MANUAL", "Public VPK header does not match ZIP")
            return
    raise Deferred("VERIFYING", "Archive.org public download still unavailable")


def attempt_upload(item: dict, path: Path, access: str, secret: str) -> None:
    import internetarchive
    try:
        result = internetarchive.get_item(item["archive_identifier"]).upload_file(
            str(path), key=expected_filename(item), access_key=access,
            secret_key=secret, verify=True, retries=0, queue_derive=False,
            verbose=False, request_kwargs={"timeout": 110})
    except Exception:
        raise Deferred("UPLOAD_RESULT_UNCERTAIN", "IA-S3 upload may have started; manual-safe reconciliation only") from None
    code = getattr(result, "status_code", 0)
    if code not in (200, 201, 204):
        raise Deferred("UPLOAD_RESULT_UNCERTAIN", "IA-S3 upload status uncertain")


def candidate_proposal(root: Path, item: dict, proposal_map: dict) -> tuple[Path, dict, bool]:
    path = root / "apps" / (item["app_id"] + ".json")
    raw = json.loads(path.read_text("utf-8"))
    app = to_v1(raw)
    link, _ = select_current_download(app.get("links"))
    allowed_status = ("Legacy", "Verified", "Archive") if item["kind"] == "CATALOG_BACKFILL" else ("Legacy", "Verified")
    if (app.get("id") != item["app_id"] or app.get("title_id") != item["title_id"]
            or app.get("status") not in allowed_status or link is None):
        raise Deferred("PENDING_MANUAL", "Canonical application changed")
    if item["kind"] in ("SAME_VERSION_BACKFILL", "CATALOG_BACKFILL"):
        if app.get("version") != item["version"] or link.get("url") != item["source_url"]:
            raise Deferred("PENDING_MANUAL", "Current VPK is no longer the approved release")
        proposed = app
    elif item["kind"] == "NEW_RELEASE":
        proposed = proposal_map.get(path)
        if not proposed or proposed.get("version") != item["version"]:
            raise Deferred("PENDING_MANUAL", "New upstream version has no trusted catalog proposal")
        future_link, _ = select_current_download(proposed.get("links"))
        if not future_link or future_link.get("url") != item["source_url"]:
            raise Deferred("PENDING_MANUAL", "New upstream VPK link changed")
        # Merge only the exact approved metadata fields; all other links and
        # metadata remain untouched (including Game Files and Repository).
        app["version"] = proposed["version"]
        app["version_date"] = proposed["version_date"]
        app["size"] = proposed["size"]
        if "size" in link:
            link["size"] = proposed["size"]
    else:
        raise Deferred("PENDING_MANUAL", "Unsupported candidate kind")
    link["url"] = public_url(item["archive_identifier"], expected_filename(item))
    compact = "tid" in raw and "title_id" not in raw
    return path, app, compact


def save_canonical(path: Path, app: dict, compact: bool) -> None:
    raw = path.read_text("utf-8")
    payload = to_v2(app) if compact else app
    formatting = {"separators": (",", ":")} if raw.count("\n") <= 1 else {"indent": 2}
    path.write_text(json.dumps(payload, ensure_ascii=False, **formatting) + "\n", encoding="utf-8")


def retire_older_checkpoint(root: Path, item: dict, state: dict, metadata: dict,
                            *, publish=git_publish) -> None:
    """Move only a strictly older, distinct filename out of the active slot.

    Persist the uncertain transfer BEFORE the newer PUT. The old filename
    remains protected forever; it is not deleted or uploaded a second time.
    """
    app_id = item["app_id"]
    old = state["inflight"][app_id]
    old_name = old.get("filename")
    if (not newer_version(old.get("version"), item["version"])
            or old.get("archive_identifier") != item["archive_identifier"]
            or old_name != expected_filename({"app_id": app_id, "version": old.get("version")})
            or old_name.casefold() == expected_filename(item).casefold()):
        raise Deferred("PENDING_MANUAL", "Conflicting checkpoint identity; not safe to supersede")
    history = state.setdefault("superseded", {}).setdefault(app_id, {})
    if old_name in history:
        raise Deferred("PENDING_MANUAL", "Historical checkpoint already exists")
    # The active preservation target is the current catalog version. Retain
    # the old uncertain transfer for audit, but stop spending future batches
    # trying to recover a version the catalog has already superseded.
    history[old_name] = dict(
        old, recovery_status="SUPERSEDED_ABANDONED", checks=0,
        superseded_at=now_utc(), superseded_by=item["version"],
        recovery_detail="Superseded by a newer current version; no historical retry",
    )
    del state["inflight"][app_id]
    write_state(root, state)
    publish(root, [str(STATE)],
            f"chore: preserve superseded Archive.org checkpoint for {app_id}",
            validate=False)


def reconcile_historical(root: Path, app_id: str, name: str, record: dict,
                         owner: str, *, max_file: int) -> tuple[str, str]:
    """Read-only verification of an old transfer, never change catalog or PUT."""
    if not VALID_ID.fullmatch(app_id):
        raise Deferred("PENDING_MANUAL", "Invalid historical application identity")
    original = to_v1(json.loads((root / "apps" / (app_id + ".json")).read_text("utf-8")))
    if (original.get("id") != app_id
            or original.get("status") not in {"Verified", "Legacy", "Archive"}
            or (record.get("title_id") is not None
                and record["title_id"] != original.get("title_id"))):
        raise Deferred("PENDING_MANUAL", "Historical application identity changed")
    item = {"app_id": app_id, "version": record.get("version"),
            "source_url": record.get("source_url"),
            "archive_identifier": record.get("archive_identifier")}
    archive = item["archive_identifier"]
    if name != record.get("filename") or name != expected_filename(item):
        raise Deferred("PENDING_MANUAL", "Historical filename mismatch")
    target, evidence = resolve_item(original, upload_map(root / "scripts/archive_upload_log.csv"))
    if (target != archive or evidence not in {"historical-upload-log", "catalog-media-candidate"}
            or not source_matches_approved(item, load_policy(root), original)):
        raise Deferred("PENDING_MANUAL", "Historical destination or source no longer approved")
    remote = existing_file(owned_metadata(archive, owner), name)
    if remote is None:
        raise Deferred("VERIFYING", "Historical file not visible; no repeat PUT")
    try:
        size = int(remote.get("size"))
    except (ValueError, TypeError):
        raise Deferred("VERIFYING", "Historical file size not available") from None
    if size <= 0 or size > HARD_MAX_FILE:
        raise Deferred("PENDING_MANUAL", "Historical file outside safe size limits")
    if size > max_file:
        return "DEFERRED", "Historical verification exceeds remaining batch budget"
    if record.get("size_bytes") is not None and record["size_bytes"] != size:
        raise Deferred("PENDING_MANUAL", "Historical file size conflicts with checkpoint")
    item["size_bytes"] = size
    with tempfile.TemporaryDirectory(prefix="psva_historical_") as td:
        md5, sha256 = download_source(item, Path(td) / "origin.vpk", max_file=max_file)
        if str(remote.get("md5") or "").lower() != md5.lower():
            raise Deferred("PENDING_MANUAL", "Historical Archive.org MD5 differs from source")
        received, _md5, public_sha = stream_download(
            public_url(archive, name), Path(td) / "public.vpk", size, archive=True)
        if received != size or public_sha != sha256:
            raise Deferred("PENDING_MANUAL", "Historical public VPK differs from source")
    return "HISTORICAL_VERIFIED", "Historical VPK verified; current catalog unchanged"


def recover_one_historical(root: Path, state: dict, owner: str, *, max_file: int,
                           publish=git_publish) -> dict | None:
    """At most one read-only historical check per batch, after newer versions."""
    pending = []
    now = datetime.now(timezone.utc)
    for app_id, entries in state.get("superseded", {}).items():
        for name, record in entries.items():
            if record.get("recovery_status") in {"HISTORICAL_VERIFIED", "PENDING_MANUAL"}:
                continue
            try:
                last = datetime.fromisoformat(record.get("last_checked_at", ""))
                if (now - last).total_seconds() < HISTORICAL_RETRY_SECONDS:
                    continue
            except (ValueError, TypeError):
                pass
            pending.append((record.get("last_checked_at", ""), app_id, name, record))
    if not pending:
        return None
    _, app_id, name, record = min(pending, key=lambda row: row[:3])
    try:
        status, detail = reconcile_historical(root, app_id, name, record, owner,
                                              max_file=max_file)
    except Deferred as err:
        status, detail = err.status, err.reason
    except Exception:
        status, detail = "PENDING_MANUAL", "Unexpected historical verification error"
    if status == "DEFERRED":
        return {"app_id": app_id, "version": record.get("version"),
                "status": status, "detail": detail}
    record["checks"] = record.get("checks", 0) + 1
    record["last_checked_at"] = now_utc()
    if status != "HISTORICAL_VERIFIED" and record["checks"] >= HISTORICAL_MAX_CHECKS:
        status = "PENDING_MANUAL"
        detail = "Historical retry limit reached: " + detail
    record["recovery_status"] = status
    record["recovery_detail"] = detail
    write_state(root, state)
    publish(root, [str(STATE)],
            f"chore: reconcile historical Archive.org checkpoint for {app_id}",
            validate=False)
    return {"app_id": app_id, "version": record.get("version"),
            "status": status, "detail": detail}


def run_one(root: Path, item: dict, proposals: dict, state: dict,
            credentials: tuple[str, str, str], *, max_file: int,
            publish=git_publish) -> tuple[str, str]:
    access, secret, owner = credentials
    item_id, archive = item["app_id"], item["archive_identifier"]
    name = expected_filename(item)
    _path, proposed, _compact = candidate_proposal(root, item, proposals)
    log_map = upload_map(root / "scripts/archive_upload_log.csv")
    original = to_v1(json.loads((root / "apps" / (item_id + ".json")).read_text("utf-8")))
    target, evidence = resolve_item(original, log_map)
    if target != archive or evidence not in {"historical-upload-log", "catalog-media-candidate"}:
        raise Deferred("PENDING_MANUAL", "No unambiguous candidate Archive.org destination")
    # For catalog-media-candidate, the icon and screenshots are ONLY an item
    # locator. owned_metadata() below verifies the exact private uploader before
    # even downloading the VPK or attempting a write to Archive.org.
    if not source_matches_approved(item, load_policy(root), original):
        raise Deferred("PENDING_MANUAL", "App excluded or source does not match canonical repository")

    md = owned_metadata(archive, owner)
    remote = existing_file(md, name)
    checkpoint = state["inflight"].get(item_id)
    if checkpoint and (checkpoint.get("version") != item["version"]
                       or checkpoint.get("filename") != name
                       or checkpoint.get("source_url") != item["source_url"]
                       or checkpoint.get("archive_identifier") != archive
                       or (checkpoint.get("title_id") is not None
                           and checkpoint.get("title_id") != item["title_id"])):
        retire_older_checkpoint(root, item, state, md, publish=publish)
        checkpoint = None
    historical_names = state.get("superseded", {}).get(item_id, {})
    if remote is None and any(old_name.casefold() == name.casefold()
                              for old_name in historical_names):
        raise Deferred("VERIFYING", "Historical filename is still protected; no repeat PUT")
    checkpoint_verified = False
    retry_ready = bool(checkpoint and checkpoint.get("recovery_status") == "RETRY_READY")
    if checkpoint:
        checkpoint_size = checkpoint.get("size_bytes")
        checkpoint_md5 = str(checkpoint.get("md5") or "").lower()
        checkpoint_sha256 = str(checkpoint.get("sha256") or "").lower()
        if (type(checkpoint_size) is not int or checkpoint_size <= 0
                or not re.fullmatch(r"[0-9a-f]{32}", checkpoint_md5)
                or not re.fullmatch(r"[0-9a-f]{64}", checkpoint_sha256)):
            checkpoint["recovery_status"] = "PENDING_MANUAL"
            checkpoint["recovery_detail"] = "Checkpoint lacks the original verified size/digests"
            raise Deferred("PENDING_MANUAL", checkpoint["recovery_detail"])
        if checkpoint_size != item["size_bytes"]:
            checkpoint["recovery_status"] = "PENDING_MANUAL"
            checkpoint["recovery_detail"] = "Official asset size differs from historical transfer checkpoint"
            raise Deferred("PENDING_MANUAL", checkpoint["recovery_detail"])
        if remote is not None:
            if (str(remote.get("size")) != str(checkpoint_size)
                    or str(remote.get("md5") or "").lower() != checkpoint_md5):
                checkpoint["recovery_status"] = "PENDING_MANUAL"
                checkpoint["recovery_detail"] = "Archive.org manifest conflicts with the original transfer checkpoint"
                raise Deferred("PENDING_MANUAL", checkpoint["recovery_detail"])
            try:
                verify_public_download(archive, name, checkpoint_size, checkpoint_sha256)
            except Deferred as err:
                if err.status != "VERIFYING":
                    checkpoint["recovery_status"] = "PENDING_MANUAL"
                    checkpoint["recovery_detail"] = err.reason
                raise
            checkpoint_verified = True
        elif not retry_ready:
            # The manifest may lag behind the public download endpoint. A
            # matching public file is sufficient evidence to finish safely.
            try:
                verify_public_download(archive, name, checkpoint_size, checkpoint_sha256)
                checkpoint_verified = True
            except Deferred as err:
                if err.status != "VERIFYING":
                    checkpoint["recovery_status"] = "PENDING_MANUAL"
                    checkpoint["recovery_detail"] = err.reason
                    raise
                checks = int(checkpoint.get("reconcile_checks", 0)) + 1
                checkpoint["reconcile_checks"] = checks
                checkpoint["last_checked_at"] = now_utc()
                retries = int(checkpoint.get("retry_uploads", 0))
                if checks >= CHECKPOINT_RETRY_AFTER_CHECKS:
                    if retries >= CHECKPOINT_MAX_UPLOAD_RETRIES:
                        checkpoint["recovery_status"] = "PENDING_MANUAL"
                        checkpoint["recovery_detail"] = (
                            "Public file stayed unavailable after bounded identical-byte retries"
                        )
                        raise Deferred("PENDING_MANUAL", checkpoint["recovery_detail"])
                    checkpoint["recovery_status"] = "RETRY_READY"
                    checkpoint["recovery_detail"] = (
                        "Manifest and public URL still absent after spaced checks; "
                        "identical source bytes may be retried in a later upload slot"
                    )
                else:
                    checkpoint["recovery_status"] = "VERIFYING"
                    checkpoint["recovery_detail"] = err.reason
                raise Deferred("VERIFYING", checkpoint["recovery_detail"])

    if not checkpoint_verified:
        with tempfile.TemporaryDirectory(prefix="psva_batch_") as td:
            local = Path(td) / "origin.vpk"
            md5, sha256 = download_source(item, local, max_file=max_file)
            if checkpoint and (checkpoint.get("sha256") != sha256
                               or str(checkpoint.get("md5") or "").lower() != md5.lower()):
                checkpoint["recovery_status"] = "PENDING_MANUAL"
                checkpoint["recovery_detail"] = "Official asset differs from historical transfer digests"
                raise Deferred("PENDING_MANUAL", checkpoint["recovery_detail"])
            if remote is None:
                owned_metadata(archive, owner)
                final_md = owned_metadata(archive, owner)
                if existing_file(final_md, name) is not None:
                    raise Deferred("REVIEW", "Target appeared during transfer; rerun to verify safely")
                if checkpoint:
                    retries = int(checkpoint.get("retry_uploads", 0)) + 1
                    if retries > CHECKPOINT_MAX_UPLOAD_RETRIES:
                        checkpoint["recovery_status"] = "PENDING_MANUAL"
                        checkpoint["recovery_detail"] = "Automatic identical-byte retry limit reached"
                        raise Deferred("PENDING_MANUAL", checkpoint["recovery_detail"])
                    checkpoint["retry_uploads"] = retries
                    checkpoint["reconcile_checks"] = 0
                    checkpoint["recovery_status"] = "VERIFYING"
                    checkpoint["recovery_detail"] = "Identical checkpoint bytes re-uploaded after spaced absence checks"
                    checkpoint["last_checked_at"] = now_utc()
                else:
                    state["inflight"][item_id] = {
                        "version": item["version"], "source_url": item["source_url"],
                        "archive_identifier": archive, "filename": name,
                        "status": "TRANSFER_PREPARED", "created_at": now_utc(),
                        "size_bytes": item["size_bytes"], "title_id": item["title_id"],
                        "sha256": sha256, "md5": md5,
                        "reconcile_checks": 0, "retry_uploads": 0,
                    }
                write_state(root, state)
                publish(root, [str(STATE)],
                        f"chore: checkpoint Archive.org {'retry ' if checkpoint else ''}transfer for {item_id}",
                        validate=False)
                # Same filename + exact bytes make this an idempotent retry
                # after spaced checks found neither manifest nor public file.
                attempt_upload(item, local, access, secret)
                remote = None
            verify_file_metadata(archive, name, item["size_bytes"], md5, owner)
            verify_public_download(archive, name, item["size_bytes"], sha256)
    path, updated, compact = candidate_proposal(root, item, proposals)
    save_canonical(path, updated, compact)
    state["inflight"].pop(item_id, None)
    write_state(root, state)
    publish(root, [str(path.relative_to(root)), str(STATE)],
            f"chore: publish verified Archive.org VPK for {item_id} v{item['version']}",
            validate=True)
    return "PUBLISHED_VERIFIED", f"{item['size_bytes'] / MIB:.2f} MiB verified; only canonical VPK link/version updated"


def should_stop_batch(status: str) -> bool:
    """A not-yet-public VPK does not block unrelated uploads."""
    return status in {"UPLOAD_RESULT_UNCERTAIN", "CATALOG_PUSH_BLOCKED"}


def audit_existing_hosted(root, reviews, owner, *, fetch=None, max_items=12,
                          run_number=None, deadline=None):
    """Read-only rolling classification; NEVER authorizes a PUT or a new item.

    Inspect only current canonical Archive.org VPK URLs already flagged by
    candidates(). No uploader addresses, secrets, or remote metadata are logged.
    Presence in a manifest is not proof of public bytes or redistribution rights.
    """
    fetch = fetch or fetch_item_metadata
    pending = sorted((r for r in reviews
                      if r.get("review_kind") == "ALREADY_HOSTED_OWNERSHIP_UNCONFIRMED"),
                     key=lambda r: r["app_id"])
    limit = min(max(0, max_items), 12, len(pending))
    rows = []
    if not limit or not owner.strip():
        return {"eligible": len(pending), "checked": 0, "rows": rows}
    if run_number is None:
        try:
            run_number = int(os.environ.get("GITHUB_RUN_NUMBER", "1"))
        except ValueError:
            run_number = 1
    offset = (max(0, run_number - 1) * limit) % len(pending)
    selected = (pending[offset:] + pending[:offset])[:limit]
    for review in selected:
        if deadline is not None and time.monotonic() + 25 >= deadline:
            break
        row = {"app_id": review["app_id"], "archive_identifier": review["archive_identifier"],
               "status": "HOSTED_METADATA_UNAVAILABLE", "file_status": "UNKNOWN"}
        try:
            if not VALID_ID.fullmatch(row["app_id"]):
                raise ValueError()
            app = to_v1(json.loads((root / "apps" / (row["app_id"] + ".json")).read_text("utf-8")))
            link, _ = select_current_download(app.get("links"))
            url = link.get("url") if link else None
            parsed = urlparse(url or "")
            parts = [unquote(p) for p in parsed.path.split("/") if p]
            if (parsed.scheme != "https" or parsed.username or parsed.password or parsed.port
                    or parsed.query or parsed.fragment or archive_id(url) != row["archive_identifier"]
                    or len(parts) < 3 or parts[0] != "download"
                    or any(p in {".", ".."} for p in parts)
                    or not parts[-1].lower().endswith(".vpk")):
                row["status"] = "HOSTED_URL_REVIEW"
            else:
                md = fetch(row["archive_identifier"])
                if isinstance(md, dict) and isinstance(md.get("metadata"), dict):
                    uploader = md["metadata"].get("uploader")
                    if item_owned_by_account(md, owner)[0]:
                        row["status"] = "HOSTED_OWNED"
                    elif isinstance(uploader, str) and uploader.strip():
                        row["status"] = "HOSTED_EXTERNAL"
                    else:
                        row["status"] = "HOSTED_OWNER_UNKNOWN"
                    if isinstance(md.get("files"), list):
                        name = "/".join(parts[2:])
                        matches = [f for f in md["files"] if isinstance(f, dict)
                                   and f.get("name") == name]
                        row["file_status"] = ("PRESENT" if len(matches) == 1 else
                                              "MISSING" if not matches else "CONFLICT")
        except Exception:
            # A temporary read failure must never interrupt preservation.
            row["status"] = "HOSTED_METADATA_UNAVAILABLE"
        rows.append(row)
    return {"eligible": len(pending), "checked": len(rows), "rows": rows}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--max-files", type=int, default=12)
    parser.add_argument("--max-file-mib", type=int, default=200)
    parser.add_argument("--max-batch-mib", type=int, default=800)
    parser.add_argument("--max-minutes", type=int, default=38)
    parser.add_argument("--execute", action="store_true")
    parser.add_argument("--report", type=Path, default=Path("archive-batch-report/run.json"))
    args = parser.parse_args()
    if (not 1 <= args.max_files <= HARD_MAX_FILES
            or not 1 <= args.max_file_mib * MIB <= HARD_MAX_FILE
            or not 1 <= args.max_batch_mib * MIB <= HARD_MAX_BATCH
            or not 1 <= args.max_minutes <= 38):
        parser.error("Requested batch limits exceed the supported safe range")
    root = args.root.resolve()
    state = load_state(root)
    policy = load_policy(root)
    # Read the canonical apps/ files directly; Orbit is useful for update
    # detection, not a prerequisite for preserving the current catalog VPK.
    candidates_list, reviews = candidates(root)
    active_ids = {item["app_id"] for item in candidates_list}
    deferred_queue = {
        record["app_id"]: dict(record)
        for record in state.get("deferred", [])
        if record["app_id"] in active_ids
        and policy_entry(policy, record["app_id"]).get("enabled") is True
    }
    priority_state = dict(state, deferred=list(deferred_queue.values()))
    candidates_list = prioritize_deferred(candidates_list, priority_state)
    proposal_map = {}
    deadline = time.monotonic() + args.max_minutes * 60
    results = []
    historical = None
    stopped = False
    attempts, total = 0, 0
    checkpoint_state_dirty = False
    queue_persist_allowed = True
    uploads_ready = (os.environ.get("GITHUB_REPOSITORY") == "VegettoSan/PSVitaAlive"
                     and os.environ.get("GITHUB_REF") == "refs/heads/main")
    if args.execute and not uploads_ready:
        parser.error("Write mode is only permitted in the official main branch")
    creds = tuple(os.environ.get(key, "") for key in
                  ("IA_ACCESS_KEY", "IA_SECRET_KEY", "IA_EXPECTED_UPLOADER"))
    if args.execute and not all(x.strip() for x in creds):
        parser.error("Missing Archive.org secrets for real upload")
    checkpoint_reconciliations = 0
    for candidate_index, item in enumerate(candidates_list):
        app_id = item["app_id"]
        if policy_entry(policy, app_id).get("enabled") is not True:
            deferred_queue.pop(app_id, None)
            continue

        checkpoint = state.get("inflight", {}).get(app_id) if args.execute else None
        matching_checkpoint = checkpoint_matches_item(checkpoint, item)
        retry_ready = bool(matching_checkpoint and checkpoint.get("recovery_status") == "RETRY_READY")
        checkpoint_reconcile = bool(matching_checkpoint and not retry_ready)
        if matching_checkpoint and checkpoint.get("recovery_status") == "PENDING_MANUAL":
            results.append({"app_id": app_id, "status": "PENDING_MANUAL",
                            "bytes": checkpoint.get("size_bytes", item["size_bytes"]),
                            "detail": checkpoint.get("recovery_detail", "Checkpoint requires manual review")})
            deferred_queue.pop(app_id, None)
            continue

        size = item["size_bytes"]
        if args.execute and checkpoint_reconcile:
            if not checkpoint_recheck_due(checkpoint):
                results.append({"app_id": app_id, "status": "VERIFYING", "bytes": checkpoint.get("size_bytes", size),
                                "detail": "Checkpoint verification is cooling down until the next scheduled check"})
                enqueue_deferred(deferred_queue, item, "VERIFYING")
                continue
            if checkpoint_reconciliations >= MAX_CHECKPOINT_RECONCILIATIONS:
                results.append({"app_id": app_id, "status": "VERIFYING", "bytes": checkpoint.get("size_bytes", size),
                                "detail": "Checkpoint verification deferred; fresh preservation has priority"})
                enqueue_deferred(deferred_queue, item, "VERIFYING")
                continue
            try:
                size = checkpoint["size_bytes"]
                if type(size) is not int or size <= 0:
                    raise ValueError()
                item = dict(item, size_bytes=size, source_sha256=checkpoint.get("sha256"))
            except (KeyError, TypeError, ValueError):
                results.append({"app_id": app_id, "status": "PENDING_MANUAL", "bytes": size,
                                "detail": "Checkpoint has no valid original VPK size"})
                deferred_queue.pop(app_id, None)
                continue
            if time.monotonic() + 180 >= deadline:
                results.append({"app_id": app_id, "status": "VERIFYING", "bytes": size,
                                "detail": "Time budget reserved for current preservation work"})
                enqueue_deferred(deferred_queue, item, "VERIFYING")
                continue
            checkpoint_reconciliations += 1
        elif args.execute:
            if attempts >= args.max_files or total >= args.max_batch_mib * MIB:
                results.append({"app_id": app_id, "status": "DEFERRED", "bytes": size, "estimated": True})
                enqueue_deferred(deferred_queue, item, "DEFERRED")
                continue
            if time.monotonic() + 180 >= deadline:
                results.append({"app_id": app_id, "status": "TIME_BUDGET_PENDING", "bytes": size, "estimated": True})
                enqueue_deferred(deferred_queue, item, "TIME_BUDGET_PENDING")
                continue
            try:
                size, digest = official_asset_metadata(item)
                item = dict(item, size_bytes=size, source_sha256=digest)
            except Deferred as err:
                results.append({"app_id": app_id, "status": err.status, "bytes": size,
                                "estimated": True, "detail": err.reason})
                print(f"{app_id}: {err.status} — {err.reason}", flush=True)
                if err.status in {"WAITING_SOURCE", "WAITING_ARCHIVE"}:
                    enqueue_deferred(deferred_queue, item, err.status, move_to_end=True)
                else:
                    deferred_queue.pop(app_id, None)
                continue

        if size > args.max_file_mib * MIB:
            status = "PENDING_MANUAL" if checkpoint_reconcile else "TOO_LARGE_PENDING"
            results.append({"app_id": app_id, "status": status, "bytes": size})
            deferred_queue.pop(app_id, None)
            continue
        if not checkpoint_reconcile:
            if attempts >= args.max_files or total + size > args.max_batch_mib * MIB:
                results.append({"app_id": app_id, "status": "DEFERRED", "bytes": size})
                enqueue_deferred(deferred_queue, item, "DEFERRED")
                continue
            if time.monotonic() + 180 >= deadline:
                results.append({"app_id": app_id, "status": "TIME_BUDGET_PENDING", "bytes": size})
                enqueue_deferred(deferred_queue, item, "TIME_BUDGET_PENDING")
                continue
            attempts += 1
            total += size
        if not args.execute:
            results.append({"app_id": app_id, "status": "SELECTED_PREVIEW", "bytes": size})
            continue

        state["deferred"] = list(deferred_queue.values())
        try:
            status, detail = run_one(root, item, proposal_map, state, creds,
                                     max_file=min(args.max_file_mib * MIB, size))
        except Deferred as err:
            status, detail = err.status, err.reason
            if matching_checkpoint and status == "PENDING_MANUAL":
                checkpoint["recovery_status"] = "PENDING_MANUAL"
                checkpoint["recovery_detail"] = detail
        except Exception:
            status, detail = "PENDING_MANUAL", "Unexpected error; no automatic retry"
            if matching_checkpoint:
                checkpoint["recovery_status"] = "PENDING_MANUAL"
                checkpoint["recovery_detail"] = detail
        results.append({"app_id": app_id, "status": status, "bytes": size, "detail": detail})
        print(f"{app_id}: {status} — {detail}", flush=True)
        if mark_checkpoint_checked(state, app_id):
            checkpoint_state_dirty = True
        if status in {"WAITING_SOURCE", "WAITING_ARCHIVE", "VERIFYING",
                      "UPLOAD_RESULT_UNCERTAIN", "REVIEW"}:
            enqueue_deferred(deferred_queue, item, status, move_to_end=True)
        elif status != "CATALOG_PUSH_BLOCKED":
            deferred_queue.pop(app_id, None)
        if should_stop_batch(status):
            stopped = True
            if status == "CATALOG_PUSH_BLOCKED":
                queue_persist_allowed = False
            else:
                for pending_item in candidates_list[candidate_index + 1:]:
                    pending_id = pending_item["app_id"]
                    if policy_entry(policy, pending_id).get("enabled") is True:
                        enqueue_deferred(deferred_queue, pending_item, "BATCH_INTERRUPTED")
            break
        time.sleep(8)
    if args.execute and queue_persist_allowed:
        persist_deferred_queue(root, state, deferred_queue,
                               force=checkpoint_state_dirty)
    # Superseded versions remain in the checkpoint file for audit, but do
    # not consume verification or upload time reserved for current catalog VPKs.
    ownership_audit = audit_existing_hosted(root, reviews, creds[2] if args.execute else "",
                                            deadline=deadline)
    report = {
        "mode": "EXECUTE" if args.execute else "DRY_RUN",
        "ownership_audit": ownership_audit,
        "limits": {"files": args.max_files, "file_mib": args.max_file_mib,
                   "batch_mib": args.max_batch_mib, "minutes": args.max_minutes},
        "results": results, "review_count": len(reviews),
        "reviews": reviews, "generated_at": now_utc(),
        "historical_recovery": historical,
        "historical_checkpoints": state.get("superseded", {}),
        "deferred_queue_next_run": state.get("deferred", []),
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", "utf-8")
    summary = ["# Archive.org VPK backup batch", "",
               f"Mode: **{report['mode']}** — selected apps only, no third-party items.", "",
               "| App | Result | MiB |", "|---|---|---:|"]
    summary += [f"| {row['app_id']} | {row['status']} | {row['bytes']/MIB:.2f} |"
                for row in results]
    from collections import Counter
    tally = Counter(x["status"] for x in reviews)
    if historical:
        summary += ["", f"Historical check: **{historical['app_id']} "
                    f"{historical['version']} — {historical['status']}**"]
    summary += ["", f"Historical checkpoints retained: **{sum(len(entries) for entries in state.get('superseded', {}).values())}**",
                f"Deferred FIFO queue for next run: **{len(state.get('deferred', []))} applications**",
                f"Current-catalog backup review notices: **{len(reviews)}**",
                f"By reason class: **{', '.join(f'{name}={amount}' for name, amount in sorted(tally.items())) or 'none'}**",
                f"Already hosted, ownership not confirmed: **{ownership_audit['eligible']}**; "
                f"read-only ownership checks this run: **{ownership_audit['checked']}**",
                "Ownership audit: " + (", ".join(f"{k}={v}" for k, v in sorted(Counter(r["status"] for r in ownership_audit["rows"]).items())) or "none"),
                "These review notices are not uninstalled apps or missing upstream updates.",
                "See run.json for each app_id and exact reason.",
                "All generated catalogs are owned exclusively by validate.yml."]
    text = "\n".join(summary) + "\n"
    print(text, flush=True)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as fh:
            fh.write(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
