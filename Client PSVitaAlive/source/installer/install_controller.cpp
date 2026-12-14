#include "installer/queue_psp_format.hpp"
#include "network/sony_psp_range_policy.hpp"
#include "installer/install_controller.hpp"
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
#include <openssl/rand.h>
#endif
#include "network/parallel_archive_download.hpp"
#include "network/connectivity_state.hpp"
#include "update/installed_release_tracker.hpp"
#include "update/data_revision_tracker.hpp"
#include "localization/localization.hpp"
#include "diagnostic_logger.hpp"
#include <psp2/net/netctl.h>
#include "storage/storage_manager.hpp"
#include "storage/storage_maintenance.hpp"
#include "installer/plugin_detector.hpp"
#include "installer/tai_config_editor.hpp"
#include "storage/storage_manager.hpp"
#include "installer/app_settings.hpp"
#include "installer/install_archive_policy.hpp"
#include "installer/saved_zip_parts.hpp"
#include "installer/zip_recovery_journal.hpp"
#include "installer/install_retry_policy.hpp"
#include "installer/install_space_policy.hpp"
#include "installer/refresh_manager.hpp"
#include "installer/bgdl_client.hpp"
#include "installer/pkg_bgdl_installer.hpp"
#include "installer/license_helper.hpp"
#include "archive/format_detector.hpp"

#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#include <psp2/shellutil.h>

#include <cstring>
#include <algorithm>
#include <cstdlib>


namespace {
// Official PSP/PS1 PKG detection (PKGj-style): not Vita VPK.
bool looksLikePspPs1Pkg(const std::string& linkType, const std::string& contentId, const std::string& fileName) {
    auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string lt = lower(linkType);
    if (lt.find("psp") != std::string::npos || lt.find("ps1") != std::string::npos ||
        lt.find("psx") != std::string::npos) {
        return true;
    }
    const std::string cid = contentId; // keep case for ID tokens
    // PS Vita retail/content IDs use PCS* title IDs (PCSA/PCSB/PCSC/.../PCSG/etc).
    // Never classify those as PSP/PS1: Vita PKGs must stay on the system BGDL path.
    if (cid.find("-PCS") != std::string::npos) return false;
    const char* tags[] = {
        "-NPU", "-NPE", "-NPJ", "-NPH", "-NPG",
        "-ULES", "-ULUS", "-ULJS", "-UCUS", "-UCES", "-UCJS",
        "-NPEZ", "-NPUZ", "-NPJH", "-NPHG", "-NPJG",
    };
    for (const char* tag : tags) {
        if (cid.find(tag) != std::string::npos) return true;
    }
    const std::string fn = lower(fileName);
    if (fn.find("psp") != std::string::npos || fn.find("ps1") != std::string::npos) return true;
    return false;
}

// Vita commercial PKG URLs from Sony/NPS catalogs may end in an opaque CDN token
// rather than ".pkg". content_id is therefore authoritative metadata for routing:
// any Vita PCS* content ID must enter BGDL before DownloadManager sees the URL.
bool looksLikeVitaPkgMetadata(const std::string& contentId, const std::string& zrif) {
    if (!zrif.empty()) return true;
    if (contentId.empty()) return false;
    std::string cid = contentId;
    for (char& c : cid) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (cid.find("-PCS") != std::string::npos) return true;
    return cid.size() >= 3 && cid[0] == 'P' && cid[1] == 'C' && cid[2] == 'S';
}
} // namespace

namespace psvitaalive {
namespace {
/** Parse catalog size strings ("6.0 GB", "512MB", "1234567") to bytes. */
uint64_t parseHumanSizeBytes(const std::string& raw) {
    if (raw.empty()) return 0;
    std::string s;
    s.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t') continue;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        s.push_back(static_cast<char>(c));
    }
    if (s.empty()) return 0;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return 0;
    std::string u = end ? std::string(end) : std::string();
    uint64_t mul = 1;
    if (u.empty() || u == "b" || u == "byte" || u == "bytes") {
        if (v > 0 && u.empty() && s.find('.') == std::string::npos) {
            // pure integer digit string
            uint64_t n = 0;
            for (char c : s) {
                if (c < '0' || c > '9') return 0;
                n = n * 10ULL + static_cast<uint64_t>(c - '0');
            }
            return n;
        }
        mul = 1;
    } else if (u == "k" || u == "kb" || u == "kib") mul = 1024ULL;
    else if (u == "m" || u == "mb" || u == "mib") mul = 1024ULL * 1024ULL;
    else if (u == "g" || u == "gb" || u == "gib") mul = 1024ULL * 1024ULL * 1024ULL;
    else if (u == "t" || u == "tb" || u == "tib") mul = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    else return 0;
    if (v <= 0.0) return 0;
    const double bytes = v * static_cast<double>(mul);
    if (bytes < 1.0) return 0;
    return static_cast<uint64_t>(bytes + 0.5);
}

std::string formatBytesShort(uint64_t b) {
    char o[48];
    const double v = static_cast<double>(b);
    if (b >= 1024ULL * 1024ULL * 1024ULL)
        sceClibSnprintf(o, sizeof(o), "%.2f GB", v / (1024.0 * 1024.0 * 1024.0));
    else if (b >= 1024ULL * 1024ULL)
        sceClibSnprintf(o, sizeof(o), "%.2f MB", v / (1024.0 * 1024.0));
    else if (b >= 1024ULL)
        sceClibSnprintf(o, sizeof(o), "%.2f KB", v / 1024.0);
    else
        sceClibSnprintf(o, sizeof(o), "%llu B", (unsigned long long)b);
    return o;
}


constexpr uint64_t RESULT_AUTO_DISMISS_MS = 8000;

bool looksLikeDamagedZipError(const std::string& e) {
    static const char* needles[] = {
        "CRC", "crc", "compressed data", "data error", "unexpected end",
        "premature", "truncated", "incomplete", "EOCD", "ZIP64",
        "size mismatch after extract", "size mismatch after download"
    };
    for (const char* n : needles) if (e.find(n) != std::string::npos) return true;
    return false;
}

std::string sanitizeRecoveryComponent(const std::string& input, const char* fallback) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char uc : input) {
        const char ch = static_cast<char>(uc);
        if (uc < 32 || ch == '/' || ch == '\\' || ch == ':') {
  if (!out.empty() && out.back() != '_') out.push_back('_');
  continue;
        }
        out.push_back(ch);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    if (out.empty()) out = fallback ? fallback : "unknown";
    if (out.size() > 96) out.resize(96);
    return out;
}

std::string uniqueRecoveryPath(StorageManager& st, const std::string& dir, const std::string& fileName) {
    const std::string safe = sanitizeRecoveryComponent(fileName, "archive.zip");
    std::string candidate = dir + "/" + safe;
    if (!st.exists(candidate) && !st.exists(candidate + ".001") && !st.exists(candidate + ".info.txt")) return candidate;
    const size_t dot = safe.find_last_of('.');
    const std::string stem = (dot == std::string::npos) ? safe : safe.substr(0, dot);
    const std::string ext = (dot == std::string::npos) ? std::string() : safe.substr(dot);
    for (int i = 2; i <= 999; ++i) {
        candidate = dir + "/" + stem + " (" + std::to_string(i) + ")" + ext;
        if (!st.exists(candidate) && !st.exists(candidate + ".001") && !st.exists(candidate + ".info.txt")) return candidate;
    }
    return dir + "/" + stem + "_recovered" + ext;
}
// After extraction succeeds, remove ZIP/ranges and the corresponding sidecar.
// If a deletion fails, the remaining files stay available for manual cleanup.
bool removeSavedZipArchive(const std::string& first, const std::string& info, unsigned parts) {
    if (parts != 1 && parts != 2 && parts != 4 && parts != 6) return false;
    StorageManager st;
    bool ok = true;
    for (unsigned p=0; p<parts; ++p) {
        const std::string path = parts==1 ? first : savedZipPartPath(first,p);
        if (path.empty() || (st.exists(path) && !st.removeFile(path))) ok=false;
    }
    if (ok && st.exists(info)) ok=st.removeFile(info);
    return ok;
}
// A power cut may interrupt moving .001/.002/.003/.004 into manual/.
// The journal is installed before the first move. Finish any remaining
// renames before the regular startup orphan-job purge.
void recoverInterruptedZipMoves() {
    StorageManager st;
    const std::string root=std::string(StorageManager::BASE_DIR)+"/downloads/jobs";
    const SceUID dir=sceIoDopen(root.c_str());
    if (dir<0) return;
    SceIoDirent ent{};
    while (sceIoDread(dir,&ent)>0) {
        const std::string id(ent.d_name);
        if (!SCE_S_ISDIR(ent.d_stat.st_mode) ||
            id.compare(0,4,"job_")!=0 || id.find("..")!=std::string::npos ||
            id.find('/')!=std::string::npos) continue;
        const std::string jobDir=root+"/"+id;
        const std::string marker=jobDir+"/.psva_keep_zip";
        if (!st.exists(marker)) continue;
        std::string data;
        ZipRecoveryTransaction t;
        if (!st.readTextFile(marker,data) ||
            !parseZipRecoveryTransaction(data,jobDir,t)) continue;
        const std::string info=t.base+".info.txt";
        bool complete=true;
        for (unsigned p=0;p<t.parts;++p) {
            const std::string src=p==0?t.source:t.source+".range"+std::to_string(p);
            const std::string dst=t.parts==1?t.base:t.base+".00"+std::to_string(p+1);
            if ((st.fileSize(src)>0)==(st.fileSize(dst)>0)) { complete=false;break; }
        }
        if (!complete) {
            diagnostics::log("[Installer] ambiguous ZIP save transaction kept: "+jobDir);
            continue;
        }
        if (!st.exists(info) && !st.writeTextFile(info,t.info)) continue;
        for (unsigned p=0;p<t.parts;++p) {
            const std::string src=p==0?t.source:t.source+".range"+std::to_string(p);
            const std::string dst=t.parts==1?t.base:t.base+".00"+std::to_string(p+1);
            if (st.fileSize(dst)>0) continue;
            if (!st.rename(src,dst)) { complete=false;break; }
        }
        if (complete) {
            st.removeFile(marker);
            diagnostics::log("[Installer] interrupted ZIP save recovered: "+t.base);
        } else {
            diagnostics::log("[Installer] interrupted ZIP save remains protected: "+jobDir);
        }
    }
    sceIoDclose(dir);
}
}


namespace {


} // namespace


bool isPluginLinkType(const std::string& linkType) {
    std::string lt;
    lt.reserve(linkType.size());
    for (unsigned char c : linkType) lt.push_back(static_cast<char>(std::tolower(c)));
    return lt == "plugin" || lt == "plugins";
}

namespace {
struct InstallRoute {
    bool vitaPkgByMetadata=false;
    bool pkgInstall=false;
    bool pspPs1Adrenaline=false;
    bool wantBgdl=false;
    bool zipExtraction=false;
    bool plugin=false;
    InstallSpaceMode budgetMode=InstallSpaceMode::DirectPackage;
};
InstallRoute classifyInstallRoute(const std::string& url, const std::string& fileName,
                                  const std::string& destination, const std::string& zrif,
                                  const std::string& linkType, const std::string& contentId,
                                  PspTarget target) {
    InstallRoute r;
    r.vitaPkgByMetadata=looksLikeVitaPkgMetadata(contentId,zrif);
    r.pkgInstall=r.vitaPkgByMetadata || BgdlClient::looksLikePkgUrl(url,fileName);
    r.pspPs1Adrenaline=r.pkgInstall && !r.vitaPkgByMetadata &&
        looksLikePspPs1Pkg(linkType,contentId,fileName) && target==PspTarget::Adrenaline;
    r.wantBgdl=r.pkgInstall && !r.pspPs1Adrenaline;
    r.plugin=isPluginLinkType(linkType);
    r.zipExtraction=!r.plugin && !destination.empty() &&
        (isDataOrGameFilesLinkType(linkType) || FormatDetector::extensionOf(fileName)=="zip");
    r.budgetMode=selectInstallSpaceMode(r.wantBgdl,r.zipExtraction,r.plugin);
    return r;
}
bool queueDestinationMount(const std::string& path,queue::Mount& mount) {
    if(path.compare(0,4,"ux0:")==0) { mount=queue::Mount::Ux0; return true; }
    if(path.compare(0,5,"uma0:")==0) { mount=queue::Mount::Uma0; return true; }
    if(path.compare(0,4,"ur0:")==0) { mount=queue::Mount::Ur0; return true; }
    if(path.compare(0,5,"imc0:")==0) { mount=queue::Mount::Imc0; return true; }
    if(path.compare(0,5,"xmc0:")==0) { mount=queue::Mount::Xmc0; return true; }
    return false;
}
} // namespace

std::string basenameFromPathOrUrl(const std::string& s) {
    if (s.empty()) return "plugin.bin";
    size_t q = s.find('?');
    std::string u = (q == std::string::npos) ? s : s.substr(0, q);
    size_t slash = u.find_last_of("/\\");
    std::string name = (slash == std::string::npos) ? u : u.substr(slash + 1);
    if (name.empty()) name = "plugin.bin";
    return name;
}

InstallController::InstallController() : downloads_(http_) {
    std::memset(message_, 0, sizeof(message_));
    std::memset(fileName_, 0, sizeof(fileName_));
    std::memset(stage_, 0, sizeof(stage_));
    std::memset(installPath_, 0, sizeof(installPath_));
    std::memset(titleId_, 0, sizeof(titleId_));
}

InstallController::~InstallController() { shutdown(); }

int InstallController::cleanupStartupDownloads(const StartupCleanupProgressFn& onProgress) {
    // Complete power-loss ZIP renames before the automatic job purge.
    recoverInterruptedZipMoves();
    return downloads_.purgeIncompleteJobs(onProgress);
}

bool InstallController::init() {
    if (http_.isInitialized()) return true;
    settings_ = AppSettings::load();
    const HttpResult result = http_.init();
    if (result != HttpResult::Ok) {
        setState(InstallStatus::State::Failed, http_.lastError().c_str());
        diagnostics::log(std::string("[Installer] HTTP init failed: ") + http_.lastError());
        return false;
    }
    downloads_.setStagingCallback([this](uint64_t bytes,bool reset) {
        if(!queueProtectionActive())return;
        if(reset)queueLiveStaging_.reset(); else queueLiveStaging_.publish(bytes);
    });
    downloads_.setProgressCallback([this](const DownloadProgressEvent& event) {
        if (queueProtectionActive()) {
            queueTransferPausable_.store(event.state==DownloadState::Downloading,std::memory_order_release);
            const uint64_t hint = std::max(event.total, event.downloaded);
            uint64_t old = queueObservedPayload_.load(std::memory_order_relaxed);
            while (hint > old && !queueObservedPayload_.compare_exchange_weak(
                old, hint, std::memory_order_release, std::memory_order_relaxed)) {}
        }
        current_.store(event.downloaded);
        total_.store(event.total);
        speed_.store(event.bytesPerSecond);
        setFileName(event.fileName.c_str());
        const bool paused = event.state == DownloadState::Paused;
        setStage(paused ? "Paused" :
                 (event.state == DownloadState::Verifying ? "Verifying" : "Downloading"));
        state_.store(static_cast<int>(paused ? InstallStatus::State::Paused :
                                     InstallStatus::State::Downloading));
        // Prefer explicit status from DownloadManager (retries); else generic line.
        if (!event.message.empty())
            setMessage(event.message.c_str());
        else
            setMessage(::psvitaalive::L(::psvitaalive::TextId::InstMsgDownloading));
    });
    setStage("Idle");
    setState(InstallStatus::State::Idle, ::psvitaalive::L(::psvitaalive::TextId::InstMsgReady));
    if (settings_.startupPluginDetection) {
        plugins_ = PluginDetector::scan();
        diagnostics::log(std::string("[Installer] plugins: ") + plugins_.detail);
    } else {
        plugins_ = PluginStatus{};
        diagnostics::log("[Startup] plugin detection disabled by config");
    }
    diagnostics::log(std::string("[Installer] settings method=") + AppSettings::toString(settings_.installMethod) +
        " psp=" + AppSettings::toString(settings_.pspTarget) +
        " media=" + AppSettings::toString(settings_.pspMediaFormat));
    if (settings_.startupPluginDetection) {
        if (!plugins_.nonpdrm) diagnostics::log("[Installer] NoNpDrm not detected - licensed Vita PKG installs may fail");
        if (!plugins_.nopspemudrmKern || !plugins_.nopspemudrmUser)
            diagnostics::log("[Installer] NoPspEmuDrm incomplete (missing/commented in config or file absent) - PSP LiveArea blocked; Adrenaline path still works");
    }
    diagnostics::log("[Installer] BGDL deferred until first PKG install request");
    if (sceShellUtilInitEvents(0) >= 0) {
        shellUtilReady_ = true;
        diagnostics::log("[Installer] sceShellUtilInitEvents ok");
    } else {
        shellUtilReady_ = false;
        diagnostics::log("[Installer] sceShellUtilInitEvents failed (PS lock unavailable)");
    }
    startKeepAwakeThread();
    diagnostics::log("[Installer] initialized");
    return true;
}
void InstallController::shutdown() {
    // A protected queue must not release the shell while its worker writes.
    if (!queueProtectionActive()) unlockShellDuringJob();
    if (workerThread_ >= 0) {
        sceKernelWaitThreadEnd(workerThread_, nullptr, nullptr);
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
    }
    queueProtection_.store(false);
    storage::StorageMaintenance::setQueueDownloadProtection(false);
    unlockShellDuringJob();
    stopKeepAwakeThread();
    http_.shutdown();
    activeJobId_.clear();
    activeZipDestination_.clear();
    activeFileName_.clear();
    workerDone_.store(true);
    setState(InstallStatus::State::Idle, ::psvitaalive::L(::psvitaalive::TextId::InstMsgStopped));
    diagnostics::log("[Installer] shutdown");
}

