#include "ui/community_sticker_grid.hpp"
#include <array>
#include <cassert>
#include "network/community_sticker_crop.hpp"
using namespace psvitaalive::ui::sticker_grid;
int main(){
    std::array<unsigned char,8*8*4> pixels{};
    for(unsigned y=2;y<6;++y)for(unsigned x=0;x<8;++x)pixels[(y*8+x)*4+3]=255;
    auto crop=psvitaalive::community_stickers::centerCrop(pixels.data(),8,8);
    assert(crop.x==2&&crop.y==2&&crop.side==4);
    pixels.fill(0);
    for(unsigned y=0;y<8;++y)for(unsigned x=1;x<5;++x)pixels[(y*8+x)*4+3]=255;
    crop=psvitaalive::community_stickers::centerCrop(pixels.data(),8,8);
    assert(crop.x==1&&crop.y==2&&crop.side==4);
    pixels.fill(0);
    crop=psvitaalive::community_stickers::centerCrop(pixels.data(),8,8);
    assert(crop.side==8);

    assert(maxScroll(0)==0&&maxScroll(15)==0&&maxScroll(64)>0);
    auto first=visible(0,64); assert(first.first==0&&first.second==15);
    const float next=reveal(0,15,64);
    assert(next>0&&next<pitch&&visible(next,64).second==20);
    const float end=reveal(0,63,64);
    assert(end==maxScroll(64)&&visible(end,64).second==64);
    assert(hit(left,top,0,64)==0);
    assert(hit(left+tile,top,0,64)==-1);
    assert(hit(left,top+tile,0,64)==-1);
    assert(hit(left+4*pitch,bottom-1,end,64)==-1);
    assert(hit(left+3*pitch,bottom-1,end,64)==63);
    assert(move(4,1,0,64)==4&&move(9,0,1,64)==14);
    assert(move(59,0,1,64)==63&&move(63,0,1,64)==63);
    for(int i=0;i<64;++i){
        const auto range=visible(reveal(0,i,64),64);
        assert(range.first<=i&&i<range.second&&range.second-range.first<=20);
    }
}
