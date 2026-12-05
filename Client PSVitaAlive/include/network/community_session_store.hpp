#pragma once

#include "network/community_beta_profile.hpp"

namespace psvitaalive::beta_session_store {
constexpr std::size_t tokenSize=64;

// Private beta only: one ASCII line with the short-lived device token.
// No console identifier, password, passkey, or recovery codes are stored.
struct Record : std::array<unsigned char,tokenSize+1> {
    ~Record(){
        volatile unsigned char* bytes=data();
        for(std::size_t i=0;i<size();++i)bytes[i]=0;
    }
};

inline bool encode(const std::string& token,Record& record){
    if(!beta_profile::secretFormat(token))return false;
    for(std::size_t i=0;i<tokenSize;++i)record[i]=static_cast<unsigned char>(token[i]);
    record[tokenSize]='\n';
    return true;
}

inline bool decode(const Record& record,std::string& out){
    beta_profile::clear(out);
    if(record[tokenSize]!='\n')return false;
    for(std::size_t i=0;i<tokenSize;++i){
        const auto c=record[i];
        if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    }
    out.assign(reinterpret_cast<const char*>(record.data()),tokenSize);
    return true;
}
}
