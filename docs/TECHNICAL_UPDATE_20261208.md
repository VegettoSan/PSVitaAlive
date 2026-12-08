# PSVitaAlive · Technical update, December 8, 2026

This records behavior in `main`, not a new public client release. The physical-device check used the **02.25 test VPK built from `6998404`**. The maintainer reported that downloading and applying the catalog were markedly faster than in the preceding builds, with one brief pause during application. That is an on-device observation, not a frame-time benchmark or a claim that stalls are impossible.

## Catalog startup and refresh

- The client starts from the validated local catalog when available; browsing can continue while a replacement downloads and is parsed. A failed replacement must not discard the last usable snapshot. The regular Homebrew background refresh uses a single transfer instead of a parallel-range probe; validators from that transfer can be reused without a redundant HEAD.
- On supported Homebrew snapshots up to **5 MiB**, the native parser uses vendored yyjson in situ and the same application decoder for legacy and compact keys. Oversized or unreadable inputs and fast-path failures retain the SDK parser fallback. This does not change the published schema or replace the parser for the Vita, PSP or PS1 catalogs.
- The handoff preserves focus and scroll where possible, skips unnecessary sorting of already-ordered records, and defers unrelated startup checks. It does not rebuild the installed-data list on each catalog swap. Navigation keeps the active and last-used decoded catalogs when practical; lower-memory refresh can release inactive vectors without removing the validated files on disk.

Reference commits: [background refresh](https://github.com/VegettoSan/PSVitaAlive/commit/895b620), [handoff](https://github.com/VegettoSan/PSVitaAlive/commit/43c6ab7), [fast parser](https://github.com/VegettoSan/PSVitaAlive/commit/6998404). For regression checks, use `tests/test_catalog_fast_json.cpp`, `tests/test_catalog_memory_policy.cpp`, and `tests/test_catalog_recovery.py`. On a Vita, compare cached and changed-catalog launches and capture `session.log` with `[CatalogPerf]` timing (requires a build configured with `-DPSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS=ON`). Distinguish transfer, parse/save and UI handoff from the visible total.

## Image scheduling

Images load on demand instead of downloading the entire catalog artwork at startup. On-screen icons and the open detail gallery take priority. Idle browsing can use **up to three** concurrent image downloads; transfers competing with a user download or another protected phase use the more conservative queue policy. Disk-cache reads have their own work path, and normalization remains serialized. A valid icon PNG already within the 128-pixel bound is reused without re-encoding; larger images are reduced, and screenshots retain the separate 384-pixel bound. A changed source URL invalidates only that image slot, not the whole app/cache. See [Image cache](IMAGE_CACHE.md).

## Filters and list presentation

The filter modal uses a four-column grid with three visible rows, controller and touch navigation, distinct active-versus-focused states, and the active filter name in the header. Best- and worst-rated sorts compare the displayed average first, then put the app with more votes first when averages tie; entries with unknown ratings follow known entries. MinSans-Regular is no longer bundled. A saved selection for the removed bundled font falls back to the system PGF without removing support for custom fonts.

## Community and Accounts

- Cards, details and rankings reuse the public metrics snapshot rather than fetching those counts again for every screen. It is cached locally, and a confirmed local download, comment or rating change, or a manual Triangle refresh, can schedule one shared refresh. The list of comments is fetched separately. Do not use personalized votes or session data in a shared cache.
- Comment cards append into a single continuous list for guests and linked users. The server still returns small pages and the client loads the next page as needed; leaving and reopening can reuse bounded cached pages. Posting and voting still require the linked account.
- In-app reply notices reuse authenticated account activity, normally after startup or re-linking, without a periodic polling loop. Multiple replies to one root are grouped and open the relevant thread. The device keeps a bounded per-account history. Protocol 2 stores one shared seen cursor after the included threads are read, so a second Vita does not need to re-notify already acknowledged items. The Workers trigger records new eligible replies; it does not backfill historical replies. This is not a system push or LiveArea notification.
- Production Vita device sessions are persisted until logout or revocation; browser sessions keep their own expiry rules, and already expired sessions are not reactivated. Older VPKs may still enforce their legacy client expiry. The catalog-to-Accounts sync uses short-lived GitHub OIDC per run instead of a stored Cloudflare D1 API token.

See [production Accounts and notice protocol](../community/production/README.md), [catalog identity sync](../community/production/CATALOG_SYNC.md) and [sticker metadata](../community/production/STICKERS.md). On-device confirmation in this record is limited to the catalog performance pass; it does not certify every account scenario.

## Catalog publication and add-ons

The source of truth is `apps/*.json` and `authors/*.json` on `main`; [Validate and Generate Local Catalog](../.github/workflows/validate.yml) rebuilds the public catalog. Keep an official, direct VPK and a separate upstream release route for update tracking. A source ZIP is not a substitute for an installable VPK entry. If the author publishes only a ZIP, verify and preserve the eligible inner VPK first and publish its direct link. Use verified screenshots from the project first, including those in its README or nested media folders. If no real screenshot is available, use the VPK’s PIC0, then BG0, as gallery artwork; if neither exists, keep only the icon. Do not describe fallback artwork as a gameplay screenshot.

For a taiHEN plugin, preserve the author's required/recommended distinction and specify the install target, section and config line. For *Pokémon HeartGold* and *SoulSilver* v0.9.2, CapUnlocker 1.4 is installable in `ur0:tai/` under `*KERNEL`, with `ur0:tai/CapUnlocker.skprx` as the config entry. The [port release](https://github.com/Arfatnaik0/CLN-Pokemon-HGSS-PSvita/releases/tag/v0.9.2) recommends it for full four-core performance and requires the separate shader compiler; enabling the plugin is not a new dependency of the client itself.

### Production support logs

Regular builds keep the session log and error reports active, including failures in downloads, installs, storage, catalog recovery and community requests. Frame, catalog, image and ZIP performance probes and successful per-request community traces are disabled by default. Enable the CMake option above only when collecting dedicated performance measurements; no extra service calls are introduced.

### Local catalog opens

The Vita client keeps one active full catalog during normal navigation. It hands
ownership from the loader to the UI without duplicating the full item vector,
and the loader disposes of the previous tab before decoding the next one. A
small Homebrew lookup remains for saved ZIP names and icons. A background
refresh may temporarily keep both versions of the same tab so it can continue
displaying valid data and recover from a bad update.

Vita, PSP, and PS1 now use the same fast reader when within the platform file
and parser allocation limits; oversized or unsupported snapshots still use
the SDK reader. Keep the installed-content zRIF sidecar and each platform's
existing image namespace intact. Visible cached covers can start independently
of the input debounce, while protecting the GPU and preserving download priority.

For on-device measurements, use the separately named catalog measurement CI
artifact of the same `main` revision (`PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS`).
The regular publishable CI artifact leaves the measurement flag off. Test with
Wi-Fi off and existing caches, opening Homebrew and each game tab, then
returning to Homebrew. Repeat online to check background updates. The bounded
`[CatalogLoad]`, `[CatalogPerf]`, and `[CatalogOpen]` timings in `ux0:data/psvitaalive/logs/session.log` distinguish
local parse/ready, visible grid, covers, and longest frame during opening; they
do not log network payloads or per-frame activity.
