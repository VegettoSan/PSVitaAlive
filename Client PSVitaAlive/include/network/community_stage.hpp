#pragma once
#include <string>
#include <utility>

namespace psvitaalive {
inline bool normalizeStageCode(std::string& code) {
    if(code.size()!=16)return false;
    for(char& c:code){
        if(c>='a'&&c<='z')c=static_cast<char>(c-'a'+'A');
        if(!((c>='A'&&c<='Z')||(c>='2'&&c<='7')))return false;
    }
    return true;
}
inline constexpr size_t betaCommentMaxCharacters=500;
inline bool stageCommentPayload(const std::string& draft,std::string& out,size_t maxCharacters=180) {
    if(draft.find_first_not_of(" \r\n\t")==std::string::npos||draft.size()>maxCharacters*4)return false;
    std::string payload="{\"body\":\"";
    size_t characters=0;
    for(unsigned char c:draft){
        if((c&0xc0)!=0x80&&++characters>maxCharacters)return false;
        if(c=='"'||c=='\\'){payload+='\\';payload+=static_cast<char>(c);}
        else if(c=='\n')payload+="\\n";
        else if(c=='\t')payload+="\\t";
        else if(c<32||c==127)return false;
        else payload+=static_cast<char>(c);
        if(payload.size()>(maxCharacters==180?1022:3000))return false;
    }
    payload+="\"}";
    out=std::move(payload);return true;
}
// Sticker-only comments use an empty wire body, not visible fallback text.
inline bool accountCommentPayload(const std::string& draft,bool hasSticker,std::string& out){
    if(draft.find_first_not_of(" \r\n\t")==std::string::npos){
        if(!hasSticker)return false;
        out="{\"body\":\"\"}";
        return true;
    }
    return stageCommentPayload(draft,out,betaCommentMaxCharacters);
}
inline void clearStageCode(std::string& code) {
    volatile char* p=code.data();
    for(size_t i=0;i<code.size();++i)p[i]=0;
    code.clear();
}
}
