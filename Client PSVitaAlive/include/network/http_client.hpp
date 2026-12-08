#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace psvitaalive {

enum class HttpResult {
    Ok = 0,
    NotInitialized,
    NetworkError,
    HttpError,
    SslError,
    IoError,
    Cancelled,
    InvalidArgument,
    ResumeRejected // Existing bytes kept; source did not prove safe continuation.
};

struct HttpProgress {
    uint64_t downloaded = 0;
    uint64_t total = 0;
    uint64_t absoluteDownloaded = 0;
    uint64_t bytesPerSecond = 0;
    // Parallel transfer finished; joining needed for non-ZIP payloads only.
    bool finalizing = false;
    bool parallelCheckpointReused = false; // verified same remote version
    // Only successful physical writes / validated disk prefixes. Never network bytes.
    uint64_t stagingWritten = 0;
    bool stagingKnown = false;
    bool stagingReset = false; // invalidate before any truncation, merge or cleanup
};

using HttpProgressFn = std::function<void(const HttpProgress&)>;
inline void resetHttpStaging(const HttpProgressFn& fn) {
    if(fn) { HttpProgress event; event.stagingReset=true; fn(event); }
}
using HttpCancelFn = std::function<bool()>;
using HttpStatusFn = std::function<void(const char*)>; // localized key emitted during slow probes

class HttpClient {
public:
    HttpClient();
    ~HttpClient();

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    HttpResult init();
    void shutdown();
    bool isInitialized() const { return initialized_; }

    HttpResult downloadToFile(
        const std::string& url,
        const std::string& destinationPath,
        uint64_t resumeOffset = 0,
        HttpProgressFn onProgress = nullptr,
        HttpCancelFn shouldCancel = nullptr,
        int maxAttemptsOverride = 0, // 0 = default (archive 10 / other 5); images can pass 4
        const std::string& ifRangeValidator = {}, // persisted ETag or Last-Modified for safe resume
        uint64_t archiveSelectionSizeHint = 0, // threshold hint only; remote headers remain authoritative
        bool keepZipParts = false, // opt-in for direct ZIP/VPK extraction
        bool checkSizeAtHeaders = false, // notify progress before payload writes
        HttpCancelFn shouldPause = nullptr, // used only to preserve range checkpoints
        HttpStatusFn onStatus = nullptr, // intermediate connection / recovery phase
        bool preservePartial = false,
        bool reportStaging = false, // queue-specific physical-write telemetry
        bool allowParallelRanges = true // small background snapshots can opt out
    );

    /**
     * GET body into memory (capped). Used for MediaFire HTML resolve, etc.
     * Not for large file payloads.
     */
    HttpResult fetchToString(
        const std::string& url,
        std::string& outBody,
        size_t maxBytes = 512 * 1024
    );

    // Performs a lightweight HEAD request and returns the validators exposed by
    // the remote server. These are used by CatalogManager to avoid downloading
    // an unchanged catalog body.
    HttpResult fetchRemoteValidators(
        const std::string& url,
        std::string& etag,
        std::string& lastModified
    );

    /**
     * POST a JSON body (Content-Type: application/json).
     * Used for Discord error reports. Does not affect file downloads.
     * Treats HTTP 2xx (including 204) as success.
     */
    HttpResult postJson(
        const std::string& url,
        const std::string& jsonBody,
        size_t maxResponseBytes = 4096
    );

    int lastStatusCode() const { return lastStatus_; }
    const std::string& lastError() const { return lastError_; }
    bool lastRangeAccepted() const { return lastRangeAccepted_; }
    bool lastSegmentedZip() const { return lastSegmentedZip_; }
    // True when the current resource is unreachable or returned a terminal HTTP status.
    bool lastSourceUnavailable() const { return lastSourceUnavailable_; }
    const std::string& lastEtag() const { return lastEtag_; }
    const std::string& lastModified() const { return lastModified_; }

private:
    bool initialized_ = false;
    int lastStatus_ = 0;
    bool lastRangeAccepted_ = false;
    bool lastSegmentedZip_ = false;
    bool lastSourceUnavailable_ = false;
    std::string lastError_;
    std::string lastEtag_;
    std::string lastModified_;
    // Ephemeral per-job Archive.org storage edge. Never persisted and only
    // reused after a fresh range probe of the same URL/size/checkpoint.
    std::string fastResumeSourceUrl_;
    std::string fastResumeDestination_;
    std::string fastResumeServer_;
    uint64_t fastResumeSize_ = 0;
    std::string failedResumeServer_;

    int tplHttp_ = -1;
    int tplSsl_ = -1;

    void setError(const std::string& msg);
};

const char* toString(HttpResult r);

} // namespace psvitaalive
