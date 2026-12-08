#pragma once
#include "ui/community_comment_feed.hpp"

#include "ui/catalog_sort_order.hpp"
#include "network/beta_download_capture.hpp"
#include "ui/ui_types.hpp"
#include "ui/image_cache.hpp"
#include "ui/search_keyboard.hpp"
#include "ui/loading_input_policy.hpp"
#include "ui/navigation_focus.hpp"
#include "ui/storage_layout.hpp"
#include "ui/deletion_eta.hpp"
#include "installer/app_settings.hpp"
#include "installer/install_controller.hpp"
#include "installer/queue_history.hpp"
#include "installer/queue_recovery.hpp"
#include "installer/plugin_detector.hpp"
#include "storage/storage_maintenance.hpp"
#include "storage/installed_data_manager.hpp"
#include "ui/install_failure_presentation.hpp"
#include "update/update_checker.hpp"

#include <vita2d.h>
#include "ui/ui_font.hpp"
#include "ui/detail_wrap_cache.hpp"
#include "ui/detail_expanded_layout.hpp"
#include "network/community_preview.hpp"
#include "network/community_sticker_cache.hpp"
#include "ui/community_sticker_grid.hpp"
#include "ui/community_comment_layout.hpp"
#include <psp2/io/stat.h>
#include <psp2/touch.h>
#include <psp2/kernel/threadmgr.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace psvitaalive {
namespace ui {

enum class LocalInstallState {
    Unknown = 0,
    NotInstalled,
    Installed,
    UpdateAvailable,
    /** Present on disk but release identity not proven (nightly/fork/unknown SFO). */
    InstalledUnknown
};

struct LocalInstallInfo {
    LocalInstallState state = LocalInstallState::Unknown;
    std::string installedVersion;
    uint32_t dataRevision = 0; // Last successful Game/Data Files install (0=not recorded)
    const char* installedMount = nullptr; // cached ux0/uma0/imc0/xmc0 for PSP/PS1 only
    bool dataUpdateAvailable = false; // independent of the VPK version
};

class FullCatalogScreen {
public:
    using InstallRequestFn = std::function<bool(const CatalogItem&)>;
    using InstallStatusFn = std::function<std::string()>;
    using InstallCancelFn = std::function<void()>;
    using InstallPauseFn = std::function<bool()>;
    using InstallAcknowledgeFn = std::function<void()>;
    using InstallZipRecoveryFn = std::function<bool(bool keep, std::string& savedPath)>;
    using DeleteSavedZipFn = std::function<bool(const std::string& appId,
        const std::string& titleId, const std::string& archivePath)>;
    using CatalogChangeFn = std::function<bool(CatalogType, CatalogType, std::vector<CatalogItem>&)>;
    using SearchRequestFn = std::function<void(const std::string&)>;
    using LinkActionFn = std::function<bool(const CatalogItem&, const CatalogLink&)>;
    struct SavedZipOption {
        std::string fileName;
        std::string archivePath;
        unsigned partCount = 1;
    };
    using SavedZipListFn = std::function<std::vector<SavedZipOption>(const CatalogItem&)>;
    using SavedZipRetryFn = std::function<bool(const CatalogItem&, const std::string&)>;

    FullCatalogScreen();
    ~FullCatalogScreen();
    bool init();
    void shutdown();
    /** Nonblocking: request a one-off refresh after a user download/install completes. */
    void requestUx0SpaceRefresh();
    bool showAdmissionSpaceWarning(const std::string& name,const std::string& file,
        const std::string& mount,uint64_t required,uint64_t free,uint64_t finalEstimate,bool temporary,
        CatalogType catalog,const std::string& appId,const std::string& titleId);
    void setInstallSpaceNotice(const ::psvitaalive::InstallStatus& status) {
        installSpaceRequired_=status.spaceRequired; installSpaceFree_=status.spaceFree;
        installSpaceEstimate_=status.spaceFinalEstimate; installSpaceTemporary_=status.spaceTemporary;
    }
    bool updateAndDraw();
    void beginCatalogLoadMeasurement(uint64_t beganUs=0);
    void finishInitialCatalogInput() { startupCatalogInputPending_ = false; }

