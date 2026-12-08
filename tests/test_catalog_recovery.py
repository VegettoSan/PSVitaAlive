#!/usr/bin/env python3
"""Source integration regression: empty catalog recovery, no destructive reset."""
from pathlib import Path

root = Path("Client PSVitaAlive")
manager = (root / "source/catalog/catalog_manager.cpp").read_text(encoding="utf-8")
main = (root / "source/main.cpp").read_text(encoding="utf-8")
header = (root / "include/ui/full_catalog_screen.hpp").read_text(encoding="utf-8")

request = manager.split("bool CatalogManager::request(", 1)[1].split("CatalogManager::Status", 1)[0]
worker = manager.split("int CatalogManager::workerMain()", 1)[1]
hard = manager.split("bool CatalogManager::loadCatalog(", 1)[1].split("void CatalogManager::publishReady", 1)[0]
soft = manager.split("bool CatalogManager::trySoftNetworkRefresh(", 1)[1].split("bool CatalogManager::loadCatalog(", 1)[0]
promote = manager.split("bool promoteCatalogCache(", 1)[1].split("// Compare identical remote payload", 1)[0]

# Recovery bypasses all shortcuts, not just the ETag comparison.
assert "if (!forceNetwork && idx" in request
assert "forceNetworkPending_ = forceNetwork" in request
assert "if (!forceNetwork && tryLoadDiskCache" in worker
assert "if (haveCache && !forceNetwork)" in hard
assert "sceIoRemove(temp.c_str());" in hard
assert "url, temp, 0," in hard

# Only validated non-empty downloads can replace the file. Keep the old copy
# until replacement succeeds and allow the validated payload in RAM on failure.
for loader in (hard, soft):
    assert loader.index("CatalogParser::parseFile(temp, fresh) && !fresh.empty()") < loader.index("promoteCatalogCache(temp, path)")
    assert "disk save failed; using validated" in loader
    assert "outItems = std::move(fresh);" in loader
    assert "sceIoRemove(path.c_str())" not in loader
assert "sceIoRename(path.c_str(), backup.c_str())" in promote
assert "sceIoRename(backup.c_str(), path.c_str())" in promote
assert "SCE_S_IFDIR" in promote
assert "restored previous catalog after interrupted cache replacement" in manager

# One worker-level retry, no retry for forced or superseded requests.
assert worker.count("loadCatalog(catalog, loaded, true)") == 1
assert "if (!ok && !forceNetwork && !stopping_ && !isStale())" in worker
assert "if (!stopping_ && !isStale())" in worker

# The UI only recovers a truly empty catalog, never an empty search result.
assert "hasUnfilteredCatalogItems() const { return !allItems_.empty(); }" in header
assert "catalogs.takeReady(ready,readyCatalog) && !ready.empty()" in main
assert "!screen.hasUnfilteredCatalogItems() && !catalogs.isBusy()" in main
assert "!catalogs.actionBlockedByCatalog() &&" in main
assert "!installer.busy() && !installer.queueProtectionActive() && !screen.catalogWorkExcluded()" in main
assert "!emptyCatalogRecoveryRequested[recoveryIndex]" in main
assert "emptyCatalogRecoveryRequested[recoveryIndex] = true;" in main
assert "catalogs.request(recoveryCatalog, true)" in main
assert "csBusy.state == psvitaalive::CatalogManager::State::Failed" in main

# Applying a downloaded catalog must not issue another HEAD request.
# Metadata must identify the downloaded bytes, not a later server revision.
for loader in (hard, soft):
    after_download = loader.split("const HttpResult result = http.downloadToFile(", 1)[1]
    assert "fetchRemoteValidators(" not in after_download
    assert "http.lastEtag()" in after_download
    assert "http.lastModified()" in after_download
    assert "[CatalogPerf] apply catalog=" in after_download

http = (root / "source/network/http_client.cpp").read_text(encoding="utf-8")
parallel = http.split("lastSegmentedZip_ = parallel == ParallelArchiveOutcome::Segmented;", 1)[1].split("return HttpResult::Ok;", 1)[0]
assert "if (!isArchive)" in parallel
assert "lastEtag_ = rangeProbe.etag;" in parallel
assert "lastModified_ = rangeProbe.lastModified;" in parallel


