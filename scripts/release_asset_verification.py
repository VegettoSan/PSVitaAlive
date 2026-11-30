"""Bounded, read-only verification of direct release VPKs.

Never executes a VPK or extracts it onto the runner. Only an exact Title ID,
a complete CRC check, and unambiguous variant selection authorize a change.
"""
from __future__ import annotations

import hashlib
import re
import struct
import tempfile
import time
import zipfile
from pathlib import Path
from urllib.parse import urljoin, urlparse

import requests

from scripts.audit_zip_vpks import check_entries, check_inner, MAX_VPK
from scripts.archive_backup_batch import Deferred, stream_download
from scripts.sync_release_updates import release_asset_url_matches, approved_external_asset, SCUMMVM_APPROVED

MIB = 1024 * 1024
MAX_TOTAL = 768 * MIB
MAX_DOWNLOADS = 32
MAX_ASSETS_PER_RELEASE = 12
MAX_SECONDS = 480

# Explicit primary variant decisions, scoped to the registered repo AND app.
# These are not fallback guesses and do not bypass Title ID or CRC checks.
PRIMARY = {
    ("scoobydouche/vitakotor", "kotor"): r"KOTOR\.vpk",
    ("metalsyntax/zenonia4-psvita-port", "zenonia-4-vita"): r"zenonia_4_pace\.vpk",
    ("sanch0se/azahar-vita-mh4u", "monster-hunter-4-ultimate"): r"Azahar-MH4U-[0-9][A-Za-z0-9._-]*\.vpk",
}


def package_title(path):
    """Read only bounded SFO metadata; full validation follows separately."""
    with zipfile.ZipFile(path) as z:
        if check_entries(z.infolist()):
            raise ValueError("invalid VPK entries")
        info = z.getinfo("sce_sys/param.sfo")
        if not 20 <= info.file_size <= 65536:
            raise ValueError("invalid SFO length")
        with z.open(info) as f:
            data = f.read(65537)
    if len(data) != info.file_size or data[:4] != b"\x00PSF":
        raise ValueError("invalid SFO")
    _, _, keys, values, count = struct.unpack_from("<4sIIII", data)
    if not 0 < count <= 512 or not 20 + count * 16 <= keys <= values <= len(data):
        raise ValueError("invalid SFO tables")
    ids = []
    for i in range(count):
        keyoff, fmt, length, maximum, offset = struct.unpack_from("<HHIII", data, 20 + 16*i)
        start = keys + keyoff
        if not keys <= start < values:
            raise ValueError("invalid SFO key")
        end = data.find(b"\x00", start, values)
        if end < 0:
            raise ValueError("invalid SFO key termination")
        if data[start:end] != b"TITLE_ID":
            continue
        if fmt != 0x0204 or not 1 <= length <= maximum or values + offset + length > len(data):
            raise ValueError("invalid SFO Title ID bounds")
        ids.append(data[values+offset:values+offset+length].rstrip(b"\x00").decode("ascii").upper())
    if len(ids) != 1 or not re.fullmatch(r"[A-Z0-9]{9}", ids[0]):
        raise ValueError("invalid SFO Title ID")
    return ids[0]


def gitlab_download(url, path, maximum, *, deadline, hosts=("gitlab.com", "www.gitlab.com")):
    """Bounded HTTPS download with strict per-hop host allowlist."""
    size = 0
    digest = hashlib.sha256()
    with requests.Session() as session:
        for _ in range(6):
            u = urlparse(url)
            if (u.scheme != "https" or u.hostname not in hosts
                    or u.username or u.password or u.port or time.monotonic() >= deadline):
                raise ValueError("untrusted GitLab redirect or time budget")
            with session.get(url, stream=True, allow_redirects=False, timeout=(15, 30)) as response:
                if response.status_code in {301, 302, 303, 307, 308}:
                    if not response.headers.get("Location"):
                        raise ValueError("redirect without destination")
                    url = urljoin(url, response.headers["Location"])
                    continue
                if response.status_code != 200:
                    raise ValueError("GitLab download unavailable")
                length = response.headers.get("Content-Length")
                if length and (not length.isdigit() or int(length) > maximum):
                    raise ValueError("GitLab size limit")
                with path.open("wb") as out:
                    for chunk in response.iter_content(128 * 1024):
                        size += len(chunk)
                        if size > maximum or time.monotonic() >= deadline:
                            raise ValueError("GitLab download budget")
                        digest.update(chunk)
                        out.write(chunk)
                return size, "", digest.hexdigest()
    raise ValueError("too many GitLab redirects")