    void setInstallCallbacks(InstallRequestFn requestInstall, InstallStatusFn statusText);
    void setInstallCancelCallback(InstallCancelFn callback);
    void setInstallPauseCallbacks(InstallPauseFn pause, InstallPauseFn resume) {
        installPause_ = std::move(pause); installResume_ = std::move(resume);
    }
    void setStorageBusyCallback(std::function<bool()> callback) { storageInstallerBusy_ = std::move(callback); }
    void setInstalledDataProtectionCallbacks(std::function<bool()> acquire, std::function<void()> release) {
        installedDataAcquireProtection_ = std::move(acquire);
        installedDataReleaseProtection_ = std::move(release);
    }
    using StorageAppDisplayFn = std::function<bool(const std::string&, const std::string&,
                                                   std::string&, std::string&)>;
    void setStorageAppDisplayCallback(StorageAppDisplayFn callback) {
        storageAppDisplay_ = std::move(callback);
    }
    void setBetaDownloadTrialCallbacks(std::function<void(bool)> enable, std::function<::psvitaalive::beta_download::Completion()> peek,
                                      std::function<void(const std::string&)> ack) {
        betaDownloadTrialEnable_=std::move(enable);
        betaDownloadTrialPeek_=std::move(peek);
        betaDownloadTrialAck_=std::move(ack);
    }
    void setInstallAcknowledgeCallback(InstallAcknowledgeFn callback);
    void setInstallZipRecoveryCallback(InstallZipRecoveryFn callback) { installZipRecovery_ = callback; }
    void setDeleteSavedZipCallback(DeleteSavedZipFn callback) { deleteSavedZip_ = callback; }
    void setCatalogChangeCallback(CatalogChangeFn callback);
    void setCatalogActionBlockCallback(std::function<bool()> callback) {
        catalogActionBlocked_ = std::move(callback);
    }
    bool guardCatalogAction();
    bool catalogWorkExcluded() const;
    void showCatalogSyncToast(const std::string& message);
    void setSearchCallback(SearchRequestFn callback);
    /** Native vita2d QWERTY search and ZIP path entry (no Sony IME). */
    void completeSearch(const std::string& query);
    void openSearchKeyboard(const std::string& query);
    bool keyboardVisible() const { return keyboard_.active(); }
    bool promptTextBlocking(const std::string& initial, const std::string& title,
                            std::string& output);
    void setLinkActionCallback(LinkActionFn callback);
    // Experimental queue integration. Session and status are main-thread-owned.
    using QueueGroupFn = std::function<int(const CatalogItem&,const std::vector<CatalogLink>&,::psvitaalive::queue::UpdateKind)>;
    enum class QueueAction { Cancel, Pause, Resume, KeepZip, DeleteZip, RetrySpace, CloseReport, RestoreRecovery, DiscardRecovery, ToggleGlobalPause };
    using QueueActionFn = std::function<bool(QueueAction,uint64_t)>;
    void setQueueCallbacks(const ::psvitaalive::queue::Session* session, QueueGroupFn group, QueueActionFn action);
    void setQueueHistory(const ::psvitaalive::queue::History* history) { queueHistory_=history; }
    void setQueueRecovery(const ::psvitaalive::queue::Recovery* recovery) { queueRecovery_=recovery; }
    bool queueRecoveryItem(const ::psvitaalive::queue::RecoveryEntry& record,CatalogItem& out) const;
    void setQueueFrame(bool protectedSession,bool report,const ::psvitaalive::InstallStatus& status,
                       bool waitingSpace,bool invariantBlocked,bool waitingNetwork=false,
                       bool globalPaused=false,bool pauseTransition=false);
    void queueAccepted(uint64_t id,bool first);
    void queueJobSettled(const ::psvitaalive::queue::Job& job,bool dataReceiptOk=true);
    bool queueExternalReady() const;
    bool queueActive() const { return queueProtected_; }
    /** True only after the Install All queue passed its ONE combined ux0 preflight. */
    bool installAllSpaceApproved() const;
    void setSavedZipCallbacks(SavedZipListFn list, SavedZipRetryFn retry) {
        savedZipList_ = std::move(list); savedZipRetry_ = std::move(retry);
        savedZipProbeAtUs_ = 0;
    }
    void setImageCache(ImageCache* cache);
    /** Free catalog icons/covers/screenshots before starting a heavy install worker. UI thread only. */
    void prepareForHeavyWork();
    void setInstallDisplayItem(const CatalogItem& item);
    void clearInstallDisplayItem();
    void setCatalogItems(std::vector<CatalogItem> items);
    void setActiveCatalog(CatalogType catalog);
    CatalogType activeCatalog() const { return state_.catalog; }
    bool hasUnfilteredCatalogItems() const { return !allItems_.empty(); }
    /** Refresh the active catalog without losing user selection, search or scroll. */
    void refreshCatalogItems(std::vector<CatalogItem> items);
    void setCatalogLoading(bool loading, const std::string& label, uint64_t current, uint64_t total, const std::string& message);
    /** Thin theme-colored progress rule under the existing catalog tabs. */
    void setCatalogSyncProgress(bool active, float progress, bool indeterminate = false);
    void setCatalogError(const std::string& error);
    void showToast(const std::string& message, uint64_t durationMs = 2600);
    // Queue the Archive.org warning. It opens only when startup/install
    // modals are no longer visible, never over an error/recovery dialog.
    void queueArchiveServiceWarning(bool fromDownload);
    void openArchiveServiceWarningIfReady();
    void setAppSettings(const ::psvitaalive::AppSettingsData& settings);
    void setPluginStatus(const ::psvitaalive::PluginStatus& plugins);
    using SettingsSaveFn = std::function<void(const ::psvitaalive::AppSettingsData&)>;
    void setSettingsSaveCallback(SettingsSaveFn callback);
    void openSettings();
    void closeSettings(bool save);
    /** Fetch news.txt after startup. Non-blocking failure. */
    void runNewsCheck(bool forceShow);
    bool isNewsVisible() const { return newsVisible_; }
    bool isNewsCheckDone() const { return newsCheckedOnce_; }
    /** First-run color theme picker (before News). */
    void openThemeSetupIfNeeded();
    void openThemePicker();
    bool isThemeSetupVisible() const { return themeSetupVisible_; }
    bool isEssentialPluginsVisible() const { return essentialPluginsModal_; }
    bool isEssentialPluginsInstalling() const { return essentialInstallRunning_; }
    bool essentialPluginsPromptDone() const { return essentialPluginsPromptDone_; }
    bool isPluginRebootModal() const { return pluginRebootModal_; }
    /** After theme + news: offer missing kubridge / fd_fix / libshacccg if needed. */
    void tryShowEssentialPluginsPrompt();
    // outcome: 0 = progress, 1 = success, 2 = error
    void setInstallProgress(bool active, uint64_t current, uint64_t total, uint64_t bytesPerSecond,
                            const std::string& stage, const std::string& fileName,
                            const std::string& message,
                            int outcome = 0,
                            bool liveAreaOk = false,
                            const std::string& installPath = std::string(),
                            const std::string& titleId = std::string(),
                            uint64_t resultAutoCloseRemainingMs = 0,
                            bool needsReboot = false,
                            bool zipRecoveryAvailable = false,
                            const std::string& zipRecoveryPath = std::string(),
                            const std::string& zipRecoveryExtractPath = std::string(),
                            bool zipRecoveryMayBeCorrupt = false,
                            bool archiveSourceUnavailable = false,
                            bool pauseSupported = false);

private:
    UiState state_;
    std::vector<CatalogItem> allItems_;
    std::vector<CatalogItem> items_; // existing filtered view (RAM optimization deferred)
    // One obsolete snapshot at most; drain its strings over subsequent frames.
    std::vector<CatalogItem> retiredCatalogItems_;
    std::vector<CatalogItem> retiredFilteredItems_;
    uint64_t catalogHandoffAtUs_ = 0;
    uint64_t catalogSlowFrameLogAtUs_ = 0;
    // Keep the class layout identical in regular and measured artifacts.
    uint64_t catalogLoadBeganUs_ = 0;
    uint64_t catalogLoadPreviousFrameUs_ = 0;
    uint64_t catalogLoadWorstFrameUs_ = 0;
    bool catalogLoadGridDrawn_ = false;
    bool catalogLoadCoverDrawn_ = false;
    bool catalogLoadGridThisFrame_ = false;
    bool catalogLoadCoverThisFrame_ = false;
    void reportCatalogLoadPresentation();
    enum class ContentFilter {
        All, Installed, Updates, Unrecognized, DataOrGame, Dlc, Category, Genre, Order, Heading
    };
    struct FilterOption {
        ContentFilter mode;
        const char* category;
        const char* labelKey;
        CatalogOrder order=CatalogOrder::Default;
    };
    /** Browsing without search/filter reuses allItems_, avoiding a second list. */
    const std::vector<CatalogItem>& catalogView() const {
        return (searchQuery_.empty() && filterMode_ == ContentFilter::All) ? allItems_ : items_;
    }
    void rebuildFilteredItems();
    bool isInstallStateFilter() const;
    void advanceInstallFilterScan();
    bool itemMatchesCurrentFilter(const CatalogItem& item);
    bool clearCatalogFilters();
    void applyContentFilter(ContentFilter mode, const char* category = "");
    void chooseCatalogOrder(CatalogOrder order);
    void applyCatalogOrder(CatalogOrder order);
    void sortCatalogOrder();
    bool filterOptionSelected(const FilterOption&) const;
    bool canShowFilterButton() const;
    const FilterOption* filterOptionsForCatalog(int& count) const;
    void openFilterMenu();
    void closeFilterMenu();
    void moveFilterFocus(int dx,int dy);
    void selectFilterOption(int index);
    const char* filterOptionLabel(const FilterOption& option) const;
    void drawFilterOverlay();
    InstallRequestFn installRequest_;
    InstallStatusFn installStatusText_;
    InstallCancelFn installCancel_;
    InstallPauseFn installPause_;
    InstallPauseFn installResume_;
    InstallAcknowledgeFn installAcknowledge_;
    InstallZipRecoveryFn installZipRecovery_;
    DeleteSavedZipFn deleteSavedZip_;
    CatalogChangeFn catalogChange_;
    std::function<bool()> catalogActionBlocked_;
    SearchRequestFn searchRequest_;
    LinkActionFn linkAction_;
    const ::psvitaalive::queue::Session* queueSession_=nullptr;
    const ::psvitaalive::queue::History* queueHistory_=nullptr;
    const ::psvitaalive::queue::Recovery* queueRecovery_=nullptr;
    bool queueRecoveryVisible_=false;
    bool queueHistoryMode() const { return queueHistory_ && !queueProtected_ && !queueReport_; }
    bool queueRecoveryMode() const { return queueHistoryMode() && queueRecovery_ && queueRecoveryVisible_ && !queueRecovery_->entries().empty(); }
    void toggleQueueRecovery();
    QueueGroupFn queueGroup_;
    QueueActionFn queueAction_;
    ::psvitaalive::InstallStatus queueStatus_;
    uint64_t queueTimingSeconds(uint64_t id) const {
        const auto* job=queueSession_?queueSession_->find(id):nullptr;
        return job?job->activeTimeUs/1000000ULL:0;
    }
    uint64_t queuePauseTouchJob_=0;
    bool queueProtected_=false,queueReport_=false,queueVisible_=false,queueDetail_=false;
    bool queueWaitingSpace_=false,queueInvariantBlocked_=false,queueConfirmCancel_=false;
    bool queueWaitingNetwork_=false,queueGlobalPaused_=false,queuePauseTransition_=false;
    uint64_t queuePauseInputAfterUs_=0;
    bool queueAwaitRelease_=false,queueTouchDown_=false,queueTouchAwaitRelease_=false;
    bool queueStorageReturn_=false;
    QueueAction queueConfirmAction_=QueueAction::Cancel;
    uint64_t queueConfirmId_=0;
    int queueTouchLastY_=0;
    bool queueTouchMoved_=false;
    uint64_t panelRevealUs_=0;
    bool panelRevealTouchAwaitRelease_=false;
    void beginPanelReveal();
    bool panelRevealActive() const;
    void finishPanelFrame();
    QueueVerticalNavigation queueVerticalNavigation_;
    uint64_t queueSelectedId_=0;
    uint64_t queueImageDecodeAfterUs_=0,queueScreenshotUploadAfterUs_=0;
    bool queuePassiveRead_=false;
    std::vector<std::string> historyIconUrls_;
    std::unordered_set<std::string> historyFailedIconPaths_;
    void refreshQueueHistoryIcons();
    void drawHistoryIcon(size_t index,int x,int y,int size);
    bool prepareHistoryIcon(size_t index);
    bool queueStorageContended() const;
    void refreshVisibleQueueInstallStatus();
    uint64_t queueInstallProbeAfterUs_=0;
    std::vector<uint64_t> queueDisplayIds_,queuePreviousDisplayIds_;
    uint64_t queueDisplayGeneration_=0,queueReorderUs_=0;
    int queuePreviousScroll_=0;
    void syncQueueDisplay(bool allowAnimation=true);
    bool queueReorderActive() const;
    int queueDisplayRowY(int index) const;
    // Visual-only feedback. Store a cache key, never a borrowed GPU pointer.
    uint64_t queueArrivalUs_=0;
    bool queueArrivalFromDetail_=false;
    std::string queueArrivalIconPath_;
    void drawQueueArrival();
    static constexpr int kQueueRows=3, kQueueRowTop=79, kQueueRowPitch=118, kQueueRowHeight=108;
    static constexpr int kQueueStepRows=2, kQueueStepTop=287, kQueueStepPitch=80, kQueueStepHeight=74;
    int queueScroll_=0,queueStepScroll_=0,queueTouchX_=0,queueTouchY_=0;
    int queueStepFocus_=0;
    uint64_t queueReportSendingJob_=0;
    size_t queueReportSendingStep_=0;
    std::vector<std::pair<uint64_t,size_t>> queueReportedSteps_;
    bool queueStepReported(uint64_t job,size_t step) const;
    bool canReportQueueStep(const ::psvitaalive::queue::Job& job,size_t step) const;
    void openQueueJobDetail();
    void moveQueueStepFocus(int delta);
    void sendQueueStepReport(uint64_t job,size_t step);
    const ::psvitaalive::queue::Job* queuedJobFor(const CatalogItem& item) const;
    const char* queueJobLabel(const ::psvitaalive::queue::Job& job) const;
    void openQueue(uint64_t id=0,bool detail=false);
    void closeQueue();
    void drawQueueChip();
    struct UpdateRow {
        size_t index=0;
        ::psvitaalive::queue::UpdateKind kind=::psvitaalive::queue::UpdateKind::None;
        std::string localVersion;
        uint32_t localDr=0;
    };
    std::vector<UpdateRow> updateRows_, updateScanRows_;
    std::unordered_set<std::string> updateInstalledIds_;
    std::unordered_set<size_t> updateSelected_;
    std::vector<size_t> updateBatch_;
    size_t updateBatchNext_=0, updateScanNext_=0;
    unsigned updateBatchAccepted_=0,updateBatchSkipped_=0;
    uint64_t updateScanAfterUs_=0,updateBatchAfterUs_=0;
    bool updateScanDirty_=true,updateScanDirReady_=false,updateCenterVisible_=false;
    bool updateScanActive_=false; // only while a scan is actually underway
    bool updateTouchDown_=false,updateTouchMoved_=false,updateTouchAwaitRelease_=false;
    int updateTouchX_=0,updateTouchY_=0,updateFocus_=0,updateScroll_=0;
    QueueVerticalNavigation updateNavigation_;
    int updateCount() const;
    bool updateScanning() const;
    bool updateChipVisible() const;
    bool updateBatchAllowed(bool all) const;
    void prepareUpdateIcons();
    void resetUpdateScan(bool clearRows);
    void advanceUpdateScan();
    void drawUpdateChip();
    void openUpdateCenter();
    void closeUpdateCenter();
    void handleUpdateInput(uint32_t pressed,uint32_t held);
    void handleUpdateTouch(const SceTouchData& touch);
    void moveUpdateFocus(int delta);
    void activateUpdateRow();
    void openUpdateApp();
    void startUpdateBatch(bool all);
    void advanceUpdateBatch();
    ::psvitaalive::queue::UpdateKind classifyUpdate(const CatalogItem&,const LocalInstallInfo&) const;
    bool buildUpdateLinks(const CatalogItem&,::psvitaalive::queue::UpdateKind,std::vector<CatalogLink>&) const;
    void drawQueueScreen(bool updateView=false);
    void handleQueueInput(uint32_t pressed, uint32_t heldButtons);
    void handleQueueTouch(const SceTouchData& touch);
    void queueCommand(QueueAction action);
    void queueMove(int delta);
    bool queuePauseAvailable() const;
    bool queueResumeSelected() const;
    bool queueGlobalPauseAvailable() const;
    bool queueCancelAvailable() const;
    void openQueueStorage();
    SavedZipListFn savedZipList_;
    SavedZipRetryFn savedZipRetry_;
    std::string savedZipProbeKey_;
    uint64_t savedZipProbeAtUs_ = 0;
    std::vector<SavedZipOption> savedZipProbeResult_;
    bool savedZipActionVisible_ = false;
    bool savedZipActionAwaitRelease_ = false;
    bool savedZipActionDeleteConfirm_ = false;
    int savedZipActionFocus_ = 0; // retry, delete, cancel
    std::string savedZipActionAppId_, savedZipActionTitleId_;
    std::string savedZipActionPath_, savedZipActionName_;
    unsigned savedZipActionParts_ = 1;
    void resolveSavedZipAction(int action);
    void drawSavedZipActionOverlay();
    const std::vector<SavedZipOption>& savedZipsFor(const CatalogItem& item);
    bool hasSavedZipFor(const CatalogItem& item);
    int savedZipCountFor(const CatalogItem& item);
    int savedZipBlockHeight(const CatalogItem& item);
    ImageCache* imageCache_ = nullptr;
    ::psvitaalive::ui::UiFont font_;
    mutable DetailWrapCache detailWrapCache_;
    DetailGalleryState gallery_{};
    std::string galleryItemId_;
    bool galleryGesture_=false,galleryGestureBlocked_=false,galleryModalTouch_=false;
    int galleryGestureAxis_=0,galleryTouchX_=0,galleryTouchY_=0,galleryTouchLastX_=0;
    void updateGalleryFocus();
    DetailGalleryRect galleryPreview(const CatalogItem& item,int scroll);
    void changeGallery(int target);
    void openGalleryViewer();
    bool handleGalleryTap(int x,int y);
    void drawGallery(const CatalogItem& item,DetailGalleryRect rect,int clipTop,int clipBottom);
    void drawGalleryImages(const CatalogItem& item,DetailGalleryRect rect,int clipTop,int clipBottom,bool slide);
    void drawGalleryViewer();
    void drawCompactCatalogCard(const CatalogItem& item,int index,int x,int y,int w,int h,bool focus,int clipL,int clipT,int clipR,int clipB);

