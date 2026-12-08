#pragma once
#include <cstddef>
#include <vector>
#include <utility>

namespace psvitaalive { namespace catalog_memory {
// An accepted tab switch transfers one obsolete owner to the worker for
// destruction outside the state mutex, before it decodes the next catalog.
template<class T>
bool retireForSelection(std::vector<T>& outgoing, std::vector<T>& slot) {
    if (slot.capacity() != 0) return false;
    slot.swap(outgoing);
    return true;
}

// Let the UI discard heavy, obsolete item strings in small slices. Check a
// wall-clock budget before each item, with a fixed cap even on fast storage.
template<class T, class CanContinue>
std::size_t drainRetiredItems(std::vector<T>& items, std::size_t limit,
                              CanContinue canContinue) {
    std::size_t removed = 0;
    while (!items.empty() && removed < limit && canContinue()) {
        items.pop_back();
        ++removed;
    }
    if (items.empty() && items.capacity() != 0) std::vector<T>().swap(items);
    return removed;
}

// Keep the tab locked through transfer, parsing and final UI handoff.
inline bool catalogSwitchBlocked(bool transferringOrApplying, bool updated,
                                 bool workerActive, bool readyPending) {
    return transferringOrApplying || (updated && (workerActive || readyPending));
}

}} // namespace psvitaalive::catalog_memory
