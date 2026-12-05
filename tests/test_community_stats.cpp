#include "network/community_stats.hpp"
#include "network/community_comments.hpp"
#include "network/community_stage.hpp"
#include "ui/community_comment_layout.hpp"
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
 const std::string half=R"({"id":"app","downloads_completed":3,"comments_count":0,"ratings_count":2,"average_rating":0.75,"rating_histogram":[2,0,0,0,0],"rating_histogram_half":[1,1,0,0,0,0,0,0,0,0],"my_rating":0.5})";
 assert(parseCommunityStats(half,"app",s)&&s.halfHistogramKnown&&s.halfHistogram[0]==1&&s.myRatingTicks==1&&s.average==0.75);
 const std::string grouped=R"({"id":"app","downloads_completed":0,"comments_count":0,"ratings_count":2,"average_rating":3.75,"rating_histogram":[0,0,0,2,0],"rating_histogram_half":[0,0,0,0,0,0,1,1,0,0],"my_rating":3.5})";
 assert(parseCommunityStats(grouped,"app",s)&&s.histogram[3]==2&&s.average==3.75&&s.myRatingTicks==7);
 assert(parseCommunityStats(R"({"id":"app","downloads_completed":3,"comments_count":0,"ratings_count":0,"average_rating":null,"rating_histogram":[0,0,0,0,0],"rating_histogram_half":[0,0,0,0,0,0,0,0,0,0],"my_rating":null})","app",s)&&s.halfHistogramKnown&&s.myRatingTicks==0);
 assert(!parseCommunityStats(R"({"id":"app","downloads_completed":3,"comments_count":0,"ratings_count":1,"average_rating":3.5,"rating_histogram":[0,0,0,1,0],"rating_histogram_half":[0,0,0,0,0,1,0,0,0,0],"my_rating":3.5})","app",s));
 assert(!parseCommunityStats(R"({"id":"app","downloads_completed":3,"comments_count":0,"ratings_count":1,"average_rating":3.5,"rating_histogram":[0,0,0,1,0],"rating_histogram_half":[0,0,0,0,0,0,1,0,0,0],"my_rating":3.25})","app",s));
 CommunityPage page;
 const std::string roots=R"({"app_id":"test","items":[{"id":"root","author":"Ve 🎮","body":"Hola \uD83C\uDFAE\nLínea y \"comillas\"","created_at":1796366792,"reply_count":2}],"next_cursor":"AB_cd-1"})";
 assert(parseCommunityPage(roots,"test",false,page)&&page.valid&&page.size==1&&page.next=="AB_cd-1");
 assert(page.items[0].body=="Hola 🎮\nLínea y \"comillas\""&&page.items[0].replies==2);
 assert(communityCommentDate(page.items[0].createdAt)=="2026-12-04"&&page.items[0].rating==0);
 assert(communityCommentDate(0).empty()&&communityCommentDate(UINT64_MAX).empty());
 assert(parseCommunityPage(R"({"root_id":"id","items":[{"id":"a","author":"A","body":"Reply","created_at":1,"author_rating":5}],"next_cursor":null})","id",true,page));
 assert(page.items[0].rating==5&&communityCommentDate(page.items[0].createdAt)=="1970-01-01");
 assert(parseCommunityPage(R"({"root_id":"id","items":[{"id":"a","author":"A","body":"Reply","created_at":1,"author_rating":3.5}],"next_cursor":null})","id",true,page));
 assert(page.items[0].rating==3.5);
 assert(!parseCommunityPage(R"({"root_id":"id","items":[{"id":"a","author":"A","body":"Reply","created_at":1,"author_rating":3.25}],"next_cursor":null})","id",true,page));
 assert(!parseCommunityPage(R"({"root_id":"id","items":[{"id":"a","author":"A","body":"Reply","created_at":1,"author_rating":6}],"next_cursor":null})","id",true,page));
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
 std::string code="mw4he5rcnz4wqs2d";
 assert(normalizeStageCode(code)&&code=="MW4HE5RCNZ4WQS2D");
 clearStageCode(code);assert(code.empty());
 code="MW4HE5RCNZ4WQS21";assert(!normalizeStageCode(code));
 std::string payload;
 assert(stageCommentPayload("reply \"🎮\"\nline",payload)&&payload=="{\"body\":\"reply \\\"🎮\\\"\\nline\"}");
 assert(!stageCommentPayload(std::string(181,'z'),payload));
 assert(stageCommentPayload(std::string(500,'z'),payload,betaCommentMaxCharacters));
 assert(!stageCommentPayload(std::string(501,'z'),payload,betaCommentMaxCharacters));
 assert(!stageCommentPayload(" \n\t ",payload,betaCommentMaxCharacters));
 assert(!stageCommentPayload(std::string("x\0x",3),payload));
 assert(parseCommunityPage(R"({"app_id":"test","items":[],"next_cursor":null,"total_count":15})","test",false,page)&&page.totalKnown&&page.total==15);
 assert(!parseCommunityPage(R"({"app_id":"test","items":[],"next_cursor":null,"total_count":4294967296})","test",false,page));
 namespace cc=psvitaalive::ui::community_cards;
 assert(cc::pageCount(4,10)==1&&cc::pageCount(15,10)==2&&cc::pageCount(20,10)==2&&cc::pageCount(30,10)==3);
 float scroll=cc::animate(0,100,16666);
 assert(scroll>0&&scroll<100);
 for(int i=0;i<45;i++)scroll=cc::animate(scroll,100,16666);
 assert(scroll==100);
 assert(cc::animate(100,0,16666)<100);
 auto measure=[](const std::string& value){int size=0;for(unsigned char c:value)if((c&0xc0)!=0x80)++size;return size;};
 assert((cc::wrap("猫猫猫猫猫\n\nHola prueba",3,measure)==std::vector<std::string>{"猫猫猫","猫猫","","Hol","a","pru","eba"}));
 assert((cc::wrap("Dos palabras",5,measure)==std::vector<std::string>{"Dos","palab","ras"}));
 assert(cc::cardHeight(1,7,31)>cc::cardHeight(1,1,31));
 assert(cc::cardHeight(1,3,cc::linePitch(150))>cc::cardHeight(1,3,cc::linePitch(100)));
 assert(cc::viewTop(true)>cc::viewTop(false));
 assert(cc::viewHeight(true)<cc::viewHeight(false));
 assert(cc::limit(999,444,cc::viewHeight(true))==444-cc::viewHeight(true));
 assert(cc::reveal(0,100,340,700,cc::viewHeight(true))==100);
}
