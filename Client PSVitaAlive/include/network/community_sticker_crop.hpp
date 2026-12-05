#pragma once
#include <algorithm>
#include <cstddef>

namespace psvitaalive::community_stickers {
struct ThumbCrop { unsigned x=0,y=0,side=0; };

// Grid only: find the opaque content rectangle, then center-crop a square.
// Comments and drafts keep the untouched texture, including all its artwork.
inline ThumbCrop centerCrop(const unsigned char* rgba,unsigned w,unsigned h){
    unsigned left=w,right=0,top=h,bottom=0;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
        if(rgba[(static_cast<std::size_t>(y)*w+x)*4+3]){
            left=std::min(left,x);top=std::min(top,y);
            right=std::max(right,x+1);bottom=std::max(bottom,y+1);
        }
    if(right<=left||bottom<=top){left=top=0;right=w;bottom=h;}
    const unsigned side=std::min(right-left,bottom-top);
    return {left+(right-left-side)/2,top+(bottom-top-side)/2,side};
}
}
