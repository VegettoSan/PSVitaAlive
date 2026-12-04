#pragma once
#include <atomic>
#include <cstddef>
#include <string>
namespace psvitaalive {
struct CommunityProbeResult {
    bool ok=false;
    int curlCode=-1;
    long httpStatus=0, verifyResult=-1;
    double elapsedMs=0;
    std::string backend, detail;
};
bool validCommunityHealth(const std::string& body);
CommunityProbeResult probeCommunityHealth(const std::atomic<bool>& cancel);
}