    /** Full-screen splash while catalogs download/load at startup (app0:ui/catalog_loading.png). */
    vita2d_texture* catalogLoadingTex_ = nullptr;
    /** Monochrome splash for non-brand theme tinting. */
    vita2d_texture* catalogLoadingMonoTex_ = nullptr;
    /** Header brand image (app0:ui/PSVitaAlive_Store_logo_text.png). */
    vita2d_texture* headerLogoTex_ = nullptr;
    /** Monochrome header logo for non-brand theme tinting. */
    vita2d_texture* headerLogoMonoTex_ = nullptr;
    vita2d_texture* headerAccountTex_ = nullptr;
    /** 1 = show splash, animates to 0 when catalog load ends. */
    float catalogSplashAlpha_ = 0.f;
    bool ready_ = false;

    std::string searchQuery_;
    SearchKeyboard keyboard_;
    ContentFilter filterMode_ = ContentFilter::All;
    CatalogOrder catalogOrder_=CatalogOrder::Default, pendingCatalogOrder_=CatalogOrder::Default;
    bool catalogRankingRequested_=false;
    const char* filterCategory_ = ""; // points into compiled-in menu table (no allocation)
    size_t installFilterScanNext_ = 0; // status filters scan progressively
    bool filterModalOpen_ = false;
    int filterFocus_ = 0;
    int filterScrollRow_ = 0;
    float filterVisualScroll_ = 0.f;

