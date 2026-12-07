#pragma once
#include <algorithm>

namespace psvitaalive::ui::filter_grid {
constexpr int columns=4, visibleRows=3, tile=124, gapX=22, gapY=10;
constexpr int pitchX=tile+gapX, pitchY=tile+gapY;
constexpr int width=columns*pitchX-gapX, height=visibleRows*pitchY-gapY;
constexpr int rows(int count){return (count+columns-1)/columns;}
constexpr int maxScrollRow(int count){return std::max(0,rows(count)-visibleRows);}
constexpr int clampScroll(int scroll,int count){return std::clamp(scroll,0,maxScrollRow(count));}
constexpr int reveal(int slot,int scroll,int count){
    if(slot<0||slot>=count)return clampScroll(scroll,count);
    const int row=slot/columns;
    return clampScroll(row<scroll?row:row>=scroll+visibleRows?row-visibleRows+1:scroll,count);
}
constexpr int move(int slot,int dx,int dy,int count){
    if(slot<0||slot>=count)return 0;
    const int row=slot/columns,col=slot%columns;
    if(dy){
        const int target=row+(dy<0?-1:1);
        if(target<0||target>=rows(count))return slot;
        return std::min(target*columns+col,count-1);
    }
    const int next=col+dx;
    return next>=0&&next<columns&&row*columns+next<count?row*columns+next:slot;
}
constexpr int hit(int px,int py,int drawnScroll,int count){
    if(px<0||py<0||px>=width||py>=height)return -1;
    const int y=py+drawnScroll;
    if(px%pitchX>=tile||y%pitchY>=tile)return -1;
    const int slot=(y/pitchY)*columns+px/pitchX;
    return slot<count?slot:-1;
}
}
