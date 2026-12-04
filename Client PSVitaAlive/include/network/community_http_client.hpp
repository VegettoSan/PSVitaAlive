#pragma once
#include <atomic>
#include <cstddef>
#include <string>
namespace psvitaalive {
enum class CommunityProbeMode { Normal, InvalidCA };
struct CommunityProbeResult {
    bool ok=false;
    int curlCode=-1;
    long httpStatus=0, verifyResult=-1;
    double elapsedMs=0;
    size_t caBytes=0;
    bool caHashOk=false;
    std::string backend, detail;
};
bool validCommunityHealth(const std::string& body);
CommunityProbeResult probeCommunityHealth(CommunityProbeMode mode, const std::atomic<bool>& cancel);
}