    bool catalogLoading_ = false;
    bool startupCatalogInputPending_ = true;
    LoadingInputGate loadingInputGate_;
    std::unordered_map<std::string, LocalInstallInfo> installStatusCache_;
    // Install results awaiting one badge refresh after the result overlay closes.
    std::vector<std::string> pendingInstallStatusRefreshIds_;
    bool pendingGameInstallRefresh_ = false; // PSP/PS1 installs may not supply a Title ID
    std::string catalogLoadingLabel_;
    std::string catalogLoadingMessage_;
    uint64_t catalogLoadingCurrent_ = 0;
    uint64_t catalogLoadingTotal_ = 0;
    // Do not touch ux0:app while catalogs/splash are settling.
    uint64_t installStatusWarmupUntilMs_ = 0;
    std::string catalogError_;

    bool installProgressActive_ = false;
    /** After Plugin install(s): force reboot dialog (blocks LiveArea exit). */
    bool pluginRebootModal_ = false;
    // Confirmation for a single catalog Plugin link (independent of Install All).
    bool pluginChoiceModal_ = false;
    bool pluginChoiceWasInstalled_ = false; // installed does not establish version
    bool pluginChoiceAwaitRelease_ = false; // prevent held X/O from activating underlying UI
    int pluginChoiceItemIndex_ = -1;
    int pluginChoiceLinkIndex_ = -1;
    int pluginChoiceFocus_ = 0; // 0 Install, 1 Skip
    // Only catalog Plugin links use these read-only compatibility notices.
    std::vector<std::string> pluginChoiceConflicts_;
    int pluginChoiceScrollLine_ = 0;
    int pluginChoiceMaxScrollLine_ = 0;

    bool archiveWarningVisible_ = false;
    bool archiveWarningPending_ = false;
    bool archiveWarningDownload_ = false;
    // QR/Web handoff: only the displayed symbol occupies VRAM.
    bool webQrVisible_ = false;
    bool webQrFromSpaceWarning_ = false;
    bool webQrDiscord_ = false; // Same offline QR overlay with Discord colors.
    std::string webQrUrl_;
    std::string webQrPath_;
    vita2d_texture* webQrTexture_ = nullptr;
    struct WebQrHelpLine {
        std::string text;
        bool heading = false;
        int advance = 22; // vertical line advance, already wrapped for the right pane
    };
    std::vector<WebQrHelpLine> webQrHelpLines_;
    std::vector<std::string> webQrUrlLines_;
    int webQrHelpScroll_ = 0;
    int webQrHelpMaxScroll_ = 0;
    int webQrUrlScrollLine_ = 0;
    /** True only after an Install All plugin job actually completes successfully. */
    bool installAllPluginInstalled_ = false;
    /** Install All summary owns its reboot button when a plugin succeeds. */
    bool installAllRebootPending_ = false;

    // Startup: recommend missing critical plugins (kubridge, fd_fix, libshacccg)
    bool essentialPluginsModal_ = false;
    bool essentialPluginsPromptDone_ = false;
    int essentialPluginsFocus_ = 0; // 0 = Install, 1 = Remind later

    // First PSP/PS1 download: install method wizard (once).
    bool pspSetupModal_ = false;
    int pspSetupFocus_ = 0; // 0 LiveArea, 1 Adrenaline, 2 Folder, 3 ISO, 4 ux0, 5 uma0, 6 Confirm, 7 Cancel
    ::psvitaalive::PspTarget pspSetupTarget_ = ::psvitaalive::PspTarget::Adrenaline;
    ::psvitaalive::PspMediaFormat pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Folder;
    ::psvitaalive::PspStorage pspSetupStorage_ = ::psvitaalive::PspStorage::Ux0;
    bool pspSetupPendingInstallAll_ = false;
    int pspSetupPendingItemIndex_ = -1;
    int pspSetupPendingLinkIndex_ = -1; // index into item.linkDetails
    struct EssentialPluginSpec {
        std::string name;
        std::string desc;
        std::string url;
        std::string extractPath;
        std::string section; // "*KERNEL" or "none"
        std::string line;    // config line / dest basename hint
        std::vector<std::string> checkPaths;
    };
    std::vector<EssentialPluginSpec> essentialMissing_;
    std::vector<EssentialPluginSpec> essentialInstallQueue_;
    size_t essentialInstallIndex_ = 0;
    bool essentialInstallRunning_ = false;
    int essentialInstallLastOutcome_ = -1;

    uint64_t installProgressCurrent_ = 0;
    uint64_t installProgressTotal_ = 0;
    uint64_t installProgressSpeed_ = 0;
    bool installPauseSupported_ = false;
    // UI-only clock for indeterminate Promoter phases (elapsed, not guessed ETA).
    uint64_t installPhaseStartedUs_ = 0;
    std::string installProgressStage_;
    std::string installProgressFile_;
    std::string installDisplayName_, installDisplayId_, installDisplayUrl_;
    vita2d_texture* installDisplayTexture_ = nullptr;
    std::string installProgressMessage_;
    struct SpaceWarningWebTarget {
        CatalogType catalog=CatalogType::Homebrew;
        CatalogItem item;
        bool available=false;
    };
    SpaceWarningWebTarget admissionSpaceWeb_,installAllSpaceWeb_,installResultSpaceWeb_;
    SpaceWarningWebTarget makeSpaceWarningWebTarget(CatalogType catalog,const CatalogItem& item) const;
    const SpaceWarningWebTarget* spaceWarningWebTarget() const;
    void openSpaceWarningWeb();
    void handleWebQrNavigation(uint32_t pressed,uint32_t nav);
    struct AdmissionSpaceNotice {
        std::string name,file,mount;
        uint64_t required=0,free=0,estimate=0;
        bool temporary=false,visible=false;
    } admissionSpaceNotice_;
    uint64_t installSpaceRequired_=0,installSpaceFree_=0,installSpaceEstimate_=0;
    uint64_t installAllSpaceEstimate_=0;
    bool installSpaceTemporary_=false,installAllSpaceTemporary_=false;
    bool spaceWarningTouchAwaitRelease_=false;
    int spaceWarningMode() const;
    bool spaceWarningStorageAvailable() const;
    void closeSpaceWarning(bool storage);
    void drawAdmissionSpaceWarning();
    void drawSpaceWarningBody(int x,int y,int w,int h,int start,
        uint64_t required,uint64_t free,uint64_t estimate,bool temporary,bool unreadable,
        const std::string& mount,unsigned emphasis);
    int installOutcome_ = 0;
    uint64_t installResultAutoCloseMs_ = 0; // 0 progress, 1 success, 2 error
    bool installLiveAreaOk_ = false;
    // Structured failure source: never infer connectivity from localized text.
    bool installArchiveSourceUnavailable_ = false;
    InstallFailureKind installFailureKind_ = InstallFailureKind::Other;
    bool installFailureNetworkLinked_ = false; // Captured once per failure, not polled per frame.
    std::string installResultPath_;
    std::string installResultTitleId_;
    bool installZipRecoveryAvailable_ = false;
    bool installZipRecoveryMayBeCorrupt_ = false;
    std::string installZipRecoveryPath_;
    std::string installZipRecoveryExtractPath_;

