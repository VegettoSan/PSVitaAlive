"""Strict, read-only preflight for externally hosted Archive.org preservation sources.

This module deliberately does not upload, rewrite catalog records, or infer
redistribution permission from public availability. Callers must supply an
explicit maintainer-approved authorization record before any transfer.
"""
from __future__ import annotations

import hashlib
import io
import re
import struct
import zipfile
from urllib.parse import unquote, urlsplit

ARCHIVE_HOSTS = {"archive.org", "www.archive.org"}
MAX_VPK_BYTES = 400 * 1024 * 1024
MAX_IMAGE_BYTES = 8 * 1024 * 1024
MAX_IMAGE_PIXELS = 4096 * 4096
IDENTIFIER_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,99}\\Z")
FILENAME_RE = re.compile(r"[^/\\\\\\x00-\\x1f\\x7f]{1,180}\\Z")


class ExternalArchiveSourceError(ValueError):
    """The public Archive.org source is ambiguous or fails a safety check."""


def parse_direct_download_url(url: object, *, kind: str) -> dict:
    """Accept only a canonical, direct Archive.org download URL."""
    if kind not in {"vpk", "image"} or not isinstance(url, str):
        raise ExternalArchiveSourceError("Unsupported source kind or URL")
    try:
        parsed = urlsplit(url)
        if (parsed.scheme != "https" or (parsed.hostname or "").lower() not in ARCHIVE_HOSTS
                or parsed.username or parsed.password or parsed.port
                or parsed.query or parsed.fragment):
            raise ExternalArchiveSourceError("URL is not a canonical HTTPS Archive.org download")
        raw_parts = parsed.path.split("/")
        if len(raw_parts) != 4 or raw_parts[0] or raw_parts[1] != "download":
            raise ExternalArchiveSourceError("Only direct /download/item/file URLs are supported")
        identifier, filename = unquote(raw_parts[2]), unquote(raw_parts[3])
        if ("/" in identifier or "\\\\" in identifier or "/" in filename or "\\\\" in filename
                or "%2f" in identifier.lower() or "%2f" in filename.lower()
                or "%5c" in identifier.lower() or "%5c" in filename.lower()
                or not IDENTIFIER_RE.fullmatch(identifier)
                or not FILENAME_RE.fullmatch(filename) or filename in {".", ".."}):
            raise ExternalArchiveSourceError("Unsafe Archive.org item identifier or filename")
        extension = filename.lower().rsplit(".", 1)[-1] if "." in filename else ""
        allowed = {"vpk"} if kind == "vpk" else {"png", "jpg", "jpeg", "webp"}
        if extension not in allowed:
            raise ExternalArchiveSourceError("Archive.org file extension does not match source kind")
        return {"identifier": identifier, "filename": filename, "url": url, "kind": kind}
    except (ValueError, UnicodeError) as exc:
        if isinstance(exc, ExternalArchiveSourceError):
            raise
        raise ExternalArchiveSourceError("Malformed Archive.org source URL") from None


def inspect_external_item(metadata: object, source: dict, *, expected_uploader: str) -> dict:
    """Resolve one exact file and classify ownership; public URLs prove no ownership."""
    if not isinstance(metadata, dict) or not isinstance(metadata.get("metadata"), dict):
        raise ExternalArchiveSourceError("Archive.org item metadata is unavailable")
    if not isinstance(source, dict) or source.get("kind") not in {"vpk", "image"}:
        raise ExternalArchiveSourceError("Invalid parsed source descriptor")
    uploader = metadata["metadata"].get("uploader")
    if not isinstance(uploader, str) or not uploader.strip():
        raise ExternalArchiveSourceError("Archive.org uploader metadata is missing")
    if not isinstance(expected_uploader, str) or not expected_uploader.strip():
        raise ExternalArchiveSourceError("Expected PSVitaAlive uploader is not configured")
    ownership = "OWNED" if uploader.strip().casefold() == expected_uploader.strip().casefold() else "EXTERNAL"
    files = metadata.get("files")
    if not isinstance(files, list):
        raise ExternalArchiveSourceError("Archive.org file manifest is unavailable")
    matches = [row for row in files if isinstance(row, dict) and row.get("name") == source["filename"]]
    if len(matches) != 1:
        raise ExternalArchiveSourceError("Source filename is missing or ambiguous in Archive.org metadata")
    row = matches[0]
    size = row.get("size")
    if not isinstance(size, (str, int)) or not str(size).isdigit():
        raise ExternalArchiveSourceError("Archive.org source size is invalid")
    size = int(size)
    limit = MAX_VPK_BYTES if source["kind"] == "vpk" else MAX_IMAGE_BYTES
    if not 0 < size <= limit:
        raise ExternalArchiveSourceError("Archive.org source exceeds the configured size limit")
    md5 = row.get("md5")
    if not isinstance(md5, str) or not re.fullmatch(r"[0-9a-fA-F]{32}", md5):
        raise ExternalArchiveSourceError("Archive.org source has no valid MD5 checksum")
    sha1 = row.get("sha1")
    if sha1 is not None and (not isinstance(sha1, str) or not re.fullmatch(r"[0-9a-fA-F]{40}", sha1)):
        raise ExternalArchiveSourceError("Archive.org source SHA-1 metadata is malformed")
    return {**source, "uploader_class": ownership, "size": size,
            "md5": md5.lower(), "sha1": sha1.lower() if sha1 else None}


