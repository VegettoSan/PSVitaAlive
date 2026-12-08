#include "ui/filter_grid.hpp"
#include <cassert>

using namespace psvitaalive::ui::filter_grid;

int main() {
    static_assert(columns==4&&visibleRows==3);
    static_assert(rows(0)==0&&rows(12)==3&&rows(13)==4);
    static_assert(move(3,1,0,15)==3);
    static_assert(move(4,-1,0,15)==4);
    static_assert(move(11,0,1,15)==14);
    static_assert(move(14,0,1,15)==14);
    static_assert(move(9,0,-1,15)==5);
    static_assert(reveal(12,0,15)==1);
    static_assert(reveal(9,1,15)==1);
    static_assert(reveal(0,1,15)==0);
    static_assert(clampScroll(88,20)==2);

    assert(hit(10,10,0,18)==0);
    assert(hit(pitchX*3+10,pitchY*2+10,0,18)==11);
    assert(hit(tile+1,10,0,18)==-1);
    assert(hit(10,tile+1,0,18)==-1);
    assert(hit(10,10,pitchY+20,18)==4);  // animation position affects touch
    assert(hit(pitchX*2+10,pitchY*2+10,2*pitchY,18)==-1); // unfilled tile
    assert(hit(10,height,0,18)==-1);
    assert(hit(-1,10,0,18)==-1);
    enum class Kind { Heading, Tile };
    struct Item { Kind mode; const char* labelKey; };
    constexpr Item sample[]={
        {Kind::Heading,"QUICK"},{Kind::Tile,"all"},{Kind::Tile,"files"},
        {Kind::Heading,"CATEGORIES"},{Kind::Tile,"a"},{Kind::Tile,"b"},
        {Kind::Tile,"c"},{Kind::Tile,"d"},{Kind::Tile,"e"},
        {Kind::Heading,"INSTALLATION"},{Kind::Tile,"installed"},
        {Kind::Heading,"SORT"},{Kind::Tile,"az"},{Kind::Tile,"za"},
    };
    constexpr auto grouped=layout(sample,14,Kind::Heading);
    static_assert(grouped.rowCount==5&&grouped.slots==10);
    static_assert(grouped.row[0].count==2&&grouped.row[1].first==2);
    static_assert(grouped.moveSlot(1,1,0)==1); // do not wrap into a new section
    static_assert(grouped.moveSlot(1,0,1)==3);
    static_assert(grouped.moveSlot(5,0,1)==6); // clamp to ragged section row
    static_assert(grouped.moveSlot(6,0,-1)==2);
    static_assert(grouped.hitSlot(5,4,0)==-1); // heading is not clickable
    static_assert(grouped.hitSlot(pitchX+5,headingHeight+4,0)==1);
    static_assert(grouped.hitSlot(2*pitchX+5,headingHeight+4,0)==-1);
    static_assert(grouped.hitSlot(5,2,grouped.anchor(1))==-1);
    static_assert(grouped.hitSlot(5,headingHeight+4,grouped.anchor(1))==2);
    static_assert(grouped.revealSlot(6,0)>0);
    static_assert(grouped.row[4].top+tile==grouped.offset(grouped.revealSlot(9,0))+height);
    static_assert(grouped.keepVisible(0,grouped.maxRow())==7);
}
