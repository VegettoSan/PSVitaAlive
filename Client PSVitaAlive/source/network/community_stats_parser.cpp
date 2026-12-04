#include "network/community_preview.hpp"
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
  if(k=="id"){if(!str(got))return false;}
  else if(k=="rating_histogram"){if(!take('['))return false;for(int j=0;j<5;++j){double v;if(!num(v)||!whole(v))return false;t.histogram[j]=static_cast<unsigned>(v);if(j<4&&!take(','))return false;}if(!take(']'))return false;}
  else if(k=="average_rating"&&s.compare(p,4,"null")==0){p+=4;nil=true;}
  else{double v;if(!num(v))return false;if(k=="average_rating"){if(v<1||v>5)return false;t.average=v;}else{if(!whole(v))return false;if(k=="downloads_completed")t.downloads=static_cast<unsigned>(v);if(k=="comments_count")t.comments=static_cast<unsigned>(v);if(k=="ratings_count")t.votes=static_cast<unsigned>(v);}}
  if(take('}')){ws();if(p!=s.size()||got!=id)return false;
   for(const char* key:{"id","downloads_completed","comments_count","ratings_count","average_rating","rating_histogram"})if(!seen.count(key))return false;
   uint64_t sum=0;for(auto n:t.histogram)sum+=n;if(sum!=t.votes||nil!=(t.votes==0))return false;t.valid=true;out=t;return true;}
  if(!take(','))return false;
 }return false;
}
}
