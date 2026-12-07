#pragma once
#include "network/community_comments.hpp"
#include <algorithm>
#include <unordered_set>

namespace psvitaalive::ui {
// This is UI state only: each wire response remains limited to 10 cards.
struct CommunityCommentFeed {
    static constexpr std::size_t maxPages=256;
    std::vector<CommunityComment> items;
    std::vector<uint64_t> enteredAt;
    std::string next,lastCursor;
    unsigned size=0;
    bool valid=false;
    std::optional<uint32_t> total;
    std::unordered_set<std::string> cursors, ids;

    bool append(const CommunityPage& page,const std::string& cursor,uint64_t now){
        if(!page.valid||page.size>page.items.size()||cursors.size()>=maxPages||
           (valid?cursor.empty()||cursor!=next:!cursor.empty())||
           !cursors.insert(cursor).second)return false;
        for(unsigned i=0;i<page.size;++i){
            if(!ids.insert(page.items[i].id).second)continue;
            items.push_back(page.items[i]);enteredAt.push_back(now);
        }
        lastCursor=cursor;
        valid=true;size=static_cast<unsigned>(items.size());
        if(page.totalKnown)total=page.total;
        const bool unusable=page.next.empty()||cursors.size()>=maxPages||cursors.count(page.next);
        next=unusable?std::string{}:page.next;
        return true;
    }
};
}
