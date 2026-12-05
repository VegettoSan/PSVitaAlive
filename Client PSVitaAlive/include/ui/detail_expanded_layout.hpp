#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
namespace psvitaalive::ui {
struct DetailGalleryRect {
    int x=0,y=0,w=0,h=0;
    bool contains(int px,int py)const{return w>0&&h>0&&px>=x&&px<x+w&&py>=y&&py<y+h;}
    bool intersects(int top,int bottom)const{return w>0&&h>0&&y<bottom&&y+h>top;}
};
struct DetailExpandedLayout {
    static constexpr int catalogWidth=240,detailWidth=720,compactRow=64,header=152;
    static constexpr int bodyLine=29,section=36,meta=34,gap=20,previewHeight=216,galleryBlock=250;
    static constexpr int actionWidth=210,actionHeight=42,actionY=104,actionRight=14;
    static constexpr DetailGalleryRect modal{70,24,820,496},modalImage{108,60,744,418};
    static DetailGalleryRect preview(int x,int w,int y){
        const int width=std::max(0,std::min(384,w-100));
        return {x+(w-width)/2,y,width,previewHeight};
    }
    // A signed slot of -1/+1 is a card behind the front card (slot 0).
    // Interpolating the slot gives position and scale without extra textures.
    static constexpr int gallerySideReach=152;
    static DetailGalleryRect galleryCard(DetailGalleryRect r,float slot){
        slot=std::max(-1.f,std::min(1.f,slot));
        const float distance=slot<0.f?-slot:slot;
        const float scale=1.f-.16f*distance;
        const int w=static_cast<int>(r.w*scale+.5f),h=static_cast<int>(r.h*scale+.5f);
        const int shift=static_cast<int>(slot*132.f);
        return {r.x+(r.w-w)/2+shift,r.y+(r.h-h)/2,w,h};
    }
    static DetailGalleryRect galleryTouch(DetailGalleryRect r,int count){
        if(count>1){r.x-=gallerySideReach;r.w+=2*gallerySideReach;}
        return r;
    }
    static DetailGalleryRect action(int x,int y,int w){return {x+std::min(178,std::max(12,w-actionWidth-12)),y+actionY,actionWidth,actionHeight};}
    static DetailGalleryRect downloads(int x,int y,int w){return {x+w-321,y+12,150,64};}
    static DetailGalleryRect ratings(int x,int y,int w){return {x+w-164,y+12,152,64};}
    static DetailGalleryRect comments(int x,int y,int w){return {x+w-321,y+83,309,51};}
    static int detailWidthAt(float p){return static_cast<int>(detailWidth*std::max(0.f,std::min(1.f,p)));}
};
// Confirmation rectangles are shared by drawing and touch; other wizard phases retain their layout.
struct DetailConfirmationLayout {
    static constexpr DetailGalleryRect request{70,66,820,412};
    static constexpr DetailGalleryRect install{40,24,880,496};
    static constexpr DetailGalleryRect requestCancel{174,400,288,54},requestSend{498,400,288,54};
    static constexpr DetailGalleryRect installContinue{68,444,280,56},installCancel{612,444,280,56};
};
struct DetailGalleryState {
    enum class Viewer{Closed,Opening,Open,Closing};
    static constexpr uint64_t slideDuration=230000,openingDuration=280000,closingDuration=250000;
    int index=0,previous=-1,direction=1;
    bool focused=false;
    uint64_t slideStart=0,viewerStart=0;
    Viewer viewer=Viewer::Closed;
    DetailGalleryRect origin{};
    void reset(){*this=DetailGalleryState{};}
    bool modalActive()const{return viewer!=Viewer::Closed;}
    bool sliding(uint64_t now)const{return previous>=0&&now-slideStart<slideDuration;}
    void tick(uint64_t now){
        if(previous>=0&&!sliding(now))previous=-1;
        if(viewer==Viewer::Opening&&now-viewerStart>=openingDuration)viewer=Viewer::Open;
        if(viewer==Viewer::Closing&&now-viewerStart>=closingDuration)viewer=Viewer::Closed;
    }
    void normalize(int count){
        if(count<=0){reset();return;}
        if(index<0||index>=count){index=0;previous=-1;}
        if(previous>=count)previous=-1;
    }
    bool select(int target,int count,uint64_t now){
        normalize(count);
        if(count<=0||target<0||target>=count||target==index||sliding(now)||
           viewer==Viewer::Opening||viewer==Viewer::Closing)return false;
        // Only adjacent inline changes need the stacked transition. A dot jump
        // and the enlarged viewer switch directly, without borrowing extra cards.
        previous=viewer==Viewer::Closed&&(target==index+1||target==index-1)?index:-1;
        direction=target>index?1:-1;index=target;slideStart=now;return true;
    }
    void open(DetailGalleryRect rect,uint64_t now){
        if(modalActive()||rect.w<=0||rect.h<=0)return;
        origin=rect;previous=-1;viewer=Viewer::Opening;viewerStart=now;
    }
    void close(uint64_t now){
        if(viewer!=Viewer::Open)return;
        previous=-1;viewer=Viewer::Closing;viewerStart=now;
    }
    std::array<int,3> resident(int count,bool protectedQueue,uint64_t now)const{
        std::array<int,3> result{{-1,-1,-1}};
        if(count<=0||index<0||index>=count)return result;
        int used=0;const int cap=protectedQueue?2:3;
        auto add=[&](int i){if(i<0||i>=count||used>=cap)return;
            for(int k=0;k<used;++k)if(result[k]==i)return;
            result[used++]=i;};
        add(index);if(sliding(now))add(previous);
        add(index+direction);add(index-direction);return result;
    }
};
} // namespace psvitaalive::ui
