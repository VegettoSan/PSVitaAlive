#include "network/community_stats.hpp"
#include <cstdlib>
#include <cmath>
#include <map>
namespace psvitaalive {
bool parseCommunityStats(const std::string& s,const std::string& id,CommunityStats& out){
 if(s.size()>4096)return false;
 size_t p=0;
 auto ws=[&](){while(p<s.size()&&(s[p]==' '||s[p]=='\r'||s[p]=='\n'||s[p]=='\t'))++p;};
 auto take=[&](char c){ws();if(p>=s.size()||s[p]!=c)return false;++p;return true;};
 auto str=[&](std::string& v){if(!take('"'))return false;while(p<s.size()&&s[p]!='"'){unsigned char c=s[p++];if(c<32||c=='\\')return false;v+=char(c);}if(p>=s.size())return false;++p;return true;};
 auto num=[&](double& v){ws();size_t a=p;if(p>=s.size()||s[p]<'0'||s[p]>'9')return false;if(s[p]=='0')++p;else while(p<s.size()&&s[p]>='0'&&s[p]<='9')++p;
  if(p<s.size()&&s[p]=='.'){++p;size_t q=p;while(p<s.size()&&s[p]>='0'&&s[p]<='9')++p;if(p==q)return false;}
  v=std::strtod(s.substr(a,p-a).c_str(),nullptr);return std::isfinite(v)&&v<=4294967295.0;};
 auto whole=[](double v){return v==std::floor(v);};
 if(!take('{'))return false;
 std::map<std::string,bool> seen;std::string got;CommunityStats t;bool nil=false;
 for(int i=0;i<24;++i){
  std::string k;if(!str(k)||!take(':')||!seen.emplace(k,true).second)return false;ws();
  auto arrayCounts=[&](auto& counts){
   if(!take('['))return false;
   for(size_t j=0;j<counts.size();++j){
    double v;if(!num(v)||!whole(v))return false;
    counts[j]=static_cast<unsigned>(v);
    if(j+1<counts.size()&&!take(','))return false;
   }
   return take(']');
  };
  if(k=="id"){if(!str(got))return false;}
  else if(k=="rating_histogram"){if(!arrayCounts(t.histogram))return false;}
  else if(k=="rating_histogram_half"){if(!arrayCounts(t.halfHistogram))return false;t.halfHistogramKnown=true;}
  else if(k=="score"){double v;if(!num(v)||v<0.5||v>5||!whole(v*2))return false;}
  else if(k=="my_rating"){
   if(s.compare(p,4,"null")==0)p+=4;
   else{double v;if(!num(v)||v<0.5||v>5||!whole(v*2))return false;t.myRatingTicks=static_cast<unsigned>(v*2);}
  }
  else if(k=="average_rating"&&s.compare(p,4,"null")==0){p+=4;nil=true;}
  else{double v;if(!num(v))return false;if(k=="average_rating"){if(v<0.5||v>5)return false;t.average=v;}else{if(!whole(v))return false;if(k=="downloads_completed")t.downloads=static_cast<unsigned>(v);if(k=="comments_count")t.comments=static_cast<unsigned>(v);if(k=="ratings_count")t.votes=static_cast<unsigned>(v);}}
  if(take('}')){ws();if(p!=s.size()||got!=id)return false;
   for(const char* key:{"id","downloads_completed","comments_count","ratings_count","average_rating","rating_histogram"})if(!seen.count(key))return false;
   uint64_t sum=0;for(auto n:t.histogram)sum+=n;if(sum!=t.votes||nil!=(t.votes==0))return false;
   if(t.average>0&&t.average<1&&!t.halfHistogramKnown)return false;
   if(t.halfHistogramKnown)for(size_t j=0;j<t.histogram.size();++j)
    if(static_cast<uint64_t>(t.halfHistogram[j*2])+t.halfHistogram[j*2+1]!=t.histogram[j])return false;
   t.valid=true;out=t;return true;}
  if(!take(','))return false;
 }return false;
}
}
