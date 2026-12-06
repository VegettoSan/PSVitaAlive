#pragma once
#include <cstdint>
#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <utility>
namespace psvitaalive {
inline constexpr std::size_t CatalogRankingsBytes=384*1024;
struct CatalogRankRow { unsigned score=0,votes=0,downloads=0,comments=0; bool commentsConfirmed=false; };
using CatalogRankings=std::map<std::string,CatalogRankRow,std::less<>>;
// A local write can precede an edge-cached snapshot. Overlay only the
// fields confirmed by that write, not the entire previous catalog.
inline void mergeConfirmedRankRow(CatalogRankRow& snapshot,const CatalogRankRow& confirmed){
 snapshot.downloads=std::max(snapshot.downloads,confirmed.downloads);
 if(confirmed.votes&&confirmed.votes>=snapshot.votes){
  snapshot.score=confirmed.score;snapshot.votes=confirmed.votes;
 }
 if(confirmed.commentsConfirmed){
  snapshot.comments=std::max(snapshot.comments,confirmed.comments);
  snapshot.commentsConfirmed=true;
 }
}
struct CatalogSummaryRefresh {
 static constexpr uint64_t quietUs=2000000;
 uint64_t due=0;
 bool pending=false;
 void change(uint64_t now){pending=true;due=now+quietUs;}
 bool ready(uint64_t now)const{return pending&&now>=due;}
 void consume(){pending=false;}
};
inline bool catalogRankingId(std::string_view id){
 if(id.empty()||id.size()>128)return false;
 const auto alnum=[](char c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9');};
 if(!alnum(id.front()))return false;
 for(char c:id)if(!alnum(c)&&c!='.'&&c!='_'&&c!='-')return false;
 return true;
}
inline bool parseCatalogRankings(std::string_view body,CatalogRankings& out,bool* summary=nullptr){
 constexpr std::string_view v2="PSVA-RANKINGS-2\n";
 const bool isV2=body.substr(0,v2.size())==v2;
 const std::string_view header=isV2?v2:"PSVA-RANKINGS-1\n";
 if(body.size()>CatalogRankingsBytes||body.substr(0,header.size())!=header)return false;
 body.remove_prefix(header.size());
 const auto number=[](std::string_view s,unsigned& n){
  if(s.empty()||s.size()>10)return false;
  uint64_t v=0;
  for(char c:s){if(c<'0'||c>'9')return false;v=v*10+unsigned(c-'0');}
  if(v>UINT32_MAX)return false;
  n=static_cast<unsigned>(v);return true;
 };
 CatalogRankings parsed;
 while(!body.empty()){
  const auto end=body.find('\n');
  if(end==body.npos||parsed.size()>=4096)return false;
  auto line=body.substr(0,end);body.remove_prefix(end+1);
  const auto field=[&line](){const auto cut=line.find('\t');if(cut==line.npos)return std::string_view{};auto f=line.substr(0,cut);line.remove_prefix(cut+1);return f;};
  auto id=field(),score=field(),votes=field();CatalogRankRow row;
  const auto downloads=isV2?field():line;
  if(!catalogRankingId(id)||!number(score,row.score)||!number(votes,row.votes)||!number(downloads,row.downloads)||(isV2&&!number(line,row.comments))||
     (row.votes?(row.score<50||row.score>500):row.score!=0)||(!row.votes&&!row.downloads&&!row.comments))return false;
  if(!parsed.emplace(std::string(id),row).second)return false;
 }
 out=std::move(parsed);if(summary)*summary=isV2;return true;
}
inline const CatalogRankRow* findCatalogRankRow(const CatalogRankings& data,std::string_view id){
 const auto it=data.find(id);return it==data.end()?nullptr:&it->second;
}
inline CatalogRankRow rankingRow(const CatalogRankings& data,std::string_view id){
 const auto* row=findCatalogRankRow(data,id);return row?*row:CatalogRankRow{};
}
}
