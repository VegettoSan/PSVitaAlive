# November 29 follow-up: release review

- Exclude the VitaDBtoo resource-only repository from release decisions. Unknown labels with older/equal publication dates are not pending-update counts (rolling channel still reviewed).
- Normalize explicit version wrappers; project-specific prefixes and four-component packaging revisions are bounded. Scratch Everywhere's Beta Build 40 -> 1.3 transition is scoped to its repository and canonical app and requires binary verification. Sonic CD 0.2 is Alpha per developer title.
- Hill Climb Racing and Real Racing 3 with existing Game Files are held pending data compatibility/variant review, including ZIP publication. MH4U lock remains intact.
- ScummVM 2026.4.0 uses only the manually approved official download URL and SHA-256, confirmed at https://www.scummvm.org/de/downloads/. Strict redirect host, package digest, CRC and Title ID are mandatory. Future external releases require a new reviewed approval; no arbitrary external URL support.
- TheXTech 1.7.4.2 hotfix is 3DS/Wii only. For this exact monitor tag use the official Vita release 1.7.4.1 (release ID 416513684); existing ZIP audit/publication validates the archive again. This is a reviewed fallback, not generic platform history discovery.
- Current importer already strips v only before a digit. Previously malformed labels still require canonical/receipt review.
- Do not update game-data bundles, sources-only builds, or arbitrary suffix versions based on a tag alone. No client or generated-catalog edits.
