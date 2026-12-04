#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace psvitaalive::ui::community_cards {
constexpr int top=190;
constexpr int bottom=433;
constexpr int viewport=bottom-top;
constexpr int replyContext=64;
inline int viewTop(bool replies){return top+(replies?replyContext:0);}
inline int viewHeight(bool replies){return bottom-viewTop(replies);}
constexpr int gap=10;
constexpr int step=48;
constexpr float authorScale=1.26f;
constexpr float bodyScale=1.14f;
inline int linePitch(int percentage) {
    return std::max(25,31*percentage/100);
}
inline int cardHeight(int nameLines,int bodyLines,int pitch) {
    return 26+(std::max(1,nameLines)+std::max(1,bodyLines))*pitch;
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
