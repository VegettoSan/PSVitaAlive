#pragma once

#include <string_view>

namespace psvitaalive::sony_psp_ranges {

// Stage only official, cleartext PlayStation CDN packages. Matching the whole
// authority excludes deceptive suffixes, userinfo and arbitrary port overrides.
constexpr bool eligibleUrl(std::string_view url) {
    constexpr std::string_view zeus = "http://zeus.dl.playstation.net/cdn/";
    constexpr std::string_view ares = "http://ares.dl.playstation.net/cdn/";
    const auto prefix = url.substr(0, zeus.size()) == zeus ? zeus :
                        url.substr(0, ares.size()) == ares ? ares : std::string_view{};
    if (prefix.empty()) return false;
    for (const auto c : url)
        if (static_cast<unsigned char>(c) <= 0x20 || c == '\\' || c == '#' || c == 0x7f)
            return false;
    auto path = url.substr(prefix.size());
    path = path.substr(0, path.find('?'));
    return path.size() > 4 && path.substr(path.size() - 4) == ".pkg";
}

constexpr bool retroContentId(std::string_view contentId) {
    if (contentId.size() < 17 || contentId[6] != '-' || contentId[16] != '_') return false;
    const auto family = contentId.substr(7, 3);
    if (family != "NPE" && family != "NPJ" && family != "NPH" && family != "NPU" &&
        family != "UCE" && family != "UCU" && family != "UCA" &&
        family != "ULE" && family != "ULU") return false;
    for (const auto c : contentId.substr(7, 9))
        if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9')) return false;
    return true;
}

constexpr bool strongEtag(std::string_view tag) {
    if (tag.size() <= 2 || tag.front() != '"' || tag.back() != '"') return false;
    for (const auto c : tag.substr(1, tag.size() - 2))
        if (c <= ' ' || c == '"' || c > '~') return false;
    return true;
}

constexpr bool acceptsProbe(std::string_view requested, std::string_view effective,
                            std::string_view etag) {
    return eligibleUrl(requested) && effective == requested && strongEtag(etag);
}

} // namespace psvitaalive::sony_psp_ranges
