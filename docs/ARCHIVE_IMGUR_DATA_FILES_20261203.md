# Imgur and Data Files preservation (2026-12-03)

## Artwork
The existing media adapter and automatic initial-item artwork resolver now
recognize exact HTTPS direct images on i.imgur.com: PNG, JPEG/JPG and WebP.
Album/gallery pages, GIF/video, query strings, ports, other hosts and
untrusted redirects are rejected. Existing 8 MiB/4096 pixel, real image
decoder, ownership, checkpoint and public SHA-256 gates remain unchanged.
This does not authorize redistribution by itself.

Daggerfall Unity Vita has five such JPEG links, but seven language VPKs and
no unambiguous primary VPK in its current canonical record. The adapter
alone cannot create an owned destination for that app. Do not choose an
arbitrary language, infer ownership from its Game Files link, or weaken
VPK identity rules. Review destination and multilingual preservation
separately.

## Data Files
A separate bounded lane runs after artwork in the existing
archive-backup-batch workflow, under its shared catalog publisher lock.
It discovers canonical Data Files links (both schemas), and supports exact
official GitHub release ZIP assets in existing corroborated owned items.
It automatically selects external official release ZIP links when the existing
preservation policy permits the app and the destination is corroborated.
GitHub release metadata supplies the exact size and SHA-256 when present;
otherwise the validated download's SHA-256 is pinned before PUT.
An optional exact asset override in config/archive_data_files_approved.json
can impose a stricter size and SHA-256:

    {
      "schema_version": 1,
      "apps": {
        "app-id": {
          "https://github.com/owner/repo/releases/download/v1/data.zip": {
            "size": 123456,
            "sha256": "<actual 64 lowercase hex characters>",
            "redistribution_evidence": "<documented license or author permission covering the data>"
          }
        }
      }
    }

An empty override inventory allows automatic selection under the existing
opt-out policy, as requested by the maintainer. Public availability, a Verified
badge, or an open-source port does not establish redistribution rights over its
assets. Explicit exclusions remain authoritative; commercial game assets are
not authorized merely by a catalog entry. Game Files, mods, patches, alternate
providers, and legacy top-level data URLs are outside this first phase.
No changes to current application metadata beyond the verified link URL.

Per run: at most one Data Files transfer/reconciliation; 200 MiB per ZIP,
2 GiB expanded size, 50,000 entries, CRC check, no extraction or execution.
Transfer exact bytes, use a content-addressed filename, checkpoint in Git
before PUT, never repeat uncertain PUT, verify owned manifest MD5/size and
public SHA-256/size before publication. Keep historical source and hashes in
data/archive_data_files_jobs.json. Preserve type/name/size, destination
(xp/extract_path), installed paths (ips/installed_paths), recommended flag,
version, and other links exactly. Only apps/ is updated; normal validation
and catalog generation follow.

Preview (read-only apart from local report; no network upload):
    python -m scripts.archive_data_files

Offline tests:
    python -m unittest discover -s tests -p 'test_archive_media_backup.py' -v
    python -m unittest discover -s tests -p 'test_archive_new_items_batch.py' -v
    python -m unittest discover -s tests -p 'test_archive_data_files.py' -v

Execution is limited to official main with configured Archive.org secrets.
Use the workflow report data-files.json to review ALREADY_HOSTED,
SOURCE_REVIEW, ITEM_REVIEW, VERIFYING and PUBLISHED_VERIFIED.
Already hosted direct Archive.org links are skipped, not reuploaded;
ALREADY_HOSTED describes the URL, not a new public checksum verification.
No production transfer is authorized by a PR; validate the branch first.

## Explicit Daggerfall v0.4.2 exception

Maintainer requested all seven official language VPKs and the six canonical artwork URLs. `scripts/archive_daggerfall_multilingual.py` now handles only that exact application, Title ID and release. It retains the canonical link names and all other metadata, including the existing third-party Game Files URL. Maximum 600 MiB per VPK; official asset size/digest (when present), bounded ZIP CRC and real SFO Title ID checks precede each upload. All thirteen files must be independently verified before any canonical link is replaced. Checkpoint: `data/archive_daggerfall_v042.json`; an uncertain transfer is not repeated. The existing publisher lock and scheduled preservation workflow resume this work. Future versions require a new review; this does not relax the general unique-VPK rule. The maintainer's request is not a legal determination of rights in third-party assets. The two non-Archive Data Files links in the catalog at this review were official shader ZIPs for Human Resource Machine Vita and 7 Billion Humans Vita; their upstream README distinguishes the ZIP from the separately obtained commercial game, but no explicit redistribution license was established, so no explicit license is asserted. The automatic lane follows the maintainer's existing preservation policy; the ZIPs remain separate from commercial game files and their original links are kept until verification succeeds.


### Independent transfer recovery (Imgur HTTP 429)

The Daggerfall worker now treats source-specific download failures and temporarily invisible verified-transfer candidates independently. An Imgur 429 records `imgur_not_before` in the durable job, respects `Retry-After` (seconds or HTTP date) with a minimum 30-minute cooldown, and skips fresh screenshot downloads until that time. Previously attempted images may still be verified against Archive.org. The VPK lane continues during the cooldown, without repeating a checkpointed PUT. Ownership failures, remote checksum conflicts, uncertain PUT results and blocked Git checkpoints still halt the worker. All 13 assets must remain verified before the final atomic canonical publication; no original link is replaced prematurely. The scheduler resumes work on later runs. No proxy or rate-limit bypass is used.

### Modular artwork resolver

Existing-item, initial automatic creation and Daggerfall lanes share resolve_image.
The default remains the bounded direct download. For an exact app/source URL,
a reviewed mapping may provide either an immutable GitHub raw image (40-hex
commit) or a locally supplied original file in preservation/media/<app-id>/.
The SHA-256 and evidence of identity/authorization are mandatory. Do not map
unrelated README images to missing original screenshots. An invalid override
or digest mismatch is a hard source review, not an automatic replacement.

Example config/archive_artwork_sources.json record (illustrative only):

    {
      "schema_version": 1,
      "apps": {
        "app-id": {
          "https://i.imgur.com/Example.jpeg": {
            "local": "shot-01.jpg",
            "sha256": "<actual 64 lowercase hex characters>",
            "evidence": "<author supplied original or documented identical copy>"
          }
        }
      }
    }

Use "url" instead of "local" for an immutable reviewed raw GitHub copy.
Commit the image and mapping together. The existing ownership, real image
decode, checkpoint and public verification rules still apply. A reviewed
copy can be used during Imgur cooldown because no request is sent to Imgur.
The optional repository Actions secret IMGUR_CLIENT_ID enables official
read-only API metadata resolution for 404/410 only, and only for the same
image ID and a different direct image URL. It is never forwarded to the
CDN; 429 is not retried or bypassed. No API credential is required for
direct or reviewed-source operation. The initial mapping is empty: no
Daggerfall originals have been recovered or substituted by this change.
