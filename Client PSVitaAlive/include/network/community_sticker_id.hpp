#pragma once
#include <string_view>
namespace psvitaalive::community_stickers {
inline bool validId(std::string_view id) {
    if(id.empty()||id.size()>48)return false;
    if(!((id.front()>='a'&&id.front()<='z')||(id.front()>='0'&&id.front()<='9')))return false;
    for(char c:id)if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'))return false;
    return true;
}
}