# Priority uses the worker lifecycle, not the decorative progress bar.
guard = manager.split("bool CatalogManager::actionBlockedByCatalog()", 1)[1].split("bool CatalogManager::request(", 1)[0]
assert "requestPending_ || workerOperationActive_ || readyPending_" in guard
assert "sceKernelLockMutex" in guard and "sceKernelUnlockMutex" in guard
assert "setCatalogActionBlockCallback" in main
ui = (root / "source/ui/full_catalog_screen.cpp").read_text(encoding="utf-8")
for name in ("activatePrimaryAction", "applyPspLiveAreaPluginGateOrRun", "openInstallAllWizard",
             "triggerSelfUpdateAction", "installAllStartQueue"):
    body = ui.split("void FullCatalogScreen::" + name + "(", 1)[1].split("{", 1)[1]
    assert "guardCatalogAction()" in body[:220], name
launch = ui.split("void FullCatalogScreen::activatePrimaryAction(", 1)[1].split("bool FullCatalogScreen::itemSupportsInstallAll", 1)[0]
assert launch.index("guardCatalogAction()") < launch.index("sceAppMgrLaunchAppByUri")
switch = ui.split("void FullCatalogScreen::changeCatalog(", 1)[1].split("void FullCatalogScreen::", 1)[0]
# A rejected request must leave the active payload and tab unchanged.
accept = switch.index("!catalogChange_(n, previous, allItems_)")
assert switch.index("catalogWorkExcluded()") < accept
assert accept < switch.index("state_.catalog=n;")
assert accept < switch.index("std::vector<CatalogItem>().swap(allItems_)")
assert accept < switch.index("releaseTextures()")
assert "catalog_memory::catalogSwitchBlocked(" in request
assert request.index("catalog_memory::catalogSwitchBlocked(") < request.index("catalog_memory::retainForSelection(")
assert request.index("catalog_memory::catalogSwitchBlocked(") < request.index("++requestGeneration_")
assert soft.index("releaseInactiveCachesLocked();") < soft.index("http.downloadToFile(")
assert 'L("CATALOG_ACTION_WAIT"), 5600' in ui
assert "catalogPriorityToastUntilMs_" in ui
for lang in ("en", "es", "fr", "de", "it", "pt-BR", "pt-PT", "ru"):
    content = (root / "assets/lang" / (lang + ".lang")).read_text(encoding="utf-8")
    matches = [line for line in content.splitlines() if line.startswith("CATALOG_ACTION_WAIT=")]
    assert len(matches) == 1 and matches[0].split("=", 1)[1].strip(), lang

print("Catalog recovery and priority source integration checks passed")

# Circle on the grid clears every filter, including an in-flight rating/download
# sort; Circle in the filter overlay keeps its distinct close/back behavior.
clear_filters = ui.split("bool FullCatalogScreen::clearCatalogFilters()", 1)[1].split(
    "void FullCatalogScreen::sortCatalogOrder()", 1)[0]
for setting in ("filterMode_ != ContentFilter::All", "catalogOrder_ != CatalogOrder::Default",
                "pendingCatalogOrder_ != CatalogOrder::Default"):
    assert setting in clear_filters
assert clear_filters.index("searchQuery_.clear();") < clear_filters.index(
    "applyContentFilter(ContentFilter::All);")
reset = ui.split("void FullCatalogScreen::applyContentFilter(", 1)[1].split(
    "bool FullCatalogScreen::clearCatalogFilters()", 1)[0]
assert "catalogOrder_=pendingCatalogOrder_=CatalogOrder::Default" in reset
assert "catalogRankingRequested_=false" in reset
assert "sortCatalogOrder();" in reset and "rebuildFilteredItems();" in reset
cancel_grid = ui.index("clearCatalogFilters())")
assert ui.index("if (filterModalOpen_) {\n        if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_SQUARE))") < cancel_grid
assert "UiMode::FULL_CATALOG && (pressed & SCE_CTRL_CIRCLE)" in ui[cancel_grid-100:cancel_grid]
assert cancel_grid < ui.index("if (handleChromeNavigation(pressed, nav, direct))")
assert "const float targetCat = catalogScrollTarget();" in ui
assert '"FILTER_ORDER_DEFAULT",CatalogOrder::Default' not in ui
print("Catalog filter cancellation and animated grid wiring validated")

# Community rankings are ordering only: preserve apps without data and never
# build a separate copy just to rank. The existing shared summary is reused.
assert "itemMatchesCatalogOrder" not in ui
assert "writeCommunityCatalogKey(state_.catalog,item.id,scopedKey)" in ui
assert "catalogRankCompare(order,left,right,summaryV2)" in ui
assert "findCatalogRankRow(community_.catalogRanking(),key)" in ui
assert "if(stats&&stats->comments>0)" in ui and "std::to_string(stats->comments)" in ui
assert "catalogRankOrderAvailable(pendingCatalogOrder_" in ui
for label in ("FILTER_ORDER_RATED_ASC", "FILTER_ORDER_DOWNLOADS_ASC", "FILTER_ORDER_COMMENTS", "FILTER_ORDER_COMMENTS_ASC"):
    assert ui.count('"'+label+'"') == 4

