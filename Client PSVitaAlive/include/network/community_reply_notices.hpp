#pragma once
#include "network/community_comments.hpp"
#include <algorithm>

namespace psvitaalive::reply_notices {
constexpr unsigned limit=20;
struct Item {
    std::string app, comment, author;
    unsigned count=0;
    bool opened=false;
};
struct Batch {
    std::string account, cursor;
    std::vector<Item> items;
    bool more=false,valid=false;
    unsigned unread()const{
        unsigned n=0;
        for(const auto& item:items)if(!item.opened)n+=item.count;
        return n;
    }
};
inline bool accountId(std::string_view value){
    if(value.empty()||value.size()>80)return false;
    for(const char c:value)
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'))return false;
    return true;
}
inline bool cursor(std::string_view value){
    comment_detail::Reader r(value);
    uint64_t n=0;
    // No whitespace or leading zeroes; safe for an HTTP header.
    return !value.empty()&&value.front()>='0'&&value.front()<='9'&&
        value.back()>='0'&&value.back()<='9'&&r.number(n)&&r.end();
}
inline bool appId(std::string_view value){
    if(value.empty()||value.size()>128)return false;
    // Same non-path scope as the native Accounts transport.
    for(const unsigned char c:value)if(c<33||c==127||c=='/'||c=='\\')return false;
    return value!="."&&value!="..";
}
inline bool item(comment_detail::Reader& r,Item& parsed){
    if(!r.take('{'))return false;
    unsigned seen=0;
    for(unsigned i=0;i<4;++i){
        std::string key;unsigned bit=0;uint64_t count=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key=="app_id"){bit=1;if(!r.string(parsed.app,128)||!appId(parsed.app))return false;}
        else if(key=="comment_id"){bit=2;if(!r.string(parsed.comment,72)||parsed.comment.empty()||
             !comment_detail::replyParentId(parsed.comment,true))return false;}
        else if(key=="author_name"){bit=4;if(!r.string(parsed.author,128)||parsed.author.empty())return false;
             comment_detail::safeDisplay(parsed.author);}
        else if(key=="count"){bit=8;if(!r.number(count)||count<1||count>limit)return false;parsed.count=static_cast<unsigned>(count);}
        else return false;
        if(seen&bit)return false;
        seen|=bit;
        if(i<3&&!r.take(','))return false;
    }
    return seen==15&&r.take('}');
}
inline bool decode(comment_detail::Reader& r,Batch& out){
    if(!r.take('{'))return false;
    unsigned seen=0;
    Batch parsed;
    for(unsigned i=0;i<4;++i){
        std::string key;unsigned bit=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key=="account_id"){bit=1;if(!r.string(parsed.account,80)||!accountId(parsed.account))return false;}
        else if(key=="cursor"){bit=2;if(!r.string(parsed.cursor,16)||!cursor(parsed.cursor))return false;}
        else if(key=="more"){bit=4;parsed.more=r.trueValue();if(!parsed.more&&!r.falseValue())return false;}
        else if(key=="items"){
            bit=8;
            if(!r.take('['))return false;
            if(!r.take(']')){
                for(;;){
                    Item row;
                    if(parsed.items.size()>=limit||!item(r,row))return false;
                    for(const auto& e:parsed.items)if(e.comment==row.comment)return false;
                    parsed.items.push_back(std::move(row));
                    if(r.take(']'))break;
                    if(!r.take(','))return false;
                }
            }
        }else return false;
        if(seen&bit)return false;
        seen|=bit;
        if(i<3&&!r.take(','))return false;
    }
    if(seen!=15||!r.take('}')||parsed.unread()>limit||
       (!parsed.items.empty()&&parsed.cursor=="0"))return false;
    parsed.valid=true;out=std::move(parsed);return true;
}
struct Cursor {std::string account,value;};
inline Cursor parseCursorRecord(std::string_view bytes){
    const auto sep=bytes.find('\n');
    if(sep==bytes.npos||bytes.empty()||bytes.back()!='\n'||sep>=bytes.size()-1)return {};
    const auto a=bytes.substr(0,sep),v=bytes.substr(sep+1,bytes.size()-sep-2);
    if(!accountId(a)||!cursor(v))return {};
    return {std::string(a),std::string(v)};
}
}
