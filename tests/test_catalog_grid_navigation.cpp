#include "ui/catalog_grid_navigation.hpp"

#include <cassert>

int main() {
    using psvitaalive::ui::moveCatalogGridVertical;
    // Last row with one card: both missing columns reach it.
    assert(moveCatalogGridVertical(7, 10, 1) == 9);
    assert(moveCatalogGridVertical(8, 10, 1) == 9);
    // Last row with two cards: column three reaches column two.
    assert(moveCatalogGridVertical(8, 11, 1) == 10);
    assert(moveCatalogGridVertical(7, 11, 1) == 10);
    assert(moveCatalogGridVertical(6, 11, 1) == 9);
    assert(moveCatalogGridVertical(8, 12, 1) == 11);
    assert(moveCatalogGridVertical(10, 11, -1) == 7);
    assert(moveCatalogGridVertical(9, 10, -1) == 6);
    assert(moveCatalogGridVertical(9, 11, 1) == 9);
    assert(moveCatalogGridVertical(1, 2, 1) == 1);
    assert(moveCatalogGridVertical(2, 3, -1) == 2);
    assert(moveCatalogGridVertical(0, 0, 1) == 0);
    assert(moveCatalogGridVertical(0, 1, -1) == 0);
    assert(moveCatalogGridVertical(-1, 4, 1) == 3);
    assert(moveCatalogGridVertical(20, 4, 1) == 3);
    assert(moveCatalogGridVertical(4, 10, 0) == 4);

    using psvitaalive::ui::catalogGridScrollLimit;
    using psvitaalive::ui::catalogGridScrollTarget;
    constexpr int viewport = 544 - 52 - 36 - 54;
    constexpr int height = 136, gap = 10, padding = 14;
    constexpr int stride = height + gap;
    assert(catalogGridScrollLimit(0, viewport, height, gap, padding) == 0.f);
    assert(catalogGridScrollTarget(0, 1, 2, viewport, height, gap, padding) == 0.f);
    assert(catalogGridScrollTarget(0, 1, 3, viewport, height, gap, padding) == 0.f);
    // Even three rows need fractional travel: no full-row scroll was possible before.
    const float lastOfThree = catalogGridScrollTarget(0, 2, 3, viewport, height, gap, padding);
    assert(lastOfThree > 0.f && lastOfThree < 1.f);

    // Focus stays entirely above the footer, whether the result has one row,
    // a short last row or hundreds of rows; scrolling never overshoots the end.
    for (int rows = 1; rows < 201; ++rows) {
        for (int focus = 0; focus < rows; ++focus) {
            for (int first = focus >= 2 ? focus - 2 : 0; first <= focus; ++first) {
                const float target = catalogGridScrollTarget(first, focus, rows, viewport, height, gap, padding);
                const float y = padding + (focus - target) * stride;
                assert(y >= padding - .01f);
                assert(y + height <= viewport - padding + .01f);
                const float max = catalogGridScrollLimit(rows, viewport, height, gap, padding);
                assert(target >= 0.f && target <= max);
                if (focus == rows - 1) assert(target == max);
            }
        }
    }

    // All valid starting cards, all final-row shapes and filtered counts.
    for (int count = 1; count <= 200; ++count) {
        for (int focus = 0; focus < count; ++focus) {
            const int down = moveCatalogGridVertical(focus, count, 1);
            const int up = moveCatalogGridVertical(focus, count, -1);
            assert(down >= 0 && down < count);
            assert(up >= 0 && up < count);
            const int lastRow = (count - 1) / 3;
            const int row = focus / 3;
            if (row < lastRow) {
                const int rowLast = (row + 2) * 3 - 1;
                const int availableLast = rowLast < count ? rowLast : count - 1;
                const int sameColumn = focus + 3;
                assert(down == (sameColumn < availableLast ? sameColumn : availableLast));
                assert(down / 3 == row + 1);
            } else {
                assert(down == focus);
            }
            assert(up == (row > 0 ? focus - 3 : focus));
        }
    }
}
