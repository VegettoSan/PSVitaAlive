# PSVitaAlive · Technical update, December 8, 2026

This records behavior in `main`, not a new public client release. Two distinct physical-device checks used PSVitaAlive 02.25: `6998404` for downloading and applying updates, and `8062155` for opening existing local catalogs with Wi-Fi disabled. The maintainer reported a marked improvement in both. Only the second test has the timings recorded below; there is no matched baseline for a percentage speed-up.

## Catalog startup and refresh

- The client starts from the validated local catalog when available; browsing can continue while a replacement downloads and is parsed. A failed replacement must not discard the last usable snapshot. The regular Homebrew background refresh uses a single transfer instead of a parallel-range probe; validators from that transfer can be reused without a redundant HEAD.
- Homebrew, PSP, PS1 and Vita Games reuse the vendored yyjson in-situ reader with one decoder for legacy and compact keys. The input limits are **5 MiB** for Homebrew/PSP/PS1 and **6.5 MiB** for Vita Games. Games also cap temporary yyjson DOM allocations at **16 MiB**; that figure is not total client RAM. Oversized, unreadable or unsupported snapshots retain the SDK parser fallback. The published schema, platform cover keys, and content-ID zRIF index are unchanged.
- The loader transfers ownership without copying the whole catalog. After a tab switch, it releases the outgoing payload before decoding the incoming one, leaving **one full catalog in RAM while browsing**. A small Homebrew lookup keeps names and icons available for saved ZIPs. A background refresh may briefly hold two versions of the **same** active catalog so a failed update cannot blank the current view.
- The handoff preserves focus and scroll where possible, skips unnecessary sorting of already ordered records, and defers unrelated startup checks. It does not rebuild the installed-data list on every swap. An idle worker is woken when a tab requests a catalog, with the previous short polling interval retained as fallback.

Reference changes: [background refresh](https://github.com/VegettoSan/PSVitaAlive/commit/895b620), [handoff](https://github.com/VegettoSan/PSVitaAlive/commit/43c6ab7), [initial fast reader](https://github.com/VegettoSan/PSVitaAlive/commit/6998404), [single-catalog navigation and game readers](https://github.com/VegettoSan/PSVitaAlive/commit/c3bc7528ad599db6c133cd4b920d747e69b26d33). Regression checks: `tests/test_catalog_fast_json.cpp`, `tests/test_catalog_memory_policy.cpp`, `tests/test_catalog_recovery.py`, and `tests/test_update_image_performance.py`.

## Image scheduling

Images load on demand instead of downloading the entire catalog artwork at startup. On-screen icons and the open detail gallery take priority. Idle browsing can use **up to three** concurrent image downloads; transfers competing with a user download or another protected phase use the more conservative queue policy. Disk-cache reads have their own work path, and normalization remains serialized. A valid icon PNG already within the 128-pixel bound is reused without re-encoding; larger images are reduced, and screenshots retain the separate 384-pixel bound. A changed source URL invalidates only that image slot, not the whole app/cache. After switching catalogs, the first visible covers may be read from disk before the L/R debounce expires, once the GPU is safe; misses cannot start HTTP during that early pass. The PS1 cover source migration and regional matching rules are documented in [PS1 cover sources](IMAGE_CACHE.md#ps1-cover-sources).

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

### Physical Vita results: cached catalog opens

Caches were warmed in the preceding VPK; Wi-Fi was then turned off. Times start at the catalog request, not at the beginning of the app launch. The second observations are repeats after switching away and back.

| Catalog | Local data ready | Cards visible | First cached cover |
| --- | ---: | ---: | --- |
| Homebrew, startup / return | 0.848 / 0.959 s | 1.479 / 1.319 s | Same frame as the cards |
| Vita Games, two opens | 1.914 / 1.894 s | 2.302 / 2.285 s | 25 / 67 ms after the cards |
| PSP, two opens | 0.668 / 0.553 s | 1.000 / 0.872 s | Same frame as the cards |
| PS1 | 0.350 s | 0.655 s | Not observed |

Vita Games decoded 1,969 entries. Converting records into client items took approximately **1.06 s**; file read and JSON parse took about **0.52 s** and **0.26 s**, respectively. The device used the fast reader for all four catalogs. It did not need to download catalog data. These are absolute times from one device and session, not a before/after benchmark.

The temporary timestamps used to collect this table and their special CI artifact were retired after the check. Regular support logs and the existing opt-in general performance diagnostics are unchanged.
