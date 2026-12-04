#include "network/community_stats.hpp"
#include <cassert>
using namespace psvitaalive;
int main(){
 CommunityStats s;
 const std::string zero=R"({"id":"vitashell","downloads_completed":0,"web_download_clicks":0,"download_requests":0,"update_downloads":0,"game_data_downloads":0,"installations_completed":0,"comments_count":0,"ratings_count":0,"average_rating":null,"rating_histogram":[0,0,0,0,0],"updated_at":0})";
 assert(parseCommunityStats(zero,"vitashell",s)&&s.valid&&s.votes==0&&s.downloads==0);
 assert(!parseCommunityStats(zero,"other",s));
 assert(!parseCommunityStats(zero+"x","vitashell",s));
 const std::string rated=R"({"id":"app","downloads_completed":25,"comments_count":2,"ratings_count":3,"average_rating":4.33,"rating_histogram":[0,0,0,2,1]})";
 assert(parseCommunityStats(rated,"app",s)&&s.votes==3&&s.downloads==25&&s.histogram[3]==2);
 assert(!parseCommunityStats(R"({"id":"app","downloads_completed":0,"comments_count":0,"ratings_count":0,"average_rating":null,"rating_histogram":[0,0,0,0,1]})","app",s));
 assert(!parseCommunityStats(R"({"id":"app","id":"app","downloads_completed":0,"comments_count":0,"ratings_count":0,"average_rating":null,"rating_histogram":[0,0,0,0,0]})","app",s));
 assert(!parseCommunityStats(std::string(4097,'x'),"app",s));
}