def _sfo_title_id(data: bytes) -> str:
    if len(data) < 36 or data[:4] != b"\\x00PSF":
        raise ExternalArchiveSourceError("VPK param.sfo is malformed")
    try:
        _, _, key_start, value_start, count = struct.unpack_from("<4sIIII", data)
        if not 0 < count <= 512 or not 36 <= key_start <= value_start <= len(data):
            raise ValueError
        found = []
        for index in range(count):
            key_offset, fmt, length, maximum, value_offset = struct.unpack_from("<HHIII", data, 20 + index * 16)
            start = key_start + key_offset
            if not key_start <= start < value_start:
                raise ValueError
            end = data.find(b"\\0", start, value_start)
            if end < 0:
                raise ValueError
            if data[start:end] != b"TITLE_ID":
                continue
            value_start_abs = value_start + value_offset
            if fmt != 0x0204 or not 1 <= length <= maximum or value_start_abs + length > len(data):
                raise ValueError
            found.append(data[value_start_abs:value_start_abs + length].rstrip(b"\\0").decode("ascii"))
        if len(found) != 1 or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,31}", found[0]):
            raise ValueError
        return found[0]
    except (ValueError, UnicodeError, struct.error):
        raise ExternalArchiveSourceError("VPK Title ID cannot be verified") from None


def verify_vpk_bytes(data: bytes, manifest: dict, *, expected_title_id: str) -> dict:
    """Verify Archive hashes, VPK structure and the embedded Vita Title ID."""
    if not isinstance(data, bytes) or len(data) != manifest.get("size"):
        raise ExternalArchiveSourceError("Downloaded VPK size does not match Archive.org metadata")
    if hashlib.md5(data).hexdigest() != manifest.get("md5"):
        raise ExternalArchiveSourceError("Downloaded VPK MD5 does not match Archive.org metadata")
    if manifest.get("sha1") and hashlib.sha1(data).hexdigest() != manifest["sha1"]:
        raise ExternalArchiveSourceError("Downloaded VPK SHA-1 does not match Archive.org metadata")
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            names = archive.namelist()
            if names.count("sce_sys/param.sfo") != 1 or names.count("eboot.bin") != 1:
                raise ExternalArchiveSourceError("Archive is not a structurally valid PS Vita VPK")
            info = archive.getinfo("sce_sys/param.sfo")
            if not 20 <= info.file_size <= 65536:
                raise ExternalArchiveSourceError("VPK param.sfo size is invalid")
            sfo = archive.read(info)
        actual = _sfo_title_id(sfo)
    except (zipfile.BadZipFile, KeyError, RuntimeError, NotImplementedError):
        raise ExternalArchiveSourceError("Downloaded file is not a readable VPK") from None
    if not isinstance(expected_title_id, str) or actual.upper() != expected_title_id.upper():
        raise ExternalArchiveSourceError("Embedded VPK Title ID does not match the catalog")
    return {"size": len(data), "md5": manifest["md5"], "sha1": manifest.get("sha1"),
            "title_id": actual, "sha256": hashlib.sha256(data).hexdigest()}


def verify_image_bytes(data: bytes, manifest: dict, *, filename: str) -> dict:
    """Decode a bounded image and verify extension, byte size and Archive MD5."""
    if not isinstance(data, bytes) or len(data) != manifest.get("size") or len(data) > MAX_IMAGE_BYTES:
        raise ExternalArchiveSourceError("Downloaded artwork size does not match Archive.org metadata")
    if hashlib.md5(data).hexdigest() != manifest.get("md5"):
        raise ExternalArchiveSourceError("Downloaded artwork MD5 does not match Archive.org metadata")
    try:
        from PIL import Image
        with Image.open(io.BytesIO(data)) as image:
            image.verify()
        with Image.open(io.BytesIO(data)) as image:
            formats = {".png": "PNG", ".jpg": "JPEG", ".jpeg": "JPEG", ".webp": "WEBP"}
            suffix = "." + filename.rsplit(".", 1)[-1].lower()
            if image.format != formats.get(suffix):
                raise ExternalArchiveSourceError("Artwork extension does not match decoded image format")
            width, height = image.size
            if not 1 <= width <= 4096 or not 1 <= height <= 4096 or width * height > MAX_IMAGE_PIXELS:
                raise ExternalArchiveSourceError("Artwork dimensions exceed the configured limit")
            image.load()
    except ExternalArchiveSourceError:
        raise
    except Exception:
        raise ExternalArchiveSourceError("Downloaded artwork is not a valid supported image") from None
    return {"size": len(data), "md5": manifest["md5"],
            "sha256": hashlib.sha256(data).hexdigest(), "width": width, "height": height}


def redistribution_is_approved(app_id: str, source_url: str, approvals: object) -> bool:
    """Require an exact-source, explicit maintainer-reviewed authorization record."""
    if not isinstance(app_id, str) or not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,70}", app_id):
        return False
    if not isinstance(approvals, dict) or approvals.get("schema_version") != 1:
        return False
    entries = approvals.get("approved_sources")
    if not isinstance(entries, dict):
        return False
    record = entries.get(app_id)
    return (isinstance(record, dict) and record.get("redistribution_authorized") is True
            and record.get("source_url") == source_url
            and isinstance(record.get("authorization_evidence"), str)
            and bool(record["authorization_evidence"].strip())
            and isinstance(record.get("reviewed_by"), str) and bool(record["reviewed_by"].strip())
            and isinstance(record.get("reviewed_at"), str)
            and bool(re.fullmatch(r"\\d{4}-\\d{2}-\\d{2}", record["reviewed_at"])))
