# Enhanced automatic release synchronization

The official source remains apps/; generated catalogs are never edited manually.
The release-sync workflow now performs bounded direct VPK verification (Title ID,
ZIP paths/CRC, actual size and SHA-256) before proposing a new version. A push to
the updater runs a preview, while the trusted Orbit dispatch is still the only
mode that can automatically apply changes. The existing canonical validator and
catalog generator remain in charge of publication.

- Identical VPK aliases are deduplicated by SHA-256. Prefer the non-latest name.
- Shared repositories can be resolved by exact, globally unique canonical Title ID.
- Distinct variants remain under manual review except for the three explicit,
  repo/app-scoped primary choices: KOTOR normal, Zenonia normal, and the
  dedicated MH4U variant. All still require verification.
- A date anomaly can only be corrected for known VitaDB imports with an official
  pinned URL that identifies the current catalog version, and verified new bytes.
- Active Archive records registered by Orbit can update only with a matching
  local import receipt and source, without altering status. Historical Archive
  records remain frozen.
- ZIP-only updates continue through the existing bounded ZIP inspection and
  verified Archive.org publication. That pipeline now uses the same date and
  active-Archive eligibility policy. Shared-repo ZIPs remain manual.
- Same-version, draft, incomparable, ambiguous, or untrusted releases are
  not automatically promoted. Auxiliary buttons and catalog schema are unchanged.
- Downloads are capped at 32 files, 768 MiB reserved and 8 minutes per run,
  with rotation on successive runs. A budget failure is a review/defer, not a
  license to choose blindly. The direct verification cache is per run.
