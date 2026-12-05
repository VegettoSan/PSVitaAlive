#pragma once
#include "ui/ui_types.hpp"
#include <string>
#include <string_view>

namespace psvitaalive::ui {
inline bool writeCommunityCatalogKey(CatalogType type,std::string_view id,std::string& key){
    const auto alnum=[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');};
    if(id.empty()||!alnum(id.front()))return false;
    for(const auto c:id)if(!alnum(c)&&c!='.'&&c!='-'&&c!='_')return false;
    std::string_view prefix;
    switch(type){
    case CatalogType::Homebrew: break;
    case CatalogType::VitaGames: prefix="psvita.";break;
    case CatalogType::PspGames: prefix="psp.";break;
    case CatalogType::Ps1Games: prefix="ps1.";break;
    default:return false;
    }
    if(id.size()+prefix.size()>128)return false;
    key.assign(prefix.data()?prefix.data():"",prefix.size());
    key.append(id.data(),id.size());
    return true;
}
inline std::string communityCatalogKey(CatalogType type,std::string_view id){
    std::string key;
    writeCommunityCatalogKey(type,id,key);
    return key;
}
}
