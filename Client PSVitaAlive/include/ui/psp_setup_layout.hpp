#pragma once

namespace psvitaalive::ui::psp_setup {

struct Rect {
    int x, y, w, h;
    constexpr bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

enum Choice { LiveArea, Adrenaline, Folder, Iso, Ux0, Uma0, Save, Cancel, Count };
enum class Move { Left, Right, Up, Down };

inline constexpr int width = 920, height = 512, padding = 24, gap = 16;
inline constexpr int cardWidth = (width - 2 * padding - gap) / 2;

constexpr bool visible(int choice, bool adrenaline) {
    return choice >= 0 && choice < Count &&
           (adrenaline || choice <= Adrenaline || choice >= Save);
}

constexpr Rect bounds(int choice) {
    constexpr int tops[] = {119, 225, 324, 421};
    constexpr int heights[] = {76, 70, 66, 51};
    return {padding + (choice % 2) * (cardWidth + gap),
            tops[choice / 2], cardWidth, heights[choice / 2]};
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
