# `source/installer/` — Install pipeline

> **Download queue (source integration, 2026-11-26):** [Gestor de descargas: arquitectura, pruebas y mantenimiento](../../../docs/DOWNLOAD_QUEUE_INTEGRATION_20261126.md). The in-client manager permits catalog browsing while the protected session executes grouped FIFO tasks; the active task and pending tasks precede terminal history. Legacy single-job overlay descriptions below do not override the queue's session-wide protection, token checks or explicit recovery. This source integration does not publish a new release.

Install and LiveArea-related operations for the native client.

## Status (real hardware)

**Verified on PS Vita:** licensed commercial **PKG** installs for **Vita Games**, **PSP**, and **PS1** catalogs work via the system download manager (**BGDL**), when a matching license (zRIF / synthetic RIF) can be resolved. Progress appears in LiveArea notifications; the client queues the job and shows a clear “Queued” result with the **app name** (not the CDN hash filename).

Homebrew **VPK** promote and **ZIP** extract remain separate paths and are unchanged by the PKG/BGDL pipeline.

## Responsibilities

- Queue and drive download → detect format → install
- **Homebrew VPK**: extract + promoter (async `PromotePkg` + poll), shallow path `ux0:data/psva_vpk`
- **ZIP data**: extract to user-chosen path (quick paths include `ux0:data/`, `ux0:app/`, `ux0:repatch/`, PSP/PS1 folders)
- **Licensed commercial PKG** (Vita / PSP / PS1): system **BGDL** + RIF, separate from homebrew promote
- Plugin detection (AutoPlugin2-style `tai/config.txt` parse; prefer **ur0** then ux0)
- Settings persistence for install method / PSP path preferences / **color theme**
- Optional LiveArea refresh helpers for edge cases where promote succeeds but the bubble is not visible
- **Keep-awake + shell locks** while in-app jobs run (see below)

## Main components

| File | Role |
|------|------|
| `install_controller.cpp` | Public API used by UI; prefers BGDL for any `.pkg` when available; owns keep-awake thread and shell locks |
| `install_dispatcher.cpp` | Format routing (VPK / ZIP / PKG direct — direct retail PKG is not used when license is required) |
| `homebrew_installer.cpp` | VPK promote path |
| `pkg_bgdl_installer.cpp` | BGDL package + license enqueue |
| `license_helper.cpp` | zRIF decode / RIF write / **disk index lookup** |
| `plugin_detector.cpp` | Scan `ur0:tai` / `ux0:tai` for NoNpDrm, NoPspEmuDrm, … |
| `bgdl_client.cpp` | ShellSvc IPMI download class (PKGj-aligned) |
| `vita_installer.cpp` / `psp_installer.cpp` | Platform-specific helpers |
| `fake_package_builder.cpp` | head.bin / package scaffolding |
| `refresh_manager.cpp` | LiveArea refresh helpers |
| `app_settings.cpp` | Client settings (including feature toggles and color theme) |

## Commercial PKG flow (BGDL)

```text
User taps Download on a PKG link
        │
        ▼
InstallController (method Auto / BGDL / Direct)
        │  probes BgdlClient (taiHEN + SceShellSvc exports; needs UNSAFE eboot)
        ▼
PkgBgdlInstaller
        │  resolve license (see below)
        │  write RIF → ux0:bgdl/temp.dat
        ▼
BGDL system queue → LiveArea notifications
```

### License resolution order (typical)

1. Explicit zRIF on the link (rare)
2. **`content_id`** → line in `catalog_psvita_games.zrifidx` (`content_id<TAB>zrif` per line)
3. **Fallback:** Title ID derived from URL / path (e.g. `PCSB00040` from `…/PCSB00040_00/…`) → first index key containing `-TITLEID_`
4. **PSP/PS1:** synthetic RIF from content ID when applicable (PKGj-style), not the Vita zRIF dictionary

**Prefer `content_id` on every PKG / DLC / Update link.** Each region and each product (base, DLC, update) has its own content ID and therefore its own license. Title-ID fallback is only a safety net when a link omits `content_id`; if several products share a Title ID, the first index hit may not be the intended package.

Example index line:

