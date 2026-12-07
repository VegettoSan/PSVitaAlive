#pragma once
#include "network/community_catalog_rankings.hpp"

namespace psvitaalive {
inline constexpr std::size_t RankingCacheBytes=CatalogRankingsBytes+512;
inline constexpr uint64_t RankingCacheFreshSeconds=300;
inline constexpr std::string_view RankingCacheMagic="PSVA-PUBLIC-SUMMARY-1\n";

inline bool rankingCacheFresh(uint64_t saved,uint64_t now,bool dirty){
 return !dirty&&saved>0&&now>=saved&&now-saved<RankingCacheFreshSeconds;
}

inline bool parseRankingCache(std::string_view record,std::string_view origin,CatalogRankings& out,uint64_t& saved){
 if(record.size()>RankingCacheBytes||record.substr(0,RankingCacheMagic.size())!=RankingCacheMagic)return false;
 record.remove_prefix(RankingCacheMagic.size());
 const auto line=[&record](){
  const auto end=record.find('\n');
  if(end==record.npos)return std::string_view{};
  auto result=record.substr(0,end);record.remove_prefix(end+1);return result;
 };
 if(origin.empty()||line()!=origin)return false;
 const auto stamp=line();
 if(stamp.empty()||stamp.size()>12)return false;
 uint64_t timestamp=0;
 for(char ch:stamp){
  if(ch<'0'||ch>'9')return false;
  timestamp=timestamp*10+static_cast<unsigned>(ch-'0');
 }
 if(!timestamp||record.substr(0,16)!="PSVA-RANKINGS-2\n")return false;
 if(!parseCatalogRankings(record,out))return false;
 saved=timestamp;
 return true;
}
}
