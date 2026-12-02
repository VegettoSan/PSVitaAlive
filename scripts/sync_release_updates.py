#!/usr/bin/env python3
"""Safely update *canonical* apps/*.json from the release monitor snapshot.

Never writes generated catalog.json. Deliberately conservative:
- Stable releases by default; confirmed prerelease-only projects update immediately.
- Newer prereleases qualify after the seven-day grace period, even if no new release arrives.
- One canonical application explicitly references the upstream repository.
- CLI verifies VPK identity and integrity, selects only proven variants.
- Metadata-only planning remains available to the separate ZIP inspection pipeline.
- Replace ONLY the existing Download named VPK (no extra buttons).
- Extra links (Game Files, Plugin, other Downloads) remain byte-for-byte unchanged.
- Shared repos require a unique verified Title ID; unresolved variants require review.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
import urllib.request
from collections import Counter, defaultdict
from datetime import date, datetime, timedelta, timezone
from pathlib import Path
from urllib.parse import quote, unquote, urlparse

try:
    from scripts.catalog_schema_v2 import to_v1, to_v2
except ModuleNotFoundError:
    from catalog_schema_v2 import to_v1, to_v2

MONITOR_REPO = "VegettoSan/PsVita-Homebrews-New-Releases"
MONITOR_SNAPSHOT = "data/upstream_latest.json"
SHA_RE = re.compile(r"^[a-fA-F0-9]{40}$")
# Explicitly reviewed GitHub folder repositories; add others after validating
# their folder README and per-VPK release conventions in the monitor.
FOLDER_SOURCE_REPOS = {"papilenote/vita-ports": "main"}
RELEASE_VERSION = re.compile(
    r"^[vV]?\.?(\d+(?:\.\d+){0,3})"
    r"(?:[-._]?(dev|test|alpha|a|beta|b|pre|preview|rc)(?:[-._]?(\d+))?)?$",
    re.IGNORECASE,
)
PRERELEASE_STAGES = {
    "dev": 0, "test": 0, "alpha": 1, "a": 1, "beta": 2,
    "b": 2, "pre": 3, "preview": 3, "rc": 4,
}
# Labels with an explicit numeric core and stage, not arbitrary titles.
PREFIX_VERSION = re.compile(
    r"^(dev|test|alpha|beta|pre|preview|rc)[ ._-]+"
    r"((?:v\.?\d+(?:\.\d+){0,3})|(?:\d+(?:\.\d+){1,3}))$",
    re.I,
)
SPACED_VERSION = re.compile(
    r"^v?\.?(\d+(?:\.\d+){0,3})[ ._-]+"
    r"(dev|test|alpha|beta|pre|preview|rc)(?:[ ._-]?(\d+))?$", re.I,
)
EXPLICIT_STABLE = re.compile(
    r"^v?\.?(\d+(?:\.\d+){0,3})[ ._-]+(?:stable|final)$", re.I,
)
# Standalone counters have NO semantic numeric core. Compare only within
# the exact same label family (e.g. beta-1 -> beta-2, never beta-2 -> 2.0).
COUNTER_VERSION = re.compile(
    r"^(beta[ _.-]+build|alpha|beta|rc|dev|test|preview|pre|rev|r|build|b)[ ._-]*(\d+)$", re.I,
)

def normalized_repo(url: object) -> str | None:
    """Return owner/repo for GitHub, gitlab:group/subgroup/repo for GitLab."""
    if not isinstance(url, str):
        return None
    parsed = urlparse(url.strip())
    if parsed.scheme != "https" or parsed.username or parsed.password or parsed.port:
        return None
    host = (parsed.hostname or "").lower()
    if host not in {"github.com", "www.github.com", "gitlab.com", "www.gitlab.com"}:
        return None
    parts = [unquote(part) for part in parsed.path.split("/") if part]
    if host in {"github.com", "www.github.com"}:
        parts = parts[:2]
        platform = "github"
    else:
        if "-" in parts:
            parts = parts[:parts.index("-")]
        platform = "gitlab"
    if len(parts) < 2:
        return None
    parts[-1] = parts[-1].removesuffix(".git")
    if not all(re.fullmatch(r"[a-zA-Z0-9_.-]+", item) for item in parts):
        return None
    project = "/".join(parts).lower()
    return f"gitlab:{project}" if platform == "gitlab" else project


def app_repositories(app: dict) -> set[str]:
    urls = [app.get("source_url")]
    for link in app.get("links") or []:
        if isinstance(link, dict) and str(link.get("type") or "").lower() == "repository":
            urls.append(link.get("url"))
    return {repo for url in urls if (repo := normalized_repo(url))}


# Catalogs of screenshots/assets are discovery sources, not release authorities.
RESOURCE_ONLY_REPOS = {"drdecki/vitadbtoo-db"}
# Explicitly reviewed source-specific migration paths; never compare arbitrary
# beta counters against semantic versions across projects.
STABLE_TRANSITIONS = {
    ("scratch-everywhere", "scratcheverywhere/scratcheverywhere", "Beta Build 40"): "1.3",
}
DATA_REVIEW_APPS = {
    ("hill-climb-racing-vita", "memory-hunter/hill-climb-racing-vita"): "Android base changed to 1.41.0; review existing Game Files",
    ("real-racing-3", "chuta7x/real-racing-3-port-release"): "verify installation variant and existing Game Files",
}
SCUMMVM_APPROVED = {
    "tag": "v2026.4.0",
    "url": "https://downloads.scummvm.org/frs/scummvm/2026.4.0/scummvm-2026.4.0-vita.vpk",
    "sha256": "e14b69e1d36d5f864d16a45309ba7dbb7c1d1c850a3a138261b02b886b52148a",
}
THEXTECH_VITA_RELEASE = {
    "platform": "github", "repo": "TheXTech/TheXTech", "tag": "v1.7.4.1",
    "release_id": "416513684", "published": "2026-10-18T17:26:09Z",
    "prerelease": False, "assets": [{
        "name": "thextech-vita-v1.7.4.1.zip", "size": 4771727,
        "download_url": "https://github.com/TheXTech/TheXTech/releases/download/v1.7.4.1/thextech-vita-v1.7.4.1.zip",
    }],
}


def approved_external_asset(app, item, repo, url):
    return (app.get("id") == "scummvm" and repo == "scummvm/scummvm"
            and item.get("tag") == SCUMMVM_APPROVED["tag"]
            and url == SCUMMVM_APPROVED["url"])


def approved_external_current(app, repo, url):
    # Permit only the reviewed ScummVM distribution endpoint.
    return app.get("id") == "scummvm" and repo == "scummvm/scummvm" and url == SCUMMVM_APPROVED["url"]


def data_layout_review(app, repo):
    if any(isinstance(l, dict) and str(l.get("type") or "").casefold() in {"game files", "data files"}
           for l in app.get("links") or []):
        return DATA_REVIEW_APPS.get((app.get("id"), repo.lower()))
    return None


def reviewed_snapshot(snapshot):
    """Only replace the known non-Vita hotfix with the reviewed Vita release.
    The ZIP pipeline independently refetches the exact GitHub release ID.
    """
    if not isinstance(snapshot, dict) or not isinstance(snapshot.get("releases"), list):
        return snapshot
    result = dict(snapshot)
    rows = []
    for row in snapshot["releases"]:
        if (isinstance(row, dict) and row.get("platform") == "github"
                and str(row.get("repo") or "").casefold() == "thextech/thextech"
                and row.get("tag") == "v1.7.4.2-hotfix"):
            rows.append(THEXTECH_VITA_RELEASE)
        else:
            rows.append(row)
    result["releases"] = rows
    return result


def numeric_version(value: object) -> tuple[int, ...] | None:
    """Numeric core, then dev/alpha/beta/pre/rc/stable and stage number."""
    if not isinstance(value, str):
        return None
    value = value.strip()
    if len(value) > 120:
        return None
    # A four-component release with a numeric packaging revision (e.g.
    # TheXTech 1.3.7.3-1). Keep its stable core and ordered revision.
    revision = re.fullmatch(r"v?\.?(\d+\.\d+\.\d+\.\d+)-(\d+)", value, re.I)
    if revision:
        return tuple(int(n) for n in revision.group(1).split(".")) + (5, int(revision.group(2)))
    match = RELEASE_VERSION.fullmatch(value) or SPACED_VERSION.fullmatch(value)
    if match:
        number, stage_name, stage_number = match.groups()
    elif (prefix := PREFIX_VERSION.fullmatch(value)):
        stage_name, number = prefix.groups()
        number = number.lstrip("vV.")
        stage_number = None
    elif (stable := EXPLICIT_STABLE.fullmatch(value)):
        number, stage_name, stage_number = stable.group(1), None, None
    else:
        return None
    numbers = tuple(int(n) for n in number.split("."))
    core = numbers + (0,) * (4 - len(numbers))
    stage = PRERELEASE_STAGES[stage_name.lower()] if stage_name else 5
    return core + (stage, int(stage_number or 0))


def letter_revision(value: object):
    """A same-core, single-letter patch convention; a/b keep alpha/beta."""
    if not isinstance(value, str) or len(value) > 120:
        return None
    match = re.fullmatch(r"v?\.?(\d+(?:\.\d+){1,3})([c-z])", value.strip(), re.I)
    return (match[1], ord(match[2].lower())) if match else None


def version_order(value: object):
    """Comparable family and key; unrelated families are never ordered."""
    parsed = numeric_version(value)
    if parsed is not None:
        return "numeric", parsed
    if not isinstance(value, str) or len(value) > 120:
        return None
    value = value.strip()
    if (revision := letter_revision(value)) is not None:
        core, patch = revision
        return "letter-revision:" + core, (patch,)
    match = COUNTER_VERSION.fullmatch(value)
    if match:
        family = re.sub(r"[ ._-]+", " ", match.group(1).lower())
        return "counter:" + family, (int(match.group(2)),)
    if re.fullmatch(r"\d{4}-\d{2}-\d{2}", value):
        try:
            return "iso-date", (date.fromisoformat(value).toordinal(),)
        except ValueError:
            pass
    return None


def is_prerelease_version(value: object) -> bool:
    order = version_order(value)
    if order is None:
        return False
    family, key = order
    return (key[4] < 5 if family == "numeric" else
            family in {"counter:" + x for x in
                       ("alpha", "beta", "rc", "dev", "test", "preview", "pre", "beta build", "b")})


def newer_version(current: object, proposed: object) -> bool:
    old, new = version_order(current), version_order(proposed)
    return old is not None and new is not None and old[0] == new[0] and new[1] > old[1]


def release_date(value: object) -> str | None:
    raw = str(value or "")[:10]
    try:
        return date.fromisoformat(raw).isoformat()
    except ValueError:
        return None

def release_instant(value: object) -> datetime | None:
    """Strict UTC-aware ISO publication timestamp; never infer missing dates."""
    raw = str(value or "").strip()
    if not raw:
        return None
    try:
        result = datetime.fromisoformat(raw.replace("Z", "+00:00"))
        return result.astimezone(timezone.utc) if result.tzinfo is not None else None
    except (ValueError, OverflowError):
        return None


def effective_release_version(item: dict) -> str | None:
    """Resolved numeric version is distinct from the immutable release tag URL.

    For rolling tags a matching numeric version is supplied by the monitor,
    after checking the GitHub title and the unique VPK filename. Do not
    normalize arbitrary release titles or invent version numbers here.
    """
    tag = item.get("tag")
    # This exact upstream tag is explicitly titled Alpha 0.1.0 by its
    # developer, although GitHub's prerelease flag is false. Do not infer
    # that the already catalogued alpha is a new stable release.
    if (str(item.get("repo") or "").casefold() == "frxn5j/vagachatvita"
            and tag == "0.1.0" and str(item.get("release_id")) == "383486972"):
        return "Alpha 0.1.0"
    if (str(item.get("repo") or "").casefold() == "sonicmastr/sonic-cd-vita"
            and tag == "0.2"):
        return "0.2 Alpha"
    if item.get("release_channel") != "rolling":
        if version_order(tag) is not None:
            return str(tag)
        # Recognize only explicit wrappers around a complete version token,
        # never extract random numbers from arbitrary titles or filenames.
        if isinstance(tag, str):
            wrapped = re.fullmatch(r"(?:vita[-_.]|release[-_.]|update[-_. ]?)v?\.?(\d+(?:\.\d+){1,3})", tag, re.I)
            if wrapped:
                return wrapped.group(1)
            scoped = {
                "paxrisen/raptor-vita-port": r"Raptor-Vita-Port-(\d+(?:\.\d+){1,3})",
                "paxrisen/c2-vita": r"C2-Vita-v\.?(\d+(?:\.\d+){1,3})",
                "paxrisen/openrct2vita": r"OpenRCT2Vitav\.?(\d+(?:\.\d+){1,3})",
            }.get(str(item.get("repo") or "").casefold())
            if scoped and (match := re.fullmatch(scoped, tag, re.I)):
                return match.group(1)
        return None
    version = item.get("version")
    if (item.get("platform") != "github"
            or not isinstance(version, str)
            or not re.fullmatch(r"\d+\.\d+(?:\.\d+){0,2}", version)
            or numeric_version(version) is None
            or str(tag).casefold() not in
               {"vita-next", "next", "nightly", "continuous", "rolling"}):
        return None
    vpks = [asset for asset in (item.get("assets") or [])
            if isinstance(asset, dict) and release_asset_is_vpk(asset)]
    if len(vpks) != 1:
        return None
    name = str(vpks[0].get("name") or "")
    token = re.findall(r"(?<![a-z0-9])v(\d+\.\d+(?:\.\d+){0,2})(?=[^0-9]|$)",
                       name, flags=re.I)
    return version if token == [version] else None


def automatic_prerelease_allowed(app: dict, pre: dict, stable: dict | None,
                                 *, now: datetime | None = None) -> bool:
    """Allow confirmed prerelease-only projects and let the grace period expire.

    Preserve the existing gap-from-stable rule. Also allow a prerelease that
    has itself been available for >7 days without a newer stable. Never
    displace a semantically equal/newer or later-published stable release.
    """
    if not newer_version(app.get("version"), effective_release_version(pre)):
        return False
    pre_date = release_instant(pre.get("published"))
    now = now if now is not None else datetime.now(timezone.utc)
    if pre_date is None or now.tzinfo is None or pre_date > now:
        return False
    if stable is None:
        return (app.get("allow_prereleases") is True
                or (pre.get("platform") == "github"
                    and pre.get("no_stable_release") is True))
    stable_date = release_instant(stable.get("published"))
    if stable_date is None or pre_date <= stable_date:
        return False
    if not newer_version(effective_release_version(stable),
                         effective_release_version(pre)):
        return False
    return (app.get("allow_prereleases") is True
            or pre_date - stable_date > timedelta(days=7)
            or now - pre_date > timedelta(days=7))



def download_belongs_to_repo(url: object, repo: str) -> bool:
    if normalized_repo(url) != repo:
        return False
    parsed = urlparse(str(url))
    parts = parsed.path.split("/")
    return len(parts) >= 7 and [p.lower() for p in parts[3:5]] == ["releases", "download"]


def archive_vpk_link(url: object) -> bool:
    if not isinstance(url, str):
        return False
    parsed = urlparse(url.strip())
    return (parsed.scheme == "https"
            and parsed.hostname in {"archive.org", "www.archive.org"}
            and parsed.path.startswith("/download/")
            and len(parsed.path.split("/")) >= 4
            and parsed.path.lower().endswith(".vpk"))


def release_asset_is_vpk(asset: dict) -> bool:
    """GitLab may call the asset 'VPK', with its .vpk extension in the URL."""
    if str(asset.get("name") or "").lower().endswith(".vpk"):
        return True
    for url in (asset.get("download_url"), asset.get("original_url")):
        if isinstance(url, str) and unquote(urlparse(url).path).lower().endswith(".vpk"):
            return True
    return False


def release_asset_url_matches(url: object, repo: str, platform: str, tag: str) -> bool:
    """Check only provider/project/tag metadata; do not fetch any VPK."""
    if not isinstance(url, str) or not tag:
        return False
    parsed = urlparse(url.strip())
    if parsed.scheme != "https" or parsed.username or parsed.password or parsed.port:
        return False
    if platform == "github":
        if not download_belongs_to_repo(url, repo):
            return False
        parts = [unquote(part) for part in parsed.path.split("/") if part]
        return (len(parts) == 6 and parts[2:4] == ["releases", "download"]
                and parts[4] == tag and parts[5].lower().endswith(".vpk"))
    if platform == "gitlab":
        if (parsed.hostname or "").lower() not in {"gitlab.com", "www.gitlab.com"}:
            return False
        parts = [unquote(part) for part in parsed.path.split("/") if part]
        expected = repo.lower().split("/")
        if len(expected) < 2 or [p.lower() for p in parts[:len(expected)]] != expected:
            return False
        path = parts[len(expected):]
        # GitLab release permalink (direct_asset_url), whose suffix can be
        # arbitrary; the matching release asset must identify a .vpk.
        if (len(path) >= 5 and path[:2] == ["-", "releases"]
                and path[2] == tag and path[3] == "downloads"):
            return True
        # File attached through this project's GitLab uploads.
        return (len(path) >= 4 and path[:2] == ["-", "uploads"]
                and unquote(parsed.path).lower().endswith(".vpk"))
    return False


def select_current_download(links: list) -> tuple[dict | None, str]:
    """Choose only the existing Download button named VPK, not other variants."""
    if not isinstance(links, list):
        return None, "missing links"
    selected = [
        link for link in links if isinstance(link, dict)
        and str(link.get("type") or "").strip().lower() == "download"
        and str(link.get("name") or "").strip().casefold() == "vpk"
    ]
    if len(selected) != 1:
        return None, "no unique Download button named VPK: manual review"
    return selected[0], "ready"


def imported_date_can_be_corrected(app: dict, repo: str) -> bool:
    """Only correct a historical import date with a pinned old upstream version."""
    if str(app.get("source_name") or "").casefold() not in {"vitadb", "neovitadb", "vitadbtoo"}:
        return False
    if normalized_repo(app.get("source_url")) != repo or version_order(app.get("version")) is None:
        return False
    refs = [app.get("release_page")]
    refs += [link.get("url") for link in app.get("links", [])
             if isinstance(link, dict) and str(link.get("type", "")).lower() in
             {"official website", "download"}]
    for ref in refs:
        if normalized_repo(ref) != repo:
            continue
        parts = [unquote(p) for p in urlparse(ref).path.split("/") if p]
        if len(parts) in {5, 6} and parts[2:4] in (["releases", "tag"], ["releases", "download"]):
            if version_order(parts[4]) == version_order(app["version"]):
                return True
    return False


def archive_update_allowed(root: Path, app: dict, repo: str) -> bool:
    """An automatically registered active project is not a historical archive.

    Keep legacy archival records frozen. Only Orbit's identity receipt can
    enable updates for an Archive record, without promoting its status.
    """
    app_id = app.get("id")
    if (app.get("status") != "Archive" or app.get("source_name") != "Orbit"
            or normalized_repo(app.get("source_url")) != repo
            or not isinstance(app_id, str) or not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,90}", app_id)):
        return False
    try:
        receipt = json.loads((root / "data" / "orbit_imports" / (app_id + ".json")).read_text("utf-8"))
        return (receipt.get("schema_version") == 1 and receipt.get("app_id") == app_id
                and str(receipt.get("repo", "")).lower() == repo
                and receipt.get("candidate_key") == app.get("source_id")
                and bool(re.fullmatch(r"gh:\d+", str(receipt.get("candidate_key", ""))))
                and bool(re.fullmatch(r"[a-f0-9]{64}", str(receipt.get("sha256", "")))))
    except (OSError, ValueError, AttributeError):
        return False


def legacy_mh4u_layout_locked(app: dict) -> bool:
    # This canonical record intentionally retains the tested 0.3.x data
    # layout and external plugins until a manual migration is validated.
    return (app.get("id") == "monster-hunter-4-ultimate"
            and app.get("title_id") == "MH4UVITA0")


def reviewed_transition(app, item, repo):
    target = STABLE_TRANSITIONS.get((app.get("id"), repo, app.get("version")))
    version = effective_release_version(item)
    return (target is not None and item.get("platform") == "github"
            and item.get("prerelease") is False and version is not None
            and not is_prerelease_version(version)
            and (version_order(target) == version_order(version) or newer_version(target, version))
            and release_date(item.get("published")) is not None
            and release_date(app.get("version_date")) is not None
            and release_date(item["published"]) > release_date(app["version_date"]))


def update_candidate_newer(app, item, repo):
    return newer_version(app.get("version"), effective_release_version(item)) or reviewed_transition(app, item, repo)


def release_update(app: dict, item: dict, repo: str, *, auto_prerelease: bool = False,
                   enhanced: bool = False, archive_allowed: bool = False,
                   inspector=None) -> tuple[dict | None, str]:
    if app.get("status") not in {"Verified", "Legacy"} and not (
            enhanced and archive_allowed and app.get("status") == "Archive"):
        return None, "Archive or unsupported status"
    if legacy_mh4u_layout_locked(app):
        return None, "MH4U legacy data layout pinned until manual migration is validated"
    layout = data_layout_review(app, repo)
    if layout:
        return None, "Game Files manual review: " + layout
    if item.get("review_required") is True:
        return None, "developer marks this build as draft/untested: manual review"
    platform = str(item.get("platform") or "").lower()
    if platform not in {"github", "gitlab"}:
        return None, "not a GitHub/GitLab release"
    if item.get("prerelease") or is_prerelease_version(item.get("tag")):
        if not (app.get("allow_prereleases") is True or auto_prerelease):
            return None, "prerelease updates disabled for this app"
    # Check the canonical catalog version FIRST. When the developer's release
    # is already catalogued, keep every manually preserved Archive.org URL,
    # link order, recommendation and date untouched on later monitor scans.
    # Only a strictly newer version may ever replace the current VPK URL.
    new_version = effective_release_version(item)
    if not update_candidate_newer(app, item, repo):
        return None, "version not newer or cannot be compared safely"
    if letter_revision(new_version) is not None and inspector is None:
        return None, "letter revision requires binary verification"
    if reviewed_transition(app, item, repo) and inspector is None:
        return None, "reviewed beta-to-stable transition requires binary verification"
    when = release_date(item.get("published"))
    if not when:
        return None, "invalid release publication date"
    if release_date(app.get("version_date")) and when < str(app["version_date"])[:10]:
        if not (enhanced and imported_date_can_be_corrected(app, repo)):
            return None, "upstream release date predates catalog version"

    links = app.get("links")
    if not isinstance(links, list):
        return None, "missing links"
    # Auxiliary downloads and dependencies do not block a VPK update:
    # only the uniquely named Download/VPK entry may be touched. Game Files,
    # Data Files, plugins, mods, and alternative VPK configurations retain
    # their existing URLs and all metadata, regardless of compatibility.

    assets = [asset for asset in (item.get("assets") or [])
              if isinstance(asset, dict) and release_asset_is_vpk(asset)]
    external = (app.get("id") == "scummvm" and repo == "scummvm/scummvm"
                and item.get("tag") == SCUMMVM_APPROVED["tag"] and not assets)
    if external:
        if inspector is None:
            return None, "official external VPK requires digest and binary verification"
        assets = [{"name": "scummvm-2026.4.0-vita.vpk", "download_url": SCUMMVM_APPROVED["url"]}]
    if not assets:
        return None, "no .vpk asset: manual update required"
    if inspector is None and len(assets) > 1:
        return None, f"{len(assets)} .vpk assets: manual update required"
    if inspector is None and enhanced and (archive_allowed or
            (release_date(app.get("version_date")) and when < str(app["version_date"])[:10])):
        return None, "binary verification required"
    current_link, reason = select_current_download(links)
    if current_link is None:
        return None, reason
    current_url = current_link.get("url")
    if not (archive_vpk_link(current_url) or normalized_repo(current_url) in app_repositories(app)
            or approved_external_current(app, repo, current_url)):
        return None, "current VPK Download is not a registered source or Archive.org"
    # A GitHub repository may have changed owner/name while its official API
    # still resolves the old catalog URL. The monitor verifies the redirect
    # against the original repository numeric identity, and only then emits
    # these two fields. Never accept an arbitrary host supplied by a release.
    asset_repo = repo
    canonical = item.get("canonical_repo")
    if canonical is not None:
        if (platform != "github" or not isinstance(canonical, str)
                or not re.fullmatch(r"[a-zA-Z0-9_.-]+/[a-zA-Z0-9_.-]+", canonical)
                or type(item.get("repo_id")) is not int or item["repo_id"] <= 0):
            return None, "invalid canonical GitHub repository provenance"
        asset_repo = canonical.lower()
    if external:
        asset, reason = inspector.select_external(app, item, repo, assets[0])
        if asset is None:
            return None, reason
    elif inspector is not None:
        asset, reason = inspector.select(app, item, asset_repo, assets)
        if asset is None:
            return None, reason
    else:
        asset = assets[0]
    asset_url = asset.get("download_url")
    if not (release_asset_url_matches(asset_url, asset_repo, platform, str(item.get("tag") or ""))
            or (external and approved_external_asset(app, item, repo, asset_url))):
        return None, "unique VPK lacks a trusted GitHub/GitLab release link"
    size = asset.get("size")
    size = size if isinstance(size, int) and not isinstance(size, bool) and size > 0 else None

    current_link, reason = select_current_download(links)
    if current_link is None:
        return None, reason
    current_url = current_link.get("url")
    current_archive = archive_vpk_link(current_url)
    current_source = normalized_repo(current_url)
    # A release titled "Alpha 0.1.0" may use tag "0.1.0" for the same binary.
    if item.get("release_channel") != "rolling" and current_url == asset_url:
        return None, "same immutable release asset; preserve catalog version"
    old_numeric, new_numeric = numeric_version(app.get("version")), numeric_version(new_version)
    if (current_archive and release_date(app.get("version_date")) == when
            and old_numeric is not None and new_numeric is not None
            and old_numeric[:4] == new_numeric[:4]
            and old_numeric[4] < 5 and new_numeric[4] == 5):
        return None, "same-day archived prerelease/stable identity uncertain; manual review"
    # Some catalog records list both GitHub and GitLab sources. The existing
    # VPK link may point to either *registered* source. Never trust a random
    # unrelated download domain.
    if not (current_archive or current_source in app_repositories(app)
            or approved_external_current(app, repo, current_url)):
        return None, "current VPK Download is not a registered source or Archive.org"

    proposal = json.loads(json.dumps(app))
    proposal["version"] = re.sub(r"^[vV]\.?(?=\d)", "", str(new_version))
    proposal["version_date"] = when
    if size is not None:
        proposal["size"] = size
    else:
        # Do not report an old version's size for the new VPK.
        proposal.pop("size", None)
    index = links.index(current_link)

    # Keep exactly the same buttons in the same order, no old-version Mirror.
    proposal["links"][index]["url"] = asset_url
    if size is not None:
        if "size" in current_link:
            proposal["links"][index]["size"] = size
    else:
        proposal["links"][index].pop("size", None)
    return proposal, "ready"




def registered_folder_paths(app: dict) -> set[tuple[str, str, str]]:
    """Only explicit per-port GitHub tree links are accepted as identities."""
    found = set()
    for link in app.get("links") or []:
        if not isinstance(link, dict) or str(link.get("type") or "").strip().lower() not in {
            "repository", "official website"
        }:
            continue
        url = link.get("url")
        if not isinstance(url, str):
            continue
        parsed = urlparse(url.strip())
        if (parsed.scheme != "https" or parsed.hostname not in {"github.com", "www.github.com"}
                or parsed.username or parsed.password or parsed.port
                or parsed.query or parsed.fragment):
            continue
        parts = [unquote(part) for part in parsed.path.split("/") if part]
        if len(parts) != 5 or parts[2] != "tree":
            continue
        repo = (parts[0] + "/" + parts[1]).lower()
        branch, folder = parts[3], parts[4]
        if (FOLDER_SOURCE_REPOS.get(repo) != branch
                or not folder or folder in {".", ".."}
                or not re.fullmatch(r"[A-Za-z0-9_. -]+", folder)):
            continue
        found.add((repo, branch, folder.casefold()))
    return found


def current_folder_download(url: object, repo: str, folder: str) -> bool:
    """A previous immutable GitHub RAW VPK is a trusted source for this folder."""
    if not isinstance(url, str):
        return False
    parsed = urlparse(url.strip())
    if (parsed.scheme != "https" or parsed.hostname != "raw.githubusercontent.com"
            or parsed.query or parsed.fragment or parsed.username or parsed.password):
        return False
    parts = [unquote(p) for p in parsed.path.split("/") if p]
    return (len(parts) == 5
            and (parts[0] + "/" + parts[1]).lower() == repo
            and bool(SHA_RE.fullmatch(parts[2]))
            and parts[3].casefold() == folder.casefold()
            and parts[4].lower().endswith(".vpk"))


def folder_release_update(app: dict, item: dict, repo: str) -> tuple[dict | None, str]:
    """Promote one folder VPK only after verifying its source and app identity."""
    if app.get("status") not in {"Verified", "Legacy"}:
        return None, "Archive or unsupported status"
    if item.get("platform") != "github_folder" or item.get("branch") != FOLDER_SOURCE_REPOS.get(repo):
        return None, "unknown folder source"
    folder = item.get("folder")
    if not isinstance(folder, str) or (repo, item["branch"], folder.casefold()) not in registered_folder_paths(app):
        return None, "no matching registered folder"
    title = app.get("title_id")
    if (not isinstance(title, str) or title.upper() != item.get("title_id")
            or not re.fullmatch(r"[A-Z0-9]{9}", item.get("title_id") or "")):
        return None, "Title ID mismatch"
    tag = item.get("tag")
    if is_prerelease_version(tag) and app.get("allow_prereleases") is not True:
        return None, "prerelease updates disabled"
    if not newer_version(app.get("version"), tag):
        return None, "version not newer or cannot be compared safely"
    when = release_date(item.get("published"))
    if not when or (release_date(app.get("version_date"))
                    and when < str(app["version_date"])[:10]):
        return None, "invalid or older VPK publication date"
    commit_sha, blob_sha = item.get("commit_sha"), item.get("blob_sha")
    if (not isinstance(commit_sha, str) or not SHA_RE.fullmatch(commit_sha)
            or not isinstance(blob_sha, str) or not SHA_RE.fullmatch(blob_sha)):
        return None, "invalid commit/blob SHA"
    assets = item.get("assets")
    if not isinstance(assets, list) or len(assets) != 1 or not isinstance(assets[0], dict):
        return None, "VPK asset ambiguous"
    asset = assets[0]
    name = asset.get("name")
    size = asset.get("size")
    if (not isinstance(name, str) or not name.lower().endswith(".vpk")
            or not re.fullmatch(r"[^/\\\x00-\x1f]+\.vpk", name, re.I)
            or not isinstance(size, int) or isinstance(size, bool)
            or not 1024 <= size <= 100_000_000):
        return None, "invalid VPK asset metadata"
    # Strict source/commit/folder/file match. No arbitrary host or redirect URL.
    expected = (f"https://raw.githubusercontent.com/{repo}/{commit_sha}/"
                f"{quote(folder, safe='')}/{quote(name, safe='')}")
    if asset.get("download_url") != expected:
        return None, "untrusted or unpinned VPK download URL"
    links = app.get("links")
    current, reason = select_current_download(links)
    if current is None:
        return None, reason
    current_url = current.get("url")
    if not (archive_vpk_link(current_url)
            or current_folder_download(current_url, repo, folder)
            or normalized_repo(current_url) in app_repositories(app)):
        return None, "existing VPK link not a trusted source"
    proposal = json.loads(json.dumps(app))
    proposal["version"] = str(tag).lstrip("vV")
    proposal["version_date"] = when
    proposal["size"] = size
    index = links.index(current)
    proposal["links"][index]["url"] = expected
    if "size" in current:
        proposal["links"][index]["size"] = size
    return proposal, "ready"


def plan_changes(root: Path, snapshot: dict, *, now: datetime | None = None, zip_candidates: list | None = None,
                 enhanced: bool = False, inspector=None) -> tuple[list[tuple[Path, dict, bool]], list[str]]:
    if not isinstance(snapshot, dict) or snapshot.get("schema_version") != 1:
        raise ValueError("Unsupported upstream snapshot")
    snapshot = reviewed_snapshot(snapshot)
    releases = snapshot.get("releases")
    if not isinstance(releases, list):
        raise ValueError("Malformed release list")
    folders = snapshot.get("folder_releases", [])
    if not isinstance(folders, list):
        raise ValueError("Malformed folder release list")

    repo_index: dict[str, list[tuple[Path, dict, bool]]] = defaultdict(list)
    folder_index: dict[tuple[str, str, str], list[tuple[Path, dict, bool]]] = defaultdict(list)
    title_ids = Counter()
    for path in sorted((root / "apps").glob("*.json")):
        raw = path.read_text(encoding="utf-8")
        source = json.loads(raw)
        app = to_v1(source)
        compact = "tid" in source and "title_id" not in source
        if isinstance(app.get("title_id"), str):
            title_ids[app["title_id"].upper()] += 1
        for repo in app_repositories(app):
            repo_index[repo].append((path, app, compact))
        for folder_key in registered_folder_paths(app):
            folder_index[folder_key].append((path, app, compact))

    changes = []
    skipped = []
    seen = set()
    # Rotate inspections, not version ordering, so budget-limited projects
    # have another chance at the next scheduled monitor scan.
    if inspector is not None and releases:
        offset = inspector.rotation % len(releases)
        releases = releases[offset:] + releases[:offset]
    for release in releases:
        if not isinstance(release, dict):
            continue
        repo = str(release.get("repo") or "").lower()
        platform = str(release.get("platform") or "").lower()
        if (platform not in {"github", "gitlab"}
                or not re.fullmatch(r"[a-z0-9_.-]+(?:/[a-z0-9_.-]+)+", repo)
                or (platform == "github" and repo.count("/") != 1)):
            continue
        key = f"gitlab:{repo}" if platform == "gitlab" else repo
        if key in seen or key in RESOURCE_ONLY_REPOS:
            continue
        seen.add(key)
        matches = repo_index.get(key, [])
        if not matches:
            continue
        if len(matches) > 1 and inspector is None:
            skipped.append(f"{repo}: shared repository ({len(matches)} apps), manual review required")
            continue
        for path, app, compact in matches:
            if title_ids[str(app.get("title_id", "")).upper()] != 1:
                skipped.append(f"{repo}: duplicate/ambiguous Title ID")
                continue
            # Github's latest may be a prerelease. Prefer the stable fallback
            # until the previous stable predates it by >7 days, or the
            # prerelease itself has aged >7 days without a newer stable.
            # A confirmed prerelease-only repo or explicit opt-in can track sooner.
            candidate = release
            accept_pre = False
            stable = None
            if release.get("prerelease") or is_prerelease_version(release.get("tag")):
                stable = release.get("stable_release")
                if stable is not None:
                    trusted_stable = (
                        isinstance(stable, dict)
                        and str(stable.get("repo") or "").lower() == repo
                        and str(stable.get("platform") or "").lower() == platform
                        and stable.get("prerelease") is False
                        and not is_prerelease_version(stable.get("tag"))
                        and stable.get("canonical_repo") == release.get("canonical_repo")
                        and stable.get("repo_id") == release.get("repo_id")
                    )
                    if not trusted_stable:
                        skipped.append(f"{repo}: untrusted stable fallback: manual review")
                        continue
                # If the current official VPK is already the latest monitored
                # Vita release, an older non-Vita stable fallback is not an update.
                # Restrict this to a pinned current download and the exact tag.
                current, _ = select_current_download(app.get("links"))
                if (isinstance(stable, dict) and current
                        and version_order(app.get("version")) is not None
                        and version_order(app.get("version")) == version_order(effective_release_version(release))
                        and release_instant(stable.get("published")) is not None
                        and release_instant(release.get("published")) is not None
                        and release_instant(stable.get("published")) < release_instant(release.get("published"))
                        and not any(isinstance(a, dict) and release_asset_is_vpk(a)
                                    for a in stable.get("assets", []))
                        and any(isinstance(a, dict) and release_asset_is_vpk(a)
                                and a.get("download_url") == current.get("url")
                                and release_asset_url_matches(a.get("download_url"), repo, platform,
                                                              str(release.get("tag") or ""))
                                for a in release.get("assets", []))):
                    continue
                accept_pre = automatic_prerelease_allowed(app, release, stable, now=now)
                if release.get("review_required") is True:
                    skipped.append(f"{repo}: developer draft/untested rolling build requires manual review")
                    accept_pre = False
                if not accept_pre:
                    if isinstance(stable, dict):
                        candidate = stable
                    else:
                        if newer_version(app.get("version"), effective_release_version(release)):
                            skipped.append(f"{repo}: prerelease channel not eligible yet")
                        continue

            archive_allowed = enhanced and archive_update_allowed(root, app, key)
            proposal, reason = release_update(app, candidate, repo, auto_prerelease=accept_pre,
                                              enhanced=enhanced, archive_allowed=archive_allowed,
                                              inspector=inspector)
            if proposal is not None:
                changes.append((path, proposal, compact))
            else:
                if update_candidate_newer(app, candidate, repo):
                    skipped.append(f"{repo} [{app.get('id')}]: {reason}")
                    if zip_candidates is not None and reason == "no .vpk asset: manual update required":
                        zip_candidates.append((app, candidate, repo))
                elif enhanced and data_layout_review(app, repo) and (
                        release_date(candidate.get("published")) or "") > (release_date(app.get("version_date")) or ""):
                    skipped.append(f"{repo} [{app.get('id')}]: {reason}")
                elif enhanced and (version_order(app.get("version")) is None
                                   or effective_release_version(candidate) is None
                                   or version_order(app.get("version"))[0] != version_order(effective_release_version(candidate))[0]):
                    # A newer release date is a review signal, not proof of
                    # a newer binary. Old/equal-date unknown labels are not
                    # counted as pending updates unless a rolling revision
                    # is explicitly supplied.
                    when = release_date(candidate.get("published"))
                    old_when = release_date(app.get("version_date"))
                    if (not when or not old_when or when > old_when
                            or candidate.get("release_channel") == "rolling"):
                        skipped.append(f"{repo} [{app.get('id')}]: incomparable catalog/release version; manual review")
                # A newer beta may have ambiguous or missing VPKs. Do not let
                # that prevent a separate trusted stable upgrade from applying.
                if accept_pre and isinstance(stable, dict):
                    fallback, fallback_reason = release_update(app, stable, repo,
                                                                enhanced=enhanced, archive_allowed=archive_allowed,
                                                                inspector=inspector)
                    if fallback is not None:
                        changes.append((path, fallback, compact))
                    elif newer_version(app.get("version"), effective_release_version(stable)):
                        skipped.append(f"{repo}: stable fallback: {fallback_reason}")
                        if zip_candidates is not None and fallback_reason == "no .vpk asset: manual update required":
                            zip_candidates.append((app, stable, repo))
    # Folder VPKs are per-app records, not conventional GitHub Releases.
    # Repositories shared by many apps are safe only when folder + Title ID
    # identify one canonical JSON, with no duplicates anywhere in apps/.
    # If a snapshot repeats a folder (potentially with conflicting versions),
    # reject every candidate for that folder, including the first occurrence.
    folder_counts = Counter(
        (str(row.get("repo") or "").lower(), row.get("branch"),
         str(row.get("folder") or "").casefold())
        for row in folders if isinstance(row, dict)
        and row.get("platform") == "github_folder"
    )
    seen_folders = set()
    for item in folders:
        if not isinstance(item, dict) or item.get("platform") != "github_folder":
            continue
        repo = str(item.get("repo") or "").lower()
        branch, folder = item.get("branch"), item.get("folder")
        if (FOLDER_SOURCE_REPOS.get(repo) != branch or not isinstance(folder, str)):
            continue
        key = (repo, branch, folder.casefold())
        if key in seen_folders:
            continue
        seen_folders.add(key)
        if folder_counts[key] != 1:
            skipped.append(f"{repo}/{folder}: duplicate folder records; manual review")
            continue
        matches = folder_index.get(key, [])
        if len(matches) != 1:
            if len(matches) > 1:
                skipped.append(f"{repo}/{folder}: multiple catalog apps share folder")
            continue
        path, app, compact = matches[0]
        if title_ids[str(app.get("title_id") or "").upper()] != 1:
            skipped.append(f"{repo}/{folder}: duplicate Title ID")
            continue
        proposal, reason = folder_release_update(app, item, repo)
        if proposal is not None:
            changes.append((path, proposal, compact))
        elif newer_version(app.get("version"), item.get("tag")):
            skipped.append(f"{repo}/{folder}: {reason}")

    # A canonical Homebrew may reference more than one upstream repository.
    # Never overwrite a single apps/*.json twice in one scan, which would make
    # the chosen version dependent on release iteration order.
    path_counts = Counter(path for path, _proposal, _compact in changes)
    conflicted = {path for path, count in path_counts.items() if count > 1}
    if conflicted:
        changes = [candidate for candidate in changes if candidate[0] not in conflicted]
        for path in sorted(conflicted):
            skipped.append(f"{path.name}: multiple upstream release candidates; manual review")
    return changes, skipped


def load_snapshot(ref: str) -> dict:
    if ref != "main" and not SHA_RE.fullmatch(ref):
        raise ValueError("monitor ref must be an immutable 40-character SHA or main")
    url = f"https://raw.githubusercontent.com/{MONITOR_REPO}/{ref}/{MONITOR_SNAPSHOT}"
    request = urllib.request.Request(url, headers={"User-Agent": "PSVitaAlive-Catalog-Updater/1.0"})
    with urllib.request.urlopen(request, timeout=35) as response:
        return json.load(response)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--monitor-ref", default="main")
    parser.add_argument("--apply", action="store_true",
                        help="write canonical apps/*.json; default dry run")
    args = parser.parse_args()

    # The workflow installs the inspection dependencies even for preview.
    # Running this file directly remains supported for local operators.
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from scripts.release_asset_verification import ReleaseInspector
    inspector = ReleaseInspector(rotation=max(0, int(os.environ.get("GITHUB_RUN_NUMBER", "1")) - 1) * 23)
    changes, skipped = plan_changes(args.root, load_snapshot(args.monitor_ref),
                                    enhanced=True, inspector=inspector)
    for path, app, compact in changes:
        print(f"{'UPDATE' if args.apply else 'DRY-RUN'} {path.relative_to(args.root)} → {app['version']}")
        if args.apply:
            serialized = to_v2(app) if compact else app
            raw = path.read_text(encoding="utf-8")
            formatting = {"separators": (",", ":")} if raw.count("\n") <= 1 else {"indent": 2}
            path.write_text(json.dumps(serialized, ensure_ascii=False, **formatting) + "\n",
                            encoding="utf-8")
    for message in skipped:
        print("REVIEW", message)
    print(f"Catalog update candidates={len(changes)}, skipped={len(skipped)}, applied={args.apply}; "
          "VPK selection uses bounded identity/integrity verification")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