    // Preserves the normal detail position while the temporary link-navigation
    // viewport is active.
    // Snapshot plugin link statuses outside the render loop (indexed by linkDetails).
    std::vector<bool> detailPluginInstalled_;
    // Selected detail Game Files probe (no per-frame filesystem I/O).
    std::string detailGameFilesProbeId_;
    uint64_t detailGameFilesCheckMs_ = 0;
    bool detailGameFilesAppInstalled_ = false;
    bool detailGameFilesMissing_ = false;

    /** One rendered line of the News modal (Markdown-lite). */
    struct NewsDrawLine {
        std::string text;
        float scale = 0.55f;
        unsigned color = 0;
        int indentPx = 0;
        int heightPx = 22;
        bool isHr = false;
        bool isBlank = false;
        bool emphasize = false;
    };

    // News modal state.
    bool newsVisible_ = false;
    bool newsCheckedOnce_ = false;
    int newsFetchAttempts_ = 0;
    bool newsMarkSeenOnClose_ = false;
    std::string newsId_;
    std::string newsTitle_;
    std::string newsBody_;
    std::vector<NewsDrawLine> newsLines_;
    int newsScrollLine_ = 0;
    float visualNewsScroll_ = 0.f;

    // First-run theme setup modal (once, before News).
    bool themeSetupVisible_ = false;
    bool themeSetupChecked_ = false;
    int themeSetupFocus_ = 0;          // 0..Count-1 themes, Count = Save
    int themeSetupScrollRow_ = 0;
    int themeSetupAppliedFocus_ = -1; // last previewed theme index (-1 = none)
    float visualThemeSetupScroll_ = 0.f;

    std::unordered_map<std::string, vita2d_texture*> textures_;
    /** True while install/extract/download work requires catalog media GPU memory. */
    bool mediaTexturesSuspended_ = false;
    std::vector<std::string> textureOrder_;
    /** Freed one frame later so the GPU is done with the previous swap. */
    std::vector<vita2d_texture*> deferredFreeTextures_;
    int catalogSwitchCooldownFrames_ = 0;
    uint64_t lastCatalogSwitchMs_ = 0;
    // Front-touch navigation (works alongside buttons)
    bool touchDown_ = false;
    int touchStartX_ = 0;
    int touchStartY_ = 0;
    int touchLastY_ = 0;
    bool touchMoved_ = false;
    uint64_t touchDownMs_ = 0;
    float touchAccumY_ = 0.f; // residual drag for less-sensitive scroll
    // Image scheduler: physical vertical navigation remains busy even between D-pad repeat steps.
    bool verticalNavHeld_ = false;
    bool imageNavigationCancelIssued_ = false;
    uint64_t imageWorkResumeAfterUs_ = 0;
    // Smooth motion / feedback
    float visualCatalogScroll_ = 0.f;
    float visualDetailScroll_ = 0.f;
    float visualFocusIndex_ = 0.f;
    float detailCrossfade_ = 1.f;
    int detailCrossfadeFrom_ = -1;
    float tabIndicatorX_ = 0.f;
    float tabIndicatorReady_ = 0.f;
    bool catalogSyncActive_ = false;
    bool catalogSyncIndeterminate_ = false;
    float catalogSyncProgress_ = 0.f;
    float contentFade_ = 1.f;
    std::string toastMessage_;
    uint64_t toastExpiresMs_ = 0;
    uint64_t toastShownMs_ = 0;
    uint64_t catalogPriorityToastUntilMs_ = 0;

    NavigationFocus navigationFocus_;
    bool chromeConfirmAwaitRelease_ = false;
    bool chromeNavigationAvailable() const;
    bool chromeFocusVisible(FocusZone zone) const;
    bool handleChromeNavigation(uint32_t pressed, uint32_t nav, uint32_t direct);
    void drawChromeFocus(FocusZone zone, int index, int x, int y, int w, int h) const;
    void handleInput();
    void handleTouch();
    void draw();
    void finishUiFrame();  // in-frame keyboard overlay, then a single buffer swap
    void drawFullCatalog();
    void drawOpeningDetail();
    void drawSplitDetail();
    void drawClosingDetail();
    void drawHeader(int width);
    void drawTabs(int width);
    void drawCatalogPanel(int x, int y, int width, int height, bool splitMode);
    void drawDetailPanel(int x, int y, int width, int height);
    ::psvitaalive::CommunityPreview community_;
    ::psvitaalive::CommunityPage communityCachedPage_;
    std::string communityCachedAppId_;
    uint64_t communityCachedSessionRevision_=0;
    bool communityCachedBeta_=false,communityCachedThisPage_=false;
    uint32_t communityHeldDirections_=0;
    uint64_t communityRepeatAtUs_=0;
    std::function<void(bool)> betaDownloadTrialEnable_;
    std::function<::psvitaalive::beta_download::Completion()> betaDownloadTrialPeek_;
    std::function<void(const std::string&)> betaDownloadTrialAck_;
    bool communityVisible_=false,communityRatings_=false,communityHeaderFocus_=false,communityTouch_=false,communityTouchMoved_=false;
    int communityFocus_=0,communityStars_=10,communityTouchX_=0,communityTouchY_=0;
    bool communityRatingEdited_=false;
    std::string communityName_,communityAppId_,communityIcon_;
    bool communityBetaMode_=false,communityPageRequested_=false,communityStageStatsRequested_=false;
    bool communityPageAuthenticated_=false,communityResumeRatings_=false;
    int communityRow_=0,communityScroll_=0,communityRootRow_=0,communityRootScroll_=0;
    int communityTouchLastY_=0,communityCardsHeight_=0,communityCardsScale_=0;
    float communityRenderScroll_=0, communitySelectionGlow_=1;
    int communityRenderedRow_=-1;
    uint64_t communityFrameUs_=0;
    unsigned communityCardsCount_=0;
    bool communityTouchOnCards_=false;
    struct CommentCard {
        std::string author,body,stickerId;
        std::vector<std::string> authorLines,bodyLines;
        int top=0,height=0;
    };
    std::vector<CommentCard> communityCards_;
    CommunityCommentFeed communityFeed_,communityRootFeed_;
    bool communityReplaceFeed_=false;
    std::string communityReplyRoot_,communityCursor_;
    std::optional<uint32_t> communityPageTotal_;
    std::string communityRootAuthor_,communityRootSnippet_;
    std::string communityCommentDraft_;
    std::vector<std::string> communityDraftLines_;
    int communityDraftAction_=0,communityDraftScroll_=0;
    bool communityDraftPreview_=false,communityDraftConfirmExit_=false,communityDraftValid_=false;
    void clearCommunityDraft();
    void previewCommunityDraft(std::string text);
    void scrollCommunityDraft(int lines);
    void activateCommunityDraftAction(int choice);
    void handleCommunityDraftInput(uint32_t pressed);
    void openCommunityStickers();
    void closeCommunityStickers();
    void tickCommunityStickers();
    void handleCommunityStickerInput(uint32_t pressed);
    void useCommunitySticker(int index);
    void drawCommunityStickerImage(const ::psvitaalive::community_stickers::Entry*, int x,int y,int size,bool fill=false);
    void releaseCommunityStickerTextures();
    ::psvitaalive::community_stickers::Cache communityStickerCache_;
    std::vector<::psvitaalive::community_stickers::Entry> communityStickerOptions_;
    struct StickerTexture {
        std::string url;
        vita2d_texture* texture=nullptr;
        uint64_t lastUse=0;
        ::psvitaalive::community_stickers::ThumbCrop crop{};
    };
    std::array<StickerTexture,::psvitaalive::ui::sticker_grid::maxVisible> communityStickerTextures_{};
    std::array<std::pair<std::string,uint64_t>,::psvitaalive::ui::sticker_grid::maxVisible+4> communityStickerAttempts_{};
    std::string communityDraftSticker_,communityStickerLanguage_;
    unsigned communityStickerGeneration_=0,communityStickerAttemptNext_=0;
    uint64_t communityStickerNextUs_=0;
    int communityStickerFocus_=0;
    float communityStickerTarget_=0,communityStickerOffset_=0;
    bool communityStickerPicker_=false,communityStickerReadRefresh_=false;
    void resetCommunityComments();
    bool canReuseCommunityRoot()const;
    void invalidateCommunityRoot();
    void reloadCommunityPage(const std::string& cursor,std::optional<uint32_t> total={});
    void selectCommunityTab(bool ratings);
    void refreshCommunityView();
    void activateCommunityComment();
    bool loadMoreCommunityComments();
    void collectCommunityComments();
    void activateCommunityFooter(int action);
    const CommunityCommentFeed& communityDisplayPage() const;
    void measureCommunityCards(const CommunityCommentFeed& page);
    void moveCommunityCards(int direction,bool changeSelection);
    void openCommunity(bool ratings);
    void closeCommunity();
    void tickCommunity();
    bool canReadCommentsDuringDownload() const;
    uint64_t communityQueueReadAfter_=0;
    bool communityAccountOnly_=false,communityAccountAutoLink_=false;
    int communityAccountChoice_=0;
    bool communityAccountConfirmSignOut_=false,communityAccountRefreshProfile_=false;
    bool communityAccountConfirmRecovery_=false,communityAccountShowingRecovery_=false;
    bool communityResumeComments_=false;
    bool communityNoticeFocus_=false,communityNoticeView_=false,communityNoticeAnnounced_=false;
    unsigned communityNoticeIndex_=0;
    std::string communityNoticeLabelKey_,communityNoticeLabel_;
    CatalogType communityNoticeLabelCatalog_=CatalogType::Count;
    const std::string& communityNoticeAppLabel(const std::string& id);
    uint64_t communityNoticeSessionRevision_=0;
    void openCommunityNotice();
    void returnFromCommunityNotice();
    const ::psvitaalive::reply_notices::Item* activeCommunityNotice() const;
    void stepCommunityNotice(int direction);
    static std::string communityNoticeSummary(const ::psvitaalive::reply_notices::Batch&);

