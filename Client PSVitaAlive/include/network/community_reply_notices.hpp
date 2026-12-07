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
    std::string account, cursor, seenCursor;
    std::vector<Item> items;
    bool more=false,valid=false,sharedSeen=false;
    unsigned unread()const{
        unsigned n=0;
        for(const auto& item:items)if(!item.opened)n+=item.count;
        return n;
    }
};
// Reply pages are oldest first. A notice must remain unread while a later
// page may still contain its replies; cached last pages are refreshed by
// the caller before this gate can commit to the cross-device marker.
inline bool reachedReplyNoticeEnd(const CommunityPage& page){
    return page.valid&&page.size!=0&&page.next.empty();
}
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
inline bool cursorBefore(std::string_view a,std::string_view b){
    return a.size()!=b.size()?a.size()<b.size():a<b;
}
inline bool decode(comment_detail::Reader& r,Batch& out){
    if(!r.take('{'))return false;
    unsigned seen=0;
    Batch parsed;
    bool closed=false;
    for(unsigned i=0;i<6;++i){
        std::string key;unsigned bit=0;
        if(!r.string(key,24)||!r.take(':'))return false;
        if(key=="account_id"){bit=1;if(!r.string(parsed.account,80)||!accountId(parsed.account))return false;}
        else if(key=="cursor"){bit=2;if(!r.string(parsed.cursor,16)||!cursor(parsed.cursor))return false;}
        else if(key=="seen_cursor"){bit=16;if(!r.string(parsed.seenCursor,16)||!cursor(parsed.seenCursor))return false;}
        else if(key=="protocol"){bit=32;uint64_t version=0;if(!r.number(version)||version!=2)return false;}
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
        if(r.take('}')){closed=true;break;}
        if(!r.take(','))return false;
    }
    if(!closed||(seen!=15&&seen!=63)||parsed.unread()>limit||
       (!parsed.items.empty()&&parsed.cursor=="0"))return false;
    parsed.sharedSeen=seen==63;
    if(parsed.sharedSeen&&(cursorBefore(parsed.cursor,parsed.seenCursor)||
       (!parsed.items.empty()&&parsed.cursor==parsed.seenCursor)))return false;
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

// Local-only history holds thread pointers, not reply bodies or credentials.
constexpr std::size_t historyBytes=8192;
struct HistoryEntry { Item item; std::string cursor; };
using History=std::vector<HistoryEntry>;
inline bool nextSeenWindowReady(const Batch& batch){
    return batch.valid&&batch.sharedSeen&&batch.more&&batch.unread()==0&&
      !cursorBefore(batch.seenCursor,batch.cursor);
}
inline bool historyText(std::string_view value){
    return std::none_of(value.begin(),value.end(),[](unsigned char c){return c<32||c==127;});
}
inline std::string encodeHistory(const History& history){
    if(history.size()>limit)return {};
    std::string output="PSVA-REPLY-HISTORY-1\n";
    for(const auto& e:history){
        const auto& i=e.item;
        if(!cursor(e.cursor)||e.cursor.size()>16||e.cursor=="0"||!appId(i.app)||
           i.comment.empty()||!comment_detail::replyParentId(i.comment,true)||
           i.author.empty()||i.author.size()>128||!historyText(i.author)||
           !i.count||i.count>limit)return {};
        output+=e.cursor+"\t"+i.app+"\t"+i.comment+"\t"+i.author+"\t"+
            std::to_string(i.count)+(i.opened?"\t1\n":"\t0\n");
    }
    return output.size()<=historyBytes?output:std::string{};
}
inline bool decodeHistory(std::string_view source,History& out){
    constexpr std::string_view header="PSVA-REPLY-HISTORY-1\n";
    if(source.size()>historyBytes||source.substr(0,header.size())!=header)return false;
    source.remove_prefix(header.size());
    History parsed;
    while(!source.empty()){
        const auto next=source.find('\n');
        if(next==source.npos||parsed.size()>=limit)return false;
        auto line=source.substr(0,next);source.remove_prefix(next+1);
        const auto field=[&line](){
            const auto delim=line.find('\t');
            if(delim==line.npos)return std::string_view{};
            auto value=line.substr(0,delim);line.remove_prefix(delim+1);return value;
        };
        auto stamp=field(),app=field(),comment=field(),author=field(),count=field();
        unsigned n=0;
        if(count.empty()||count.size()>2)return false;
        for(char c:count){if(c<'0'||c>'9')return false;n=n*10+static_cast<unsigned>(c-'0');}
        if(!n||n>limit||!cursor(stamp)||stamp.size()>16||stamp=="0"||!appId(app)||
           comment.empty()||!comment_detail::replyParentId(comment,true)||author.empty()||
           author.size()>128||!historyText(author)||(line!="0"&&line!="1")||
           std::any_of(parsed.begin(),parsed.end(),[&](const auto& e){return e.item.comment==comment;}))return false;
        parsed.push_back({{std::string(app),std::string(comment),std::string(author),n,line=="1"},std::string(stamp)});
    }
    out=std::move(parsed);return true;
}
inline void mergeHistory(History& history,Batch& latest,std::string_view after){
    History merged;
    for(auto& row:latest.items){
        const auto old=std::find_if(history.begin(),history.end(),[&](const auto& e){return e.item.comment==row.comment;});
        if(!latest.sharedSeen&&old!=history.end()&&old->item.opened&&cursorBefore(after,old->cursor)&&
           old->item.count==row.count&&old->item.author==row.author)row.opened=true;
        merged.push_back({row,latest.cursor});
    }
    for(auto& old:history){
        if(merged.size()>=limit)break;
        if(latest.sharedSeen&&!old.item.opened&&cursorBefore(latest.seenCursor,old.cursor))continue;
        if(std::none_of(merged.begin(),merged.end(),[&](const auto& e){return e.item.comment==old.item.comment;}))
        {
            // A valid new result no longer includes this cached notification.
            // Keep the pointer, but never invent unread status from stale data.
            old.item.opened=true;
            merged.push_back(std::move(old));
        }
    }
    history=std::move(merged);
}
}
