#pragma once
#include <algorithm>
#include <utility>

namespace psvitaalive::ui::sticker_grid {
inline constexpr int columns=5, rows=3, top=80, bottom=482, tile=126, pitch=134;
inline constexpr int left=(960-(columns-1)*pitch-tile)/2;

inline float maxScroll(int count){
    const int rowCount=(count+columns-1)/columns;
    return rowCount>0?static_cast<float>(std::max(0,(rowCount-1)*pitch+tile-(bottom-top))):0.f;
}
inline float reveal(float offset,int index,int count){
    const int y=index/columns*pitch;
    return std::clamp(std::clamp(offset,static_cast<float>(y+tile-(bottom-top)),static_cast<float>(y)),0.f,maxScroll(count));
}
inline std::pair<int,int> visible(float offset,int count){
    const int y=static_cast<int>(std::clamp(offset,0.f,maxScroll(count)));
    const int first=(y/pitch+(y%pitch>=tile?1:0))*columns;
    const int next=((y+bottom-top-1)/pitch+1)*columns;
    return {std::min(first,count),std::min(next,count)};
}
inline int hit(int x,int y,float offset,int count){
    x-=left;
    if(x<0||x>=(columns-1)*pitch+tile||y<top||y>=bottom||x%pitch>=tile)return -1;
    y+=static_cast<int>(std::clamp(offset,0.f,maxScroll(count)))-top;
    if(y%pitch>=tile)return -1;
    const int i=y/pitch*columns+x/pitch;
    return i<count?i:-1;
}
inline int move(int index,int dx,int dy,int count){
    if(count<=0)return 0;
    index=std::clamp(index,0,count-1);
    const int row=index/columns, col=index%columns;
    if(dy!=0){
        const int dest=std::clamp(row+dy,0,(count-1)/columns);
        if(dest==row)return index;
        return std::min(count-1,dest*columns+col);
    }
    const int end=std::min(columns-1,count-1-row*columns);
    return row*columns+std::clamp(col+dx,0,end);
}
}
