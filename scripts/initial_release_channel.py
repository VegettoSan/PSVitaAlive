"""Initial discovery release policy, mirrored by Orbit and PSVitaAlive."""
from datetime import datetime, timezone
import re

PRERELEASE_QUERY = "releases?per_page=30"
PREVIEW_MARKER = re.compile(r"(?:^|[ ._-]|(?<=\d))(?:alpha|beta|rc|preview|pre|nightly|dev|test)(?=$|[ ._-]|\d)", re.I)


def initial_prerelease(releases, now=None):
    """Use only after the official latest-stable endpoint confirms HTTP 404."""
    now = now or datetime.now(timezone.utc)
    if not isinstance(releases, list) or len(releases) > 30:
        return None
    ranked = []
    for release in releases:
        if not isinstance(release, dict):
            return None
        if release.get("draft") is True:
            continue
        # A stable release in the listing contradicts the latest endpoint;
        # do not publish on inconsistent or missing provider metadata.
        if release.get("draft") is not False or release.get("prerelease") is not True:
            return None
        tag = release.get("tag_name")
        stamp = release.get("published_at")
        try:
            instant = datetime.fromisoformat(stamp.replace("Z", "+00:00"))
        except (AttributeError, TypeError, ValueError):
            return None
        if (not instant.tzinfo or not datetime(2008, 1, 1, tzinfo=timezone.utc) <= instant <= now
                or not isinstance(tag, str) or not re.fullmatch(r"[^\s\x00-\x1f\x7f]{1,100}", tag)):
            return None
        ranked.append((instant, release))
    if not ranked:
        return None
    ranked.sort(key=lambda row: row[0], reverse=True)
    if len(ranked) > 1 and ranked[0][0] == ranked[1][0]:
        return None
    return ranked[0][1]


def prerelease_label(label):
    if PREVIEW_MARKER.search(label):
        return label
    if re.fullmatch(r"\d+(?:\.\d+){0,3}", label):
        return label + "-preview"
    return label + " (pre-release)"
