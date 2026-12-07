#pragma once
#include "network/community_comments.hpp"
#include "network/community_reply_notices.hpp"
#include <string>
namespace psvitaalive::beta_profile {
struct Activity {std::string name;uint64_t comments=0,ratings=0;bool valid=false;};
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
inline bool activity(const std::string& body,Activity& out,reply_notices::Batch* notices=nullptr){
    comment_detail::Reader r(body);Activity parsed;reply_notices::Batch parsedNotices;
    unsigned mask=0;
    if(!r.take('{'))return false;
    for(unsigned i=0;i<(notices?4u:3u);++i){
        std::string key;unsigned bit=0;
        if(!r.string(key,32)||!r.take(':'))return false;
        if(key=="display_name"){
            bit=1;if(!r.string(parsed.name,128)||parsed.name.empty())return false;
            for(unsigned char c:parsed.name)if(c<32||c==127)return false;
        }else if(key=="comments_count"){bit=2;if(!r.number(parsed.comments))return false;}
        else if(key=="rated_apps_count"){bit=4;if(!r.number(parsed.ratings))return false;}
        else if(key=="reply_notifications"&&notices){bit=8;if(!reply_notices::decode(r,parsedNotices))return false;}
        else return false;
        if(mask&bit)return false;
        mask|=bit;
        if(r.take('}')){
            if((mask&7)!=7||!r.end())return false;
            parsed.valid=true;out=std::move(parsed);
            if(notices)*notices=std::move(parsedNotices);
            return true;
        }
        if(!r.take(','))return false;
    }
    return false;
}
inline bool downloadTrialCount(const std::string& body,unsigned& count,bool candidate=false){
    comment_detail::Reader r(body);
    if(!r.take('{'))return false;
    unsigned mask=0;uint64_t value=0;
    const unsigned fields=candidate?1:2;
    for(unsigned i=0;i<fields;++i){
        std::string key;unsigned bit=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key=="synthetic_test"&&!candidate){bit=1;if(!r.trueValue())return false;}
        else if(key=="downloads_completed"){bit=2;if(!r.number(value)||value>std::numeric_limits<unsigned>::max())return false;}
        else return false;
        if(mask&bit)return false;
        mask|=bit;
        if(i+1<fields&&!r.take(','))return false;
    }
    if(mask!=(candidate?2u:3u)||!r.take('}')||!r.end())return false;
    count=static_cast<unsigned>(value);return true;
}
inline bool commentReceiptCount(const std::string& body,unsigned& count){
    comment_detail::Reader r(body);
    if(!r.take('{'))return false;
    unsigned mask=0;uint64_t value=0;
    for(unsigned i=0;i<3;++i){
        std::string key,id;unsigned bit=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key=="id"){bit=1;if(!r.string(id,128)||id.empty())return false;}
        else if(key=="created"){bit=2;if(!r.trueValue()&&!r.falseValue())return false;}
        else if(key=="comments_count"){bit=4;if(!r.number(value)||value>UINT32_MAX)return false;}
        else return false;
        if(mask&bit)return false;
        mask|=bit;
        if(i<2&&!r.take(','))return false;
    }
    if(mask!=7||!r.take('}')||!r.end())return false;
    count=static_cast<unsigned>(value);return true;
}
using RecoveryPack=std::array<std::string,6>;
inline void clear(RecoveryPack& pack){for(auto& code:pack)clear(code);}
inline bool recovery(const std::string& body,RecoveryPack& out){
    comment_detail::Reader r(body);std::string key;
    if(!r.take('{')||!r.string(key,14)||key!="recovery_codes"||!r.take(':')||!r.take('['))return false;
    constexpr std::string_view alphabet="0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    for(unsigned i=0;i<out.size();++i){
        if(!r.string(out[i],14)||out[i].size()!=14)return false;
        for(unsigned j=0;j<14;++j)
            if((j==4||j==9)?out[i][j]!='-':alphabet.find(out[i][j])==alphabet.npos)return false;
        for(unsigned j=0;j<i;++j)if(out[j]==out[i])return false;
        if(i+1<out.size()&&!r.take(','))return false;
    }
    return r.take(']')&&r.take('}')&&r.end();
}
inline bool begin(const std::string& text,Link& v,std::string_view expectedPortal="/beta/"){
    comment_detail::Reader r(text);std::string path;
    unsigned flags=0;
    if(!r.take('{'))return false;
    for(unsigned i=0;i<5;i++){
        std::string k;unsigned bit=0;uint64_t n=0;
        if(!r.string(k,24)||!r.take(':'))return false;
        if(k=="device_code"){bit=1;if(!r.string(v.secret,64)||!secretFormat(v.secret))return false;}
        else if(k=="user_code"){bit=2;if(!r.string(v.code,10)||!shortCode(v.code))return false;}
        else if(k=="verification_uri"){bit=4;if(!r.string(path,24)||path!=expectedPortal)return false;}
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
