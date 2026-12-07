#include "ui/community_catalog_identity.hpp"
#include "network/community_stage.hpp"
#include "network/community_stats.hpp"
#include "network/community_ranking_cache.hpp"
#include "network/community_beta_profile.hpp"
#include "network/community_comments.hpp"
#include "network/community_stage.hpp"
#include "network/community_sticker_manifest.hpp"
#include "ui/community_comment_layout.hpp"
#include "ui/community_comment_feed.hpp"
#include <cassert>
#include "ui/catalog_sort_order.hpp"
using namespace psvitaalive;

static void testContinuousComments(){
    static_assert(communityGuestPageSize(true,false)==CommunityPageSize);
    static_assert(communityGuestPageSize(true,true)==4);
    static_assert(communityGuestPageSize(false,false)==4);
    ui::CommunityCommentFeed feed;
    CommunityPage page;
    page.valid=true;page.size=2;page.totalKnown=true;page.total=12;
    page.items[0].id="one";page.items[1].id="two";page.next="cursor_two";
    assert(!feed.append(page,"unexpected",100));
    assert(feed.append(page,"",100));
    assert(feed.valid&&feed.size==2&&feed.lastCursor.empty()&&feed.next=="cursor_two");
    assert(!feed.append(page,"",200));
    assert(!feed.append(CommunityPage{},"cursor_two",200));
    assert(feed.next=="cursor_two"&&feed.size==2); // failed read leaves cards usable
    page.items[0].id="two";page.items[1].id="three";page.next="cursor_three";page.totalKnown=false;
    assert(feed.append(page,"cursor_two",300));
    assert(feed.size==3&&feed.items[2].id=="three"&&feed.total==12);
    assert(feed.enteredAt[0]==100&&feed.enteredAt[1]==100&&feed.enteredAt[2]==300);
    page.items[0].id="four";page.size=1;page.next="cursor_two";
    assert(feed.append(page,"cursor_three",400));
    assert(feed.size==4&&feed.lastCursor=="cursor_three"&&feed.next.empty()); // server cursor loop
}

static void testReplyNotices(){
  using namespace psvitaalive;
  const std::string comment="comment-"+std::string(64,'b');
  const std::string prefix=R"({"display_name":"Reader","comments_count":7,"rated_apps_count":2)";
  const std::string row="{\"app_id\":\"psvita.PCSE00001\",\"comment_id\":\""+comment+
    "\",\"author_name\":\"Player\",\"count\":2}";
  const std::string inner=R"(,"reply_notifications":{"account_id":"account-demo","cursor":"25","more":false,"items":[)";
  beta_profile::Activity profile;
  reply_notices::Batch notices;
  assert(beta_profile::activity(prefix+"}",profile,&notices)&&profile.valid&&!notices.valid);
  assert(beta_profile::activity(prefix+inner+row+"]}}",profile,&notices));
  assert(profile.comments==7&&notices.valid&&notices.cursor=="25"&&notices.unread()==2);
  assert(notices.items[0].app=="psvita.PCSE00001"&&notices.items[0].comment==comment);
  notices.items[0].opened=true;assert(notices.unread()==0);
  assert(!beta_profile::activity(prefix+inner+row+"]}}",profile));  // old caller contract unchanged
  assert(!beta_profile::activity(prefix+inner+row+","+row+"]}}",profile,&notices));
  const auto shared=prefix+inner+row+"],";
  assert(beta_profile::activity(shared+R"("protocol":2,"seen_cursor":"20"}})",profile,&notices));
  assert(notices.sharedSeen&&notices.seenCursor=="20"&&notices.unread()==2);
  assert(!beta_profile::activity(shared+R"("protocol":2,"seen_cursor":"30"}})",profile,&notices));
  assert(!beta_profile::activity(shared+R"("seen_cursor":"20"}})",profile,&notices));
  assert(!beta_profile::activity(shared+R"("protocol":3,"seen_cursor":"20"}})",profile,&notices));
  assert(reply_notices::parseCursorRecord("account-demo\n123\n").value=="123");
  assert(reply_notices::parseCursorRecord("account-demo\n0123\n").value.empty());
  assert(reply_notices::parseCursorRecord("account\r-demo\n10\n").account.empty());
  assert(!reply_notices::cursor("9007199254740992"));
  assert(!reply_notices::appId("../untrusted")&&!reply_notices::appId("x\rheader"));
  CommunityPage longThread;
  longThread.valid=true;longThread.size=10;longThread.next="latest_reply";
  assert(!reply_notices::reachedReplyNoticeEnd(longThread));
  longThread.size=1;longThread.next.clear();
  assert(reply_notices::reachedReplyNoticeEnd(longThread));
  longThread.size=0;
  assert(!reply_notices::reachedReplyNoticeEnd(longThread));
  reply_notices::Batch window;
  window.valid=window.sharedSeen=window.more=true;
  window.cursor="20";window.seenCursor="0";
  assert(!reply_notices::nextSeenWindowReady(window));
  window.seenCursor="20";
  assert(reply_notices::nextSeenWindowReady(window));
  window.more=false;
  assert(!reply_notices::nextSeenWindowReady(window));
}