    int communityCommentAction_=-1; // -1 = cards; 0/1/2/3 = write/previous/next/refresh
    void openCommunityAccount(bool fromComments=false);
    void leaveCommunityAccount();
    void composeCommunityComment();
    void editCommunityDraftText();
    void selectCommunityAccountAction(int choice);
    void drawCommunity();
    void handleCommunityInput(uint32_t pressed);
    void handleCommunityTouch(const SceTouchData& touch);
    void drawCatalogCard(const CatalogItem& item, int index, int x, int y, int width, int height, bool focused, int clipLeft, int clipTop, int clipRight, int clipBottom);
    LocalInstallInfo queryLocalInstall(const CatalogItem& item);
    bool detailNeedsGameFilesNotice(const CatalogItem& item, bool installed);
    void invalidateInstallStatus(const std::string& titleId = {});
    void drawInstallBadge(int x, int y, const LocalInstallInfo& info, bool compact,
                          int clipLeft, int clipTop, int clipRight, int clipBottom);
    void drawScrollFades(int x, int y, int width, int height) const;
    void drawActivePanelFrame(int x, int y, int width, int height) const;
    float focusPulse() const;
    float easeInOut(float t) const;
    void updateAnimations();
    void drawToast() const;
    void drawDetailContent(const CatalogItem& item, int x, int y, int width, int height);
    int detailScreenshotContentOffset(const CatalogItem& item, int panelWidth);
    const std::vector<std::string>& wrapDetailLines(const std::string& text, int contentWidth, bool bullets) const;
    void drawDetailLinks(const CatalogItem& item, int x, int y, int width, int& heightOut);
    void openWebQrModal();
    void openWebQrModal(CatalogType catalog,const CatalogItem& item);
    void openDiscordQrModal();
    void closeWebQrModal();
    void drawWebQrOverlay();
    void scrollWebQrHelp(int direction);
    void drawInstallAllOverlay();
    void drawPluginChoiceOverlay();
    void refreshPluginChoiceConflicts(const CatalogLink& link);
    void resolveIndividualPluginChoice(bool install);
    void installAllAdvancePluginPick(bool install);
    void drawPluginRebootOverlay();
    void drawArchiveServiceOverlay();
    void drawEssentialPluginsOverlay();
    void closeEssentialPluginsPrompt(bool install);
    void drawPspSetupOverlay();
    void openPspSetupWizard(bool forInstallAll, int itemIndex, int linkDetailIndex);
    void closePspSetupWizard(bool confirm);
    bool guardPspPs1SetupOrProceed(bool forInstallAll, int itemIndex, int linkDetailIndex);
    void applyPspLiveAreaPluginGateOrRun(bool forInstallAll, int itemIndex, int linkDetailIndex);
    void kickNextEssentialPluginInstall();
    void essentialPluginsTryAdvanceFromProgress(int outcome);

    enum class PrimaryAction { None, InstallAll, Update, UpdateAll, UpdateData, Open, QueueStatus };
    /** Action is derived from the existing installed-release detector. */
    PrimaryAction primaryActionFor(const CatalogItem& item);
    int preferredVpkDownloadIndex(const CatalogItem& item) const;
    void activatePrimaryAction(const CatalogItem& item);
    void openInstallAllWizard();
    void closeInstallAllWizard(bool cancel);
    void installAllAdvancePick();
    void installAllStartQueue();
    void installAllStartNextStep();
    void installAllFinishReport(bool aborted = false);
    void installAllResolveRecovery(bool keep);
    void installAllSummaryZipChoice(bool keep);
    void installAllTryAdvanceFromProgress(int outcome, bool needsReboot);
    void drawInstallAllSummary();
    bool itemSupportsInstallAll(const CatalogItem& item) const;
    void collectInstallAllOptions(const CatalogItem& item, const char* kind, std::vector<int>& out) const;
    void drawLoadingOverlay();
    void drawDiscordChip();
    void drawNewsOverlay();
    void closeNewsModal(bool markSeen);
    void drawThemeSetupOverlay();
    void closeThemeSetup(bool save);
    void applyThemeSetupFocus();
    bool prepareImageTexture(const std::string& url, const std::string& namespaceName, bool highPriority=false, bool diskOnly=false);
    bool canProbeCatalogCoversDuringDebounce() const;
    void prepareVisibleTextures();
    bool drawImage(const std::string& url, const std::string& namespaceName, int x, int y, int width, int height);
    void drawImageLoadingPlaceholder(const std::string& url, const std::string& namespaceName, int x, int y, int width, int height);
    void releaseTextures();
    void updateMediaTextureSuspension();
    void releaseScreenshotTextures();
    void scheduleTextureFree(vita2d_texture* texture);
    void flushDeferredTextureFrees();
    /** Free off-screen screenshot textures; app/icon textures remain in the bounded LRU. */
    void releaseTexturesNotIn(const std::unordered_set<std::string>& keep);
    void touchTexture(const std::string& path);
    void evictTextureIfNeeded(const std::string& namespaceName);

    void refreshDetailPluginStatus();
    void startOpeningDetail();
    void startClosingDetail();
    void updateTransition();
    void clampCatalogFocus();
    float catalogScrollTarget() const;
    void clampCatalogScroll();
    void clampDetailScroll();
    int detailLinkScrollLimit(const CatalogItem& item, int width, int height);
    void moveDetailFocus(int direction);
    int detailLinkFocusCount(const CatalogItem&);
    void focusDetailLink(int index);
    void exitLinkNavigation();
    int totalRows() const;
    int visibleRowsFull() const;
    int visibleRowsSplit() const;
    int selectedIndex() const;
    float transitionProgress() const;
    bool isTransitioning() const;
    void changeCatalog(int direction);
    void moveCatalogFocus(int direction);
    void moveDetailScroll(int direction);
    void activateFocusedLink();
    void applySearch(const std::string& query);
    void drawSettings();
    void handleSettingsInput(uint32_t pressed, uint32_t nav);
    void cycleSettingsOption(int row, int delta);
    void triggerSelfUpdateAction();
    void pollSelfUpdateProgress();
    static int selfUpdateWorkerEntry(SceSize args, void* argp);

