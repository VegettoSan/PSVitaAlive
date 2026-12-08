#include <cassert>
#include <initializer_list>
#include "ui/psp_setup_layout.hpp"

using namespace psvitaalive::ui::psp_setup;

int main() {
    static_assert(bounds(LiveArea).y + bounds(LiveArea).h < bounds(Folder).y);
    static_assert(bounds(Folder).y + bounds(Folder).h < bounds(Ux0).y);
    static_assert(bounds(Ux0).y + bounds(Ux0).h < bounds(Save).y);
    static_assert(bounds(Save).y + bounds(Save).h < height - 15);
    static_assert(bounds(Cancel).x + bounds(Cancel).w < width);
    for (bool adrenaline : {false, true}) {
        for (int id = LiveArea; id < Count; ++id) {
            const auto r = bounds(id);
            assert(hit(r.x + 3, r.y + 3, adrenaline) == (visible(id, adrenaline) ? id : -1));
            assert(hit(r.x + r.w, r.y + 3, adrenaline) == -1);
            assert(hit(r.x + 3, r.y + r.h, adrenaline) == -1);
            if (visible(id, adrenaline))
                for (auto d : {Move::Left, Move::Right, Move::Up, Move::Down})
                    assert(visible(move(id, d, adrenaline), adrenaline));
        }
    }
    assert(move(LiveArea, Move::Down, false) == Save);
    assert(move(Cancel, Move::Up, false) == Adrenaline);
    assert(move(Adrenaline, Move::Down, true) == Iso);
    assert(move(Iso, Move::Down, true) == Uma0);
    assert(move(Uma0, Move::Down, true) == Cancel);
    assert(move(Uma0, Move::Left, true) == Ux0);
}
