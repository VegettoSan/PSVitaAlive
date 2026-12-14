#include "localization/localization.hpp"
#include "network/download_manager.hpp"
#include "network/parallel_archive_download.hpp"
#include "network/connectivity_state.hpp"
#include "network/startup_cleanup_policy.hpp"
#include "network/mediafire_resolver.hpp"
#include "storage/storage_manager.hpp"
#include "diagnostic_logger.hpp"

#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <utility>

namespace psvitaalive {

namespace {
int hexValue(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
std::string urlDecodePath(std::string value){for(int pass=0;pass<2;++pass){std::string out;out.reserve(value.size());bool changed=false;for(size_t i=0;i<value.size();++i){if(value[i]=='%'&&i+2<value.size()){const int h=hexValue(value[i+1]);const int l=hexValue(value[i+2]);if(h>=0&&l>=0){out.push_back(static_cast<char>((h<<4)|l));i+=2;changed=true;continue;}}out.push_back(value[i]);}value.swap(out);if(!changed)break;}return value;}
std::string inferFileNameFromUrl(const std::string&url){std::string clean=url;const size_t q=clean.find('?');if(q!=std::string::npos)clean.erase(q);const size_t f=clean.find('#');if(f!=std::string::npos)clean.erase(f);std::string name;const size_t media=clean.find("mediafire.com");const size_t marker=clean.find("/file/",media==std::string::npos?0:media);if(media!=std::string::npos&&marker!=std::string::npos){const size_t idEnd=clean.find('/',marker+6);if(idEnd!=std::string::npos){const size_t nameEnd=clean.find('/',idEnd+1);name=clean.substr(idEnd+1,nameEnd==std::string::npos?std::string::npos:nameEnd-(idEnd+1));}}if(name.empty()){const size_t slash=clean.find_last_of('/');name=slash==std::string::npos?clean:clean.substr(slash+1);if(name=="file"&&slash!=std::string::npos){const size_t prev=clean.find_last_of('/',slash-1);if(prev!=std::string::npos)name=clean.substr(prev+1,slash-prev-1);}}return urlDecodePath(name);}
std::string sanitizePayloadFileName(const std::string&name,const std::string&url){std::string n=name;auto lower=[](std::string s){for(char&c:s)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return s;};const std::string low=lower(n);const bool placeholder=n.empty()||low=="file"||low=="download"||low=="payload"||low=="payload.bin"||low.find("get_hb_url")!=std::string::npos;if(placeholder){const std::string inferred=inferFileNameFromUrl(url);if(!inferred.empty()&&inferred!="file")n=inferred;}if(!n.empty()&&lower(n)!="file"&&lower(n)!="download")return n;return "payload.bin";}
} // namespace

namespace { uint32_t g_jobCounter = 1; }

const char* toString(DownloadState s) {
    switch (s) {
        case DownloadState::Queued: return "Queued";
        case DownloadState::Preparing: return "Preparing";
        case DownloadState::Downloading: return "Downloading";
        case DownloadState::Paused: return "Paused";
        case DownloadState::Verifying: return "Verifying";
        case DownloadState::Ready: return "Ready";
        case DownloadState::Failed: return "Failed";
        case DownloadState::Cancelled: return "Cancelled";
        case DownloadState::Completed: return "Completed";
        default: return "Unknown";
    }
}

DownloadManager::DownloadManager(HttpClient& http) : http_(http) {}
void DownloadManager::setProgressCallback(DownloadProgressFn fn) { onProgress_ = std::move(fn); }
std::string DownloadManager::jobsRoot() { return std::string(StorageManager::JOBS_DIR); }

std::string DownloadManager::makeJobId() {
    char buf[64];
    sceClibSnprintf(buf, sizeof(buf), "job_%u_%u", g_jobCounter++, (unsigned)sceKernelGetProcessTimeLow());
    return std::string(buf);
}

DownloadJob* DownloadManager::findJob(const std::string& id) {
    for (auto& j : jobs_) if (j.id == id) return &j;
    return nullptr;
}

bool DownloadManager::ensureJobDirs(DownloadJob& job) {
    StorageManager st;
    const std::string dir = jobsRoot() + "/" + job.id;
    if (!st.createDirectories(dir)) return false;
    job.temporaryPath = dir + "/payload.part";
    job.metadataPath = dir + "/metadata.json";

    std::string name = job.fileName.empty() ? "payload.bin" : job.fileName;
    for (char& c : name) {
        if (c == '/' || c == '\\') c = '_';
    }
    job.finalPath = dir + "/" + name;
    return true;
}

bool DownloadManager::saveMetadata(const DownloadJob& job) const {
    auto jsonEsc = [](const std::string& in) -> std::string {
        std::string out;
        out.reserve(in.size() + 8);
        for (unsigned char c : in) {
            if (c == '"') { out += "\\\""; continue; }
            if (c == '\\') { out += "\\\\"; continue; }
            if (c == '\n') { out += "\\n"; continue; }
            if (c == '\r') { out += "\\r"; continue; }
            if (c == '\t') { out += "\\t"; continue; }
            if (c < 0x20) {
                char buf[8];
                sceClibSnprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
                continue;
            }
            out.push_back(static_cast<char>(c));
        }
        return out;
    };
    const std::string id = jsonEsc(job.id);
    const std::string url = jsonEsc(job.url);
    const std::string fileName = jsonEsc(job.fileName);
    const std::string etag = jsonEsc(job.etag);
    const std::string lastModified = jsonEsc(job.lastModified);
    const std::string validatorUrl = jsonEsc(job.validatorUrl);
    const std::string state = jsonEsc(toString(job.state));

    char body[2048];
    sceClibSnprintf(
        body, sizeof(body),
        "{\n"
        "  \"cleanup_protocol\": 2,\n"
        "  \"id\": \"%s\",\n"
        "  \"url\": \"%s\",\n"
        "  \"file_name\": \"%s\",\n"
        "  \"expected_size\": %llu,\n"
        "  \"downloaded_size\": %llu,\n"
        "  \"bytes_per_second\": %llu,\n"
        "  \"state\": \"%s\",\n"
        "  \"last_http_status\": %d,\n"
        "  \"etag\": \"%s\",\n"
        "  \"last_modified\": \"%s\",\n"
        "  \"validator_url\": \"%s\",\n"
        "  \"segmented_zip\": %d\n"
        "}\n",
        id.c_str(),
        url.c_str(),
        fileName.c_str(),
        (unsigned long long)job.expectedSize,
        (unsigned long long)job.downloadedSize,
        (unsigned long long)job.bytesPerSecond,
        state.c_str(),
        job.lastHttpStatus,
        etag.c_str(),
        lastModified.c_str(),
        validatorUrl.c_str(),
        job.segmentedZip ? 1 : 0
    );
    StorageManager st;
    return st.writeTextFile(job.metadataPath, body);
}

bool DownloadManager::loadMetadata(DownloadJob& job) const {
    StorageManager st;
    std::string text;
    if (!st.readTextFile(job.metadataPath, text)) return false;

    auto findNum = [&](const char* key) -> uint64_t {
        const std::string k = std::string("\"") + key + "\"";
        auto p = text.find(k);
        if (p == std::string::npos) return 0;
        p = text.find(':', p);
        if (p == std::string::npos) return 0;
        return strtoull(text.c_str() + p + 1, nullptr, 10);
    };
    auto findStr = [&](const char* key) -> std::string {
        const std::string k = std::string("\"") + key + "\"";
        auto p = text.find(k);
        if (p == std::string::npos) return {};
        p = text.find('"', p + k.size());
        if (p == std::string::npos) return {};
        auto p2 = text.find('"', p + 1);
        if (p2 == std::string::npos) return {};
        return text.substr(p + 1, p2 - p - 1);
    };

    job.url = findStr("url");
    job.fileName = findStr("file_name");
    if (job.fileName.empty()) job.fileName = "payload";
    job.expectedSize = findNum("expected_size");
    job.downloadedSize = findNum("downloaded_size");
    job.bytesPerSecond = findNum("bytes_per_second");
    job.etag = findStr("etag");
    job.lastModified = findStr("last_modified");
    job.validatorUrl = findStr("validator_url");
    job.segmentedZip = findNum("segmented_zip") != 0;
    const std::string state = findStr("state");
    if (state == "Completed") job.state = DownloadState::Completed;
    else if (state == "Failed") job.state = DownloadState::Failed;
    else if (state == "Cancelled") job.state = DownloadState::Cancelled;
    else if (state == "Ready") job.state = DownloadState::Ready;
    else job.state = DownloadState::Queued;
    return !job.url.empty();
}

std::string DownloadManager::enqueue(const std::string& url, const std::string& finalFileName, uint64_t expectedSizeHint, bool preferSegmentedZip, InstallSpaceMode spaceMode, bool allowSonyPspHttpRanges) {
    DownloadJob job;
    job.id = makeJobId();
    job.url = url;
    job.fileName = sanitizePayloadFileName(finalFileName.empty() ? "download" : finalFileName, url);
    // Catalog/provider size is a hint. HttpClient still replaces it with an
    // authoritative remote total once Content-Length/Content-Range is observed.
    job.expectedSize = expectedSizeHint;
    job.preferSegmentedZip = preferSegmentedZip;
    job.allowSonyPspHttpRanges = allowSonyPspHttpRanges;
    job.spaceMode = spaceMode;
    job.state = DownloadState::Queued;
    if (!ensureJobDirs(job)) return {};
    saveMetadata(job);
    jobs_.push_back(job);
    return job.id;
}

bool DownloadManager::pause(const std::string& jobId) {
    DownloadJob* job = findJob(jobId);
    // InstallController owns the active-worker/state check. Do not read
    // worker-written DownloadJob::state from the UI thread (data race).
    if (!job || job->cancelRequested->load(std::memory_order_acquire))
        return false;
    if (job->manualPauseRequested->exchange(true, std::memory_order_acq_rel))
        return false;
    job->pauseRequested->store(true, std::memory_order_release);
    diagnostics::log("[DownloadManager] pause requested job=" + jobId);
    return true;
}

bool DownloadManager::resume(const std::string& jobId) {
    DownloadJob* job = findJob(jobId);
    if (!job || job->state != DownloadState::Paused ||
        job->cancelRequested->load(std::memory_order_acquire))
        return false;
    // The caller must join the previous worker before resetting these flags.
    job->manualPauseRequested->store(false, std::memory_order_release);
    job->pauseRequested->store(false, std::memory_order_release);
    job->state = DownloadState::Queued;
    job->lastError.clear();
    saveMetadata(*job);
    diagnostics::log("[DownloadManager] resume queued job=" + jobId +
                     " offset=" + std::to_string(job->downloadedSize));
    return true;
}

void DownloadManager::cancel(const std::string& jobId) {
    if (auto* j = findJob(jobId)) {
        j->cancelRequested->store(true, std::memory_order_release);
        StorageManager st;
        if (j->state == DownloadState::Queued) {
            st.removeFile(j->temporaryPath);
            j->state = DownloadState::Cancelled;
            j->lastError = "cancelled";
            saveMetadata(*j);
        }
    }
}

bool DownloadManager::runJob(DownloadJob& job) {
    job.state = DownloadState::Preparing;
    // Never reset a cancellation sent before this worker started.
    saveMetadata(job);

    StorageManager st;
    uint64_t offset = 0;
    if (st.exists(job.temporaryPath)) {
        const int64_t sz = st.fileSize(job.temporaryPath);
        if (sz > 0) offset = static_cast<uint64_t>(sz);
    }
    // A paused 2/4-range download has multiple partial files. The first
    // segment's size is NOT a whole-file serial resume offset.
    const uint64_t savedParallel = parallelSavedBytes(job.temporaryPath);
    if (savedParallel > 0) offset = 0; // let HttpClient validate the checkpoint
    job.downloadedSize = savedParallel > 0 ? savedParallel : offset;
#if defined(PSVA_ACCOUNT_BETA_ENABLED) || defined(PSVA_COMMUNITY_RELEASE_CANDIDATE)
    // Do not count an existing complete checkpoint that is merely finalized.
    job.bytesBeforeTransfer = job.downloadedSize;
#endif
    job.state = DownloadState::Downloading;
    saveMetadata(job);
    activeJobId_ = job.id;

    // Catalog and MediaFire page sizes are hints. Only enforce a hard overrun
    // after HttpClient has received an authoritative Content-Length/Content-Range.
    auto sizeHardLimit = [](uint64_t total) -> uint64_t {
        if (total == 0) return 0;
        const uint64_t slack = 8ULL * 1024ULL * 1024ULL;
        return total > (~0ULL - slack) ? ~0ULL : total + slack;
    };

    bool sizeLimitHit = false;
    bool diskSpaceHit = false;
    job.pausedForSpace = false;
    job.pausedForInternet = false;
    job.spaceRetryNeed = 0;
    bool remoteTotalKnown = false;
    uint64_t headerCheckedTotal = 0;
    uint64_t lastSaved = job.downloadedSize;
    uint64_t lastSpaceCheck = 0;
    constexpr uint64_t kMetadataSaveStep = 8ULL * 1024ULL * 1024ULL;
    constexpr uint64_t kSpaceCheckStep = 32ULL * 1024ULL * 1024ULL;
    constexpr uint64_t kFreeSpaceReserve = 16ULL * 1024ULL * 1024ULL;
    auto progress = [&](const HttpProgress& p) {
        if(p.stagingReset) { if(onStaging_)onStaging_(0,true); return; }
        if(p.stagingKnown && onStaging_)onStaging_(p.stagingWritten,false);
        job.downloadedSize = p.absoluteDownloaded;
        job.bytesPerSecond = p.bytesPerSecond;
        job.state = p.finalizing ? DownloadState::Verifying : DownloadState::Downloading;
        // p.total is only non-zero when HttpClient observed a remote length.
        if (p.total > 0) {
            job.expectedSize = p.total;
            remoteTotalKnown = true;
            // HttpClient also reports the final 200/206 headers before writing
            // a byte. Reuse the existing mode-specific preflight for that size.
            if (!diskSpaceHit && headerCheckedTotal != p.total) {
                headerCheckedTotal = p.total;
                uint64_t freeB = 0, totalB = 0;
                // HTTP 206 can reuse partial bytes; HTTP 200 after a
                // rejected resume replaces them, so deduct *nothing* then.
                const uint64_t alreadyOnDisk = p.parallelCheckpointReused
                    ? p.absoluteDownloaded
                    : (p.downloaded == 0 ? p.absoluteDownloaded : offset);
                const uint64_t needed = remainingInstallSpaceBytes(
                    p.total, alreadyOnDisk, job.spaceMode);
                if (!StorageManager::queryUx0Space(freeB, totalB) || freeB < needed) {
                    diskSpaceHit = true; // local stop, not an explicit user cancellation
                    job.spaceRetryNeed = needed;
                    diagnostics::log("[DownloadManager] HTTP size preflight blocked need=" +
                        std::to_string(needed) + " free=" + std::to_string(freeB) +
                        " remote=" + std::to_string(p.total));
                }
            }
        }
        const uint64_t limit = remoteTotalKnown ? sizeHardLimit(job.expectedSize) : 0;
        if (limit > 0 && job.downloadedSize > limit) {
            sizeLimitHit = true;
            job.cancelRequested->store(true, std::memory_order_release);
            char m[160];
            sceClibSnprintf(m, sizeof(m),
                "[DownloadManager] size limit hit downloaded=%llu expected=%llu limit=%llu",
                (unsigned long long)job.downloadedSize,
                (unsigned long long)job.expectedSize,
                (unsigned long long)limit);
            diagnostics::log(m);
        }
        if (!diskSpaceHit &&
            (lastSpaceCheck == 0 || job.downloadedSize < lastSpaceCheck ||
             job.downloadedSize - lastSpaceCheck >= kSpaceCheckStep)) {
            uint64_t freeB = 0, totalB = 0;
            if (StorageManager::queryUx0Space(freeB, totalB) && freeB < kFreeSpaceReserve) {
                diskSpaceHit = true; // keep validated bytes when possible
                char m[180];
                sceClibSnprintf(m, sizeof(m),
                    "[DownloadManager] low-space guard free=%llu downloaded=%llu reserve=%llu",
                    (unsigned long long)freeB,
                    (unsigned long long)job.downloadedSize,
                    (unsigned long long)kFreeSpaceReserve);
                diagnostics::log(m);
            }
            lastSpaceCheck = job.downloadedSize;
        }
        if (onProgress_) {
            DownloadProgressEvent ev;
            ev.jobId = job.id;
            ev.fileName = job.fileName;
            ev.downloaded = job.downloadedSize;
            // Missing length stays unknown; never show 100% on every chunk.
            ev.total = job.expectedSize;
            ev.bytesPerSecond = job.bytesPerSecond;
            ev.state = p.finalizing ? DownloadState::Verifying : DownloadState::Downloading;
            if (p.finalizing) {
                // Finalizing is only used for non-ZIP formats that need a join.
                // Directly extracted ZIP/VPKs finish without a SHA-1 pass.
                ev.message = ::psvitaalive::L("DOWNLOAD_VERIFYING_PARTS");
            }
            onProgress_(ev);
        }
        if ((job.downloadedSize >= lastSaved && job.downloadedSize - lastSaved >= kMetadataSaveStep) ||
            job.downloadedSize < lastSaved) {
            saveMetadata(job);
            lastSaved = job.downloadedSize;
        }
    };
    bool automaticNetworkPause = false;
    DownloadLinkGrace linkGrace;
    auto requestNetworkPause = [&]() {
        bool expected = false;
        if (job.cancelRequested->load(std::memory_order_acquire) ||
            job.manualPauseRequested->load(std::memory_order_acquire)) return false;
        if (!job.pauseRequested->compare_exchange_strong(expected, true, std::memory_order_acq_rel))
            return false; // a manual request won; never relabel it
        automaticNetworkPause = true;
        return true;
    };
    uint64_t nextLinkCheckUs = 0;
    auto cancelFn = [&]() -> bool {
        if (diskSpaceHit || sizeLimitHit) return true;
        if (!job.cancelRequested->load(std::memory_order_acquire) &&
            !job.pauseRequested->load(std::memory_order_acquire)) {
            // Check NetCtl at most twice per second; no network requests or
            // filesystem work are performed inside a libcurl callback.
            const uint64_t now = sceKernelGetProcessTimeWide();
            if (now >= nextLinkCheckUs) {
                nextLinkCheckUs = now + 500000ULL;
                if (linkGrace.observe(now, linkUnavailable(queryLinkConnectivity())) &&
                    requestNetworkPause()) {
                    diagnostics::log("[DownloadManager] link disconnected; requesting safe checkpoint pause");
                }
            }
        }
        return job.cancelRequested->load(std::memory_order_acquire) ||
               job.pauseRequested->load(std::memory_order_acquire);
    };
    // Emit lightweight connection-phase feedback without pretending that
    // any additional bytes have arrived. The actual progress counter remains
    // the sum of the existing validated part files.
    auto statusFn = [&](const char* localizationKey) {
        job.bytesPerSecond = 0;
        if (!onProgress_ || !localizationKey) return;
        DownloadProgressEvent ev;
        ev.jobId = job.id;
        ev.fileName = job.fileName;
        ev.downloaded = job.downloadedSize;
        ev.total = job.expectedSize;
        ev.bytesPerSecond = 0;
        ev.state = DownloadState::Downloading;
        ev.message = ::psvitaalive::L(localizationKey);
        onProgress_(ev);
    };

    auto finishPaused = [&]() -> bool {
        job.pausedForConnectivity = automaticNetworkPause &&
            !job.manualPauseRequested->load(std::memory_order_acquire) && !job.retainedFailure;
        if(job.queueManaged && job.pausedForConnectivity) {
            job.pausedForInternet=downloadPreflightStatusKey(queryLinkConnectivity())!=nullptr;
            // NetCtl only proves association. On a transport failure without
            // HTTP response, check two already-used public service hosts on
            // this same worker. Any HTTP response proves some connectivity.
            // A dual failure is treated as suspected WAN outage, not proof.
            if(!job.pausedForInternet && job.lastHttpStatus==0 &&
                !job.cancelRequested->load(std::memory_order_acquire)) {
                std::string etag,modified;
                http_.fetchRemoteValidators("https://api.github.com/",etag,modified);
                const bool githubReachable=http_.lastStatusCode()>0;
                if(!githubReachable && !job.cancelRequested->load(std::memory_order_acquire) &&
                    !job.manualPauseRequested->load(std::memory_order_acquire)) {
                    http_.fetchRemoteValidators("https://archive.org/",etag,modified);
                    job.pausedForInternet=http_.lastStatusCode()==0;
                }
            }
        }
        activeJobId_.clear();
        // HttpClient has returned and flushed its serial buffer. Preserve the
        // actual file length (not an unflushed progress counter) for Range resume.
        // Parallel saved bytes are counted across *all* verified-prefix files.
        // For serial downloads, the single payload.part remains authoritative.
        const uint64_t partBytes = parallelSavedBytes(job.temporaryPath);
        const int64_t bytes = st.fileSize(job.temporaryPath);
        job.downloadedSize = partBytes > 0 ? partBytes :
            (bytes > 0 ? static_cast<uint64_t>(bytes) : 0);
        job.bytesPerSecond = 0;
        job.state = DownloadState::Paused;
        if (!job.retainedFailure) job.lastError.clear();
        saveMetadata(job);
        if (onProgress_) {
            DownloadProgressEvent ev;
            ev.jobId = job.id;
            ev.fileName = job.fileName;
            ev.downloaded = job.downloadedSize;
            ev.total = job.expectedSize;
            ev.state = DownloadState::Paused;
            ev.message = job.pausedForSpace ? ::psvitaalive::L("QUEUE_NO_SPACE") :
                job.retainedFailure ? ::psvitaalive::L("NET_PAUSED_KEEP") :
                (job.pausedForConnectivity
                ? ::psvitaalive::L(downloadPreflightStatusKey(queryLinkConnectivity())
                    ? "NET_PAUSED_AUTO_LINK" : "NET_PAUSED_AUTO_SOURCE")
                : ::psvitaalive::L("DOWNLOAD_PAUSED_TITLE"));
            onProgress_(ev);
        }
        diagnostics::log("[DownloadManager] paused job=" + job.id +
                         " reason=" + (job.pausedForConnectivity ? "network" : "manual") +
                         " saved_bytes=" + std::to_string(job.downloadedSize));
        return false;
    };
    job.retainedFailure = false;
    auto holdSavedFailure = [&](const std::string& error) {
        job.retainedFailure = true;
        job.lastError = error;
        diagnostics::log("[DownloadManager] retaining partial after failure: " + error);
        job.pauseRequested->store(true, std::memory_order_release);
        return finishPaused();
    };
    auto hasSavedProgress = [&]() {
        return preserveDownloadOnFailure(parallelSavedBytes(job.temporaryPath),
                   job.cancelRequested->load(std::memory_order_acquire)) ||
               preserveDownloadOnFailure(static_cast<uint64_t>(
                   std::max<int64_t>(0, st.fileSize(job.temporaryPath))),
                   job.cancelRequested->load(std::memory_order_acquire));
    };
    std::string effectiveUrl = job.url;
    const bool mediafire = isMediaFireUrl(job.url);
    if (mediafire) {
        diagnostics::log("[DownloadManager] MediaFire URL detected - resolving direct link");
        std::string direct;
        std::string mfErr;
        uint64_t mfSize = 0;
        HttpResult fetchResult = HttpResult::Ok;
        if (!resolveMediaFireDirectUrl(http_, job.url, direct, mfErr, &mfSize, &fetchResult) || direct.empty()) {
            job.lastHttpStatus = http_.lastStatusCode();
            if (recoverableDownloadStatus(fetchResult == HttpResult::NetworkError,
                                          fetchResult == HttpResult::HttpError, job.lastHttpStatus))
                requestNetworkPause();
            if (job.pauseRequested->load(std::memory_order_acquire) &&
                !job.cancelRequested->load(std::memory_order_acquire)) return finishPaused();
            if (job.cancelRequested->load(std::memory_order_acquire)) {
                job.state = DownloadState::Cancelled;
                job.lastError = "cancelled by user";
                activeJobId_.clear();
                saveMetadata(job);
                return false;
            }
            if (hasSavedProgress()) return holdSavedFailure("download link resolution failed");
            job.state = DownloadState::Failed;
            // Preserve provider details in diagnostics, not end-user messages.
            job.lastError = "download link resolution failed";
            saveMetadata(job);
            activeJobId_.clear();
            diagnostics::log(std::string("[DownloadManager] MediaFire resolve failed: ") + mfErr);
            return false;
        }
        effectiveUrl = direct;
        // Prefer page size when we do not yet have a better expected size.
        if (mfSize > 0 && job.expectedSize == 0) {
            job.expectedSize = mfSize;
            saveMetadata(job);
        }
        diagnostics::log(std::string("[DownloadManager] MediaFire direct link OK expected=") +
                         std::to_string(job.expectedSize));
    }

    const bool isArchiveUrl =
        job.url.find("archive.org") != std::string::npos ||
        effectiveUrl.find("archive.org") != std::string::npos;
    // Outer attempts on top of HttpClient's internal retries.
    // archive.org is flaky under load — allow a couple of full restarts.
    const int outerAttempts = isArchiveUrl ? 4 : 2;
    HttpResult hr = HttpResult::NetworkError;
    for (int outer = 0; outer < outerAttempts; ++outer) {
        if (outer > 0) {
            const std::string prevErr = http_.lastError();
            char msg[160];
            sceClibSnprintf(msg, sizeof(msg),
                "[DownloadManager] attempt %d/%d failed: %s — retrying",
                outer, outerAttempts, prevErr.c_str());
            sceClibPrintf("%s\n", msg);
            diagnostics::log(msg);
            // Let the install UI show a clear retry line (e.g. "retrying download (2/3)...").
            if (onProgress_) {
                DownloadProgressEvent ev;
                ev.jobId = job.id;
                ev.fileName = job.fileName;
                ev.downloaded = job.downloadedSize;
                ev.total = job.expectedSize;
                ev.bytesPerSecond = 0;
                ev.state = DownloadState::Downloading;
                char uiMsg[48];
                sceClibSnprintf(uiMsg, sizeof(uiMsg), ::psvitaalive::L(::psvitaalive::TextId::InstMsgRetryDownload),
                    outer + 1, outerAttempts);
                ev.message = uiMsg;
                onProgress_(ev);
            }
            // Outer gap kept small — inner loop already retried with fail-fast.
            const int delayMs = isArchiveUrl ? (1000 * outer) : 500;
            // Check cancellation during the retry delay.
            for (int waited = 0; waited < delayMs && !cancelFn(); waited += 100)
                sceKernelDelayThread(100 * 1000);
            if (cancelFn()) { hr = HttpResult::Cancelled; break; }
            if (mediafire) {
                // MediaFire direct URLs expire, but the bytes already downloaded do not.
                // Re-resolve the page and attempt a normal Range resume against the new
                // direct URL. HttpClient will safely truncate/restart if that CDN edge
                // ignores Range or serves a changed resource.
                const int64_t sz = st.fileSize(job.temporaryPath);
                const uint64_t checkpointBytes = parallelSavedBytes(job.temporaryPath);
                offset = checkpointBytes > 0 ? 0 : (sz > 0 ? static_cast<uint64_t>(sz) : 0);
                job.downloadedSize = checkpointBytes > 0 ? checkpointBytes : offset;
                std::string direct;
                std::string mfErr;
                uint64_t mfSize = 0;
                HttpResult fetchResult = HttpResult::Ok;
                if (resolveMediaFireDirectUrl(http_, job.url, direct, mfErr, &mfSize, &fetchResult) && !direct.empty()) {
                    effectiveUrl = direct;
                    if (mfSize > 0) job.expectedSize = mfSize;
                    // Preserve the original validator and its URL.
                    remoteTotalKnown = false;
                    char mfMsg[180];
                    sceClibSnprintf(mfMsg, sizeof(mfMsg),
                        "[DownloadManager] MediaFire re-resolved resume_offset=%llu expected_hint=%llu",
                        (unsigned long long)offset,
                        (unsigned long long)job.expectedSize);
                    diagnostics::log(mfMsg);
                } else {
                    diagnostics::log(std::string("[DownloadManager] MediaFire re-resolve failed: ") + mfErr);
                    hr = fetchResult == HttpResult::Ok ? HttpResult::InvalidArgument : fetchResult;
                    if (outer + 1 < outerAttempts && recoverableDownloadStatus(
                        hr == HttpResult::NetworkError, hr == HttpResult::HttpError,
                        http_.lastStatusCode())) continue;
                    break;
                }
            } else {
                const uint64_t checkpointBytes = parallelSavedBytes(job.temporaryPath);
                const int64_t sz = st.fileSize(job.temporaryPath);
                offset = checkpointBytes > 0 ? 0 : (sz > 0 ? static_cast<uint64_t>(sz) : 0);
                job.downloadedSize = checkpointBytes > 0 ? checkpointBytes : offset;
            }
            sizeLimitHit = false;
            diskSpaceHit = false;
            remoteTotalKnown = false;
            headerCheckedTotal = 0;
            lastSpaceCheck = 0;
            // Never clear the cancellation when preparing a new attempt.
        }
        if (cancelFn()) { hr = HttpResult::Cancelled; break; }
        // Validators are only meaningful for the same resolved resource. MediaFire
        // direct links are short-lived, so do not reuse a validator across a new URL.
        std::string ifRangeValidator;
        if (offset > 0 && job.validatorUrl == effectiveUrl) {
            ifRangeValidator = resumeValidator(job.etag, job.lastModified);
        } else if (offset > 0 && mediafire && !job.validatorUrl.empty() &&
                   !job.etag.empty() && job.etag.compare(0, 2, "W/") != 0) {
            // Same share page, refreshed CDN link: require exact strong ETag
            // on the new 206 response; never carry a date-only validator across URLs.
            ifRangeValidator = job.etag;
        }
        if (offset > 0 && ifRangeValidator.empty()) {
            diagnostics::log("[DownloadManager] resume validator unavailable; existing prefix retained");
            return holdSavedFailure("resume validator unavailable");
        }
        statusFn(savedParallel > 0 && outer == 0
            ? "HTTP_STAGE_VERIFYING_SAVED" : "HTTP_STAGE_CONNECTING");
        hr = http_.downloadToFile(
            effectiveUrl,
            job.temporaryPath,
            offset,
            progress,
            cancelFn,
            0,
            ifRangeValidator,
            job.expectedSize,
            job.preferSegmentedZip,
            true, // pre-body size notification; no second HEAD/GET request
            [&]() -> bool {
                return (diskSpaceHit || job.pauseRequested->load(std::memory_order_acquire)) &&
                       !job.cancelRequested->load(std::memory_order_acquire);
            },
            statusFn,
            true,
            static_cast<bool>(onStaging_),
            job.allowSonyPspHttpRanges
        );
        if(onStaging_)onStaging_(0,true); // before promotion, deletion or retry
        if (hr == HttpResult::Ok) {
            job.segmentedZip = http_.lastSegmentedZip();
        }
        // Keep safe partials after an exhausted range-network interruption.
        // This never changes explicit cancellation or on-disk integrity rules.
        if (hr == HttpResult::NetworkError && !cancelFn() &&
            parallelSavedBytes(job.temporaryPath) > 0 && requestNetworkPause()) {
            diagnostics::log("[DownloadManager] network interrupted; validated range checkpoint retained");
        }
        // DNS/connect failure with HTTP 0 is NOT evidence that a provider is
        // down: a disconnected router or unavailable internet looks identical.
        // Only an actual server-side 5xx may justify the source warning.
        // Existing 404/410 handling still skips redundant outer retries.
        const int serviceHttpStatus = http_.lastStatusCode();
        job.sourceUnavailable = isArchiveUrl &&
            serviceHttpStatus >= 500 && serviceHttpStatus <= 599 &&
            hr != HttpResult::Ok && job.downloadedSize == 0;
        if (job.sourceUnavailable)
            diagnostics::log("[DownloadManager] Archive.org service connection issue classified");
        if (!http_.lastEtag().empty() || !http_.lastModified().empty()) {
            job.etag = http_.lastEtag();
            job.lastModified = http_.lastModified();
            job.validatorUrl = effectiveUrl;
        }
        saveMetadata(job);
        // A nonexistent resource (HTTP 404/410/etc.) or repeated pre-response
        // connection failure cannot benefit from 2–4 more full HTTP sessions.
        // Preserve ordinary retry/resume for transient and mid-transfer errors.
        if (http_.lastSourceUnavailable() || job.sourceUnavailable) {
            diagnostics::log("[DownloadManager] source unavailable; skipping outer retries");
            break;
        }
        if (hr == HttpResult::Ok || hr == HttpResult::ResumeRejected ||
            hr == HttpResult::Cancelled || cancelFn() || sizeLimitHit)
            break;
    }
    job.lastHttpStatus = http_.lastStatusCode();
    // Existing inner/outer retries have finished. Only transient HTTP/transport
    // failures qualify; cancellation, invalid content, storage and SSL errors
    // keep their original terminal handling.
    if (!diskSpaceHit && !sizeLimitHit &&
        recoverableDownloadStatus(hr == HttpResult::NetworkError,
                                  hr == HttpResult::HttpError, job.lastHttpStatus) &&
        requestNetworkPause()) {
        diagnostics::log("[DownloadManager] transient source failure; automatic recovery pending status=" +
                         std::to_string(job.lastHttpStatus));
    }
    activeJobId_.clear();

    if (diskSpaceHit && job.queueManaged && !sizeLimitHit &&
        !job.cancelRequested->load(std::memory_order_acquire)) {
        // A capacity failure before the first byte is still nonterminal.
        // Keep the same job identity; the stopped worker publishes physical
        // staging sizes in finishPaused and HTTP revalidates on retry.
        job.pausedForSpace = true;
        return holdSavedFailure("not enough free space while downloading");
    }
    if (diskSpaceHit && !job.cancelRequested->load(std::memory_order_acquire)) {
        if (hasSavedProgress()) {
            diagnostics::log("[DownloadManager] low space; existing download retained");
            return holdSavedFailure("not enough free space while downloading");
        }
        st.removeFile(job.temporaryPath);
        job.downloadedSize = 0;
        job.state = DownloadState::Failed;
        job.lastError = "not enough free space while downloading";
        saveMetadata(job);
        st.removeFile(job.finalPath);
        diagnostics::log("[DownloadManager] aborted by runtime low-space guard");
        return false;
    }
    if (sizeLimitHit) {
        st.removeFile(job.temporaryPath);
        job.downloadedSize = 0;
        job.state = DownloadState::Failed;
        // Usually a bad mid-retry append or a wrong Content-Length; MediaFire is only one cause.
        job.lastError = mediafire
            ? "download exceeded expected size (unexpected response from download source)"
            : "download exceeded expected size (interrupted transfer; please retry)";
        saveMetadata(job);
        st.removeFile(job.finalPath);
        diagnostics::log("[DownloadManager] aborted: exceeded expected size with margin");
        return false;
    }
    if (job.pauseRequested->load(std::memory_order_acquire) &&
        !job.cancelRequested->load(std::memory_order_acquire)) {
        return finishPaused();
    }
    if (!job.cancelRequested->load(std::memory_order_acquire) &&
        hr != HttpResult::Ok && hasSavedProgress()) {
        return holdSavedFailure(http_.lastError().empty() ? "download interrupted" : http_.lastError());
    }
    if (hr == HttpResult::Cancelled || cancelFn()) {
        st.removeFile(job.temporaryPath);
        job.downloadedSize = 0;
        job.state = DownloadState::Cancelled;
        job.lastError = "cancelled by user";
        saveMetadata(job);
        st.removeFile(job.finalPath);
        return false;
    }
    if (hr != HttpResult::Ok) {
        job.state = DownloadState::Failed;
        job.lastError = http_.lastError().empty() ? "download failed" : http_.lastError();
        saveMetadata(job);
        st.removeFile(job.temporaryPath);
        st.removeFile(job.finalPath);
        return false;
    }

    st.removeFile(job.finalPath);
    if (!st.rename(job.temporaryPath, job.finalPath)) {
        job.state = DownloadState::Failed;
        job.lastError = "rename part->final failed";
        saveMetadata(job);
        return false;
    }

    if (job.segmentedZip) {
        bool moved = true;
        const int64_t headSize = st.fileSize(job.finalPath);
        uint64_t bytes = headSize > 0 ? static_cast<uint64_t>(headSize) : 0;
        unsigned partsFound = 1;
        bool missingPriorRange = false;
        for (unsigned i = 1; i <= 5; ++i) {
            const std::string suffix = ".range" + std::to_string(i);
            if (!st.exists(job.temporaryPath + suffix)) {
                missingPriorRange = true;
                continue;
            }
            if (missingPriorRange) {
                moved = false; // segmented payloads must be contiguous and ordered
                break;
            }
            const int64_t partSize = st.fileSize(job.temporaryPath + suffix);
            if (partSize <= 0 || !st.rename(job.temporaryPath + suffix, job.finalPath + suffix)) {
                moved = false;
                break;
            }
            bytes += static_cast<uint64_t>(partSize);
            ++partsFound;
        }
        if (!moved || (partsFound != 2 && partsFound != 4 && partsFound != 6) ||
            bytes != job.expectedSize) {
            job.state = DownloadState::Failed;
            job.lastError = "segmented ZIP/VPK finalization failed";
            saveMetadata(job);
            for (unsigned i = 1; i <= 5; ++i) {
                const std::string suffix = ".range" + std::to_string(i);
                st.removeFile(job.temporaryPath + suffix);
                st.removeFile(job.finalPath + suffix);
            }
            st.removeFile(job.finalPath);
            return false;
        }
        job.downloadedSize = bytes;
        diagnostics::log("[DownloadManager] segmented ZIP/VPK ready; no disk join");
    } else {
        const int64_t fs = st.fileSize(job.finalPath);
        job.downloadedSize = static_cast<uint64_t>(fs > 0 ? fs : 0);
    }
    job.state = DownloadState::Completed;
    saveMetadata(job);

    if (onProgress_) {
        DownloadProgressEvent ev;
        ev.jobId = job.id;
        ev.fileName = job.fileName;
        ev.downloaded = job.downloadedSize;
        ev.total = job.expectedSize ? job.expectedSize : job.downloadedSize;
        ev.bytesPerSecond = job.bytesPerSecond;
        ev.state = DownloadState::Completed;
        onProgress_(ev);
    }
    return true;
}

bool DownloadManager::processQueue() {
    for (auto& job : jobs_) {
        if (job.state == DownloadState::Queued) return runJob(job);
    }
    return false;
}

bool DownloadManager::cleanupCompletedJob(const std::string& jobId) {
    DownloadJob* job = findJob(jobId);
    if (!job) return false;
    StorageManager st;
    bool ok = true;
    if (st.exists(job->temporaryPath)) ok = st.removeFile(job->temporaryPath) && ok;
    if (st.exists(job->finalPath)) ok = st.removeFile(job->finalPath) && ok;
    for (unsigned i = 1; i <= 5; ++i) {
        const std::string suffix = ".range" + std::to_string(i);
        if (st.exists(job->temporaryPath + suffix)) ok = st.removeFile(job->temporaryPath + suffix) && ok;
        if (st.exists(job->finalPath + suffix)) ok = st.removeFile(job->finalPath + suffix) && ok;
    }
    if (st.exists(job->temporaryPath + ".range.resume"))
        ok = st.removeFile(job->temporaryPath + ".range.resume") && ok;
    if (st.exists(job->metadataPath)) ok = st.removeFile(job->metadataPath) && ok;
    const std::string jobDir = jobsRoot() + "/" + job->id;
    if (st.exists(jobDir) && st.isDirectory(jobDir)) ok = st.removeDirectory(jobDir) && ok;
    if (ok) {
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [&](const DownloadJob& item) {
            return item.id == jobId;
        }), jobs_.end());
    }
    return ok;
}