# Warm refresh lowers worker priority and destroys the obsolete decoded
# snapshot only after unlocking. Keep cache-first navigation and validation.
detach = soft.index("detachRefreshCopyLocked(catalog, retired)")
unlock = soft.index("sceKernelUnlockMutex(mutex_,1)", detach)
lower_priority = soft.index("SoftApplyPriority applyPriority", unlock)
free_retired = soft.index("swap(retired)", lower_priority)
parse = soft.index("CatalogParser::parseFile(temp, fresh)", free_retired)
assert detach < unlock < lower_priority < free_retired < parse
assert "sceKernelChangeThreadPriority(thread, WORKER_PRIORITY)" in manager
parser = (root / "source/catalog/catalog_parser.cpp").read_text(encoding="utf-8")
assert "for (const auto& app : applications)" in parser
assert "for (const auto& link : links)" in parser
assert "root[i]" not in parser
assert "dom_ms=" in parser and "convert_ms=" in parser and "cleanup_ms=" in parser
# Never rebuild install-path metadata during catalog publication. Both
# storage and a direct detail action still prepare it before the worker.
set_items = ui.split("void FullCatalogScreen::setCatalogItems(", 1)[1].split("void FullCatalogScreen::setActiveCatalog", 1)[0]
assert "rebuildInstalledDataCandidates()" not in set_items
storage = ui.split("void FullCatalogScreen::openStorageMenu(", 1)[1].split("void FullCatalogScreen::closeStorageMenu", 1)[0]
assert storage.index("rebuildInstalledDataCandidates()") < storage.index("startStorageOperation(-1)")
installed = (root / "source/ui/installed_data_screen.inc").read_text(encoding="utf-8")
detail = installed.split("void FullCatalogScreen::openInstalledDataMenu(", 1)[1].split("void FullCatalogScreen::releaseInstalledDataExclusiveTextures", 1)[0]
assert "if (!fromStorage && state_.catalog == CatalogType::Homebrew)" in detail
assert detail.index("rebuildInstalledDataCandidates()") < detail.index("startInstalledDataOperation(-1)")

# The Vita still downloads the same source, now with adaptive ranges restored.
assert "allowParallelRanges" not in http
assert "ParallelArchiveOutcome::Segmented" in http
# Fast validated decoding is restricted to Homebrew; SDK fallback remains.
assert 'std::strcmp(imageCatalogPrefixForPath(path), "H") == 0' in parser
assert "parseFastHomebrew(path, outItems)" in parser
assert "sce::Json::Parser::parse(root, path.c_str())" in parser
assert "YYJSON_READ_INSITU" in parser and "kFastHomebrewMaxBytes" in parser
assert parser.count("decodeApplications(")==3
# The visible old data is finally released in bounded frame slices.
assert "retiredCatalogItems_ = std::move(allItems_);" in ui
assert "retiredFilteredItems_ = std::move(items_);" in ui
assert "drainRetiredItems(retiredCatalogItems_, 96 - removed, withinBudget)" in ui
assert "[CatalogPerf] slow_frame after_swap=" in ui
assert "catalogHandoffStartupDueUs = sceKernelGetProcessTimeWide() + 900000ULL;" in main


# Exercise the real reader in the existing CI step without needing a Vita
# toolchain or a network fetch for the pinned third-party source.
import subprocess
import tempfile
vendor = root / "third_party/yyjson"
with tempfile.TemporaryDirectory() as work:
    obj = str(Path(work) / "yyjson.o")
    exe = str(Path(work) / "test-fast-catalog")
    subprocess.run(["cc", "-std=c99", "-O2", "-DYYJSON_DISABLE_WRITER=1",
                    "-DYYJSON_DISABLE_UTILS=1", "-DYYJSON_DISABLE_INCR_READER=1",
                    "-DYYJSON_DISABLE_UNALIGNED_MEMORY_ACCESS=1", "-c",
                    str(vendor / "yyjson.c"), "-o", obj], check=True)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root / "include"), "-I", str(vendor),
                    "tests/test_catalog_fast_json.cpp", obj, "-o", exe], check=True)
    subprocess.run([exe], check=True)
print("Fast Homebrew JSON compatibility fixtures passed")