```text
EP0001-PCSB00040_00-ASPHALTINJECTION	KO5ifR1dQ+e7BsBMdQI7Amx/cICHo0+Ip5+Xq3OIp78f…
```

- Link with `content_id=EP0001-PCSB00040_00-ASPHALTINJECTION` → exact zRIF  
- Link without `content_id` but URL contains `PCSB00040` → title-id fallback may still find it  

### UI behaviour

- Immediate status: **Preparing license and system download…**
- On success: **Queued: &lt;app name&gt; — open LiveArea notifications…**
- BGDL notification title uses the **catalog app name**, not the CDN hash filename
- **No silent direct promote** of a raw retail `.pkg` without license (that path fails with `0x80010014` and only wastes a large download)

### BGDL task types

`PkgBgdlInstaller::typeFromLinkType` maps catalog `link.type` roughly to:

| Link type (examples) | BGDL type |
|----------------------|-----------|
| Download / game | Game |
| DLC / addcont | AddCont |
| Update / patch | Game |
| PSP / PS1 related | Psp |

## PSP / PS1 PKG → Adrenaline (pkg2zip)

When **Settings → PSP / PS1 target = Adrenaline** and the payload is an official **PSP or PS1** `.pkg`, the client does **not** use BGDL.

### Flow

1. `InstallController` detects PSP/PS1 via catalog `linkType` / `content_id` / filename (`looksLikePspPs1Pkg`) and skips BGDL.
2. HTTP download completes to a local `.pkg`.
3. `InstallDispatcher::installFile`:
   - Calls `psp_pkg_probe_is_psp_psx(path)` (reads PKG meta `content_type` without full decrypt).
   - **Return 1** (PSX=6, PSP=7/0xE/0xF/0x10) → `psp_pkg_unpack_to_pspemu(...)`.
   - **Return 0** (Vita or other) → fall through to **VitaInstaller / promoter / LiveArea** path.
4. Unpack implementation: `third_party/pkg2zip/` + `psp_pkg_unpack.c` / `pkg2zip_sys_vita.c` (sceIo, setjmp error path).

### Media format (`psp_media_format`)

| Setting | `as_iso` | PSP output | PS1 output |
|---------|----------|------------|------------|
| Folder (default) | 0 | `pspemu/PSP/GAME/<ID>/EBOOT.PBP` | `pspemu/PSP/GAME/<ID>/EBOOT.PBP` |
| ISO | 1 | `pspemu/ISO/<title> [<ID>].iso` via `unpack_psp_eboot` | GAME folder (unchanged) |

