#pragma once

#include "network/http_client.hpp"
#include "network/download_manager.hpp"
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
#include "network/beta_download_capture.hpp"
#endif
#include <string_view>
#include "installer/install_dispatcher.hpp"
#include "installer/app_settings.hpp"
#include "installer/plugin_detector.hpp"
#include "installer/download_queue.hpp"

#include <psp2/types.h>

#include <atomic>
#include <string>
#include <vector>

namespace psvitaalive {

struct InstallStatus {
    enum class State {
        Idle = 0,
        Downloading,
        Paused, // Download worker stopped; resume reuses the same saved .part job.
        Installing,
        Completed,
        Failed,
        Cancelled
    };
    State state = State::Idle;
    uint64_t current = 0;
    uint64_t total = 0;
    uint64_t bytesPerSecond = 0;
    std::string message;
    std::string fileName;
    std::string stage;
    std::string installPath;
    std::string titleId;
    bool liveAreaOk = false;
    bool archiveSourceUnavailable = false; // Only failed Archive.org user downloads.
    /** Remaining ms before Completed auto-dismisses (0 = no auto-dismiss). */
    uint64_t resultAutoCloseRemainingMs = 0;
    /** True when a Plugin link finished and the user must reboot for taiHEN. */
    bool needsReboot = false;
    /** True only when a fully downloaded data ZIP failed during extraction. */
    bool zipRecoveryAvailable = false;
    bool zipRecoveryMayBeCorrupt = false;
    std::string zipRecoveryPath;
    std::string zipRecoveryExtractPath;
    // Populated only for a rejected initial space check.
    uint64_t spaceRequired=0, spaceFree=0, spaceFinalEstimate=0;
    bool spaceTemporary=false;
};

/**
 * Coordinates download + install on a worker thread so the UI thread never performs filesystem/network work.
 *
 * Completed stays visible until acknowledgeResult() or a short timeout.
 * Failed / Cancelled stay until the user acknowledges (no auto-dismiss).
 * Cancelled is shown as "Download cancelled" without an error Report button.
 */
struct QueuedInstallObservation {
    queue::Token token;
    InstallStatus status;
};

struct SavedZipArchive {
    std::string fileName; // visible basename in app details
    std::string archivePath; // exact validated path, not caller-supplied
    std::string target;
    std::string infoPath;
    unsigned partCount = 1; // 1=complete ZIP, 2/4/6=raw byte ranges
};

class InstallController {
public:
    InstallController();
    ~InstallController();

    bool init();
    void shutdown();
    /** Run the visible startup orphan-download cleanup before catalog loading. */
    int cleanupStartupDownloads(const StartupCleanupProgressFn& onProgress);

    bool requestInstall(
        const std::string& url,
        const std::string& fileName,
        const std::string& zipDestination = std::string(),
        const std::string& zrif = std::string(),
        const std::string& linkType = std::string(),
        const std::string& contentId = std::string(),
        const std::string& displayTitle = std::string(),
        uint64_t expectedBytes = 0,
        const std::string& pluginSection = std::string(),
        const std::string& pluginLine = std::string(),
        bool installAllSpaceApproved = false, // checked once, before batch start
        [[maybe_unused]] bool primaryHomebrewDownload = false // RC telemetry only
    );
    void cancel();
    /** Cooperative manual pause; preserves validated partial bytes. */
    bool pauseDownload();
    /** Restart the same download job after the old worker has exited. */
    bool resumeDownload();
    /** Main-loop poll; never does HTTP on the UI thread. */
    void pollDownloadRecovery();
    /** User dismissed the success/error result panel (or UI timeout). */
    void acknowledgeResult();
    /** Resolve a pending ZIP extraction recovery. keep=true preserves it; false deletes it. */
    bool resolveZipRecovery(bool keep, std::string* savedPath = nullptr);
    /** Existing preserved manual ZIP associated with a catalog app, with no network. */
    bool hasSavedZip(const std::string& appId, const std::string& titleId) const;
    /** Validated recovery ZIPs belonging to one app, sorted by display name. */
    std::vector<SavedZipArchive> savedZips(const std::string& appId, const std::string& titleId) const;
    /** Delete only an owned, validated manual recovery ZIP and its metadata. */
    bool deleteSavedZip(const std::string& appId, const std::string& titleId,
                        const std::string& archivePath);
    /** Re-extract a selected preserved ZIP via the standard background installer worker. */
    bool requestSavedZipExtraction(const std::string& appId, const std::string& titleId,
                                   const std::string& archivePath);
    InstallStatus status() const;

