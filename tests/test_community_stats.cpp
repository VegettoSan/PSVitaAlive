#include "network/community_stats.hpp"
#include "network/community_comments.hpp"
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
 CommunityPage page;
 const std::string roots=R"({"app_id":"test","items":[{"id":"root","author":"Ve 🎮","body":"Hola \uD83C\uDFAE\nLínea y \"comillas\"","created_at":1796366792,"reply_count":2}],"next_cursor":"AB_cd-1"})";
 assert(parseCommunityPage(roots,"test",false,page)&&page.valid&&page.size==1&&page.next=="AB_cd-1");
 assert(page.items[0].body=="Hola 🎮\nLínea y \"comillas\""&&page.items[0].replies==2);
 assert(!parseCommunityPage(roots,"other",false,page));
 assert(!parseCommunityPage(roots,"test",true,page));
 assert(!parseCommunityPage(roots+"!","test",false,page));
 assert(!parseCommunityPage(std::string(CommunityPageBytes+1,'x'),"test",false,page));
 assert(!parseCommunityPage(R"({"app_id":"test","items":[],"next_cursor":"x"})","test",false,page));
 assert(!parseCommunityPage(R"({"app_id":"test","items":[],"next_cursor":null,"next_cursor":null})","test",false,page));
 assert(!parseCommunityPage(R"({"root_id":"test","items":[{"id":"r","author":"Demo","body":"\uD800","created_at":1}],"next_cursor":null})","test",true,page));
 assert(parseCommunityPage(R"({"root_id":"root","items":[{"id":"a","author":"A\nB","body":"Second line\nAgain","created_at":1}],"next_cursor":null})","root",true,page));
 assert(page.size==1&&page.items[0].author=="A B"&&page.next.empty());
 assert(parseCommunityPage(R"({"app_id":"test","items":[],"next_cursor":null})","test",false,page)&&page.valid&&page.size==0);
}
