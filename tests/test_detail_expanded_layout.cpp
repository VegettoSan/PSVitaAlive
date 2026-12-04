#include "ui/detail_expanded_layout.hpp"
#include "ui/queue_image_policy.hpp"
#include <cassert>
using namespace psvitaalive::ui;
int main(){
    static_assert(DetailExpandedLayout::detailWidth+DetailExpandedLayout::catalogWidth==960);
    assert(DetailExpandedLayout::detailWidthAt(0.f)==0);
    assert(DetailExpandedLayout::detailWidthAt(1.f)==720);
    const auto r=DetailExpandedLayout::preview(240,720,220);
    assert(r.x==408&&r.w==384&&r.h==216);
    assert(r.intersects(222,480)&&!r.intersects(436,480));
    assert(r.contains(408,220)&&!r.contains(792,220));
    const auto left=DetailExpandedLayout::galleryCard(r,-1.f);
    const auto right=DetailExpandedLayout::galleryCard(r,1.f);
    const auto front=DetailExpandedLayout::galleryCard(r,0.f);
    const auto mid=DetailExpandedLayout::galleryCard(r,.5f);
    assert(front.x==r.x&&front.y==r.y&&front.w==r.w&&front.h==r.h);
    assert(left.x<r.x&&left.x+left.w>r.x&&left.x>=242);
    assert(right.x<r.x+r.w&&right.x+right.w>r.x+r.w&&right.x+right.w<=942);
    assert(left.w==right.w&&left.h==right.h&&left.h<r.h);
    assert(mid.w>right.w&&mid.w<r.w);
    assert(DetailExpandedLayout::galleryTouch(r,1).w==r.w);
    assert(DetailExpandedLayout::galleryTouch(r,5).contains(left.x,left.y));
    assert(DetailExpandedLayout::galleryTouch(r,5).contains(right.x+right.w-1,right.y));
    const auto action=DetailExpandedLayout::action(240,88,720);
    assert(DetailExpandedLayout::header==152);
    assert(action.x==418&&action.y==192&&action.w==210&&action.h==42&&action.y+action.h<=88+152);
    const auto downloads=DetailExpandedLayout::downloads(240,88,720);
    const auto ratings=DetailExpandedLayout::ratings(240,88,720);
    const auto comments=DetailExpandedLayout::comments(240,88,720);
    assert(action.x+action.w<downloads.x);
    assert(downloads.x+downloads.w<ratings.x);
    assert(downloads.y+downloads.h<comments.y);
    assert(comments.x+comments.w<=960&&comments.y+comments.h<=240);
    assert(ratings.contains(ratings.x,ratings.y)&&!comments.contains(ratings.x,ratings.y));
    for(const auto pair: {std::array<DetailGalleryRect,3>{DetailConfirmationLayout::request,DetailConfirmationLayout::requestCancel,DetailConfirmationLayout::requestSend},
                          std::array<DetailGalleryRect,3>{DetailConfirmationLayout::install,DetailConfirmationLayout::installContinue,DetailConfirmationLayout::installCancel}}){
        assert(pair[0].contains(pair[1].x,pair[1].y));
        assert(pair[0].contains(pair[2].x+pair[2].w-1,pair[2].y+pair[2].h-1));
        assert(pair[1].x+pair[1].w<pair[2].x);
    }
    DetailGalleryState s;
    assert(s.resident(0,false,1)[0]==-1);
    assert(!s.select(1,1,1));
    assert(s.select(1,5,100));
    assert(!s.select(2,5,101));
    auto k=s.resident(5,true,101);
    assert(k[0]==1&&k[1]==0&&k[2]==-1);
    s.tick(300000);
    assert(s.previous==-1);
    k=s.resident(5,false,300000);assert(k[0]==1&&k[1]==2&&k[2]==0);
    s.open(r,400000);assert(s.modalActive());
    assert(!s.select(2,5,410000));
    s.tick(700000);assert(s.viewer==DetailGalleryState::Viewer::Open);
    assert(s.select(2,5,710000));
    s.close(800000);s.tick(1100000);
    assert(!s.modalActive()&&s.index==2);
    s.reset();assert(s.index==0&&!s.focused);
    assert(!s.select(-1,1,1)&&!s.select(1,1,1));
    assert(s.resident(1,false,1)[1]==-1);
    assert(s.select(1,2,100));
    assert(s.resident(2,false,101)[2]==-1);
    s.tick(300000);assert(!s.select(2,2,300001));
    assert(s.select(0,2,300002)&&s.direction==-1);
    s.tick(600000);assert(s.select(4,5,600001)&&!s.sliding(600001));
    assert(s.resident(5,false,600002)[1]==3);
    s.open(r,700000);s.tick(1000000);
    assert(s.select(3,5,1000001)&&!s.sliding(1000001));
    s.close(1100000);s.tick(1400000);assert(s.index==3&&!s.modalActive());
    assert(queueScreenshotTransferAllowed(true,true,false,false,false));
    for(int mask=0;mask<32;++mask){
        const bool downloading=mask&1,stage=mask&2,recovery=mask&4,pausing=mask&8,keyboard=mask&16;
        assert(queueScreenshotTransferAllowed(downloading,stage,recovery,pausing,keyboard)==(mask==3));
    }
    assert(queueImagePathAllowed("/cache/app_x.png",true,false));
    assert(!queueImagePathAllowed("/cache/shot_x.png",true,false));
    assert(queueImagePathAllowed("/cache/shot_x.png",true,true));
    assert(!queueImagePathAllowed("/cache/other_x.png",true,true));
    assert(queueImagePathAllowed("/cache/shot_x.png",false,false));
    return 0;
}
