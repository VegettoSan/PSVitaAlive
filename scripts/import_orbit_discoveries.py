"""Import reviewed Orbit discoveries into canonical PSVitaAlive sources.

No direct changes to generated catalogs; the canonical validator and backup
workflow are authoritative. Automatic registration is independent of license metadata; preservation uses the existing policy.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import posixpath
import json
import os
import re
import stat
import subprocess
import tempfile
import time
import zipfile
from collections import Counter
from datetime import date, datetime, timedelta, timezone
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import quote, unquote, urlsplit

import requests
from PIL import Image
from scripts.catalog_schema_v2 import to_v1, to_v2
from scripts.vpk_display_name import vpk_display_name
from scripts import orbit_auto_selection as auto
from scripts.initial_release_channel import initial_prerelease, PRERELEASE_QUERY, prerelease_label
from scripts.archive_backup_batch import Deferred, download_source, official_asset_metadata
from scripts.archive_new_items_batch import automatic_identity, validate_vpk_title
from scripts.sync_release_updates import normalized_repo, release_asset_url_matches

ROOT = Path(__file__).resolve().parents[1]
POLICY = Path("config/orbit_publication_approved.json")
ORBIT_REPO = "VegettoSan/PsVita-Homebrews-New-Releases"
ORBIT_BASE = "https://raw.githubusercontent.com/" + ORBIT_REPO + "/"
CANONICAL = "https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/"
MAX_VPK = auto.MAX_VPK_BYTES
MAX_MEDIA = 2 * 1024 * 1024
MAX_UNPACKED = auto.MAX_STANDARD_EXPANDED
MAX_AUTOMATIC_SECONDS = 480
MAX_AUTOMATIC_VPK_BYTES = 768 * 1024 * 1024


def release_version_label(tag: str) -> str:
    """Strip only a version prefix before a digit; preserve nonnumeric labels."""
    return re.sub(r"^[vV](?=\d)", "", tag)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def validate_automatic_limits(config):
    seconds, vpk_bytes = config.get("time_budget_seconds"), config.get("vpk_budget_bytes")
    require(type(seconds) is int and type(vpk_bytes) is int
            and 1 <= seconds <= MAX_AUTOMATIC_SECONDS
            and MAX_VPK <= vpk_bytes <= MAX_AUTOMATIC_VPK_BYTES,
            "Unsafe automatic policy")


def read_json(path):
    return to_v1(json.loads(path.read_text("utf-8")))


class GitHubResourceNotFound(ValueError):
    pass


def public_bytes(url, limit, api=False):
    headers = {"User-Agent": "PSVitaAlive-Orbit-Publisher", "Accept-Encoding": "identity"}
    if api:
        require(url.startswith("https://api.github.com/"), "Untrusted API endpoint")
        headers["Accept"] = "application/vnd.github+json"
        if os.environ.get("GH_TOKEN"):
            headers["Authorization"] = "Bearer " + os.environ["GH_TOKEN"]
    else:
        require(url.startswith("https://raw.githubusercontent.com/"), "Untrusted raw endpoint")
    with requests.Session() as session:
        session.trust_env = False
        with session.get(url, headers=headers, stream=True, allow_redirects=False, timeout=(5, 15)) as response:
            if api and response.status_code == 404:
                raise GitHubResourceNotFound("Upstream HTTP 404")
            require(response.status_code == 200, "Upstream HTTP " + str(response.status_code))
            result = bytearray()
            for chunk in response.iter_content(65536):
                result.extend(chunk)
                require(len(result) <= limit, "Upstream byte limit")
            return bytes(result)


def api_json(repo, endpoint):
    return json.loads(public_bytes("https://api.github.com/repos/" + (repo + "/" + endpoint).rstrip("/"),
                                   2 * 1024 * 1024, api=True))


def resolve_orbit_revision(requested=""):
    """Resolve main once, or use the exact checkpoint from the producer event."""
    revision = requested
    if not revision:
        ref = api_json(ORBIT_REPO, "git/ref/heads/main")
        require(ref.get("ref") == "refs/heads/main" and ref.get("object", {}).get("type") == "commit",
                "Invalid Orbit main ref")
        revision = ref["object"]["sha"]
    require(isinstance(revision, str) and re.fullmatch(r"[0-9a-f]{40}", revision),
            "Invalid Orbit checkpoint SHA")
    return revision


def read_orbit_json(revision, filename, limit, expected_hash=""):
    """Both files are read from the same immutable, fixed-repository revision."""
    require(re.fullmatch(r"[0-9a-f]{40}", revision), "Invalid Orbit checkpoint SHA")
    require(filename in {"candidates.json", "enrichment_state.json"}, "Invalid Orbit snapshot file")
    if expected_hash:
        require(re.fullmatch(r"[0-9a-f]{64}", expected_hash), "Invalid Orbit snapshot hash")
    raw = public_bytes(ORBIT_BASE + revision + "/data/discovery/" + filename, limit)
    digest = hashlib.sha256(raw).hexdigest()
    require(not expected_hash or digest == expected_hash, "Orbit snapshot hash mismatch: " + filename)
    value = json.loads(raw)
    require(isinstance(value, dict), "Invalid Orbit snapshot document")
    print(f"Orbit snapshot {revision} {filename} sha256={digest} bytes={len(raw)}", flush=True)
    return value


def reviewed_license(root, app_id, repo, tag):
    """Recheck exact release-specific notice before copying or preserving."""
    policy = json.loads((root / POLICY).read_text("utf-8"))
    matches = [p for p in policy["approved"] if p["id"] == app_id
               and p["project"].casefold() == repo.casefold() and p["tag"] == tag]
    if not matches:
        path = root / auto.RECEIPTS / (app_id + ".json")
        require(path.is_file(), "Release has no automatic license receipt")
        receipt = json.loads(path.read_text("utf-8"))
        require(receipt.get("schema_version") == 1 and receipt.get("app_id") == app_id
                and str(receipt.get("repo", "")).casefold() == repo.casefold()
                and receipt.get("tag") == tag and receipt.get("license") == "MIT",
                "Automatic license receipt does not match release")
        notice = auto.mit_notice(repo, tag, api_json, public_bytes)
        require(notice == receipt.get("license_notice"), "Automatic license notice changed")
        return notice
    require(len(matches) == 1, "Conflicting reviewed redistribution permission")
    spec = matches[0]
    require(spec["license"] == "MIT" and spec["license_path"] == "LICENSE",
            "Only reviewed MIT notices in the initial policy")
    expected = spec["license_text"].strip()
    require("Permission is hereby granted" in expected and "Copyright" in expected,
            "Incomplete license notice")
    raw = public_bytes("https://raw.githubusercontent.com/" + repo + "/" +
                       quote(tag, safe="") + "/LICENSE", 65536).decode("utf-8")
    require(raw.strip() == expected, "License notice changed")
    return raw.strip()


def validate_approval(spec, entry):
    require(re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", spec["id"]), "Invalid app ID")
    require(re.fullmatch(r"[A-Z0-9]{9}", spec["title_id"]), "Invalid Title ID")
    require(re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", spec["project"])
            and not any(p in (".", "..") for p in spec["project"].split("/")), "Invalid project")
    require(spec["status"] in ({"Legacy", "Archive"} if spec.get("automatic") else {"Legacy"}), "Unapproved discovery status")
    require(entry.get("key") == spec["candidate_key"] and
            entry.get("project", "").casefold() == spec["project"].casefold()
            and entry.get("platform") == "github", "Orbit candidate identity changed")


def current_release(spec):
    repo = spec["project"]
    try:
        return api_json(repo, "releases/latest")
    except GitHubResourceNotFound:
        if not (spec.get("automatic") and spec.get("release_channel") == "prerelease_only"):
            raise
    return initial_prerelease(api_json(repo, PRERELEASE_QUERY))


def select_release(spec, release):
    prerelease = bool(spec.get("automatic") and spec.get("release_channel") == "prerelease_only")
    require(isinstance(release, dict) and release.get("draft") is False
            and release.get("prerelease") is prerelease and release.get("tag_name") == spec["tag"],
            "Latest eligible release differs from reviewed tag")
    published = date.fromisoformat(str(release.get("published_at", ""))[:10])
    require(published <= date.today(), "Future release date")
    if not spec.get("automatic"):
        require(published < date(2022, 1, 1), "Historical reviewed pilot release expected")
    assets = [a for a in release.get("assets", []) if isinstance(a, dict)
              and str(a.get("name", "")).lower().endswith(".vpk")]
    require(len(assets) == 1 and assets[0].get("state") == "uploaded", "No unique uploaded VPK")
    asset = assets[0]
    url = asset.get("browser_download_url")
    require(release_asset_url_matches(url, spec["project"].lower(), "github", spec["tag"]), "VPK provenance mismatch")
    require(type(asset.get("size")) is int and 0 < asset["size"] <= MAX_VPK, "VPK size outside pilot budget")
    return asset, published.isoformat()


def full_package(path, expected, *, expected_expanded_bytes=None):
    large = expected_expanded_bytes is not None
    if large:
        require(type(expected_expanded_bytes) is int and MAX_UNPACKED < expected_expanded_bytes <= auto.MAX_LARGE_EXPANDED,
                "Invalid expanded VPK evidence")
    validate_vpk_title(path, expected)
    with zipfile.ZipFile(path) as z:
        infos = z.infolist()
        names = [i.filename for i in infos]
        require(len(names) <= 10000 and len(names) == len(set(names)), "Duplicate or excessive ZIP entries")
        expanded = sum(i.file_size for i in infos)
        require(expanded <= (auto.MAX_LARGE_EXPANDED if large else MAX_UNPACKED), "VPK expands beyond pilot budget")
        if large:
            require(expanded == expected_expanded_bytes, "VPK expanded size changed since enrichment")
        for i in infos:
            require(not i.filename.startswith("/") and ".." not in i.filename.split("/")
                    and "\\" not in i.filename and ":" not in i.filename and not i.flag_bits & 1
                    and not stat.S_ISLNK(i.external_attr >> 16), "Unsafe ZIP entry")
        require(z.getinfo("eboot.bin").file_size > 0, "Executable entry invalid")
        limit = time.monotonic() + (90 if large else 45)
        total = 0
        for i in infos:
            if i.is_dir():
                require(i.file_size == 0, "Directory contains data")
                continue
            with z.open(i) as src:
                while chunk := src.read(262144):
                    total += len(chunk)
                    require(total <= expanded and time.monotonic() <= limit, "VPK CRC verification budget exceeded")
        require(total == expanded, "VPK expanded size mismatch")


def png_bytes(raw):
    if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) > MAX_MEDIA:
        return False
    try:
        with Image.open(io.BytesIO(raw)) as image:
            require(image.format == "PNG" and not getattr(image, "is_animated", False)
                    and 0 < image.width <= 4096 and 0 < image.height <= 4096
                    and image.width * image.height <= 4*1024*1024, "Invalid PNG dimensions")
            image.verify()
        with Image.open(io.BytesIO(raw)) as image:
            image.load()
        return True
    except (ValueError, OSError, SyntaxError, Image.DecompressionBombError):
        return False


def native_media(path, app_id, *, allow_missing_icon=False):
    """First pilot uses real VPK artwork, not guessed external URLs."""
    result, seen = {}, set()
    icon = None
    shots = []
    choices = ("sce_sys/icon0.png", "sce_sys/pic0.png", "sce_sys/livearea/pic0.png",
               "sce_sys/livearea/contents/bg.png", "sce_sys/livearea/contents/bg0.png",
               "sce_sys/livearea/contents/background.png", "sce_sys/bg.png")
    with zipfile.ZipFile(path) as z:
        for source in choices:
            try:
                entry = z.getinfo(source)
            except KeyError:
                continue
            if not 0 < entry.file_size <= MAX_MEDIA:
                continue
            raw = z.read(entry)
            if not png_bytes(raw):
                continue
            digest = hashlib.sha256(raw).hexdigest()
            if digest in seen:
                continue
            seen.add(digest)
            dest = Path("apps/media") / app_id / (digest + ".png")
            result[dest] = raw
            url = CANONICAL + dest.as_posix()
            if source == choices[0]:
                icon = url
            else:
                shots.append(url)
    require(icon is not None or allow_missing_icon, "No valid VPK icon")
    return icon, shots[:5], result


def category_icon(root, category):
    """Use the existing category asset, never a GitHub HTML/blob URL."""
    relative = category.get("icon")
    require(isinstance(relative, str) and re.fullmatch(r"icons/[a-z0-9-]+\.png", relative),
            "Invalid canonical category fallback")
    path = root / "categories" / relative
    require(path.is_file() and png_bytes(path.read_bytes()), "Missing or invalid category fallback")
    return CANONICAL + "categories/" + relative


def repository_icon(repo, tag, app_id, default_branch=""):
    """Bounded same-repository search; only decoded, non-animated PNG assets."""
    common = ("sce_sys/icon0.png", "icon0.png", "icon.png",
              "assets/icon0.png", "assets/icon.png", "resources/icon.png",
              "vita/sce_sys/icon0.png", "src/sce_sys/icon0.png")
    refs = list(dict.fromkeys(ref for ref in (tag, default_branch)
                              if isinstance(ref, str) and ref and len(ref) <= 100))
    for ref in refs:
        candidates = list(common)
        try:
            tree = api_json(repo, "git/trees/" + quote(ref, safe="") + "?recursive=1")
            extra = sorted(t["path"] for t in tree.get("tree", [])
                           if isinstance(t, dict) and t.get("type") == "blob"
                           and isinstance(t.get("path"), str)
                           and re.fullmatch(r"(?:[A-Za-z0-9_.-]+/){0,4}(?:icon0|icon|appicon)\.png", t["path"], re.I)
                           and not any(x.casefold() in {"..", ".", "vendor", "third_party", "node_modules", "tests", "test"}
                                       for x in t["path"].split("/")))
            candidates.extend(x for x in extra if x not in candidates)
        except (ValueError, TypeError, KeyError, requests.RequestException):
            pass
        for relative in candidates[:12]:
            url = ("https://raw.githubusercontent.com/" + repo + "/" +
                   quote(ref, safe="") + "/" + quote(relative, safe="/"))
            try:
                raw = public_bytes(url, MAX_MEDIA)
                if not png_bytes(raw):
                    continue
            except (ValueError, OSError, requests.RequestException):
                continue
            dest = Path("apps/media") / app_id / (hashlib.sha256(raw).hexdigest() + ".png")
            return CANONICAL + dest.as_posix(), {dest: raw}
    return None, {}


SCREENSHOT_FORMATS = {"PNG": ".png", "JPEG": ".jpg", "WEBP": ".webp"}
SCREENSHOT_FOLDERS = {"screenshot", "screenshots", "screen", "screens", "screen-shot",
                      "screen-shots", "screen-shot-gallery", "capture", "captures", "captura",
                      "capturas", "shot", "shots", "gallery", "galeria", "preview", "previews",
                      "gameplay", "pantallazos", "captures-ecran", "capturas-de-pantalla"}
SCREENSHOT_PLATFORM_FOLDER = re.compile(r"(?:(?:ps-vita|psvita|vita|ps-tv|pstv)-(?:screenshots?|screens|captures?)|"
                                        r"(?:screenshots?|screens|captures?)-(?:ps-vita|psvita|vita|ps-tv|pstv))")
SCREENSHOT_EXCLUDED_FOLDERS = {"sce-sys", "livearea", "vendor", "third-party", "external",
                               "extern", "ext", "dependencies", "submodules", "node-modules",
                               "test", "tests", "fixtures", "icons", "logos", "banners",
                               "sprites", "textures", "fonts"}
SCREENSHOT_NAME = re.compile(r"(?:screen-?shot|(?:screen|capture|captura)-?\d|"
                             r"gameplay|in-?game|title-?screen|preview(?:-?\d|$))")
SCREENSHOT_DECORATION = re.compile(r"(?:^|-)(?:pic0|bg[0-9]*|background|logo|badge|"
                                  r"icon[0-9]*|banner|sprite|texture|font|thumbnail|cover|"
                                  r"avatar|loading|overlay|button|cursor|spinner)(?:-|$)")


def screenshot_tokens(name):
    return re.sub(r"[\s_.-]+", "-", name.casefold()).strip("-")


README_SIZE = 160 * 1024
README_PATH = re.compile(r"(?:docs/)?readme(?:[._-][a-z]{2,3}(?:[-_][a-z]{2,4})?)?\.(?:md|markdown)", re.I)
README_CAPTURE = re.compile(r"\b(?:screen[ -]?shots?|gameplay|in[- ]game|capturas?(?: de pantalla)?|"
                            r"pantallazos?|captures? d[’']écran|game running|jugabilidad)\b", re.I)
README_DECORATION = re.compile(r"\b(?:badge|logo|banner|icon|[ií]cono|button|bot[oó]n|"
                               r"thumbnail|cover|portada|workflow|build status|status badge|"
                               r"download|descarga|patreon|sponsor|discord|donate|qr code)\b", re.I)
README_IMAGES = re.compile(
    r"!\[(?P<alt>[^\]\n]{0,240})\](?:\(\s*(?P<url><[^>\n]{1,350}>|[^)\s]{1,350})"
    r"""(?:[ \t]+["'][^\n]{0,240}["'])?\s*\)|\[(?P<ref>[^\]\n]{0,240})\])"""
    r"|(?P<html><img\b[^>]{0,1100}>)", re.I
)
README_LINK_DEFS = re.compile(r"^[ \t]{0,3}\[([^\]\n]{1,240})\]:[ \t]*(<[^>\n]{1,350}>|[^\s]{1,350})", re.M)
README_HEAD = re.compile(r"^(#{1,6})[ \t]+([^\n]{1,180})$", re.M)


class ReadmeImage(HTMLParser):
    def __init__(self):
        super().__init__()
        self.attrs = {}

    def handle_starttag(self, tag, attrs):
        if tag == "img":
            self.attrs = {k: v for k, v in attrs if v is not None}


def readme_gallery_evidence(raw, readme_path, repo, ref):
    """A picture outside a gallery needs a screenshot section or descriptive label."""
    text = raw.decode("utf-8-sig", errors="replace")
    text = re.sub(r"(?ms)^[ \t]*(?:\x60{3,}|~{3,})[^\n]*\n.*?^[ \t]*(?:\x60{3,}|~{3,})[ \t]*$", "", text)
    text = re.sub(r"(?s)<!--.*?-->", "", text)
    text = re.sub(r"(?m)^([^#\n][^\n]{0,120})\n(=+|-{2,})[ \t]*$",
                  lambda m: ("# " if m[2][0] == "=" else "## ") + m[1], text)
    links = {m[1].strip().casefold(): m[2] for m in README_LINK_DEFS.finditer(text)}
    heads = iter(README_HEAD.finditer(text))
    head = next(heads, None)
    sections, captures, decorations = [], set(), set()
    for index, m in enumerate(README_IMAGES.finditer(text)):
        if index >= 180:
            break
        while head and head.start() < m.start():
            level = len(head[1])
            while sections and sections[-1][0] >= level:
                sections.pop()
            sections.append((level, head[2]))
            head = next(heads, None)
        if m["html"]:
            tag = ReadmeImage()
            tag.feed(m["html"])
            src = tag.attrs.get("src", "")
            label = " ".join(tag.attrs.get(k, "") for k in ("alt", "title", "class"))
        else:
            label, src = m["alt"], m["url"] or links.get((m["ref"] or m["alt"]).strip().casefold(), "")
        try:
            parsed = urlsplit(src.strip("<>"))
        except ValueError:
            continue
        path = unquote(parsed.path)
        if parsed.scheme or parsed.netloc:
            if parsed.scheme != "https" or parsed.username or parsed.password:
                continue
            prefix = "/" + repo + ("/blob/" if parsed.netloc == "github.com" else "/") + ref + "/"
            if parsed.netloc not in ("github.com", "raw.githubusercontent.com") or not path.startswith(prefix):
                continue
            path = path[len(prefix):]
        elif path and not path.startswith("/"):
            path = posixpath.normpath(posixpath.join(posixpath.dirname(readme_path), path))
        if not path or path.startswith("/") or ".." in path.split("/"):
            continue
        section = next((h for _, h in reversed(sections)
                        if README_CAPTURE.search(h) or README_DECORATION.search(h)), "")
        if (README_DECORATION.search(label)
                or (README_DECORATION.search(section) and not README_CAPTURE.search(label))):
            decorations.add(path)
        elif README_CAPTURE.search(label) or README_CAPTURE.search(section):
            captures.add(path)
    return captures, decorations - captures


def screenshot_tree_blob(row, limit):
    if not isinstance(row, dict) or row.get("type") != "blob" or row.get("mode") != "100644":
        return None
    path, size, blob = row.get("path"), row.get("size"), row.get("sha")
    if (not isinstance(path, str) or len(path) > 280 or any(c in path for c in ("\\", "%", "?", "#"))
            or any(ord(c) < 32 for c in path) or type(size) is not int or not 0 < size <= limit
            or not isinstance(blob, str) or not re.fullmatch(r"[0-9a-f]{40}", blob)):
        return None
    parts = path.split("/")
    if len(parts) > 10 or any(p in ("", ".", "..") or p.startswith(".") for p in parts):
        return None
    return path, size, blob


def pinned_media_bytes(url, size, blob, limit):
    raw = public_bytes(url, limit)
    if len(raw) != size or hashlib.sha1(f"blob {size}\0".encode() + raw).hexdigest() != blob:
        return None
    return raw


def screenshot_format(raw):
    """Return a safe extension for verified original bytes; never relabel HTML."""
    if not 0 < len(raw) <= MAX_MEDIA:
        return None
    try:
        with Image.open(io.BytesIO(raw)) as image:
            fmt = SCREENSHOT_FORMATS.get(image.format)
            if (fmt is None or not 0 < image.width <= 4096 or not 0 < image.height <= 4096
                    or image.width * image.height > 12_000_000 or getattr(image, "is_animated", False)):
                return None
            image.verify()
        with Image.open(io.BytesIO(raw)) as image:
            image.load()
        return fmt
    except (ValueError, OSError, SyntaxError, Image.DecompressionBombError):
        return None


def repository_screenshots(repo, tag, app_id, default_branch="", orbit_hints=(), *, extra_skip=()):
    """Find real captures on the release ref, then fall back to the official default branch."""
    refs = list(dict.fromkeys(ref for ref in (tag, default_branch)
                              if isinstance(ref, str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_./+-]{0,99}", ref)
                              and not any(part in ("", ".", "..") for part in ref.split("/"))))
    hints = {u for u in list(orbit_hints)[:20] if isinstance(u, str)} if isinstance(orbit_hints, (list, tuple)) else set()
    deadline = time.monotonic() + 15
    attempts = 0
    for ref in refs:
        if time.monotonic() >= deadline:
            break
        try:
            tree = api_json(repo, "git/trees/" + quote(ref, safe="") + "?recursive=1")
        except (ValueError, OSError, requests.RequestException):
            continue
        rows = tree.get("tree", []) if isinstance(tree, dict) else []
        if not isinstance(rows, list):
            continue
        candidates = []
        prefix = "https://raw.githubusercontent.com/" + repo + "/" + quote(ref, safe="") + "/"
        readmes = sorted(blob for row in rows
                         if (blob := screenshot_tree_blob(row, README_SIZE)) and README_PATH.fullmatch(blob[0]))
        documented, decorative = set(), set()
        readmes.sort(key=lambda blob: (blob[0].count("/"), blob[0].lower() != "readme.md", blob[0].casefold()))
        for path, size, blob in readmes[:2]:
            if time.monotonic() >= deadline:
                break
            try:
                raw = pinned_media_bytes(prefix + quote(path, safe="/"), size, blob, README_SIZE)
                if raw is not None:
                    shots_readme, decor_readme = readme_gallery_evidence(raw, path, repo, ref)
                    documented.update(shots_readme)
                    decorative.update(decor_readme)
            except (ValueError, OSError, requests.RequestException):
                continue
        for row in rows:
            entry = screenshot_tree_blob(row, MAX_MEDIA)
            if entry is None:
                continue
            path, size, blob = entry
            if (not path.lower().endswith((".png", ".jpg", ".jpeg", ".webp"))
                    or (path in decorative and path not in documented)):
                continue
            parts = path.split("/")
            folders = {screenshot_tokens(p) for p in parts[:-1]}
            filename = screenshot_tokens(Path(parts[-1]).stem)
            if folders & SCREENSHOT_EXCLUDED_FOLDERS or SCREENSHOT_DECORATION.search(filename):
                continue
            url = prefix + quote(path, safe="/")
            hinted = any(h in hints for h in (url, "https://raw.githubusercontent.com/" + repo + "/" + ref + "/" + path))
            gallery = bool(folders & SCREENSHOT_FOLDERS
                           or any(SCREENSHOT_PLATFORM_FOLDER.fullmatch(p) for p in folders))
            if not (path in documented or gallery or SCREENSHOT_NAME.search(filename)):
                continue
            rank = 0 if gallery else 1 if path in documented else 2
            candidates.append((rank, not hinted, path.casefold(), url, size, blob))
        shots, media, seen = [], {}, set(extra_skip)
        for _, _, _, url, size, blob in sorted(candidates):
            if len(shots) == 5 or attempts >= 12 or time.monotonic() >= deadline:
                break
            attempts += 1
            try:
                raw = pinned_media_bytes(url, size, blob, MAX_MEDIA)
                if raw is None:
                    continue  # Stale branch or bytes do not match the repository tree.
                extension = screenshot_format(raw)
                if extension is None:
                    continue
            except (ValueError, OSError, requests.RequestException):
                continue
            digest = hashlib.sha256(raw).hexdigest()
            if digest in seen:
                continue
            seen.add(digest)
            dest = Path("apps/media") / app_id / (digest + extension)
            media[dest] = raw
            shots.append(CANONICAL + dest.as_posix())
        if shots:
            return shots, media
    return [], {}


def plan_one(root, spec, entry, new_author=None):
    app_id, tid = spec["id"], spec["title_id"]
    require(re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", app_id), "Invalid app ID")
    registry = json.loads((root / "registry/retired_ids.json").read_text("utf-8"))
    require(app_id not in registry["apps"]["ids"] and tid not in
            {x.upper() for x in registry["apps"]["title_ids"]}, "Retired app identity")
    existing = [read_json(p) for p in (root / "apps").glob("*.json")]
    same = [a for a in existing if a.get("id") == app_id]
    if same:
        require(len(same) == 1 and same[0].get("title_id") == tid
                and same[0].get("source_name") == "Orbit"
                and same[0].get("source_id") == spec["candidate_key"], "App ID already registered")
        return None, {}
    validate_approval(spec, entry)
    require(not any(str(a.get("title_id", "")).upper() == tid for a in existing), "Title ID already registered")
    require(not (root / "apps" / (app_id + ".json")).exists(), "Filename already exists")
    require(bool(spec["author_ids"]) and len(set(spec["author_ids"])) == len(spec["author_ids"]), "Invalid reviewed authors")
    for aid in spec["author_ids"]:
        require(re.fullmatch(r"[a-z0-9_-]+", aid) and aid not in registry["authors"]["ids"]
                and ((root / "authors" / (aid + ".json")).is_file() or (new_author and new_author.get("id") == aid)), "Missing or retired reviewed author")
    category = read_json(root / "categories" / (spec["category_id"] + ".json"))
    require(bool(spec["subcategory_ids"]) and set(spec["subcategory_ids"]) <= {s["id"] for s in category["subcategories"]}, "Invalid subcategory")
    repo = spec["project"]
    # Require Orbit's stable numeric repository ID to match current GitHub metadata.
    metadata = api_json(repo, "")
    require("gh:" + str(metadata["id"]) == spec["candidate_key"] and
            metadata["full_name"].casefold() == repo.casefold(), "Upstream repository identity changed")
    release = current_release(spec)
    asset, published = select_release(spec, release)
    url = asset["browser_download_url"]
    require(any(l.get("type") == "Download" and l.get("url") == url
                for l in entry.get("app_draft", {}).get("links", []) if isinstance(l, dict)),
            "Orbit and latest release disagree")
    if spec.get("automatic"):
        require(url == spec["expected_url"] and asset["size"] == spec["expected_bytes"]
                and ("expected_asset_id" not in spec or asset.get("id") == spec["expected_asset_id"]),
                "Enrichment and current release differ")
        # Registration links to the original public release; license is not a catalog gate.
    else:
        reviewed_license(root, app_id, repo, spec["tag"])
    size, sha = official_asset_metadata({"source_url": url})
    require(size == asset["size"] and size <= MAX_VPK, "Official release size changed")
    with tempfile.TemporaryDirectory() as temp:
        target = Path(temp) / "app.vpk"
        _, measured = download_source({"source_url": url, "size_bytes": size, "source_sha256": sha},
                                      target, max_file=MAX_VPK)
        if spec.get("automatic"):
            require(measured == spec["expected_sha256"], "VPK changed since enrichment")
        full_package(target, tid, expected_expanded_bytes=spec.get("expected_expanded_bytes") if spec.get("automatic") else None)
        native_name, name_field = vpk_display_name(target)
        icon, shots, media = native_media(target, app_id, allow_missing_icon=bool(spec.get("automatic")))
        if icon is None:
            icon, repo_media = repository_icon(repo, spec["tag"], app_id, metadata.get("default_branch", ""))
            media.update(repo_media)
        if icon is None:
            icon = category_icon(root, category)
            print("Category fallback icon:", app_id, icon, flush=True)
        drafts = entry.get("app_draft") or {}
        repo_shots, repo_media = repository_screenshots(repo, spec["tag"], app_id,
            metadata.get("default_branch", ""), drafts.get("screenshots", ()),
            extra_skip=(Path(icon).stem,))
        if repo_shots:
            # The VPK icon stays authoritative; package backgrounds are fallback only.
            media = {path: raw for path, raw in media.items() if CANONICAL + path.as_posix() not in shots}
            media.update(repo_media)
            shots = repo_shots
    app = {k: spec[k] for k in ("id", "title_id", "name", "description", "long_description",
                                "author_ids", "category_id", "subcategory_ids", "requirements", "status")}
    if spec.get("license"):
        app["license"] = spec["license"]
    if spec.get("automatic"):
        app["status"] = "Legacy" if date.fromisoformat(published) <= date.today() - timedelta(days=365) else "Archive"
    app["name"] = native_name or spec["name"]
    print("Display name:", app_id, repr(app["name"]), "source:", name_field or "reviewed repository fallback", flush=True)
    version = release_version_label(spec["tag"])
    if release["prerelease"] is True:
        version = prerelease_label(version)
    app.update(version=version, version_date=published, size=size,
               icon=icon, screenshots=shots, source_name="Orbit", source_id=spec["candidate_key"],
               source_url="https://github.com/" + repo,
               release_page="https://github.com/" + repo + "/releases/tag/" + quote(spec["tag"], safe=""),
               links=[{"type": "Repository", "name": "GitHub", "url": "https://github.com/" + repo},
                      {"type": "Download", "name": "VPK", "url": url, "recommended": True}])
    # Reuse the same initial preservation eligibility check, not a parallel rule.
    counts = Counter(str(a.get("title_id", "")).upper() for a in existing + [app])
    automatic_identity(app, app_id, counts)
    print("Verified package:", app_id, tid, size, measured, "native images:", len(media), flush=True)
    return app, media


def stage_one(root, spec, entry, author=None):
    app, media = plan_one(root, spec, entry, author)
    if app is None:
        print("Already imported:", spec["id"], flush=True)
        return False
    files = dict(media)
    files[Path("apps") / (app["id"] + ".json")] = (json.dumps(to_v2(app), ensure_ascii=False, indent=2)+"\n").encode()
    if author:
        files[Path("authors") / (author["id"] + ".json")] = (json.dumps(to_v2(author), ensure_ascii=False, indent=2)+"\n").encode()
    if spec.get("automatic"):
        files[auto.RECEIPTS / (app["id"] + ".json")] = (json.dumps(auto.receipt(spec), ensure_ascii=False, indent=2)+"\n").encode()
    # Fail before writing if any target would overwrite an existing file.
    for rel, raw in files.items():
        dest = root / rel
        require(not dest.exists() or (rel in media and dest.read_bytes() == raw), "Canonical path already exists")
    created = []
    try:
        for rel, raw in files.items():
            dest = root / rel
            if not dest.exists():
                dest.parent.mkdir(parents=True, exist_ok=True)
                with dest.open("xb") as out:
                    created.append(dest)
                    out.write(raw)
        # Isolate invalid candidates instead of poisoning the entire batch.
        check = subprocess.run(["python", "scripts/validate_catalog_ci.py"], cwd=root,
                               env={**os.environ, "VITAHUB_SKIP_REMOTE_CHECKS":"true"},
                               capture_output=True, text=True, timeout=120)
        require(check.returncode == 0, "Canonical validation rejected candidate: " + check.stdout[-3000:])
    except BaseException:
        for dest in reversed(created):
            dest.unlink(missing_ok=True)
        raise
    print("Staged canonical V2 app:", app["id"], flush=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", action="store_true", required=True)
    args = parser.parse_args()
    policy = json.loads((ROOT / POLICY).read_text("utf-8"))
    require(policy["schema_version"] == 1 and len(policy["approved"]) <= 10, "Unsupported approval policy")
    revision = resolve_orbit_revision(os.environ.get("ORBIT_CHECKPOINT_SHA", ""))
    inventory = read_orbit_json(revision, "candidates.json", 16*1024*1024,
                                os.environ.get("ORBIT_CANDIDATES_SHA256", ""))
    print("Orbit checkpoint selected:", revision, flush=True)
    for spec in policy["approved"]:
        try:
            stage_one(ROOT, spec, inventory.get(spec["candidate_key"], {}))
        except (ValueError, KeyError, OSError, requests.RequestException, Deferred, zipfile.BadZipFile, subprocess.TimeoutExpired) as exc:
            print(f"::warning::Reviewed candidate {spec.get('id')} deferred: {type(exc).__name__}: {exc}", flush=True)
    config = policy.get("automatic") or {}
    if not config.get("enabled"):
        return 0
    validate_automatic_limits(config)
    state = read_orbit_json(revision, "enrichment_state.json", 32*1024*1024,
                            os.environ.get("ORBIT_STATE_SHA256", ""))
    hints = (state.get("publication_queue") or {}).get("records") or {}
    ready_keys = sorted(k for k, v in hints.items()
                        if re.fullmatch(r"gh:[0-9]+", k) and isinstance(v, dict)
                        and v.get("state") == "READY_TO_PUBLISH")
    print("Orbit READY_TO_PUBLISH received:", len(ready_keys), json.dumps(ready_keys[:50]), flush=True)
    registry = json.loads((ROOT/"registry/retired_ids.json").read_text("utf-8"))
    diagnostics = {}
    ready_deferrals = {}
    rows = auto.eligible_rows(inventory,state,config,auto.canonical_records(ROOT,"apps"),registry,
                              diagnostics, ready_deferrals=ready_deferrals)
    if ready_deferrals:
        print("Orbit ready candidate deferrals:", json.dumps(ready_deferrals, sort_keys=True), flush=True)
    print("Automatic eligibility deferrals:", json.dumps(diagnostics,sort_keys=True), flush=True)
    cursor_path = ROOT/auto.CURSOR
    cursor = json.loads(cursor_path.read_text("utf-8")) if cursor_path.exists() else {"last_key":""}
    last = cursor.get("last_key","")
    now = datetime.now(timezone.utc)
    prior = cursor.get("feedback", {})
    require(isinstance(prior, dict) and len(prior) <= 5000, "Invalid publication feedback")
    feedback = {k: v for k, v in prior.items() if k in inventory}
    before = len(rows)
    rows = [row for row in rows if not auto.is_deferred(feedback, row, now)]
    rows.sort(key=lambda row: (not auto.prepared_priority(row,state), row[0] <= last,row[0]))
    print("Automatic preflight eligible:",before, "of",len(inventory), flush=True)
    print("Publication cooldown:",before-len(rows), "ready hints:",sum(auto.prepared_priority(row,state) for row in rows), "due:",len(rows),flush=True)
    # Admit work while there is time and transfer capacity, regardless of app
    # count. Reserve the full inspected size even if a check fails. A skipped
    # item is not a failure and receives no cooldown; it can use a later run.
    deadline = time.monotonic() + config["time_budget_seconds"]
    remaining_bytes = config["vpk_budget_bytes"]
    created = checked = byte_deferred = time_deferred = expanded_deferred = 0
    large_checked = False
    # Use at most one expanded-package slot early, before ordinary downloads.
    first_large = next((row for row in rows if "expanded_bytes" in row[2]["vpk"]), None)
    if first_large is not None:
        rows = [first_large] + [row for row in rows if row is not first_large]
    for index, row in enumerate(rows):
        if time.monotonic() >= deadline:
            time_deferred = len(rows) - index
            break
        key,entry,result=row
        size = result["vpk"]["bytes_read"]  # eligible_rows enforces 1..MAX_VPK
        if size > remaining_bytes:
            byte_deferred += 1
            continue
        if "expanded_bytes" in result["vpk"]:
            if large_checked:
                expanded_deferred += 1
                continue
            large_checked = True
        remaining_bytes -= size
        checked+=1
        last=key
        try:
            spec,author=auto.automatic_spec(ROOT,row,config,registry,api_json,public_bytes)
            if stage_one(ROOT,spec,entry,author):
                created+=1
                feedback.pop(key, None)
        except (ValueError, KeyError, TypeError, OSError, requests.RequestException, Deferred, zipfile.BadZipFile, subprocess.TimeoutExpired) as exc:
            auto.defer_candidate(feedback, row, exc, now)
            print(f"::warning::Automatic candidate {key} deferred: {type(exc).__name__}: {exc}", flush=True)
    if checked or feedback != prior:
        cursor_path.parent.mkdir(parents=True,exist_ok=True)
        cursor_path.write_text(json.dumps({"last_key":last,"feedback":feedback},indent=2,sort_keys=True)+"\n","utf-8")
    print(f"Automatic publication staged: {created}; checked: {checked}; preflight eligible: {len(rows)}; "
          f"VPK bytes reserved: {config['vpk_budget_bytes'] - remaining_bytes}; "
          f"deferred by VPK bytes: {byte_deferred}; deferred by expanded VPK slot: {expanded_deferred}; deferred by time: {time_deferred}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