    ::psvitaalive::AppSettingsData settingsEdit_{};
    ::psvitaalive::PluginStatus pluginsStatus_{};
    // Snapshot expensive filesystem-backed plugin checks once when Settings opens.
    bool settingsKubridgeOk_ = false;
    bool settingsRepatchOk_ = false;
    bool settingsFdFixOk_ = false;
    bool settingsLibshacccgOk_ = false;
    SettingsSaveFn settingsSave_;
    int settingsFocus_ = 0;
    UiMode settingsReturnMode_ = UiMode::FULL_CATALOG;
    float settingsEnter_ = 1.f;   // 0..1 open transition
    float settingsFocusY_ = 0.f;  // animated highlight Y
    float settingsScrollY_ = 0.f; // adaptive list scroll (px)
    float settingsInfoScrollY_ = 0.f; // INFO panel text scroll (px)
    float settingsInfoMaxScroll_ = 0.f;

    // Footer UX0 storage management: worker-owned scan/delete, never on render thread.
    std::function<bool()> storageInstallerBusy_;
    StorageAppDisplayFn storageAppDisplay_;
    bool storageVisible_ = false;
    uint64_t storageTransitionUs_ = 0; // shared 200 ms entrance fade
    uint64_t deletionStartedUs_=0, deletionFinishedUs_=0;
    DeletionEta deletionEta_;
    uint64_t storageDeleteTotal_=0; // approximate count from the existing inventory
    std::atomic<uint64_t> storageDeleteDone_{0};
    std::string deletionTimingText(bool measurable,uint64_t done,uint64_t total);
    std::string storageOperationLabel_; // immutable while the storage worker is active
    bool storageConfirm_ = false;
    int storagePendingAction_ = -1; // double-confirm the exact cleanup action
    struct StorageDisplayRow {
        // 0: temporaries, 1: saved ZIP, 2: catalog, 3: images, 4: file
        int kind = 0;
        int itemIndex = -1;
        bool savedZip = false;
    };
    std::vector<StorageDisplayRow> storageRows_;
    int storageFocus_ = 0; // index into storageRows_ (always includes four categories)
    int storageScrollY_ = 0; // pixel scroll, shared by touch and controller
    int storageAction_ = -1; // -1 scan, -2 all, -3 temp, -4 saved ZIP, >=0 file index
    enum class StorageWorkPhase : unsigned { Cleaning, ScanStorage, ResolveZips, ScanInstalled };
    std::atomic<StorageWorkPhase> storageWorkPhase_{StorageWorkPhase::ScanStorage};
    std::atomic<bool> storageWorkerDone_{false};
    std::atomic<bool> storageWorkerOk_{false};
    SceUID storageWorker_ = -1;
    ::psvitaalive::storage::UsageSnapshot storageSnapshot_;
    unsigned storageGameMode_=0,installedDataGameMode_=0;
    ::psvitaalive::storage::InstalledDataSnapshot storageGamesSnapshot_;
    std::vector<::psvitaalive::storage::GameCatalogIdentity> gameStorageCandidates_;
    void closeStorageMenu();
    void openStorageMenu();
    void startStorageOperation(int action);
    void pollStorageOperation();
    void rebuildStorageRows();
    int storageContentHeight() const;
    void clampStorageScroll();
    void ensureStorageFocusVisible();
    void executeStorageSelection();
    void executeStorageAll();
    void drawStorageOverlay();
    static int storageWorkerEntry(SceSize args, void* argp);

    // Installed Game/Data Files inspector: independently managed and NEVER
    // included in transient/ZIP cleanup, with separate explicit consent.
    bool installedDataVisible_ = false;
    bool installedDataFromStorage_ = false;
    bool installedDataDetail_ = false;
    bool installedDataConfirm_ = false;
    bool installedDataShareApproved_ = false; // explicit warning + X confirmation
    std::vector<std::string> installedDataShareLabels_; // cached when confirming
    int installedDataShareScroll_ = 0;
    int installedDataListFocus_ = 0;
    int installedDataScroll_ = 0;
    int installedDataActionFocus_ = 0; // 0 app, 1 Game/Data Files, 2 all
    int installedDataAction_ = -1; // -3 background measure, -2 manual size, -1 discovery, 0..2 delete
    bool installedDataAutoEnabled_ = false;
    bool installedDataAutoClosePending_ = false;
    std::unordered_set<std::string> installedDataAutoAttempted_;
    ::psvitaalive::storage::InstalledDataApp installedDataAutoResult_;
    bool installedDataResultVisible_ = false;
    int installedDataResultAction_ = -1;
    std::atomic<bool> installedDataVpkOk_{false};
    std::atomic<bool> installedDataFilesOk_{false};
    std::atomic<bool> installedDataPreflightFailed_{false};
    ::psvitaalive::storage::InstalledDataOperationProgress installedDataOpProgress_;
    // UI-owned identity captured before deletion starts; worker may replace snapshot.
    std::string installedDataOperationName_, installedDataOperationIcon_, installedDataOperationTitleId_;
    std::vector<std::string> installedDataOperationPaths_;
    vita2d_texture* installedDataOperationLocalIcon_ = nullptr;
    void clearInstalledDataOperationDisplay();
    void drawInstalledDataOperationIdentity(int x,int y,int width);
    std::string installedDataTargetId_;
    std::string installedDataPreferredId_;
    std::string installedDataScanFocusId_; // rescan one incomplete row
    ::psvitaalive::storage::InstalledDataSnapshot installedDataSnapshot_;
    std::vector<::psvitaalive::storage::InstalledDataApp> installedDataCandidates_;
    std::vector<int> installedDataVisibleRows_; // only present packages/data
    // GPU textures newly decoded by this dialog; previously resident catalog
    // icons are NOT owned by the dialog and keep their existing LRU lifetime.
    std::unordered_set<std::string> installedDataIntroducedIconTextures_;
    int installedDataPathScroll_ = 0;
    void rebuildInstalledDataCandidates();
    void rebuildInstalledDataVisibleRows();
    void sortInstalledDataVisibleRows(bool preserveFocus);
    bool installedDataSortPending_=false;
    std::atomic<bool> installedDataWorkerDone_{false};
    std::atomic<bool> installedDataWorkerOk_{false};
    ::psvitaalive::storage::InstalledDataScanProgress installedDataScanProgress_;
    SceUID installedDataWorker_ = -1;
    std::function<bool()> installedDataAcquireProtection_;
    std::function<void()> installedDataReleaseProtection_;
    bool installedDataProtected_ = false;
    void releaseInstalledDataProtection();
    void openInstalledDataMenu(bool fromStorage, const std::string& preferredTitleId);
    void closeInstalledDataMenu();
    void releaseInstalledDataExclusiveTextures();
    void startInstalledDataOperation(int action);
    void pollInstalledDataOperation();
    void startNextInstalledDataAutoMeasure();
    void finishInstalledDataResult();
    void activateInstalledDataSelection();
    void drawInstalledDataOverlay();
    void handleInstalledDataInput(uint32_t pressed, uint32_t nav);
    static int installedDataWorkerEntry(SceSize args, void* argp);

