#include "ui/community_comment_layout.hpp"
#include <cassert>

using namespace psvitaalive::ui::community_cards;

int main(){
    struct Item { std::string id; };
    std::array<Item,3> page{{{"a"},{"b"},{"c"}}};
    Entrances<3> cards;
    assert(cards.scale(0,100)==1.f);
    cards.update(page,2,100);
    assert(cards.scale(0,100)==.90f);
    assert(cards.scale(0,50000)>.90f&&cards.scale(0,50000)<1.f);
    cards.update(page,2,90000);
    assert(cards.scale(0,entranceDurationUs+100)==1.f);
    // A post prepends a new card; settled cards do not animate again.
    std::swap(page[0],page[2]);
    cards.update(page,3,400000);
    assert(cards.scale(0,400000)==.90f);
    assert(cards.scale(1,400000)==1.f&&cards.scale(2,400000)==1.f);
    assert(cards.scale(0,700000)==1.f);
    // A different page or opening a thread starts a fresh entrance.
    cards.clear();
    cards.update(page,3,800000);
    assert(cards.scale(2,800000)==.90f);
}
