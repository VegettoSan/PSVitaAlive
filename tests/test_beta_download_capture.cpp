#include "network/beta_download_capture.hpp"

#include <cassert>
#include <thread>

using namespace psvitaalive::beta_download;

int main() {
    constexpr std::string_view app = "dragon-ball-tap-battle", tid = "DBTB01178";
    assert(eligible(app, tid, "Download", "vpk", false, false));
    assert(!eligible("another-game", tid, "Download", "vpk", false, false));
    assert(!eligible(app, "WRONG0001", "Download", "vpk", false, false));
    assert(!eligible(app, tid, "Mirror", "vpk", false, false));
    assert(!eligible(app, tid, "Game Files", "zip", false, true));
    assert(!eligible(app, tid, "Download", "vpk", true, false));
    assert(!eligible(app, tid, "Download", "vpk", false, true));
    assert(eligibleCandidate("cspot_vita", "VITASHELL", "Download", "vpk", false, false, true));
    assert(!eligibleCandidate("unknown", "short", "Download", "vpk", false, false, true));
    assert(!eligibleCandidate("../unsafe", "VITASHELL", "Download", "vpk", false, false, true));
    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Download", "vpk", false, false, false));
    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Game Files", "zip", false, false, true));
    assert(eligibleCandidate("valid-slug", "VITASHELL", "Game Files", "zip", false, true, true));
    assert(eligibleCandidate("valid-slug", "VITASHELL", "Data Files", "zip", false, true, true));
    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Plugin", "zip", false, true, true));
    assert(eligibleCandidate("valid-slug", "VITASHELL", "Plugin", "skprx", false, true, true));
    assert(eligibleCandidate("valid-slug", "VITASHELL", "Plugins", "suprx", false, true, true));
    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Plugins", "suprx", false, true, false));
    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Game Files", "zip", true, true, true));

    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Download", "vpk", true, false, true));
    assert(!eligibleCandidate("valid-slug", "VITASHELL", "Download", "vpk", false, true, true));
    assert(countsFinalization(1, 200, 0));
    assert(countsFinalization(1, 200, 100));
    assert(!countsFinalization(1, 200, 200));
    assert(!countsFinalization(0, 200, 0));
    assert(!countsFinalization(1, 0, 0));

    Outbox queue;
    std::array<unsigned char, 16> random{};
    const auto a = makeUuidV4(random);
    constexpr std::string_view first = "00000000-0000-4000-8000-000000000000";
    assert(std::string_view(a.data(), a.size()) == first);
    assert(!queue.publish(0, a));
    queue.enable(true);
    const auto generation = queue.captureGeneration();
    assert(generation != 0);
    for (uint32_t i = 0; i < Outbox::capacity; ++i) {
        random[0] = static_cast<unsigned char>(i);
        assert(queue.publish(generation, makeUuidV4(random)));
    }
    assert(!queue.publish(generation, a));
    assert(queue.peek() == first && queue.peek() == first);
    assert(!queue.acknowledge("wrong event"));
    assert(queue.acknowledge(first));
    assert(queue.peek() != first && !queue.peek().empty());
    queue.enable(false);
    assert(queue.peek().empty());
    queue.enable(true);
    const auto next = queue.captureGeneration();
    assert(next && next != generation);
    assert(!queue.publish(generation, a));
    assert(queue.peek().empty());
    assert(!queue.publish(next, "../wrong", a));
    assert(queue.publish(next, "vitashell", a));
    const auto tagged = queue.peekCompletion();
    assert(tagged.appId == "vitashell" && tagged.eventId == first);
    assert(queue.peekCompletion().appId == tagged.appId);
    assert(queue.acknowledge(tagged.eventId));

    // Exercise the exact worker -> main publication and acknowledgement path.
    std::thread producer([&] {
        for (unsigned i = 0; i < 4000; ++i) {
            std::array<unsigned char,16> bytes{};
            bytes[0] = static_cast<unsigned char>(i >> 8);
            bytes[1] = static_cast<unsigned char>(i);
            const auto uuid = makeUuidV4(bytes);
            while (!queue.publish(next,uuid)) std::this_thread::yield();
        }
    });
    for (unsigned i = 0; i < 4000; ++i) {
        std::array<unsigned char,16> bytes{};
        bytes[0] = static_cast<unsigned char>(i >> 8);
        bytes[1] = static_cast<unsigned char>(i);
        const auto uuid = makeUuidV4(bytes);
        std::string value;
        do {value = queue.peek();} while (value.empty());
        assert(value == std::string_view(uuid.data(), uuid.size()));
        assert(queue.acknowledge(value));
    }
    producer.join();
    assert(queue.peek().empty());
}
