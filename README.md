<p align="center">
  <img src="web/assets/logo/PSVitaAlive_Store_logo_text.png" alt="PS Vita Alive Store" width="520">
</p>

<h1 align="center">PS Vita Alive Store</h1>

<p align="center"><strong>Discover. Play. Preserve.</strong></p>

<p align="center">
  A free, open-source catalog platform for PlayStation Vita and PlayStation TV.<br>
  Built for the community, powered by GitHub.
</p>

<p align="center">
  <a href="https://github.com/VegettoSan/PSVitaAlive/releases/latest/download/PSVitaAlive.vpk"><strong>Download VPK</strong></a> ·
  <a href="https://vegettosan.github.io/PSVitaAlive/">Browse the store</a> ·
  <a href="https://vegettosan.github.io/PSVitaAlive/tools/app-generator/"><strong>Publish your homebrew</strong></a> ·
  <a href="https://discord.gg/byn8FDuDrw">Discord</a>
</p>

<p align="center">
  <a href="https://github.com/VegettoSan/PSVitaAlive/releases/latest">Latest stable release</a> ·
  <a href="https://github.com/VegettoSan/PSVitaAlive/releases">Release history</a> ·
  <a href="LICENSE">MIT software license</a>
</p>

---

## Welcome to PSVitaAlive

PSVitaAlive brings together a native PS Vita client, a public website and open catalog metadata. Discover homebrew, browse developer profiles, download and install supported content, keep applications up to date, and help preserve the PS Vita scene.

The project is free to use and runs on GitHub, GitHub Actions and GitHub Pages, without a dedicated server. Download files may be hosted by their original developers or other external providers.

