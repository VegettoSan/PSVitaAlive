#pragma once

namespace psvitaalive::ui {

// Keep the current column when possible; otherwise use the last available
// card of the next row. Never move horizontally within the final row.
inline constexpr int moveCatalogGridVertical(int focus, int count, int direction) {
    if (count <= 0) return 0;
    if (focus < 0) focus = 0;
    if (focus >= count) focus = count - 1;
    constexpr int columns = 3;
    if (direction < 0)
        return focus >= columns ? focus - columns : focus;
    if (direction > 0 && focus / columns < (count - 1) / columns) {
        const int remaining = count - 1 - focus;
        return remaining >= columns ? focus + columns : count - 1;
    }
    return focus;
}

// Animated scroll stays in row units, but the last visible card can need
// part of a row of extra travel to clear the footer and its fade.
inline constexpr float catalogGridScrollLimit(int rows, int viewport, int cardHeight, int gap, int padding) {
    const int stride = cardHeight + gap;
    if (rows <= 0 || stride <= 0) return 0.f;
    const int overflow = (rows - 1) * stride + cardHeight + 2 * padding - viewport;
    return overflow > 0 ? static_cast<float>(overflow) / stride : 0.f;
}

inline constexpr float catalogGridScrollTarget(int firstRow, int focusedRow, int rows,
                                               int viewport, int cardHeight, int gap, int padding) {
    if (rows <= 0) return 0.f;
    const float limit = catalogGridScrollLimit(rows, viewport, cardHeight, gap, padding);
    const float toRevealFocus = catalogGridScrollLimit(focusedRow + 1, viewport, cardHeight, gap, padding);
    const float target = toRevealFocus > firstRow ? toRevealFocus : static_cast<float>(firstRow);
    return target < limit ? target : limit;
}

} // namespace psvitaalive::ui
