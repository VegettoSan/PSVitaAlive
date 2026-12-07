#pragma once
#include "network/community_sticker_id.hpp"
#include <array>
#include <cstdint>
#include <ctime>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace psvitaalive {
constexpr unsigned CommunityPageSize=10;
// Normal signed-out Accounts reads use the same batch size as signed-in
// reads. Keep the small projection only for protected downloads and preview.
constexpr unsigned communityGuestPageSize(bool production,bool protectedRead){
    return production&&!protectedRead?CommunityPageSize:4;
}
constexpr size_t CommunityPageBytes=32*1024;
struct CommunityComment {
    std::string id, author, body;
    unsigned replies=0;
    uint64_t createdAt=0;
    double rating=0;
    std::string stickerId;
};
struct CommunityPage {
    std::array<CommunityComment,CommunityPageSize> items{};
    std::string next;
    unsigned size=0;
    uint32_t total=0;
    bool totalKnown=false;
    bool valid=false;
};
// Keep only pages actually read. Bound RAM even when browsing many threads;
// a page loaded during a protected transfer is a separate small projection.
class CommunityCommentCache {
 struct Entry {
    std::string app,target,cursor;
    bool replies=false,account=false;
    uint64_t access=0;
    CommunityPage page;
 };
 static constexpr std::size_t capacity=48;
 std::vector<Entry> entries_;
 uint64_t clock_=0;
 Entry* find(std::string_view app,std::string_view target,std::string_view cursor,bool replies,bool account){
    if(!app.empty())for(auto& e:entries_)if(e.app==app&&e.target==target&&e.cursor==cursor&&
        e.replies==replies&&e.account==account)return &e;
    return nullptr;
 }
public:
 const CommunityPage* get(std::string_view app,std::string_view target,std::string_view cursor,bool replies,bool account){
    auto* e=find(app,target,cursor,replies,account);
    if(!e)return nullptr;
    e->access=++clock_;return &e->page;
 }
 void remember(std::string_view app,std::string_view target,std::string_view cursor,bool replies,bool account,const CommunityPage& page){
    if(app.empty()||app.size()>128||target.empty()||target.size()>128||cursor.size()>2048||!page.valid)return;
    auto* e=find(app,target,cursor,replies,account);
    if(!e){
        if(entries_.size()<capacity){
            if(entries_.empty())entries_.reserve(capacity);
            entries_.emplace_back();e=&entries_.back();
        }else{
            e=&entries_[0];
            for(auto& slot:entries_)if(slot.access<e->access)e=&slot;
        }
    }
    *e={std::string(app),std::string(target),std::string(cursor),replies,account,++clock_,page};
 }
 void forget(std::string_view app){
    if(!app.empty())for(auto& e:entries_)if(e.app==app)e={};
 }
 void clearAccount(){
    for(auto& e:entries_)if(e.account)e={};
 }
};
// An exact total belongs to the current comment/reply scope only; the UI
// passes it explicitly when navigating from a valid page of that scope.
inline std::optional<uint32_t> retainedCommunityTotal(const CommunityPage& current,std::string_view cursor){
    if(cursor.empty()||!current.valid||!current.totalKnown)return std::nullopt;
    return current.total;
}
inline void restoreCommunityTotal(CommunityPage& page,std::optional<uint32_t> retained){
    if(page.valid&&!page.totalKnown&&retained&&*retained>=page.size){
        page.totalKnown=true;
        page.total=*retained;
    }
}
// Use a stable UTC day rather than guessing the console's timezone.
inline std::string communityCommentDate(uint64_t seconds){
    if(!seconds||seconds>253402300799ULL||
       seconds>static_cast<uint64_t>(std::numeric_limits<std::time_t>::max()))return {};
    const std::time_t epoch=static_cast<std::time_t>(seconds);
    std::tm utc{};
    if(!gmtime_r(&epoch,&utc))return {};
    char date[11]{};
    return std::strftime(date,sizeof(date),"%Y-%m-%d",&utc)==10?std::string(date):std::string{};
}
namespace comment_detail {
// Flat bounded schema reader. No recursion and no untrusted JSON on the UI thread.
class Reader {
    std::string_view s;
    size_t p=0;
    void ws(){while(p<s.size()&&(s[p]==' '||s[p]=='\t'||s[p]=='\r'||s[p]=='\n'))++p;}
    bool hex(uint32_t& out){
        out=0;
        for(int i=0;i<4;++i){
            if(p>=s.size())return false;
            unsigned c=s[p++];
            if(c>='0'&&c<='9')c-='0';
            else if(c>='a'&&c<='f')c=c-'a'+10;
            else if(c>='A'&&c<='F')c=c-'A'+10;
            else return false;
            out=out*16+c;
        }
        return true;
    }
    static void utf8(std::string& out,uint32_t cp){
        if(cp<128){out+=static_cast<char>(cp);return;}
        int n=cp<2048?2:cp<65536?3:4;
        out+=static_cast<char>((n==2?0xc0:n==3?0xe0:0xf0)|(cp>>(6*(n-1))));
        for(int i=n-2;i>=0;--i)out+=static_cast<char>(0x80|((cp>>(6*i))&63));
    }
public:
    explicit Reader(std::string_view text):s(text){}
    bool end(){ws();return p==s.size();}
    bool take(char c){ws();if(p>=s.size()||s[p]!=c)return false;++p;return true;}
    bool nil(){ws();if(s.substr(p,4)!="null")return false;p+=4;return true;}
    bool trueValue(){ws();if(s.substr(p,4)!="true")return false;p+=4;return true;}
    bool falseValue(){ws();if(s.substr(p,5)!="false")return false;p+=5;return true;}
    bool number(uint64_t& n){
        ws();n=0;size_t a=p;
        while(p<s.size()&&s[p]>='0'&&s[p]<='9'){
            if(p-a>=16||(p>a&&s[a]=='0'))return false;
            n=n*10+static_cast<unsigned>(s[p++]-'0');
        }
        return p>a&&n<=9007199254740991ULL;
    }
    bool score(double& out){
        uint64_t whole=0;
        if(!number(whole)||whole>5)return false;
        out=static_cast<double>(whole);
        if(p<s.size()&&s[p]=='.'){
            if(++p>=s.size()||s[p]!='5')return false;
            ++p;out+=0.5;
        }
        return out>=0.5&&out<=5;
    }
    bool string(std::string& out,size_t cap){
        if(!take('"'))return false;
        while(p<s.size()){
            unsigned c=static_cast<unsigned char>(s[p++]);
            if(c=='"')return true;
            if(c<32)return false;
            if(c=='\\'){
                if(p>=s.size())return false;
                c=static_cast<unsigned char>(s[p++]);
                if(c=='u'){
                    uint32_t cp;
                    if(!hex(cp))return false;
                    if(cp>=0xd800&&cp<=0xdbff){
                        uint32_t lo;
                        if(s.substr(p,2)!="\\u")return false;
                        p+=2;
                        if(!hex(lo)||lo<0xdc00||lo>0xdfff)return false;
                        cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);
                    }else if(cp>=0xdc00&&cp<=0xdfff)return false;
                    utf8(out,cp);
                }else{
                    switch(c){
                        case '"':case '\\':case '/':out+=static_cast<char>(c);break;
                        case 'n':out+='\n';break; case 'r':out+='\r';break;
                        case 't':out+='\t';break; case 'b':out+='\b';break; case 'f':out+='\f';break;
                        default:return false;
                    }
                }
            }else if(c<128)out+=static_cast<char>(c);
            else{
                int n=c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0;
                if(!n||s.size()-p<static_cast<unsigned>(n-1))return false;
                uint32_t cp=c&(n==2?31:n==3?15:7);
                for(int i=1;i<n;++i){
                    unsigned a=static_cast<unsigned char>(s[p++]);
                    if((a&0xc0)!=0x80)return false;
                    cp=(cp<<6)|(a&63);
                }
                if((n==3&&cp<0x800)||(n==4&&cp<0x10000)||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return false;
                utf8(out,cp);
            }
            if(out.size()>cap)return false;
        }
        return false;
    }
};
inline bool routeId(const std::string& id){
    if(id.empty()||id.size()>512)return false;
    for(unsigned char c:id)if(c<32||c==127)return false;
    return true;
}
// Accounts and beta generate lowercase SHA-256 IDs in different namespaces.
inline bool replyParentId(std::string_view id, bool production){
    if(id.empty())return true; // A root comment sends a null parent.
    const std::string_view prefix=production?"comment-":"beta-";
    if(id.size()!=prefix.size()+64||id.substr(0,prefix.size())!=prefix)return false;
    for(char c:id.substr(prefix.size())){
        if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    }
    return true;
}
inline void safeDisplay(std::string& text){
    for(char& c:text)if((static_cast<unsigned char>(c)<32&&c!='\n')||c==127)c=' ';
}
inline bool item(Reader& r,bool replies,CommunityComment& c){
    if(!r.take('{'))return false;
    unsigned flags=0;
    while(true){
        std::string key;unsigned bit=0;uint64_t n=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key=="id"){bit=1;if(!r.string(c.id,512)||!routeId(c.id))return false;}
        else if(key=="author"){bit=2;if(!r.string(c.author,320)||c.author.empty())return false;}
        else if(key=="body"){bit=4;if(!r.string(c.body,2000))return false;}
        else if(key=="created_at"){bit=8;if(!r.number(c.createdAt))return false;}
        else if(key=="author_rating"){bit=32;if(!r.score(c.rating))return false;}
        else if(key=="sticker_id"){bit=64;if(!r.nil()&&(!r.string(c.stickerId,48)||!community_stickers::validId(c.stickerId)))return false;}
        else if(key=="reply_count"&&!replies){bit=16;if(!r.number(n)||n>0xffffffffULL)return false;c.replies=static_cast<unsigned>(n);}
        else return false;
        if(flags&bit)return false;
        flags|=bit;
        if(r.take('}'))break;
        if(!r.take(','))return false;
    }
    safeDisplay(c.author);safeDisplay(c.body);
    for(char& ch:c.author)if(ch=='\n')ch=' ';
    return (flags&~96u)==(replies?15:31)&&(!c.body.empty()||!c.stickerId.empty());
}
}
inline bool parseCommunityPage(std::string_view input,const std::string& target,bool replies,CommunityPage& out){
    if(input.size()>CommunityPageBytes)return false;
    using namespace comment_detail;
    Reader r(input);CommunityPage page;unsigned fields=0;
    if(!r.take('{'))return false;
    while(true){
        std::string key;unsigned bit=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key==(replies?"root_id":"app_id")){
            bit=1;std::string got;if(!r.string(got,512)||got!=target)return false;
        }else if(key=="items"){
            bit=2;if(!r.take('['))return false;
            if(!r.take(']'))while(true){
                if(page.size==CommunityPageSize||!item(r,replies,page.items[page.size]))return false;
                ++page.size;if(r.take(']'))break;
                if(!r.take(','))return false;
            }
        }else if(key=="total_count"){
            uint64_t total=0;bit=8;
            if(!r.number(total)||total>UINT32_MAX)return false;
            page.total=static_cast<uint32_t>(total);page.totalKnown=true;
        }else if(key=="next_cursor"){
            bit=4;if(!r.nil()){
                if(!r.string(page.next,2048)||page.next.empty())return false;
                for(const char c:page.next)
                    if(!((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'||c=='-'))return false;
            }
        }else return false;
        if(fields&bit)return false;
        fields|=bit;
        if(r.take('}'))break;
        if(!r.take(','))return false;
    }
    if((fields&7u)!=7||!r.end()||(page.size==0&&!page.next.empty())||
       (page.totalKnown&&page.total<page.size))return false;
    page.valid=true;out=std::move(page);return true;
}
}
