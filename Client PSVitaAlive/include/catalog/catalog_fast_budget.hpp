#pragma once

#include "yyjson.h"

#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>

namespace psvitaalive::catalog_parse {

// Caps the reader's own live allocations, not the separate input buffer or
// materialized CatalogItems. No pool or pessimistic maximum is preallocated.
// A growing realloc can briefly own both buffers, so admission counts both.
class BoundedJsonAllocator {
public:
    explicit BoundedJsonAllocator(std::size_t limit) : limit_(limit) {}
    BoundedJsonAllocator(const BoundedJsonAllocator&) = delete;
    BoundedJsonAllocator& operator=(const BoundedJsonAllocator&) = delete;

    yyjson_alc interface() {
        return {&allocate, &resize, &release, this};
    }

    std::size_t liveBytes() const { return live_; }
    std::size_t peakBytes() const { return peak_; }

private:
    struct alignas(std::max_align_t) Header { std::size_t total; };

    static constexpr std::size_t overhead = sizeof(Header);
    static bool representable(std::size_t size) {
        return size <= std::numeric_limits<std::size_t>::max() - overhead;
    }
    static void* allocate(void* ctx, std::size_t size) {
        auto& budget = *static_cast<BoundedJsonAllocator*>(ctx);
        if (!representable(size)) return nullptr;
        const auto total = size + overhead;
        if (total > budget.limit_ - budget.live_) return nullptr;
        void* storage = std::malloc(total);
        if (!storage) return nullptr;
        auto* h = ::new (storage) Header{total};
        budget.recordPeak(budget.live_ + total);
        budget.live_ += total;
        return h + 1;
    }
    static void* resize(void* ctx, void* ptr, std::size_t, std::size_t size) {
        if (!ptr) return allocate(ctx, size);
        auto& budget = *static_cast<BoundedJsonAllocator*>(ctx);
        auto* h = static_cast<Header*>(ptr) - 1;
        const auto previous = h->total;
        if (!representable(size)) return nullptr;
        const auto total = size + overhead;
        // Keep the old block on shrink: this is bounded and avoids another
        // allocation/copy just to shrink a yyjson buffer near the limit.
        if (total <= previous) return ptr;
        if (total > budget.limit_ - budget.live_) return nullptr;
        void* storage = std::realloc(h, total);
        if (!storage) return nullptr; // old allocation is still valid
        auto* resized = ::new (storage) Header{total};
        budget.recordPeak(budget.live_ + total);
        budget.live_ = budget.live_ - previous + total;
        return resized + 1;
    }
    static void release(void* ctx, void* ptr) {
        if (!ptr) return;
        auto& budget = *static_cast<BoundedJsonAllocator*>(ctx);
        auto* h = static_cast<Header*>(ptr) - 1;
        budget.live_ -= h->total;
        std::free(h);
    }

    void recordPeak(std::size_t total) {
        if (total > peak_) peak_ = total;
    }

    const std::size_t limit_;
    std::size_t live_ = 0;
    std::size_t peak_ = 0;
};

} // namespace psvitaalive::catalog_parse
