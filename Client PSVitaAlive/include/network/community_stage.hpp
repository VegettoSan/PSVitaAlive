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
inline bool stageCommentPayload(const std::string& draft,std::string& out) {
    if(draft.empty()||draft.size()>720)return false;
    std::string payload="{\"body\":\"";
    size_t characters=0;
    for(unsigned char c:draft){
        if((c&0xc0)!=0x80&&++characters>180)return false;
        if(c=='"'||c=='\\'){payload+='\\';payload+=static_cast<char>(c);}
        else if(c=='\n')payload+="\\n";
        else if(c=='\t')payload+="\\t";
        else if(c<32||c==127)return false;
        else payload+=static_cast<char>(c);
        if(payload.size()>1022)return false;
    }
    payload+="\"}";
    out=std::move(payload);return true;
}
inline void clearStageCode(std::string& code) {
    volatile char* p=code.data();
    for(size_t i=0;i<code.size();++i)p[i]=0;
    code.clear();
}
}
