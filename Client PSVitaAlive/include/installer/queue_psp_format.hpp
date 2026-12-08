#pragma once

#include "installer/download_queue.hpp"
#include "ui/ui_types.hpp"
#include <string_view>

namespace psvitaalive::queue {

inline bool isPspDlcLink(std::string_view type) {
    constexpr std::string_view space = " \t\r\n";
    const auto first = type.find_first_not_of(space);
    if (first == std::string_view::npos) return false;
    type = type.substr(first, type.find_last_not_of(space) - first + 1);
    return type.size() == 3 && (type[0] == 'd' || type[0] == 'D') &&
           (type[1] == 'l' || type[1] == 'L') && (type[2] == 'c' || type[2] == 'C');
}

// Display the installed output, not the transport file extension of a PKG.
// This is only metadata for routes already classified by the installer.
inline PspOutput pspStepOutput(ui::CatalogType catalog, const Routing& routing,
                               Component component, std::string_view ext,
                               std::string_view linkType, bool adrenalinePkg) {
    if ((catalog != ui::CatalogType::PspGames && catalog != ui::CatalogType::Ps1Games) ||
        isPspDlcLink(linkType)) return PspOutput::None;
    if (component == Component::SystemPackage && routing.target == PspTarget::LiveArea)
        return PspOutput::LiveArea;
    if (component != Component::PspMedia) return PspOutput::None;
    if (adrenalinePkg) {
        // pkg2zip's PSX path skips ISO conversion even with the global ISO setting.
        return catalog == ui::CatalogType::PspGames && routing.format == PspMediaFormat::Iso
            ? PspOutput::Iso : PspOutput::Eboot;
    }
    if (ext == "pbp") return PspOutput::Eboot;
    if (ext == "iso") return PspOutput::Iso;
    if (ext == "cso") return PspOutput::Cso;
    return PspOutput::None;
}

inline PspOutput pspJobOutput(const Job& job) {
    if (job.nextStep < job.steps.size() &&
        (job.state == State::Running || job.state == State::Waiting))
        return job.steps[job.nextStep].pspOutput;
    PspOutput result = PspOutput::None;
    for (const auto& step : job.steps) {
        if (step.pspOutput == PspOutput::None) continue;
        if (result != PspOutput::None && result != step.pspOutput) return PspOutput::None;
        result = step.pspOutput;
    }
    return result;
}

inline const char* pspOutputSuffix(PspOutput output) {
    switch (output) {
        case PspOutput::Iso: return "— ISO";
        case PspOutput::Eboot: return "— EBOOT";
        case PspOutput::LiveArea: return "— LiveArea";
        case PspOutput::Cso: return "— CSO";
        case PspOutput::None: return "";
    }
    return "";
}

} // namespace psvitaalive::queue
