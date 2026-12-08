#include <cassert>
#include <initializer_list>
#include <string_view>
#include "ui/psp_setup_layout.hpp"

using namespace psvitaalive::ui::psp_setup;

int main() {
    static_assert(bounds(LiveArea).y + bounds(LiveArea).h < bounds(Folder).y);
    static_assert(bounds(Folder).y + bounds(Folder).h < bounds(Ux0).y);
    static_assert(bounds(Ux0).y + bounds(Ux0).h < bounds(Save).y);
    static_assert(width <= 960 && height <= 544);
    static_assert(bounds(Save).y + bounds(Save).h + 16 <= footerBaseline);
    static_assert(footerBaseline + 12 <= height);
    static_assert(bounds(Cancel).x + bounds(Cancel).w < width);
    static_assert(bounds(Folder).y - (bounds(LiveArea).y + bounds(LiveArea).h) >= 22);
    static_assert(bounds(Ux0).y - (bounds(Folder).y + bounds(Folder).h) >= 22);
    static_assert(titleBaseline + 24 <= firstDescriptionBaseline + 1);
    static_assert(firstDescriptionBaseline + descriptionLeading + 10 <= bounds(Ux0).h);
    static_assert(textScale(1.f, 100) == 1.f);
    static_assert(textScale(1.f, 150) * 1.5f <= 1.101f);
    static_assert(textScale(1.f, 75) == 1.f);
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

    const auto monospace = [](std::string_view text) { return static_cast<int>(text.size()); };
    const auto shortText = descriptionLines("Uses EBOOT.PBP.", 40, monospace);
    assert(shortText.first == "Uses EBOOT.PBP." && shortText.second.empty());
    const auto balanced = descriptionLines("Usa EBOOT.PBP. Algunos juegos de PSP requieren compatibilidad en VSH.",
                                           39, monospace);
    assert(balanced.first == "Usa EBOOT.PBP. Algunos juegos de");
    assert(balanced.second == "PSP requieren compatibilidad en VSH.");
    const auto utf8 = descriptionLines("Дополнительное хранилище (должно быть подключено)", 48, monospace);
    assert(utf8.first == "Дополнительное хранилище");
    assert(utf8.second == "(должно быть подключено)");
    const auto noWhitespace = descriptionLines("NoPspEmuDrm", 3, monospace);
    assert(noWhitespace.first == "NoPspEmuDrm" && noWhitespace.second.empty());
}