void InstallController::setSettings(const AppSettingsData& s) {
    // Queue routing and worker reads must remain immutable until settlement.
    if (installedDataProtectionActive() || ownsQueuedStep() || queueProtectionActive()) return;
    settings_ = s;
    AppSettings::save(settings_);
    diagnostics::log(std::string("[Installer] settings saved method=") + AppSettings::toString(settings_.installMethod) +
        " psp=" + AppSettings::toString(settings_.pspTarget) +
        " media=" + AppSettings::toString(settings_.pspMediaFormat));
}

bool InstallController::pauseDownload() {
    return !ownsQueuedStep() && pauseDownloadImpl();
}

bool InstallController::pauseDownloadImpl() {
    if (static_cast<InstallStatus::State>(state_.load()) != InstallStatus::State::Downloading ||
        activeBgdlJob_.active || activeJobId_.empty() ||
        workerThread_ < 0 || workerDone_.load(std::memory_order_acquire))
        return false;
    // Cooperative HTTP abort; validated serial and range checkpoints are retained.
    if (!downloads_.pause(activeJobId_)) return false;
    setStage("Pausing");
    setMessage(::psvitaalive::L("INSTALL_PROGRESS_PAUSING"));
    diagnostics::log("[Installer] pause requested job=" + activeJobId_);
    return true;
}

bool InstallController::resumeDownload() {
    return !ownsQueuedStep() && resumeDownloadImpl(false);
}

void InstallController::pollDownloadRecovery() {
    // Never inspect worker-owned job metadata before release/acquire handoff.
    if (static_cast<InstallStatus::State>(state_.load()) != InstallStatus::State::Paused ||
        !workerDone_.load(std::memory_order_acquire) || activeJobId_.empty()) return;
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (now < nextRecoveryPollUs_) return;
    nextRecoveryPollUs_ = now + 500000ULL;
    auto* job = downloads_.findJob(activeJobId_);
    if (!job || job->state != DownloadState::Paused) return;
    if (installCancelRequested_.load(std::memory_order_acquire) ||
        job->cancelRequested->load(std::memory_order_acquire)) {
        cancelImpl();
        return;
    }
    // The queue coordinator owns all nonterminal rotation/retry decisions.
    // Cancellation above remains available for a stopping native worker.
    if(ownsQueuedStep() && job->queueManaged)return;
    if (job->manualPauseRequested->load(std::memory_order_acquire)) {
        job->pausedForConnectivity = false;
        // A user press racing the worker's final publication must not leave
        // the overlay in "Pausing" or accidentally rearm recovery.
        if (std::strcmp(stage_, "Paused") != 0) setStage("Paused");
        const char* note = ::psvitaalive::L(job->pausedForSpace ? "QUEUE_NO_SPACE" : job->retainedFailure
            ? "NET_PAUSED_KEEP" : "DOWNLOAD_PAUSED_NOTE");
        if (std::strcmp(message_, note) != 0) setMessage(note);
        return;
    }
    if (job->queueManaged && job->pausedForSpace) {
        if (now < nextSpaceRecoveryPollUs_) return;
        nextSpaceRecoveryPollUs_ = now + 15000000ULL;
        if (pausedDownloadSpaceAvailable(*job) &&
            !downloadPreflightStatusKey(queryLinkConnectivity()))
            resumeDownloadImpl(true);
        return;
    }
    if (!job->pausedForConnectivity) return;
    const auto link = queryLinkConnectivity();
    const bool usable = !downloadPreflightStatusKey(link);
    const bool retry = job->recovery.poll(now, usable, job->downloadedSize);
    if (retry) {
        diagnostics::log("[Installer] automatic resume attempt=" +
                         std::to_string(job->recovery.attempts));
        if (resumeDownloadImpl(true)) return;
        return; // resume may have cleaned the job on a worker creation failure
    }
    const char* key = !usable ? "NET_PAUSED_AUTO_LINK" :
        (job->recovery.exhausted() ? "NET_PAUSED_SOURCE_UNREACHABLE" : "NET_PAUSED_AUTO_SOURCE");
    const char* message = ::psvitaalive::L(key);
    if (std::strcmp(message_, message) != 0) setMessage(message);
}

bool InstallController::pausedDownloadSpaceAvailable(const DownloadJob& job) const {
    // Physical space is measured after the worker has stopped. Credit only
    // existing bytes belonging to this job, capped by its recorded payload.
    // The HTTP validator/header guard still runs before any new body bytes.
    StorageManager storage;
    const uint64_t parts = parallelSavedBytes(job.temporaryPath);
    const int64_t serial = storage.fileSize(job.temporaryPath);
    const uint64_t physical = parts ? parts : (serial > 0 ? static_cast<uint64_t>(serial) : 0);
    const uint64_t credit = std::min(std::min(physical,job.downloadedSize),job.expectedSize);
    const uint64_t full = initialInstallSpaceBytes(job.expectedSize,job.spaceMode);
    if (full == UINT64_MAX) return false;
    const uint64_t need = std::max<uint64_t>(std::max(full-credit,job.spaceRetryNeed),16ULL*kSpaceMiB);
    uint64_t free=0,total=0;
    return StorageManager::queryUx0Space(free,total) && free>=need;
}

bool InstallController::resumeDownloadImpl(bool automatic) {
    queuedResumeCapacityDenied_=false;
    // Do not destroy/requeue an intact checkpoint while the device has no
    // network link. The user may retry from the same saved bytes later.
    if (downloadPreflightStatusKey(queryLinkConnectivity())) {
        diagnostics::log("[Installer] resume blocked: network link disconnected or connecting");
        return false;
    }
    if (static_cast<InstallStatus::State>(state_.load()) != InstallStatus::State::Paused ||
        activeJobId_.empty() || !workerDone_.load(std::memory_order_acquire) ||
        installCancelRequested_.load(std::memory_order_acquire))
        return false;
    if (workerThread_ >= 0) {
        sceKernelWaitThreadEnd(workerThread_, nullptr, nullptr);
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
    }
    auto* resumeJob = downloads_.findJob(activeJobId_);
    if (!resumeJob) return false;
    if (resumeJob->queueManaged && resumeJob->pausedForSpace &&
        !pausedDownloadSpaceAvailable(*resumeJob)) {
        queuedResumeCapacityDenied_=!automatic;
        setMessage(::psvitaalive::L("QUEUE_NO_SPACE"));
        return false;
    }
    if (!automatic) resumeJob->recovery = DownloadRecoveryPolicy{};
    if (!downloads_.resume(activeJobId_)) return false;
    auto restorePause = [&]() {
        resumeJob->state = DownloadState::Paused;
        resumeJob->retainedFailure = true;
        resumeJob->pausedForConnectivity = false;
        resumeJob->pausedForInternet = false;
        resumeJob->pausedForSpace = false;
        resumeJob->spaceRetryNeed = 0;
        resumeJob->pauseRequested->store(true, std::memory_order_release);
        setStage("Paused");
        setState(InstallStatus::State::Paused, ::psvitaalive::L("NET_PAUSED_KEEP"));
        workerDone_.store(true, std::memory_order_release);
        diagnostics::log("[Installer] resume worker unavailable; job and partial retained");
    };
    installCancelRequested_.store(false, std::memory_order_release);
    archiveSourceUnavailable_.store(false, std::memory_order_release);
    speed_.store(0);
    setStage("Downloading");
    setState(InstallStatus::State::Downloading, ::psvitaalive::L("INSTALL_PROGRESS_RESUMING"));
    workerDone_.store(false, std::memory_order_release);
    workerThread_ = sceKernelCreateThread("PSVitaAliveInstall", &InstallController::workerEntry,
        0x10000100, 512 * 1024, 0, 0, nullptr);
    if (workerThread_ < 0) {
        restorePause();
        return false;
    }
    InstallController* self = this;
    if (sceKernelStartThread(workerThread_, sizeof(self), &self) < 0) {
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
        restorePause();
        return false;
    }
    diagnostics::log("[Installer] resumed existing job=" + activeJobId_);
    return true;
}

void InstallController::cancel() {
    if (!ownsQueuedStep()) cancelImpl();
}

void InstallController::cancelImpl() {
    const auto currentState = static_cast<InstallStatus::State>(state_.load());
    if (currentState == InstallStatus::State::Paused &&
        !workerDone_.load(std::memory_order_acquire)) {
        // The pause event can arrive before the worker has fully exited.
        // Defer cleanup until pollDownloadRecovery observes that handoff.
        installCancelRequested_.store(true, std::memory_order_release);
        return;
    }
    if (currentState == InstallStatus::State::Paused &&
        workerDone_.load(std::memory_order_acquire) && !activeJobId_.empty()) {
        if (workerThread_ >= 0) {
            sceKernelWaitThreadEnd(workerThread_, nullptr, nullptr);
            sceKernelDeleteThread(workerThread_);
            workerThread_ = -1;
        }
        downloads_.cleanupCompletedJob(activeJobId_);
        activeJobId_.clear();
        activeZrif_.clear();
        activeContentId_.clear();
        current_.store(0);
        speed_.store(0);
        setStage("Cancelled");
        setState(InstallStatus::State::Cancelled,
                 ::psvitaalive::L(::psvitaalive::TextId::InstMsgDownloadCancelled));
        resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
        diagnostics::log("[Installer] paused download cancelled and cleaned");
        return;
    }
    if (currentState == InstallStatus::State::Downloading && !activeJobId_.empty()) {
        installCancelRequested_.store(true, std::memory_order_release);
        downloads_.cancel(activeJobId_);
        setStage("Cancelling");
        setState(InstallStatus::State::Downloading, ::psvitaalive::L(::psvitaalive::TextId::InstMsgCancellingDownload));
        diagnostics::log(std::string("[Installer] download cancellation requested job=") + activeJobId_);
    } else if (currentState == InstallStatus::State::Installing &&
               workerThread_ >= 0 && !workerDone_.load(std::memory_order_acquire) &&
               (savedZipMode_ || !isPluginLinkType(activeLinkType_))) {
        // Plugin copies have their own installer path without a cancellation
        // callback; retain the old behavior rather than showing a false
        // "Cancelling" status. Normal ZIP/VPK installs are cooperative.
        // Never terminate a worker mid-write.
        installCancelRequested_.store(true, std::memory_order_release);
        setStage("Cancelling");
        setState(InstallStatus::State::Installing, ::psvitaalive::L("INSTALL_PROGRESS_CANCELLING"));
        diagnostics::log("[Installer] extraction/installation cancellation requested");
    }
}

void InstallController::acknowledgeResult() {
    if (ownsQueuedStep() && !queuedAcknowledging_) return;
    // A terminal state may be published while a worker is still persisting its
    // receipt or cleaning its DownloadManager job. Never clear shared fields
    // before that worker has finished.
    if (workerThread_ >= 0 && !workerDone_.load(std::memory_order_acquire))
        return;
    const auto s = static_cast<InstallStatus::State>(state_.load());
    if (s != InstallStatus::State::Completed && s != InstallStatus::State::Failed
        && s != InstallStatus::State::Cancelled) return;
    // A recovered ZIP needs an explicit Keep/Delete decision. Do not let a generic
    // close path accidentally leave a multi-GB file or erase it without consent.
    if (zipRecoveryAvailable_.load()) {
        diagnostics::log("[Installer] result acknowledge ignored: ZIP recovery decision pending");
        return;
    }
    diagnostics::log("[Installer] result acknowledged by UI");
    resultShownAtMs_.store(0);
    liveAreaOk_.store(false);
    needsReboot_.store(false);
    setInstallPath("");
    setTitleId("");
    archiveSourceUnavailable_.store(false);
    zipRecoveryAvailable_.store(false);
    zipRecoveryMayBeCorrupt_.store(false);
    zipRecoveryPath_.clear();
    zipRecoveryInfoPath_.clear();
    zipRecoveryExtractPath_.clear();
    zipRecoveryJobId_.clear();
    preflightRequired_=preflightFree_=preflightFinalEstimate_=0; preflightTemporary_=false;
    setStage("Idle");
    setState(InstallStatus::State::Idle, ::psvitaalive::L(::psvitaalive::TextId::InstMsgReady));
}

bool InstallController::persistPendingZipRecovery() {
    if (zipRecoveryJobId_.empty()) return !zipRecoveryPath_.empty();
    DownloadJob* job = downloads_.findJob(zipRecoveryJobId_);
    if (!job || job->state != DownloadState::Completed) return false;
    StorageManager st;
    const unsigned parts = zipRecoveryPartCount_;
    if ((parts != 1 && parts != 2 && parts != 4 && parts != 6) ||
        st.fileSize(job->finalPath) <= 0) return false;
    const std::string key = sanitizeRecoveryComponent(
        !pendingTitleId_.empty() ? pendingTitleId_ : pendingAppId_, "unknown");
    const std::string dir = std::string(StorageManager::BASE_DIR) + "/manual/" + key;
    if (!st.createDirectories(dir)) return false;
    // All recovery records have a .zip basename. Split archives use .zip.001...
    std::string name = job->fileName;
    const std::string ext = FormatDetector::extensionOf(name);
    if (ext == "zip") {
        name = name.substr(0, name.size()-3) + "zip";
    } else {
        name += ".zip";
    }
    const std::string base = uniqueRecoveryPath(st, dir, name);
    const std::string first = parts == 1 ? base : base + ".001";
    const std::string infoPath = base + ".info.txt";
    std::vector<std::pair<std::string, std::string>> moves;
    for (unsigned i = 0; i < parts; ++i) {
        const std::string from = i == 0 ? job->finalPath :
            job->finalPath + ".range" + std::to_string(i);
        const std::string to = parts == 1 ? base : savedZipPartPath(first, i);
        if (st.fileSize(from) <= 0 || st.exists(to)) {
            diagnostics::log("[Installer] saved ZIP range missing/colliding: " + from);
            return false;
        }
        moves.emplace_back(from, to);
    }
    if (parts > 1) {
        for (unsigned extra = parts; extra < 6; ++extra) {
            if (st.exists(job->finalPath + ".range" + std::to_string(extra)))
                return false;
        }
        uint64_t size = 0;
        for (const auto& item : moves) {
            const int64_t n = st.fileSize(item.first);
            if (n <= 0 || static_cast<uint64_t>(n) > UINT64_MAX-size) return false;
            size += static_cast<uint64_t>(n);
        }
        if (!job->expectedSize || size != job->expectedSize) return false;
    }
    std::string info = "PS Vita Alive Store - ZIP manual recovery\n\n";
    info += "App: " + (activeDisplayTitle_.empty() ? pendingAppId_ : activeDisplayTitle_) + "\n";
    info += "App ID: " + (pendingAppId_.empty() ? std::string("-") : pendingAppId_) + "\n";
    info += "Title ID: " + (pendingTitleId_.empty() ? std::string("-") : pendingTitleId_) + "\n";
    info += "Archive: " + name + "\n";
    info += "Saved path: " + first + "\n";
    info += "Manual extraction target: " + zipRecoveryExtractPath_ + "\n";
    info += "Archive parts: " + std::to_string(parts) + "\n";
    info += "Recovery decision: pending or kept\n";
    if (parts > 1)
        info += "PC/Android: join these ordered raw byte ranges (.001 first). "
                "They are not independent ZIP volumes.\n";
    if (zipRecoveryMayBeCorrupt_.load())
        info += "Warning: archive may be damaged/incomplete; manual extraction may also fail.\n";
    // Commit the recovery journal before writing the sidecar/moving any range.
    ZipRecoveryTransaction tx;
    tx.source=job->finalPath;
    tx.base=base;
    tx.parts=parts;
    tx.info=info;
    const std::string marker=job->metadataPath.substr(
        0,job->metadataPath.find_last_of('/'))+"/.psva_keep_zip";
    if (!st.writeTextFile(marker,serializeZipRecoveryTransaction(tx))) return false;
    if (!st.writeTextFile(infoPath, info)) return false;
    size_t moved = 0;
    for (; moved < moves.size(); ++moved) {
        if (!st.rename(moves[moved].first, moves[moved].second)) break;
    }
    if (moved != moves.size()) {
        bool rolledBack = true;
        while (moved > 0) {
            --moved;
            if (!st.rename(moves[moved].second, moves[moved].first))
                rolledBack = false;
        }
        if (rolledBack) st.removeFile(infoPath);
        diagnostics::log(std::string("[Installer] ZIP recovery move failed, rollback=") +
                         (rolledBack ? "yes" : "FAILED"));
        return false;
    }
    const std::string jobId = zipRecoveryJobId_;
    const std::string jobMetadata = job->metadataPath;
    zipRecoveryPath_ = first;
    zipRecoveryInfoPath_ = infoPath;
    zipRecoveryJobId_.clear();
    const size_t slash = jobMetadata.find_last_of('/');
    if (slash != std::string::npos)
        st.removeFile(jobMetadata.substr(0, slash) + "/.psva_keep_zip");
    if (!downloads_.cleanupCompletedJob(jobId))
        diagnostics::log("[Installer] saved ZIP moved; job metadata cleanup pending");
    diagnostics::log("[Installer] ZIP recovery persisted parts=" +
                     std::to_string(parts) + " path=" + first);
    return true;
}

