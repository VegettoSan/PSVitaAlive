#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace psvitaalive::ui::community_cards {
constexpr int tabY=18, tabHeight=40, tabWidth=246, commentsX=280, ratingsX=536;
inline int hitTab(int x,int y){
    if(y<tabY||y>=tabY+tabHeight)return -1;
    if(x>=commentsX&&x<commentsX+tabWidth)return 0;
    if(x>=ratingsX&&x<ratingsX+tabWidth)return 1;
    return -1;
}
constexpr int top=141;
constexpr int bottom=431;
constexpr int viewport=bottom-top;
constexpr int replyContext=56;
inline int viewTop(bool replies){return top+(replies?replyContext:0);}
inline int viewHeight(bool replies){return bottom-viewTop(replies);}
constexpr int gap=7;
constexpr int step=48;
constexpr float authorScale=1.07f;
constexpr float bodyScale=.99f;
inline int linePitch(int percentage) {
    return std::max(21,25*percentage/100);
}
inline int cardHeight(int nameLines,int bodyLines,int pitch) {
    return 18+(std::max(1,nameLines)+std::max(1,bodyLines))*pitch;
}
inline unsigned pageCount(uint32_t total,unsigned pageSize){
    return pageSize?std::max(1u,total/pageSize+unsigned(total%pageSize!=0)):1u;
}
// Frame-rate independent-ish approach with bounded delta, constant settle
// time and exact snap at the endpoint. Only used for button navigation.
inline float animate(float value,int target,uint64_t frameUs){
    const float dt=static_cast<float>(std::min<uint64_t>(frameUs,50000))*0.000001f;
    const float gap=static_cast<float>(target)-value;
    if(gap>-0.5f&&gap<0.5f)return static_cast<float>(target);
    return value+gap*(dt/(dt+0.045f));
}
inline int limit(int value,int content,int visible=viewport) {
    return std::clamp(value,0,std::max(0,content-visible));
}
inline int reveal(int scroll,int start,int height,int content,int visible=viewport) {
    if(start<scroll||height>visible)return limit(start,content,visible);
    if(start+height>scroll+visible)return limit(start+height-visible,content,visible);
    return limit(scroll,content,visible);
}
inline size_t nextGlyph(const std::string& text,size_t at,size_t end){
    ++at;
    while(at<end&&(static_cast<unsigned char>(text[at])&0xc0)==0x80)++at;
    return at;
}
// Preserve paragraph breaks (even blank lines), and break long words at a
// UTF-8 character boundary if no space fits. Called only when the page changes.
template<class Measure>
std::vector<std::string> wrap(const std::string& text,int width,Measure measure){
    std::vector<std::string> lines;
    size_t paragraph=0;
    while(paragraph<=text.size()){
        const auto cut=text.find('\n',paragraph);
        const size_t end=cut==std::string::npos?text.size():cut;
        size_t start=paragraph;
        if(start==end)lines.emplace_back();
        while(start<end){
            size_t fit=start,space=std::string::npos;
            for(size_t at=start;at<end;){
                const size_t next=nextGlyph(text,at,end);
                if(fit>start&&measure(text.substr(start,next-start))>width)break;
                if(text[at]==' '||text[at]=='\t')space=at;
                fit=next;at=next;
            }
            const size_t stop=fit<end&&space!=std::string::npos&&space>start?space:fit;
            lines.push_back(text.substr(start,stop-start));
            start=stop;
            while(start<end&&(text[start]==' '||text[start]=='\t'))++start;
        }
        if(cut==std::string::npos)break;
        paragraph=end+1;
    }
    return lines;
}
}