    // Experimental queue adapter. Main-thread only. status() is polled once
    // per rendered frame by the caller (BGDL relies on its one-poll deferral).
    // Acquire/release only from the main thread, with all other work drained.
    // Exclusive shell protection for destructive storage operations (UI thread).
    bool beginInstalledDataProtection();
    void endInstalledDataProtection();
    bool installedDataProtectionActive() const { return installedDataProtection_.load(); }
    bool beginQueueProtection();
    bool endQueueProtection(const queue::Session& session);
    bool queueProtectionActive() const { return queueProtection_.load(); }
    // Main-thread event-driven probe, never a per-frame filesystem poll.
    queue::Snapshot captureQueueSnapshot(const queue::Session& session);
    enum class QueuePlan { Ready, Invalid, UnknownSize, UnsupportedRoute };
    // Selected links and final destinations are already resolved by the UI.
    // No network, prompts or installer state mutation. Unknown/BGDL paths
    // require a separate policy and must not silently pass this planner.
    QueuePlan prepareQueuedJob(queue::Job& job) const;
    bool canStartQueuedStep() const;
    bool startQueuedStep(const queue::Session& session, queue::Token token);
    QueuedInstallObservation pollQueuedStep() const;
    bool queueTimingActive(const QueuedInstallObservation& observation) const {
        const auto& status=observation.status;
        return !status.zipRecoveryAvailable && status.stage!="Pausing" &&
            (status.state==InstallStatus::State::Downloading || status.state==InstallStatus::State::Installing);
    }
    bool settleQueuedStep(queue::Session& session, const QueuedInstallObservation& observed);
    bool cancelQueuedStep(queue::Token token);
    bool pauseQueuedStep(queue::Token token);
    bool resumeQueuedStep(queue::Token token);
    bool queuedResumeCapacityDenied() const { return queuedResumeCapacityDenied_; }
    bool suspendQueuedStep(queue::Session& session,const QueuedInstallObservation& observation,
                           uint64_t nowUs,bool manual,bool global,bool linkReady,queue::Hold& reason);
    void discardSuspended(uint64_t id);
    bool resolveQueuedZip(queue::Token token, bool keep, std::string* savedPath=nullptr);
    bool ownsQueuedStep() const { return queuedToken_.job != 0; }

    bool busy() const;

    // Main-thread adapter for the isolated authenticated download exercise.
    // No network, disk work, or install state changes in these accessors.
    void setBetaDownloadTrialEnabled(bool enabled) noexcept {
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
        betaDownloadOutbox_.enable(enabled);
#else
        (void)enabled;
#endif
    }
    std::string peekBetaDownloadTrial() {
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
        return betaDownloadOutbox_.peek();
#else
        return {};
#endif
    }
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    beta_download::Completion peekCommunityDownload() {
        return betaDownloadOutbox_.peekCompletion();
    }
#endif
    bool acknowledgeBetaDownloadTrial(std::string_view eventId) noexcept {
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
        return betaDownloadOutbox_.acknowledge(eventId);
#else
        (void)eventId;
        return false;
#endif
    }

    /** Loaded from config.json (install_method, psp_target, plugin warnings). */
    const AppSettingsData& settings() const { return settings_; }
    void setSettings(const AppSettingsData& s);

    /** Last plugin scan (updated in init). */
    const PluginStatus& plugins() const { return plugins_; }

    /** Catalog identity for the install about to start (optional; used for receipts). */
    void setPendingCatalogMeta(const std::string& appId, const std::string& version,
                               const std::string& versionDate = std::string(), int revision = 0,
                               const std::string& titleId = std::string());

private:
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
    beta_download::Outbox betaDownloadOutbox_;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    std::atomic<uint32_t> queuedCommunityTransferGeneration_{0};
#endif
#endif
    std::atomic<bool> queueProtection_{false};
    std::atomic<bool> installedDataProtection_{false};
    // Download-only high-water size hint, independent of reused extraction counters.
    std::atomic<uint64_t> queueObservedPayload_{0};
    queue::LiveStaging queueLiveStaging_;
    queue::Token queuedToken_{};
    struct SuspendedDownload {
        uint64_t job=0;size_t step=0;
        std::string downloadId,temporaryPath,displayTitle;
        uint64_t savedBytes=0,payloadBound=0,spaceRetryNeed=0;
        bool discard=false;
    };
    std::vector<SuspendedDownload> suspendedDownloads_;
    std::atomic<bool> queueTransferPausable_{false};
    std::shared_ptr<std::atomic<bool>> queuedPauseFlag_,queuedManualFlag_,queuedCancelFlag_;
    void bindQueuedSignals(DownloadJob* job);
    void cleanupDiscardedSuspended();
    bool restoreSuspended(const queue::Job& job,queue::Token token);
    bool queuedDispatching_=false;
    bool queuedAcknowledging_=false;
    bool queuedResolving_=false;
    std::string queuedSavedZipPath_;
    HttpClient http_;
    DownloadManager downloads_;
    InstallDispatcher dispatcher_;
    AppSettingsData settings_{};
    PluginStatus plugins_{};

