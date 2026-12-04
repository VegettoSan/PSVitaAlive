# MetalSyntax missing ports — continuity checkpoint (2026-12-03)

Snapshot main: 46ef6f6cfcbbe45693c863e49b010cf92c5d80e9. Catalog at audit: 68 author entries (66 ports, 2 emulators), each with a Download link. These two canonical entries were prepared for publication on main at the maintainer's request. Both use upstream VPKs, Archive status, existing author and official categories; no commercial data links or uploads. The single image in ss for each is upstream LiveArea art as a fallback, not a gameplay screenshot; replace with authentic screenshots when available. No license was reported for Asphalt Audi RS 3, so this proposal only links upstream and does not authorize preservation uploads.

## Preflight
- Advena: official stable v1.0.0 (2026-08-31); expected Title ID ADVENA001 from README; 1,085,148 bytes; sha256 3abb6483a0b0690bd8ff062001eb20baa8a6368bf18c1ec6066cc29c411ed5ef. advena_release.vpk has the same size and digest, so list one download only.
- Asphalt Audi RS 3: official pre-release v0.1-alpha (2026-11-25); expected Title ID PSVAUDIRS from README; 2,484,744 bytes; sha256 9cb796552da02c68baf97eacfefa667bed333878da3a6f722d11c5f405abddec. Keep alpha label.
- Both projects are not forks. No matching Title ID in generated catalog or matching retired ID in registry at audit. Title IDs were independently confirmed in CMakeLists.txt at the exact release tags. The temporary workflow showed no recorded runs and was removed; binary param.sfo, CRC and independent digest verification remain unconfirmed. Use the existing official catalog validation and generation workflow. No generated catalogs edited.

## Other candidates
- Iron Man 2: fork of Gh0sTRX; v0.2.0 pre-release (2026-11-13), official VPK exists, expected IRONMAN02. Orbit gh:1454021246 NEEDS_REVIEW repository_or_author_identity; confirm original author, source and correct attribution before adding. The release also provides controls.example.txt separately.
- Modern Combat 2 Black Pegasus: fork of WolffsRoom/MeninoSung; v1.25 release (2026-10-29), existing app modern-combat-2-black-pegasus with MC2V00001. Orbit gh:1438651942 NEEDS_REVIEW repository_or_author_identity. Review existing ficha, don't add duplicate or silently replace.
- 9mm HD already exists from iwannagooutside; MetalSyntax fork has no releases.
- Gangstar Rio already exists from brenu; MetalSyntax repo is archived and has no releases.
- Avatar and Prince of Persia: The Sands of Time have no public GitHub releases and are WIP; do not create installable entries without an authorized, verified VPK.

## Recovered previous progress
Brain Challenge / Brain Challenge 2 preservation commits 592a72e3/f09ca4cd (Dec 2 UTC); Guitar Rock Tour / 2 c5ae145e/8bd10642 (Dec 1 UTC); PES 2010 272ee8a3 and PES 2012 c0375cb8 (Dec 3 UTC). These are confirmed in the current catalog. No full previous chat transcript was recovered.

## Publication follow-up
Rechecked current generated catalog and retired registry: no collisions found. Maintainer requested main integration using existing tooling. Check the official validation run and generated catalog after merging. The VPK links are upstream release links, not independently verified downloads. No new permanent workflow was introduced. The release labels are retained even though the CMake internal APP_VER values differ (Advena 01.01, Asphalt 01.00).
