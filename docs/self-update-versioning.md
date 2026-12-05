# PSVitaAlive self-update versioning

## Current rule

The PS Vita client must use the GitHub Release `tag_name` as the only source of truth for the remote client version.

Release `name` and `body` are free-form human-readable metadata. Numbers in release notes (file sizes, RAM amounts, years, issue IDs, counts, etc.) must never affect update detection.

Valid examples include tags such as:

- `02.04`
- `v02.04`
- `1.2.3`
- `BETA-0.1`

If a tag does not contain exactly one dotted numeric version, the client must fail the update check safely instead of guessing a version from other release metadata.

## Reason

Before this rule, the updater collected version-like numbers from `tag_name`, release `name`, and release `body`, then selected the numerically highest candidate. A number such as `64` in release notes could therefore override a real version such as `02.04` and cause the client to repeatedly download and install the same release.

## Publication safeguards — manual since 5 December 2026

[`publish-client-release.yml`](../.github/workflows/publish-client-release.yml) is manual-only. After physical validation, explicitly dispatch it on `main` with the exact successful client push build run ID, the version, and the publication confirmation. It requires a matching `NN.NN` version in `Client PSVitaAlive/CMakeLists.txt`, plus human-written notes in `docs/releases/NN.NN.md`.

It downloads the *exact* successful VitaSDK CI `PSVitaAlive.vpk`, validates its ZIP CRC, checks `sce_sys/param.sfo` for matching **APP_VER** and `TITLE_ID=PSVAS1178`, calculates SHA-256, and publishes the latest stable GitHub Release under that version tag. An existing release is left intact; a pre-existing tag without a release blocks publication.

The publisher's `NN.NN` format restriction is stricter than the **runtime updater's** existing backward-compatible `tag_name` parser (which accepts certain other dotted numeric formats). The runtime version comparison remains based exclusively on the tag, never the release body.

**Verified publication:** [02.17](https://github.com/VegettoSan/PSVitaAlive/releases/tag/02.17) · [workflow policy](../.github/workflows/README.md). The release artifact passed CI metadata/integrity checks; hardware validation of this exact versioned binary remains a separate step.

## 02.20 release preparation (2026-11-26)

The version bump and matching notes are staged on `release/02.20`. Do not merge until the maintainer approves the physical-device navigation test. At the time, a successful push build of main triggered the publisher. Current releases require the explicit manual dispatch described above; news and Discord still follow a successful publication. The announcement replaces only the expected 02.19 news (or does nothing if already published); unrelated news must be reviewed manually. The release branch and PR builds never authorize publication. Check the actual latest release, uploaded VPK and checksum before announcing availability. No catalog schema or generated JSON changes are required.

## 02.21 release approval (2026-12-01)

The maintainer confirmed the physical validation of the remaining release checks and explicitly approved publication. Build #1043 passed 51/51 steps and the expanded detail/gallery was accepted on physical Vita. The final versioned build must independently pass CI. The publisher creates the stable tag 02.21 with PSVitaAlive.vpk and its SHA-256, then dispatches the Discord announcement and replaces only the expected 02.20 news. The existing updater uses GitHub Releases/latest; keep Title ID PSVAS1178 and the asset filename unchanged. No generated catalog changes.