| For players | For developers | For other projects |
| --- | --- | --- |
| [Install the Vita client](#get-started) | [Create your app JSON](https://vegettosan.github.io/PSVitaAlive/tools/app-generator/) | [Public catalog endpoints](#public-catalog-endpoints) |
| [Browse the website](https://vegettosan.github.io/PSVitaAlive/) | [Submission guide](apps/README.md) | [Catalog licensing and credit](#license-and-ownership) |
| [Get help on Discord](https://discord.gg/byn8FDuDrw) | [Report a catalog issue](https://github.com/VegettoSan/PSVitaAlive/issues) | [Architecture and documentation](#repository-layout) |

## Get started

1. Download the official [PSVitaAlive.vpk](https://github.com/VegettoSan/PSVitaAlive/releases/latest/download/PSVitaAlive.vpk).
2. Transfer it to your homebrew-enabled PS Vita / PSTV and install it with VitaShell.
3. Open PS Vita Alive Store (Title ID: `PSVAS1178`).

Already installed? With automatic updates enabled, the client checks GitHub Releases and can install a newer version using its dedicated updater. You can also install the latest VPK over the existing app. See [release notes for 02.21](docs/releases/02.21.md), the [client README](Client%20PSVitaAlive/README.md) and the [versioning contract](docs/self-update-versioning.md).

## Clients

| Native PS Vita / PSTV client | Public website |
| --- | --- |
| Search and filter multiple catalogs | Browse without installing the client |
| VPK installation, ZIP extraction and supported PKG routes | Homebrew, game details, developer profiles and categories |
| Download manager with FIFO queue, history and explicit recovery | Recent releases and updates, catalog search and typed links |
| Pause/resume supported HTTP transfers and continue browsing during queue sessions | [App JSON generator](https://vegettosan.github.io/PSVitaAlive/tools/app-generator/) and [mascot editor](https://vegettosan.github.io/PSVitaAlive/tools/mascot-generator/) |
| Installed-content detection, storage checks and management | Public catalog data for other tools |
| Themes, UI fonts, touch/controller input and eight interface languages | Static GitHub Pages frontend |

The native download queue, protected installation session, progress details, OLED protection and recovery behavior are described in the [02.21 release notes](docs/releases/02.21.md) and [download manager guide](docs/DOWNLOAD_QUEUE_INTEGRATION_20261126.md). Recovery after restarting is explicit; automatic byte-level continuation across restarts is not guaranteed.

## Catalogs

PSVitaAlive keeps homebrew and commercial metadata separate.

| Catalog | Contents |
| --- | --- |
| **Homebrew** | Community applications, ports, games, emulators, utilities and plugins |
| **PS Vita Games** | PS Vita package metadata, DLC, updates and related links |
| **PSP Games** | PSP game metadata |
| **PS1 Games** | PlayStation game metadata |

The homebrew catalog also provides dedicated author and category indexes. Each application has a stable internal ID and an appropriate Title ID, author references, official category/subcategories, release information and typed links.

Homebrew statuses: **Verified** (verified developer submission/maintenance), **Legacy** (older projects curated from available sources), and **Archive** (preserved or curated records; not a claim of developer verification). A status is not a blanket guarantee of safety or compatibility.

## Contributing data

### Publish or update your homebrew

**Recommended: start with the [App JSON Generator](https://vegettosan.github.io/PSVitaAlive/tools/app-generator/).**

You do not need to write JSON from scratch. The web tool supports creating an app, importing an existing app for editing, finding or creating author profiles, selecting categories, adding media and typed links, checking fields and exporting the required compact V2 JSON.

1. Prepare your official release or authorized download, Title ID, version, description, icon and screenshots if available.
2. Open the generator in **Create** or **Edit** mode. Reuse existing authors and categories; create an author record only when needed.
3. Review the final validation summary and export your JSON files.
4. Fork this repository, place the app JSON in `apps/` and any new author JSON in `authors/`. Keep existing IDs stable.
5. Open a pull request against `main`, explaining what is new or changed and linking the best available official project, announcement or download source. A public repository is recommended but not required. GitHub Actions checks eligible changes; maintainer review and approval are still required.

For every Homebrew submission with an installable `.vpk`, mark exactly one primary VPK link as **Recommended** (`recommended: true`, or `rec: true` in compact V2), with type **Download**. Leave all other links unmarked, including alternate language/build VPKs, mirrors, Game Files, Data Files and plugins. Keep all alternatives available for user selection; the recommended flag identifies the default, not the only download. This is submission guidance, not a new validation requirement. For projects without a VPK, no recommended VPK is required.

For the primary VPK link, select **Download** and name it exactly **VPK** if you want the automatic release synchronizer to recognize it. This is recommended, not a validation requirement; other synchronization safeguards still apply.

**[Read the full submission and JSON guide →](apps/README.md)** · [Homebrew distribution guide](docs/HOMEBREW_DISTRIBUTION_GUIDE.md) · [Generator documentation](web/tools/app-generator/README.md) · [Release synchronization rules](docs/AUTOMATIC_RELEASE_CATALOG_SYNC.md)

> The generator prepares files; it does not publish directly. Do not submit generated public catalogs, unauthorized third-party binaries or assets, or declare developer verification without evidence. Automated Verified PR approval is [not implemented](docs/VERIFIED_PR_AUTOMATION_PROPOSAL_20261127.md).

### Other ways to contribute

Report broken links, incorrect metadata, translation issues or client bugs through [GitHub Issues](https://github.com/VegettoSan/PSVitaAlive/issues) or [Discord](https://discord.gg/byn8FDuDrw). Include the app name/Title ID, client version and relevant steps or logs where appropriate. Client logs are stored in `ux0:data/psvitaalive/logs/`; review them before sharing.

## Public catalog endpoints

These public files can be consumed without the PSVitaAlive UI. The homebrew source records and public outputs use the compact V2 schema; the client and web retain V1/V2 reading compatibility. See the [field dictionary](scripts/catalog_schema_v2.py) and [historical migration plan](docs/CATALOG_SCHEMA_V2_MIGRATION.md).

| Homebrew data | Raw JSON |
| --- | --- |
| Applications | [catalog.json](https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog.json) |
| Authors | [authors.json](https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/authors.json) |
| Categories | [categories.json](https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/categories.json) |

| Independent commercial metadata | Raw JSON |
| --- | --- |
| PS Vita | [catalog_psvita_games.json](https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_psvita_games.json) |
| PSP | [catalog_psp_games.json](https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_psp_games.json) |
| PS1 | [catalog_ps1_games.json](https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog_ps1_games.json) |

A separate Vita license sidecar is part of the existing repository contract; it is not embedded in the Vita game catalog. See the [technical reference](docs/README_REFERENCE_20261130.md#public-catalog-endpoints) for the full historical endpoint inventory and usage limitations. Commercial metadata and sidecars are not covered by the homebrew catalog license.

**Never edit the generated homebrew catalogs manually.** Edit the canonical records (or authorized overrides) and let GitHub Actions validate and generate the outputs.

## Repository layout

```text
apps/ + authors/ + categories/
             |
             v
       GitHub Actions
  normalize / validate / generate
             |
             v
catalog.json + authors.json + categories.json
             |
       +-----+-----+
       v           v
    Website     Vita client
```

External sources are inputs for discovery, enrichment and preservation only; they do not replace the canonical records. The independent game catalogs are maintained separately.

| Location | Purpose |
| --- | --- |
| [apps/](apps/) · [authors/](authors/) · [categories/](categories/) | Canonical homebrew records |
| [scripts/](scripts/) · [.github/workflows/](.github/workflows/) | Validation, generation, import, sync and publication |
| [sources/](sources/) · [catalog_overrides/](catalog_overrides/) | External source configuration and manual enrichment |
| [web/](web/) | Static website and browser tools |
| [Client PSVitaAlive/](Client%20PSVitaAlive/) | Native client and updater |
| [registry/](registry/) | Historical identifiers |
| [docs/](docs/) | Architecture, maintenance, tests and release notes |

[Catalog automation and preservation](docs/AUTOMATIC_CATALOG_PUBLICATION_20261128.md) · [Orbit discovery project](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases) · [Validation workflow](.github/workflows/validate.yml)

## Link types

Links are grouped according to their purpose: **Download**, **Data Files**, **Game Files**, **Plugin**, **PKG**, **DLC**, **Update**, **Patch**, **Mod**, **Mod Pack**, **Mirror** and informational links such as **Repository**, **Official Website**, **Documentation**, **Issues**, **Community** and **Other**.

Use the generator to enter byte sizes, ZIP extraction paths, optional recommendation flags and plugin-specific fields as appropriate. For Homebrew with a VPK, mark only the primary `Download` VPK as recommended; leave other links unmarked. At most one link may be recommended. For VPK naming, Game Files/Data Files, ZIP Store, installed root paths and image URL recommendations, see the [Homebrew distribution guide](docs/HOMEBREW_DISTRIBUTION_GUIDE.md). For the complete type table and optional fields, see the [technical reference](docs/README_REFERENCE_20261130.md#link-types-website-app-json--client) and [application guide](apps/README.md).

## Recommended setup (real PS Vita)

Use a compatible homebrew-enabled console, reliable Wi-Fi, healthy storage and sufficient free space. Full [iTLS-Enso](https://github.com/SKGleba/iTLS-Enso) can help with modern HTTPS compatibility where appropriate for your firmware/setup. Ports may require kubridge, fd_fix or libshacccg; the client detects missing essential plugins.

For long client-managed transfers, keep the store open, avoid forced power-off, and follow the on-screen protection and recovery instructions. Pause/resume availability depends on the active operation. The [device setup reference](docs/README_REFERENCE_20261130.md#recommended-setup-real-ps-vita) includes the original network, plugin and storage guidance.

## Downloads & installations (PS Vita client)

The client has distinct routes for homebrew VPKs, data ZIPs, plugin links and supported commercial package operations. Native HTTP downloads/extraction differ from system-managed BGDL. The selected PSP/PS1 destination and media format affect supported installation routes.

- [Installer documentation](Client%20PSVitaAlive/source/installer/README.md)
- [Download queue and protection](docs/DOWNLOAD_QUEUE_INTEGRATION_20261126.md)
- [Pause/resume and Wi-Fi recovery](docs/DESCARGAS_PAUSA_REANUDACION_Y_CONECTIVIDAD.md)
- [Storage preflight](docs/PREDOWNLOAD_SPACE_RESERVATION_20261122.md)
- [Saved ZIP recovery](docs/SAVED_ZIP_SEGMENTS_20261025.md)

## Data sources & credits

PSVitaAlive curates metadata from original developers, community contributions and public upstream sources, including historical VitaDB-era data, VitaHomebrewDB and other configured sources. Orbit assists discovery and release monitoring. The project adds normalization, validation, deduplication, categorization, review and ongoing preservation; original developers and upstream projects retain credit for their own work.

The automatic VitaDB feed is no longer part of the default pipeline; historical links and enrichment may remain during migration. Commercial metadata may reference NoPayStation-related sources and is governed separately. See [source configuration](sources/README.md) and the [catalog license](CATALOG_LICENSE.md).

## License and ownership

| Material | Terms |
| --- | --- |
| Client, updater, scripts and web software | [MIT](LICENSE) |
| Historical homebrew catalog material through [commit 78b7399](https://github.com/VegettoSan/PSVitaAlive/tree/78b739951e3f4f8b035519de02302f8a82ec370c) | [CC0 1.0](CATALOG_LICENSE_CC0_LEGACY.md); no retroactive attribution requirement |
| New original homebrew catalog contributions after the transition, where rights can be granted | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/); attribution when applicable |
| Third-party works, binaries, media, commercial metadata and license sidecars | Their respective rights and terms; not automatically covered by the above |

If you reuse new original catalog material under CC BY 4.0, credit PSVitaAlive and contributors, link the source and license, and indicate modifications. Example:

> Homebrew catalog curation and original metadata: [PS Vita Alive Store (PSVitaAlive)](https://github.com/VegettoSan/PSVitaAlive) and contributors — [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).

A generated JSON may contain a mixture of CC0 material, CC BY 4.0 contributions, bare facts and third-party material. Listing a work does not grant permission to redistribute it; PSVitaAlive does not own referenced apps, VPKs, images, game files, plugins or other third-party content. Attribution does not imply endorsement. See the complete [licensing and attribution policy](CATALOG_LICENSE.md).

## Documentation

| Topic | Guide |
| --- | --- |
| Submit and maintain homebrew records | [apps/README.md](apps/README.md) |
| JSON generator | [Tool documentation](web/tools/app-generator/README.md) |
| Client, build and updater | [Client README](Client%20PSVitaAlive/README.md) |
| Website | [Web README](web/README.md) |
| Technical architecture and historical implementation details | [Documentation index](docs/README.md) · [Previous full README (preserved)](docs/README_REFERENCE_20261130.md) |
| Released features and fixes | [Release history](https://github.com/VegettoSan/PSVitaAlive/releases) |

---

<p align="center">
  <strong>Keep the Vita alive.</strong><br>
  Thank you to the developers, contributors, testers and everyone who supports the PS Vita community.<br>
  <a href="https://vegettosan.github.io/PSVitaAlive/">Website</a> ·
  <a href="https://discord.gg/byn8FDuDrw">Discord</a> ·
  <a href="https://github.com/VegettoSan/PSVitaAlive">GitHub</a>
</p>