bool InstallController::resolveZipRecovery(bool keep, std::string* savedPath) {
    if (ownsQueuedStep() && !queuedResolving_) return false;
    if (savedPath) savedPath->clear();
    if (!zipRecoveryAvailable_.load() ||
        static_cast<InstallStatus::State>(state_.load()) != InstallStatus::State::Failed)
        return false;

    StorageManager st;
    if (keep) {
        if (zipRecoveryPath_.empty() || !st.exists(zipRecoveryPath_)) {
            setMessage(::psvitaalive::L("ZIP_RECOVERY_KEEP_FAILED"));
            diagnostics::log("[Installer] ZIP recovery keep failed: archive missing");
            return false;
        }
        if (!persistPendingZipRecovery()) {
            setMessage(::psvitaalive::L("ZIP_RECOVERY_KEEP_FAILED"));
            return false;
        }
        diagnostics::log("[Installer] ZIP recovery action=kept path=" + zipRecoveryPath_);
    } else {
        bool ok = true;
        if (!zipRecoveryJobId_.empty()) {
            const DownloadJob* job = downloads_.findJob(zipRecoveryJobId_);
            if (job) {
                const size_t slash = job->metadataPath.find_last_of('/');
                if (slash != std::string::npos)
                    st.removeFile(job->metadataPath.substr(0, slash) + "/.psva_keep_zip");
            }
            ok = downloads_.cleanupCompletedJob(zipRecoveryJobId_);
        } else if (zipRecoveryPartCount_ > 1) {
            for (unsigned i = 0; i < zipRecoveryPartCount_; ++i) {
                const std::string part = savedZipPartPath(zipRecoveryPath_, i);
                if (st.exists(part)) ok = st.removeFile(part) && ok;
            }
        } else if (!zipRecoveryPath_.empty() && st.exists(zipRecoveryPath_))
            ok = st.removeFile(zipRecoveryPath_);
        if (ok && !zipRecoveryInfoPath_.empty() && st.exists(zipRecoveryInfoPath_))
            ok = st.removeFile(zipRecoveryInfoPath_);
        if (!ok) {
            setMessage(::psvitaalive::L("ZIP_RECOVERY_DELETE_FAILED"));
            diagnostics::log("[Installer] ZIP recovery delete failed path=" + zipRecoveryPath_);
            return false;
        }
        diagnostics::log("[Installer] ZIP recovery action=deleted path=" + zipRecoveryPath_);
    }

    // Return the final, persistent manual archive path only after Keep succeeds.
    if (keep && savedPath) *savedPath = zipRecoveryPath_;
    archiveSourceUnavailable_.store(false);
    zipRecoveryAvailable_.store(false);
    zipRecoveryMayBeCorrupt_.store(false);
    zipRecoveryJobId_.clear();
    zipRecoveryPartCount_ = 1;
    acknowledgeResult();
    return true;
}


