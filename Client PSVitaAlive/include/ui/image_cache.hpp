#pragma once

#include <psp2/kernel/threadmgr.h>

#include <atomic>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace psvitaalive {
namespace ui {

class ImageCache {
public:
    enum class StartupMaintenancePhase {
        Checking = 0,
        Cleaning,
        Ready
    };
    using StartupMaintenanceProgressFn =
        std::function<void(StartupMaintenancePhase phase, uint64_t current, uint64_t total)>;

    ImageCache();
    ~ImageCache();

    bool init(const StartupMaintenanceProgressFn& startupProgress = StartupMaintenanceProgressFn());
    void shutdown();

    std::string request(const std::string& url, const std::string& namespaceName);
    // History may only probe a validated local app key; never download from it.
    std::string requestHistoryIcon(const std::string& key);
    std::string historyIconPath(const std::string& key) const;
    /** Resolve local cache path without queueing a download or disk access. */
    std::string pathFor(const std::string& url, const std::string& namespaceName) const;
    /** Prune queued off-screen jobs; active transfer uses a short grace period to avoid cancellation thrash. */
    void cancelQueuedExcept(const std::unordered_set<std::string>& keep);

    // Queue a remote image for background download without requiring it to be
    // visible on screen. Used at startup to warm the complete catalog cache.
    void preload(const std::vector<std::string>& urls, const std::string& namespaceName);

    // Shared image handoff: one bounded RGBA buffer, never a GPU object.
    struct DecodedIcon {
        unsigned width=0,height=0;
        std::vector<unsigned char> rgba;
    };
    bool takeDecodedIcon(const std::string& localPath, DecodedIcon& out);
    bool isReady(const std::string& localPath) const;
    bool isFailed(const std::string& localPath) const;
    bool isPending(const std::string& localPath) const;
    bool isCached(const std::string& url, const std::string& namespaceName) const;

    struct ProgressSnapshot {
        bool active = false;
        uint64_t downloaded = 0;
        uint64_t total = 0;
        uint64_t speed = 0;
        uint64_t completedBytes = 0;
        uint64_t knownTotalBytes = 0;
        std::string fileName;
        std::string localPath;
    };

    ProgressSnapshot progress() const;
    void resetProgress();

    // Cancel queued and active image work. The active partial file is removed
    // by the worker after libcurl acknowledges the cancellation.
    void cancelAll();
    void cancelQueuedRequests();

    /** Pause background image downloads so install/VPK bandwidth is not shared. */
    void setNetworkPaused(bool paused);
    // In ordinary transfers allow visible screenshots too. Heavy phases retain
    // the existing local-icon-only policy.
    void setQueueImagePolicy(bool pauseNetwork, bool allowCachedIcons, bool allowScreenshots=false);
    bool networkPaused() const { return networkPaused_; }

private:
    struct Job {
        std::string url;
        std::string path;
        int attempt = 0;
        bool diskChecked = false;
        bool diskProbeTried = false; // invalid hits are rechecked by the network worker before removal
    };

    SceUID mutex_ = -1;
    SceUID workerThread_ = -1;
    SceUID diskWorkerThread_ = -1;
    std::atomic<bool> stopping_{false};
    volatile bool cancelRequested_ = false;
    volatile bool networkPaused_ = false;
    bool queueMode_ = false; // protected by mutex_
    bool allowQueueScreenshots_ = false; // protected by mutex_
    bool queuePathAllowed(const std::string& path) const; // caller holds mutex_
    bool allowCachedIcons_ = false; // protected by mutex_
    bool workerBusy_ = false; // protected by mutex_; covers entire active job
    std::vector<Job> queue_;
    std::string diskProbePath_; // reserved against transfer writes while probing; mutex held
    // One published result plus at most one worker-local buffer per worker.
    // All request/result metadata is protected by mutex_.
    std::vector<std::string> decodeWanted_;
    std::string decodedPath_;
    DecodedIcon decodedIcon_;
    bool serviceDecodedIcon();
    std::vector<std::string> pending_;
    std::vector<std::string> ready_;
    std::vector<std::string> failed_;
    std::unordered_map<std::string, uint64_t> retryAfter_;

    std::string currentFile_;
    std::string currentPath_;
    uint64_t currentDownloaded_ = 0;
    uint64_t currentTotal_ = 0;
    uint64_t currentSpeed_ = 0;
    // Ignore transient viewport churn before cancelling an in-flight image.
    // Accessed under mutex_, unlike the renderer's per-frame keep set.
    uint64_t activeOffscreenSinceUs_ = 0;
    uint64_t completedBytes_ = 0;
    uint64_t completedTotalBytes_ = 0;
    bool bulkPreload_ = false;

    static int workerEntry(SceSize args, void* argp);
    int workerMain();
    static int diskWorkerEntry(SceSize args, void* argp);
    int diskWorkerMain();
    bool probeVisibleDiskCache();

    std::string makePath(const std::string& url, const std::string& namespaceName) const;
    bool contains(const std::vector<std::string>& values, const std::string& value) const;
    bool ensureDirectory(const std::string& path) const;
    void enforceStartupDiskLimit(const StartupMaintenanceProgressFn& startupProgress);
    void pruneSupersededVersions(const std::string& currentPath);
    void markReady(const std::string& path, DecodedIcon* pixels = nullptr);
    void markFailed(const std::string& path, uint64_t cooldownUs = 0);
};

} // namespace ui
} // namespace psvitaalive
