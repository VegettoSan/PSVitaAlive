#pragma once

#include <cstdint>

namespace psvitaalive::ui::panelReveal {

inline constexpr std::uint64_t durationUs = 200000;

constexpr bool active(std::uint64_t elapsedUs) {
    return elapsedUs < durationUs;
}

constexpr unsigned opacity(std::uint64_t elapsedUs) {
    if (!active(elapsedUs)) return 0;
    // Round up on the last frames so rendering and input settle together.
    return static_cast<unsigned>((255 * (durationUs - elapsedUs) + durationUs - 1) / durationUs);
}

} // namespace psvitaalive::ui::panelReveal
