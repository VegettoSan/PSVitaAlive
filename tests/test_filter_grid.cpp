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
}
