#pragma once
#include "network/community_catalog_rankings.hpp"
#include <string_view>
namespace psvitaalive::ui {
enum class CatalogOrder { Default, AZ, ZA, Rated, Downloads };
inline bool isRankOrder(CatalogOrder order){
 return order==CatalogOrder::Rated||order==CatalogOrder::Downloads;
}
inline int catalogNameCompare(std::string_view a,std::string_view b){
 const auto fold=[](unsigned char c){return c>='A'&&c<='Z'?c+32:c;};
 for(std::size_t i=0;i<a.size()&&i<b.size();++i){
  const int x=fold(a[i]),y=fold(b[i]);if(x!=y)return x<y?-1:1;
 }
 return (a.size()>b.size())-(a.size()<b.size());
}
inline bool catalogRankIncludes(CatalogOrder order,CatalogRankRow row){
 if(order==CatalogOrder::Rated)return row.votes>0;
 if(order==CatalogOrder::Downloads)return row.downloads>0;
 return true;
}
inline CatalogOrder toggleCatalogOrder(CatalogOrder requested,CatalogOrder active,CatalogOrder pending){
 return requested==active||requested==pending?CatalogOrder::Default:requested;
}
inline int catalogRankCompare(CatalogOrder order,CatalogRankRow a,CatalogRankRow b){
 if(order==CatalogOrder::Downloads)return (a.downloads>b.downloads)-(a.downloads<b.downloads);
 if(order!=CatalogOrder::Rated)return 0;
 if(a.score!=b.score)return (a.score>b.score)-(a.score<b.score);
 return (a.votes>b.votes)-(a.votes<b.votes);
}
}
