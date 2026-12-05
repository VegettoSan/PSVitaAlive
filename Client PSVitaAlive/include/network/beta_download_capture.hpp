#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace psvitaalive::beta_download {

// Fixed trial scope; do not infer eligibility from the filename or from installation success.
inline bool eligible(std::string_view appId, std::string_view titleId, std::string_view linkType,
                     std::string_view extension, bool background, bool extracted) {
    return appId == "dragon-ball-tap-battle" && titleId == "DBTB01178" &&
        (linkType == "Download" || linkType == "download" || linkType == "Downloads") &&
        extension == "vpk" && !background && !extracted;
}

constexpr std::size_t appIdMax = 128;
inline bool validAppId(std::string_view value) {
    if (value.empty() || value.size() > appIdMax) return false;
    for (const char c : value)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    return value.front() != '-' && value.front() != '_';
}
inline bool isCountableDataLink(std::string_view type){
    return type=="Data Files" || type=="Game Files";
}
inline bool isCountablePluginLink(std::string_view type){
    return type=="Plugin" || type=="Plugins" || type=="plugin" || type=="plugins";
}
inline bool eligibleCandidate(std::string_view appId, std::string_view titleId,
                              std::string_view linkType, std::string_view extension,
                              bool background, bool extracted, bool primary) {
    if (!primary || !validAppId(appId) || titleId.size() != 9) return false;
    for (const char c : titleId)
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    if(background)return false;
    if(isCountableDataLink(linkType))return extension=="zip"&&extracted;
    if(isCountablePluginLink(linkType))return extension=="skprx"||extension=="suprx";
    return (linkType == "Download" || linkType == "download" || linkType == "Downloads") &&
        extension == "vpk" && !extracted;
}

struct Completion { std::string appId, eventId; };

inline bool countsFinalization(uint32_t generation, uint64_t finalBytes, uint64_t beforeTransferBytes) {
    // A complete on-disk checkpoint can be accepted and renamed without new network bytes.
    return generation != 0 && finalBytes > beforeTransferBytes;
}

using EventId = std::array<char, 36>;
inline EventId makeUuidV4(std::array<unsigned char, 16> random) {
    random[6] = static_cast<unsigned char>((random[6] & 0x0f) | 0x40);
    random[8] = static_cast<unsigned char>((random[8] & 0x3f) | 0x80);
    constexpr char hex[] = "0123456789abcdef";
    EventId result{};
    std::size_t i = 0;
    for (std::size_t n = 0; n < random.size(); ++n) {
        if (n == 4 || n == 6 || n == 8 || n == 10) result[i++] = '-';
        result[i++] = hex[random[n] >> 4];
        result[i++] = hex[random[n] & 15];
    }
    return result;
}

// In-memory SPSC outbox for this beta only. One installer worker publishes,
// the UI thread peeks/acknowledges. No allocations in the producer, no blocking,
// no dependencies on queue state, and no partial writes visible to a reader.
// Restart intentionally drops unsent beta events rather than recording stale
// events from disk. The event ID stays fixed until ACK within this process.
class Outbox {
public:
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    static constexpr uint32_t capacity = 128; // One protected queue admits up to 100 apps.
#else
    static constexpr uint32_t capacity = 8;
#endif
    void enable(bool enabled) noexcept {
        auto generation = generation_.load(std::memory_order_relaxed);
        if ((generation & 1u) != static_cast<unsigned>(enabled))
            generation_.store(generation + 1u, std::memory_order_release);
        discardStale();
    }

    uint32_t captureGeneration() const noexcept {
        const auto generation = generation_.load(std::memory_order_acquire);
        return generation & 1u ? generation : 0;
    }

    bool publish(uint32_t generation, const EventId& id) noexcept {
        return publish(generation, "dragon-ball-tap-battle", id);
    }

    bool publish(uint32_t generation, std::string_view appId, const EventId& id) noexcept {
        if (!generation || generation != captureGeneration() || !validAppId(appId)) return false;
        const auto tail = tail_.load(std::memory_order_relaxed);
        const auto head = head_.load(std::memory_order_acquire);
        if (tail - head >= capacity) return false;
        Entry& entry = events_[tail % capacity];
        entry.generation = generation;
        entry.id = id;
        entry.appBytes = static_cast<uint8_t>(appId.size());
        for (std::size_t i = 0; i < appId.size(); ++i) entry.app[i] = appId[i];
        tail_.store(tail + 1u, std::memory_order_release);
        return true;
    }

    std::string peek() { return peekCompletion().eventId; }

    Completion peekCompletion() {
        discardStale();
        const auto head = head_.load(std::memory_order_relaxed);
        const auto tail = tail_.load(std::memory_order_acquire);
        if (head == tail || events_[head % capacity].generation != captureGeneration()) return {};
        const auto& entry = events_[head % capacity];
        return {{entry.app.data(), entry.appBytes}, {entry.id.data(), entry.id.size()}};
    }

    bool acknowledge(std::string_view id) noexcept {
        discardStale();
        const auto head = head_.load(std::memory_order_relaxed);
        const auto tail = tail_.load(std::memory_order_acquire);
        if (head == tail) return false;
        const auto& entry = events_[head % capacity];
        if (entry.generation != captureGeneration() ||
            id != std::string_view(entry.id.data(), entry.id.size())) return false;
        head_.store(head + 1u, std::memory_order_release);
        return true;
    }

private:
    struct Entry {
        uint32_t generation = 0;
        EventId id{};
        uint8_t appBytes = 0;
        std::array<char, appIdMax> app{};
    };
    std::atomic<uint32_t> generation_{0}, head_{0}, tail_{0};
    std::array<Entry, capacity> events_{};

    void discardStale() noexcept {
        auto head = head_.load(std::memory_order_relaxed);
        const auto tail = tail_.load(std::memory_order_acquire);
        const auto generation = captureGeneration();
        while (head != tail && events_[head % capacity].generation != generation) ++head;
        head_.store(head, std::memory_order_release);
    }
};

} // namespace psvitaalive::beta_download
