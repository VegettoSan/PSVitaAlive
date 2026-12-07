#pragma once

#include "installer/app_settings.hpp"

#include <string_view>

namespace psvitaalive::ui {

// MinSans was an optional VPK asset. A user-provided copy still takes
// precedence, but an old app0 copy left behind by an update is not bundled UI.
inline constexpr bool isRetiredBundledFont(std::string_view file) {
    constexpr std::string_view retired = "minsans-regular.ttf";
    if (file.size() != retired.size()) return false;
    for (std::size_t i = 0; i < file.size(); ++i) {
        const char c = file[i];
        const char folded = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        if (folded != retired[i]) return false;
    }
    return true;
}

template <typename HasUserFont>
void normalizeRetiredFontSelection(AppSettingsData& settings, HasUserFont hasUserFont) {
    if (isRetiredBundledFont(settings.uiFontFile) && !hasUserFont(settings.uiFontFile)) {
        settings.uiFontFile.clear();
        settings.uiFontStyle = UiFontStyle::Default;
    }
}

} // namespace psvitaalive::ui