For PSP Folder mode, the installer copies the package's safe `USRDIR/CONTENT/`
files to the title folder on the selected mount, preserving their relative paths.
It checks that a base game contains an EBOOT with a valid PBP header and offsets;
DLC may have no EBOOT. Payload and output errors fail the job rather than
reporting an empty folder as installed. ISO, PS1, and LiveArea keep their routes.
A structurally valid EBOOT is not a launch guarantee: Adrenaline must have the
appropriate VSH/license support for that title. See the
[PKGj EBOOT/80010087 FAQ](https://github.com/blastrock/pkgj#qa). The installer
does not change VSH configuration or license requirements.

API:

```c
int psp_pkg_probe_is_psp_psx(const char* pkg_path);
int psp_pkg_unpack_to_pspemu(const char* pkg_path, const char* partition,
                             int as_iso, int allow_dlc, char* out_path, unsigned out_path_sz);
const char* pkg2zip_last_error(void);
```

### Hard rules

- **Never** run Adrenaline unpack for Vita Game PKGs (probe must be 0 → LiveArea path).
- **Never** treat Vita **VPK** as PSP media (VPK → HomebrewInstaller only).
- LiveArea target for PSP/PS1 keeps the existing BGDL + RIF behaviour.

### Settings keys (`config.json`)

| Key | Values | Default |
|-----|--------|---------|
| `psp_target` | `adrenaline` \| `livearea` | `adrenaline` |
| `psp_media_format` | `folder` \| `iso` | `folder` |
| `psp_storage` | `ux0:` \| `uma0:` | `ux0:` |

### Logs

Useful lines in `install.log` / `session.log`:

```text
[Installer] PSP/PS1 PKG + Adrenaline target — skipping BGDL/LiveArea
[InstallDispatcher] PKG probe is_psp_psx=0|1
[InstallDispatcher] Vita (or non-PSP) PKG — ignoring Adrenaline target
[InstallDispatcher] Adrenaline PKG unpack OK path=...
```

### PSP/PS1 destination reporting (02.17)

`PspInstaller` supplies the target ISO/CSO/PBP file path with the initial **Preparing** progress report, rather than allocating/copying the string every 64 KiB. `InstallDispatcher` forwards `installPath` and, for PKG unpacking, provides the `pspemu` destination folder. `InstallController` passes it to the UI. The completion panel shows the actual final path; success messages for `:pspemu` destinations are **not** generic ZIP extraction messages.

The game installation index is refreshed after a successful PSP/PS1 job when the result closes, not per frame. Both `ux0:` and mounted `uma0:` are supported targets. [Technical record](../../../docs/RELEASE_02_17_TECHNICAL_20261028.md).

## Homebrew VPK notes

- Prefer the same shallow promote directory used by successful device tests (`ux0:data/psva_vpk`)
- Clean residual job/pkg directories after success or failure when possible
- Success and bubble visibility can diverge; fallback copy + optional refresh paths exist for recovery

## Keep-awake & shell locks (process-bound jobs)

`InstallController` owns the lifecycle of in-app download/extract jobs. Commercial **BGDL** PKG enqueue is different (system download manager); the locks below primarily protect **HTTP + ZIP/VPK** work inside the client.

### Keep-awake thread

- Thread name: `PSVitaAliveKeepAwake`
- Started in `init()`, stopped in `shutdown()`
- Every ~5s while `busy()`:
  - `sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND)`
  - `sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_OLED_OFF)`
  - `sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_OLED_DIMMING)`

Rationale: auto-suspend invalidates network/file progress; screen-off confuses users and still risks idle policies depending on firmware settings.

### Shell util locks

Requires `#include <psp2/shellutil.h>` and `SceShellSvc_stub` (already linked for BGDL).

```text
init → sceShellUtilInitEvents(0)
setState(Downloading|Installing) → lock PS_BTN + POWEROFF_MENU
setState(Completed|Failed|Cancelled|Idle) → unlock both
shutdown → unlock (idempotent)
```

`shellLocked_` / `shellUtilReady_` avoid double-lock and no-op when init failed.

### ZIP completeness pre-check

Before `zip_open`, archives may be rejected if the on-disk image has no EOCD / ZIP64 end marker near EOF (`zipLooksCompleteOnDisk`). Typical user-visible failure after a killed transfer:

```text
zip_open failed err=35
no EOCD/ZIP64 marker near end (download may be incomplete)
```

Mitigation is prevention (locks + keep-awake + screen on) plus early fail + cancel cleanup of partial job files.

### Color theme settings

`app_settings` persists `color_theme` (enum). Themes are applied at runtime to accent/surface colors used by neon frames and UI chrome. Changing theme does not affect install correctness.

## Logs

```text
ux0:data/psvitaalive/logs/session.log
ux0:data/psvitaalive/logs/install.log
```

Useful tags: `[BGDL]`, `[PkgBgdl]`, `[LicenseHelper]`, `[Installer]`.

## Security

Must not:

- Bypass DRM beyond supplying NPS-style license data the pipeline already expects
- Extract ZIP entries with path traversal (`..`, absolute paths)
- Load entire huge packages into RAM when streaming is possible

## Related

- `source/catalog/README.md` — multi-catalog cache + zRIF sidecar
- Root `catalog_psvita_games.zrifidx` — license index on GitHub
- Root [README — Downloads & installations](../../../README.md#downloads--installations-ps-vita-client) — user-facing rationale
- PKGj / FAPS bgdl research lineage for ShellSvc IPMI constants (implementation is original to this client)


## PSP / PS1 target (`AppSettings::pspTarget`)

`InstallController` applies `settings_.pspTarget` on each install:

| Target | Vita VPK | PSP/PS1 PKG | ISO/CSO/PBP |
|--------|----------|-------------|-------------|
| **LiveArea** | Promote (unchanged) | BGDL → LiveArea bubble | Selected `ux0:pspemu` or `uma0:pspemu` |
| **Adrenaline** | Promote (unchanged — VPK is Vita-only) | **No BGDL**; pkg2zip-based unpack to configured `psp_storage` (ISO for PSP, EBOOT for PSX) | Selected `ux0:pspemu` or `uma0:pspemu` |

Do **not** route Vita VPK through Adrenaline-only logic.


## Plugin install (`type: Plugin`)

Handled inside `InstallController` worker (not VPK promote, not BGDL):

1. Download URL to a temp path under the download manager.
2. Ensure `extract_path` exists (`StorageManager::createDirectories`).
3. Copy binary to `extract_path` + basename (from `line` or URL).
4. `TaiConfigEditor::appendLineToSection(section, line)`:
   - Resolves config from `ur0:tai/config.txt` (or `ur0:/tai/config.txt`); `ux0:tai/config.txt` is intentionally ignored by the current implementation.
   - `section == none` / empty → skip config (success).
   - Exact line already present → no-op success.
   - Section missing → create header at EOF, then append line.
5. Set `needsReboot`; UI shows reboot modal (no auto-dismiss).

Files:

| File | Role |
|------|------|
| `tai_config_editor.cpp` | Append-only config.txt editor; `configContainsLine` for detection |
| `plugin_detector.cpp` | Startup scan for NoNpDrm / NoPspEmuDrm |
| `install_controller.cpp` | Plugin branch + sequential jobs from UI |

For the `Installed` UI rules (binario + active config line, except file-only links), deferred badge snapshot, limits and real-device validation, see [plugin detection fix (2026-10-23)](../../../docs/PLUGIN_DETECTION_CONFIG_20261023.md).

## PSP/PS1 Adrenaline (`psp_pkg_unpack`)

`InstallDispatcher` probes PKG content type. PSP/PSX + Adrenaline target → `psp_pkg_unpack_to_pspemu` (AES, EBOOT/ISO). Worker stack is enlarged for unpack buffers. CRC helpers in third_party are renamed to avoid clashing with libz.

## PSM Runtime driver (optional build artifact)

`psm_runtime_driver/` builds a kernel helper `.skprx` packed into the VPK. CMake stages the ELF under a **space-free** path (`~/.cache/psvitaalive_build/...`) because `vita-elf-create` breaks when the tree lives under `Client PSVitaAlive` (space in path).


## App settings (`config.json`)

Path: `ux0:data/psvitaalive/config.json` (see `app_settings.cpp`).

Relevant keys for UI personalisation:

| Key | Values | Notes |
|-----|--------|-------|
| `color_theme` | theme id string | Many palettes; first-run picker sets `theme_setup_done` |
| `ui_font_style` | `default`, `serif`, `sans`, `serif_bold`, `sans_bold` | System PGF faces |
| `language_mode` | `system`, `manual` | |
| `language` | `en`, `es` | Used when mode is manual |
| `psp_target` | `adrenaline`, `livearea` | PSP/PS1 PKG routing |
| `psp_media_format` | `folder`, `iso` | Adrenaline layout only |
| `psp_storage` | `ux0:`, `uma0:` | Adrenaline install partition only; UMA must be mounted |

Installer behaviour is driven by install method, PSP target/media, and catalog link types — not by theme/font.


## RePatch vs FdFix

`PluginDetector` reports both `repatch` (any of `repatch.skprx` / `repatch_4.skprx` / `repatch_ex.skprx` listed in config **and** file present) and `fdFix`.

The essential-plugins prompt and Settings SYSTEM treat **RePatch as satisfying the FdFix requirement**: if RePatch is active, **fd_fix is not proposed for install** (avoids the known RePatch + FdFix conflict). kubridge and libshacccg are unchanged.


## Custom ZIP destination input (embedded keyboard)

The destination picker in `source/main.cpp` still offers its quick paths (`ux0:data/`, `ux0:app/`, `ux0:repatch/`, `ux0:pspemu/ISO/`, `ux0:pspemu/PSP/GAME/`). Choosing **custom path** now calls `FullCatalogScreen::promptTextBlocking(...)`, which uses the same themed `SearchKeyboard` as catalog search — **not** the Sony native IME. The QWERTY character layout includes `123` and `MORE` for `:`, `/`, `_` and other path characters; selected client language only changes the surrounding UI labels.

Press OK/Start to return the entered string or CANCEL/Circle to abort without changing the installation target. Existing path normalization and safety validation remain in `main.cpp` and the installer. This UI change **does not** alter ZIP extraction, destination permissions, saved recovery archives or the installer worker.

The rationale, hardware crash history, controls and regression scenarios are recorded in [the keyboard architecture decision](../../../docs/KEYBOARD_NATIVE_IME_REPLACEMENT_20261020.md).

## ZIP extraction manual recovery

For data ZIPs, a successful network download and a failed extraction are treated as separate outcomes. If the outer payload is detected as `FileFormat::Zip`, an explicit `zipDestination` exists, and extraction later fails, `InstallController` preserves the completed ZIP instead of immediately reclaiming it.

Preferred recovery path:

```text
ux0:data/psvitaalive/manual/<title_id-or-app_id>/<archive>.zip
```

The move stays on `ux0:` and therefore uses `StorageManager::rename`
rather than duplicating a potentially multi-GB archive. The failed-install UI
exposes Keep/Delete/Report; the **Saved ZIP Files** detail menu now also
supports complete `.zip` archives and 2/4/6 ordered raw-byte-range
`.zip.001`...`.zip.006` archives, with a separate **Retry extraction /
Delete / Cancel** menu and explicit delete confirmation. Offline retry does
not concatenate the archive in RAM. Direct VPK, ZIP-as-VPK, PKG, plugin,
cancelled and incomplete-download paths retain their own cleanup semantics.
See [saved ZIP range recovery](../../../docs/SAVED_ZIP_SEGMENTS_20261025.md).


## ZIP subdirectory-depth mitigation and recovery cleanup (October 2026)

`ZipExtractor` scans archive entries and stages complete affected deep branches to a unique short directory on the **same ux0:/uma0: partition**. Once all entries are extracted it renames each finished subtree into the original directory. Neither the ZIP's file names nor the port's expected paths are changed. The PS Vita test with Simpsons Hit & Run confirmed 3,877 entries and 56 files in the moved `_stubs` branch, and the game started.

`InstallController::savedZips(appId, titleId)` returns validated matching recovery ZIPs, using matching App ID / Title ID metadata, original extraction target, and bounded directory scanning. `requestSavedZipExtraction(appId, titleId, archivePath)` revalidates the selected ZIP path and starts a worker. This prevents cross-app extraction and supports several ZIPs per app.

On success **including successful deep-folder moves**, the installer deletes the selected saved archive and its `.info.txt` sidecar; normal completed ZIP jobs are cleaned too. On error the archive and any staging work are retained. Nonempty destination branches are not overwritten or recursively merged; report the limitation rather than deleting other data. Delete failures are logged and surfaced without claiming disk space was freed. This behavior does not retroactively clean ZIPs retained by previous builds.

Full procedure and diagnostics: [ZIP recovery technical record](../../../docs/ZIP_RECOVERY_AND_RANGE_ASSEMBLY_20261018.md).

## Install All space policy (current)

The wizard adds only selected VPK, Game Files, Data Files and approved plugins
to its queue. It preflights the combined known-size budget and type-specific minimum reserves for unknown links; the HTTP response's final
200/206 headers provide the total, if present, before data is written. The
established VPK staging multiplier, ZIP space policies and the extractor's
uncompressed-growth check still apply. This does **not** guarantee the
uncompressed size from the remote ZIP Content-Length.

See [current detailed space guide](../../../docs/PREDOWNLOAD_SPACE_RESERVATION_20261122.md), [capacity warning metadata and UI](../../../docs/SPACE_WARNING_UX_20261201.md)
and [safe ZIP overwrite](../../../docs/ZIP_SOBREESCRITURA_SEGURA_20261025.md).


## ZIP protegido antes de extraer (2026-10-27)

Los ZIP de datos completos, incluso 2/4/6 rangos, se guardan usando
`persistPendingZipRecovery()` **antes** del extractor. La extracción correcta
elimina ZIP, partes y sidecar; error, cancelación o corte de energía conservan
el archivo para un nuevo intento offline. Un journal en `.psva_keep_zip`
protege los renombrados interrumpidos por apagados bruscos. Véase
`docs/ZIP_RECOVERY_POWER_LOSS_20261027.md`.
