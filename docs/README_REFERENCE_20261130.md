> **Historical reference — 30 November 2026.** This preserves the previous root README at [commit 4dbd0b2](https://github.com/VegettoSan/PSVitaAlive/blob/4dbd0b297da9b150ff9b3462f8c452f2341a38ab/README.md), including older implementation notes and pending plans. Relative links have been adjusted for this folder. Some statuses and older descriptions are superseded by the [current project README](../README.md), current code, workflows and release notes. In particular, V2 publication is enabled on main and 02.20 is released. Do not treat historical instructions as a current implementation contract.

# PS Vita Alive Store

> **Download queue (source integration, 2026-11-26):** [Gestor de descargas: arquitectura, pruebas y mantenimiento](../docs/DOWNLOAD_QUEUE_INTEGRATION_20261126.md). The in-client manager permits catalog browsing while the protected session executes grouped FIFO tasks; the active task and pending tasks precede terminal history. Legacy single-job overlay descriptions below do not override the queue's session-wide protection, token checks or explicit recovery. This source integration does not publish a new release.

> **Catalog Schema V2 migration (feature branch):** Individual app, author
> and category records use compact JSON keys in
> [feature/catalog-schema-v2](https://github.com/VegettoSan/PSVitaAlive/tree/feature/catalog-schema-v2).
> The new Vita client can read both V1 and V2; public catalog URLs remain
> V1 until a controlled post-release switch. See
> [migration plan](../docs/CATALOG_SCHEMA_V2_MIGRATION.md).

<p align="center">
  <img src="https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/web/assets/logo/PSVitaAlive_Store_logo_text.png" alt="PS Vita Alive Store" width="520">
</p>

<p align="center">
  <strong>A free, open catalog platform for PlayStation Vita: homebrew and commercial packages.</strong>
</p>

PS Vita Alive Store helps users discover, download and install content on PlayStation Vita. Infrastructure stays free and server-less: **GitHub**, **GitHub Actions** and **GitHub Pages**.

**Latest stable client: [GitHub Releases](https://github.com/VegettoSan/PSVitaAlive/releases/latest)** · [Download VPK](https://github.com/VegettoSan/PSVitaAlive/releases/latest/download/PSVitaAlive.vpk) · Title ID `PSVAS1178`. The in-app updater checks GitHub Releases. [02.20 release notes](../docs/releases/02.20.md).

---

## Repository layout

| Area | Role |
|------|------|
| `apps/`, `authors/`, `categories/` | Canonical **homebrew** editable data |
| `scripts/`, `.github/workflows/` | Import, normalize, validate, generate catalogs |
| `catalog.json`, `authors.json`, `categories.json` | Generated **homebrew** public contract |
| `catalog_psvita_games.json` | Commercial **PS Vita** games (PKG / DLC / Updates / Mods) — **no** embedded zRIF |
| `catalog_psvita_games.zrifidx` | Separate **zRIF** index for Vita PKG licenses (`content_id` → zRIF) |
| `catalog_psp_games.json` | **PSP** commercial catalog |
| `catalog_ps1_games.json` | **PS1** commercial catalog |
| `web/` | Static website (GitHub Pages) |
| `Client PSVitaAlive/` | Native PS Vita client (VPK) |
| `sources/`, `catalog_overrides/` | External source config and manual enrichment |
| `docs/` | Extra documentation, including native-client image cache, localization and [adaptive downloading / ZIP extraction](../docs/ADAPTIVE_DOWNLOAD_PIPELINE_20261018.md) |

```text
apps/*.json  (+ optional external sources if enabled)
        │
        ▼
 normalize → merge → overrides → validate
        │
        ▼
 catalog.json / authors.json / categories.json
        │
        ├───────────────┐
        ▼               ▼
     Website        PS Vita client
```

Commercial catalogs (`catalog_psvita_games.json`, etc.) are maintained separately and also consumed by the website and client.

**Do not hand-edit generated `catalog.json` / `authors.json` / `categories.json`.** Edit `apps/` or overrides instead.

---

## Public catalog endpoints

### Homebrew

```text
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog.json
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/authors.json
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/categories.json
```

### Commercial / multi-catalog

```text
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_psvita_games.json
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_psp_games.json
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_ps1_games.json
https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_psvita_games.zrifidx
```

### Native client — commercial PKG install (verified)

Commercial packages are routed by **platform** and **Settings → PSP / PS1 target**:

| Catalog / content | Settings target | Path |
|-------------------|-----------------|------|
| **Vita Games** PKG | *(any)* | System **BGDL** + zRIF/RIF → LiveArea (unchanged) |
| **PSP / PS1** PKG | **LiveArea** | System **BGDL** → LiveArea bubble (NoPspEmuDrm recommended) |
| **PSP / PS1** PKG | **Adrenaline** | Direct download + **pkg2zip-style unpack** → selected `ux0:pspemu` or `uma0:pspemu` (**no** LiveArea bubble) |

**Adrenaline media format** (Settings → **PSP media**):

| Value | Default | Result |
|-------|---------|--------|
| **Folder** | yes | PSP → `<mount>:pspemu/PSP/GAME/<ID>/EBOOT.PBP`; PS1 → same GAME layout |
| **ISO** | | PSP → `<mount>:pspemu/ISO/<title> [<ID>].iso` (EBOOT→ISO conversion) |

The `<mount>` prefix uses the selected Adrenaline storage device (`ux0` by default, or mounted `uma0`). In **02.17**, the install dialog shows this destination; installed PSP/PS1 badges can also show the detected device (`ux0`, `uma0`, `imc0`, or `xmc0`).

The client **probes PKG `content_type`** before unpacking: only PSP/PSX packages use the Adrenaline path. **Vita Game PKGs never go through pspemu unpack**, even if Adrenaline is selected.

Vita BGDL flow (when used):

1. Resolve zRIF / RIF for the **selected link** (per-region / per-DLC `content_id`)
2. Enqueue URL + license with the system UI (notification title = **game name**)
3. User monitors LiveArea notifications until install completes

Requires a real device with taiHEN, **NoNpDrm** (and related plugins as needed), and a client build with **UNSAFE** privileges for ShellSvc access. See [`Client PSVitaAlive/source/installer/README.md`](../Client%20PSVitaAlive/source/installer/README.md).

Any HTTP client can consume these JSON files without using this store’s UI.

### Using PSVitaAlive catalog data? Attribution terms

PSVitaAlive is a **free, community-driven catalog** built by collecting, reviewing, organizing, validating, and maintaining information from original developers, public community sources, and contributions from the PS Vita scene. We share the homebrew catalog so other stores, tools, and developers can reuse it freely. Maintaining this collection takes ongoing effort.

**If you reuse new, original PSVitaAlive catalog contributions published after the licensing transition, attribution is required under CC BY 4.0 wherever that license applies.** A credit in your README, documentation, website or app's About/Credits screen is generally an appropriate way to provide it, considering your medium. Example:

> Homebrew catalog curation and original metadata: [PS Vita Alive Store (PSVitaAlive)](https://github.com/VegettoSan/PSVitaAlive) and contributors — [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).

When redistributing covered material, also retain the applicable licensing information and indicate if you made changes. **The credit does not imply PSVitaAlive endorses your project.**

**Important CC0 exception:** catalog material already published under CC0 — including the full historical snapshot at [commit `78b7399`](https://github.com/VegettoSan/PSVitaAlive/tree/78b739951e3f4f8b035519de02302f8a82ec370c) — **remains reusable without credit**. The previous permission cannot be revoked. The new attribution condition only applies to *new, original, rights-covered contributions* that PSVitaAlive or contributors are entitled to license under CC BY 4.0. A generated JSON may combine historical CC0 data, new material and third-party references: it must **not** be presumed that the entire file or all of its factual contents are exclusively CC BY 4.0. See [CATALOG_LICENSE.md](../CATALOG_LICENSE.md).

**Content ownership:** PSVitaAlive curates catalog metadata and links; it does **not** own the referenced **homebrew, VPKs, Game Files / data packs, plugins, ports, mods, PKGs, DLC, updates, source code, images, screenshots, or other third-party downloads**. Those remain with their respective creators or rights holders. Please credit original homebrew developers and upstream sources, and respect their applicable licenses. A catalog entry or download link is not a grant of rights to redistribute third-party content.
---

## Link types (website, app JSON & client)

Every installable or reference URL lives in `links[]` with a `type`. The **website** and the **PS Vita client** group them into sections so downloads are not mixed together.

| `type` | Typical content | Website section | Client (detail) |
|--------|-----------------|-----------------|-----------------|
| `Download` | Main `.vpk` / primary payload | Downloads | Downloads |
| `PKG` | Commercial base package | Downloads | PKG |
| `DLC` | Downloadable content | DLC | DLC |
| `Update` | Official / game updates | Updates | Updates |
| `Patch` | Patches (often treated with Updates) | Updates | Updates |
| `Data Files` | Extra data `.zip` (extract) | Data Files | Data Files |
| `Game Files` | Large game data `.zip` (extract) | Game Files | Game Files |
| `Mod` / `Mod Pack` | Mods / mod packs | Mods | Mods |
| `Mirror` | Alternate download URL | Other Links | Other |
| `Plugin` | taiHEN plugin binary | Plugins | Plugin (install + config.txt) |
| `Repository` / `Official Website` / `Documentation` / `Issues` / `Community` / `Other` | Informational | Other Links | Other |

**Optional link fields**

| Field | Meaning |
|-------|---------|
| `size` | Integer **bytes** (app generator can enter B/KB/MB/GB and converts) |
| `extract_path` | Where the client extracts a ZIP **without** asking (e.g. `ux0:data/`). Used for **Data Files**, **Game Files**, **Mod**, **Mod Pack**, **Patch**. If empty, the client shows the quick-path picker. |
| `recommended` (`rec` in compact V2) | At most **one** link per app may be `true`. For Homebrew submissions with a VPK, mark only the primary `Download` VPK; keep alternate VPKs and Game/Data Files unmarked. This is submission guidance, not a new validation requirement. |
| `content_id` | Preferred key for commercial PKG license lookup in `catalog_psvita_games.zrifidx`. |

PS Vita commercial entries may include per-SKU language notes and update PKG links from NoPayStation-style data. Homebrew records live under `apps/*.json` (see [`apps/README.md`](../apps/README.md)).

---

## Clients

### Website (`web/`)

Static catalog browser: homebrew, authors, categories, commercial game pages, **App JSON generator**, and news/content driven from the repo.

### PS Vita client (`Client PSVitaAlive/`)

Native client (Title ID **PSVAS1178**). Users only need to **open the client**: if a newer **GitHub Release** exists, the app can **check, download and install the update automatically** (via helper bubble **PSVAUPDT1**). No PC required for routine updates.

**Highlights**

- Catalogs: Homebrew, Vita Games, PSP, PS1
- Search, Settings (**PSP/PS1 target**, **PSP media** Folder/ISO, **color theme** + first-run picker with preview/confirm and **smooth palette cross-fade**, **UI font** styles, **language** System/manual), touch + controls; News modal (from `news.txt`); optional Discord error **Report**
- **Discord QR**: a theme-independent purple footer button opens the existing offline QR window with the official invitation link; startup news from `news.txt` still works. See [Discord community guide](../docs/DISCORD_COMMUNITY_QR_20261027.md).
- **Built-in keyboard (replaces Sony IME for text entry):** QWERTY English keys + numbers/symbols, D-pad / **left stick** / touch, persistent SHIFT, hold-to-delete, translated labels and selected-theme backdrop. Used for searches **and custom ZIP extraction paths**; see [the decision and technical guide](../docs/KEYBOARD_NATIVE_IME_REPLACEMENT_20261020.md).
- **Multilanguage UI**: currently packaged `en`, `es`, `fr`, `de`, `it`, `pt-PT`, `pt-BR`, `ru`; unavailable/missing keys fall back to English; catalog text stays unchanged — see [docs/MULTILANGUAGE.md](../docs/MULTILANGUAGE.md)
- **Image cache v3**: images download on demand; changing an image URL replaces only that resource; startup checks disk use and, only when cache is over **200 MiB**, removes oldest complete files down to about **40 MiB** with localized progress — see [docs/IMAGE_CACHE.md](../docs/IMAGE_CACHE.md)
- Downloads (MediaFire CDN resolution, Archive.org fastest-edge selection + failover, GitHub, …) with retries on slow networks and SSL connect errors
- Install: **VPK** (including nested `.vpk` inside a release ZIP), **ZIP** extract (`extract_path` or quick paths; large / >2 GB archives; EOCD/ZIP64 retries), licensed **Vita PKG** via system **BGDL**, **PSP/PS1 PKG** via BGDL (LiveArea) or **Adrenaline unpack** (Folder/ISO via pkg2zip-style pipeline)
- **Manual ZIP recovery on extraction failure:** completed data ZIPs may be
  preserved as one `.zip` or as raw `.zip.001`...`.004` byte ranges under
  `ux0:data/psvitaalive/manual/<title_id-or-app_id>/`. Selecting a saved
  archive offers **Retry extraction / Delete / Cancel**, with a separate
  deletion confirmation; retry is offline. Direct VPK failures keep their
  own cleanup path. See [saved ZIP formats](../docs/SAVED_ZIP_SEGMENTS_20261025.md).
- **Plugin** catalog links: download to `extract_path`, append line to taiHEN `config.txt` (section-aware, append-only), reboot prompt
- **Essential plugins** prompt after theme + News: detects missing **kubridge**, **fd_fix** (file + config line) and **libshacccg** (file only); one-tap install + reboot
- **Plugin updates (planned):** remote manifest + size/hash checks — see [docs/PLUGIN_UPDATES.md](../docs/PLUGIN_UPDATES.md) (not implemented yet)
- **Space protection (individual + Install All, integrated in main 2026-11-24):** check free `ux0:` space **before** queuing downloads. Game/Data ZIP STORE estimates include the downloaded package and extracted files; Install All checks the selected queue once, keeps known-size budgets even when some links have unknown size, and retains HTTP 200/206/runtime guards. See [current predownload policy](../docs/PREDOWNLOAD_SPACE_RESERVATION_20261122.md) and [PR #110 integration record](../docs/PR85_STABLE_INTEGRATION_20261124.md).
- **Minecraft ZIP small-file slowdown (open):** a very dense directory under `Minecraft/Common/Modern/sound/bee/` still causes severe delays around 17% of extracted bytes in hardware tests. The Vita-tested **existing-file direct-open fast path** is now in `main` via [PR #113](https://github.com/VegettoSan/PSVitaAlive/pull/113); the ZIP parallel pipeline and the unresolved **new-file creation slowdown** remain in [draft PR #85](https://github.com/VegettoSan/PSVitaAlive/pull/85). The separate CRC-verified retry/skip mode remains in [draft PR #112](https://github.com/VegettoSan/PSVitaAlive/pull/112). See [fast-path details](../docs/ZIP_EXISTING_FILE_OPEN_FASTPATH_20261124.md). See the [investigation and safe follow-up plan](../docs/MINECRAFT_ZIP_DIRECTORY_STALL_FOLLOWUP_20261124.md).
- During download/install/extract: **screen forced on**, **PS button locked**, soft power-off menu locked (see [Downloads & installations](#downloads--installations-ps-vita-client))
- Voluntary **Download cancelled** UI (no false “Installation failed” / no Report)
- Self-update from [Releases](https://github.com/VegettoSan/PSVitaAlive/releases) (see below)
- Plugin detection (prefer `ur0:tai`); Settings INFO shows NoNpDrm / NoPspEmuDrm / kubridge / fd_fix / libshacccg status
- Session logs under `ux0:data/psvitaalive/logs/`

#### Client changes in 02.17

- **Cards:** show version, author, size, status and file indicators without the release date; that date remains in details and sorting.
- **Filters:** display the localized **Filters** caption when inactive, otherwise the selected option; long labels use marquee.
- **PSP / PS1:** installation progress and completion identify the destination; the installed badge identifies the detected storage device with marquee in the original card width.
- **Stability:** corrected UI flicker after updates, removed a duplicate draw/update and reduced disk-index invalidations.
- **Discord:** current invite QR and public links, plus separate forum threads for manually written problems/suggestions (automatic reports remain independent).

[Implementation, CI and test scope](../docs/RELEASE_02_17_TECHNICAL_20261028.md) · [Official notes](../docs/releases/02.17.md).

#### Why PSVitaAlive uses its own keyboard

Repeated openings of the native Sony IME produced reproducible crashes on real PS Vita hardware. Multiple PS Vita dumps pointed to `SceCommonDialogPafMain` in `ScePaf` (module offset `0x13D8`), although the original trigger was **not conclusively identified**. Experiments with IME language/type, trace overhead, texture release and image-worker synchronization did not yield a reliable fix. The supported input path is now an **in-app vita2d modal** integrated with the theme and current interface language (character layout stays English QWERTY). This change does not remove unrelated Sony install/updater modules or the `SceCommonDialog_stub` link needed by `vita2d`.

Implementation and validation: [native keyboard replacement decision (20 Oct 2026)](../docs/KEYBOARD_NATIVE_IME_REPLACEMENT_20261020.md).

#### Image cache lifecycle

The client does not preload every catalog image into RAM. Media files are cached on disk in `ux0:data/psvitaalive/cache/images/v3/` and requested as needed.

Each image resource receives a stable identity based on catalog + item + role (`icon`, `cover`, `shot0`, ...), while the current remote URL contributes a separate hash. This means a catalog update can identify an old and new version of the same icon/screenshot even before the new file is downloaded.

Replacement is intentionally **per image**:

```text
new URL requested
→ download/validate new image
→ on success, remove older files for that same resource only
```

A failed new download does not trigger deletion of the old resource first.

Global disk maintenance is separate and happens only during startup:

```text
<= 200 MiB → keep cache
> 200 MiB  → delete oldest whole image files until ~40 MiB remain
```

The startup loading overlay shows localized checking/cleaning progress. During normal navigation there is no global size scan or eviction loop. An image removed by startup maintenance simply downloads again the next time it is requested.

Detailed design: [`docs/IMAGE_CACHE.md`](../docs/IMAGE_CACHE.md).

**Client performance / integration status (12 Oct 2026):** Cache-first startup, image bucket workers and event-driven UX0 were merged via [PR #28](https://github.com/VegettoSan/PSVitaAlive/pull/28). The [PR #30](https://github.com/VegettoSan/PSVitaAlive/pull/30) asynchronous session logger and reduced diagnostic noise were subsequently approved after a positive real-PS Vita navigation test, preserving logs useful for error reports without opening/closing session.log on the render thread. The experimental binary Homebrew index (`.fastidx`) **was not merged**; GPU PNG decoding hitches can still occur in some cases. See [`docs/CLIENT_PERFORMANCE_STATUS_20261012.md`](../docs/CLIENT_PERFORMANCE_STATUS_20261012.md) and [`docs/ASYNC_REPORT_LOGGER_20261012.md`](../docs/ASYNC_REPORT_LOGGER_20261012.md).

#### Automatic client updates

```text
Open PS Vita Alive Store
        │
        ▼
  Check GitHub Releases /latest  (if enabled in config/settings)
        │
        ├─ up to date → load catalogs as usual
        └─ newer VPK → download → install updater PSVAUPDT1 →
              updater promotes new client → relaunches store →
              removes temporary updater bubble
```

- Toggleable (startup config / settings); safe path uses **PSVAUPDT1** because a Vita app cannot reliably promote **itself** while running.
- Manual fallback VPK: `ux0:data/psvitaalive/update/PSVitaAlive.vpk`
- Details: [`Client PSVitaAlive/README.md`](../Client%20PSVitaAlive/README.md) and [`Client PSVitaAlive/source/update/README.md`](../Client%20PSVitaAlive/source/update/README.md)

**Publication:** `publish-client-release.yml` creates a new tag/release from the **exact successful VitaSDK CI artifact**, after checking `APP_VER`, Title ID and ZIP integrity; it also attaches a SHA-256 file. Publishing requires matching `docs/releases/<version>.md` and never edits generated catalogs. [Versioning contract](../docs/self-update-versioning.md).

**Releases:** https://github.com/VegettoSan/PSVitaAlive/releases  
**Website:** https://vegettosan.github.io/PSVitaAlive/  
**Official Discord:** [Join the PSVitaAlive community](https://discord.gg/byn8FDuDrw)

---

## Recommended setup (real PS Vita)

For **stable downloads and HTTPS** on real hardware, configure the console as follows.

### CFW / plugins

| Recommendation | Why |
|----------------|-----|
| **HENkaku / h-encore / Enso** (as appropriate for your firmware) | Required to run homebrew and taiHEN plugins |
| **[iTLS-Enso](https://github.com/SKGleba/iTLS-Enso) — full version** | Replaces the system TLS stack so modern HTTPS (GitHub, MediaFire, Archive.org, many CDNs) works. The **full** package is preferred over minimal installs when you rely on the store client for large HTTPS transfers |
| **NoNpDrm** | Licensed Vita PKG / DLC / updates (BGDL path) |
| **NoPspEmuDrm** (kernel + user as required) | PSP / PS1 LiveArea bubbles and related content |
| Prefer **`ur0:tai`** over `ux0:tai` | Survives memory-card changes; client plugin detection prefers ur0 |

iTLS-Enso repository and releases:

- Project: [https://github.com/SKGleba/iTLS-Enso](https://github.com/SKGleba/iTLS-Enso)
- Releases: [https://github.com/SKGleba/iTLS-Enso/releases](https://github.com/SKGleba/iTLS-Enso/releases)

Install the **full** build when possible, reboot, then test HTTPS (open the client and load a catalog).

### DNS (Wi-Fi)

Use reliable public DNS on the Vita’s Wi-Fi connection so hostnames used by the client resolve consistently:

| Role | Address |
|------|---------|
| **Primary** | `8.8.8.8` |
| **Secondary** | `8.8.4.4` |

Path on the system UI (typical): **Settings → Network → Wi-Fi → [your network] → Advanced settings → DNS** → set primary/secondary as above (disable “Automatic” DNS if present).

These are [Google Public DNS](https://developers.google.com/speed/public-dns). Other stable resolvers (e.g. `1.1.1.1` / `1.0.0.1`) are acceptable; the important part is **not** leaving a broken ISP DNS that fails intermittent lookups during multi-GB transfers.

### Storage and power

- Prefer a healthy **SD2Vita / USB** setup with enough free space. Storage
  checks depend on link type and stage: VPK/direct packages retain the 2.1×
  staging floor, ZIP downloads use a different preflight, and `Install All`
  accounts for selected links with a 25% + 128 MiB safety reserve. Real HTTP
  size and extracted ZIP growth can require additional checks.
- The client image cache is bounded at startup: it is left alone at or below **200 MiB**, and if larger it is trimmed to roughly **40 MiB** by deleting oldest complete cached images. This does not affect installed apps or downloaded install payloads.
- Keep the Vita **plugged in** for multi-GB **Game Files** / VPK installs when possible.
- Do **not** force power-off (hold power 10–30s) during an active download or extract — that truncates files and produces incomplete ZIPs.

---

## Downloads & installations (PS Vita client)

Technical overview of how the native client moves bytes and installs content. Details live under [`Client PSVitaAlive/source/installer/README.md`](../Client%20PSVitaAlive/source/installer/README.md).

### Content paths

| Content | Mechanism | Notes |
|---------|-----------|--------|
| Homebrew **VPK** (or ZIP containing a `.vpk`) | HTTP download → extract if needed → `scePromoterUtility` (async promote + poll) | Work dir `ux0:data/psva_vpk` |
| **Data Files / Game Files** (ZIP) | HTTP download → integrity pre-check → extract | `extract_path` from catalog or quick-path picker; large archives supported (including **>2 GB** via libzip + custom `sceIo` source) |
| Commercial **PKG** (Vita / PSP / PS1) | License resolve → **BGDL** system queue | Progress in LiveArea notifications; not a silent “promote raw PKG” path |

### Why the client locks the shell and keeps the screen on

HTTP downloads and ZIP extraction run **inside the client process** (libcurl + worker threads). Unlike system BGDL for commercial PKG, if the process is suspended or killed mid-transfer:

- TCP streams stop and file handles can become invalid
- Partial ZIP files often lack a valid **EOCD / ZIP64** end-of-central-directory marker
- Without a safe resume checkpoint, a truncated ZIP may fail with **`zip_open` / incomplete archive** errors; the DownloadManager now keeps verifiable partial data during same-session pause and Wi-Fi interruption, but still refuses unsafe reuse

To reduce that class of failure, while a job is in **Downloading** or **Installing** state the client:

| Protection | API / behaviour | What the user sees |
|------------|-----------------|---------------------|
| **Anti auto-suspend** | `sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND)` on a keep-awake thread while `busy()` | Console does not idle-suspend during the job |
| **Screen stays on** | Also `DISABLE_OLED_OFF` + `DISABLE_OLED_DIMMING` while busy | Panel does not dim/blank mid-progress |
| **PS button blocked** | `sceShellUtilLock(SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN)` | Cannot exit to LiveArea until the job ends |
| **Soft power-off menu blocked** | `sceShellUtilLock(SCE_SHELL_UTIL_LOCK_TYPE_POWEROFF_MENU)` | Short power-hold “Power Off” menu suppressed |
| **Locks released** | `sceShellUtilUnlock` on Completed / Failed / Cancelled / shutdown | Normal PS / power behaviour returns |

**Hard force power-off** (long hold) cannot be blocked in userland — it is a system/hardware path. The UI shows a high-visibility **LOCKED** banner and toasts if the user presses START, SELECT, L/R, or other keys during a job.

### Incomplete ZIP detection

Before opening a downloaded archive, the installer can reject files that do not look complete on disk (missing EOCD / ZIP64 marker near the end of the file). That fails early with a clear error instead of a cryptic extract crash — typical after suspend, kill, or network cut mid-download.

### User-facing progress UI

During an active job the progress overlay states explicitly that:

- The **screen stays on**
- **PS button and power menu are disabled**
- **SQUARE** or the highlighted **front-touch Pause/Resume** button is available while the client-managed HTTP download is active or paused; **CIRCLE** cancels and removes temporary parts

Toasts reinforce the same message if Settings, exit, or catalog switch are attempted. The OLED wake-first tap and all shell/power safety restrictions remain intact.

### Pause, resume and Wi-Fi interruption recovery

- During native HTTP downloads, **SQUARE / front-touch Pause** safely saves the current job; **SQUARE / front-touch Resume** verifies the server and resumes only the missing bytes. The button remains a **permanent user-facing feature**.
- For eligible **2/4-range HTTP 206** transfers the client saves validated per-range prefixes and a checkpoint; it does not need to redownload the whole ZIP/VPK after a normal pause. Serial downloads use the same job and 64-bit Range resume when safe.
- When Wi-Fi disconnects during a transfer, the client requests a safe pause and preserves validated bytes. Reconnect Wi-Fi and **press Resume** to continue. Resuming is not promised automatically.
- Before a new download or Install All wizard, a disconnected or still-connecting console receives a localized notice. Having a network link **does not guarantee Internet connectivity**, so failures remain provider-neutral until a real HTTP response shows otherwise.
- Paused partials are retained **only while PSVitaAlive remains open**; an app relaunch triggers the existing orphan-job cleanup. The native HTTP pause does **not** control BGDL/system PKG installations, extraction or the client self-updater.
- Technical reference: [Pause / resume and Wi-Fi recovery](../docs/DESCARGAS_PAUSA_REANUDACION_Y_CONECTIVIDAD.md), [HTTP 206 safeguards](../docs/HTTP206_PAUSE_RESUME_TEST_20261026.md) and [provider-neutral UI wording](../docs/UI_PROVIDER_NEUTRAL_MESSAGING.md).

### PSP DLC and Adrenaline media

PSP **DLC** installs from the client require **LiveArea** target **or** Adrenaline **Folder** mode. Adrenaline **ISO** mode shows a toast and blocks the DLC action (DLC is not recognised correctly as ISO).

### Practical recommendations during large installs

1. Start the download and **leave the client in the foreground**; you may temporarily pause/restart eligible HTTP jobs using SQUARE or touch, without closing the client.
2. Do not rely on turning the screen off to “save battery” during Game Files — the client keeps the screen on on purpose.
3. Prefer a stable Wi-Fi link and the DNS settings above; flaky DNS is a common cause of stalled HTTPS.
4. Ensure **iTLS-Enso (full)** is installed if catalogs or CDNs fail TLS handshake.
5. After an incomplete ZIP / `zip_open` failure, do **not** reuse unverifiable parts; cancel/clean the failed job before retrying with a stable source. A paused **verified** checkpoint is different and can safely be resumed within the same session.
6. For commercial PKG, after “Queued…”, finish the install from **LiveArea notifications** — that path is system BGDL and can continue differently from in-app HTTP ZIP downloads.

## Contributing data

Prefer pull requests that edit **source** data (`apps/`, overrides, scripts) rather than generated catalogs.

For a primary Homebrew `.vpk` link, prefer `type: "Download"` and the exact `name: "VPK"` (compact V2: `t: "Download"`, `n: "VPK"`) so the automatic release synchronizer can identify it. This is recommended rather than required; see [`apps/README.md`](../apps/README.md) for details.

1. Add or edit `apps/*.json` (and authors/categories when needed).
2. Run validation / generation scripts (or rely on CI).
3. Confirm website and client still load the public JSON endpoints.

See module READMEs under `apps/`, `scripts/`, and `docs/`.

---

## Data sources & credits

### Current situation (transition in progress)

The automatic **VitaDB** feed was removed from the default pipeline. External acquisition may still use **VitaHomebrewDB** and manual curation while the catalog moves toward independent maintenance.

### VitaDB migration note

Historical enrichment may still reflect data that originally came from public VitaDB-era indexes. Credit remains with upstream authors and catalog maintainers.

### Important ownership clarification

PSVitaAlive is an **index and community discovery project**, not the owner of third-party downloads or works. We compile and maintain metadata (names, versions, categories, credits, descriptions and links) from developers, community contributions and upstream catalogs. Listing something does **not** transfer ownership or grant distribution rights over the linked content.

### What this project adds

- Compilation of a unified directory from multiple community and developer sources
- Normalization, validation, deduplication, and consistent categories/subcategories
- Human review, community contributions, and ongoing maintenance of records and links
- Free public catalogs, clients and documentation for discovery and reuse

Our contribution is the **work of compiling, organizing and maintaining the catalog**, to the extent it is original to this project — **not ownership of the applications, external data files, or source materials themselves**.

### Commercial catalogs

PS Vita / PSP / PS1 package listings and license sidecars may incorporate public metadata associated with communities such as **NoPayStation** and related tools. Those files are **not** covered by the homebrew catalog's CC0 dedication; respect third-party rights and do not treat zRIF or PKG links as content owned or licensed for redistribution by this project.

## License and ownership

### What this project is

PS Vita Alive Store is a **discovery and download helper** for the PS Vita scene. It collects references to work shared by developers and the community; it does **not** claim ownership of third-party homebrew apps, VPKs, Game Files, plugins, ports, source code, mods, icons, screenshots, PKGs or other third-party content. Rights remain with their respective creators or rights holders. Each homebrew entry keeps author information (`author_ids` / author profiles) and, when available, links to original repositories or releases.

### Software (client, scripts, tooling)

| Part | Terms |
|------|--------|
| **Software** (Vita client, updater, scripts, web tooling, build system) | **[MIT License](../LICENSE)** — use, copy, modify, distribute, etc., with the MIT notice |

### Homebrew catalog data

| Part | Terms |
|------|--------|
| **Historical homebrew catalog material** (published through [commit `78b7399`](https://github.com/VegettoSan/PSVitaAlive/tree/78b739951e3f4f8b035519de02302f8a82ec370c)) | **[CC0 1.0](../CATALOG_LICENSE_CC0_LEGACY.md)** — attribution optional; prior permissions remain valid |
| **New original homebrew catalog contributions** published after this licensing transition, to the extent the project/contributors own licensable rights | **[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)** — attribution required when the license applies |
| **Third-party metadata and referenced works** | Their respective owners' licenses and applicable rights; not automatically CC BY 4.0 or CC0 |

**The catalog stays free to reuse, modify and redistribute.** For new, original PSVitaAlive material under CC BY 4.0, provide appropriate credit to PSVitaAlive and contributors, link the source and license, and indicate modifications. **Previously published CC0 material is still free to reuse without attribution.** A generated catalog may combine differently licensed materials; factual data and third-party works are not claimed as PSVitaAlive property.

Details and the transition boundary: [CATALOG_LICENSE.md](../CATALOG_LICENSE.md).

### Third-party rights (unchanged)

- Homebrew **VPKs, source code, Game Files / data packs, plugins, mods, artwork, icons, screenshots and other binaries** retain their original authors' or rights holders' terms.
- The catalog may reference **PKG, DLC and updates**; these remain third-party content. A link in PSVitaAlive does not grant redistribution rights.
- Information from upstream catalogs and community contributors remains subject to any applicable third-party rights.
- Commercial catalogs and zRIF/license sidecars are **not** covered by the CC0 homebrew catalog dedication.
- The original CC0 dedication applies only to rights PSVitaAlive could grant in its own historical homebrew catalog compilation, not to anyone else's content. The new CC BY 4.0 terms likewise cover only new, original contributions over which their licensors hold applicable rights.

### Upstream catalogs

Public databases and community work (including projects associated with VitaDB, VitaHomebrewDB, and many individual authors) have helped with discovery and enrichment over time. Credit for that work stays with those projects and authors. This store’s goal is to facilitate finding and installing content, not to replace or claim the creators’ work.

## Client networking notes (v01.18+)

- Downloads use libcurl **8.x** on VitaSDK; the linked OpenSSL must match that libcurl build (**1.1.1** in the official `vitasdk/vitasdk:2026.08` CI image observed on 27 October 2026; some older SDK environments used 1.0.2). Peer verify is currently off on device (CA store limitations). See [OpenSSL/libcurl CI linker regression](../docs/VITASDK_OPENSSL_LINKER_FIX_20261027.md).
- **Internet Archive**: automatic **edge failover** via item metadata when TLS fails on `dn*` / `.ca.archive.org` nodes (prefer `ia*` / `.us.archive.org` edges). See client logs and optional `docs/NETWORK_TLS.md`.
- Retries on `CURLE_SSL_CONNECT_ERROR` (35) and related connect failures; host hints for GitLab / Archive / GitHub.
- **PSP / PS1 target** in Settings: **LiveArea** = PKG via system BGDL (bubble). **Adrenaline** = pkg2zip-style unpack to `ux0:pspemu` (**no** LiveArea bubble). Vita **VPK** / Vita **PKG** paths are unchanged.

## Plugin links & essential plugins

Catalog `links[]` may include `type: "Plugin"`:

| Field | Meaning |
|-------|---------|
| `url` | Direct download of `.skprx` / `.suprx` / binary |
| `extract_path` | Destination directory (default `ur0:tai/`) |
| `section` | taiHEN section: `*KERNEL`, `*main`, `*ALL`, custom, or `none` (skip config) |
| `line` | Exact line appended under that section (e.g. `ur0:tai/foo.skprx`) |

Install is **append-only** to `config.txt` (never deletes existing lines). After one or more plugin installs the client shows a **Restart required** modal (soft reset via `scePowerRequestColdReset`); LiveArea exit is blocked until restart. Hold **L** at boot to disable taiHEN plugins if something goes wrong.

**Essential plugins** (checked after first-run theme picker + News):

| Plugin | Path | config.txt |
|--------|------|------------|
| kubridge.skprx | `ur0:tai/` (also checks `ux0:tai/`) | required under `*KERNEL` |
| fd_fix.skprx | same | required under `*KERNEL` |
| libshacccg.suprx | `ur0:data/` | **not** listed in config (file presence only) |

If any are missing, a modal offers **Install plugins** or **Remind me later**. Install uses the same Plugin pipeline and sequential queue.

## Recommended device setup

| Recommendation | Why |
|----------------|-----|
| **[iTLS-Enso](https://github.com/SKGleba/iTLS-Enso)** full | Modern TLS for many HTTPS hosts on real hardware |
| DNS primary **8.8.8.8**, secondary **8.8.4.4** | Stable resolution for Archive.org / GitHub / CDNs |
| **NoNpDrm** + **NoPspEmuDrm** | Licensed Vita PKG and PSP LiveArea bubbles |
| **kubridge** + **fd_fix** + **libshacccg** | Many ports / advanced homebrew |
| Prefer **ur0:tai** for plugins | Survives memory card swaps better than ux0-only setups |


## ZIP recovery, multiple saved archives, and deep directories

- PSVitaAlive detects overly deep ZIP directory branches (device-path depth greater than ten components on tested Vita storage), extracts each affected subtree to a shallow temporary directory **on the same device**, then moves the complete folder to its unchanged original location with `sceIoRename`. It never modifies individual ports, omits data, or rewrites the catalog.
- Real PS Vita verification (19 October 2026): Simpsons Hit & Run, 3,877 ZIP entries, 1,956,255,106 uncompressed bytes, 56 files in `_stubs` moved to their original folder, extraction completed, game launched. This validates that one hardware/use-case; generic regressions remain important.
- In the app detail, the **Saved ZIP** section lists **one named button per recovered ZIP** belonging to that app. It is hidden when no validated recovery ZIP exists. Each button re-extracts only the selected ZIP, offline.
- On successful extraction **and** completion of every pending folder move, PSVitaAlive removes the corresponding downloaded or recovered ZIP and its companion metadata to free storage. On failure, keep archives and staged data for recovery. Previously retained archives from older builds are not purged automatically.
- Technical reference: [ZIP recovery, folder relocation and validation](../docs/ZIP_RECOVERY_AND_RANGE_ASSEMBLY_20261018.md). Reinstalling into a nonempty deep destination remains deliberately conservative: the installer will not destructively merge directories.

- **Current saved archives:** serial ZIP and 2/4 raw-byte-range `.zip.001`
  archives are both supported. The user chooses Retry / Delete / Cancel; Delete
  needs separate confirmation. See [current saved ZIP guide](../docs/SAVED_ZIP_SEGMENTS_20261025.md).
- **ZIP overwrite policy:** ordinary files may be replaced in place and their
  previously used bytes credited in low-space checks. If an existing file is
  truncated and extraction fails, it may remain incomplete; this is not
  a transactional rollback. See [ZIP overwrite safety](../docs/ZIP_SOBREESCRITURA_SEGURA_20261025.md).
- **Documentation inventory:** [current implementation audit](../docs/AUDITORIA_FUNCIONAL_20261025.md)
  distinguishes working code, future plans, CI results and hardware tests.
