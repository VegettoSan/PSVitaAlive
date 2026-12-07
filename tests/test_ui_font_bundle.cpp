#include "ui/ui_font_bundle.hpp"

#include <cassert>

int main() {
    using namespace psvitaalive;
    using namespace psvitaalive::ui;

    AppSettingsData settings;
    auto unexpectedIo = [](const std::string&) { assert(false); return false; };
    normalizeRetiredFontSelection(settings, unexpectedIo);
    settings.uiFontFile = "Coolvetica Rg.otf";
    normalizeRetiredFontSelection(settings, unexpectedIo);
    assert(settings.uiFontFile == "Coolvetica Rg.otf");
    assert(!isRetiredBundledFont("path/MinSans-Regular.ttf"));
    assert(!isRetiredBundledFont("MinSans-Bold.ttf"));

    settings.uiFontStyle = UiFontStyle::Sans;
    settings.uiFontFile = "MinSans-Regular.ttf";
    settings.uiFontScalePct = 120;
    normalizeRetiredFontSelection(settings, [](const std::string& file) {
        assert(file == "MinSans-Regular.ttf");
        return true; // An explicit user copy remains selectable.
    });
    assert(settings.uiFontFile == "MinSans-Regular.ttf");
    assert(settings.uiFontStyle == UiFontStyle::Sans);

    settings.uiFontFile = "MINSANS-REGULAR.TTF";
    normalizeRetiredFontSelection(settings, [](const std::string&) { return false; });
    assert(settings.uiFontFile.empty());
    assert(settings.uiFontStyle == UiFontStyle::Default);
    assert(settings.uiFontScalePct == 120);
}
