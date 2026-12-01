#include "ui/detail_expanded_layout.hpp"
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
    const auto action=DetailExpandedLayout::action(240,88,720);
    assert(action.w==210&&action.h==42&&action.y+action.h<88+103);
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
    return 0;
}