int DownloadManager::purgeIncompleteJobs(const StartupCleanupProgressFn& onProgress) {
    // Called before catalog/network workers start: no active job can be deleted.
    StorageManager st;
    const std::string root = jobsRoot();
    if (!st.createDirectories(root)) {
        diagnostics::log("[DownloadManager] startup cleanup: cannot open jobs root");
        return 0;
    }
    const SceUID uid = sceIoDopen(root.c_str());
    if (uid < 0) return 0;

    // Only keep job directory names in RAM, never payload contents.
    std::vector<std::string> victims;
    SceIoDirent ent{};
    int readResult = 0;
    while ((readResult = sceIoDread(uid, &ent)) > 0) {
        if (!SCE_S_ISDIR(ent.d_stat.st_mode)) continue;
        const std::string id(ent.d_name);
        if (id.compare(0, 4, "job_") != 0 || id.find("..") != std::string::npos)
            continue;
        victims.push_back(id);
    }
    sceIoDclose(uid);
    if (readResult < 0)
        diagnostics::log("[DownloadManager] startup cleanup: jobs scan incomplete");

    const uint64_t total = victims.size();
    if (onProgress) onProgress(0, total, std::string(), false);

    int purged = 0, failed = 0, preserved = 0;
    for (size_t i = 0; i < victims.size(); ++i) {
        const std::string& id = victims[i];
        const std::string jobDir = root + "/" + id;
        DownloadJob job;
        job.id = id;
        job.metadataPath = jobDir + "/metadata.json";
        const bool hasMeta = loadMetadata(job);
        std::string meta;
        const bool hasRawMeta = st.readTextFile(job.metadataPath, meta);
        const bool currentProtocol = hasRawMeta &&
            meta.find("\"cleanup_protocol\": 2") != std::string::npos;
        const bool explicitlyKept = st.exists(jobDir + "/.psva_keep_zip");
        const StartupJobAction action = startupJobAction(
            explicitlyKept, currentProtocol,
            hasMeta && job.state == DownloadState::Completed,
            hasMeta ? job.fileName : std::string());
        if (action != StartupJobAction::Remove) {
            ++preserved;
            diagnostics::log(std::string("[DownloadManager] startup cleanup preserved ") +
                (action == StartupJobAction::PreserveLegacyZip ? "legacy ZIP: " : "explicit keep: ") + jobDir);
            if (onProgress) onProgress(i + 1, total, job.fileName, false);
            continue;
        }

        const std::string shown = (hasMeta && !job.fileName.empty()) ? job.fileName : id;
        if (onProgress) onProgress(i, total, shown, true);
        SceUID dir = sceIoDopen(jobDir.c_str());
        bool ok = dir >= 0;
        if (dir >= 0) {
            SceIoDirent child{};
            int itemResult = 0;
            while ((itemResult = sceIoDread(dir, &child)) > 0) {
                if (std::strcmp(child.d_name, ".") == 0 ||
                    std::strcmp(child.d_name, "..") == 0) continue;
                const std::string file = jobDir + "/" + child.d_name;
                // Never recursively erase unfamiliar nested directories.
                if (SCE_S_ISDIR(child.d_stat.st_mode) || !st.removeFile(file)) {
                    ok = false;
                    diagnostics::log("[DownloadManager] startup cleanup could not remove " + file);
                }
            }
            if (itemResult < 0) ok = false;
            sceIoDclose(dir);
        }
        if (!st.removeDirectory(jobDir)) ok = false;
        if (!ok || st.exists(jobDir)) {
            ++failed;
            diagnostics::log("[DownloadManager] startup cleanup incomplete: " + jobDir);
        } else {
            ++purged;
        }
        if (onProgress) onProgress(i + 1, total, shown, false);
    }

    char summary[180];
    sceClibSnprintf(summary, sizeof(summary),
        "[DownloadManager] startup cleanup scanned=%llu removed=%d preserved=%d failed=%d",
        (unsigned long long)total, purged, preserved, failed);
    diagnostics::log(summary);
    return purged;
}

int DownloadManager::recoverJobs() {
    return purgeIncompleteJobs();
}

} // namespace psvitaalive
