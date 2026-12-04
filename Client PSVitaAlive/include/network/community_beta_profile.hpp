#pragma once
#include "network/community_comments.hpp"
#include <string>
namespace psvitaalive::beta_profile {
struct Link {std::string secret,code;unsigned expires=0,interval=0;};
inline bool secretFormat(const std::string& s){
    if(s.size()!=64)return false;
    for(char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    return true;
}
inline bool shortCode(const std::string& s){
    if(s.size()!=10)return false;
    for(char c:s)if(!((c>='A'&&c<='Z')||(c>='2'&&c<='7')))return false;
    return true;
}
inline void clear(std::string& value){volatile char* p=value.data();for(size_t i=0;i<value.size();++i)p[i]=0;value.clear();}
inline bool begin(const std::string& text,Link& v){
    comment_detail::Reader r(text);std::string path;
    unsigned flags=0;
    if(!r.take('{'))return false;
    for(unsigned i=0;i<5;i++){
        std::string k;unsigned bit=0;uint64_t n=0;
        if(!r.string(k,24)||!r.take(':'))return false;
        if(k=="device_code"){bit=1;if(!r.string(v.secret,64)||!secretFormat(v.secret))return false;}
        else if(k=="user_code"){bit=2;if(!r.string(v.code,10)||!shortCode(v.code))return false;}
        else if(k=="verification_uri"){bit=4;if(!r.string(path,10)||path!="/beta/")return false;}
        else if(k=="expires_in"){bit=8;if(!r.number(n)||n<30||n>600)return false;v.expires=static_cast<unsigned>(n);}
        else if(k=="interval"){bit=16;if(!r.number(n)||n<5||n>30)return false;v.interval=static_cast<unsigned>(n);}
        else return false;
        if(flags&bit)return false;
        flags|=bit;
        if(i<4&&!r.take(','))return false;
    }
    return flags==31&&r.take('}')&&r.end();
}
inline bool linked(const std::string& text,std::string& token,unsigned& seconds){
    comment_detail::Reader r(text);std::string device;
    if(!r.take('{'))return false;
    unsigned flags=0;
    for(unsigned i=0;i<3;i++){
        std::string k;unsigned bit=0;uint64_t n=0;
        if(!r.string(k,24)||!r.take(':'))return false;
        if(k=="session_token"){bit=1;if(!r.string(token,64)||!secretFormat(token))return false;}
        else if(k=="expires_in"){bit=2;if(!r.number(n)||n<60||n>86400)return false;seconds=static_cast<unsigned>(n);}
        else if(k=="device_id"){bit=4;if(!r.string(device,36)||device.size()!=36)return false;}
        else return false;
        if(flags&bit)return false;
        flags|=bit;
        if(i<2&&!r.take(','))return false;
    }
    return flags==7&&r.take('}')&&r.end();
}
}
