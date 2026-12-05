# `web/` — Static website

Browser frontend for PS Vita Alive Store (GitHub Pages).

## Pages

| File | Purpose |
|------|---------|
| `index.html` | Homebrew catalog home |
| `app.html` | Homebrew app detail |
| `game.html` | Commercial game detail (Vita / multi-catalog) |
| `author.html` / `authors.html` | Author profiles |
| `category.html` | Category browsing |

## Scripts

- `js/catalog-loader.js` / `catalog-switcher.js` — load homebrew vs commercial catalogs  
- `js/app-page.js` — homebrew detail links  
- `js/game-page.js` — **game detail**: splits links into **Downloads**, **DLC**, **Updates**, **Mods**, **Other Links**  
- `js/search.js`, `filters.js`, `components.js` — UX helpers  

## Game link sections

`game-page.js` routes by `link.type` (case-insensitive):

| Type | Section |
|------|---------|
| `Download` / `PKG` | Downloads |
| `Data Files` | Data Files |
| `Game Files` | Game Files |
| `DLC` | DLC |
| `Update` / `Patch` | Updates |
| `Mod` / `Mod Pack` | Mods (hidden until at least one exists) |
| Everything else | Other Links |

Update cards can show `version` and `required_fw` when present in JSON.

## Assets

Logos and backgrounds under `web/assets/`. Styling under `web/css/` (`game.css`, `main.css`, …).

## Tooling

- `web/tools/app-generator/` — helper UI to draft app JSON for contributors.
- `web/tools/mascot-generator/` — browser-only mascot package editor: PNG animation import, PS Vita preview, manifest validation and ready ZIP export.

Both tools are static and compatible with GitHub Pages; they do not require a backend.

## News

Repo-root [`news.txt`](../news.txt) drives the in-client News modal (id / title / body). Bump the `id` when publishing a new announcement so users see it once.

## Discord community

The footer on all six public pages links to the [official PSVitaAlive Discord server](https://discord.gg/byn8FDuDrw). It uses Discord purple independently of the site's color theme. See [`docs/DISCORD_COMMUNITY_QR_20261027.md`](../docs/DISCORD_COMMUNITY_QR_20261027.md).

## Community and Accounts release gate

The default static configuration keeps **Community** and **Account** hidden. The
release switch `communityReleaseEnabled: true` is for an explicitly approved
launch only; an RC build or page preview is not launch approval. In release
mode the six main pages link to
`https://accounts.vegettosandev.com/account/`. An app detail may
also pass its single validated `title_id`; Accounts reconstructs the return
link on the official store and does not accept an arbitrary return URL. No
password, passkey, session, pairing code, or other query parameter is forwarded.

The release app page reads comments, replies and ratings anonymously from
`https://accounts.vegettosandev.com/v1/accounts/` on the same data service as
Accounts. It does not fetch the beta, display test fixtures or initiate writes
from the store origin. **Comment or rate** opens the same-origin Accounts
portal and passes only the selected app's canonical `app_id` and optional
`title_id` as navigation state.
The existing isolated preview is selected by `communityPreviewSameOrigin` only
and keeps its own Accounts destination and visible test labels. Never set both
flags at once; both entries stay closed if the modes conflict.

## App generator

[`tools/app-generator/`](tools/app-generator/) — form UI for contributors: auto Internal ID, size units, link types including **Plugin** (`section` / `line` / `extract_path`), `extract_path` for ZIP-oriented types.

## Mascot generator

[`tools/mascot-generator/`](tools/mascot-generator/) — create/edit the planned protection-mode `mascot.json` format, import PNG frames or an existing mascot ZIP, simulate Idle/Run movement on a 960 × 544 canvas, validate 100 × 100 frames, and export `<id>/mascot.json` + PNG assets as a ready ZIP. See the tool's own README for the schema and compatibility rules.

## Catalog freshness

The public site reads the generated `catalog.json`, `authors.json`, and
`categories.json` from the repository's GitHub RAW endpoint. The single
`fetchFreshVitaHubCatalog` helper in `js/data.js` adds a unique request
parameter and requests `cache: "no-store"` for these files (and the three
public game catalogs). The home page's `js/catalog-loader.js` uses the same
helper. This avoids reusing old browser/CDN cache entries after a catalog
publication, including on author/app/category detail pages. No generated JSON
or console client behavior changes.

An already-open page keeps its loaded catalog until the user reloads it; this
policy does not cause background downloads, nor can it guarantee zero latency
from GitHub's upstream. To test locally, run:

```bash
node web/tests/catalog-freshness.test.cjs
```

## Card content indicators

The shared `renderAppCard` and `renderOfficialGameCard` components in
`js/components.js` show Game Files, Data Files, DLC, Updates, Mods and Plugins
only when a corresponding typed link with a nonempty URL exists. The helper
normalizes case and separators, groups aliases and deduplicates mirrors of
the same type. The normal V2 decoder expands the compact catalog before
rendering; the helper also tolerates compact `l/t/u` fields.
These labels describe catalog availability, not installation state or whether
a download is required. Ordinary downloads, repositories and untyped links do
not add a badge. Cards without extra content keep their existing layout.
The badges wrap on narrow cards and share the existing dark/green palette.
No generated JSON, client or catalog workflow changes are needed.

Regression test: `node web/tests/card-content-badges.test.cjs`.
