# Storage warning UX (2026-12-01)

The existing installation capacity warning now explains that extraction/installation normally needs about twice the download size and that the additional space is temporary. Existing policies and safeguards are unchanged.

- First queue admission: use the exact rejected snapshot, without a second filesystem probe, without retaining the rejected job, and without changing admission, dispatch or protection. Display the first insufficient mount. When a modal cannot be opened (e.g. Update Center), retain the nonmodal rejection.
- Legacy single preflight and Install All reuse the visual body and existing dialog skin. Show required/free/deficit only when known; a final estimate is a catalog-size approximation, not an uncompressed-size guarantee. Plugins, saved ZIPs and unknown sizes do not receive a fabricated final size. Runtime failures without numeric context keep the generic message. ZIP recovery and other error paths are unchanged.
- Cross opens normal Storage only when idle and no queue or report is protected; Circle closes. Touch uses the same button rectangles and consumes the release. Close the warning before opening Storage; no automatic retry or return to the warning. Existing restricted queue maintenance remains unchanged.
- All eight language packs updated. Font wrapping uses the active font and size and adapts within the existing dialog bounds; use the existing controller glyph atlas.
- No catalog, schema, download, extraction, deletion or installation policy changes.

Validation: build client and run existing queue/space-policy tests. On Vita: reject first VPK/ZIP, Install All, plugin and saved ZIP; confirm missing amount; verify long translations and 50–150% font setting, controller/touch, close/open Storage, normal deletion only after confirmation, return to catalog and manual retry; ensure pending queue never exposes the new unrestricted Storage button. Runtime unknown size and ZIP recovery retain protections. Physical validation required.

## Queue rejection toast

When pending downloads already reserve capacity, `QUEUE_NO_SPACE` explains that space is needed for extraction and installation, pending downloads have space reserved, and the user can wait for them to finish or cancel one and retry. Only the localized text changes (all eight languages); the existing 5.6-second toast, font, positioning, queue admission and protections remain unchanged.
