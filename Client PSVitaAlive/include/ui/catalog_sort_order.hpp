#pragma once
#include "network/community_catalog_rankings.hpp"
#include <string_view>
namespace psvitaalive::ui {
enum class CatalogOrder { Default, AZ, ZA, Rated, RatedAsc, Downloads, DownloadsAsc, Comments, CommentsAsc };
inline bool isRatingOrder(CatalogOrder order){
 return order==CatalogOrder::Rated||order==CatalogOrder::RatedAsc;
}
inline bool isDownloadOrder(CatalogOrder order){
 return order==CatalogOrder::Downloads||order==CatalogOrder::DownloadsAsc;
}
inline bool isCommentOrder(CatalogOrder order){
 return order==CatalogOrder::Comments||order==CatalogOrder::CommentsAsc;
}
inline bool isRankOrder(CatalogOrder order){
 return isRatingOrder(order)||isDownloadOrder(order)||isCommentOrder(order);
}
inline bool catalogRankOrderAvailable(CatalogOrder order,bool snapshotReady,bool summaryV2,bool homebrew){
 return snapshotReady&&(summaryV2||(homebrew&&!isCommentOrder(order)));
}
inline int catalogNameCompare(std::string_view a,std::string_view b){
 const auto fold=[](unsigned char c){return c>='A'&&c<='Z'?c+32:c;};
 for(std::size_t i=0;i<a.size()&&i<b.size();++i){
  const int x=fold(a[i]),y=fold(b[i]);if(x!=y)return x<y?-1:1;
 }
 return (a.size()>b.size())-(a.size()<b.size());
}
inline CatalogOrder toggleCatalogOrder(CatalogOrder requested,CatalogOrder active,CatalogOrder pending){
 return requested==active||requested==pending?CatalogOrder::Default:requested;
}
// Return positive when a sorts before b. Missing metrics come last in
// either direction; V1 never establishes a zero download count or comments.
inline int catalogRankCompare(CatalogOrder order,const CatalogRankRow* a,const CatalogRankRow* b,bool summaryV2){
 if(!isRankOrder(order))return 0;
 const auto known=[&](const CatalogRankRow* row){
  if(!row)return false;
  if(isRatingOrder(order))return row->votes>0;
  if(isDownloadOrder(order))return summaryV2||row->downloads>0;
  return summaryV2;
 };
 const bool aKnown=known(a),bKnown=known(b);
 if(aKnown!=bKnown)return aKnown?1:-1;
 if(!aKnown)return 0;
 const auto value=[&](const CatalogRankRow& row){
  return isRatingOrder(order)?row.score:isDownloadOrder(order)?row.downloads:row.comments;
 };
 const unsigned x=value(*a),y=value(*b);
 const bool ascending=order==CatalogOrder::RatedAsc||order==CatalogOrder::DownloadsAsc||order==CatalogOrder::CommentsAsc;
 if(x!=y)return ((x>y)-(x<y))*(ascending?-1:1);
 // Equal ratings favor the better-supported average in either direction.
 return isRatingOrder(order)?(a->votes>b->votes)-(a->votes<b->votes):0;
}
}
