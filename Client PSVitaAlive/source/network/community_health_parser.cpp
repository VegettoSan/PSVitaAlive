#include "network/community_http_client.hpp"
#include <map>
#include <cctype>
namespace psvitaalive {
bool validCommunityHealth(const std::string& s) {
    if(s.size()>4096) return false;
    size_t i=0;
    auto ws=[&](){while(i<s.size() && (s[i]==' '||s[i]=='\t'||s[i]=='\n'||s[i]=='\r')) ++i;};
    auto take=[&](char c){ws();if(i>=s.size()||s[i]!=c)return false;++i;return true;};
    // Health v1 contains only unescaped ASCII string values. Fail closed on a changed contract.
    auto str=[&](std::string& out){
        if(!take('"'))return false;
        while(i<s.size()&&s[i]!='"'){
            unsigned char c=s[i++];if(c<32||c>=127||c=='\\')return false;
            out+=static_cast<char>(c);
        }
        if(i==s.size())return false;
        ++i;return true;
    };
    if(!take('{'))return false;
    std::map<std::string,std::string> fields;
    for(int n=0;n<8;n++){
        std::string k,v;
        if(!str(k)||!take(':')||!str(v)||!fields.emplace(k,v).second)return false;
        if(take('}')){
            ws();
            if(i!=s.size()||fields.size()!=5)return false;
            const auto ver=fields["version"];
            return fields["service"]=="PSVitaAlive Community API"&&
                fields["environment"]=="development"&&fields["status"]=="online"&&
                fields["database"]=="connected"&&!ver.empty()&&ver.size()<=32&&
                ver.find_first_not_of("0123456789.")==std::string::npos;
        }
        if(!take(','))return false;
    }
    return false;
}
}
