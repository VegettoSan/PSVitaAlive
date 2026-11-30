# Release identity audit — 2026-11-29/30

Evidence: [read-only audit #1](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46333786242).
All seven inspected packages passed bounded ZIP/CRC/Title ID checks.

- MH4U 0.4.8-beta standalone: AZAHMH4UB, SHA-256 ed1900af488a49e2e0baf7ca8f20e0d0eb6666077430e586d77f356b92313f7b, 8460888 bytes. The alternative is AZAHARPSV (already assigned to upstream Azahar). The previous preserved VPK has MH4UVITA0. Keep the logical app ID, retire the old Title ID and select the developer-recommended standalone package. The old data/plugin download buttons are removed from the active record because the new release uses ux0:data/azahar and includes its kernel module; no remote files are deleted. Previous catalog metadata remains in Git history. No automatic migration or deletion of console data. Existing old installations will not be detected as the new Title ID. Media is retained pending refresh.
- VitaDeck: official and preserved SHA-256 e5f66e5b89fcca9f37f451ef4f255c4806a632ca317bc63feaf29e6ddb89d055, 7637546 bytes, VITADECK1, APP_VER 00.00. Correct catalog version to the developer's 0.0.1 and publication date; preserve the existing URL.
- VagaChatVITA: both packages SHA-256 63c2b55c74f45002939a243de5e1c6c81a01b8ba334ae586fee164b14b0cecb0, 2534795 bytes, VAGROUTE1. Preserve Alpha 0.1.0 and URL; correct size only. The exact upstream tag/release ID is treated as Alpha.
- Snake: 0.9 is the Vita VPK; 1.0 is an earlier Windows-only release. Keep the canonical app unchanged and do not consider the older fallback an update when the current pinned VPK is the monitored Vita release.

No physical console tests performed. Canonical validation/generation remains mandatory.