    SceUID workerThread_ = -1;
    /** Background tick: prevent auto-suspend while download/extract is active. */
    SceUID keepAwakeThread_ = -1;
    std::atomic<bool> keepAwakeStop_{true};
    bool shellUtilReady_ = false;
    bool shellLocked_ = false;

    /**
     * BGDL must stay on the main thread because ShellSvc/IPMI enqueue proved
     * unreliable when moved to the install worker.  requestInstall() arms this
     * flag after publishing the "BGDL / Preparing" state.  The first status()
     * poll deliberately reads as false so main can copy that state into the UI;
     * after the following updateAndDraw() has presented the preparation frame,
     * the next status() poll reads true and runs the existing BGDL enqueue path.
     *
     * This is intentionally a one-poll deferral, not a background BGDL worker.
     */
    struct DeferredBgdlFlag {
        bool active = false;
        mutable bool skipNextRead = false;

        DeferredBgdlFlag& operator=(bool value) {
            active = value;
            skipNextRead = value;
            return *this;
        }

        operator bool() const {
            if (!active) return false;
            if (skipNextRead) {
                skipNextRead = false;
                return false;
            }
            return true;
        }
    };
    DeferredBgdlFlag activeBgdlJob_;

    std::string pendingAppId_;
    std::string pendingCatalogVersion_;
    std::string pendingVersionDate_;
    int pendingReleaseRevision_ = 0;
    std::string pendingTitleId_;
    std::string activeBgdlUrl_;
    std::string activeBgdlTitle_;
    std::string activeBgdlLinkType_;
    std::string activeJobId_;
    std::string activeZipDestination_;
    std::string activeFileName_;
    /** Direct PKG path only: zRIF / content_id carried from requestInstall (VPK ignores these). */
    std::string activeZrif_;
    std::string activeContentId_;
    std::string activeLinkType_;
    std::string activePluginSection_;
    std::string activePluginLine_;
    std::string activeDisplayTitle_;
    std::atomic<bool> needsReboot_{false};
    // Shared UI-to-worker signal; persists across installation retry attempts.
    std::atomic<bool> installCancelRequested_{false};

    // ZIP-only manual recovery. This is never populated for direct VPK/PKG/plugin jobs.
    std::atomic<bool> archiveSourceUnavailable_{false};
    std::atomic<bool> zipRecoveryAvailable_{false};
    std::atomic<bool> zipRecoveryMayBeCorrupt_{false};
    std::string zipRecoveryPath_;
    std::string zipRecoveryInfoPath_;
    std::string zipRecoveryExtractPath_;
    std::string zipRecoveryJobId_; // nonempty only if relocation needs retry
    unsigned zipRecoveryPartCount_ = 1;
    bool persistPendingZipRecovery();
    bool savedZipMode_ = false;
    unsigned savedZipPartCount_ = 1;
    std::string savedZipPath_;
    std::string savedZipTarget_;
    std::string savedZipInfoPath_;
     int workerSavedZipMain();

    std::atomic<int> state_{static_cast<int>(InstallStatus::State::Idle)};
    std::atomic<uint64_t> current_{0};
    std::atomic<uint64_t> total_{0};
    // Main-thread preflight/result metadata; no worker writes it.
    uint64_t preflightRequired_=0, preflightFree_=0, preflightFinalEstimate_=0;
    bool preflightTemporary_=false;
    std::atomic<uint64_t> speed_{0};
    std::atomic<bool> workerDone_{true};
    uint64_t nextRecoveryPollUs_ = 0; // main-thread only
    uint64_t nextSpaceRecoveryPollUs_ = 0;
    bool queuedResumeCapacityDenied_ = false;
    bool pausedDownloadSpaceAvailable(const DownloadJob& job) const;
    void cancelImpl();
    bool pauseDownloadImpl();
    bool resumeDownloadImpl(bool automatic);
    std::atomic<bool> liveAreaOk_{false};
    std::atomic<uint64_t> resultShownAtMs_{0};

    char message_[384] = {};
    char fileName_[256] = {};
    char stage_[64] = {};
    char installPath_[256] = {};
    char titleId_[32] = {};

    static int workerEntry(SceSize args, void* argp);
    int workerMain();

    static int keepAwakeEntry(SceSize args, void* argp);
    void startKeepAwakeThread();
    void stopKeepAwakeThread();

    /** Block PS button (+ soft power-off menu) while a job is running so the user
     *  cannot exit to LiveArea mid-download/extract. Always unlocked on finish. */
    bool tryLockShell();
    void lockShellDuringJob();
    void unlockShellDuringJob();

    void setMessage(const char* text);
    void setFileName(const char* text);
    void setStage(const char* text);
    void setInstallPath(const char* text);
    void setTitleId(const char* text);
    void setState(InstallStatus::State state, const char* message);
    void maybeAutoAcknowledgeResult();
};

} // namespace psvitaalive
