# `apps/` — Canonical homebrew application records

> **Catalog Schema V2:** Compact V2 keys are in use on main for canonical sources and generated homebrew catalogs. Logical names in this guide describe V1 meanings. The [complete field dictionary](../scripts/catalog_schema_v2.py) is authoritative; never change the actual IDs, URLs, names or other values merely to convert a schema.

## Start here — submit or update your homebrew

**Use the [App JSON Generator](https://vegettosan.github.io/PSVitaAlive/tools/app-generator/) first.** It is the recommended method and exports compact V2 files without requiring you to write JSON manually.

1. Prepare an official or authorized VPK download, its Title ID, version, file size, description, author information and available media.
2. Select **Create** for a new application, or **Edit** and import the existing JSON to update one. Keep existing internal IDs and Title IDs stable; discuss identity changes with maintainers.
3. Reuse existing author profiles and select official categories/subcategories. If a new author is needed, review and export its JSON as well. Multiple authors are supported.
4. Add the primary **Download** link (name **VPK** for eligible automated updates), an optional project/source link where available, and any additional authorized files or references. A public repository is recommended but never mandatory; link the best available official project or download page when no repository exists. Add extraction paths only for applicable types.
5. Review the generator's final checks and export the files. Fork PSVitaAlive, put app files in `apps/` and new author files in `authors/`.
6. Open a PR against `main` with the official project/release link and a summary of the changes. Address validation feedback and wait for maintainer review; a local export is not approval. Do not edit generated catalogs or unrelated records.

Only submit metadata/media you have rights or permission to contribute. Do not represent another developer's work as your own or assume that a PR or a status label alone proves Verified identity. Automatic Verified approval remains a proposal.

For detailed VPK, Game Files, Data Files, ZIP, installed-root and image-hosting instructions, read the [Homebrew Distribution Guide](../docs/HOMEBREW_DISTRIBUTION_GUIDE.md). For advanced fields and examples, continue below, or read the [generator manual](../web/tools/app-generator/README.md), [release sync policy](../docs/AUTOMATIC_RELEASE_CATALOG_SYNC.md) and [validation workflow](../.github/workflows/validate.yml).

### Compact V2 example

The generator supplies the full record; this is only an illustrative field subset (not a complete submission):

```json
{
  "id": "example-homebrew",
  "tid": "EXAM00001",
  "n": "Example Homebrew",
  "aids": ["example-author"],
  "cid": "games",
  "v": "1.0",
  "l": [
    {
      "t": "Download",
      "n": "VPK",
      "u": "https://example.org/app.vpk",
      "rec": true
    }
  ]
}
```

Use real existing author/category IDs and actual authorized download URLs. See the [schema mapping](../scripts/catalog_schema_v2.py) for the remaining fields.

One JSON file per homebrew application. This is the editable layer before `catalog.json` is generated.

## Pipeline

```text
apps/*.json
    ↓
external merge + normalization + overrides
    ↓
validation
    ↓
catalog.json
```

Do **not** edit `catalog.json` by hand.

## Core fields

| Field | Notes |
|-------|--------|
| `id` | Internal store ID (stable slug) |
| `title_id` | Vita Title ID when applicable |
| `name`, `description`, `long_description` | Display text |
| `author_ids` | List of author profile IDs |
| `category_id`, `subcategory_ids` | Must match `categories/` |
| `version`, `version_date` | Release info |
| `icon`, `screenshots` | Prefer absolute public URLs |
| `links` | Array of typed links |
| `status` | e.g. `Verified`, `Legacy`, `Archive` |

Optional: `changelog`, `requirements`, `size`, `data_size`, `data_url`, hashes, scores, etc. Consumers must tolerate missing optional fields.

### Pre-release updates (automatic grace period and opt-in)

Stable GitHub releases are preferred by default. A newer pre-release becomes
eligible automatically if it was published **more than seven full days after**
the latest stable release, or if GitHub's API confirms that no stable release
exists. When the first page contains only pre-releases, the monitor checks
`/releases/latest` to avoid overlooking an older stable release.
Unverified absence, invalid dates, ambiguous tags and downgrades require review.

For projects intentionally distributing beta/RC builds immediately, set
`"allow_prereleases": true` in readable V1 or `"apr": true` in compact V2.
The generator's checkbox is an **early-access override** for that individual
Homebrew; it does not bypass version or source checks. GitLab and GitHub-folder
sources remain conservative unless opted in.

Recognized suffixes: `dev`, `test`, `alpha`, `beta`, `pre`, `preview`,
`rc`. The stable `1.2` ranks above `1.2-rc1` and `1.2-beta2`.
A trusted and unique `Download` link named `VPK` is still mandatory for
automatic release synchronization. Backups at the same or newer version are
never overwritten.

## Links

```json
"links": [
  {
    "type": "Download",
    "name": "VPK",
    "url": "https://example.org/app.vpk",
    "recommended": true
  },
  {
    "type": "Repository",
    "name": "Source",
    "url": "https://github.com/example/project"
  }
]
```

**Recommended for automatic VPK updates:** give the main installable `.vpk` link `type: "Download"` and the exact `name: "VPK"` (in compact V2: `t: "Download"`, `n: "VPK"`). The GitHub/GitLab release synchronizer currently identifies only this exact name. Do not put the app title or version in that link name (for example, avoid `My App v1.0 VPK`). This is a recommendation, not a catalog validation requirement: links for alternate builds, data, plugins and mirrors retain their own descriptive names. Other safety requirements for automatic updates still apply; see [release synchronization policy](../docs/AUTOMATIC_RELEASE_CATALOG_SYNC.md).

Common types: `Download`, `Mirror`, `Repository`, `Official Website`, `Documentation`, `Issues`, `Community`.  
Commercial catalogs additionally use `DLC`, `Update`, and `Mod` (see the [root README](../README.md#link-types)).

**Recommended link policy for developer submissions:** if your Homebrew offers an installable `.vpk`, mark exactly one primary `Download` VPK with `recommended: true` (compact V2: `rec: true`). If several VPKs are available (languages, builds or variants), choose the developer's intended default and retain the other VPKs as separate `Download` links with descriptive names. Leave the flag absent or `false` on every other link, including Game Files, Data Files, mirrors, plugins and reference links. The flag identifies the default; it does not remove alternatives or replace user selection in Install All. This is submission guidance, not a new schema requirement; projects without a VPK do not need a recommended VPK.

Example (compact V2, illustrative URLs):

```json
{
  "l": [
    { "t": "Download", "n": "VPK", "u": "https://example.org/app-en.vpk", "rec": true },
    { "t": "Download", "n": "Spanish VPK", "u": "https://example.org/app-es.vpk" },
    { "t": "Game Files", "n": "Game Files", "u": "https://example.org/data.zip", "xp": "ux0:data/" }
  ]
}
```

This example illustrates link selection only; it is not a complete app record. The existing limit remains at most one recommended link per app.

### File distribution requirements and recommendations

Follow the [Homebrew Distribution Guide](../docs/HOMEBREW_DISTRIBUTION_GUIDE.md) when preparing installable files. In particular, use the exact primary VPK link name `VPK` for supported automatic release synchronization; classify required port data as `Game Files` and complementary resources such as shaders as `Data Files`; prefer ZIP Store (no compression); and declare only the top-level external installed root in `installed_paths`. Do not declare `installed_paths` for Game Files installed under `ux0:app/`.

A `Repository` link is recommended, not required. If no public repository exists, provide the best available official project page, original announcement or primary download page using the appropriate link type.

### VitaDB link migration

The automatic **VitaDB** catalog feed is no longer used. This does **not** mean that all existing VitaDB URLs in `apps/` have already been removed.

Existing application links may continue to be reviewed and removed or replaced **progressively**, app by app. This cleanup is separate from disabling the automatic feed and should not be done by rewriting generated catalogs.

New automated external acquisition must follow the currently configured sources described in [`../sources/README.md`](../sources/README.md). Existing VitaDB-derived metadata or links may remain temporarily for compatibility, historical reference, preservation and ongoing migration.

## Authors

Use individual IDs:

```json
"author_ids": ["author-a", "author-b"]
```

## Media

Use absolute HTTP(S) URLs for external icons/screenshots. Relative paths only if the file is published inside this repository’s public tree. Use direct image-file URLs, not HTML gallery or item pages. Prefer GitHub RAW URLs (`raw.githubusercontent.com`) or direct Archive.org file URLs; other hosts may not be supported consistently by the PSVitaAlive client and website. See the [Homebrew Distribution Guide](../docs/HOMEBREW_DISTRIBUTION_GUIDE.md) for examples and checks.

## License

Historical homebrew catalog material remains under CC0 1.0, without retroactive attribution. New original contributions after the licensing transition are CC BY 4.0 only where PSVitaAlive or contributors hold licensable rights; credit is required when that license applies. Third-party content retains its own terms. See [CATALOG_LICENSE.md](../CATALOG_LICENSE.md) for the full policy and transition boundary.

## Link `type` values (homebrew)

| type | Use for |
|------|---------|
| `Download` | Primary installable (usually `.vpk`) |
| `Data Files` | Extra data ZIP → often `extract_path`: `ux0:data/` |
| `Game Files` | Large game data ZIP |
| `Mod` / `Mod Pack` / `Patch` | Mods / patches (ZIP + optional `extract_path`) |
| `PKG` / `DLC` / `Update` | Package-style content when applicable |
| `Mirror` | Alternate file URL |
| `Repository` / `Official Website` / `Documentation` / `Issues` / `Community` / `Other` | Info only |

### Optional per-link fields

- `size` — integer **bytes**
- `extract_path` — auto extract destination for ZIP types (omit to let the client ask)
- `recommended` (`rec` in compact V2) — at most one `true` per app; for submissions with a VPK, use it on the primary `Download` VPK only

Draft records with the [live App JSON Generator](https://vegettosan.github.io/PSVitaAlive/tools/app-generator/) (Create mode auto-fills Internal ID from Name).
