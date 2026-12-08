#pragma once

#include <cstddef>
#include <string_view>

namespace psvitaalive::ui::psp_setup {

struct Rect {
    int x, y, w, h;
    constexpr bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

enum Choice { LiveArea, Adrenaline, Folder, Iso, Ux0, Uma0, Save, Cancel, Count };
enum class Move { Left, Right, Up, Down };

inline constexpr int width = 944, height = 528, padding = 24, gap = 20;
inline constexpr int headingOffset = -8;
inline constexpr int titleBaseline = 29, firstDescriptionBaseline = 54, descriptionLeading = 22;
inline constexpr int actionBaseline = 31, footerBaseline = 514;
inline constexpr int cardInset = 20;
inline constexpr float titleScale = 1.02f, descriptionScale = .86f;
inline constexpr int maxLayoutFontPercent = 110;
inline constexpr int cardWidth = (width - 2 * padding - gap) / 2;

constexpr bool visible(int choice, bool adrenaline) {
    return choice >= 0 && choice < Count &&
           (adrenaline || choice <= Adrenaline || choice >= Save);
}

constexpr Rect bounds(int choice) {
    constexpr int tops[] = {113, 225, 337, 446};
    constexpr int heights[] = {88, 88, 86, 48};
    return {padding + (choice % 2) * (cardWidth + gap),
            tops[choice / 2], cardWidth, heights[choice / 2]};
}

// Keep the font preference up to the largest size the fixed-height rows can
// safely support; fit long translations horizontally without trimming words.
constexpr float textScale(float scale, int fontPercent) {
    return fontPercent > maxLayoutFontPercent
        ? scale * static_cast<float>(maxLayoutFontPercent) / fontPercent : scale;
}

struct DescriptionLines {
    std::string_view first;
    std::string_view second;
};

template<typename Measure>
DescriptionLines descriptionLines(std::string_view text, int maxWidth, Measure measure) {
    const int fullWidth = measure(text);
    if (fullWidth <= maxWidth) return {text, {}};

    // Pick the split with the smallest widest line. This fits the most text at
    // its normal size, and never cuts a UTF-8 character, word or suffix.
    DescriptionLines best{text, {}};
    int bestWidth = fullWidth;
    for (std::size_t end = 1; end < text.size(); ++end) {
        if (text[end] != ' ' || text[end - 1] == ' ') continue;
        auto start = text.find_first_not_of(' ', end);
        if (start == std::string_view::npos) break;
        auto first = text.substr(0, end);
        auto second = text.substr(start);
        const int firstWidth = measure(first), secondWidth = measure(second);
        const int widest = firstWidth > secondWidth ? firstWidth : secondWidth;
        if (widest < bestWidth) {
            best = {first, second};
            bestWidth = widest;
        }
    }
    return best;
}

constexpr int hit(int px, int py, bool adrenaline) {
    for (int choice = 0; choice < Count; ++choice)
        if (visible(choice, adrenaline) && bounds(choice).contains(px, py))
            return choice;
    return -1;
}

constexpr int move(int choice, Move direction, bool adrenaline) {
    const int col = choice % 2;
    if (direction == Move::Left) return choice - col;
    if (direction == Move::Right) return choice - col + 1;
    if (!adrenaline)
        return direction == Move::Up ? col : Save + col;
    if (direction == Move::Up) return choice >= Folder ? choice - 2 : choice;
    return choice < Save ? choice + 2 : choice;
}

} // namespace psvitaalive::ui::psp_setup