    // Discord error report UI (webhook)
    bool reportConfirmVisible_ = false;
    // User-written feedback from the footer Report chip, isolated from
    // automatic diagnostic reporting and its log-collection pipeline.
    std::string feedbackTitle_;
    std::string feedbackBody_;
    std::vector<std::string> feedbackWrapped_;
    bool feedbackSuggestion_ = false;
    bool feedbackSending_ = false;
    int feedbackFocus_ = 1; // 0 kind, 1 title, 2 description, 3 send, 4 close
    int feedbackKeyboardField_ = 0; // 0 search, 1 title, 2 description
    int feedbackScrollY_ = 0; // Description text inside the right form.
    // Two independent scrollable panes. Visual offsets are interpolated when drawn.
    int feedbackPanel_ = 1; // 0 = guidance (left), 1 = form (right).
    int feedbackInfoScrollY_ = 0;
    int feedbackFormScrollY_ = 0;
    float feedbackInfoVisualY_ = 0.f;
    float feedbackFormVisualY_ = 0.f;
    int feedbackInfoContentH_ = 0;
    std::vector<std::pair<std::string, bool>> feedbackInfoLines_;
    std::vector<std::string> feedbackNoticeLines_;
    std::vector<std::string> feedbackAppNameLines_;
    std::string feedbackAppName_;
    std::string feedbackAppId_;
    std::string feedbackAppTitleId_;
    std::string feedbackAppVersion_;
    void refreshFeedbackGuidance();
    void setFeedbackSuggestion(bool suggestion);
    void clampFeedbackPanelScroll();
    void ensureFeedbackFocusVisible();
    void openFeedbackKeyboard(int field);
    void refreshFeedbackWrap();
    void sendManualFeedbackFromForm();
    void activateFeedbackFocus();
    void clampFeedbackScroll();

    int reportUiState_ = 0;          // 0 idle, 1 sending, 2 sent, 3 failed
    uint64_t reportUiUntilMs_ = 0;
    char reportUiMsg_[48] = {};
    std::string reportTitle_;
    std::string reportContext_;
    std::string reportAppName_;
    std::string reportAppTitleId_;
    std::string reportAppVersion_;
    std::string reportFileName_;
    std::atomic<bool> reportBusy_{false};
    std::atomic<bool> reportDone_{false};
    std::atomic<bool> reportOk_{false};
    char reportResultMsg_[64] = {};
    SceUID reportThread_ = -1;
    static int reportWorkerEntry(SceSize args, void* argp);
    struct ReportTargetOverrides {
        std::string appName, titleId, version, fileName;
    };
    void trySendErrorReport(const std::string& title, const std::string& context,
                            const ReportTargetOverrides* target = nullptr, bool asyncOnly = false);
    void pollReportWorker();
    void drawReportChip();
    void drawReportConfirmOverlay();
    void openReportConfirm();
    void closeReportConfirm();

    // Request Data/Game Files (Discord webhook, detail panel)
    bool dataRequestConfirmVisible_ = false;
    std::atomic<bool> dataRequestBusy_{false};
    std::atomic<bool> dataRequestDone_{false};
    std::atomic<bool> dataRequestOk_{false};
    char dataRequestResultMsg_[64] = {};
    SceUID dataRequestThread_ = -1;
    std::string dataReqName_;
    std::string dataReqTitleId_;
    std::string dataReqVersion_;
    std::string dataReqDate_;
    static int dataRequestWorkerEntry(SceSize args, void* argp);
    void openDataRequestConfirm();
    void closeDataRequestConfirm();
    void drawDataRequestConfirmOverlay();
    void trySendDataRequest();
    void pollDataRequestWorker();
    bool itemEligibleForDataRequest(const CatalogItem& item) const;

    // Install All (VPK + Game Files + Data Files) wizard + sequential queue
    enum class InstallAllPhase {
        Hidden = 0,
        Confirm,
        PickDownload,
        PickGameFiles,
        PickDataFiles,
        PickPlugin,
        SpaceWarning,  // unified pre-download capacity error (no job started)
        Running,
        Summary
    };
    InstallAllPhase installAllPhase_ = InstallAllPhase::Hidden;
    uint64_t installAllRequiredBytes_ = 0;
    uint64_t installAllFreeBytes_ = 0;
    bool installAllSpaceProbeFailed_ = false;
    int installAllFocus_ = 0;              // focus inside current wizard list / buttons
    int installAllItemIndex_ = -1;         // index into catalogView() when wizard opened
    bool installAllRevisionUpdate_ = false; // Confirm VPK + new Game/Data Files
    bool installAllDataOnly_ = false; // No VPK or plugin reinstall
    bool installAllRevisionHasFiles_ = false;
    bool installAllRevisionFilesOk_ = false;
    std::vector<int> installAllOptions_;   // linkDetail indices for current pick phase
    int installAllChosenDownload_ = -1;
    int installAllChosenGameFiles_ = -1;
    int installAllChosenDataFiles_ = -1;
    // Ask about every catalog Plugin link, even when already installed.
    std::vector<int> installAllPluginCandidates_;
    std::vector<bool> installAllPluginCandidateInstalled_;
    std::vector<int> installAllChosenPlugins_;
    size_t installAllPluginPickIndex_ = 0;
    /** Stable app metadata for the active batch if the installed/updates filter changes. */
    CatalogItem installAllJobItem_;
    std::vector<CatalogLink> installAllQueue_;
    std::vector<std::string> installAllQueueLabels_;
    size_t installAllQueueIndex_ = 0;
    int installAllLastOutcome_ = -1;       // edge-detect terminal jobs
    bool installAllWaitingRecovery_ = false;
    bool installAllRecoveryResolved_ = false;
    bool installAllRecoveryAutoAttempted_ = false;
    bool installAllRecoveryAutoFailed_ = false;
    uint64_t installAllRecoveryStartUs_ = 0;
    static constexpr uint64_t INSTALL_ALL_ZIP_KEEP_TIMEOUT_US = 10000000ULL;
    enum class InstallAllResultState { Pending, Completed, Verified, Failed, Kept, Deleted,
                                       Skipped, AlreadyInstalled, Cancelled, NotAttempted };
    struct InstallAllResult {
        std::string name;
        std::string detail;
        std::string failureReason; // never overwritten by ZIP keep/delete decision
        std::string fileName;      // failing stage's file, not current catalog selection
        bool reported = false;
        std::string savedZipPath; // validated persistent manual ZIP path (not displayed message)
        InstallAllResultState state;
        bool autoKept = false;
        bool keepConfirmed = false;
        InstallAllResult(const std::string& n, const std::string& d, InstallAllResultState s)
            : name(n), detail(d), state(s) {}
    };
    std::vector<InstallAllResult> installAllResults_;
    std::vector<size_t> installAllQueueResultIndices_;
    int installAllSummarySelected_ = 0;
    int installAllReportSendingIndex_ = -1;
    uint32_t installAllReportGeneration_ = 0;
    uint32_t installAllReportSendingGeneration_ = 0;
    std::string installAllReportAppName_;
    std::string installAllReportAppVersion_;
    bool installAllSummaryDeleteConfirm_ = false;
    int installAllSummaryDeleteFocus_ = 1; // 0 Delete ZIP, 1 Cancel (safe default)
    std::string installAllReportAppId_;
    std::string installAllReportTitleId_;
    bool installAllFinishedToast_ = false;
    bool canReportInstallAllResult(int index) const;
    void sendInstallAllResultReport(int index);

    // Self-update (GitHub Releases → in-place extract to ux0:app/TITLEID)
    ::psvitaalive::UpdateChecker::Result selfUpdateInfo_{};
    bool selfUpdateChecked_ = false;
    std::atomic<bool> selfUpdateBusy_{false};
    std::atomic<bool> selfUpdateDone_{false};
    std::atomic<bool> selfUpdateOk_{false};
    std::atomic<uint64_t> selfUpdateCur_{0};
    std::atomic<uint64_t> selfUpdateTot_{0};
    char selfUpdateMsg_[160] = {};
    SceUID selfUpdateThread_ = -1;
    bool matchesSearch(const CatalogItem& item, const std::string& query) const;
    void sortItemsByDate(std::vector<CatalogItem>& items) const;
    int detailContentHeight(const CatalogItem& item, int width);
    void wrapText(const std::string& text, int maxChars, std::vector<std::string>& lines) const;
    void drawTextLines(const std::vector<std::string>& lines, int x, int y, int lineHeight, unsigned color, float scale,
                       int startLine, int maxLines, int clipTop, int clipBottom);
    unsigned colorForStatus(const std::string& status) const;
};

} // namespace ui
} // namespace psvitaalive
