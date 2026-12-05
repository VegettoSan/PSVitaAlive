#pragma once
#include "network/community_comments.hpp"
#include <unordered_set>
#include <vector>
namespace psvitaalive::community_stickers {
inline constexpr std::string_view Project="https://vegettosan.github.io/PSVitaAlive/";
inline constexpr std::string_view Folder="community/stickers/";
inline constexpr std::size_t MaxManifestBytes=256*1024, MaxEntries=512;
struct Entry {
    std::string id,lang,label,image,thumbnail;
    bool retired=false;
};
struct Manifest {
    std::vector<Entry> entries;
    bool enabled=false;
    bool ready=false;
    const Entry* get(std::string_view id)const {
        for(const auto& item:entries)if(item.id==id)return &item;
        return nullptr;
    }
};
inline std::string normalizedUrl(std::string_view url){
    if(url.substr(0,Project.size())==Project)url.remove_prefix(Project.size());
    if(url.substr(0,Folder.size())!=Folder||url.size()>170)return {};
    const auto file=url.substr(Folder.size());
    if(file.size()<=4||file.substr(file.size()-4)!=".png")return {};
    // Single filename avoids encodings, redirects, double interpretation and path escapes.
    for(char c:file.substr(0,file.size()-4))
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'))return {};
    return std::string(Project)+std::string(url);
}
inline bool parse(std::string_view body,Manifest& dest){
    if(body.size()>MaxManifestBytes)return false;
    comment_detail::Reader r(body);
    Manifest out;
    std::unordered_set<std::string> ids;
    unsigned fields=0;
    if(!r.take('{'))return false;
    for(;;){
        std::string key;
        if(!r.string(key,24)||!r.take(':'))return false;
        unsigned field=0;
        if(key=="version"){
            field=1;
            uint64_t v=0;
            if(!r.number(v)||v!=1)return false;
        }else if(key=="enabled"){
            field=2;
            if(r.trueValue())out.enabled=true;
            else if(!r.falseValue())return false;
        }else if(key=="stickers"){
            field=4;
            if(!r.take('['))return false;
            if(!r.take(']'))for(;;){
                if(out.entries.size()>=MaxEntries||!r.take('{'))return false;
                Entry e;
                unsigned occupied=0;
                for(;;){
                    std::string k;
                    if(!r.string(k,16)||!r.take(':'))return false;
                    unsigned property=0;
                    if(k=="id"){property=1;if(!r.string(e.id,48)||!validId(e.id))return false;}
                    else if(k=="lang"){property=2;if(!r.string(e.lang,3)||(e.lang!="all"&&e.lang!="en"&&e.lang!="es"))return false;}
                    else if(k=="label"){property=4;if(!r.string(e.label,96)||e.label.empty())return false;}
                    else if(k=="image"){property=8;if(!r.string(e.image,255)||(e.image=normalizedUrl(e.image)).empty())return false;}
                    else if(k=="thumbnail"){property=16;if(!r.string(e.thumbnail,255)||(e.thumbnail=normalizedUrl(e.thumbnail)).empty())return false;}
                    else if(k=="retired"){property=32;if(r.trueValue())e.retired=true;else if(!r.falseValue())return false;}
                    else return false;
                    if(occupied&property)return false;
                    occupied|=property;
                    if(r.take('}'))break;
                    if(!r.take(','))return false;
                }
                if((occupied&31)!=31||!ids.insert(e.id).second)return false;
                for(unsigned char c:e.label)if(c<32||c==127)return false;
                out.entries.push_back(std::move(e));
                if(r.take(']'))break;
                if(!r.take(','))return false;
            }
        }else return false;
        if(fields&field)return false;
        fields|=field;
        if(r.take('}'))break;
        if(!r.take(','))return false;
    }
    if((fields&5)!=5||!r.end())return false;
    out.ready=true;
    dest=std::move(out);
    return true;
}
inline bool shownFor(const Entry& item,std::string_view active){return !item.retired&&(item.lang=="all"||item.lang==active);}
// Keep the active view order and selection stable while a refresh is accepted.
// Replace metadata and append IDs; defer removals/reorder to the next open.
inline void appendForSelector(std::vector<Entry>& visible,const Manifest& manifest,std::string_view active){
    std::unordered_set<std::string> have;
    for(const auto& item:visible)have.insert(item.id);
    for(const auto& item:manifest.entries)
        if(shownFor(item,active)&&have.insert(item.id).second)visible.push_back(item);
}
}
