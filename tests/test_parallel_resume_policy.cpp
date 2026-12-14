#include "network/parallel_resume_policy.hpp"
#include <cassert>
#include <cstdint>

using namespace psvitaalive;
int main() {
    // Two-way, legacy four-way and new six-way checkpoints retain exact offsets.
    constexpr uint64_t MiB = 1024ULL * 1024ULL;
    assert(parallelPartLength(0, 3*MiB-1) == 3*MiB);
    assert(parallelSavedPrefixValid(0, 3*MiB-1, 2*MiB));
    assert(parallelRangePending(0, 3*MiB-1, 2*MiB));
    assert(parallelNextByte(0, 2*MiB) == 2*MiB);
    assert(!parallelRangePending(0, 3*MiB-1, 3*MiB));
    assert(!parallelSavedPrefixValid(0, 3*MiB-1, 3*MiB+1));
    assert(!parallelSavedPrefixValid(17, 15, 0));
    // New-download selection: 2 through 8 MiB, 4 through 128 MiB, then 6.
    assert(parallelSelectPartCount(1*MiB) == 2);
    assert(parallelSelectPartCount(8*MiB) == 2);
    assert(parallelSelectPartCount(8*MiB + 1) == 4);
    assert(parallelSelectPartCount(64*MiB) == 4);
    assert(parallelSelectPartCount(128*MiB) == 4);
    assert(parallelSelectPartCount(128*MiB + 1) == 6);
    assert(parallelSelectPartCount(1024*MiB) == 6);
    assert(parallelSelectPartCount(1024*MiB, true) == 2); // Sony PSP HTTP route.
    assert(parallelPartCountSupported(2));
    assert(parallelPartCountSupported(4)); // Existing saved checkpoint compatibility.
    assert(parallelPartCountSupported(6));
    assert(!parallelPartCountSupported(3));
    assert(!parallelPartCountSupported(8));
    constexpr uint64_t size = 1024*MiB;
    constexpr uint64_t chunk = size / 4;
    const uint64_t saved[] = {180*MiB, 110*MiB, 75*MiB, 50*MiB};
    uint64_t totalSaved = 0;
    for (uint64_t i = 0; i < 4; ++i) {
        const uint64_t start = i*chunk;
        const uint64_t end = i == 3 ? size-1 : (i+1)*chunk-1;
        assert(parallelSavedPrefixValid(start, end, saved[i]));
        assert(parallelNextByte(start, saved[i]) == start + saved[i]);
        totalSaved += saved[i];
    }
    assert(totalSaved == 415*MiB);
    assert(size-totalSaved == 609*MiB);
    // Six independently resumed prefixes, including the shorter final segment.
    constexpr uint64_t chunk6 = size / 6;
    const uint64_t saved6[] = {10*MiB, 20*MiB, 30*MiB, 40*MiB, 50*MiB, 60*MiB};
    uint64_t sixSaved = 0;
    for (uint64_t i = 0; i < 6; ++i) {
        const uint64_t start = i * chunk6;
        const uint64_t end = i == 5 ? size - 1 : (i + 1) * chunk6 - 1;
        assert(parallelSavedPrefixValid(start, end, saved6[i]));
        assert(parallelRangePending(start, end, saved6[i]));
        assert(parallelNextByte(start, saved6[i]) == start + saved6[i]);
        sixSaved += saved6[i];
    }
    assert(sixSaved == 210*MiB);
    assert(size-sixSaved == 814*MiB);
    // End is inclusive; 64-bit offsets must not wrap near 4 GiB.
    constexpr uint64_t bigStart = 5ULL*1024*MiB;
    assert(parallelNextByte(bigStart, 10*MiB) == bigStart+10*MiB);
    assert(parallelPartLength(bigStart, bigStart+12*MiB-1) == 12*MiB);
    // One failed connection may return an error body without writing bytes.
    // The other three validated prefixes remain recoverable.
    assert(parallelReceivedPrefixSafe(0, false, true, 503, false, false));
    assert(parallelReceivedPrefixSafe(128*MiB, false, false, 206, true, true));
    assert(!parallelReceivedPrefixSafe(128*MiB, false, false, 206, true, false));
    assert(!parallelReceivedPrefixSafe(128*MiB, false, true, 206, true, true));
    assert(!parallelReceivedPrefixSafe(0, true, false, 0, false, false));
    return 0;
}
