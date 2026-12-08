#pragma once
#include <algorithm>
#include <array>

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

// Group headings occupy a non-selectable band, with each section starting
// on a fresh row. Open, render, directional input, and touch use this same geometry.
struct Row {
    int first=0, count=0, top=0;
    const char* heading=nullptr;
};
constexpr int headingHeight=26;
constexpr int maxLayoutRows=32;
struct Layout {
    std::array<Row,maxLayoutRows> row{};
    int rowCount=0, slots=0;
    constexpr void append(const char* heading) {
        if(!rowCount || heading || row[rowCount-1].count==columns){
            const int top=rowCount?row[rowCount-1].top+pitchY:0;
            row[rowCount++]={slots,0,top+(heading?headingHeight:0),heading};
        }
        ++row[rowCount-1].count;
        ++slots;
    }
    constexpr int rowFor(int slot) const {
        if(slot<0 || slot>=slots)return -1;
        for(int n=0;n<rowCount;++n)
            if(slot<row[n].first+row[n].count)return n;
        return -1;
    }
    constexpr int maxOffset() const {
        return rowCount?std::max(0,row[rowCount-1].top+tile-height):0;
    }
    constexpr int anchor(int n) const {
        return row[n].top-(row[n].heading?headingHeight:0);
    }
    constexpr int maxRow() const {
        int n=0;
        while(n+1<rowCount && anchor(n)<maxOffset())++n;
        return n;
    }
    constexpr int clampRow(int scroll) const {
        return std::clamp(scroll,0,maxRow());
    }
    constexpr int offset(int scroll) const {
        return rowCount?std::min(anchor(clampRow(scroll)),maxOffset()):0;
    }
    constexpr int revealSlot(int slot,int scroll) const {
        const int n=rowFor(slot);
        scroll=clampRow(scroll);
        if(n<0)return scroll;
        if(row[n].top<offset(scroll))return clampRow(n);
        while(scroll<maxRow()&&row[n].top+tile>offset(scroll)+height)++scroll;
        return scroll;
    }
    constexpr int moveSlot(int slot,int dx,int dy) const {
        const int n=rowFor(slot);
        if(n<0)return 0;
        const int col=slot-row[n].first;
        if(!dy)return row[n].first+std::clamp(col+dx,0,row[n].count-1);
        const int dest=n+(dy<0?-1:1);
        if(dest<0 || dest>=rowCount)return slot;
        return row[dest].first+std::min(col,row[dest].count-1);
    }
    constexpr int keepVisible(int slot,int scroll) const {
        if(!rowCount)return 0;
        const int y=offset(scroll),bottom=y+height;
        int first=-1,last=-1;
        for(int n=0;n<rowCount;++n){
            if(row[n].top<y || row[n].top+tile>bottom)continue;
            if(first<0)first=row[n].first;
            last=row[n].first+row[n].count-1;
        }
        return first<0?slot:std::clamp(slot,first,last);
    }
    constexpr int hitSlot(int px,int py,int drawnScroll) const {
        if(px<0 || py<0 || px>=width || py>=height || px%pitchX>=tile)return -1;
        const int col=px/pitchX,y=py+drawnScroll;
        for(int n=0;n<rowCount;++n)
            if(y>=row[n].top && y<row[n].top+tile)
                return col<row[n].count?row[n].first+col:-1;
        return -1;
    }
};

template<class Option,class Mode>
constexpr Layout layout(const Option* options,int count,Mode headingMode) {
    Layout l{};
    const char* heading=nullptr;
    for(int i=0;i<count;++i){
        if(options[i].mode==headingMode)heading=options[i].labelKey;
        else{
            l.append(heading);
            heading=nullptr;
        }
    }
    return l;
}
}
