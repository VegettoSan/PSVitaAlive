#pragma once
#include <cstddef>
#include <vector>
#include <utility>

namespace psvitaalive { namespace catalog_memory {
// No borrowed item pointers may survive eviction. The caller owns the mutex
// and UI/queue payloads are separate value-owned vectors.
template<class T, std::size_t N>
std::size_t releaseEntry(std::vector<T> (&items)[N], bool (&valid)[N], std::size_t index) {
    if (index >= N) return 0;
    const std::size_t count = items[index].size();
    std::vector<T>().swap(items[index]); // release strings and vector capacity
    valid[index] = false;
    return count;
}
template<class T, std::size_t N>
std::size_t releaseExcept(std::vector<T> (&items)[N], bool (&valid)[N], std::size_t keep) {
    std::size_t released = 0;
    for (std::size_t i = 0; i < N; ++i)
        if (i != keep) released += releaseEntry(items, valid, i);
    return released;
}

// Transfer a redundant snapshot while holding the state mutex, without doing
// thousands of string frees under that mutex. The caller owns the retired
// vector and destroys it after unlocking.
template<class T, std::size_t N>
std::size_t detachEntry(std::vector<T> (&items)[N], bool (&valid)[N],
                        std::size_t index, std::vector<T>& retired) {
    if (index >= N || !retired.empty() || retired.capacity() != 0) return 0;
    const auto count = items[index].size();
    retired.swap(items[index]);
    valid[index] = false;
    return count;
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

template<class T, std::size_t N>
std::size_t retainForSelection(std::vector<T> (&items)[N], bool (&valid)[N],
                               std::size_t next, std::size_t previous,
                               std::vector<T>* outgoing, bool updating) {
    std::size_t released = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (i != next && (updating || i != previous))
            released += releaseEntry(items, valid, i);
    }
    // During normal browsing, move the outgoing visible payload back into
    // the cache. This also retains a freshly updated catalog on the next
    // user-driven switch without allocating a duplicate after the update.
    if (outgoing) {
        if (!updating && previous < N && previous != next && !outgoing->empty()) {
            items[previous] = std::move(*outgoing);
            valid[previous] = true;
        }
        std::vector<T>().swap(*outgoing);
    }
    return released;
}
}} // namespace psvitaalive::catalog_memory
