#pragma once

#include <cstdint>

namespace psvitaalive {
namespace update {

// A known installed data revision can independently advertise a data-only update.
// An absent receipt is not evidence of stale data. A VPK update retains the
// existing Install All policy for an older or missing data revision.
inline bool hasIndependentDataUpdate(bool installed, uint32_t catalogRevision,
                                     bool hasDataLinks, uint32_t installedRevision,
                                     uint32_t pendingRevision=0) {
    const bool explicitPending = pendingRevision > installedRevision &&
                                 catalogRevision >= pendingRevision;
    return installed && hasDataLinks && (installedRevision > 0 || explicitPending) &&
           catalogRevision > installedRevision;
}

inline bool shouldUseInstallAllForUpdate(bool vpkUpdateAvailable,
                                         uint32_t catalogRevision,
                                         bool hasDataLinks,
                                         uint32_t installedRevision) {
    return vpkUpdateAvailable && hasDataLinks &&
           catalogRevision > 0 && installedRevision < catalogRevision;
}

} // namespace update
} // namespace psvitaalive
