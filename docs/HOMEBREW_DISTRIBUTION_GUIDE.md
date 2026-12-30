# Homebrew Distribution Guide

This guide explains how to prepare files and links for a PSVitaAlive Homebrew submission. Use it together with the [application submission guide](../apps/README.md) and the [App JSON Generator manual](../web/tools/app-generator/README.md).

The recommendations below help the PS Vita client download, install, identify and manage Homebrew files correctly. They do not replace repository validation or maintainer review.

## 1. Main VPK download

If the Homebrew has an installable VPK:

- Add it as a `Download` link.
- Set the link name to exactly `VPK` (uppercase).
- Mark only the intended primary VPK as `Recommended`.
- Enter the actual VPK file size in bytes through the generator's size field.
- Use a direct, public download URL that serves the VPK.

The exact `Download` + `VPK` name is important for the GitHub/GitLab release synchronization feature. Do not use names such as `Main VPK`, `App VPK` or `My Homebrew 1.0` for the primary link. This naming convention is recommended for automatic updates; it is not a universal requirement for every catalog record.

If there are alternative VPK builds (for example, different languages or variants), add them as separate `Download` links with descriptive names. Keep the exact name `VPK` for the one primary build only. Do not mark alternatives as Recommended.

Projects that do not distribute a VPK do not need to create a VPK link.

## 2. Project source and official information links

Add a `Repository` link when a public source-code repository exists. GitHub and GitLab repositories are especially useful because PSVitaAlive can use supported release information to help identify updates.

A repository link is **recommended, not mandatory**. Some projects are distributed through a website, a community post, Reddit, an archive, or another public source and may not have a public source-code repository.

When there is no repository, provide the best available official project page or the public page where the primary download is published. Use the appropriate link type, such as `Official Website`, `Community`, or `Other`. Do not label an unrelated page as a repository.

Prefer sources in this order when available:

1. GitHub or GitLab project repository (best option for supported release synchronization).
2. Official project website or release page.
3. Original public announcement or community page maintained by the developer.
4. Another stable public source that clearly identifies the project and its download.

The source link helps users and maintainers verify the origin of the project. It does not make an otherwise unsupported host automatically compatible with the client's automatic update system.

## 3. Game Files

Use the `Game Files` link type for the main external files required by a port to run. Depending on the project, these may include game resources, maps, audio, video, engine data or other required runtime assets.

The recommended distribution format is a ZIP archive. Whenever practical, place the complete required set for one release in a single archive rather than splitting one installation into many small mandatory archives.

Example link (compact V2):

```json
{
  "t": "Game Files",
  "n": "Game Files",
  "u": "https://example.org/game-files.zip",
  "xp": "ux0:data/",
  "ips": ["juego"]
}
```

### Choose the correct installed root

The `extract_path` (`xp`) and `installed_paths` (`ips` in compact V2) fields have different purposes. The readable V1 field is `installed_paths`; the compact V2 key is **`ips`**. Never use `ip`—it is not a recognized schema key:

- `extract_path` tells the client where to extract the ZIP.
- `installed_paths` tells the installed-data manager which external root folder belongs to this Homebrew. It does not change the extraction destination.

For external data extracted under `ux0:data/`, declare only the **top-level folder or folders that identify this Homebrew's installed data**. Do not list every folder or file inside that root.

For example, if the ZIP contains:

```text
juego/
├── data/
│   ├── maps/
│   └── textures/
├── music/
└── config/
```

and it is extracted to `ux0:data/`, the installed root is:

```json
"ips": ["juego"]
```

Do not enter `juego/data`, `juego/data/maps`, `juego/music` and `juego/config` as separate paths. They are contents inside the same root folder, not separate installed roots.

If the archive extracts a different top-level folder, declare that actual folder. The path must match the final location on the Vita, relative to `ux0:data/`. If the extraction destination is a subdirectory under `ux0:data/`, include that destination's relative directory as part of the final path.

### When Game Files are installed under ux0:app

If Game Files are extracted directly into `ux0:app/` or `ux0:app/<TITLE_ID>/` as part of the application's package installation, do **not** add `installed_paths`.

