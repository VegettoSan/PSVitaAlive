#pragma once
#include "ui/ui_types.hpp"
#include <string>
#include <string_view>

namespace psvitaalive::ui {
inline std::string communityCatalogKey(CatalogType type, std::string_view id){
    const auto alnum=[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');};
    if(id.empty()||!alnum(id.front()))return {};
    for(const auto c:id)if(!alnum(c)&&c!='.'&&c!='-'&&c!='_')return {};
    std::string_view prefix;
    switch(type){
    case CatalogType::Homebrew: break;
    case CatalogType::VitaGames: prefix="psvita.";break;
    case CatalogType::PspGames: prefix="psp.";break;
    case CatalogType::Ps1Games: prefix="ps1.";break;
    default:return {};
    }
    if(id.size()+prefix.size()>128)return {};
    return std::string(prefix)+std::string(id);
}
}