class ReleaseInspector:
    def __init__(self, *, rotation=0):
        self.rotation = rotation
        self.deadline = time.monotonic() + MAX_SECONDS
        self.bytes = 0
        self.downloads = 0
        self.cache = {}

    def inspect(self, asset, platform):
        url = asset["download_url"]
        declared = asset.get("size")
        key = (platform, url, declared)
        if key in self.cache:
            return self.cache[key]
        if type(declared) is not int or declared <= 0:
            declared = None
        maximum = min(MAX_VPK, MAX_TOTAL - self.bytes)
        if declared is not None:
            maximum = min(maximum, declared)
        if (maximum <= 0 or (declared is not None and declared > maximum)
                or self.downloads >= MAX_DOWNLOADS or time.monotonic() >= self.deadline):
            return None, "direct VPK inspection budget or size limit"
        self.downloads += 1
        # Reserve worst-case bytes, including incomplete downloads.
        self.bytes += maximum
        try:
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / "release.vpk"
                if platform == "scummvm-official":
                    if url != SCUMMVM_APPROVED["url"]:
                        raise ValueError("unapproved official package")
                    size, _, sha = gitlab_download(url, path, maximum, deadline=self.deadline,
                                                   hosts=("downloads.scummvm.org",))
                    if sha != SCUMMVM_APPROVED["sha256"]:
                        raise ValueError("official package digest mismatch")
                else:
                    downloader = stream_download if platform == "github" else gitlab_download
                    size, _, sha = downloader(url, path, maximum, deadline=self.deadline)
                if size <= 0 or (declared is not None and size != declared):
                    raise ValueError("asset size mismatch")
                title = package_title(path)
                if check_inner(path, title, self.deadline) != "VALID":
                    raise ValueError("VPK structure or CRC verification failed")
                result = ({"title_id": title, "sha256": sha, "size": size}, "verified")
        except (Deferred, requests.RequestException, OSError, ValueError, KeyError,
                UnicodeError, struct.error, zipfile.BadZipFile, RuntimeError, NotImplementedError, EOFError):
            result = (None, "direct VPK download/identity/integrity verification failed")
        self.cache[key] = result
        return result

    def select_external(self, app, item, repo, asset):
        if not approved_external_asset(app, item, repo, asset.get("download_url")):
            return None, "unapproved external VPK"
        proof, reason = self.inspect(asset, "scummvm-official")
        if proof is None:
            return None, reason
        if (proof["title_id"] != str(app.get("title_id") or "").upper()
                or proof["sha256"] != SCUMMVM_APPROVED["sha256"]):
            return None, "external VPK Title ID or digest mismatch"
        print("VERIFIED OFFICIAL", app["id"], proof, flush=True)
        return dict(asset, size=proof["size"]), "verified"

    def select(self, app, item, repo, assets):
        platform = item.get("platform")
        tag = str(item.get("tag") or "")
        if not assets or len(assets) > MAX_ASSETS_PER_RELEASE:
            return None, "direct VPK asset count exceeds inspection limits"
        title = str(app.get("title_id") or "").upper()
        if not re.fullmatch(r"[A-Z0-9]{9}", title):
            return None, "canonical Title ID invalid"
        if any(not release_asset_url_matches(a.get("download_url"), repo, platform, tag) for a in assets):
            return None, "unique VPK lacks a trusted GitHub/GitLab release link"
        matches = []
        for asset in assets:
            proof, reason = self.inspect(asset, platform)
            if proof is None:
                return None, reason
            if proof["title_id"] == title:
                matches.append((asset, proof))
        if not matches:
            return None, "no verified VPK matches canonical Title ID"
        if len(matches) == 1:
            choice = matches[0]
        elif len({proof["sha256"] for _, proof in matches}) == 1:
            # Byte-identical aliases are interchangeable; favor immutable
            # versioned filenames over convenience aliases called latest.
            choice = min(matches, key=lambda pair: (
                "latest" in str(pair[0].get("name", "")).casefold(),
                str(pair[0].get("name", "")).casefold(),
                pair[0]["download_url"]))
        else:
            rule = PRIMARY.get((repo.lower(), app.get("id")))
            primary = [pair for pair in matches if rule and re.fullmatch(
                rule, str(pair[0].get("name", "")), re.I)]
            if len(primary) != 1:
                return None, "multiple distinct verified VPK variants; manual review"
            choice = primary[0]
        asset, proof = choice
        print("VERIFIED", app.get("id"), title, repr(asset.get("name")),
              "sha256=" + proof["sha256"], "size=" + str(proof["size"]), flush=True)
        return dict(asset, size=proof["size"]), "verified"
