# MetalSyntax full repository audit — 2026-12-03

Compared 117 public GitHub repositories (100 + 17, including forks and archived repositories) against the generated catalog and canonical main tree at 6c79a5bdb1e713d3a2418fc21eae618d1ac1f8ba. The generated catalog still had 68 MetalSyntax entries; Advena and Asphalt Audi RS 3 were already merged in canonical apps/ and await generation. No matching canonical paths or catalog Title IDs for Iron Man 2, Avatar or Sands of Time. No changes to generated catalogs.

## Registered in this change

Iron Man 2 (iron-man-2-vita, IRONMAN02). Original developer Gh0sTRX, community fork MetalSyntax, both credited. Upstream release v0.2.0, 2026-11-13, 2,032,692 bytes. Reported digest sha256:4bc14b63a60d5ded2006d4b6644db1aed07b141e8eec69beb3ea145935827dea. Title ID confirmed in tag CMakeLists.txt; binary SFO and CRC not independently verified. Release notes identify experimental changes; the original repo has no releases. LiveArea artwork is a fallback, not actual gameplay screenshot. No commercial data link or new preservation upload was performed. Orbit candidate gh:1454021246 was previously held for manual identity review; attribution now recorded explicitly.

## Pending public package (do not invent size or download)

- James Cameron's Avatar: proposed id avatar-ios-vita, Title ID PSVAVTR01, MetalSyntax, ports/action/adventure. https://github.com/MetalSyntax/Avatar-iOS-vita — CMake internal version 01.00, README WIP; open beta announcement https://www.reddit.com/r/VitaPiracy/comments/1y9ih64/wip_open_beta_native_iostops_vita_ports_on_github/ . No GitHub releases, committed VPK or Actions artifacts found. Data path ux0:data/avatar/; compatible legitimately obtained iOS copy required. Official art extras/livearea/icon0.png and pic0.png. README reports boot failure in last documented run; announcement describes the batch generally as open beta, not proof this individual build works. Missing actual VPK and exact byte size.
- Prince of Persia: The Sands of Time: proposed id prince-of-persia-sands-of-time-vita, Title ID PSOT00001, MetalSyntax with FulGerNet/rePOP credited for underlying recompilation, ports/action/adventure. https://github.com/MetalSyntax/prince-of-persia-sand-of-time-vita — internal CMake version 00.02, alpha; README reports menu rendering, not gameplay. No releases, committed VPK or Actions artifacts found. Data path ux0:data/pop-sot/; legally obtained Xbox copy required. Art port/vita/livearea/icon0.png and pic0.png. Missing actual VPK and exact byte size.
- Both are already known to Orbit state as review, not public VPK candidates. The official app schema requires a positive integer size, so no fabricated app entry or fake Download link. Prepare canonical files when the public/authorized packages and sizes are known.

## Existing apps and exclusions

- Modern Combat 2 Black Pegasus: MC2V00001 already in apps/modern-combat-2-black-pegasus.json (Verified, WolffsRoom); MetalSyntax fork v1.25 available, README credits MeninoSung original port and Wonder Diaz fork. Do not duplicate or replace verified listing/game-data links without compatibility/author review.
- 9mm HD: existing NMHD00001 by iwannagooutside; MetalSyntax fork has no releases.
- Gangstar Rio: existing G4HM00001 by brenu; MetalSyntax separate archived implementation has no public release, README says not tested in hardware. No second listing without package/identity.
- iOS loader boilerplate, port toolkit CLI and porting wiki are developer tooling, not installable games. EmuCentral, DeltaDroid, touchHLE-M3, VITAE, VITREON, Mandix and remaining unrelated repos are not additional Vita game ports.

The official validation/generation workflow remains unchanged. No manually edited generated catalogs.
