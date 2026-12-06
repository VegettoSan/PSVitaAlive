#pragma once
#include <array>
#include <string>
#include <string_view>
#include <cstdint>
namespace psvitaalive {
struct CommunityStats {
 bool valid=false;
 unsigned downloads=0,comments=0,votes=0;
 double average=0;
 std::array<unsigned,5> histogram{};
 std::array<unsigned,10> halfHistogram{};
 bool halfHistogramKnown=false;
 unsigned myRatingTicks=0;
};
// Full public histograms for recently visited titles. Never store per-user
// fields, error responses or disk state. A cached read does not extend its TTL.
class CommunityPublicStatsCache {
 static constexpr uint64_t ttlUs=60000000;
 struct Entry { std::string id; CommunityStats stats; uint64_t at=0; };
 std::array<Entry,8> entries_{};
 std::size_t next_=0;
public:
 CommunityStats get(std::string_view id,uint64_t now)const{
  if(id.empty())return {};
  for(const auto& entry:entries_)if(entry.id==id){
   if(now>=entry.at&&now-entry.at<ttlUs)return entry.stats;
   break;
  }
  return {};
 }
 void remember(std::string_view id,CommunityStats stats,uint64_t now){
  if(id.empty()||id.size()>128||!stats.valid||stats.myRatingTicks)return;
  for(auto& entry:entries_)if(entry.id==id){entry.stats=stats;entry.at=now;return;}
  entries_[next_++%entries_.size()]={std::string(id),stats,now};
 }
 void forget(std::string_view id){
  if(id.empty())return;
  for(auto& entry:entries_)if(entry.id==id){entry={};return;}
 }
};

// The global snapshot belongs to the catalog, not the detail title. An
// interactive community view or a protected transfer may still interrupt it.
constexpr bool cancelCommunityReadOnSelection(bool receipt,bool restoring,bool ranking,bool rankingAllowed){
 return !receipt&&!restoring&&(!ranking||!rankingAllowed);
}

// Public aggregates only: fixed-capacity, in-memory facts for the catalog grid.
struct CommunityCatalogFacts { unsigned downloads=0; double average=0; };
class CommunityCatalogFactsCache {
 static constexpr uint64_t ttlUs=300000000;
 struct Entry { std::string id; CommunityCatalogFacts facts; uint64_t at=0; };
 std::array<Entry,24> entries_{};
 std::size_t next_=0;
 Entry& slot(std::string_view id){
  for(auto& entry:entries_)if(entry.id==id)return entry;
  auto& entry=entries_[next_++%entries_.size()];
  entry={};entry.id=id;return entry;
 }
public:
 bool fresh(std::string_view id,uint64_t now)const{
  if(id.empty())return false;
  for(const auto& entry:entries_)if(entry.id==id)return now>=entry.at&&now-entry.at<ttlUs;
  return false;
 }
 CommunityCatalogFacts get(std::string_view id,uint64_t now)const{
  if(id.empty())return {};
  for(const auto& entry:entries_)if(entry.id==id){
   return now>=entry.at&&now-entry.at<ttlUs?entry.facts:CommunityCatalogFacts{};
  }
  return {};
 }
 void remember(std::string_view id,const CommunityStats& stats,uint64_t now){
  if(id.empty()||id.size()>128||!stats.valid)return;
  auto& entry=slot(id);
  entry.facts={stats.downloads,stats.votes&&stats.average>=0.5&&stats.average<=5?stats.average:0};
  entry.at=now;
 }
 void confirmedDownload(std::string_view id,unsigned count,uint64_t now){
  if(id.empty()||id.size()>128||!count)return;
  auto facts=get(id,now);
  if(count>facts.downloads)facts.downloads=count;
  auto& entry=slot(id);
  entry.facts=facts;entry.at=now;
 }
};
bool parseCommunityStats(const std::string&,const std::string&,CommunityStats&);
}
