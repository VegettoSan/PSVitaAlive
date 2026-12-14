#include "network/sony_psp_range_policy.hpp"
#include "network/parallel_archive_download.hpp"
#include "network/parallel_resume_policy.hpp"
#include "network/transfer_speed_policy.hpp"

#include "diagnostic_logger.hpp"
#include "performance_diagnostics.hpp"
#include "storage/storage_manager.hpp"

#include <curl/curl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <strings.h>

namespace psvitaalive {
namespace {

constexpr size_t kParts = 6;
// Files under 1 MiB are cheaper to download serially than to split/join.
constexpr uint64_t kMinimumBytes = 1ULL * 1024ULL * 1024ULL;
constexpr uint64_t kSixWayBytes = 8ULL * 1024ULL * 1024ULL;
constexpr uint64_t kDiskReserve = 32ULL * 1024ULL * 1024ULL;
// Large files were spending extra time joining sequential range part files.
// Larger sequential assembly batches reduce ux0 read/write syscalls for
// multi-gigabyte archives. The file is never loaded fully into RAM.
constexpr size_t kJoinBuffer = 1024 * 1024;
// 384 KiB per active range amortizes ux0 writes while keeping six
// concurrent stream buffers bounded to 2.25 MiB total.
constexpr size_t kPartWriteBuffer = 384 * 1024;
// Tiny cooperative yields during sustained ux0 disk writes, without
// reducing the parallel connection count or changing transfer integrity.
constexpr uint64_t kIoYieldStep = 4ULL * 1024ULL * 1024ULL;
constexpr const char* kUserAgent =
    "PSVitaAlive/1.14 (PlayStation Vita; +https://github.com/VegettoSan/PSVitaAlive)";

struct Session {
    const HttpProgressFn* progress = nullptr;
    const HttpCancelFn* cancel = nullptr;
    uint64_t size = 0;
    uint64_t received = 0;
    uint64_t written = 0; // validated prefixes plus successful writes, excludes buffers
    uint64_t startUs = 0;
    uint64_t lastReportUs = 0;
    bool stopped = false;
    bool reusedCheckpoint = false;
    std::string requiredValidator;
    uint64_t initialReceived = 0;
    TransferSpeedSampler speed;
};

struct Part {
    Session* session = nullptr;
    CURL* easy = nullptr;
    curl_slist* headers = nullptr;
    SceUID fd = -1;
    std::unique_ptr<unsigned char[]> writeBuffer;
    size_t buffered = 0;
    uint64_t bytesSinceYield = 0;
    std::string path;
    std::string range;
    std::string etag;
    std::string lastModified;
    uint64_t start = 0;
    uint64_t originStart = 0;
    uint64_t saved = 0;
    uint64_t end = 0;
    uint64_t received = 0;
    long status = 0;
    bool validRange = false;
    bool ioError = false;
    bool rangeError = false;
    bool added = false;
    bool done = false;
    bool skipped = false; // full segment already saved, still verified against fresh probe
    CURLcode code = CURLE_OK;
    char error[CURL_ERROR_SIZE] = {};
};

static uint64_t monotonicUs() {
    return sceKernelGetProcessTimeWide();
}

// Wait for socket activity rather than sleeping at a fixed transfer cadence.
// curl_multi_poll (7.66+) also waits when libcurl has no socket descriptor;
// retain a bounded fallback for older VitaSDK libcurl builds.
static CURLMcode waitForMultiActivity(CURLM* multi, int timeoutMs) {
#if LIBCURL_VERSION_NUM >= 0x074200
    int ready = 0;
    return curl_multi_poll(multi, nullptr, 0, timeoutMs, &ready);
#else
    int ready = 0;
    const CURLMcode result = curl_multi_wait(multi, nullptr, 0, timeoutMs, &ready);
    if (result == CURLM_OK && ready == 0)
        sceKernelDelayThread(static_cast<unsigned int>(timeoutMs) * 1000U);
    return result;
#endif
}

static bool isCancelled(const Session& s) {
    return s.cancel && *s.cancel && (*s.cancel)();
}

static bool startsWithHeader(const char* buf, size_t bytes, const char* prefix) {
    const size_t len = std::strlen(prefix);
    return bytes >= len && strncasecmp(buf, prefix, len) == 0;
}

static std::string headerText(const char* buf, size_t bytes, size_t prefix) {
    size_t from = prefix;
    while (from < bytes && (buf[from] == ' ' || buf[from] == '\t')) ++from;
    size_t end = bytes;
    while (end > from && (buf[end - 1] == '\r' || buf[end - 1] == '\n' ||
                           buf[end - 1] == ' ' || buf[end - 1] == '\t')) --end;
    return std::string(buf + from, end - from);
}

static size_t onHeader(char* ptr, size_t size, size_t nmemb, void* userdata) {
    Part* p = static_cast<Part*>(userdata);
    const size_t n = size * nmemb;
    if (!p || !n) return n;
    if (startsWithHeader(ptr, n, "HTTP/")) {
        p->status = 0;
        p->validRange = false;
        p->etag.clear();
        p->lastModified.clear();
        const std::string line(ptr, n);
        long code = 0;
        if (std::sscanf(line.c_str(), "HTTP/%*s %ld", &code) == 1)
            p->status = code;
    } else if (startsWithHeader(ptr, n, "Content-Range:")) {
        const std::string value = headerText(ptr, n, std::strlen("Content-Range:"));
        unsigned long long begin = 0, end = 0, total = 0;
        if (std::sscanf(value.c_str(), "bytes %llu-%llu/%llu", &begin, &end, &total) == 3) {
            p->validRange = begin == p->start && end == p->end &&
                            total == p->session->size;
        }
    } else if (startsWithHeader(ptr, n, "ETag:")) {
        p->etag = headerText(ptr, n, std::strlen("ETag:"));
    } else if (startsWithHeader(ptr, n, "Last-Modified:")) {
        p->lastModified = headerText(ptr, n, std::strlen("Last-Modified:"));
    }
    return n;
}

static void sendProgress(Session& s, bool finished = false, bool finalizing = false) {
    if (!s.progress || !*s.progress) return;
    const uint64_t now = monotonicUs();
    if (!finished && !finalizing && now - s.lastReportUs < 250000ULL) return;
    s.lastReportUs = now;
    HttpProgress p;
    // Hold at 99% only when assembly is required; direct ZIP/VPK skips it.
    p.absoluteDownloaded = finished ? s.size
        : (s.received >= s.size ? s.size - 1 : s.received);
    p.downloaded = p.absoluteDownloaded;
    p.total = s.size;
    // Bytes from older paused sessions are progress, NOT transfer speed.
    const uint64_t newBytes = s.received >= s.initialReceived
        ? s.received - s.initialReceived : 0;
    p.bytesPerSecond = finalizing || finished ? 0
        : s.speed.observe(now, newBytes);
    p.finalizing = finalizing;
    p.parallelCheckpointReused = s.reusedCheckpoint;
    p.stagingKnown = !finished && !finalizing;
    p.stagingWritten = s.written;
    (*s.progress)(p);
}

static bool flushPartBuffer(Part& p) {
    size_t offset = 0;
    while (offset < p.buffered) {
        const int wrote = sceIoWrite(p.fd, p.writeBuffer.get() + offset,
                                    static_cast<unsigned int>(p.buffered - offset));
        if (wrote <= 0) { p.ioError = true; return false; }
        offset += static_cast<size_t>(wrote);
    }
    p.session->written += p.buffered;
    p.bytesSinceYield += p.buffered;
    p.buffered = 0;
    if (p.bytesSinceYield >= kIoYieldStep) {
        p.bytesSinceYield = 0;
        sceKernelDelayThread(1000);
    }
    return true;
}

static std::string strongValidator(const std::string& etag, const std::string& modified);

static size_t onWrite(char* data, size_t size, size_t nmemb, void* userdata) {
    Part* p = static_cast<Part*>(userdata);
    const size_t n = size * nmemb;
    if (!p || !n) return n;
    Session& s = *p->session;
    if (isCancelled(s)) {
        s.stopped = true;
        return 0;
    }
    // Never accept a full 200 response to a Range request or an error page.
    const uint64_t length = p->end - p->start + 1;
    if (p->status != 206 || !p->validRange ||
        (p->received == 0 && !s.requiredValidator.empty() &&
         strongValidator(p->etag, p->lastModified) != s.requiredValidator) ||
        p->received > length || n > length - p->received) {
        p->rangeError = true;
        return 0;
    }
    size_t copied = 0;
    while (copied < n) {
        if (p->buffered == kPartWriteBuffer && !flushPartBuffer(*p))
            return 0;
        const size_t available = kPartWriteBuffer - p->buffered;
        const size_t take = (n - copied < available) ? (n - copied) : available;
        std::memcpy(p->writeBuffer.get() + p->buffered, data + copied, take);
        p->buffered += take;
        copied += take;
    }
    p->received += static_cast<uint64_t>(n);
    s.received += static_cast<uint64_t>(n);
    sendProgress(s);
    return n;
}

static int onTransfer(void* userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    Part* p = static_cast<Part*>(userdata);
    if (p && isCancelled(*p->session)) {
        p->session->stopped = true;
        return 1;
    }
    return 0;
}

static std::string partPath(const std::string& base, size_t part) {
    return part == 0 ? base : base + ".range" + std::to_string(part);
}

static std::string checkpointPath(const std::string& base) {
    return base + ".range.resume";
}
static void clearPartFiles(const std::string& base, bool includeFirst) {
    for (size_t i = includeFirst ? 0 : 1; i < kParts; ++i)
        sceIoRemove(partPath(base, i).c_str());
    sceIoRemove(checkpointPath(base).c_str());
}

// Compact checkpoint: resource identity is FNV-1a over canonical URL + a
// strong ETag (or Last-Modified). File lengths provide per-part offsets;
// never trust a checkpoint without a fresh matching HTTP 206 probe.
struct RangeCheckpoint {
    uint64_t total = 0;
    unsigned count = 0;
    unsigned segmented = 0;
    uint64_t identity = 0;
};
static uint64_t identityHash(const std::string& url, const std::string& validator) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : url + "\n" + validator) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}
static std::string strongValidator(const std::string& etag,
                                   const std::string& modified) {
    if (!etag.empty() && etag.compare(0, 2, "W/") != 0)
        return "E:" + etag;
    return modified.empty() ? std::string() : "M:" + modified;
}
static bool readCheckpoint(const std::string& base, RangeCheckpoint& meta) {
    const std::string path = checkpointPath(base);
    const SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (fd < 0) return false;
    char data[192] = {};
    const int n = sceIoRead(fd, data, sizeof(data) - 1);
    sceIoClose(fd);
    unsigned long long total = 0, identity = 0;
    unsigned count = 0, segmented = 0;
    if (n <= 0 || std::sscanf(data, "PSVARANGE2 %llu %u %u %llu",
        &total, &count, &segmented, &identity) != 4 ||
        total < kMinimumBytes || !parallelPartCountSupported(count) ||
        segmented > 1 || identity == 0) return false;
    meta.total = static_cast<uint64_t>(total);
    meta.count = count;
    meta.segmented = segmented;
    meta.identity = static_cast<uint64_t>(identity);
    return true;
}
static bool saveCheckpoint(const std::string& base, const RangeCheckpoint& meta) {
    char data[192];
    const int n = sceClibSnprintf(data, sizeof(data),
        "PSVARANGE2 %llu %u %u %llu\n",
        (unsigned long long)meta.total, meta.count, meta.segmented,
        (unsigned long long)meta.identity);
    if (n <= 0 || n >= static_cast<int>(sizeof(data))) return false;
    const std::string path = checkpointPath(base);
    const SceUID fd = sceIoOpen(path.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return false;
    const int wrote = sceIoWrite(fd, data, static_cast<unsigned int>(n));
    sceIoClose(fd);
    if (wrote != n) {
        sceIoRemove(path.c_str());
        return false;
    }
    return true;
}
static uint64_t savedPrefixes(const std::string& base, uint64_t total,
                              size_t partCount, bool& valid) {
    valid = (total >= kMinimumBytes && parallelPartCountSupported(static_cast<unsigned>(partCount)));
    if (!valid) return 0;
    const uint64_t chunk = total / partCount;
    uint64_t sum = 0;
    for (size_t i = 0; i < partCount; ++i) {
        const uint64_t start = i * chunk;
        const uint64_t end = (i + 1 == partCount) ? total - 1 : (i + 1) * chunk - 1;
        SceIoStat stat{};
        const bool exists = sceIoGetstat(partPath(base, i).c_str(), &stat) >= 0;
        if (exists && stat.st_size < 0) { valid = false; return 0; }
        const uint64_t bytes = exists ? static_cast<uint64_t>(stat.st_size) : 0;
        if (!parallelSavedPrefixValid(start, end, bytes)) {
            valid = false;
            return 0;
        }
        sum += bytes;
    }
    return sum;
}


static bool writeAll(SceUID fd, const unsigned char* bytes, size_t n) {
    size_t pos = 0;
    while (pos < n) {
        const int wrote = sceIoWrite(fd, bytes + pos, static_cast<unsigned int>(n - pos));
        if (wrote <= 0) return false;
        pos += static_cast<size_t>(wrote);
    }
    return true;
}

// Assemble sequentially when a non-ZIP payload still needs a single file.
static bool joinParts(
    const std::string& base,
    uint64_t total,
    size_t partCount,
    bool preservePartsUntilComplete
) {
    size_t joinChunk = kJoinBuffer;
    std::unique_ptr<unsigned char[]> buf(new (std::nothrow) unsigned char[joinChunk]);
    if (!buf) {
        // RAM is tight on some Vita configurations; preserve the legacy
        // 256 KiB assembly path rather than failing a valid 2 GB download.
        joinChunk = 256 * 1024;
        buf.reset(new (std::nothrow) unsigned char[joinChunk]);
    }
    if (!buf) return false;

    SceUID dst = sceIoOpen(base.c_str(), SCE_O_WRONLY | SCE_O_APPEND, 0777);
    if (dst < 0) return false;
    bool ok = true;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    const uint64_t joinStartedUs = sceKernelGetProcessTimeWide();
#endif
    uint64_t joinedSinceYield = 0;
    for (size_t i = 1; i < partCount && ok; ++i) {
        const std::string file = partPath(base, i);
        SceUID src = sceIoOpen(file.c_str(), SCE_O_RDONLY, 0);
        if (src < 0) { ok = false; break; }
        for (;;) {
            const int count = sceIoRead(src, buf.get(), static_cast<unsigned int>(joinChunk));
            if (count < 0) { ok = false; break; }
            if (count == 0) break;
            if (!writeAll(dst, buf.get(), static_cast<size_t>(count))) {
                ok = false;
                break;
            }
            joinedSinceYield += static_cast<uint64_t>(count);
            if (joinedSinceYield >= kIoYieldStep) {
                joinedSinceYield = 0;
                sceKernelDelayThread(1000);
            }
        }
        sceIoClose(src);
        if (ok && !preservePartsUntilComplete) sceIoRemove(file.c_str());
    }
    sceIoClose(dst);
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    diagnostics::log(std::string("[HTTP] ranges appended elapsed_ms=") +
                     std::to_string((sceKernelGetProcessTimeWide() - joinStartedUs) / 1000ULL));
#endif
    SceIoStat stat{};
    if (!ok || sceIoGetstat(base.c_str(), &stat) < 0 ||
        static_cast<uint64_t>(stat.st_size) != total) return false;
    // Recovery must never delete a range before the complete archive exists.
    if (preservePartsUntilComplete) {
        for (size_t i = 1; i < partCount; ++i)
            sceIoRemove(partPath(base, i).c_str());
    }

    return true;
}


// Accept range responses only over HTTPS and from the expected Archive family.
// The separately pinned Sony HTTP route does not use this redirect policy.
// Archive direct HTTP remains limited to its own validated storage hosts.
static bool isDirectHttp(const std::string& url) {
    return url.compare(0, 7, "http://") == 0;
}

static bool usableArchiveFinalUrl(const char* rawUrl, bool requireHttp, bool archiveOnly) {
    if (!rawUrl) return false;
    const std::string url(rawUrl);
    const size_t offset = url.compare(0, 7, "http://") == 0 ? 7 :
        (url.compare(0, 8, "https://") == 0 ? 8 : 0);
    if (!offset || (requireHttp && offset != 7) ||
        (!requireHttp && offset != 8)) return false;
    if (!archiveOnly) return !requireHttp;
    const size_t end = url.find_first_of("/?#:", offset);
    const std::string host = url.substr(offset, end == std::string::npos ?
        std::string::npos : end - offset);
    if (host == "archive.org") return true;
    static const std::string suffix = ".archive.org";
    return host.size() > suffix.size() &&
           host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static void closeParts(CURLM* multi, std::array<Part, kParts>& parts) {
    for (Part& p : parts) {
        if (p.easy) {
            if (multi && p.added) curl_multi_remove_handle(multi, p.easy);
            curl_easy_cleanup(p.easy);
            p.easy = nullptr;
        }
        if (p.headers) curl_slist_free_all(p.headers);
        p.headers = nullptr;
        if (p.fd >= 0) sceIoClose(p.fd);
        p.fd = -1;
    }
    if (multi) curl_multi_cleanup(multi);
}

 } // namespace

void discardParallelSavedRanges(const std::string& destination) {
    clearPartFiles(destination, true);
}

uint64_t parallelSavedBytes(const std::string& destination) {
    RangeCheckpoint ck;
    if (!readCheckpoint(destination, ck)) return 0;
    bool valid = false;
    const uint64_t bytes = savedPrefixes(destination, ck.total, ck.count, valid);
    return valid ? bytes : 0;
}

ParallelArchiveOutcome downloadArchiveRanges(
    const std::string& url,
    const std::string& destination,
    uint64_t authoritativeSize,
    const HttpProgressFn& onProgress,
    const HttpCancelFn& shouldCancel,
    const std::string& expectedEtag,
    const std::string& expectedModified,
    bool keepZipParts,
    const HttpCancelFn& shouldPause,
    const std::string& resourceIdentity,
    const std::string& probeEtag,
    const std::string& probeModified,
    unsigned retryIndex,
    bool allowSonyPspHttpRanges
) {
    resetHttpStaging(onProgress);
    if (authoritativeSize < kMinimumBytes || url.empty()) return ParallelArchiveOutcome::Skipped;
    const bool sonyPspHttp = allowSonyPspHttpRanges && !keepZipParts &&
        sony_psp_ranges::acceptsProbe(resourceIdentity, url, probeEtag) && expectedEtag == probeEtag;
    const bool archiveOnly = !sonyPspHttp && url.find("archive.org/") != std::string::npos;
    size_t partCount = sonyPspHttp || authoritativeSize < kSixWayBytes ? 2 : kParts;
    RangeCheckpoint checkpoint;
    const bool checkpointFound = readCheckpoint(destination, checkpoint);
    // A download paused by the previous 2/4-range client must resume with its
    // original boundaries. New eligible large downloads use six ranges.
    if (!sonyPspHttp && checkpointFound &&
        checkpoint.total == authoritativeSize &&
        checkpoint.segmented == static_cast<unsigned>(keepZipParts ? 1 : 0) &&
        parallelPartCountSupported(checkpoint.count)) {
        partCount = checkpoint.count;
    }
    // On the retro CDN we use two connections to bound .pkg staging space,
    // then join the verified ranges for the unchanged installer.
    if ((!archiveOnly && !sonyPspHttp && isDirectHttp(url)) ||
        (url.compare(0, 8, "https://") != 0 && !isDirectHttp(url)))
        return ParallelArchiveOutcome::Skipped;

    // Directly extracted ZIP/VPK containers do not need space for an
    // assembled duplicate. Joined formats keep the original conservative
    // staging budget; low-space cases fall back to the serial download path.
    uint64_t freeBytes = 0, capacity = 0;
    const uint64_t extra = keepZipParts
        ? 0 : (authoritativeSize - authoritativeSize / partCount);
    const uint64_t cachedBytes = parallelSavedBytes(destination);
    if (!StorageManager::queryUx0Space(freeBytes, capacity) ||
        extra > UINT64_MAX - kDiskReserve ||
        authoritativeSize > UINT64_MAX - extra - kDiskReserve ||
        freeBytes < authoritativeSize - std::min(authoritativeSize, cachedBytes) + extra + kDiskReserve) {
        diagnostics::log("[HTTP] range download skipped: insufficient staging space");
        return ParallelArchiveOutcome::Skipped;
    }

    CURLM* multi = curl_multi_init();
    if (!multi) return ParallelArchiveOutcome::Skipped;
    std::array<Part, kParts> parts{};
    Session session;
    session.progress = &onProgress;
    session.cancel = &shouldCancel;
    session.size = authoritativeSize;
    session.startUs = monotonicUs();
    bool setupOk = true;
    bool setupIoError = false;
    const uint64_t chunk = authoritativeSize / partCount;

    // A checkpoint authorizes reuse only when a new, independently obtained
    // HTTP 206 probe proves the same resource size and strong validator.
    const std::string validator = strongValidator(probeEtag, probeModified);
    session.requiredValidator = validator; // also enforce known fresh-probe identity
    bool prefixesValid = false;
    const bool reuse = checkpointFound &&
        checkpoint.total == authoritativeSize && checkpoint.count == partCount &&
        checkpoint.segmented == static_cast<unsigned>(keepZipParts ? 1 : 0) &&
        !resourceIdentity.empty() && !validator.empty() &&
        checkpoint.identity == identityHash(resourceIdentity, validator) &&
        savedPrefixes(destination, authoritativeSize, partCount, prefixesValid) <= authoritativeSize &&
        prefixesValid;
    if (!reuse && checkpointFound) {
        diagnostics::log("[HTTP] parallel checkpoint rejected; existing files retained");
        closeParts(multi, parts);
        return ParallelArchiveOutcome::CheckpointRejected;
    }
    if (reuse) {
        session.reusedCheckpoint = true;
        session.requiredValidator = validator;
        session.received = savedPrefixes(destination, authoritativeSize, partCount, prefixesValid);
        session.written = session.received;
        diagnostics::log("[HTTP] parallel verified checkpoint; reuse_bytes=" +
                         std::to_string(session.received));
        sendProgress(session);
    }
    const uint64_t previouslySaved = session.received;
    session.initialReceived = previouslySaved;
    session.speed.sampleUs = monotonicUs();
    session.speed.sampleBytes = 0;
    for (size_t i = 0; i < partCount; ++i) {
        Part& p = parts[i];
        p.session = &session;
        p.originStart = i * chunk;
        p.end = (i + 1 == partCount) ? authoritativeSize - 1 : ((i + 1) * chunk - 1);
        p.path = partPath(destination, i);
        SceIoStat oldStat{};
        if (reuse && sceIoGetstat(p.path.c_str(), &oldStat) >= 0 && oldStat.st_size > 0)
            p.saved = static_cast<uint64_t>(oldStat.st_size);
        p.start = parallelNextByte(p.originStart, p.saved);
        if (!parallelRangePending(p.originStart, p.end, p.saved)) {
            p.skipped = true;
            p.done = true;
            p.status = 206;
            p.validRange = true;
            p.etag = probeEtag;
            p.lastModified = probeModified;
            diagnostics::log("[HTTP] parallel complete cached segment part=" + std::to_string(i));
            continue;
        }
        p.range = std::to_string(p.start) + "-" + std::to_string(p.end);
        p.fd = sceIoOpen(p.path.c_str(),
            SCE_O_WRONLY | SCE_O_CREAT | (p.saved > 0 ? SCE_O_APPEND : SCE_O_TRUNC), 0777);
        if (p.fd < 0) { setupIoError = true; setupOk = false; break; }
        p.writeBuffer.reset(new (std::nothrow) unsigned char[kPartWriteBuffer]);
        if (!p.writeBuffer) { setupOk = false; break; }
        p.easy = curl_easy_init();
        if (!p.easy) { setupOk = false; break; }
        p.headers = curl_slist_append(p.headers, "Accept: */*");
        p.headers = curl_slist_append(p.headers, "Accept-Encoding: identity");
        if (archiveOnly) p.headers = curl_slist_append(p.headers, "Referer: https://archive.org/");
        if (sonyPspHttp) {
            const std::string ifRange = "If-Range: " + expectedEtag;
            auto* extraHeader = curl_slist_append(p.headers, ifRange.c_str());
            if (!extraHeader) { setupOk = false; break; }
            p.headers = extraHeader;
        }
        if (!p.headers) { setupOk = false; break; }
        curl_easy_setopt(p.easy, CURLOPT_URL, url.c_str());
        curl_easy_setopt(p.easy, CURLOPT_HTTPGET, 1L);
        curl_easy_setopt(p.easy, CURLOPT_RANGE, p.range.c_str());
        curl_easy_setopt(p.easy, CURLOPT_HTTPHEADER, p.headers);
        curl_easy_setopt(p.easy, CURLOPT_USERAGENT, kUserAgent);
        curl_easy_setopt(p.easy, CURLOPT_SSL_VERIFYPEER, 0L); // Legacy Vita TLS policy; separate hardening needed
        curl_easy_setopt(p.easy, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(p.easy, CURLOPT_SSLVERSION, CURL_SSLVERSION_DEFAULT);
        curl_easy_setopt(p.easy, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        curl_easy_setopt(p.easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(p.easy, CURLOPT_CONNECTTIMEOUT, 20L);
        curl_easy_setopt(p.easy, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(p.easy, CURLOPT_LOW_SPEED_TIME, 60L);
        curl_easy_setopt(p.easy, CURLOPT_FOLLOWLOCATION, sonyPspHttp ? 0L : 1L);
        curl_easy_setopt(p.easy, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(p.easy, CURLOPT_NOSIGNAL, 1L);
        // Larger receive chunks reduce callback overhead across six active ranges.
        curl_easy_setopt(p.easy, CURLOPT_BUFFERSIZE, 128L * 1024L);
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(p.easy, CURLOPT_PROTOCOLS_STR, isDirectHttp(url) ? "http" : "https");
        curl_easy_setopt(p.easy, CURLOPT_REDIR_PROTOCOLS_STR, isDirectHttp(url) ? "http" : "https");
#else
        curl_easy_setopt(p.easy, CURLOPT_PROTOCOLS, (long)(isDirectHttp(url) ? CURLPROTO_HTTP : CURLPROTO_HTTPS));
        curl_easy_setopt(p.easy, CURLOPT_REDIR_PROTOCOLS, (long)(isDirectHttp(url) ? CURLPROTO_HTTP : CURLPROTO_HTTPS));
#endif
        curl_easy_setopt(p.easy, CURLOPT_WRITEFUNCTION, onWrite);
        curl_easy_setopt(p.easy, CURLOPT_WRITEDATA, &p);
        curl_easy_setopt(p.easy, CURLOPT_HEADERFUNCTION, onHeader);
        curl_easy_setopt(p.easy, CURLOPT_HEADERDATA, &p);
        curl_easy_setopt(p.easy, CURLOPT_ERRORBUFFER, p.error);
        curl_easy_setopt(p.easy, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(p.easy, CURLOPT_XFERINFOFUNCTION, onTransfer);
        curl_easy_setopt(p.easy, CURLOPT_XFERINFODATA, &p);
        if (curl_multi_add_handle(multi, p.easy) != CURLM_OK) {
            setupOk = false;
            break;
        }
        p.added = true;
    }

    bool networkOk = setupOk;
    if (networkOk) {
        diagnostics::log(std::string("[HTTP] starting ") + std::to_string(partCount) + "-range parallel payload download");
        int active = 0;
        CURLMcode mr;
        do { mr = curl_multi_perform(multi, &active); }
        while (mr == CURLM_CALL_MULTI_PERFORM);
        if (mr != CURLM_OK) networkOk = false;

        while (networkOk && active > 0) {
            if (isCancelled(session)) { session.stopped = true; break; }
            // React to socket readiness instead of imposing a fixed 25 ms
            // sleep. The 50 ms cap keeps cancellation responsive on quiet links.
            mr = waitForMultiActivity(multi, 50);
            if (mr != CURLM_OK) {
                networkOk = false;
                break;
            }
            do { mr = curl_multi_perform(multi, &active); }
            while (mr == CURLM_CALL_MULTI_PERFORM);
            if (mr != CURLM_OK) networkOk = false;
        }

        int messages = 0;
        CURLMsg* msg = nullptr;
        while ((msg = curl_multi_info_read(multi, &messages)) != nullptr) {
            if (msg->msg != CURLMSG_DONE) continue;
            for (Part& p : parts) {
                if (p.easy == msg->easy_handle) {
                    p.done = true;
                    p.code = msg->data.result;
                    const char* reached = nullptr;
                    curl_easy_getinfo(p.easy, CURLINFO_EFFECTIVE_URL, &reached);
                    if (sonyPspHttp ? (!reached || url != reached) :
                        !usableArchiveFinalUrl(reached, isDirectHttp(url), archiveOnly))
                        p.rangeError = true;
                    // Keep failed-range status for support without logging the URL or peer IP.
                    if (p.code != CURLE_OK || p.status != 206 || p.rangeError || p.ioError ||
                        p.received != p.end - p.start + 1) {
                        diagnostics::log("[HTTP] range incomplete part=" +
                            std::to_string(&p - parts.data()) + " HTTP=" + std::to_string(p.status) +
                            " curl=" + std::to_string(p.code) + " bytes=" + std::to_string(p.received) +
                            " expected=" + std::to_string(p.end - p.start + 1));
                    }
                    break;
                }
            }
        }
        for (size_t i = 0; i < partCount; ++i) {
            const Part& p = parts[i];
            if ((!p.skipped && (!p.done || p.code != CURLE_OK ||
                p.received != p.end - p.start + 1)) ||
                p.status != 206 || !p.validRange || p.rangeError || p.ioError) {
                networkOk = false;
            }
        }
        // Flush completed buffers. After interruptions we also flush safe
        // prefixes before checkpointing, so on-disk lengths are authoritative.
        if (networkOk) {
            for (size_t i = 0; i < partCount; ++i) {
                Part& p = parts[i];
                if (!flushPartBuffer(p)) {
                    networkOk = false;
                    break;
                }
            }
        }
        // Generic HTTPS ranges must match the validator from the initial
        // successful 206 probe; never combine versions of a changing file.
        if (networkOk && (!expectedEtag.empty() || !expectedModified.empty())) {
            for (size_t i = 0; i < partCount; ++i) {
                if ((!expectedEtag.empty() && parts[i].etag != expectedEtag) ||
                    (!expectedModified.empty() &&
                     parts[i].lastModified != expectedModified)) {
                    networkOk = false;
                    break;
                }
            }
        }
        // Reject inconsistent replicas or an object replaced mid-download.
        if (networkOk) {
            for (size_t i = 1; i < partCount; ++i) {
                if (parts[i].etag != parts[0].etag ||
                    (!sonyPspHttp && parts[i].lastModified != parts[0].lastModified)) {
                    networkOk = false;
                    break;
                }
            }
        }
    }

    // No credit while ranges are verified, discarded, retried or joined.
    resetHttpStaging(onProgress);
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    // Measure the real transfer phase separately from metadata selection,
    // post-download joining and extraction. No additional network requests.
    const uint64_t transferUs = monotonicUs() - session.startUs;
    const uint64_t transferredThisAttempt = session.received - previouslySaved;
    const uint64_t aggregateBps = transferRateBps(transferredThisAttempt, transferUs);
    char totals[240];
    sceClibSnprintf(totals, sizeof(totals),
        "[HTTP] range_total parts=%u bytes=%llu elapsed_ms=%llu avg_Bps=%llu",
        static_cast<unsigned>(partCount),
        (unsigned long long)session.received,
        (unsigned long long)(transferUs / 1000ULL),
        (unsigned long long)aggregateBps);
    diagnostics::log(totals);
#endif

    bool ioError = setupIoError;
    for (const Part& p : parts) ioError = ioError || p.ioError;

    // An interrupted libcurl multi transfer may still have up to 256 KiB
    // buffered per live part. Flush those bytes before closing the FDs;
    // on-disk lengths, not in-memory progress counters, define resume offsets.
    if (session.stopped || !networkOk) {
        for (Part& p : parts) {
            if (p.fd >= 0 && p.buffered > 0 && !p.ioError &&
                !p.rangeError && p.status == 206 && p.validRange) {
                if (!flushPartBuffer(p)) ioError = true;
            }
        }
    }
    for (const Part& p : parts) ioError = ioError || p.ioError;

    std::string captureEtag = probeEtag;
    std::string captureModified = probeModified;
    if (strongValidator(captureEtag, captureModified).empty()) {
        for (const Part& p : parts) {
            if (!p.skipped && p.received > 0 && p.status == 206 && p.validRange &&
                !strongValidator(p.etag, p.lastModified).empty()) {
                captureEtag = p.etag;
                captureModified = p.lastModified;
                break;
            }
        }
    }
    const std::string captureValidator = strongValidator(captureEtag, captureModified);
    bool rangeSafe = !ioError && !resourceIdentity.empty() &&
                     !captureValidator.empty();
    for (const Part& p : parts) {
        // A 5xx/ignored range that wrote zero bytes cannot spoil the valid
        // prefixes of other connections. Bytes actually written still need
        // the full range and identity checks.
        if (!parallelReceivedPrefixSafe(p.received, p.ioError, p.rangeError,
                p.status, p.validRange,
                p.skipped || strongValidator(p.etag, p.lastModified) == captureValidator)) {
            rangeSafe = false;
            break;
        }
    }
    closeParts(multi, parts);
    bool diskPrefixesValid = false;
    const uint64_t onDisk = savedPrefixes(
        destination, authoritativeSize, partCount, diskPrefixesValid);
    rangeSafe = rangeSafe && diskPrefixesValid && onDisk <= authoritativeSize;
    const RangeCheckpoint checkpointOut{
        authoritativeSize, static_cast<unsigned>(partCount),
        static_cast<unsigned>(keepZipParts ? 1 : 0),
        rangeSafe ? identityHash(resourceIdentity, captureValidator) : 0ULL
    };
    const bool interrupted = session.stopped || isCancelled(session);
    const bool paused = interrupted && shouldPause && shouldPause();
    bool saved = false;
    if ((paused || (!networkOk && !interrupted)) && rangeSafe)
        saved = saveCheckpoint(destination, checkpointOut);

    if (interrupted) {
        if (paused) {
            if (!saved) clearPartFiles(destination, true);
            diagnostics::log(std::string("[HTTP] parallel pause checkpoint bytes=") +
                             std::to_string(saved ? onDisk : 0));
            return ParallelArchiveOutcome::Paused;
        }
        clearPartFiles(destination, true);
        diagnostics::log("[HTTP] parallel download cancelled");
        return ParallelArchiveOutcome::Cancelled;
    }
    if (ioError) {
        clearPartFiles(destination, true);
        diagnostics::log("[HTTP] parallel download storage error");
        return ParallelArchiveOutcome::IoError;
    }
    if (!networkOk) {
        if (saved && retryIndex < 2) {
            diagnostics::log("[HTTP] parallel retry only incomplete segments attempt=" +
                             std::to_string(retryIndex + 2));
            sceKernelDelayThread(300000);
            return downloadArchiveRanges(url, destination, authoritativeSize,
                onProgress, shouldCancel, expectedEtag, expectedModified,
                keepZipParts, shouldPause, resourceIdentity,
                captureEtag, captureModified,
                retryIndex + 1, sonyPspHttp);
        }
        if (saved) {
            diagnostics::log("[HTTP] parallel network retries exhausted; valid checkpoint preserved for reconnection");
            return ParallelArchiveOutcome::NetworkInterrupted;
        }
        // A validator/range mismatch makes reuse unsafe; preserve the legacy
        // clean serial fallback instead of stitching inconsistent bytes.
        clearPartFiles(destination, true);
        diagnostics::log("[HTTP] parallel ranges exhausted without safe checkpoint; serial fallback");
        return ParallelArchiveOutcome::RetrySerial;
    }
    // Completed range files no longer need the checkpoint.
    sceIoRemove(checkpointPath(destination).c_str());

    // Compressed ZIP/VPKs are consumed directly from their validated 206
    // ranges. Do not assemble or re-read the archive after download.
    if (keepZipParts) {
        diagnostics::log("[HTTP] segmented ZIP/VPK range lengths verified; join skipped");
        sendProgress(session, true);
        return ParallelArchiveOutcome::Segmented;
    }

    // Non-archive payloads may still require one contiguous file.
    sendProgress(session, false, true);
    diagnostics::log("[HTTP] parallel transfer complete; joining required non-ZIP payload");
    if (!joinParts(destination, authoritativeSize, partCount, false)) {
        clearPartFiles(destination, true);
        diagnostics::log("[HTTP] parallel merge failed");
        return ParallelArchiveOutcome::IoError;
    }
    sendProgress(session, true);
    diagnostics::log("[HTTP] parallel payload joined; file length verified");
    return ParallelArchiveOutcome::Complete;
}

bool materializeSegmentedZip(const std::string& base, uint64_t expectedSize) {
    SceIoStat stat{};
    const size_t partCount = sceIoGetstat(partPath(base, 5).c_str(), &stat) >= 0
        ? 6 : (sceIoGetstat(partPath(base, 3).c_str(), &stat) >= 0 ? 4 : 2);
    if (sceIoGetstat(partPath(base, 1).c_str(), &stat) < 0) return false;
    const bool ok = joinParts(base, expectedSize, partCount, true);
    diagnostics::log(ok ? "[HTTP] recovery ZIP materialized"
                        : "[HTTP] recovery ZIP materialization failed");
    return ok;
}

} // namespace psvitaalive