Those files belong to the installed application package and are managed by the PS Vita package installation/uninstallation system. They are not external Game/Data Files roots. Do not declare the app directory as an external data path.

## 4. Data Files

Use `Data Files` for additional or complementary files that are not the port's main required Game Files set. Examples include:

- Optional shaders.
- Additional textures or graphics.
- Optional configuration files.
- Supplemental resources or enhancements.
- Other separately distributed files that complement the port.

Use a descriptive link name, for example `Shaders`, `HD Textures`, `Additional Resources` or `Configuration Files`. The link name does not have to be `Data Files`.

Prefer one archive containing the complementary files for a release. Use separate Data Files links when they are genuinely separate optional packages, versions, languages or alternatives—not merely because the archive contains several internal folders.

For Data Files, `installed_paths` may be omitted when the files share one unambiguous root already identified by the same Homebrew's Game Files. If the Data Files are installed in a separate external root, declare that root. Do not list internal subfolders individually.

The client selects one Game Files source and one Data Files source for an installation. Multiple links of the same type should therefore represent alternatives, not a collection of mandatory pieces that the client is expected to install all at once.

## 5. ZIP archive recommendations

Use valid `.zip` archives for Game Files and Data Files.

**Recommended compression method: Store (no compression).**

When creating the ZIP, choose the option usually named `Store`, `No compression` or `Compression level: 0`. This keeps the files uncompressed inside the ZIP and reduces CPU work during extraction on the PS Vita. The resulting archive is larger, so balance this recommendation against download size and hosting limits.

This is a performance recommendation, not a claim that every compressed ZIP is invalid. The client checks archive integrity and supported compression methods; contributors must test their archives and must not use unsupported methods.

Additional archive guidelines:

- Keep a clear and predictable folder structure.
- Avoid unnecessary wrapper folders (for example, `release-v1/game-files/juego/...`) unless that is the intended installed layout.
- Do not include unrelated files, temporary files, desktop metadata or another nested ZIP unless the port requires them.
- Make sure the archive opens and extracts correctly before submitting it.
- Keep one coherent package per release whenever practical. Use separate links for genuinely different variants or optional packages.

## 6. Image URLs: icons and screenshots

Use direct image-file URLs, not web pages that display an image gallery or require a user to click through.

**Preferred sources:**

1. GitHub raw file URLs, such as `https://raw.githubusercontent.com/OWNER/REPOSITORY/BRANCH/path/image.png`.
2. Direct Archive.org file download URLs for the image.

GitHub RAW is recommended because it provides a direct image resource. Archive.org links should point to the actual image file, not an item details page.

Other image hosts may work in some situations, but are not guaranteed to be supported by PSVitaAlive's client and website image-loading paths. Avoid relying on an HTML page URL, a temporary/private URL, a URL requiring authentication, or a link that returns an HTML error page instead of image bytes.

Use publicly accessible images that you have permission to submit. Prefer reasonably sized PNG or JPEG files and verify each URL in a browser before submitting.

## 7. Final distribution checklist

Before exporting the JSON and opening a pull request, verify:

- [ ] The primary VPK uses link type `Download` and the exact link name `VPK`, if the project distributes a VPK.
- [ ] Exactly one primary VPK is marked Recommended.
- [ ] The VPK size is accurate.
- [ ] A Repository link is included when one exists; otherwise, the best available official project/download source is linked.
- [ ] Game Files contain the main required external port data.
- [ ] Data Files contain complementary or optional resources.
- [ ] ZIP archives have a clear folder layout and have been tested.
- [ ] Store/no-compression ZIP is used where practical.
- [ ] For external data under `ux0:data/`, `installed_paths` lists only the actual top-level installed root folder(s), not internal folders or files.
- [ ] Game Files installed under `ux0:app/` do not declare `installed_paths`.
- [ ] Data Files declare their own external root only when separate from an unambiguous Game Files root.
- [ ] Icons and screenshots use direct, public image URLs, preferably GitHub RAW or direct Archive.org file links.
- [ ] All files and metadata are authorized for distribution.

For JSON fields, link types, IDs and the pull-request workflow, continue with the [application submission guide](../apps/README.md).