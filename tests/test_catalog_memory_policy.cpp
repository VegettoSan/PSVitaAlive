#include "catalog/catalog_memory_policy.hpp"
#include <cassert>
#include <string>
#include <vector>

int main() {
    using namespace psvitaalive::catalog_memory;
    // Tab navigation is free while only checking validators, but locked
    // throughout the actual refresh and final publication handoff.
    assert(!catalogSwitchBlocked(false, false, true, false));
    assert(catalogSwitchBlocked(true, false, true, false));
    assert(catalogSwitchBlocked(true, false, false, false));
    assert(catalogSwitchBlocked(false, true, true, false));
    assert(catalogSwitchBlocked(false, true, false, true));
    assert(!catalogSwitchBlocked(false, true, false, false));

    std::vector<std::string> visible{"Homebrew"};
    std::vector<std::string> slot;
    auto* firstStorage = visible.data();
    assert(retireForSelection(visible, slot));
    assert(visible.empty() && visible.capacity() == 0);
    assert(slot.data() == firstStorage && slot[0] == "Homebrew");
    std::vector<std::string> other{"Vita"};
    assert(!retireForSelection(other, slot));
    assert(other[0] == "Vita" && slot[0] == "Homebrew");
    // Worker takes ownership outside the renderer, then frees before decode.
    std::vector<std::string> retired;
    retired.swap(slot);
    assert(retired.data() == firstStorage && slot.capacity() == 0);
    std::vector<std::string>().swap(retired);
    assert(retired.capacity() == 0);
    assert(retireForSelection(other, slot));
    assert(other.capacity() == 0 && slot[0] == "Vita");

    std::vector<std::string> replaced{"a","b","c","d"};
    int budget = 2;
    assert(drainRetiredItems(replaced, 4, [&] { return budget-- > 0; }) == 2);
    assert(replaced.size() == 2 && replaced.back() == "b");
    assert(drainRetiredItems(replaced, 1, [] { return true; }) == 1);
    assert(drainRetiredItems(replaced, 4, [] { return true; }) == 1);
    assert(replaced.capacity() == 0);
}