std::vector<SavedZipArchive> InstallController::savedZips(
    const std::string& appId, const std::string& titleId) const {
    std::vector<SavedZipArchive> results;
    if (appId.empty() && titleId.empty()) return results;
    StorageManager st;
    const std::string root = std::string(StorageManager::BASE_DIR) + "/manual/";
    std::vector<std::string> keys;
    if (!titleId.empty()) keys.push_back(sanitizeRecoveryComponent(titleId, "unknown"));
    if (!appId.empty()) {
        const std::string key = sanitizeRecoveryComponent(appId, "unknown");
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
    }
    for (const auto& key : keys) {
        const std::string folder = root + key;
        const SceUID dir = sceIoDopen(folder.c_str());
        if (dir < 0) continue;
        SceIoDirent entry{};
        int seen = 0;
        while (++seen <= 128 && results.size() < 32 && sceIoDread(dir, &entry) > 0) {
            const std::string name(entry.d_name);
            const std::string suffix = ".zip.info.txt";
            if (name.size() <= suffix.size() ||
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
                continue;
            const std::string info = folder + "/" + name;
            const std::string archiveBase = folder + "/" + name.substr(0, name.size() - 9);
            const int64_t infoSize = st.fileSize(info);
            if (infoSize <= 0 || infoSize > 8192) continue;
            std::string metadata;
            if (!st.readTextFile(info, metadata)) continue;
            const auto field = [&](const char* label) -> std::string {
                const size_t p = metadata.find(label);
                if (p == std::string::npos || (p != 0 && metadata[p - 1] != '\n')) return {};
                const size_t at = p + std::strlen(label);
                const size_t end = metadata.find_first_of("\r\n", at);
                return metadata.substr(at, end == std::string::npos ? end : end - at);
            };
            if (field("App ID: ") != appId ||
                (!titleId.empty() && field("Title ID: ") != titleId)) continue;
            const std::string countLabel = field("Archive parts: ");
            const unsigned partCount = countLabel.empty() ? 1u :
                static_cast<unsigned>(std::strtoul(countLabel.c_str(), nullptr, 10));
            if (partCount != 1 && partCount != 2 && partCount != 4 && partCount != 6) continue;
            const std::string archive = partCount == 1 ? archiveBase : archiveBase + ".001";
            bool complete = true;
            for (unsigned p = 0; p < partCount; ++p) {
                const std::string part = partCount == 1 ? archive : savedZipPartPath(archive, p);
                if (st.fileSize(part) <= 0) complete = false;
            }
            if (!complete) continue;
            const std::string dest = field("Manual extraction target: ");
            if (dest.size() < 5 || dest.size() > 180 ||
                dest.find("..") != std::string::npos ||
                !(dest.compare(0, 4, "ux0:") == 0 ||
                  dest.compare(0, 4, "ur0:") == 0 ||
                  dest.compare(0, 5, "uma0:") == 0)) continue;
            bool safe = true;
            for (unsigned char ch : dest) if (ch < 0x21 || ch > 0x7e) safe = false;
            if (!safe) continue;
            SavedZipArchive saved;
            saved.fileName = name.substr(0, name.size() - 9);
            saved.archivePath = archive;
            saved.target = dest;
            saved.infoPath = info;
            saved.partCount = partCount;
            results.push_back(std::move(saved));
        }
        sceIoDclose(dir);
    }
    std::sort(results.begin(), results.end(), [](const SavedZipArchive& a, const SavedZipArchive& b) {
        if (a.fileName != b.fileName) return a.fileName < b.fileName;
        return a.archivePath < b.archivePath;
    });
    return results;
}

bool InstallController::deleteSavedZip(const std::string& appId,
                                       const std::string& titleId,
                                       const std::string& archivePath) {
    // Trust only archives returned by the existing app/title-bound metadata scan.
    if (installedDataProtectionActive() || queueProtectionActive() || ownsQueuedStep() || archivePath.empty() || busy() || zipRecoveryAvailable_.load()) return false;
    const auto archives = savedZips(appId, titleId);
    const auto it = std::find_if(archives.begin(), archives.end(),
        [&](const SavedZipArchive& z) { return z.archivePath == archivePath; });
    if (it == archives.end()) {
        diagnostics::log("[Installer] refused manual ZIP deletion: path not owned by app");
        return false;
    }
    StorageManager st;
    for (unsigned p = 0; p < it->partCount; ++p) {
        const std::string part = it->partCount == 1 ? it->archivePath :
            savedZipPartPath(it->archivePath, p);
        if (!st.removeFile(part)) {
            diagnostics::log("[Installer] failed to delete saved ZIP part: " + part);
            return false;
        }
    }
    // The archive is gone; a tiny orphan metadata file must not turn a real
    // deletion into a reported failure. Attempt metadata cleanup separately.
    if (!st.removeFile(it->infoPath))
        diagnostics::log("[Installer] saved ZIP deleted; metadata cleanup pending: " + it->infoPath);
    diagnostics::log("[Installer] deleted saved manual ZIP: " + archivePath);
    return true;
}

bool InstallController::hasSavedZip(const std::string& appId, const std::string& titleId) const {
    return !savedZips(appId, titleId).empty();
}

bool InstallController::requestSavedZipExtraction(
    const std::string& appId, const std::string& titleId,
    const std::string& archivePath) {
    if (installedDataProtectionActive() || ((queueProtectionActive() || ownsQueuedStep()) && !queuedDispatching_) || busy() || zipRecoveryAvailable_.load()) return false;
    // Never trust a UI-provided path: resolve the selected archive afresh from
    // its app-specific metadata. This also handles deletion between UI frames.
    const auto matches = savedZips(appId, titleId);
    const auto selected = std::find_if(matches.begin(), matches.end(),
        [&](const SavedZipArchive& z) { return z.archivePath == archivePath; });
    if (selected == matches.end()) {
        diagnostics::log("[Installer] selected saved ZIP missing or metadata invalid app=" + appId);
        return false;
    }
    if (workerThread_ >= 0) {
        if (!workerDone_.load(std::memory_order_acquire)) return false;
        sceKernelWaitThreadEnd(workerThread_, nullptr, nullptr);
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
    }
    const auto s = static_cast<InstallStatus::State>(state_.load());
    if (s == InstallStatus::State::Completed || s == InstallStatus::State::Failed ||
        s == InstallStatus::State::Cancelled) acknowledgeResult();
    savedZipPath_ = selected->archivePath;
    savedZipTarget_ = selected->target;
    savedZipInfoPath_ = selected->infoPath;
    savedZipPartCount_ = selected->partCount;
    savedZipMode_ = true;
    installCancelRequested_.store(false, std::memory_order_release);
    activeJobId_.clear();
    activeZipDestination_ = selected->target;
    zipRecoveryAvailable_.store(false);
    current_.store(0); total_.store(0); speed_.store(0);
    liveAreaOk_.store(false); needsReboot_.store(false);
    resultShownAtMs_.store(0);
    setFileName(selected->fileName.c_str());
    setStage("Extracting");
    setState(InstallStatus::State::Installing, ::psvitaalive::L("INSTALL_PROGRESS_SAVED_ZIP"));
    workerDone_.store(false, std::memory_order_release);
    workerThread_ = sceKernelCreateThread("PSVitaAliveInstall", &InstallController::workerEntry,
                                         0x10000100, 512 * 1024, 0, 0, nullptr);
    if (workerThread_ < 0) {
        savedZipMode_ = false;
        workerDone_.store(true);
        setState(InstallStatus::State::Failed, ::psvitaalive::L(TextId::InstMsgCouldNotCreateThread));
        return false;
    }
    InstallController* self = this;
    const int started = sceKernelStartThread(workerThread_, sizeof(self), &self);
    if (started < 0) {
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
        savedZipMode_ = false;
        workerDone_.store(true);
        setState(InstallStatus::State::Failed, ::psvitaalive::L(TextId::InstMsgCouldNotStartThread));
        return false;
    }
    diagnostics::log("[Installer] offline ZIP retry started path=" + savedZipPath_ +
                     " target=" + savedZipTarget_);
    return true;
}

bool InstallController::busy() const {
    // The terminal state can be published before the worker exits, and
    // completed-job cleanup still touches shared job and receipt state.
    if (workerThread_ >= 0 && !workerDone_.load(std::memory_order_acquire))
        return true;
    const auto s = static_cast<InstallStatus::State>(state_.load());
    return s == InstallStatus::State::Downloading || s == InstallStatus::State::Paused ||
           s == InstallStatus::State::Installing;
}

void InstallController::setPendingCatalogMeta(const std::string& appId, const std::string& version,
                                                   const std::string& versionDate, int revision,
                                                   const std::string& titleId) {
    if (installedDataProtectionActive() || ((queueProtectionActive() || ownsQueuedStep()) && !queuedDispatching_)) return;
    // Metadata is also consumed by the worker when writing the install receipt.
    // Never replace it during an earlier installation's cleanup tail.
    if (workerThread_ >= 0 && !workerDone_.load(std::memory_order_acquire))
        return;
    pendingAppId_ = appId;
    pendingCatalogVersion_ = version;
    pendingVersionDate_ = versionDate;
    pendingReleaseRevision_ = revision;
    pendingTitleId_ = titleId;
}

bool InstallController::requestInstall(
    const std::string& url,
    const std::string& fileName,
    const std::string& zipDestination,
    const std::string& zrif,
    const std::string& linkType,
    const std::string& contentId,
    const std::string& displayTitle,
    uint64_t expectedBytes,
    const std::string& pluginSection,
    const std::string& pluginLine,
    bool installAllSpaceApproved,
    [[maybe_unused]] bool primaryHomebrewDownload
) {
    if (installedDataProtectionActive() || ((queueProtectionActive() || ownsQueuedStep()) && !queuedDispatching_) || url.empty() || fileName.empty() || busy()) return false;
    // Game Files / Data Files are extraction-only. Do not enqueue a download
    // that could later be mistaken for an installable VPK.
    if (isDataOrGameFilesLinkType(linkType) && zipDestination.empty()) {
        diagnostics::log("[Installer] Data/Game Files ZIP rejected: missing extract destination");
        return false;
    }

    // IMPORTANT: a previous worker may have reported Completed before its
    // cleanup/logging tail returned. The UI's Install All can immediately
    // request another link: do not mutate DownloadManager jobs, activeJobId_
    // or dispatcher state until the old worker has truly exited.
    if (workerThread_ >= 0) {
        if (!workerDone_.load(std::memory_order_acquire)) {
            diagnostics::log("[Installer] start deferred: previous worker finishing cleanup");
            return false;
        }
        sceKernelWaitThreadEnd(workerThread_, nullptr, nullptr);
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
        diagnostics::log("[Installer] previous worker reaped before next request");
    }

    preflightRequired_=preflightFree_=preflightFinalEstimate_=0;
    preflightTemporary_=false;
    // Downloads need network; extraction/install of an already-downloaded file does not.
    if (const char* offline = downloadPreflightStatusKey(queryLinkConnectivity())) {
        setFileName(fileName.c_str());
        setStage("Network");
        setInstallPath("");
        setTitleId("");
        liveAreaOk_.store(false);
        current_.store(0);
        total_.store(expectedBytes);
        speed_.store(0);
        resultShownAtMs_.store(0);
        setState(InstallStatus::State::Failed, ::psvitaalive::L(offline));
        diagnostics::log("[Installer] blocked: no network connection before download");
        resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
        return true; // accepted as a finished failed request so UI shows the modal
    }

    std::string niceTitle = displayTitle;
    if (niceTitle.empty()) niceTitle = fileName;
    {
        std::string cleaned;
        cleaned.reserve(niceTitle.size());
        bool space = false;
        for (unsigned char c : niceTitle) {
            if (c < 32) continue;
            if (c == ' ' || c == '\t') {
                if (!cleaned.empty() && !space) { cleaned.push_back(' '); space = true; }
            } else {
                cleaned.push_back(static_cast<char>(c));
                space = false;
            }
        }
        while (!cleaned.empty() && cleaned.back() == ' ') cleaned.pop_back();
        if (cleaned.size() > 80) cleaned.resize(80);
        if (!cleaned.empty()) niceTitle = cleaned;
    }

    // Do not rely only on a .pkg suffix. Sony/NPS Vita CDN URLs often end in an
    // opaque token, while their content_id still unambiguously identifies PCS*.
    const auto route=classifyInstallRoute(url,fileName,zipDestination,zrif,linkType,contentId,
                                          settings_.pspTarget);
    const bool vitaPkgByMetadata=route.vitaPkgByMetadata;
    const bool pkgInstall=route.pkgInstall;
    const bool pspPs1Adrenaline=route.pspPs1Adrenaline;
    const bool wantBgdl=route.wantBgdl;

    // Always reserve the downloaded payload AND its expected installed size
    // before enqueuing. For STORE ZIPs this includes both copies on ux0.
    // The extractor's exact post-download ZIP scan remains an emergency
    // safeguard for unexpected expansion/corruption, not a second estimate.
    // For unknown catalog sizes, enforce a minimum and check HTTP headers
    // before writing body bytes.
    const bool isZipExtraction=route.zipExtraction;
    const InstallSpaceMode budgetMode=route.budgetMode;
    const uint64_t requiredSpace = initialInstallSpaceBytes(expectedBytes, budgetMode);
    if (wantBgdl) diagnostics::log("[Installer] PKG space preflight on ux0 before system BGDL");

    // A successful Install All wizard already checked the COMPLETE batch.
    // Do not re-charge previous downloads or extracted folders in later
    // steps. Unknown/changed authoritative HTTP size and runtime I/O
    // safeguards still protect against actual exhaustion.
    if (installAllSpaceApproved) {
        diagnostics::log("[Installer] Install All: using approved initial batch space preflight (no duplicate per-step estimate)");
    } else if (requiredSpace > 0) {
        uint64_t freeB = 0, totalB = 0;
        if (StorageManager::queryUx0Space(freeB, totalB)) {
            const uint64_t needExact = requiredSpace;
            if (freeB < needExact) {
                const uint64_t missing = needExact - freeB;
                preflightRequired_=needExact; preflightFree_=freeB;
                preflightTemporary_=budgetMode==InstallSpaceMode::ZipArchive || budgetMode==InstallSpaceMode::DirectPackage;
                preflightFinalEstimate_=preflightTemporary_ ? expectedBytes : 0;
                char msg[320];
                sceClibSnprintf(
                    msg, sizeof(msg),
                    ::psvitaalive::L(::psvitaalive::TextId::InstMsgNotEnoughSpace),
                    formatBytesShort(needExact).c_str(),
                    formatBytesShort(freeB).c_str(),
                    formatBytesShort(missing).c_str());
                setFileName(niceTitle.empty() ? fileName.c_str() : niceTitle.c_str());
                setStage("Space");
                setInstallPath("");
                setTitleId("");
                liveAreaOk_.store(false);
                current_.store(0);
                total_.store(expectedBytes);
                speed_.store(0);
                resultShownAtMs_.store(0);
                setState(InstallStatus::State::Failed, msg);
                diagnostics::log(std::string("[Installer] blocked: insufficient space need=") +
                                 formatBytesShort(needExact) + " free=" + formatBytesShort(freeB) +
                                 " payload=" + formatBytesShort(expectedBytes));
                return true;
            }
            diagnostics::log(std::string("[Installer] space check OK need=") +
                             formatBytesShort(needExact) + " free=" + formatBytesShort(freeB));
        } else {
            // Never start a download if ux0 free space is unknown. Starting a
            // large ZIP without a valid capacity probe caused late failures.
            setFileName(niceTitle.empty() ? fileName.c_str() : niceTitle.c_str());
            setStage("Space");
            setInstallPath("");
            setTitleId("");
            liveAreaOk_.store(false);
            current_.store(0);
            total_.store(expectedBytes);
            speed_.store(0);
            resultShownAtMs_.store(0);
            setState(InstallStatus::State::Failed,
                     ::psvitaalive::L("ALL_SPACE_READ_FAILED"));
            diagnostics::log("[Installer] blocked before download: cannot read actual ux0 free space");
            resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            return true;
        }
    }
    if (expectedBytes == 0)
        diagnostics::log("[Installer] unknown catalog size: using minimum initial reserve; server headers must determine real size before payload");

    installCancelRequested_.store(false, std::memory_order_release);
    activeZrif_ = zrif;
    activeContentId_ = contentId;

    if (vitaPkgByMetadata) {
        diagnostics::log("[Installer] Vita PCS* PKG detected from metadata; forcing system BGDL before client download");
    }
    if (pspPs1Adrenaline) {
        diagnostics::log("[Installer] PSP/PS1 PKG + Adrenaline target — skipping BGDL/LiveArea; direct download for pspemu path");
    } else if (pkgInstall) {
        diagnostics::log("[Installer] PKG routed to system BGDL; client-side PKG download disabled for Vita/LiveArea installs");
    }

    if (wantBgdl && pkgInstall) {
        // Show the preparation state now; the next status poll performs the BGDL
        // work on the main thread, preserving the previously working context.
        setFileName(niceTitle.c_str());
        setStage("BGDL");
        setInstallPath("");
        setTitleId("");
        liveAreaOk_.store(false);
        current_.store(0);
        total_.store(0);
        speed_.store(0);
        resultShownAtMs_.store(0);
        setState(InstallStatus::State::Downloading,
                 "Preparing license and queuing system download...");

        activeBgdlJob_ = true;
        activeBgdlUrl_ = url;
        activeBgdlTitle_ = niceTitle;
        activeBgdlLinkType_ = linkType;
        activeZrif_ = zrif;
        activeContentId_ = contentId;
        activeJobId_.clear();
        activeZipDestination_.clear();
        activeFileName_ = niceTitle;
        diagnostics::log(std::string("[Installer] PKG BGDL deferred one UI cycle title=") + niceTitle);
        return true;
    } else if (settings_.installMethod == InstallMethod::Bgdl) {
        diagnostics::log("[Installer] BGDL selected but file is not PKG - using direct path");
    }

    const auto s = static_cast<InstallStatus::State>(state_.load());
    if (s == InstallStatus::State::Completed || s == InstallStatus::State::Failed
        || s == InstallStatus::State::Cancelled) acknowledgeResult();

    if (!http_.isInitialized() && !init()) return false;

    // Verified parallel ranges may be extracted without an intermediate join
    // for both typed Game/Data ZIP archives and installable VPK ZIP containers.
    // All other formats (PKG/PSP/PS1/plugins/opaque names) retain their path.
    const bool keepSegmented = shouldKeepSegmentedContainer(
        FormatDetector::extensionOf(fileName),
        wantBgdl, isPluginLinkType(linkType),
        isDataOrGameFilesLinkType(linkType),
        isZipExtraction, !zipDestination.empty());
    const std::string jobId = downloads_.enqueue(
        url, fileName, expectedBytes, keepSegmented, budgetMode,
        pspPs1Adrenaline && sony_psp_ranges::retroContentId(contentId)
            && sony_psp_ranges::eligibleUrl(url));
    diagnostics::log(std::string("[Installer] segmented container opt-in=") +
                     (keepSegmented ? "yes" : "no") + " file=" + fileName);
    if (jobId.empty()) {
        setState(InstallStatus::State::Failed, ::psvitaalive::L(::psvitaalive::TextId::InstMsgCouldNotCreateJob));
        diagnostics::log("[Installer] could not create download job");
        return false;
    }

    if (auto* download=downloads_.findJob(jobId)) {
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        if (beta_download::eligibleCandidate(pendingAppId_, pendingTitleId_, linkType,
                FormatDetector::extensionOf(fileName), wantBgdl || pkgInstall,
                isZipExtraction || !zipDestination.empty(), primaryHomebrewDownload))
            download->betaDownloadGeneration = betaDownloadOutbox_.captureGeneration();
#elif defined(PSVA_ACCOUNT_BETA_ENABLED)
        if (beta_download::eligible(pendingAppId_, pendingTitleId_, linkType,
                FormatDetector::extensionOf(fileName), wantBgdl || pkgInstall,
                isZipExtraction || !zipDestination.empty()))
            download->betaDownloadGeneration = betaDownloadOutbox_.captureGeneration();
#endif
        download->queueManaged=ownsQueuedStep();
        if(ownsQueuedStep())bindQueuedSignals(download);
    }
    nextSpaceRecoveryPollUs_=0;
    activeJobId_ = jobId;
    activeZipDestination_ = zipDestination;
    activeFileName_ = fileName;
    activeDisplayTitle_ = niceTitle;
    archiveSourceUnavailable_.store(false);
    zipRecoveryAvailable_.store(false);
    zipRecoveryMayBeCorrupt_.store(false);
    zipRecoveryPath_.clear();
    zipRecoveryInfoPath_.clear();
    zipRecoveryExtractPath_.clear();
    zipRecoveryJobId_.clear();
    zipRecoveryPartCount_ = 1;
    activeLinkType_ = linkType;
    activePluginSection_ = pluginSection;
    activePluginLine_ = pluginLine;
    needsReboot_.store(false);
    current_.store(0);
    total_.store(0);
    speed_.store(0);
    liveAreaOk_.store(false);
    resultShownAtMs_.store(0);
    setInstallPath("");
    setTitleId("");
    setFileName(fileName.c_str());
    setStage("Downloading");
    workerDone_.store(false);
    setState(InstallStatus::State::Downloading, ::psvitaalive::L(::psvitaalive::TextId::InstMsgStartingDownload));
    diagnostics::log(std::string("[Installer] request job=") + jobId + " file=" + fileName +
        (isPluginLinkType(linkType) ? " type=Plugin" : ""));

    workerThread_ = sceKernelCreateThread("PSVitaAliveInstall", &InstallController::workerEntry,
        0x10000100, 512 * 1024, 0, 0, nullptr); /* pkg2zip unpack needs large stack */
    if (workerThread_ < 0) {
        setState(InstallStatus::State::Failed, ::psvitaalive::L(::psvitaalive::TextId::InstMsgCouldNotCreateThread));
        workerDone_.store(true);
        downloads_.cleanupCompletedJob(activeJobId_);
        activeJobId_.clear();
        diagnostics::log("[Installer] worker thread creation failed; job cleaned");
        return false;
    }

    InstallController* self = this;
    const int result = sceKernelStartThread(workerThread_, sizeof(self), &self);
    if (result < 0) {
        sceKernelDeleteThread(workerThread_);
        workerThread_ = -1;
        workerDone_.store(true);
        setState(InstallStatus::State::Failed, ::psvitaalive::L(::psvitaalive::TextId::InstMsgCouldNotStartThread));
        downloads_.cleanupCompletedJob(activeJobId_);
        activeJobId_.clear();
        diagnostics::log("[Installer] worker start failed; job cleaned");
        return false;
    }
    return true;
}

bool InstallController::beginInstalledDataProtection() {
    if (installedDataProtectionActive() || queueProtectionActive() || !canStartQueuedStep() ||
        keepAwakeThread_ < 0 || keepAwakeStop_.load() || !tryLockShell()) return false;
    installedDataProtection_.store(true, std::memory_order_release);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    diagnostics::log("[Installer] installed data shell protection acquired");
    return true;
}

void InstallController::endInstalledDataProtection() {
    if (installedDataProtection_.exchange(false, std::memory_order_acq_rel))
        unlockShellDuringJob();
}

bool InstallController::beginQueueProtection() {
    if (queueProtectionActive()) return true;
    if (!canStartQueuedStep() || !http_.isInitialized() || !shellUtilReady_ ||
        keepAwakeThread_ < 0 || keepAwakeStop_.load()) return false;
    // No worker is active, so the main thread exclusively owns shell changes.
    // Roll back if either lock cannot be acquired.
    if (installedDataProtectionActive() || !tryLockShell()) return false;
    queueProtection_.store(true, std::memory_order_release);
    storage::StorageMaintenance::setQueueDownloadProtection(true);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    diagnostics::log("[Installer] queue session shell protection acquired");
    return true;
}

bool InstallController::endQueueProtection(const queue::Session& session) {
    if (session.protectedSession() || ownsQueuedStep() || busy()) return false;
    cleanupDiscardedSuspended();
    if(!suspendedDownloads_.empty()) {
        // Never delete an unexpected checkpoint just to release the shell.
        diagnostics::log("[Queue] leftover suspended records retained on disk");
        suspendedDownloads_.clear();
    }
    storage::StorageMaintenance::setQueueDownloadProtection(false);
    if (queueProtection_.exchange(false, std::memory_order_acq_rel))
        unlockShellDuringJob();
    return true;
}

queue::Snapshot InstallController::captureQueueSnapshot(const queue::Session& session) {
    queue::Snapshot out;
    out.generation = session.generation();
    if(!ownsQueuedStep() && !busy())cleanupDiscardedSuspended();
    // Read only physically written prefixes published by the HTTP worker.
    // A reset epoch invalidates credit across truncate/retry/merge/cleanup.
    queue::Bytes stable{};
    const auto token = session.activeToken();
    const auto* owner = session.find(session.ownerId());
    bool remainingKnown = !session.ownerId();
    bool useLiveCredit=false;
    queue::LiveStaging::Sample live{};
    queue::Space revisedActive;
    bool revised=false;
    uint64_t payloadBound=0;
    if (owner && owner->nextStep < owner->steps.size()) {
        remainingKnown = true;
        if (token.job) {
            const auto& step = owner->steps[owner->nextStep];
            payloadBound=step.expectedBytes;
            if (!ownsQueuedStep() || !(queuedToken_ == token) || !payloadBound)
                remainingKnown = false;
            const auto observed=queueObservedPayload_.load(std::memory_order_acquire);
            if(remainingKnown && observed>payloadBound) {
                // Catalog lengths are hints, not exact HTTP lengths. Re-plan
                // the current component using the observed payload, without
                // changing immutable queued requests or claiming disk credit.
                queue::Job draft;
                draft.appId=owner->appId; draft.titleId=owner->titleId;
                draft.steps.push_back(step);
                draft.steps.front().state=queue::State::Waiting;
                draft.steps.front().expectedBytes=observed;
                if(step.savedZipPath.empty() && step.component!=queue::Component::SystemPackage &&
                   owner->routing.matches(settings_) && prepareQueuedJob(draft)==QueuePlan::Ready &&
                   draft.steps.front().component==step.component && !draft.exclusiveTail &&
                   draft.steps.front().destination==step.destination &&
                   queue::validSpace(draft.steps.front().space)) {
                    revisedActive=draft.steps.front().space;
                    revised=true;
                    payloadBound=observed;
                } else remainingKnown=false;
            }
            if (remainingKnown && workerDone_.load(std::memory_order_acquire) &&
                static_cast<InstallStatus::State>(state_.load()) == InstallStatus::State::Paused &&
                !activeJobId_.empty()) {
                const auto* job = downloads_.findJob(activeJobId_);
                if (job && job->state == DownloadState::Paused &&
                    job->expectedSize <= payloadBound) {
                    StorageManager storage;
                    const uint64_t parts = parallelSavedBytes(job->temporaryPath);
                    const int64_t serial = storage.fileSize(job->temporaryPath);
                    const uint64_t observed = parts ? parts :
                        (serial > 0 ? static_cast<uint64_t>(serial) : 0);
                    stable[0] = std::min(std::min(observed, job->downloadedSize),
                                         payloadBound);
                } else remainingKnown = false;
            }
            if(remainingKnown && !workerDone_.load(std::memory_order_acquire) &&
                static_cast<InstallStatus::State>(state_.load())==InstallStatus::State::Downloading &&
                step.savedZipPath.empty() && step.component!=queue::Component::SystemPackage) {
                live=queueLiveStaging_.sample(); useLiveCredit=true;
            }
        }
    }
    // Suspended records are immutable while another worker runs. Never read
    // DownloadManager's vector here: that worker may erase its completed job.
    for(const auto& entry:suspendedDownloads_) {
        const auto* j=session.find(entry.job);
        if(entry.discard || !j || j->state!=queue::State::Waiting || !j->suspended ||
           entry.step!=j->nextStep || entry.step>=j->steps.size())continue;
        const auto& step=j->steps[entry.step];
        StorageManager storage;
        const auto parts=parallelSavedBytes(entry.temporaryPath);
        const auto serial=storage.fileSize(entry.temporaryPath);
        const uint64_t physical=parts?parts:(serial>0?static_cast<uint64_t>(serial):0);
        queue::Bytes credit{};
        credit[0]=std::min(std::min(physical,entry.savedBytes),entry.payloadBound);
        queue::Space revised;
        const queue::Space* revision=nullptr;
        if(entry.payloadBound>step.expectedBytes) {
            queue::Job draft;draft.appId=j->appId;draft.titleId=j->titleId;
            draft.steps.push_back(step);
            draft.steps.front().state=queue::State::Waiting;
            draft.steps.front().expectedBytes=entry.payloadBound;
            if(!j->routing.matches(settings_) || prepareQueuedJob(draft)!=QueuePlan::Ready ||
                draft.steps.front().component!=step.component || draft.steps.front().destination!=step.destination ||
                (draft.exclusiveTail && !j->exclusiveTail))continue;
            revised=draft.steps.front().space;revision=&revised;
        }
        auto space=queue::remainingGroupSpace(*j,credit,revision);
        if(!queue::validSpace(space))continue;
        if(!entry.step) {
            auto originalCredit=credit;
            for(size_t m=0;m<originalCredit.size();++m)
                originalCredit[m]=std::min(originalCredit[m],j->admissionSpace.peak[m]);
            const auto original=queue::creditStaging(j->admissionSpace,originalCredit);
            if(!queue::validSpace(original))continue;
            for(size_t m=0;m<space.peak.size();++m) {
                space.peak[m]=std::max(space.peak[m],original.peak[m]);
                space.retained[m]=std::max(space.retained[m],original.retained[m]);
            }
        }
        space.peak[0]=std::max(space.peak[0],entry.spaceRetryNeed);
        if(queue::validSpace(space))out.pendingRemaining.push_back({entry.job,entry.step,space});
    }
    const char* mounts[] = {"ux0:", "uma0:", "ur0:", "imc0:", "xmc0:"};
    static_assert(sizeof(mounts)/sizeof(mounts[0])==static_cast<size_t>(queue::Mount::Count),"mount table");
    for (size_t i = 0; i < out.free.size(); ++i) {
        uint64_t total = 0;
        out.measured[i] = StorageManager::queryMountSpace(mounts[i], out.free[i], total);
    }
    // Probe free bytes AFTER sampling the prefix. Growth between these two
    // readings is conservatively charged twice; a reset discards the credit.
    if(remainingKnown && owner) {
        // The observed bound must still cover the transfer after the probe,
        // even if the worker has since entered extraction.
        if(token.job && queueObservedPayload_.load(std::memory_order_acquire)>payloadBound)
            remainingKnown=false;
        if(remainingKnown && useLiveCredit && queueLiveStaging_.stillValid(live) &&
           static_cast<InstallStatus::State>(state_.load())==InstallStatus::State::Downloading)
            stable[0]=std::min(live.bytes,payloadBound);
        if(remainingKnown)out.activeRemaining=queue::remainingGroupSpace(*owner,stable,revised?&revisedActive:nullptr);
    }
    out.valid = out.measured[0];
    // Snapshot is captured on admission/dispatch, not on every frame. Log
    // physical measurements and uncertainty without exposing URLs or keys.
    std::string measurement="[Queue] snapshot";
    for(size_t n=0;n<out.free.size();++n)measurement+=" "+std::string(mounts[n])+"="+
        (out.measured[n]?std::to_string(out.free[n]):std::string("unmeasured"));
    if(owner && owner->nextStep<owner->steps.size())measurement+=" active="+std::to_string(owner->id)+
        " expected="+std::to_string(owner->steps[owner->nextStep].expectedBytes)+
        " observed="+std::to_string(queueObservedPayload_.load(std::memory_order_acquire))+
        " revised="+std::to_string(revised)+
        " remainingKnown="+std::to_string(remainingKnown)+
        " remainingValid="+std::to_string(queue::validSpace(out.activeRemaining));
    diagnostics::log(measurement);
    return out;
}

InstallController::QueuePlan InstallController::prepareQueuedJob(queue::Job& job) const {
    using namespace queue;
    if(job.steps.empty() || job.steps.size()>Session::maxSteps ||
       (job.titleId.empty() && job.appId.empty())) return QueuePlan::Invalid;
    Job draft=job;
    draft.routing=Routing::capture(settings_);
    draft.appKey=draft.titleId.empty()?"id:"+draft.appId:"title:"+draft.titleId;
    if(!draft.titleId.empty())
        for(char& c:draft.appKey) c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    InstallAllSpaceBudget batch;
    std::vector<Space> spaces;
    spaces.reserve(draft.steps.size());
    unsigned systemSteps=0;
    const auto catalog=static_cast<ui::CatalogType>(draft.catalogType);
    for(auto& step:draft.steps) {
        step.pspOutput=PspOutput::None;
        if(step.state!=State::Waiting) return QueuePlan::Invalid;
        if(!step.savedZipPath.empty()) {
            if(!step.url.empty() || draft.steps.size()!=1) return QueuePlan::Invalid;
            const auto options=savedZips(draft.appId,draft.titleId);
            const auto selected=std::find_if(options.begin(),options.end(),
                [&](const SavedZipArchive& z){return z.archivePath==step.savedZipPath;});
            if(selected==options.end()) return QueuePlan::Invalid;
            Mount target;
            if(!queueDestinationMount(selected->target,target)) return QueuePlan::UnsupportedRoute;
            StorageManager storage;
            uint64_t compressed=0;
            for(unsigned part=0;part<selected->partCount;++part) {
                const auto path=selected->partCount==1?selected->archivePath:savedZipPartPath(selected->archivePath,part);
                const int64_t n=storage.fileSize(path);
                if(n<=0) return QueuePlan::Invalid;
                compressed=saturatingSpaceAdd(compressed,static_cast<uint64_t>(n));
            }
            step.fileName=selected->fileName; step.destination=selected->target;
            step.expectedBytes=compressed; step.component=Component::SavedZip;
            step.space=savedArchiveSpace(compressed,target);
            if(!validSpace(step.space)) return QueuePlan::Invalid;
            draft.exclusiveTail=true; spaces.push_back(step.space);
            continue;
        }
        if(step.url.empty() || step.fileName.empty()) return QueuePlan::Invalid;
        const auto route=classifyInstallRoute(step.url,step.fileName,step.destination,step.zrif,
            step.linkType,step.contentId,draft.routing.target);
        const auto ext=FormatDetector::extensionOf(step.fileName);
        if(!step.expectedBytes) draft.provisionalSpace=true;
        // Mixed groups may cross one OS handoff. The core defers the remaining
        // components instead of equating BGDL submission with installation.
        if(route.wantBgdl) {
            if(++systemSteps>1 || !step.destination.empty() || route.plugin ||
               isDataOrGameFilesLinkType(step.linkType)) return QueuePlan::UnsupportedRoute;
            step.component=Component::SystemPackage;
            if (!route.vitaPkgByMetadata)
                step.pspOutput=pspStepOutput(catalog,draft.routing,step.component,ext,step.linkType,false);
            step.space=systemHandoffSpace(step.expectedBytes);
            if(!validSpace(step.space))return QueuePlan::Invalid;
            draft.exclusiveTail=true; spaces.push_back(step.space);
            addInstallAllSpaceEntry(batch,InstallAllSpaceLinkKind::App,step.expectedBytes);
            continue;
        }
        if(isDataOrGameFilesLinkType(step.linkType) &&
           (!route.zipExtraction || ext=="vpk")) return QueuePlan::Invalid;
        Mount target=Mount::Ux0;
        const uint64_t payload=step.expectedBytes;
        uint64_t targetPeak=0;
        InstallAllSpaceLinkKind kind=InstallAllSpaceLinkKind::App;
        if(route.plugin) {
            if(step.destination.empty()) step.destination="ur0:tai/";
            if(!queueDestinationMount(step.destination,target)) return QueuePlan::UnsupportedRoute;
            step.component=Component::Plugin; kind=InstallAllSpaceLinkKind::Plugin;
            targetPeak=saturatingSpaceAdd(payload,4*kSpaceMiB);
        } else if(route.zipExtraction) {
            if(!queueDestinationMount(step.destination,target)) return QueuePlan::UnsupportedRoute;
            if(isDataOrGameFilesLinkType(step.linkType)) {
                const size_t i=step.linkType.find_first_not_of(" \t\r\n_-");
                step.component=i!=std::string::npos &&
                    std::tolower(static_cast<unsigned char>(step.linkType[i]))=='g'
                    ?Component::GameFiles:Component::DataFiles;
                kind=InstallAllSpaceLinkKind::Extra;
            } else step.component=Component::Other;
            targetPeak=saturatingSpaceAdd(saturatingSpaceAdd(payload,payload/4),kSpaceZipReserve);
        } else {
            if(!step.destination.empty()) return QueuePlan::UnsupportedRoute;
            if(route.pspPs1Adrenaline) {
                target=draft.routing.storage==PspStorage::Uma0?Mount::Uma0:Mount::Ux0;
                step.component=Component::PspMedia;
                // A known direct PSP/PS1 PKG has measurable staging and output
                // mounts; do not classify it as an exclusive unknown tail.
            } else if(ext=="vpk" || ext=="zip") {
                // Legacy dispatcher can recognize a ZIP-backed VPK without a destination.
                step.component=Component::App;
                if(ext=="zip")draft.exclusiveTail=true;
            } else if(ext=="iso" || ext=="pbp" || ext=="cso") {
                target=draft.routing.target==PspTarget::Adrenaline && draft.routing.storage==PspStorage::Uma0?Mount::Uma0:Mount::Ux0;
                step.component=Component::PspMedia;
            } else {
                // Redirect/opaque names are detected by the existing dispatcher.
                // Reserve both plausible destinations; never promise their cleanup.
                step.component=Component::Other; draft.exclusiveTail=true;
            }
            targetPeak=saturatingSpaceAdd(payload,payload/10);
        }
        step.pspOutput=pspStepOutput(catalog,draft.routing,step.component,ext,step.linkType,route.pspPs1Adrenaline);
        // Catalog size is only an estimate of retained bytes; actual HTTP
        // and extractor checks remain authoritative for compressed payloads.
        step.space=payload?(route.pspPs1Adrenaline?pspPackageSpace(payload,target):
            mountedSpace(payload,route.budgetMode,target,targetPeak,payload)):
            provisionalMountedSpace(route.budgetMode,target);
        if(!route.plugin && !route.zipExtraction && step.component==Component::Other) {
            step.space.retained[0]=step.space.peak[0];
            if(draft.routing.target==PspTarget::Adrenaline && draft.routing.storage==PspStorage::Uma0) {
                const auto i=static_cast<size_t>(Mount::Uma0);
                step.space.peak[i]=initialInstallSpaceBytes(payload,InstallSpaceMode::DirectPackage);
                step.space.retained[i]=step.space.peak[i];
            }
        }
        if(route.plugin && target!=Mount::Ur0) {
            // taiHEN configuration may live on ur0 even with a ux0 plugin.
            step.space.peak[static_cast<size_t>(Mount::Ur0)]=4*kSpaceMiB;
        }
        if(!validSpace(step.space)) return QueuePlan::Invalid;
        spaces.push_back(step.space);
        addInstallAllSpaceEntry(batch,kind,payload);
    }
    draft.admissionSpace=sequenceSpace(spaces);
    if(draft.installAll) {
        const uint64_t legacy=installAllQueueRequiredSpaceBytes(batch);
        draft.admissionSpace.peak[0]=std::max(draft.admissionSpace.peak[0],legacy);
    }
    if(!validSpace(draft.admissionSpace)) return QueuePlan::Invalid;
    job=std::move(draft);
    return QueuePlan::Ready;
}

bool InstallController::canStartQueuedStep() const {
    // Do not read activeBgdlJob_ through its conversion operator: it consumes
    // the preparation-frame deferral. An Idle controller cannot have BGDL armed.
    return !installedDataProtectionActive() && !ownsQueuedStep() && !busy() && !zipRecoveryAvailable_.load() &&
        static_cast<InstallStatus::State>(state_.load()) == InstallStatus::State::Idle;
}

bool InstallController::startQueuedStep(const queue::Session& session, queue::Token token) {
    const auto* claimed = session.find(token.job);
    if (!claimed || !(session.activeToken() == token)) return false;
    const auto& job = *claimed;
    if (!queueProtectionActive() || !canStartQueuedStep() || !token.job || !token.serial || token.job != job.id ||
        job.state != queue::State::Running || token.step != job.nextStep ||
        token.step >= job.steps.size() || job.steps[token.step].state != queue::State::Running ||
        !job.routing.matches(settings_)) return false;
    const auto& step = job.steps[token.step];
    if(!step.savedZipPath.empty()) {
        // A saved archive is selected by app-specific metadata, not a raw
        // arbitrary path. Recheck the exact destination at dispatch too.
        const auto saved=savedZips(job.appId,job.titleId);
        const auto it=std::find_if(saved.begin(),saved.end(),[&](const SavedZipArchive& z){
            return z.archivePath==step.savedZipPath && z.target==step.destination;
        });
        if(it==saved.end())return false;
        StorageManager storage; uint64_t size=0;
        for(unsigned part=0;part<it->partCount;++part) {
            const auto path=it->partCount==1?it->archivePath:savedZipPartPath(it->archivePath,part);
            const int64_t n=storage.fileSize(path); if(n<=0)return false;
            size=saturatingSpaceAdd(size,static_cast<uint64_t>(n));
        }
        if(size!=step.expectedBytes)return false;
    }
    queuedToken_ = token;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    queuedCommunityTransferGeneration_.store(0,std::memory_order_relaxed);
#endif
    queueTransferPausable_.store(false,std::memory_order_release);
    bindQueuedSignals(nullptr);
    queueLiveStaging_.reset();
    queueObservedPayload_.store(0, std::memory_order_release);
    queuedDispatching_ = true;
    queuedSavedZipPath_.clear();
    // Reset fields even if requestInstall fails synchronously before launching a
    // worker. In particular a previous plugin/BGDL must not leak its outcome.
    needsReboot_.store(false);
    archiveSourceUnavailable_.store(false);
    liveAreaOk_.store(false);
    current_.store(0); total_.store(step.expectedBytes); speed_.store(0);
    resultShownAtMs_.store(0);
    setFileName(step.fileName.c_str());
    setTitleId(""); setInstallPath(""); setStage("Preparing");
    setPendingCatalogMeta(job.appId, job.version, job.versionDate,
                          job.releaseRevision, job.titleId);
    if(job.suspended) {
        const bool restored=restoreSuspended(job,token);
        queuedDispatching_=false;
        if(!restored) {queuedToken_={};setStage("Idle");setState(InstallStatus::State::Idle,"Ready");}
        return restored;
    }
    bool primaryHomebrewDownload = false;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    primaryHomebrewDownload = step.primaryHomebrewDownload;
#endif
    const bool started = !step.savedZipPath.empty()
        ?requestSavedZipExtraction(job.appId,job.titleId,step.savedZipPath)
        :requestInstall(step.url, step.fileName, step.destination,
            step.zrif, step.linkType, step.contentId, job.name, step.expectedBytes,
            step.pluginSection, step.pluginLine, false, primaryHomebrewDownload); // no stale space approval
    queuedDispatching_ = false;
    if (!started && static_cast<InstallStatus::State>(state_.load()) == InstallStatus::State::Idle) {
        setStage("Preparing");
        setState(InstallStatus::State::Failed, ::psvitaalive::L(::psvitaalive::TextId::InstMsgCouldNotCreateJob));
    }
    // True means ownership accepted, not success or even worker launch.
    return true;
}

void InstallController::bindQueuedSignals(DownloadJob* job) {
    queuedPauseFlag_=job?job->pauseRequested:nullptr;
    queuedManualFlag_=job?job->manualPauseRequested:nullptr;
    queuedCancelFlag_=job?job->cancelRequested:nullptr;
}
void InstallController::discardSuspended(uint64_t id) {
    for(auto& entry:suspendedDownloads_)if(entry.job==id)entry.discard=true;
    // Never erase/move DownloadManager jobs while the active worker uses one.
    if(!ownsQueuedStep() && !busy())cleanupDiscardedSuspended();
}
void InstallController::cleanupDiscardedSuspended() {
    if(ownsQueuedStep() || !workerDone_.load(std::memory_order_acquire) || busy())return;
    if(workerThread_>=0) {
        sceKernelWaitThreadEnd(workerThread_,nullptr,nullptr);
        sceKernelDeleteThread(workerThread_);workerThread_=-1;
    }
    for(auto it=suspendedDownloads_.begin();it!=suspendedDownloads_.end();) {
        if(!it->discard){++it;continue;}
        const bool ok=downloads_.cleanupCompletedJob(it->downloadId);
        if(!ok)diagnostics::log("[Queue] cancelled staging cleanup incomplete; physical bytes still charged");
        it=suspendedDownloads_.erase(it);
    }
}
bool InstallController::restoreSuspended(const queue::Job& job,queue::Token token) {
    if(!workerDone_.load(std::memory_order_acquire))return false;
    if(workerThread_>=0) {
        sceKernelWaitThreadEnd(workerThread_,nullptr,nullptr);
        sceKernelDeleteThread(workerThread_);workerThread_=-1;
    }
    const auto it=std::find_if(suspendedDownloads_.begin(),suspendedDownloads_.end(),[&](const auto& entry){
        return !entry.discard && entry.job==job.id && entry.step==token.step;
    });
    if(it==suspendedDownloads_.end())return false;
    auto* download=downloads_.findJob(it->downloadId);
    const auto& step=job.steps[token.step];
    if(!download || download->state!=DownloadState::Paused || download->url!=step.url ||
        download->temporaryPath!=it->temporaryPath || download->cancelRequested->load())return false;
    activeJobId_=it->downloadId;activeDisplayTitle_=it->displayTitle;
    activeFileName_=step.fileName;activeZipDestination_=step.destination;
    activeZrif_=step.zrif;activeContentId_=step.contentId;activeLinkType_=step.linkType;
    activePluginSection_=step.pluginSection;activePluginLine_=step.pluginLine;
    activeBgdlJob_=false;savedZipMode_=false;
    installCancelRequested_.store(false,std::memory_order_release);
    queueObservedPayload_.store(it->payloadBound,std::memory_order_release);
    bindQueuedSignals(download);
    download->manualPauseRequested->store(false,std::memory_order_release);
    current_.store(download->downloadedSize);total_.store(download->expectedSize);speed_.store(0);
    setFileName(step.fileName.c_str());setStage("Paused");
    setState(InstallStatus::State::Paused,::psvitaalive::L("DOWNLOAD_PAUSED_NOTE"));
    suspendedDownloads_.erase(it);
    // Explicit Play clears the native retry budget as well as the model's.
    // Failure to start must remain a typed recoverable hold, not a phantom
    // manual pause or a running owner that never receives bytes.
    const bool started=resumeDownloadImpl(!job.explicitResume);
    if(!started) {
        if(downloadPreflightStatusKey(queryLinkConnectivity())) {
            download->pausedForInternet=true;
        } else if(!download->pausedForSpace) {
            download->retainedFailure=true;
        }
        diagnostics::log("[Queue] resume deferred job="+std::to_string(token.job)+
            " serial="+std::to_string(token.serial));
    } else {
        diagnostics::log("[Queue] resume started job="+std::to_string(token.job)+
            " serial="+std::to_string(token.serial));
    }
    return true;
}
bool InstallController::suspendQueuedStep(queue::Session& session,const QueuedInstallObservation& observation,
        uint64_t nowUs,bool manual,bool global,bool linkReady,queue::Hold& reason) {
    using S=InstallStatus::State;
    const auto token=observation.token;
    if(!ownsQueuedStep() || !(queuedToken_==token) || !(session.activeToken()==token) ||
       session.cancelRequested() || installCancelRequested_.load(std::memory_order_acquire) ||
       !workerDone_.load(std::memory_order_acquire) || zipRecoveryAvailable_.load() ||
       observation.status.state!=static_cast<S>(state_.load()))return false;
    const auto* job=session.find(token.job);
    if(!job || token.step>=job->steps.size())return false;
    if(observation.status.state==S::Failed && activeJobId_.empty() &&
       (observation.status.stage=="Network" || observation.status.stage=="Space")) {
        reason=observation.status.stage=="Network"?queue::Hold::Network:queue::Hold::Space;
        if(!session.deferUnstarted(token,reason,nowUs))return false;
        queuedAcknowledging_=true;acknowledgeResult();queuedAcknowledging_=false;
        queuedToken_={};bindQueuedSignals(nullptr);return true;
    }
    if(observation.status.state!=S::Paused || activeJobId_.empty() ||
        job->steps[token.step].component==queue::Component::SystemPackage ||
        job->steps[token.step].component==queue::Component::SavedZip)return false;
    if(workerThread_>=0) {
        sceKernelWaitThreadEnd(workerThread_,nullptr,nullptr);
        sceKernelDeleteThread(workerThread_);workerThread_=-1;
    }
    auto* download=downloads_.findJob(activeJobId_);
    if(!download || download->state!=DownloadState::Paused || download->cancelRequested->load())return false;
    if(manual || (!global && download->manualPauseRequested->load(std::memory_order_acquire)))
        reason=queue::Hold::Manual;
    else if(global && download->manualPauseRequested->load())reason=queue::Hold::None;
    else if(download->pausedForSpace)reason=queue::Hold::Space;
    else if(!linkReady || downloadPreflightStatusKey(queryLinkConnectivity()) || download->pausedForInternet)
        reason=queue::Hold::Network;
    else if(download->pausedForConnectivity)reason=queue::Hold::Retry;
    else if(download->retainedFailure)reason=queue::Hold::Exhausted;
    else reason=queue::Hold::Exhausted; // unexpected native stop, not a user pause
    SuspendedDownload entry;
    entry.job=token.job;entry.step=token.step;entry.downloadId=activeJobId_;
    entry.temporaryPath=download->temporaryPath;entry.displayTitle=activeDisplayTitle_;
    entry.savedBytes=download->downloadedSize;
    entry.payloadBound=std::max(std::max(download->expectedSize,job->steps[token.step].expectedBytes),
        queueObservedPayload_.load(std::memory_order_acquire));
    entry.spaceRetryNeed=download->spaceRetryNeed;
    if(!session.suspend(token,reason,true,entry.savedBytes,download->expectedSize,nowUs))return false;
    reason=session.find(token.job)->hold;
    suspendedDownloads_.push_back(std::move(entry));
    activeJobId_.clear();activeZrif_.clear();activeContentId_.clear();
    queuedToken_={};queuedSavedZipPath_.clear();bindQueuedSignals(nullptr);
    queueTransferPausable_.store(false,std::memory_order_release);queueLiveStaging_.reset();
    current_.store(0);total_.store(0);speed_.store(0);
    setStage("Idle");setState(S::Idle,::psvitaalive::L(::psvitaalive::TextId::InstMsgReady));
    diagnostics::log("[Queue] suspended job="+std::to_string(token.job)+" reason="+std::to_string(static_cast<int>(reason)));
    cleanupDiscardedSuspended();
    return true;
}
bool InstallController::pauseQueuedStep(queue::Token token) {
    // Stable shared flags are bound before worker launch. The main thread
    // never inspects or searches the worker's movable DownloadJob vector.
    if(!ownsQueuedStep() || !(queuedToken_==token) ||
       static_cast<InstallStatus::State>(state_.load())!=InstallStatus::State::Downloading ||
       !queueTransferPausable_.load(std::memory_order_acquire) ||
       workerDone_.load(std::memory_order_acquire) || !queuedPauseFlag_ || !queuedManualFlag_ ||
       !queuedCancelFlag_ || queuedCancelFlag_->load(std::memory_order_acquire))return false;
    if(queuedManualFlag_->exchange(true,std::memory_order_acq_rel))return false;
    queuedPauseFlag_->store(true,std::memory_order_release);
    return true;
}

bool InstallController::resumeQueuedStep(queue::Token token) {
    return ownsQueuedStep() && queuedToken_ == token && resumeDownloadImpl(false);
}

bool InstallController::cancelQueuedStep(queue::Token token) {
    if (!ownsQueuedStep() || !(queuedToken_ == token)) return false;
    using S = InstallStatus::State;
    const auto s = static_cast<S>(state_.load());
    if (s == S::Downloading && activeBgdlJob_.active) {
        // The handoff has not yet run on the main thread. After submission we
        // cannot cancel the system task through the internal installer.
        activeBgdlJob_ = false;
        setStage("Cancelled");
        setState(S::Cancelled, ::psvitaalive::L(::psvitaalive::TextId::InstMsgDownloadCancelled));
        return true;
    }
    if ((s == S::Downloading || s == S::Paused) && !activeJobId_.empty()) {
        cancelImpl();
        return true;
    }
    if (s == S::Installing && workerThread_ >= 0 &&
        !workerDone_.load(std::memory_order_acquire) &&
        (savedZipMode_ || !isPluginLinkType(activeLinkType_))) {
        cancelImpl();
        return true;
    }
    return false; // critical copy, cleanup, or already terminal
}

bool InstallController::resolveQueuedZip(queue::Token token, bool keep, std::string* savedPath) {
    if (!ownsQueuedStep() || !(queuedToken_ == token) || busy()) return false;
    queuedResolving_ = true;
    std::string path;
    const bool ok = resolveZipRecovery(keep, &path);
    queuedResolving_ = false;
    if (ok) queuedSavedZipPath_ = path;
    if (savedPath) *savedPath = ok ? path : std::string();
    return ok;
}

QueuedInstallObservation InstallController::pollQueuedStep() const {
    if (!ownsQueuedStep()) return {};
    return {queuedToken_, status()};
}

bool InstallController::settleQueuedStep(queue::Session& session, const QueuedInstallObservation& observation) {
    using S = InstallStatus::State;
    const auto token = observation.token;
    const auto& observed = observation.status;
    if (!ownsQueuedStep() || !(queuedToken_ == token) || !(session.activeToken() == token) ||
        busy() || zipRecoveryAvailable_.load() || observed.zipRecoveryAvailable ||
        observed.state != static_cast<S>(state_.load())) return false;
    if (observed.state != S::Completed && observed.state != S::Failed &&
        observed.state != S::Cancelled) return false;
    queue::Outcome outcome = observed.state == S::Completed
        ? (observed.stage == "BGDL" ? queue::Outcome::HandedOff : queue::Outcome::Completed)
        : observed.state == S::Failed ? queue::Outcome::Failed : queue::Outcome::Cancelled;
    queue::ResultDetails details;
    details.stage = observed.stage;
    details.fileName = observed.fileName;
    details.installPath = observed.installPath;
    details.titleId = observed.titleId;
    details.savedZipPath = queuedSavedZipPath_;
    details.liveAreaOk = observed.liveAreaOk;
    details.needsReboot = observed.needsReboot;
    details.archiveSourceUnavailable = observed.archiveSourceUnavailable;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    if(outcome==queue::Outcome::Completed)
        details.communityTransferGeneration=queuedCommunityTransferGeneration_.load(std::memory_order_relaxed);
#endif
    if (!session.settle(token, outcome, true, observed.needsReboot, observed.message, std::move(details)))
        return false;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    // The worker has exited before settlement. Producer ownership is exclusive.
    if(const auto* job=session.find(token.job)){
        const auto generation=queue::completedCommunityDownloadGeneration(*job);
        if(generation&&generation==betaDownloadOutbox_.captureGeneration()){
            std::array<unsigned char,16> random{};
            if(RAND_bytes(random.data(),static_cast<int>(random.size()))==1)
                betaDownloadOutbox_.publish(generation,job->appId,beta_download::makeUuidV4(random));
        }
    }
#endif
    queuedAcknowledging_ = true;
    acknowledgeResult();
    queuedAcknowledging_ = false;
    queuedToken_ = {};
    bindQueuedSignals(nullptr);
    queueTransferPausable_.store(false,std::memory_order_release);
    queuedSavedZipPath_.clear();
    cleanupDiscardedSuspended();
    return true;
}

InstallStatus InstallController::status() const {
    if (activeBgdlJob_) {
        // The UI has already submitted the preparation frame. Execute BGDL now,
        // still on the main thread, without the new worker-thread path that caused
        // the regression.
        InstallController* self = const_cast<InstallController*>(this);
        self->activeBgdlJob_ = false;
        const std::string title = self->activeBgdlTitle_;
        const std::string url = self->activeBgdlUrl_;
        const std::string linkType = self->activeBgdlLinkType_;
        const std::string zrif = self->activeZrif_;
        const std::string contentId = self->activeContentId_;

        self->setMessage(::psvitaalive::L(::psvitaalive::TextId::InstMsgPreparingLicense));
        if (!BgdlClient::instance().available() && !BgdlClient::instance().init()) {
            self->setState(InstallStatus::State::Failed,
                           "BGDL unavailable on this device. Try again or check plugins.");
            self->resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            diagnostics::log("[Installer] PKG BGDL failed: BGDL unavailable");
        } else {
            self->setMessage(::psvitaalive::L(::psvitaalive::TextId::InstMsgQueuingBgdl));
            PkgBgdlRequest preq;
            preq.title = title;
            preq.url = url;
            preq.zrif = zrif;
            preq.contentId = contentId;
            preq.type = PkgBgdlInstaller::typeFromLinkType(linkType);
            if (preq.zrif.empty() && !preq.contentId.empty() &&
                (preq.type == BgdlTaskType::Game || preq.type == BgdlTaskType::Psp)) {
                if (preq.contentId.find("-NPU") != std::string::npos ||
                    preq.contentId.find("-ULES") != std::string::npos ||
                    preq.contentId.find("-ULUS") != std::string::npos ||
                    preq.contentId.find("-UCUS") != std::string::npos ||
                    preq.contentId.find("-NPE") != std::string::npos ||
                    preq.contentId.find("-NPJ") != std::string::npos ||
                    preq.contentId.find("-NPH") != std::string::npos ||
                    linkType.find("PSP") != std::string::npos ||
                    linkType.find("PS1") != std::string::npos ||
                    linkType.find("PSX") != std::string::npos) {
                    preq.type = BgdlTaskType::Psp;
                }
            }
            const PkgBgdlResult bg = PkgBgdlInstaller::enqueue(preq);
            if (bg.ok) {
                self->setFileName(title.c_str());
                self->setStage("BGDL");
                self->setInstallPath("");
                self->setTitleId("");
                self->liveAreaOk_.store(false);
                char msg[384];
                sceClibSnprintf(msg, sizeof(msg),
                    ::psvitaalive::L(::psvitaalive::TextId::InstMsgQueuedBgdl),
                    title.c_str());
                self->setState(InstallStatus::State::Completed, msg);
                self->resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
                diagnostics::log(std::string("[Installer] PKG BGDL queued id=") + std::to_string(bg.bgdlId) +
                                 " title=" + title);
            } else {
                const char* failMsg = bg.message.empty()
                    ? ::psvitaalive::L(::psvitaalive::TextId::InstMsgBgdlLicenseFailed)
                    : bg.message.c_str();
                self->setState(InstallStatus::State::Failed, failMsg);
                self->resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
                diagnostics::log(std::string("[Installer] PKG BGDL failed: ") + failMsg);
            }
        }
    }

    // The UI must not acknowledge/advance a finished job until the worker's
    // final metadata and cleanup operations have finished.
    const bool priorWorkerFinishing =
        workerThread_ >= 0 && !workerDone_.load(std::memory_order_acquire);
    if (!priorWorkerFinishing)
        const_cast<InstallController*>(this)->maybeAutoAcknowledgeResult();

    InstallStatus result;
    result.state = static_cast<InstallStatus::State>(state_.load());
    if (priorWorkerFinishing &&
        (result.state == InstallStatus::State::Completed ||
         result.state == InstallStatus::State::Failed ||
         result.state == InstallStatus::State::Cancelled)) {
        // Prevent Install All from advancing early. Keep the current overlay
        // until the background worker publishes workerDone_ with release order.
        result.state = InstallStatus::State::Installing;
    }
    result.current = current_.load();
    result.total = total_.load();
    result.bytesPerSecond = speed_.load();
    result.fileName = fileName_;
    result.stage = stage_;
    result.message = message_;
    if(result.state==InstallStatus::State::Failed && result.stage=="Space") {
        result.spaceRequired=preflightRequired_; result.spaceFree=preflightFree_;
        result.spaceFinalEstimate=preflightFinalEstimate_; result.spaceTemporary=preflightTemporary_;
    }
    result.installPath = installPath_;
    result.titleId = titleId_;
    result.liveAreaOk = liveAreaOk_.load();
    result.archiveSourceUnavailable = archiveSourceUnavailable_.load(std::memory_order_acquire);
    result.needsReboot = needsReboot_.load();
    result.zipRecoveryAvailable = zipRecoveryAvailable_.load();
    result.zipRecoveryMayBeCorrupt = zipRecoveryMayBeCorrupt_.load();
    if (result.zipRecoveryAvailable) {
        result.zipRecoveryPath = zipRecoveryPath_;
        result.zipRecoveryExtractPath = zipRecoveryExtractPath_;
    }
    result.resultAutoCloseRemainingMs = 0;
    if (result.state == InstallStatus::State::Completed && !ownsQueuedStep()) {
        const uint64_t shown = resultShownAtMs_.load();
        if (shown != 0) {
            const uint64_t now = sceKernelGetSystemTimeWide() / 1000ULL;
            const uint64_t elapsed = (now > shown) ? (now - shown) : 0;
            if (elapsed < RESULT_AUTO_DISMISS_MS)
                result.resultAutoCloseRemainingMs = RESULT_AUTO_DISMISS_MS - elapsed;
        }
    }
    return result;
}

void InstallController::maybeAutoAcknowledgeResult() {
    if (ownsQueuedStep()) return;
    const auto s = static_cast<InstallStatus::State>(state_.load());
    if (s != InstallStatus::State::Completed) return;
    if (needsReboot_.load()) return; // wait for reboot modal
    const uint64_t shown = resultShownAtMs_.load();
    if (shown == 0) return;
    const uint64_t now = sceKernelGetSystemTimeWide() / 1000ULL;
    if (now >= shown && (now - shown) >= RESULT_AUTO_DISMISS_MS) {
        diagnostics::log("[Installer] success result auto-dismiss after timeout");
        acknowledgeResult();
    }
}

void InstallController::setMessage(const char* text) {
    if (!text) text = "";
    sceClibSnprintf(message_, sizeof(message_), "%s", text);
}
void InstallController::setFileName(const char* text) {
    if (!text) text = "";
    sceClibSnprintf(fileName_, sizeof(fileName_), "%s", text);
}
void InstallController::setStage(const char* text) {
    if (!text) text = "";
    sceClibSnprintf(stage_, sizeof(stage_), "%s", text);
}
void InstallController::setInstallPath(const char* text) {
    if (!text) text = "";
    sceClibSnprintf(installPath_, sizeof(installPath_), "%s", text);
}
void InstallController::setTitleId(const char* text) {
    if (!text) text = "";
    sceClibSnprintf(titleId_, sizeof(titleId_), "%s", text);
}
void InstallController::setState(InstallStatus::State state, const char* message) {
    setMessage(message);
    state_.store(static_cast<int>(state));
    const bool jobActive = (state == InstallStatus::State::Downloading ||
                            state == InstallStatus::State::Installing);
    // The session owns both locks across steps, pauses and cleanup tails.
    if (!queueProtectionActive() && !installedDataProtectionActive()) {
        if (jobActive) lockShellDuringJob();
        else unlockShellDuringJob();
    }
}

void InstallController::startKeepAwakeThread() {
    if (keepAwakeThread_ >= 0) return;
    keepAwakeStop_.store(false);
    InstallController* self = this;
    keepAwakeThread_ = sceKernelCreateThread(
        "PSVitaAliveKeepAwake",
        &InstallController::keepAwakeEntry,
        0x10000100,
        0x1000,
        0,
        0,
        nullptr);
    if (keepAwakeThread_ < 0) {
        keepAwakeStop_.store(true);
        diagnostics::log("[Installer] keep-awake thread create failed");
        return;
    }
    const int st = sceKernelStartThread(keepAwakeThread_, sizeof(self), &self);
    if (st < 0) {
        sceKernelDeleteThread(keepAwakeThread_);
        keepAwakeThread_ = -1;
        keepAwakeStop_.store(true);
        diagnostics::log("[Installer] keep-awake thread start failed");
        return;
    }
    diagnostics::log("[Installer] keep-awake thread started (anti-suspend + screen on while busy)");
}

void InstallController::stopKeepAwakeThread() {
    if (keepAwakeThread_ < 0) return;
    keepAwakeStop_.store(true);
    // Power thread wakes within one second and releases its own lock.
    sceKernelWaitThreadEnd(keepAwakeThread_, nullptr, nullptr);
    sceKernelDeleteThread(keepAwakeThread_);
    keepAwakeThread_ = -1;
}

bool InstallController::tryLockShell() {
    if (shellLocked_ || !shellUtilReady_) return false;
    if (sceShellUtilLock(SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN) < 0) return false;
    if (sceShellUtilLock(SCE_SHELL_UTIL_LOCK_TYPE_POWEROFF_MENU) < 0) {
        sceShellUtilUnlock(SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN);
        return false;
    }
    shellLocked_ = true;
    return true;
}

void InstallController::lockShellDuringJob() {
    if (shellLocked_) return;
    if (!tryLockShell()) {
        diagnostics::log("[Installer] shell protection acquisition failed");
        return;
    }
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    diagnostics::log("[Installer] shell locked: PS blocked, soft power-off menu blocked");
}

void InstallController::unlockShellDuringJob() {
    if (!shellLocked_) return;
    if (shellUtilReady_) {
        sceShellUtilUnlock(SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN);
        sceShellUtilUnlock(SCE_SHELL_UTIL_LOCK_TYPE_POWEROFF_MENU);
    }
    shellLocked_ = false;
    diagnostics::log("[Installer] shell unlocked");
}


int InstallController::keepAwakeEntry(SceSize args, void* argp) {
    (void)args;
    InstallController* self = nullptr;
    if (argp) std::memcpy(&self, argp, sizeof(self));
    if (!self) return -1;
    // One thread owns the kernel power lock, independently of shell locks.
    bool powerLocked=false, activePreviously=false, tickFailed=false;
    unsigned retryLockTicks=0;
    const auto releasePower=[&]() {
        if(!powerLocked)return;
        const int rc=sceKernelPowerUnlock(SCE_KERNEL_POWER_TICK_DEFAULT);
        if(rc<0) {
            diagnostics::log("[Power] unlock failed rc="+std::to_string(rc));
            return;
        }
        powerLocked=false;
        diagnostics::log("[Power] idle timers unlocked");
    };
    while (!self->keepAwakeStop_.load(std::memory_order_acquire)) {
        // Avoid reading mutable native worker thread handles here.
        const auto state=static_cast<InstallStatus::State>(self->state_.load(std::memory_order_acquire));
        const bool active=self->queueProtectionActive() || self->installedDataProtectionActive() ||
            !self->workerDone_.load(std::memory_order_acquire) ||
            state==InstallStatus::State::Downloading || state==InstallStatus::State::Installing ||
            state==InstallStatus::State::Paused;
        if(active) {
            if(!activePreviously)retryLockTicks=0;
            if(!powerLocked && retryLockTicks==0) {
                const int rc=sceKernelPowerLock(SCE_KERNEL_POWER_TICK_DEFAULT);
                powerLocked=rc>=0;
                diagnostics::log("[Power] lock rc="+std::to_string(rc));
                retryLockTicks=30;
            }
            if(retryLockTicks)--retryLockTicks;
            const int rc=sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            if(rc<0 && !tickFailed)diagnostics::log("[Power] default tick failed rc="+std::to_string(rc));
            tickFailed=rc<0;
            if(rc<0)sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
        } else {
            releasePower();
            tickFailed=false;
        }
        activePreviously=active;
        sceKernelDelayThread(1000 * 1000);
    }
    releasePower();
    return 0;
}

int InstallController::workerEntry(SceSize args, void* argp) {
    (void)args;
    InstallController* self = nullptr;
    if (argp) std::memcpy(&self, argp, sizeof(self));
    return self ? self->workerMain() : -1;
}


int InstallController::workerSavedZipMain() {
    const std::string path = savedZipPath_;
    const std::string target = savedZipTarget_;
    const std::string infoPath = savedZipInfoPath_;
    uint64_t startedUs = 0;
    dispatcher_.setPspTarget(settings_.pspTarget);
    dispatcher_.setPspMediaFormat(settings_.pspMediaFormat);
    dispatcher_.setPspStorage(settings_.pspStorage);
    const InstallDispatchResult result = dispatcher_.installFile(
        path,
        [&](const InstallDispatchProgress& progress) {
            current_.store(progress.current);
            total_.store(progress.total);
            if (progress.stage == InstallDispatchProgress::Extracting) {
                setStage("Extracting");
                const uint64_t now = sceKernelGetProcessTimeWide();
                if (!startedUs) startedUs = now;
                const uint64_t elapsed = now - startedUs;
                speed_.store(elapsed >= 2000000ULL && progress.current > 0
                    ? (progress.current * 1000000ULL) / elapsed : 0);
            } else {
                speed_.store(0);
                setStage("Installing");
            }
            if (!progress.message.empty()) setMessage(progress.message.c_str());
        },
        [this]() { return installCancelRequested_.load(std::memory_order_acquire); },
        target, std::string(), true, savedZipPartCount_ > 1);
    if (result == InstallDispatchResult::Ok) {
        const bool staged = dispatcher_.lastZipUsedStagedMoves();
        // All ZIP entries and whole-directory relocations completed successfully.
        // Delete only the selected archive; other recovery ZIPs of the app stay.
        const bool removed=removeSavedZipArchive(path,infoPath,savedZipPartCount_);
        diagnostics::log(std::string("[Installer] offline ZIP result moved_deep_folders=") +
                         (staged ? "yes" : "no") +
                         " archive_deleted=" + (removed ? "yes" : "no") +
                         " target=" + target);
        setInstallPath(target.c_str());
        setStage("Completed");
        setState(InstallStatus::State::Completed,
                 removed ? "Saved ZIP extracted and removed successfully"
                         : "ZIP extracted, but could not delete the saved archive");
    } else {
        const bool cancelled = result == InstallDispatchResult::Cancelled;
        const std::string error = cancelled ? "ZIP extraction cancelled (saved ZIP preserved)"
            : (dispatcher_.lastError().empty()
                ? "ZIP extraction failed" : dispatcher_.lastError());
        diagnostics::log("[Installer] offline ZIP extraction interrupted (archive preserved): " + error);
        zipRecoveryPath_ = path;
        zipRecoveryExtractPath_ = target;
        zipRecoveryInfoPath_ = infoPath;
        zipRecoveryJobId_.clear();
        zipRecoveryPartCount_ = savedZipPartCount_;
        zipRecoveryMayBeCorrupt_.store(!cancelled && looksLikeDamagedZipError(error));
        // A cancelled offline ZIP remains available from the saved ZIP list.
        zipRecoveryAvailable_.store(!cancelled);
        setStage(cancelled ? "Cancelled" : "ZipRecovery");
        setState(cancelled ? InstallStatus::State::Cancelled
                           : InstallStatus::State::Failed, error.c_str());
    }
    resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
    savedZipMode_ = false;
    savedZipPartCount_ = 1;
    workerDone_.store(true, std::memory_order_release);
    return 0;
}

int InstallController::workerMain() {
    if (savedZipMode_) return workerSavedZipMain();
    if (activeBgdlJob_) {
        activeBgdlJob_ = false;
        const std::string title = activeBgdlTitle_;
        const std::string url = activeBgdlUrl_;
        const std::string linkType = activeBgdlLinkType_;
        const std::string zrif = activeZrif_;
        const std::string contentId = activeContentId_;
        setMessage(::psvitaalive::L(::psvitaalive::TextId::InstMsgPreparingLicense));
        if (!BgdlClient::instance().available() && !BgdlClient::instance().init()) {
            setState(InstallStatus::State::Failed,
                     "BGDL unavailable on this device. Try again or check plugins.");
            resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            workerDone_.store(true, std::memory_order_release);
            return 0;
        }
        setMessage(::psvitaalive::L(::psvitaalive::TextId::InstMsgQueuingBgdl));
        PkgBgdlRequest preq;
        preq.title = title;
        preq.url = url;
        preq.zrif = zrif;
        preq.contentId = contentId;
        preq.type = PkgBgdlInstaller::typeFromLinkType(linkType);
        if (preq.zrif.empty() && !preq.contentId.empty() &&
            (preq.type == BgdlTaskType::Game || preq.type == BgdlTaskType::Psp)) {
            if (preq.contentId.find("-NPU") != std::string::npos ||
                preq.contentId.find("-ULES") != std::string::npos ||
                preq.contentId.find("-ULUS") != std::string::npos ||
                preq.contentId.find("-UCUS") != std::string::npos ||
                preq.contentId.find("-NPE") != std::string::npos ||
                preq.contentId.find("-NPJ") != std::string::npos ||
                preq.contentId.find("-NPH") != std::string::npos ||
                linkType.find("PSP") != std::string::npos ||
                linkType.find("PS1") != std::string::npos ||
                linkType.find("PSX") != std::string::npos) {
                preq.type = BgdlTaskType::Psp;
            }
        }
        diagnostics::log(std::string("[Installer] PKG via PkgBgdlInstaller (worker) type=") +
                         std::to_string(static_cast<int>(preq.type)) +
                         " zrif=" + (zrif.empty() ? "no" : "yes"));
        const PkgBgdlResult bg = PkgBgdlInstaller::enqueue(preq);
        if (bg.ok) {
            setFileName(title.c_str());
            setStage("BGDL");
            setInstallPath("");
            setTitleId("");
            liveAreaOk_.store(false);
            char msg[384];
            sceClibSnprintf(msg, sizeof(msg),
                ::psvitaalive::L(::psvitaalive::TextId::InstMsgQueuedBgdl),
                title.c_str());
            setState(InstallStatus::State::Completed, msg);
            resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            diagnostics::log(std::string("[Installer] PKG BGDL queued id=") + std::to_string(bg.bgdlId) +
                             " title=" + title);
        } else {
            const char* failMsg = bg.message.empty()
                ? ::psvitaalive::L(::psvitaalive::TextId::InstMsgBgdlLicenseFailed)
                : bg.message.c_str();
            setState(InstallStatus::State::Failed, failMsg);
            resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            diagnostics::log(std::string("[Installer] PKG BGDL failed: ") + failMsg);
        }
        workerDone_.store(true, std::memory_order_release);
        return 0;
    }

    const bool downloaded = downloads_.processQueue();
    queueTransferPausable_.store(false,std::memory_order_release);
    DownloadJob* job = downloads_.findJob(activeJobId_);
    if (!downloaded && job && job->state == DownloadState::Paused) {
        current_.store(job->downloadedSize);
        total_.store(job->expectedSize);
        speed_.store(0);
        setStage("Paused");
        setState(InstallStatus::State::Paused, job->pausedForSpace
            ? ::psvitaalive::L("QUEUE_NO_SPACE") : job->retainedFailure
            ? ::psvitaalive::L("NET_PAUSED_KEEP")
            : (job->pausedForConnectivity
            ? ::psvitaalive::L(downloadPreflightStatusKey(queryLinkConnectivity())
                ? "NET_PAUSED_AUTO_LINK" : "NET_PAUSED_AUTO_SOURCE")
            : ::psvitaalive::L("DOWNLOAD_PAUSED_NOTE")));
        diagnostics::log("[Installer] download paused without installation job=" + activeJobId_);
        workerDone_.store(true, std::memory_order_release);
        return 0; // Do not clear the job, partial file, install metadata or queue.
    }
    if (!downloaded || !job || job->state != DownloadState::Completed) {
        const bool cancelled = job && job->state == DownloadState::Cancelled;
        // Only show the service warning when the failing user download
        // actually came from Archive.org and the HTTP client classified
        // its resource as unavailable. Do not label VPK/ZIP/SSL/disk errors
        // from other providers as an Archive outage.
        const bool archiveFailure = !cancelled && job && job->sourceUnavailable &&
            job->url.find("archive.org") != std::string::npos;
        archiveSourceUnavailable_.store(archiveFailure, std::memory_order_release);
        const std::string error = cancelled ? ::psvitaalive::L(::psvitaalive::TextId::InstMsgDownloadCancelled)
            : (job && !job->lastError.empty() ? job->lastError : ::psvitaalive::L(::psvitaalive::TextId::InstMsgDownloadFailed));
        setStage(cancelled ? "Cancelled" : "Error");
        setState(cancelled ? InstallStatus::State::Cancelled : InstallStatus::State::Failed, error.c_str());
        liveAreaOk_.store(false);
        setInstallPath("");
        diagnostics::log(std::string("[Installer] ") + (cancelled ? "download cancelled" : "download failed") + ": " + error);
        if (!activeJobId_.empty()) downloads_.cleanupCompletedJob(activeJobId_);
        activeJobId_.clear();
        activeZrif_.clear();
        activeContentId_.clear();
        resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
        workerDone_.store(true);
        return 0;
    }
    current_.store(0);
    total_.store(0);
    speed_.store(0);
#if defined(PSVA_ACCOUNT_BETA_ENABLED) && !defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
    // Reaching here proves this network job succeeded and its bytes finalized.
    // This is intentionally independent of the result of the subsequent install.
    if (beta_download::countsFinalization(job->betaDownloadGeneration, job->downloadedSize,
                                         job->bytesBeforeTransfer) &&
        job->betaDownloadGeneration == betaDownloadOutbox_.captureGeneration()) {
        std::array<unsigned char,16> random{};
        if (RAND_bytes(random.data(), static_cast<int>(random.size())) == 1) {
            betaDownloadOutbox_.publish(job->betaDownloadGeneration, beta_download::makeUuidV4(random));
        }
    }
#endif
    // With direct segmented ZIP/VPK, DownloadManager has already closed and
    // renamed every range and checked the authoritative combined size.
    // Avoid an unconditional 3-second delay on each successful transfer.
    // Non-segmented/serial installs keep the conservative SD2Vita settle.
    setStage("Installing");
    if (job->segmentedZip) {
        diagnostics::log(std::string("[Installer] segmented ZIP/VPK finalized; skipping 3s storage settle path=") +
                         job->finalPath);
    } else {
        setState(InstallStatus::State::Installing, ::psvitaalive::L(::psvitaalive::TextId::InstMsgFinalizingStorage));
        diagnostics::log(std::string("[Installer] post-download storage settle before extract path=") + job->finalPath);
        sceKernelDelayThread(3000 * 1000); // preserve legacy behavior for serial/joined files
    }
    {
        // Touch the file end so the FS materializes size/metadata before zip_open.
        const SceUID fd = sceIoOpen(job->finalPath.c_str(), SCE_O_RDONLY, 0);
        if (fd >= 0) {
            const SceOff sz = sceIoLseek(fd, 0, SCE_SEEK_END);
            if (sz > 0) current_.store(static_cast<uint64_t>(sz));
            sceIoClose(fd);
            diagnostics::log(std::string("[Installer] storage settle size=") + std::to_string(static_cast<long long>(sz > 0 ? sz : -1)));
        } else {
            diagnostics::log("[Installer] storage settle: open failed (continuing)");
        }
    }
    setState(InstallStatus::State::Installing, ::psvitaalive::L(::psvitaalive::TextId::InstMsgPreparingInstall));
    diagnostics::log(std::string("[Installer] installing job=") + activeJobId_ + " file=" + job->finalPath);

#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    const auto recordVerifiedCommunityTransfer=[&](){
        if(!beta_download::countsFinalization(job->betaDownloadGeneration,job->downloadedSize,
                                               job->bytesBeforeTransfer)||
           job->betaDownloadGeneration!=betaDownloadOutbox_.captureGeneration())return;
        if(job->queueManaged){
            queuedCommunityTransferGeneration_.store(job->betaDownloadGeneration,std::memory_order_relaxed);
        }else{
            std::array<unsigned char,16> random{};
            if(RAND_bytes(random.data(),static_cast<int>(random.size()))==1)
                betaDownloadOutbox_.publish(job->betaDownloadGeneration,pendingAppId_,
                                            beta_download::makeUuidV4(random));
        }
    };
#endif
    // --- Plugin link: copy binary to extract_path + append config.txt line (no VPK/ZIP path) ---
    if (isPluginLinkType(activeLinkType_)) {
        setStage("Plugin");
        setState(InstallStatus::State::Installing, ::psvitaalive::L(::psvitaalive::TextId::InstMsgInstallingPlugin));
        std::string destDir = activeZipDestination_;
        if (destDir.empty()) destDir = "ur0:tai/";
        // Keep extract_path as authored (may be ux0: for rare app-specific plugins).
        if (!destDir.empty() && destDir.back() != '/' && destDir.back() != ':') destDir.push_back('/');

        std::string destName = basenameFromPathOrUrl(activePluginLine_.empty() ? activeFileName_ : activePluginLine_);
        if (destName.find('.') == std::string::npos) {
            destName = basenameFromPathOrUrl(activeFileName_);
        }
        const std::string destPath = destDir + destName;

        StorageManager st;
        if (!st.createDirectories(destDir)) {
            setStage("Error");
            setState(InstallStatus::State::Failed, ::psvitaalive::L(::psvitaalive::TextId::InstMsgCannotCreatePluginDir));
            diagnostics::log(std::string("[Installer] plugin mkdir failed: ") + destDir);
            resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            workerDone_.store(true);
            return 0;
        }


        // Stage the fully downloaded plugin in the destination directory first.
        // The previous plugin must remain intact if read/write/size checks fail.
        const std::string stagePath = destPath + ".psvitaalive.new";
        const std::string backupPath = destPath + ".psvitaalive.bak";
        const bool replacing = st.exists(destPath);

        auto failPluginInstall = [&](const std::string& message) {
            setStage("Error");
            setState(InstallStatus::State::Failed, message.c_str());
            resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
            diagnostics::log("[Installer] plugin install failed: " + message);
            // A failed plugin install must not retain the successfully downloaded
            // binary inside downloads/jobs/ until the next application startup.
            if (!activeJobId_.empty()) downloads_.cleanupCompletedJob(activeJobId_);
            activeJobId_.clear();
            workerDone_.store(true, std::memory_order_release);
        };

        // A leftover backup could be the user's only intact plugin after a
        // power loss. Never delete or overwrite it automatically.
        if (st.exists(backupPath)) {
            failPluginInstall("Existing plugin backup found. Check the .psvitaalive.bak file in VitaShell.");
            return 0;
        }
        if (st.exists(stagePath) && !st.removeFile(stagePath)) {
            failPluginInstall("Could not remove stale plugin staging file");
            return 0;
        }
        const int64_t expectedBytes = st.fileSize(job->finalPath);
        if (expectedBytes <= 0) {
            failPluginInstall(::psvitaalive::L(::psvitaalive::TextId::InstMsgCannotOpenPlugin));
            return 0;
        }

        const SceUID in = sceIoOpen(job->finalPath.c_str(), SCE_O_RDONLY, 0);
        if (in < 0) {
            failPluginInstall(::psvitaalive::L(::psvitaalive::TextId::InstMsgCannotOpenPlugin));
            return 0;
        }
        const SceUID out = sceIoOpen(stagePath.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (out < 0) {
            sceIoClose(in);
            failPluginInstall(::psvitaalive::L(::psvitaalive::TextId::InstMsgCannotWritePlugin));
            return 0;
        }
        bool copyOk = true, readFailed = false;
        char buf[8 * 1024];
        for (;;) {
            const int n = sceIoRead(in, buf, sizeof(buf));
            if (n < 0) { copyOk = false; readFailed = true; break; }
            if (n == 0) break;
            if (sceIoWrite(out, buf, n) != n) { copyOk = false; break; }
        }
        if (sceIoClose(in) < 0) copyOk = false;
        if (sceIoClose(out) < 0) copyOk = false;
        if (!copyOk || st.fileSize(stagePath) != expectedBytes) {
            st.removeFile(stagePath);
            failPluginInstall(::psvitaalive::L(readFailed
                ? ::psvitaalive::TextId::InstMsgPluginCopyRead
                : ::psvitaalive::TextId::InstMsgPluginCopyWrite));
            return 0;
        }

        // Only now move the existing file aside. If activation or tai config
        // editing fails, restore it; avoid leaving half-copied kernel plugins.
        if (replacing && !st.rename(destPath, backupPath)) {
            st.removeFile(stagePath);
            failPluginInstall("Could not back up the existing plugin");
            return 0;
        }
        if (!st.rename(stagePath, destPath)) {
            if (replacing && !st.rename(backupPath, destPath))
                diagnostics::log("[Installer] URGENT: restore plugin backup manually from " + backupPath);
            st.removeFile(stagePath);
            failPluginInstall("Could not activate the new plugin file");
            return 0;
        }
        diagnostics::log(std::string("[Installer] plugin file installed: ") + destPath);
        setInstallPath(destPath.c_str());

        // Append line exactly as authored. Existing lines are already handled
        // idempotently by TaiConfigEditor (no duplicated config entries).
        std::string cfgErr;
        if (!TaiConfigEditor::appendLineToSection(activePluginSection_, activePluginLine_, &cfgErr)) {
            const std::string msg = cfgErr.empty() ? "Failed to update tai config.txt" : cfgErr;
            // Do not keep a new plugin that failed to activate through taiHEN.
            if (replacing) {
                if (!st.removeFile(destPath) || !st.rename(backupPath, destPath))
                    diagnostics::log("[Installer] URGENT: restore plugin backup manually from " + backupPath);
            } else if (!st.removeFile(destPath)) {
                diagnostics::log("[Installer] failed to remove unconfigured plugin: " + destPath);
            }
            failPluginInstall(msg);
            return 0;
        }
        if (replacing && !st.removeFile(backupPath)) {
            // Plugin is installed, but keep the backup rather than failing a
            // successful installation or deleting any unrelated file.
            diagnostics::log("[Installer] previous plugin backup cleanup pending: " + backupPath);
        }

        needsReboot_.store(true);
        liveAreaOk_.store(false);
        setStage("Done");
        setState(InstallStatus::State::Completed,
            ::psvitaalive::L(::psvitaalive::TextId::InstMsgPluginInstalled));
        resultShownAtMs_.store(0); // no auto-dismiss — UI shows reboot modal
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        recordVerifiedCommunityTransfer();
#endif
        diagnostics::log("[Installer] plugin install completed — reboot required");
        downloads_.cleanupCompletedJob(activeJobId_);
        activeJobId_.clear();
        workerDone_.store(true);
        return 0;
    }


    FormatDetector payloadDetector;
    const DetectResult downloadedPayload = payloadDetector.detectFile(job->finalPath);
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    // Only count verified primary VPKs or catalog Data/Game Files ZIPs.
    // An HTML/error body with an archive extension never counts.
    const bool communityDataZip=beta_download::isCountableDataLink(activeLinkType_);
    if(downloadedPayload.matchedByMagic&&
       downloadedPayload.format==(communityDataZip?FileFormat::Zip:FileFormat::Vpk))
        recordVerifiedCommunityTransfer();
#endif
    // VPK-looking ZIPs are still recoverable when the user requested extraction.
    // Keep this in sync with InstallDispatcher ZIP routing.
    const bool zipRecoveryCandidate = !activeZipDestination_.empty() &&
        (downloadedPayload.format == FileFormat::Zip ||
         shouldExtractZipArchive(
             FormatDetector::extensionOf(job->finalPath),
             true,
             isDataOrGameFilesLinkType(activeLinkType_),
             downloadedPayload.format == FileFormat::Zip ||
                 downloadedPayload.format == FileFormat::Vpk));
    diagnostics::log(std::string("[Installer] ZIP recovery candidate=") +
        (zipRecoveryCandidate ? "yes" : "no") +
        " format=" + toString(downloadedPayload.format) +
        " extract_path=" + (activeZipDestination_.empty() ? "-" : activeZipDestination_));

    // Snapshot job-owned values before the existing persistence function
    // moves the completed ZIP/ranges and frees the download job.
    std::string installArchivePath=job->finalPath;
    const bool installArchiveSegmented=job->segmentedZip;
    const unsigned savedArchiveParts=installArchiveSegmented
        ? (StorageManager().exists(job->finalPath+".range5") ? 6u :
           (StorageManager().exists(job->finalPath+".range3") ? 4u : 2u)) : 1u;
    bool savedBeforeExtraction=false;
    if (zipRecoveryCandidate) {
        zipRecoveryPath_=job->finalPath;
        zipRecoveryExtractPath_=activeZipDestination_;
        zipRecoveryInfoPath_.clear();
        zipRecoveryJobId_=activeJobId_;
        zipRecoveryPartCount_=savedArchiveParts;
        setStage("SavingZip");
        setState(InstallStatus::State::Installing,
                 "Protecting completed ZIP before extraction...");
        if (!persistPendingZipRecovery()) {
            // Never extract without a durable recovery copy. Any interrupted
            // renames remain guarded by the transaction marker until startup.
            setStage("ZipRecovery");
            setState(InstallStatus::State::Failed,
                     "Could not protect completed ZIP; restart PSVitaAlive to recover it.");
            resultShownAtMs_.store(sceKernelGetSystemTimeWide()/1000ULL);
            workerDone_.store(true,std::memory_order_release);
            return 0;
        }
        savedBeforeExtraction=true;
        installArchivePath=zipRecoveryPath_;
        activeJobId_.clear();
        diagnostics::log("[Installer] ZIP protected before extraction: "+installArchivePath);
    }
    std::string directRifPath;
    {
        const DetectResult& dr = downloadedPayload;
        const std::string ext = FormatDetector::extensionOf(installArchivePath);
        const bool isPkg = (dr.format == FileFormat::Pkg) || (ext == "pkg");
        if (isPkg) {
            std::string zrif = activeZrif_;
            if (zrif.empty() && !activeContentId_.empty()) {
                std::string looked;
                if (LicenseHelper::lookupZrifForContentId(activeContentId_, looked)) {
                    zrif = looked;
                    diagnostics::log("[Installer] Direct PKG: zRIF from content_id index");
                }
            }
            if (!zrif.empty()) {
                std::string err;
                if (LicenseHelper::prepareBgdlLicense(zrif, std::string(), directRifPath, err)) {
                    diagnostics::log(std::string("[Installer] Direct PKG: RIF ready at ") + directRifPath);
                } else {
                    diagnostics::log(std::string("[Installer] Direct PKG: license prepare failed: ") + err);
                    directRifPath.clear();
                }
            } else {
                diagnostics::log("[Installer] Direct PKG: no zRIF/content_id — promote without RIF (may fail)");
            }
        }
    }

    // ZIP extract / VPK promote can fail transiently (I/O, promoter glitch, FS lag).
    // Retry with clear UI + logs. EOCD/ZIP64/incomplete: allow a few slower retries
    // (storage may still be flushing the end of a large file); then stop.
    static const int kMaxInstallAttempts = 5;
    static const int kMaxIntegrityAttempts = 3; // EOCD / ZIP64 / incomplete
    InstallDispatchResult result = InstallDispatchResult::InstallFailed;
    std::string lastInstallError;
    int attemptsUsed = 0;
    uint64_t extractStartedUs = 0;
    uint64_t extractLastBytes = 0;
    for (int attempt = 1; attempt <= kMaxInstallAttempts; ++attempt) {
        if (installCancelRequested_.load(std::memory_order_acquire)) {
            result = InstallDispatchResult::Cancelled;
            lastInstallError = "Installation cancelled";
            break;
        }
        attemptsUsed = attempt;
        extractStartedUs = 0;
        extractLastBytes = 0;
        speed_.store(0);
        if (attempt > 1) {
            const bool integrityHint =
                lastInstallError.find("incomplete") != std::string::npos ||
                lastInstallError.find("EOCD") != std::string::npos ||
                lastInstallError.find("ZIP64") != std::string::npos;
            char retryMsg[240];
            if (integrityHint) {
                sceClibSnprintf(
                    retryMsg, sizeof(retryMsg),
                    ::psvitaalive::L(::psvitaalive::TextId::InstMsgRetryIncomplete),
                    attempt, kMaxIntegrityAttempts);
            } else {
                sceClibSnprintf(
                    retryMsg, sizeof(retryMsg),
                    ::psvitaalive::L(::psvitaalive::TextId::InstMsgRetryGeneric),
                    attempt, kMaxInstallAttempts);
            }
            setStage("Retrying");
            setState(InstallStatus::State::Installing, retryMsg);
            diagnostics::log(
                std::string("[Installer] extract/install retry ") +
                std::to_string(attempt) + "/" +
                std::to_string(integrityHint ? kMaxIntegrityAttempts : kMaxInstallAttempts) +
                (integrityHint ? " (integrity/FS settle)" : "") +
                " after: " + lastInstallError);
            // Longer pause when EOCD may be a short FS lag after a big write.
            const int waitMs = integrityHint ? 4000 : 2000;
            for (int waited = 0; waited < waitMs &&
                 !installCancelRequested_.load(std::memory_order_acquire); waited += 100)
                sceKernelDelayThread(100 * 1000);
            if (installCancelRequested_.load(std::memory_order_acquire)) {
                result = InstallDispatchResult::Cancelled;
                lastInstallError = "Installation cancelled";
                break;
            }
        }

        dispatcher_.setPspTarget(settings_.pspTarget);
        dispatcher_.setPspMediaFormat(settings_.pspMediaFormat);
    dispatcher_.setPspStorage(settings_.pspStorage);
        result = dispatcher_.installFile(
            installArchivePath,
            [&](const InstallDispatchProgress& progress) {
                current_.store(progress.current);
                total_.store(progress.total);
                // The download rate cannot estimate ZIP extraction, and Vita
                // Promoter does not expose an honest progress/remaining time.
                // Derive a rolling, byte-based ETA only for extraction stages.
                if (progress.stage == InstallDispatchProgress::Extracting) {
                    setStage("Extracting");
                    const uint64_t now = sceKernelGetProcessTimeWide();
                    if (extractStartedUs == 0 || progress.current < extractLastBytes) {
                        extractStartedUs = now;
                        extractLastBytes = progress.current;
                        speed_.store(0);
                    }
                    const uint64_t elapsed = now - extractStartedUs;
                    if (elapsed >= 2000000ULL && progress.current > 0 &&
                        progress.total > progress.current) {
                        // Average since start avoids very noisy instantaneous
                        // rates on ZIPs containing hundreds of tiny files.
                        speed_.store((progress.current * 1000000ULL) / elapsed);
                    } else if (progress.total <= progress.current) {
                        speed_.store(0);
                    }
                    extractLastBytes = progress.current;
                } else {
                    speed_.store(0);
                    switch (progress.stage) {
                        case InstallDispatchProgress::Promoting: setStage("Promoting"); break;
                        case InstallDispatchProgress::Cleaning: setStage("Cleaning"); break;
                        case InstallDispatchProgress::Completed: setStage("Completed"); break;
                        case InstallDispatchProgress::Error: setStage("Error"); break;
                        case InstallDispatchProgress::Detecting: setStage("Preparing"); break;
                        default: setStage("Installing"); break;
                    }
                }
                if (!progress.message.empty()) setMessage(progress.message.c_str());
                if (!progress.installPath.empty()) setInstallPath(progress.installPath.c_str());
            },
            [this]() { return installCancelRequested_.load(std::memory_order_acquire); },
            activeZipDestination_,
            directRifPath,
            isDataOrGameFilesLinkType(activeLinkType_),
            installArchiveSegmented,
            queue::isPspDlcLink(activeLinkType_)
        );

        if (result == InstallDispatchResult::Ok ||
            result == InstallDispatchResult::Cancelled) {
            break;
        }

        lastInstallError = dispatcher_.lastError().empty()
            ? "Installation failed"
            : dispatcher_.lastError();
        diagnostics::log(
            std::string("[Installer] extract/install attempt ") +
            std::to_string(attempt) + "/" + std::to_string(kMaxInstallAttempts) +
            " failed: " + lastInstallError);

        // Deterministic archive corruption / unsupported formats must not spin retries.
        const bool corruptArchive = looksLikeDamagedZipError(lastInstallError) ||
            lastInstallError.find("Unsupported compression") != std::string::npos ||
            lastInstallError.find("unsupported compression") != std::string::npos ||
            lastInstallError.find("encryption") != std::string::npos;
        const bool hardPermanent =
            isPermanentInstallResult(result) ||
            corruptArchive ||
            lastInstallError.find("cancelled") != std::string::npos ||
            lastInstallError.find("not found") != std::string::npos ||
            lastInstallError.find("empty installation") != std::string::npos ||
            lastInstallError.find("not enough free space") != std::string::npos ||
            lastInstallError.find("cannot prepare ZIP directory:") != std::string::npos ||
            lastInstallError.find("ZIP destination cannot create deep files") != std::string::npos ||
            lastInstallError.find("ZIP preflight probe cleanup failed:") != std::string::npos ||
            lastInstallError.find("cannot test deep ZIP destination safely:") != std::string::npos ||
            lastInstallError.find("cannot create file:") != std::string::npos ||
            lastInstallError.find("mkdir failed:") != std::string::npos ||
            lastInstallError.find("sceIoWrite failed") != std::string::npos;
        if (hardPermanent) {
            diagnostics::log(
                std::string("[Installer] permanent install error — stop retries: ") +
                lastInstallError);
            break;
        }

        // Soft integrity errors: retry a few times with longer delay, then give up.
        const bool integrityError =
            lastInstallError.find("incomplete") != std::string::npos ||
            lastInstallError.find("EOCD") != std::string::npos ||
            lastInstallError.find("ZIP64") != std::string::npos;
        if (integrityError && attempt >= kMaxIntegrityAttempts) {
            diagnostics::log(
                std::string("[Installer] integrity error after ") +
                std::to_string(attempt) + " attempts — stop retries: " + lastInstallError);
            break;
        }
    }

    if (result != InstallDispatchResult::Ok) {
        const bool cancelled = (result == InstallDispatchResult::Cancelled);
        std::string error = cancelled
            ? (dispatcher_.lastError().empty() ? "Installation cancelled" : dispatcher_.lastError())
            : (lastInstallError.empty()
                   ? (dispatcher_.lastError().empty() ? "Installation failed" : dispatcher_.lastError())
                   : lastInstallError);
        if (!cancelled && attemptsUsed > 1) {
            error = "Failed after " + std::to_string(attemptsUsed) + " attempts: " + error;
        }
        // Keep the UI in Installing while a recoverable ZIP is moved out of
        // the transient job. Publish Failed only after recovery metadata is ready.
        setStage(cancelled ? "Cancelled" : (zipRecoveryCandidate ? "RecoveringZip" : "Error"));
        if (cancelled || !zipRecoveryCandidate)
            setState(cancelled ? InstallStatus::State::Cancelled : InstallStatus::State::Failed, error.c_str());
        else
            setMessage(error.c_str());
        liveAreaOk_.store(false);
        setInstallPath(dispatcher_.lastInstallPath().c_str());
        setTitleId(dispatcher_.lastTitleId().c_str());
        diagnostics::log(std::string("[Installer] ") + (cancelled ? "installation cancelled: " : "installation failed: ") + error +
  " attempts=" + std::to_string(attemptsUsed));

        // Manual recovery is intentionally ZIP-only. A completed data ZIP that
        // failed in the extraction phase is valuable user data; direct VPK/PKG,
        // plugin jobs, cancellations and incomplete network downloads keep their
        // existing cleanup behavior.
        if (zipRecoveryCandidate && savedBeforeExtraction) {
            zipRecoveryMayBeCorrupt_.store(!cancelled && looksLikeDamagedZipError(error));
            zipRecoveryAvailable_.store(!cancelled);
            if (!cancelled) {
                setStage("ZipRecovery");
                setInstallPath(activeZipDestination_.c_str());
                setState(InstallStatus::State::Failed,error.c_str());
            }
            diagnostics::log("[Installer] ZIP preserved for retry: "+installArchivePath);
        } else {
            downloads_.cleanupCompletedJob(activeJobId_);
            activeJobId_.clear();
        }
        resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
    } else {
        setInstallPath(dispatcher_.lastInstallPath().c_str());
        setTitleId(dispatcher_.lastTitleId().c_str());
        liveAreaOk_.store(dispatcher_.lastLiveAreaOk());

        char okMsg[320];
        if (!dispatcher_.lastInstallPath().empty()) {
            sceClibSnprintf(okMsg, sizeof(okMsg), ::psvitaalive::L(::psvitaalive::TextId::InstMsgInstalledAt), dispatcher_.lastInstallPath().c_str());
        } else {
            sceClibSnprintf(okMsg, sizeof(okMsg), "%s", ::psvitaalive::L(::psvitaalive::TextId::InstMsgInstallComplete));
        }
        std::string verifyMsg;
        const bool verified = RefreshManager::verifyAfterInstall(
            dispatcher_.lastTitleId(),
            dispatcher_.lastInstallPath(),
            dispatcher_.lastLiveAreaOk(),
            verifyMsg
        );
        (void)verified;
        liveAreaOk_.store(dispatcher_.lastLiveAreaOk());
        if (!verifyMsg.empty()) {
            sceClibSnprintf(okMsg, sizeof(okMsg), "%s", verifyMsg.c_str());
        }
        {
            const std::string& p = dispatcher_.lastInstallPath();
            const bool pspMedia = p.find(":pspemu") != std::string::npos;
            const bool zipLike = !pspMedia && !dispatcher_.lastLiveAreaOk() && !p.empty() &&
                (p.find("ux0:data") != std::string::npos ||
                 p.find("ux0:repatch") != std::string::npos ||
                 p.find("ux0:app/") == std::string::npos);
            if (zipLike && dispatcher_.lastTitleId().empty()) {
                sceClibSnprintf(okMsg, sizeof(okMsg), ::psvitaalive::L(::psvitaalive::TextId::InstMsgZipExtractedTo), p.c_str());
            }
        }
        if (!dispatcher_.lastLiveAreaOk() && !dispatcher_.lastTitleId().empty() &&
            dispatcher_.lastInstallPath().find("ux0:app/") != std::string::npos) {
            sceClibSnprintf(
                okMsg, sizeof(okMsg),
                ::psvitaalive::L(::psvitaalive::TextId::InstMsgInstalledRefreshHint),
                dispatcher_.lastTitleId().c_str()
            );
        }
        // The install is technically complete, but do not publish Completed
        // to Install All until the receipt and job cleanup have finished.
        // Local receipt so future queries do not depend on APP_VER alone.
        {
            const std::string tid = dispatcher_.lastTitleId();
            const std::string path = dispatcher_.lastInstallPath();
            if (!tid.empty() && path.find("ux0:app/") != std::string::npos) {
                ::psvitaalive::update::InstallReceipt rec;
                rec.schemaVersion = 2;
                rec.titleId = tid;
                rec.appId = pendingAppId_;
                rec.catalogVersion = pendingCatalogVersion_;
                rec.versionDate = pendingVersionDate_;
                rec.releaseRevision = pendingReleaseRevision_;
                // Updating a VPK must never erase the independently installed
                // Game/Data revision (nor claim that newer data was installed).
                ::psvitaalive::update::InstallReceipt previous;
                ::psvitaalive::update::InstalledReleaseTracker::readReceipt(tid, previous);
                rec.dataRevision = ::psvitaalive::update::InstalledReleaseTracker::readDataRevision(tid, previous);
                if(previous.appId==rec.appId)rec.pendingDataRevision=previous.pendingDataRevision;
                rec.verifyPath = "eboot.bin";
                rec.verifyAlgorithm = "sha256";
                rec.verifyDigest = ""; // fingerprint worker fills later; version receipt still useful
                if (::psvitaalive::update::InstalledReleaseTracker::writeReceipt(rec)) {
                    diagnostics::log(std::string("[UpdateDetect] receipt written titleId=") + tid +
                                     " catalogVersion=" + pendingCatalogVersion_);
                } else {
                    diagnostics::log(std::string("[UpdateDetect] receipt write failed titleId=") + tid);
                }
            }
        }
        if (dispatcher_.lastZipUsedStagedMoves()) {
            sceClibSnprintf(okMsg, sizeof(okMsg),
                            "ZIP folders moved; deep files may be unreadable.");
        }
        diagnostics::log(std::string("[Installer] installation completed path=") +
            dispatcher_.lastInstallPath() + " titleId=" + dispatcher_.lastTitleId() +
            " liveArea=" + (dispatcher_.lastLiveAreaOk() ? "yes" : "no") +
            " verify=" + verifyMsg +
            " attempts=" + std::to_string(attemptsUsed));
        // Only confirmed successful extraction deletes a persisted data ZIP.
        if (savedBeforeExtraction) {
            const bool removed=removeSavedZipArchive(
                installArchivePath,zipRecoveryInfoPath_,savedArchiveParts);
            diagnostics::log(std::string("[Installer] successful ZIP archive cleanup=")+
                             (removed?"removed":"failed; manual cleanup available"));
            if (!removed)
                sceClibSnprintf(okMsg,sizeof(okMsg),"ZIP extracted; archive cleanup pending.");
            zipRecoveryPath_.clear();
            zipRecoveryInfoPath_.clear();
            zipRecoveryExtractPath_.clear();
            zipRecoveryJobId_.clear();
        } else {
            downloads_.cleanupCompletedJob(activeJobId_);
            activeJobId_.clear();
        }
        resultShownAtMs_.store(sceKernelGetSystemTimeWide() / 1000ULL);
        setStage("Completed");
        setState(InstallStatus::State::Completed, okMsg);
    }

    // Release/acquire publication gate. UI cannot reuse DownloadManager until
    // all operations above have completed, and requestInstall will join this
    // exact kernel thread before creating the next one.
    workerDone_.store(true, std::memory_order_release);
    return 0;
}

} // namespace psvitaalive