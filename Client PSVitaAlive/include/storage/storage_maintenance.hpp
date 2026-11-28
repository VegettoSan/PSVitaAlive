#pragma once
#include <cstdint>
#include <atomic>
#include <string>
#include <vector>

namespace psvitaalive {
namespace storage {

struct UsageItem {
    std::string path;
    std::string label;
    uint64_t bytes = 0;
    uint64_t entries = 0; // measured during the existing size scan
    bool entriesKnown = false;
    bool savedZip = false;
    std::vector<std::string> ownedPaths;
    // Display-only recovery identity; never used to authorize cleanup.
    std::string appId, titleId, appName, archiveName, icon;
};

struct UsageSnapshot {
    std::vector<UsageItem> items;
    uint64_t temporaryBytes = 0;
    uint64_t savedZipBytes = 0;
    uint64_t catalogBytes = 0; // read-only
    uint64_t imageBytes = 0;   // read-only
    // Added by the UI from the persistent Homebrew app/data measurements;
    // never part of StorageMaintenance cleanup ownership or "Clean all".
    uint64_t installedBytes = 0;
    bool installedFound = false;
    bool installedPartial = false;
    bool installedHistorical = false;
    uint64_t totalBytes() const {
        return temporaryBytes + savedZipBytes + catalogBytes + imageBytes +
               installedBytes;
    }
};

// Only PSVitaAlive-owned temporary files and deliberately saved ZIP archives.
// Catalog, image cache, config, logs, and installed applications are excluded.
class StorageMaintenance {
public:
    static UsageSnapshot scan(bool includeReadOnlyCache = true, bool includeSavedZip = true);
    // While the queue owns downloads, exclude all native job directories
    // from cleanup inventory and its fresh deletion authorization.
    static void setQueueDownloadProtection(bool protectedSession);
    // Refuses to delete a path that no longer appears in a fresh owned-file scan.
    static bool removeSelected(const UsageItem& selected, std::atomic<uint64_t>* removedEntries=nullptr);
    // Remove abandoned temporary work, never saved ZIPs or unknown user files.
    static uint32_t cleanupTransient();
    // Only numeric PSVitaAlive-generated PSVA_ZIP_STAGE directories are eligible.
    static bool removeOwnedZipStage(const std::string& path);
};
} // namespace storage
} // namespace psvitaalive