int main(){
 testContinuousComments();
  testReplyNotices();
 {
    std::string payload;
    assert(!psvitaalive::accountCommentPayload(" ",false,payload));
    assert(psvitaalive::accountCommentPayload("",true,payload) && payload==R"({"body":""})");
    assert(psvitaalive::accountCommentPayload("Hola",false,payload));
    assert(psvitaalive::accountCommentPayload("Hola",true,payload));
    psvitaalive::CommunityPage page;
    assert(psvitaalive::parseCommunityPage(R"({"app_id":"test","items":[{"id":"comment-1","author":"Test","body":"","created_at":1,"reply_count":0,"sticker_id":"vita_ok"}],"next_cursor":null})","test",false,page));
    assert(page.items[0].body.empty() && page.items[0].stickerId=="vita_ok");
    assert(!psvitaalive::parseCommunityPage(R"({"app_id":"test","items":[{"id":"comment-1","author":"Test","body":"","created_at":1,"reply_count":0}],"next_cursor":null})","test",false,page));
 }

 CatalogRankings rankings;
 assert(parseCatalogRankings("PSVA-RANKINGS-1\nabc\t450\t2\t0\nother\t0\t0\t4\n",rankings));
 assert(rankingRow(rankings,"abc").score==450&&rankingRow(rankings,"missing").votes==0);
 assert(!parseCatalogRankings("PSVA-RANKINGS-1\nabc\t450\t0\t1\n",rankings));
 assert(rankings.size()==2);
 assert(!parseCatalogRankings("PSVA-RANKINGS-1\nabc\t450\t1\t0\nabc\t400\t2\t0\n",rankings));
 assert(ui::catalogRankCompare(ui::CatalogOrder::Rated,findCatalogRankRow(rankings,"abc"),findCatalogRankRow(rankings,"other"),false)>0);
 assert(ui::catalogRankCompare(ui::CatalogOrder::Downloads,findCatalogRankRow(rankings,"abc"),findCatalogRankRow(rankings,"other"),false)<0);
 {
  CatalogRankings aggregate;
  bool v2=false;
  assert(parseCatalogRankings("PSVA-RANKINGS-2\npsvita.game\t0\t0\t0\t2\npsp.game\t483\t3\t1\t7\n",aggregate,&v2));
  assert(v2&&aggregate.size()==2&&rankingRow(aggregate,"psvita.game").comments==2);
  assert(rankingRow(aggregate,"psp.game").score==483);
  assert(!parseCatalogRankings("PSVA-RANKINGS-2\nabc\t0\t0\t0\t0\n",aggregate,&v2));
  assert(!parseCatalogRankings("PSVA-RANKINGS-2\nabc\t450\t2\t0\n",aggregate,&v2));
  assert(v2&&aggregate.size()==2); // a malformed feed never replaces local data
  assert(parseCatalogRankings("PSVA-RANKINGS-1\nabc\t450\t2\t0\n",aggregate,&v2)&&!v2);
  unsigned count=0;
  assert(beta_profile::commentReceiptCount(R"({"id":"comment-abc","created":false,"comments_count":6})",count)&&count==6);
  assert(!beta_profile::commentReceiptCount(R"({"id":"comment-abc","created":true})",count));
  assert(!beta_profile::commentReceiptCount(R"({"id":"comment-abc","created":true,"comments_count":4294967296})",count));
  CommunityStats accepted;
  const std::string receipt=R"({"score":4.5,"id":"psp.game","downloads_completed":1,"comments_count":7,"ratings_count":3,"average_rating":4.83,"rating_histogram":[0,0,0,0,3],"rating_histogram_half":[0,0,0,0,0,0,0,0,1,2],"my_rating":4.5})";
  assert(parseCommunityStats(receipt,"psp.game",accepted)&&accepted.myRatingTicks==9&&accepted.votes==3&&accepted.comments==7);
  assert(!parseCommunityStats(receipt,"psvita.game",accepted));
 }
 {
  CatalogRankings cached;
  uint64_t stamp=0;
  const std::string header="PSVA-PUBLIC-SUMMARY-1\nhttps://temp.example\n1700000000\n";
  assert(parseRankingCache(header+"PSVA-RANKINGS-2\nexample\t450\t2\t3\t4\n","https://temp.example",cached,stamp));
  assert(stamp==1700000000&&rankingRow(cached,"example").comments==4);
  assert(rankingCacheFresh(stamp,stamp+299,false));
  assert(!rankingCacheFresh(stamp,stamp+300,false));
  assert(!rankingCacheFresh(stamp,stamp-1,false));
  assert(!rankingCacheFresh(stamp,stamp,true));
  assert(!parseRankingCache(header+"PSVA-RANKINGS-1\nexample\t450\t2\t3\n","https://temp.example",cached,stamp));
  assert(!parseRankingCache(header+"PSVA-RANKINGS-2\n","https://other.example",cached,stamp));
  assert(!parseRankingCache(header+"PSVA-RANKINGS-2\nexample\t450\t2\t3","https://temp.example",cached,stamp));
  assert(rankingRow(cached,"example").downloads==3);
 }
 {
  using namespace psvitaalive::reply_notices;
  const auto c1="comment-"+std::string(64,'a'),c2="comment-"+std::string(64,'b');
  History history{{{"first",c1,"Known reader",2,true},"12"}};
  const auto saved=encodeHistory(history);
  History restored;
  assert(!saved.empty()&&decodeHistory(saved,restored)&&restored.size()==1&&restored[0].item.opened);
  assert(!decodeHistory(saved+"13\t../escape\t"+c2+"\tKnown reader\t1\t0\n",restored));
  Batch replay;replay.cursor="12";replay.items={{"first",c1,"Known reader",2,false}};
  mergeHistory(restored,replay,"0");
  assert(replay.unread()==0&&restored.size()==1);
  Batch newer;newer.cursor="13";newer.items={{"first",c1,"Known reader",1,false},
                                             {"second",c2,"New name",1,false}};
  mergeHistory(restored,newer,"12");
  assert(newer.unread()==2&&restored.size()==2&&!restored[0].item.opened);
  Batch empty;empty.cursor="13";
  mergeHistory(restored,empty,"13");
  assert(restored.size()==2&&restored[0].item.opened&&restored[1].item.opened);
  Batch crowded;crowded.cursor="14";
  for(unsigned i=0;i<limit;++i)crowded.items.push_back({"current","new-"+std::to_string(i),"Reader",1,false});
  mergeHistory(restored,crowded,"13");
  assert(restored.size()==limit&&crowded.unread()==limit);
 }
 using ui::CatalogOrder;
 const CatalogRankRow unrated{0,0,9,7},zeroCounts{410,3,0,0},popular{490,5,12,20},equalMoreVotes{490,9,12,20};
 assert(ui::catalogRankCompare(CatalogOrder::RatedAsc,&zeroCounts,&popular,true)>0);
 assert(ui::catalogRankCompare(CatalogOrder::RatedAsc,&zeroCounts,&unrated,true)>0);
 for(const auto order:{CatalogOrder::Rated,CatalogOrder::RatedAsc})
  assert(ui::catalogRankCompare(order,&equalMoreVotes,&popular,true)>0);
 for(const auto order:{CatalogOrder::Rated,CatalogOrder::RatedAsc,CatalogOrder::Downloads,CatalogOrder::DownloadsAsc,CatalogOrder::Comments,CatalogOrder::CommentsAsc}){
  assert(ui::catalogRankCompare(order,&popular,nullptr,true)>0);
  assert(ui::catalogRankCompare(order,nullptr,&popular,true)<0);
 }
 assert(ui::catalogRankCompare(CatalogOrder::DownloadsAsc,&zeroCounts,&popular,true)>0);
 assert(ui::catalogRankCompare(CatalogOrder::DownloadsAsc,&zeroCounts,&popular,false)<0);
 assert(ui::catalogRankCompare(CatalogOrder::CommentsAsc,&zeroCounts,&popular,true)>0);
 assert(ui::catalogRankCompare(CatalogOrder::Comments,&popular,&unrated,true)>0);
 assert(ui::catalogRankCompare(CatalogOrder::Comments,&popular,&unrated,false)==0);
 assert(!ui::catalogRankOrderAvailable(CatalogOrder::Comments,false,true,true));
 assert(!ui::catalogRankOrderAvailable(CatalogOrder::Comments,true,false,true));
 assert(!ui::catalogRankOrderAvailable(CatalogOrder::DownloadsAsc,true,false,false));
 assert(ui::catalogRankOrderAvailable(CatalogOrder::DownloadsAsc,true,false,true));
 assert(ui::catalogRankOrderAvailable(CatalogOrder::Comments,true,true,false));
 std::string orderKey;
 assert(ui::writeCommunityCatalogKey(ui::CatalogType::VitaGames,"same-id",orderKey)&&orderKey=="psvita.same-id");
 assert(ui::writeCommunityCatalogKey(ui::CatalogType::Homebrew,"same-id",orderKey)&&orderKey=="same-id");
 assert(!ui::writeCommunityCatalogKey(ui::CatalogType::PspGames,"bad/id",orderKey));
 assert(ui::toggleCatalogOrder(CatalogOrder::Rated,CatalogOrder::Rated,CatalogOrder::Default)==CatalogOrder::Default);
 assert(ui::toggleCatalogOrder(CatalogOrder::Rated,CatalogOrder::AZ,CatalogOrder::Rated)==CatalogOrder::Default);
 assert(ui::toggleCatalogOrder(CatalogOrder::Downloads,CatalogOrder::Rated,CatalogOrder::Default)==CatalogOrder::Downloads);
 assert(ui::toggleCatalogOrder(CatalogOrder::Default,CatalogOrder::Rated,CatalogOrder::Default)==CatalogOrder::Default);
 assert(ui::catalogNameCompare("App","apple")<0&&ui::catalogNameCompare("aPP","app")==0);
 const std::string digest(64,'a');
 assert(comment_detail::replyParentId("",true)&&comment_detail::replyParentId("",false));
 assert(comment_detail::replyParentId("comment-"+digest,true));
 assert(comment_detail::replyParentId("beta-"+digest,false));
 assert(!comment_detail::replyParentId("comment-"+digest,false));
 assert(!comment_detail::replyParentId("beta-"+digest,true));
 assert(!comment_detail::replyParentId("comment-"+digest+"0",true));
 assert(!comment_detail::replyParentId("comment-"+std::string(64,'A'),true));
 assert(!comment_detail::replyParentId("comment-"+std::string(64,'"'),true));
 {
  CommunityPublicStatsCache cache;
  CommunityStats histogram;histogram.valid=true;histogram.halfHistogramKnown=true;
  histogram.halfHistogram[8]=2;histogram.votes=2;histogram.average=4.5;
  cache.remember("psp.first",histogram);
  const auto reused=cache.get("psp.first");
  assert(reused.valid&&reused.halfHistogram[8]==2&&reused.average==4.5);
  assert(!cache.get("psvita.first").valid);
  histogram.myRatingTicks=9;
  cache.remember("private",histogram);
  cache.remember("psp.first",histogram);
  assert(!cache.get("private").valid&&cache.get("psp.first").myRatingTicks==0);
  cache.confirmedDownload("psp.first",35);
  cache.confirmedCommentCount("psp.first",4);
  assert(cache.get("psp.first").downloads==35&&cache.get("psp.first").comments==4);
  cache.forget("psp.first");
  assert(!cache.get("psp.first").valid);
  CommunityStatsCache<true> account;
  account.remember("psp.first",histogram);
  assert(account.get("psp.first").myRatingTicks==9);
  account.clear();
  assert(!account.get("psp.first").valid);
  histogram.myRatingTicks=0;
  for(int i=0;i<65;++i)cache.remember("bounded-"+std::to_string(i),histogram);
  assert(!cache.get("bounded-0").valid&&cache.get("bounded-64").valid);
  assert(!cancelCommunityReadOnSelection(false,false,true,true));
  assert(cancelCommunityReadOnSelection(false,false,true,false));
  assert(cancelCommunityReadOnSelection(false,false,false,true));
  assert(!cancelCommunityReadOnSelection(true,false,false,false));
  assert(!cancelCommunityReadOnSelection(false,true,false,false));
 }
 {
  CommunityCommentCache pages;
  CommunityPage empty;empty.valid=true;empty.totalKnown=true;
  CommunityPage page=empty;page.size=1;page.total=20;page.next="page_2";page.items[0].body="written";
  pages.remember("app","app","",false,false,empty);
  pages.remember("app","app","",false,true,page);
  pages.remember("app","app","page_2",false,true,empty);
  pages.remember("app","root","",true,true,page);
  pages.remember("other","other","",false,true,empty);
  assert(pages.get("app","app","",false,false)->size==0);
  assert(pages.get("app","app","",false,true)->next=="page_2");
  assert(pages.get("app","app","page_2",false,true)->size==0);
  assert(pages.get("app","root","",true,true)->items[0].body=="written");
  assert(!pages.get("other","root","",true,true));
  assert(!pages.get("app","root","",false,true));
  pages.forget("app");
  assert(!pages.get("app","app","",false,true)&&!pages.get("app","root","",true,true));
  assert(pages.get("other","other","",false,true));
  pages.remember("app","app","",false,false,empty);
  pages.clearAccount();
  assert(!pages.get("other","other","",false,true)&&pages.get("app","app","",false,false));
  pages.remember("bad","bad","",false,false,CommunityPage{});
  assert(!pages.get("bad","bad","",false,false));
  for(int i=0;i<47;++i){auto cursor=std::to_string(i);pages.remember("pages","pages",cursor,false,false,page);}
  assert(pages.get("app","app","",false,false)); // Touch the oldest.
  pages.remember("overflow","overflow","",false,false,empty);
  assert(pages.get("app","app","",false,false)&&!pages.get("pages","pages","0",false,false));
 }
 {
  CatalogSummaryRefresh update;
  assert(!update.ready(99999999)); // No refresh merely because time passed.
  update.change(10);
  assert(!update.ready(2000009));
  update.change(20); // Nearby confirmations coalesce.
  assert(!update.ready(2000010)&&update.ready(2000020));
  update.consume();
  assert(!update.ready(99999999));
  CatalogRankRow snapshot{400,4,14,3};
  mergeConfirmedRankRow(snapshot,{450,4,15,4,true});
  assert(snapshot.score==450&&snapshot.downloads==15&&snapshot.comments==4);
  snapshot={500,7,25,6};
  mergeConfirmedRankRow(snapshot,{450,4,15,4,true});
  assert(snapshot.score==500&&snapshot.downloads==25&&snapshot.comments==6);
 }
 CommunityCatalogFactsCache grid;
 CommunityStats summary;
 assert(grid.get("one",5).downloads==0&&!grid.fresh("one",5));
 grid.remember("one",summary,5);
 summary.valid=true;summary.downloads=12;summary.average=4.5;
 grid.remember("one",summary,6);
 assert(grid.get("one",6).downloads==12&&grid.get("one",6).average==0);
 summary.votes=2;grid.remember("one",summary,7);
 assert(grid.get("one",7).average==4.5&&grid.get("two",7).average==0);
 grid.confirmedDownload("one",13,8);
 assert(grid.get("one",8).downloads==13&&grid.get("one",8).average==4.5);
 assert(grid.get("one",300000008).downloads==0&&grid.get("one",300000008).average==0);
 summary.downloads=summary.votes=0;
 grid.remember("one",summary,9);
 assert(grid.get("one",9).downloads==0&&grid.get("one",9).average==0&&grid.fresh("one",9));
 assert(!grid.fresh("one",300000009));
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
 {
  assert(!retainedCommunityTotal(page,page.next)); // Server omitted an exact total.
  auto exact=page;exact.totalKnown=true;exact.total=31;
  assert(retainedCommunityTotal(exact,page.next)==31);
  assert(!retainedCommunityTotal(exact,"")); // First page / new scope always recounts.
  restoreCommunityTotal(page,0);assert(!page.totalKnown); // Stale inconsistent count.
  restoreCommunityTotal(page,retainedCommunityTotal(exact,page.next));
  assert(page.totalKnown&&page.total==31);
  restoreCommunityTotal(exact,28);
  assert(exact.total==31); // Never override a freshly returned total.
 }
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
 namespace sc=psvitaalive::community_stickers;
 sc::Manifest manifest;
 assert(sc::parse(R"({"version":1,"enabled":false,"stickers":[]})",manifest)&&manifest.ready&&!manifest.enabled);
 assert(sc::parse(R"({"version":1,"enabled":true,"stickers":[
    {"id":"welcome","lang":"all","label":"Welcome","image":"community/stickers/welcome.png","thumbnail":"community/stickers/welcome-128.png"},
    {"id":"hola","lang":"es","label":"¡Hola!","image":"community/stickers/hola.png","thumbnail":"community/stickers/hola-128.png"},
    {"id":"retired","lang":"all","label":"Old","image":"community/stickers/old.png","thumbnail":"community/stickers/old-128.png","retired":true}
 ]})",manifest)&&manifest.enabled&&manifest.get("retired")->retired);
 assert(!sc::parse(R"({"version":1,"enabled":true,"enabled":false,"stickers":[]})",manifest));
 assert(sc::normalizedUrl("community/stickers/../bad.png").empty());
 assert(sc::normalizedUrl("https://other.example/PSVitaAlive/community/stickers/hola.png").empty());
 assert(sc::normalizedUrl("community/stickers/%2E.png").empty());
 assert(sc::normalizedUrl("community/stickers/hola.png?token").empty());
 assert(sc::normalizedUrl("community/stickers/hola.png")==manifest.get("hola")->image);
 std::vector<sc::Entry> stickerSnapshot;
 sc::appendForSelector(stickerSnapshot,manifest,"en");
 assert(stickerSnapshot.size()==1&&stickerSnapshot[0].id=="welcome");
 std::swap(manifest.entries[0],manifest.entries[1]);
 sc::appendForSelector(stickerSnapshot,manifest,"es");
 assert(stickerSnapshot.size()==2&&stickerSnapshot[0].id=="welcome"&&stickerSnapshot[1].id=="hola");
 assert(parseCommunityPage(R"({"root_id":"r","items":[{"id":"a","author":"A","body":"B","created_at":1,"sticker_id":"hola"}],"next_cursor":null})","r",true,page));
 assert(page.items[0].stickerId=="hola");
 assert(parseCommunityPage(R"({"app_id":"app","items":[{"id":"a","author":"A","body":"B","created_at":1,"reply_count":0,"sticker_id":null}],"next_cursor":null})","app",false,page));
 assert(page.items[0].stickerId.empty());
 assert(!parseCommunityPage(R"({"root_id":"r","items":[{"id":"a","author":"A","body":"B","created_at":1,"sticker_id":"../hola"}],"next_cursor":null})","r",true,page));
 using psvitaalive::ui::CatalogType;
 using psvitaalive::ui::communityCatalogKey;
 assert(communityCatalogKey(CatalogType::Homebrew,"game")=="game");
 assert(communityCatalogKey(CatalogType::VitaGames,"game")=="psvita.game");
 assert(communityCatalogKey(CatalogType::PspGames,"game")=="psp.game");
 assert(communityCatalogKey(CatalogType::Ps1Games,"game")=="ps1.game");
 assert(communityCatalogKey(CatalogType::PspGames,"../wrong").empty());
 assert(communityCatalogKey(CatalogType::VitaGames,std::string(126,'a')).empty());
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
 assert(cc::threadRoom(false,false)==34);
 assert(cc::threadRoom(true,false)==0&&cc::threadRoom(false,true)==0);
 for(int pitch:{21,25,37}) {
  const int pillTop=cc::cardHeight(2,3,pitch)+cc::threadRoom(false,false)-cc::threadPillInset-cc::threadPillHeight;
  assert(pillTop>5*pitch+4);
 }
 assert(cc::cardHeight(1,3,cc::linePitch(150))>cc::cardHeight(1,3,cc::linePitch(100)));
 assert(cc::viewTop(true)>cc::viewTop(false));
 assert(cc::viewHeight(false)==290&&cc::viewHeight(true)==234);
 assert(cc::hitTab(cc::commentsX,cc::tabY)==0&&cc::hitTab(cc::ratingsX,cc::tabY)==1);
 assert(cc::hitTab(880,cc::tabY)==-1&&cc::hitTab(cc::commentsX,cc::top)==-1);
 assert(cc::viewHeight(true)<cc::viewHeight(false));
 assert(cc::limit(999,444,cc::viewHeight(true))==444-cc::viewHeight(true));
 assert(cc::reveal(0,100,340,700,cc::viewHeight(true))==100);
}
