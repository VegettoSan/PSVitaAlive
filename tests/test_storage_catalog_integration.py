from pathlib import Path
root = Path("Client PSVitaAlive")
ui = (root / "source/ui/full_catalog_screen.cpp").read_text()
inspector = (root / "source/ui/installed_data_screen.inc").read_text()
manager = (root / "source/storage/installed_data_manager.cpp").read_text()
maintenance = (root / "source/storage/storage_maintenance.cpp").read_text()
catalog = (root / "source/catalog/catalog_manager.cpp").read_text()
assert "storageGameMode_=static_cast<unsigned>(state_.catalog);" in ui
assert "StorageMaintenance::scan(true, homebrew)" in ui
assert "if (includeSavedZip) scanSaved(snap,measureSizes);" in maintenance
assert "scanInventory(false, selected.savedZip,false)" in maintenance
assert "item.ownedPaths==selected.ownedPaths" in maintenance
assert "if(measureSizes) for(const auto& p:item.ownedPaths)" in maintenance
assert "item.bytes+=measure(p,&item.entries,&item.entriesKnown);" in maintenance
assert "removedEntries->fetch_add(1,std::memory_order_relaxed)" in maintenance
assert "deletionTimingText(removingFiles,timingDone" in inspector
assert "storageCleanupItemAllowed(static_cast<CatalogType>(self->storageGameMode_), item.savedZip)" in ui
assert "storageCatalogCleanupAction(scope, action)" in ui
assert "if (storageShowsSavedZips(static_cast<CatalogType>(storageGameMode_)))" in ui
assert "InstalledDataManager::scanGames(" in ui
assert "storageInstalledSectionKey(static_cast<CatalogType>(installedDataGameMode_))" in inspector
assert "InstalledDataManager::scanGames(" in manager
assert "DirectoryCacheScope::Vita" in manager
assert "readyItems_=std::move(items);" in catalog
assert 'publishReady(catalog, fresh, "Catalog updated", false, display);' in catalog
assert "cachedItems_" not in catalog and "cachedValid_" not in catalog
assert "savedZipAppDisplay" in catalog and "StorageMaintenance::scan(true, homebrew)" in ui
for lang in ("en","es","de","fr","it","pt-BR","pt-PT","ru"):
    lines = (root / "assets/lang" / (lang + ".lang")).read_text().splitlines()
    for key in ("ID_SECTION_VITA","ID_SECTION_PSP","ID_SECTION_PS1","STORAGE_VISIBLE_TOTAL","STORAGE_CONFIRM_TEMP_ONLY"):
        assert sum(x.startswith(key+"=") and bool(x.split("=",1)[1]) for x in lines)==1,(lang,key)
print("Contextual storage, protected ZIP cleanup and catalog RAM integration OK")
