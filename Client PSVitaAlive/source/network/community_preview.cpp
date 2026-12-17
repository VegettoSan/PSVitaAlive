#include "performance_diagnostics.hpp"
#include "network/community_preview.hpp"
#include "diagnostic_logger.hpp"
#include "network/community_stage.hpp"
#include "network/community_session_store.hpp"
#include "network/community_ranking_cache.hpp"
#include "storage/storage_manager.hpp"
#if defined(PSVA_COMMENT_STAGE_ENABLED) || defined(PSVA_COMMUNITY_TRANSPORT_CONFIG)
#include "community_stage_config.hpp"
#else
namespace psvitaalive::stage_config { inline constexpr char origin[]="", ca[]="", betaOrigin[]=""; }
#endif
#include <curl/curl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <ctime>
#include <limits>
#include <openssl/rand.h>
namespace psvitaalive {
namespace {
// Private beta device session in the app's existing data directory.
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
constexpr char betaSessionFile[]="ux0:data/psvitaalive/psva-accounts.session";
constexpr char betaSessionTemp[]="ux0:data/psvitaalive/psva-accounts.tmp";
constexpr std::string_view accountPortalPath="/account/";
constexpr bool candidate=true;
#else
constexpr char betaSessionFile[]="ux0:data/psvitaalive/psva-accounts-beta-v3.session";
constexpr char betaSessionTemp[]="ux0:data/psvitaalive/psva-accounts-beta-v3.tmp";
constexpr std::string_view accountPortalPath="/beta/";
constexpr bool candidate=false;
#endif
bool accountAppScope(const std::string& id){
 return candidate?comment_detail::routeId(id):id=="dragon-ball-tap-battle";
}
constexpr uint32_t ioMissing=0x80010002u,ioExists=0x80010011u;
void removeBetaSession(){
 const auto temp=sceIoRemove(betaSessionTemp);
 const auto file=sceIoRemove(betaSessionFile);
 if(temp>=0||file>=0)sceIoSync("ux0:",0);
}
int readBetaSession(const char* path,beta_session_store::Record& record){
 const auto fd=sceIoOpen(path,SCE_O_RDONLY,0);
 if(fd<0)return fd;
 std::size_t count=0;
 int read=0;
 while(count<record.size()){
  read=sceIoRead(fd,record.data()+count,record.size()-count);
  if(read<=0)break;
  count+=static_cast<std::size_t>(read);
 }
 unsigned char extra=0;
 if(count==record.size())read=sceIoRead(fd,&extra,1);
 const int close=sceIoClose(fd);
 if(read<0||close<0)return read<0?read:close;
 return static_cast<int>(count)+read;
}
bool saveBetaSession(const std::string& token){
 using namespace beta_session_store;
 Record record{};
 if(!encode(token,record)){
  diagnostics::log("[Community Account] invalid session format before saving");
  return false;
 }
 StorageManager storage;
 if(!storage.createDirectories(StorageManager::BASE_DIR)){
  diagnostics::log("[Community Account] save directory unavailable");
  return false;
 }
 auto fail=[](const char* phase,int error){
  sceIoRemove(betaSessionTemp);
  diagnostics::log(std::string("[Community Account] session save ")+phase+"; I/O="+std::to_string(error));
  return false;
 };
 // Match the create mode already used by StorageManager on ux0:.
 // The console rejected the POSIX-style 0600 call with EINVAL before writing.
 const auto fd=sceIoOpen(betaSessionTemp,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0777);
 if(fd<0)return fail("open failed",fd);
 std::size_t count=0;
 int write=0;
 while(count<record.size()){
  write=sceIoWrite(fd,record.data()+count,record.size()-count);
  if(write<=0)break;
  count+=static_cast<std::size_t>(write);
 }
 // Flush the file we actually opened. The volume call can fail on a
 // mount/driver even though file-level synchronization is available.
 const int fileSync=count==record.size()?sceIoSyncByFd(fd,0):0;
 const int close=sceIoClose(fd);
 if(count!=record.size())return fail("write failed",write);
 if(close<0)return fail("close failed",close);
 if(fileSync<0){
  const int volumeSync=sceIoSync("ux0:",0);
  if(volumeSync<0){
   diagnostics::log("[Community Account] temporary file sync failed; I/O="+std::to_string(fileSync));
   return fail("temporary volume sync failed",volumeSync);
  }
 }
 Record check{};
 const int tempSize=readBetaSession(betaSessionTemp,check);
 if(tempSize!=static_cast<int>(check.size())||check!=record)return fail("temporary file check failed",tempSize);
 int move=sceIoRename(betaSessionTemp,betaSessionFile);
 if(static_cast<uint32_t>(move)==ioExists){
  const int remove=sceIoRemove(betaSessionFile);
  if(remove<0&&static_cast<uint32_t>(remove)!=ioMissing)return fail("replace failed",remove);
  move=sceIoRename(betaSessionTemp,betaSessionFile);
 }
 if(move<0)return fail("rename failed",move);
 const int sync=sceIoSync("ux0:",0);
 // The record was flushed before rename; log a directory/volume flush
 // failure separately and use the final readback to check installation.
 if(sync<0)diagnostics::log("[Community Account] post-rename volume sync unavailable; I/O="+std::to_string(sync));
 const int size=readBetaSession(betaSessionFile,check);
 if(size!=static_cast<int>(check.size())||check!=record)return fail("final file check failed",size);
 diagnostics::log("[Community Account] session file saved and verified");
 return true;
}
// Production-format public aggregates only. Never includes a login token or
// private votes. A local mutation leaves the snapshot paintable but stale.
constexpr char rankFile[]="ux0:data/psvitaalive/public-rankings-v2.cache";
constexpr char rankTemp[]="ux0:data/psvitaalive/public-rankings-v2.tmp";
constexpr char rankDirty[]="ux0:data/psvitaalive/public-rankings-v2.dirty";
uint64_t rankingWallTime(){
 const auto time=std::time(nullptr);
 return time>0?static_cast<uint64_t>(time):0;
}
bool rankFileExists(const char* path){
 const auto fd=sceIoOpen(path,SCE_O_RDONLY,0);
 if(fd<0)return false;
 sceIoClose(fd);
 return true;
}
bool loadPublicRanking(CatalogRankings& out,uint64_t& saved){
 const auto fd=sceIoOpen(rankFile,SCE_O_RDONLY,0);
 if(fd<0)return false;
 std::string bytes;
 std::array<char,4096> buf{};
 int read;
 while((read=sceIoRead(fd,buf.data(),buf.size()))>0){
  if(static_cast<size_t>(read)>RankingCacheBytes-bytes.size()){read=-1;break;}
  bytes.append(buf.data(),static_cast<size_t>(read));
 }
 const auto close=sceIoClose(fd);
 return read==0&&close>=0&&parseRankingCache(bytes,stage_config::betaOrigin,out,saved);
}
void markPublicRankingStale(){
 if(rankFileExists(rankDirty)||!rankFileExists(rankFile))return;
 const auto fd=sceIoOpen(rankDirty,SCE_O_WRONLY|SCE_O_CREAT,0777);
 if(fd<0)return;
 sceIoClose(fd);
}
void savePublicRanking(std::string_view validatedBody){
 const auto now=rankingWallTime();
 if(!now)return;
 StorageManager storage;
 if(!storage.createDirectories(StorageManager::BASE_DIR))return;
 std::string header=std::string(RankingCacheMagic)+stage_config::betaOrigin+"\n"+std::to_string(now)+"\n";
 const auto fd=sceIoOpen(rankTemp,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0777);
 if(fd<0)return;
 const auto writeAll=[fd](std::string_view data){
  while(!data.empty()){
   const auto written=sceIoWrite(fd,data.data(),data.size());
   if(written<=0)return false;
   data.remove_prefix(static_cast<size_t>(written));
  }
  return true;
 };
 const bool flushed=writeAll(header)&&writeAll(validatedBody)&&sceIoSyncByFd(fd,0)>=0;
 const auto close=sceIoClose(fd);
 if(!flushed||close<0){sceIoRemove(rankTemp);return;}
 auto rename=sceIoRename(rankTemp,rankFile);
 if(static_cast<uint32_t>(rename)==ioExists&&sceIoRemove(rankFile)>=0)
  rename=sceIoRename(rankTemp,rankFile);
 if(rename<0){sceIoRemove(rankTemp);return;}
 sceIoRemove(rankDirty);
}

constexpr char replyNoticeCursorPath[]="ux0:data/psvitaalive/psva-replies.cursor";
constexpr char replyNoticeCursorTemp[]="ux0:data/psvitaalive/psva-replies.cursor.tmp";
reply_notices::Cursor loadReplyNoticeCursor(const char* path=replyNoticeCursorPath){
 const auto fd=sceIoOpen(path,SCE_O_RDONLY,0);
 if(fd<0)return {};
 std::array<char,128> data{};
 int n=sceIoRead(fd,data.data(),data.size());
 sceIoClose(fd);
 if(n<=0||static_cast<std::size_t>(n)==data.size())return {};
 return reply_notices::parseCursorRecord(std::string_view(data.data(),static_cast<std::size_t>(n)));
}
void saveReplyNoticeCursor(const reply_notices::Batch& batch,const char* path=replyNoticeCursorPath,const char* temp=replyNoticeCursorTemp){
 if(!batch.valid||!reply_notices::accountId(batch.account)||!reply_notices::cursor(batch.cursor))return;
 const auto data=batch.account+"\n"+batch.cursor+"\n";
 const auto fd=sceIoOpen(temp,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0777);
 if(fd<0)return;
 const auto written=sceIoWrite(fd,data.data(),data.size());
 const auto synced=sceIoSyncByFd(fd,0);
 const auto closed=sceIoClose(fd);
 if(written!=static_cast<int>(data.size())||closed<0||(synced<0&&sceIoSync("ux0:",0)<0)){
  sceIoRemove(temp);return;
 }
 auto move=sceIoRename(temp,path);
 if(static_cast<uint32_t>(move)==ioExists&&sceIoRemove(path)>=0)
  move=sceIoRename(temp,path);
 if(move<0)sceIoRemove(temp);
 else sceIoSync("ux0:",0);
}

std::string replyPendingPath(std::string_view account){
 if(!reply_notices::accountId(account))return {};
 return "ux0:data/psvitaalive/psva-replies.pending-"+std::string(account);
}
// Only a verified response can name the account whose local history is opened.
std::string replyHistoryPath(std::string_view account){
 if(!reply_notices::accountId(account))return {};
 return "ux0:data/psvitaalive/psva-reply-history-"+std::string(account)+".cache";
}
reply_notices::History loadReplyHistory(std::string_view account){
 const auto path=replyHistoryPath(account);
 if(path.empty())return {};
 const auto fd=sceIoOpen(path.c_str(),SCE_O_RDONLY,0);
 if(fd<0)return {};
 std::string data(reply_notices::historyBytes+1,'\0');
 std::size_t size=0;
 int read=0;
 while(size<data.size()&&(read=sceIoRead(fd,data.data()+size,data.size()-size))>0)
  size+=static_cast<std::size_t>(read);
 const auto close=sceIoClose(fd);
 if(read<0||close<0||size>reply_notices::historyBytes)return {};
 data.resize(size);
 reply_notices::History history;
 reply_notices::decodeHistory(data,history);
 return history;
}
void saveReplyHistory(std::string_view account,const reply_notices::History& history){
 const auto path=replyHistoryPath(account),bytes=reply_notices::encodeHistory(history);
 if(path.empty()||bytes.empty())return;
 const auto temp=path+".tmp";
 const auto fd=sceIoOpen(temp.c_str(),SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0777);
 if(fd<0)return;
 std::size_t size=0;
 while(size<bytes.size()){
  const auto n=sceIoWrite(fd,bytes.data()+size,bytes.size()-size);
  if(n<=0)break;
  size+=static_cast<std::size_t>(n);
 }
 const auto synced=sceIoSyncByFd(fd,0),closed=sceIoClose(fd);
 if(size!=bytes.size()||closed<0||(synced<0&&sceIoSync("ux0:",0)<0)){
  sceIoRemove(temp.c_str());return;
 }
 auto renamed=sceIoRename(temp.c_str(),path.c_str());
 if(static_cast<uint32_t>(renamed)==ioExists&&sceIoRemove(path.c_str())>=0)
  renamed=sceIoRename(temp.c_str(),path.c_str());
 if(renamed<0)sceIoRemove(temp.c_str());
}
// Profiling records every HTTP attempt; support logs only failures. Labels are fixed;
// never write routes with IDs, request bodies, headers or session tokens.
void logWorkerRequest(const char* kind,long status,int curl){
 if(!PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    && (curl==CURLE_ABORTED_BY_CALLBACK||(curl==CURLE_OK&&status>=200&&status<400)))return;
 diagnostics::log("[Community HTTP] "+std::string(kind)+" status="+std::to_string(status)+" curl="+std::to_string(curl));
}
struct Buffer{std::string body;std::atomic<bool>* cancel;size_t max;};
size_t writeCb(char* p,size_t a,size_t b,void* u){auto& x=*static_cast<Buffer*>(u);if(a&&b>std::numeric_limits<size_t>::max()/a)return 0;size_t n=a*b;if(n>x.max-x.body.size()||x.cancel->load())return 0;x.body.append(p,n);return n;}
int progress(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<std::atomic<bool>*>(p)->load()?1:0;}
}
CommunityPreview::CommunityPreview():betaTransport_({stage_config::betaOrigin,stage_config::ca}){}
bool CommunityPreview::start(bool sending,bool comments,bool stage,bool stagePost,bool ranking,bool passiveComment){
 const bool downloadTrial=betaJob_==BetaJob::downloadTrial;
 const bool accountJob=candidate&&(betaJob_==BetaJob::start||betaJob_==BetaJob::exchange||
  betaJob_==BetaJob::activity||betaJob_==BetaJob::recovery||betaJob_==BetaJob::signout||betaJob_==BetaJob::replyNoticeSeen);
 const std::string& requestApp=wanted_;
 if(thread_>=0||(!ranking&&!accountJob&&!downloadTrial&&(requestApp.empty()||requestApp.size()>128)))return false;
 catalogRanking_=ranking;
 stickersJob_=candidate&&comments&&!passiveComment&&!stickersLegacy_.load();
 passiveCommentJob_=passiveComment;
 active_=downloadTrial?betaDownloadActiveApp_:requestApp;sending_=sending;fetchingComments_=comments;stage_=stage;stagePost_=stagePost;receivedPage_={};done_.store(false);cancel_.store(false);received_={};http_=code_=0;
 thread_=sceKernelCreateThread("PSVACommunity",entry,passiveComment?0x10000110:0x10000100,128*1024,0,0,nullptr);
 if(thread_<0){status_="COMM_STATUS_WORKER";return false;}
 CommunityPreview* self=this;
 if(sceKernelStartThread(thread_,sizeof(self),&self)<0){sceKernelDeleteThread(thread_);thread_=-1;status_="COMM_STATUS_WORKER";return false;}
 if(!comments&&!stage&&!downloadTrial&&!catalogRanking_&&betaJob_!=BetaJob::replyNoticeSeen)status_=sending?"COMM_STATUS_SENDING":"COMM_STATUS_LOADING";
 return true;
}
int CommunityPreview::entry(SceSize,void* arg){auto* self=*static_cast<CommunityPreview**>(arg);self->run();self->done_.store(true,std::memory_order_release);return 0;}
void CommunityPreview::run(){
 if(betaJob_!=BetaJob::none){runBeta();return;}
 auto rc=curl_global_init(CURL_GLOBAL_DEFAULT);if(rc!=CURLE_OK){code_=rc;return;}
 CURL* h=curl_easy_init();if(!h){code_=CURLE_FAILED_INIT;return;}
 Buffer buf{{},&cancel_,catalogRanking_?CatalogRankingsBytes:(fetchingComments_?CommunityPageBytes:4096)};long http=0;
 const auto& target=fetchingComments_?commentTarget_:active_;
 char* escaped=curl_easy_escape(h,target.c_str(),static_cast<int>(target.size()));
 if(!escaped){curl_easy_cleanup(h);code_=CURLE_OUT_OF_MEMORY;return;}
 std::string url="https://api-psvitaalive.vegettosandev.com/v1/";
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
 if(stage_||stagePost_||sending_){curl_easy_cleanup(h);code_=CURLE_UNSUPPORTED_PROTOCOL;return;}
 url=std::string(stage_config::betaOrigin)+"/v1/accounts/";
#else
 if(stage_)url=std::string(stage_config::origin)+"/v1/";
#endif
 url+=fetchingComments_&&commentReplies_?"comments/":"apps/";
 url+=escaped;curl_free(escaped);
 if(fetchingComments_){
  url+=commentReplies_?"/replies?limit=":"/comments?limit=";
  url+=std::to_string(communityGuestPageSize(candidate,passiveCommentJob_));
  if(!commentCursor_.empty())url+="&cursor="+commentCursor_; // Validated base64url.
 }else url+="/stats";
 if(catalogRanking_)url=std::string(stage_config::betaOrigin)+"/v1/accounts/catalog-rankings?v=2";
 if(stagePost_)url=std::string(stage_config::origin)+"/v1/preview/vita-comment";
 curl_slist* headers=nullptr;
 auto cleanup=[&](){curl_slist_free_all(headers);curl_easy_cleanup(h);};
#define OPT(k,v) do{rc=curl_easy_setopt(h,k,v);if(rc!=CURLE_OK){code_=rc;cleanup();return;}}while(0)
 const bool wantStickers=stickersJob_&&fetchingComments_;
 const auto standardUrl=wantStickers?url+"&stickers=1":url;
 const bool omitTotal=fetchingComments_&&commentOmitTotalJob_;
 const auto requestUrl=omitTotal?standardUrl+"&total=omit":standardUrl;
 OPT(CURLOPT_URL,requestUrl.c_str());
 if(stage_||candidate){
#if LIBCURL_VERSION_NUM >= 0x074d00
  const char* pem=stage_config::ca;
  curl_blob ca{const_cast<char*>(pem),std::strlen(pem),CURL_BLOB_COPY};
  OPT(CURLOPT_SSL_VERIFYPEER,1L);OPT(CURLOPT_SSL_VERIFYHOST,2L);
  OPT(CURLOPT_CAINFO_BLOB,&ca);
#else
  code_=CURLE_NOT_BUILT_IN;cleanup();return; // Never fall back to unverified TLS.
#endif
 }else{
  OPT(CURLOPT_SSL_VERIFYPEER,0L);OPT(CURLOPT_SSL_VERIFYHOST,0L);
 }
 OPT(CURLOPT_CAINFO,static_cast<const char*>(nullptr));OPT(CURLOPT_CAPATH,static_cast<const char*>(nullptr));
 OPT(CURLOPT_SSLVERSION,CURL_SSLVERSION_TLSv1_2);
#if LIBCURL_VERSION_NUM >= 0x075500
 OPT(CURLOPT_PROTOCOLS_STR,"https");OPT(CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
 OPT(CURLOPT_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));OPT(CURLOPT_REDIR_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));
#endif
 OPT(CURLOPT_PROXY,"");OPT(CURLOPT_FOLLOWLOCATION,0L);OPT(CURLOPT_NOSIGNAL,1L);
 OPT(CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);OPT(CURLOPT_HTTP_VERSION,CURL_HTTP_VERSION_1_1);
 OPT(CURLOPT_CONNECTTIMEOUT,5L);OPT(CURLOPT_TIMEOUT,10L);
 OPT(CURLOPT_WRITEFUNCTION,writeCb);OPT(CURLOPT_WRITEDATA,&buf);
 OPT(CURLOPT_NOPROGRESS,0L);OPT(CURLOPT_XFERINFOFUNCTION,progress);OPT(CURLOPT_XFERINFODATA,&cancel_);
 if(stagePost_){
  headers=curl_slist_append(nullptr,"Content-Type: application/json");
  if(!headers){code_=CURLE_OUT_OF_MEMORY;cleanup();return;}
  std::string auth="Authorization: Bearer "+stageCode_;
  auto* next=curl_slist_append(headers,auth.c_str());
  clearStageCode(auth);
  if(!next){code_=CURLE_OUT_OF_MEMORY;cleanup();return;}
  headers=next;
  OPT(CURLOPT_HTTPHEADER,headers);OPT(CURLOPT_POST,1L);
  OPT(CURLOPT_POSTFIELDS,stagePayload_.c_str());OPT(CURLOPT_POSTFIELDSIZE,static_cast<long>(stagePayload_.size()));
 }else if(sending_){
  headers=curl_slist_append(nullptr,"Content-Type: application/json");
  if(!headers){code_=CURLE_OUT_OF_MEMORY;cleanup();return;}
  OPT(CURLOPT_HTTPHEADER,headers);OPT(CURLOPT_POST,1L);OPT(CURLOPT_POSTFIELDS,"{\"test\":true}");OPT(CURLOPT_POSTFIELDSIZE,13L);
 }else OPT(CURLOPT_HTTPGET,1L);
#undef OPT
 const auto perform=[&](const char* kind){
  if(cancel_.load())return CURLE_ABORTED_BY_CALLBACK;
  http=0;
  const auto result=curl_easy_perform(h);
  curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&http);
  logWorkerRequest(kind,http,result);
  return result;
 };
 rc=perform(catalogRanking_?"catalog-summary-v2":fetchingComments_?
   (commentReplies_?"public-replies":"public-comments"):stagePost_||sending_?"preview-post":"public-stats");
 // GET-only fallback for previously deployed Workers which reject the
 // opt-in query. Never retry a POST or drop TLS validation.
 if(omitTotal&&rc==CURLE_OK&&http==400&&!cancel_.load()){
  commentOmitLegacy_.store(true);
  buf.body.clear();
  rc=curl_easy_setopt(h,CURLOPT_URL,standardUrl.c_str());
  if(rc==CURLE_OK)rc=perform("public-comments-total-fallback");
 }else if(wantStickers&&rc==CURLE_OK&&http==400&&!cancel_.load()){
  stickersLegacy_.store(true);
  buf.body.clear();
  rc=curl_easy_setopt(h,CURLOPT_URL,url.c_str());
  if(rc==CURLE_OK)rc=perform("public-comments-sticker-fallback");
 }else if(omitTotal)commentOmitSucceeded_=rc==CURLE_OK&&http==200;
 // Old production rejects the version query with 404. Retain the
 // supported V1 ranking and live detail fallback until V2 is deployed.
 if(catalogRanking_&&rc==CURLE_OK&&http==404&&!cancel_.load()){
  url.resize(url.size()-4); // "?v=2"
  buf.body.clear();
  rc=curl_easy_setopt(h,CURLOPT_URL,url.c_str());
  if(rc==CURLE_OK)rc=perform("catalog-summary-v1-fallback");
 }
 http_=static_cast<int>(http);code_=rc;cleanup();
 if(!sending_&&!stagePost_&&rc==CURLE_OK&&http==200){
  if(catalogRanking_){
   rankingReceivedValid_=parseCatalogRankings(buf.body,rankingReceived_,&rankingReceivedSummary_);
   if(rankingReceivedValid_&&rankingReceivedSummary_&&!cancel_.load())savePublicRanking(buf.body);
  }
  else if(fetchingComments_)parseCommunityPage(buf.body,commentTarget_,commentReplies_,receivedPage_);
  else parseCommunityStats(buf.body,active_,received_);
 }
}
void CommunityPreview::tick(const std::string& id,bool allowed,bool loadPublicStats,bool allowTrial,bool allowCatalogRanking,bool allowPassiveComments,bool anonymousRatings){
 const auto now=sceKernelGetProcessTimeWide();
 catalogFactsNow_=now;
 if(candidate&&allowCatalogRanking&&!rankingCacheChecked_){
  rankingCacheChecked_=true;
  uint64_t saved=0;
  if(loadPublicRanking(rankingVisible_,saved)){
   rankingReady_=true;rankingSummary_=true;
   rankingStartupSatisfied_=rankingCacheFresh(saved,rankingWallTime(),rankFileExists(rankDirty));
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
   diagnostics::log(rankingStartupSatisfied_?"[Community Cache] catalog-summary fresh; startup GET skipped":
    "[Community Cache] catalog-summary stale; retained while waiting for GET");
#endif
  }
 }
 const bool trial=betaJob_==BetaJob::downloadTrial||betaJob_==BetaJob::replyNoticeSeen;
 const bool restoring=candidate&&betaRestoring_&&betaJob_==BetaJob::activity;
 if(id!=wanted_){commentReadRetry_.reset();betaRatingRefresh_=false;betaDetailStatsAttempted_=false;resetBetaLink();stageReady_=false;wanted_=id;visible_={};status_.clear();attempted_=false;due_=now+650000;if(cancelCommunityReadOnSelection(trial,restoring,catalogRanking_,allowCatalogRanking))cancel_.store(true);}
 const bool passiveComment=allowPassiveComments&&fetchingComments_&&!stage_&&!sending_&&betaJob_==BetaJob::none;
 if(catalogRanking_?!allowCatalogRanking:((trial||restoring)?!allowTrial:!allowed&&!passiveComment))cancel_.store(true);
 // The production device session is revoked by Accounts, not by a local timer.
 if(!candidate&&betaLinked()&&now>=betaSessionUntil_&&thread_<0){
  diagnostics::log("[Community Account] session cleared: device expiry");
  removeBetaSession();betaSessionPersisted_=false;betaActivity_={};
  ++betaSessionRevision_;replyNotices_={};replySeenToSend_={};replySeenSending_={};replyHistory_.clear();replyNoticeOptInIssued_=betaActivityDirty_=false;accountStatsCache_.clear();commentCache_.clearAccount();beta_profile::clear(betaSession_);betaStats_={};betaDownloadConfirmed_.reset();betaRatingRefresh_=false;betaDetailStatsAttempted_=false;betaMessage_="COMM_BETA_SIGNED_OUT";
 }
 if(thread_>=0&&done_.load(std::memory_order_acquire)){
  sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;
  if(catalogRanking_){
   rankingFailed_=!rankingReceivedValid_||cancel_.load();
   if(!rankingFailed_&&(!rankingSummary_||rankingReceivedSummary_)){
    rankingStartupSatisfied_=true;
    // Cached snapshots may be older than receipts for this device.
    constexpr uint64_t edgeWindowUs=300000000;
    for(auto it=rankingLocal_.begin();it!=rankingLocal_.end();){
     const auto& local=it->second;
     if(now>=local.at&&now-local.at>=edgeWindowUs){it=rankingLocal_.erase(it);continue;}
     auto row=rankingReceived_.find(it->first);
     if(row==rankingReceived_.end()&&rankingReceived_.size()<4096)
      row=rankingReceived_.emplace(it->first,CatalogRankRow{}).first;
     if(row!=rankingReceived_.end())mergeConfirmedRankRow(row->second,local.row);
     ++it;
    }
    rankingVisible_=std::move(rankingReceived_);rankingReady_=true;rankingSummary_=rankingReceivedSummary_;
   }else if(!rankingFailed_){
    // Do not downgrade a valid V2 to V1 if the Worker rolled back.
    rankingStartupSatisfied_=true;
   }else if(cancel_.load()){
    // A cancelled transfer can already have reached the Worker. Count it.
    rankingRetryAt_=now+5000000ULL;
   }
   rankingReceived_.clear();catalogRanking_=false;rankingRefreshJob_=false;
  }else if(betaJob_!=BetaJob::none){
   finishBeta(now,(trial||restoring||active_==wanted_)&&!cancel_.load());
  }else if(active_==wanted_&&!cancel_.load()){
   if(stagePost_){
    stageSent_=code_==CURLE_OK&&http_==201;
    stageStatus_=stageSent_?"COMM_STAGE_SENT":"COMM_STAGE_SEND_ERROR";
    diagnostics::log("[Community Stage] POST curl="+std::to_string(code_)+" HTTP="+std::to_string(http_));
   }else if(fetchingComments_){
    if(stage_)stageReady_=receivedPage_.valid&&code_==CURLE_OK&&http_==200;
    const bool loaded=receivedPage_.valid&&code_==CURLE_OK&&http_==200;
    finishCommentRead(now,loaded,!passiveCommentJob_&&!stage_&&allowed);
    if(!loaded||PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS)diagnostics::log("[Community] GET "+std::string(commentReplies_?"replies":"comments")+" curl="+std::to_string(code_)+" HTTP="+std::to_string(http_)+" parsed="+std::to_string(commentPage_.valid&&code_==0&&http_==200));
   }else if(stage_){
    stageStats_=received_;
    diagnostics::log("[Community Stage] GET stats curl="+std::to_string(code_)+" HTTP="+std::to_string(http_));
   }else if(sending_)status_=code_==0&&http_==405?"COMM_STATUS_POST_OK":code_==CURLE_SSL_CONNECT_ERROR?"COMM_STATUS_TLS":"COMM_STATUS_POST_FAIL";
   else{visible_=received_;if(candidate){catalogFacts_.remember(active_,visible_,now);publicStatsCache_.remember(active_,visible_);}status_=visible_.valid?"COMM_STATUS_LIVE":http_==404?"COMM_STATUS_MISSING":code_==CURLE_SSL_CONNECT_ERROR?"COMM_STATUS_TLS":"COMM_STATUS_UNAVAILABLE";}
   const bool requestOk=sending_?(code_==CURLE_OK&&http_==405):received_.valid;
   if(!fetchingComments_&&!stage_&&(!requestOk||PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS))diagnostics::log("[Community] "+active_+" "+(sending_?"POST":"GET")+" curl="+std::to_string(code_)+" HTTP="+std::to_string(http_)+(sending_?std::string(" expected405=")+std::to_string(code_==0&&http_==405):std::string(" parsed=")+std::to_string(received_.valid)));
  }else if(active_==wanted_&&!sending_&&!fetchingComments_&&!stage_){attempted_=false;due_=now+650000;}
  // The detail card reads visible_ (the public aggregate), not the modal's
  // isolated stageStats_. Schedule one fresh GET for this same app after a
  // POST completes, even if the modal closed while the response was in flight.
  // This never retries a write and the queue/selection gate below still wins.
  if(stagePost_&&active_==wanted_){
   attempted_=false;due_=now;
  }
  clearStageCode(stageCode_);stagePayload_.clear();stagePost_=false;stage_=false;
  sending_=false;fetchingComments_=false;active_.clear();received_={};receivedPage_={};
 }
 // A pending receipt waits behind the request already in flight. Failed
 // sends are retried at the next normal activity load, not on a timer.
 if(allowTrial&&betaLinked()&&thread_<0&&!replySeenToSend_.value.empty()){
  auto seen=std::move(replySeenToSend_);replySeenToSend_={};
  if(seen.account==replyNotices_.account){
   betaPayload_="{\"cursor\":\""+seen.value+"\"}";
   if(launchBeta(BetaJob::replyNoticeSeen)){replySeenSending_=std::move(seen);return;}
  }
 }
 if(allowed&&accountAppScope(wanted_)&&betaLinked()&&thread_<0&&
   (betaRatingRefresh_||(loadPublicStats&&!rankingSummary_&&((betaStatsId_!=wanted_||!betaStats_.valid)&&!betaDetailStatsAttempted_)))){
  betaDetailStatsAttempted_=true;
  if(requestBetaStats(betaRatingRefresh_))return;
  if(betaRatingRefresh_){betaRatingRefresh_=false;betaMessage_="COMM_RATING_REFRESH_FAILED";}
 }
 const bool legacyDetail=loadPublicStats&&!rankingSummary_&&
    !(betaLinked()&&accountAppScope(wanted_)&&betaStatsId_==wanted_&&betaStats_.valid);
 if((legacyDetail||anonymousRatings)&&allowed&&!wanted_.empty()&&wanted_.size()<=128&&!attempted_&&thread_<0){
  const auto saved=candidate?publicStatsCache_.get(wanted_):CommunityStats{};
  if(saved.valid){visible_=saved;status_="COMM_STATUS_LIVE";attempted_=true;}
  // Explicit Ratings opens immediately; debounce only passive detail reads.
  else if(anonymousRatings||now>=due_){attempted_=true;start(false);}
 }
}
CommunityStats CommunityPreview::detailStatsFor(const std::string& id)const{
 if(id!=wanted_)return {};
 if(!rankingSummary_){
  const auto& account=betaStatsFor(id);
  return account.valid?account:visible_;
 }
 const auto row=rankingRow(rankingVisible_,id);
 CommunityStats result;
 result.valid=true;result.comments=row.comments;result.votes=row.votes;
 result.downloads=row.downloads;result.average=row.score/100.0;
 return result;
}
CommunityCatalogFacts CommunityPreview::catalogFactsFor(std::string_view id)const{
 const auto row=rankingRow(rankingVisible_,id);
 const CommunityCatalogFacts snapshot{row.downloads,row.score/100.0};
 const auto local=catalogFacts_.get(id,catalogFactsNow_);
 if(!catalogFacts_.fresh(id,catalogFactsNow_))return snapshot;
 // A download receipt does not include a rating. Keep the snapshot's rating.
 return {std::max(local.downloads,snapshot.downloads),local.average>0?local.average:snapshot.average};
}
void CommunityPreview::confirmedRankChange(const std::string& id,CatalogRankRow row,uint64_t now){
 if(!candidate||!catalogRankingId(id))return;
 if(rankingLocal_.size()>=128&&rankingLocal_.find(id)==rankingLocal_.end())
  rankingLocal_.erase(std::min_element(rankingLocal_.begin(),rankingLocal_.end(),
   [](const auto& a,const auto& b){return a.second.at<b.second.at;}));
 auto& local=rankingLocal_[id];
 mergeConfirmedRankRow(local.row,row);local.at=now;
 markPublicRankingStale();
 rankingRefresh_.change(now);
}
bool CommunityPreview::requestCatalogRanking(){
 const bool refresh=catalogRefreshReady();
 if(!candidate||thread_>=0||(!refresh&&(rankingStartupSatisfied_||catalogFactsNow_<rankingRetryAt_)))return false;
 rankingFailed_=false;rankingReceivedValid_=false;rankingReceivedSummary_=false;rankingReceived_.clear();
 rankingRefreshJob_=refresh;
 if(refresh)rankingRefresh_.consume();
 else ++rankingAttempts_;
 rankingRetryAt_=catalogFactsNow_+60000000ULL;
 if(start(false,false,false,false,true))return true;
 catalogRanking_=false;rankingRefreshJob_=false;rankingFailed_=true;return false;
}
void CommunityPreview::refresh(){if(thread_<0){publicStatsCache_.forget(wanted_);attempted_=false;due_=0;}}
bool CommunityPreview::sendTest(){return !candidate&&start(true);}
bool CommunityPreview::stageAvailable(){
#if defined(PSVA_COMMENT_STAGE_ENABLED) && LIBCURL_VERSION_NUM >= 0x074d00
 return stage_config::origin[0]!=0&&stage_config::ca[0]!=0;
#else
 return false;
#endif
}
bool CommunityPreview::submitStage(std::string code,const std::string& draft){
 if(!stageAvailable()||wanted_!="dragon-ball-tap-battle"||!stageReady_||thread_>=0||!normalizeStageCode(code)||!stageCommentPayload(draft,stagePayload_)){
  clearStageCode(code);stageStatus_="COMM_STAGE_SEND_ERROR";return false;
 }
 stageCode_.swap(code);clearStageCode(code);stageSent_=false;
 if(!start(false,false,true,true)){clearStageCode(stageCode_);stagePayload_.clear();stageStatus_="COMM_STAGE_SEND_ERROR";return false;}
 stageStatus_="COMM_STAGE_SENDING";return true;
}
bool CommunityPreview::requestStageStats(){
 if(!stageAvailable()||wanted_!="dragon-ball-tap-battle"||thread_>=0)return false;
 stageStats_={};
 return start(false,false,true);
}
bool CommunityPreview::requestComments(const std::string& target,bool replies,const std::string& cursor,bool stage,bool keepPage,bool retry,std::optional<uint32_t> retainedTotal){
 if(thread_>=0||!comment_detail::routeId(target)||cursor.size()>2048)return false;
 if(stage){
  if(!stageAvailable()||wanted_!="dragon-ball-tap-battle"||target!=(replies?"psva-preview-root":"dragon-ball-tap-battle"))return false;
 }else if(!replies&&target!=wanted_)return false;
 for(const char c:cursor)if(!((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'||c=='-'))return false;
 if(!retry)commentReadRetry_.reset();
 if(candidate&&!stage&&!retry){
  if(const auto* saved=commentCache_.get(wanted_,target,cursor,replies,false)){
   commentPage_=*saved;commentStatus_="COMM_PAGE_LIVE";return true;
  }
 }
 commentTarget_=target;commentReplies_=replies;commentCursor_=cursor;if(!keepPage)commentPage_={};
 commentJobTotal_=retainedTotal;
 commentOmitSucceeded_=false;
 commentOmitTotalJob_=candidate&&!stage&&!keepPage&&!cursor.empty()&&retainedTotal.has_value()&&!commentOmitLegacy_.load();
 if(!start(false,true,stage,false,false,keepPage)){commentStatus_="COMM_PAGE_ERROR";return false;}
 commentStatus_="COMM_STATUS_LOADING";return true;
}
void CommunityPreview::finishCommentRead(uint64_t now,bool loaded,bool retryAllowed){
 if(loaded){
  commentReadRetry_.reset();
  if(commentOmitSucceeded_)restoreCommunityTotal(receivedPage_,commentJobTotal_);
  if(candidate&&!stage_&&!passiveCommentJob_)
   commentCache_.remember(active_,commentTarget_,commentCursor_,commentReplies_,betaJob_!=BetaJob::none,receivedPage_);
  commentPage_=std::move(receivedPage_);commentStatus_="COMM_PAGE_LIVE";return;
 }
 const bool temporary=code_==CURLE_COULDNT_RESOLVE_HOST||code_==CURLE_COULDNT_CONNECT||
  code_==CURLE_OPERATION_TIMEDOUT||code_==CURLE_GOT_NOTHING||code_==CURLE_PARTIAL_FILE||
  code_==CURLE_RECV_ERROR||code_==CURLE_SEND_ERROR||code_==CURLE_SSL_CONNECT_ERROR;
 commentStatus_=commentReadRetry_.failed(now,http_,temporary,retryAllowed&&
  code_!=CURLE_PEER_FAILED_VERIFICATION&&code_!=CURLE_ABORTED_BY_CALLBACK)?
  "COMM_STATUS_LOADING":"COMM_PAGE_ERROR";
}
void CommunityPreview::retryCommentRead(uint64_t now,bool authenticated){
 if(thread_>=0||!commentReadRetry_.ready(now))return;
 commentReadRetry_.start();
 const bool started=authenticated?
  requestBetaComments(commentTarget_,commentReplies_,commentCursor_,false,true,commentJobTotal_):
  requestComments(commentTarget_,commentReplies_,commentCursor_,false,false,true,commentJobTotal_);
 if(!started){commentReadRetry_.reset();commentStatus_="COMM_PAGE_ERROR";}
}
void CommunityPreview::clearComments(){
 commentReadRetry_.reset();
 if(commentsBusy()||(thread_>=0&&stage_))cancel_.store(true);
 if(thread_>=0&&(betaJob_==BetaJob::start||betaJob_==BetaJob::exchange||(betaJob_==BetaJob::stats&&!betaRatingRefresh_)))cancel_.store(true);
 stageReady_=false;stageSent_=false;stageStatus_.clear();stageStats_={};
 commentPage_={};commentStatus_.clear();
 if(betaMessage_=="COMM_COMMENT_REFRESH")betaMessage_="COMM_BETA_SAVED";
 if(betaMessage_=="COMM_COMMENT_CHECKING")betaMessage_.clear();
}
void CommunityPreview::shutdown(){cancel_.store(true);if(thread_>=0){sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;}clearStageCode(stageCode_);stagePayload_.clear();resetBetaLink();beta_profile::clear(betaSession_);beta_profile::clear(betaSessionReceived_);beta_profile::clear(betaJobToken_);beta_profile::clear(betaJobSecret_);beta_profile::clear(betaLinkReceived_.secret);beta_profile::clear(betaPayload_);clearBetaRecovery();beta_profile::clear(betaRecoveryReceived_);}
bool CommunityPreview::accountBetaAvailable(){
#if LIBCURL_VERSION_NUM >= 0x074d00
 return stage_config::betaOrigin[0]!=0&&stage_config::ca[0]!=0;
#else
 return false;
#endif
}
const char* CommunityPreview::accountBetaSite(){return stage_config::betaOrigin;}
std::string CommunityPreview::accountPortalUrl(){return std::string(stage_config::betaOrigin)+std::string(accountPortalPath);}
void CommunityPreview::loadBetaSession(){
 if(betaRestoreRead_||!accountBetaAvailable()||thread_>=0||(!candidate&&!accountAppScope(wanted_)))return;
 betaRestoreRead_=true;
 if(!betaSession_.empty())return;
 using namespace beta_session_store;
 Record record{};
 const int bytes=readBetaSession(betaSessionFile,record);
 if(bytes<0){
  diagnostics::log("[Community Account] session read failed; I/O="+std::to_string(bytes));
  return;
 }
 if(bytes!=static_cast<int>(record.size())){
  diagnostics::log("[Community Account] invalid session file size");
  removeBetaSession();
  return;
 }
 std::string stored;
 const bool valid=decode(record,stored);
 if(valid){
  ++betaSessionRevision_;replyNotices_={};replySeenToSend_={};replySeenSending_={};replyHistory_.clear();replyNoticeOptInIssued_=betaActivityDirty_=false;accountStatsCache_.clear();commentCache_.clearAccount();betaSession_.swap(stored);betaSessionPersisted_=true;betaRestoring_=true;
 }else{
  diagnostics::log("[Community Account] invalid session file format");
  removeBetaSession();
 }
 beta_profile::clear(stored);
}
bool CommunityPreview::requestBetaActivity(){
 if(betaSession_.empty()||thread_>=0)return false;
 // Reopening the account can load one further window, only after its
 // predecessor was acknowledged. Keep the existing single startup request.
 const bool initialReplies=candidate&&!replyNoticeOptInIssued_&&(betaRestoring_||!betaActivity_.valid);
 const bool includeReplies=initialReplies||(candidate&&reply_notices::nextSeenWindowReady(replyNotices_));
 // All authenticated requests retain expiry handling; reopened profile cards
 // reuse their own session's last successful counts until a local mutation.
 if(candidate&&!includeReplies&&!betaRestoring_&&betaActivity_.valid&&!betaActivityDirty_)return true;
 replyNoticeJobCursor_={};
 if(includeReplies){
  replyNoticeJobCursor_=loadReplyNoticeCursor();
  if(replyNoticeJobCursor_.value.empty())replyNoticeJobCursor_.value="0";
 }
 if(!launchBeta(BetaJob::activity)){replyNoticeJobCursor_={};return false;}
 if(includeReplies)replyNoticeOptInIssued_=true;
 if(betaRestoring_)betaMessage_="COMM_ACCOUNT_RESTORING";
 return true;
}
void CommunityPreview::acknowledgeReplyNotice(std::string_view comment){
 if(!betaLinked()||!replyNotices_.valid||!reply_notices::reachedReplyNoticeEnd(commentPage_))return;
 bool changed=false;
 for(auto& item:replyNotices_.items)if(item.comment==comment&&!item.opened){
  item.opened=true;changed=true;break;
 }
 for(auto& e:replyHistory_)if(e.item.comment==comment&&!e.item.opened){
  e.item.opened=true;saveReplyHistory(replyNotices_.account,replyHistory_);break;
 }
 if(changed&&!replyNotices_.unread()){
  saveReplyNoticeCursor(replyNotices_);
  queueReplySeen();
 }
}
void CommunityPreview::queueReplySeen(){
 if(!replyNotices_.sharedSeen||!reply_notices::cursorBefore(replyNotices_.seenCursor,replyNotices_.cursor))return;
 const auto path=replyPendingPath(replyNotices_.account),temp=path+".tmp";
 if(path.empty())return;
 const auto old=loadReplyNoticeCursor(path.c_str());
 if(old.account==replyNotices_.account&&reply_notices::cursorBefore(replyNotices_.cursor,old.value)){
  replySeenToSend_=old;return;
 }
 saveReplyNoticeCursor(replyNotices_,path.c_str(),temp.c_str());
 replySeenToSend_={replyNotices_.account,replyNotices_.cursor};
}
bool CommunityPreview::rotateBetaRecovery(){
 if(!betaLinked()||thread_>=0)return false;
 clearBetaRecovery();
 if(!launchBeta(BetaJob::recovery))return false;
 betaRecoveryVisible_=true;
 betaMessage_="COMM_RECOVERY_GENERATING";
 return true;
}
void CommunityPreview::clearBetaRecovery(){
 betaRecoveryVisible_=false;
 beta_profile::clear(betaRecoveryCodes_);
 if(betaJob_==BetaJob::recovery)cancel_.store(true);
 if(betaMessage_=="COMM_RECOVERY_GENERATING"||betaMessage_=="COMM_RECOVERY_SEND_ERROR"||
    betaMessage_=="COMM_RECOVERY_LIMIT")betaMessage_.clear();
}
void CommunityPreview::resetBetaLink(){
 beta_profile::clear(betaLink_.secret);betaLink_.code.clear();betaUntil_=0;betaPollAt_=0;betaBeginPending_=false;
}
void CommunityPreview::cancelBetaLink(){
 if(betaJob_==BetaJob::start||betaJob_==BetaJob::exchange)cancel_.store(true);
 resetBetaLink();
}
bool CommunityPreview::launchBeta(BetaJob job){
 if(thread_>=0)return false;
 const bool appJob=job==BetaJob::comments||job==BetaJob::replies||job==BetaJob::stats||
                   job==BetaJob::post||job==BetaJob::vote;
 if(!accountBetaAvailable()||thread_>=0||
    ((appJob||(!candidate&&job!=BetaJob::downloadTrial))&&!accountAppScope(wanted_)))return false;
 betaJob_=job;betaJobToken_=betaSession_;betaJobSecret_=betaLink_.secret;
 const bool reading=job==BetaJob::comments||job==BetaJob::replies;
 if(start(false,reading,false,false))return true;
 betaJob_=BetaJob::none;beta_profile::clear(betaJobToken_);beta_profile::clear(betaJobSecret_);
 beta_profile::clear(betaPayload_);betaMessage_="COMM_BETA_ERROR";return false;
}
bool CommunityPreview::beginBetaLink(){
 if(!accountBetaAvailable()||!betaSession_.empty()||betaPairing()||betaBeginPending_||thread_>=0)return false;
 betaBeginPending_=true;betaMessage_="COMM_BETA_CONNECTING";return true;
}
void CommunityPreview::pollBetaLink(){
 const auto now=sceKernelGetProcessTimeWide();
 if(betaPairing()&&now>=betaUntil_){
  resetBetaLink();betaMessage_="COMM_BETA_EXPIRED";return;
 }
 if(thread_>=0)return;
 if(betaBeginPending_){
  betaBeginPending_=false;launchBeta(BetaJob::start);
 }else if(betaPairing()&&now>=betaPollAt_){
  betaPollAt_=now+uint64_t(betaLink_.interval)*1000000ULL;launchBeta(BetaJob::exchange);
 }
}
bool CommunityPreview::betaLogout(){
 if(thread_>=0||!betaLinked())return false;
 const bool started=launchBeta(BetaJob::signout);
 if(started)betaMessage_="COMM_ACCOUNT_SIGNING_OUT";
 return started;
}
bool CommunityPreview::takeBetaCommentCheck(std::string_view app,std::string_view parent){
 if(!betaCommentCheckPending_)return false;
 betaCommentCheckPending_=false;
 if(betaPostedApp_!=app||betaPostedParent_!=parent)return false;
 betaMessage_="COMM_COMMENT_CHECKING";
 return true;
}
bool CommunityPreview::requestBetaComments(const std::string& target,bool replies,const std::string& cursor,bool keepPage,bool retry,std::optional<uint32_t> retainedTotal){
 if(!betaLinked()||thread_>=0||!comment_detail::routeId(target)||(!replies&&target!=wanted_)||cursor.size()>512)return false;
 if(!retry)commentReadRetry_.reset();
 if(candidate&&!keepPage&&!retry){
  if(const auto* saved=commentCache_.get(wanted_,target,cursor,replies,true)){
   // A cached terminal page may have been saved before this reply arrived.
   // Older nonterminal pages can still be reused without acknowledging it.
   const bool pendingNotice=replies&&saved->next.empty()&&std::any_of(
    replyNotices_.items.begin(),replyNotices_.items.end(),
    [&](const auto& notice){return !notice.opened&&notice.comment==target;});
   if(!pendingNotice){commentPage_=*saved;commentStatus_="COMM_PAGE_LIVE";return true;}
  }
 }
 commentTarget_=target;commentCursor_=cursor;commentReplies_=replies;
 commentJobTotal_=retainedTotal;
 commentOmitSucceeded_=false;
 commentOmitTotalJob_=candidate&&!keepPage&&!cursor.empty()&&retainedTotal.has_value()&&!commentOmitLegacy_.load();
 if(!keepPage&&!retry)commentPage_={};
 const bool checking=!retry&&betaMessage_=="COMM_COMMENT_CHECKING";
 if(!launchBeta(replies?BetaJob::replies:BetaJob::comments)){
  if(keepPage)betaMessage_=checking?"COMM_COMMENT_NOT_CONFIRMED":"COMM_COMMENT_REFRESH_FAILED";
  commentStatus_="COMM_PAGE_ERROR";
  return false;
 }
 betaCommentRefresh_=keepPage;betaCommentChecking_=checking;
 if(!keepPage)commentStatus_="COMM_STATUS_LOADING";
 return true;
}
bool CommunityPreview::sendBetaDownloadTrial(const std::string& id,const std::string& appId){
 if(!betaLinked()||thread_>=0||!accountAppScope(appId)||sceKernelGetProcessTimeWide()<betaDownloadRetryAt_||id.size()!=36)return false;
 betaDownloadReply_.reset();
 for(std::size_t i=0;i<id.size();++i){
  const char c=id[i];
  if((i==8||i==13||i==18||i==23)?c!='-':!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
 }
 if(id[14]!='4'||(id[19]!='8'&&id[19]!='9'&&id[19]!='a'&&id[19]!='b'))return false;
 betaPayload_="{\"event_id\":\""+id+"\"}";
 betaDownloadActiveApp_=appId;
 if(!launchBeta(BetaJob::downloadTrial))return false;
 betaDownloadId_=id;
 return true;
}
bool CommunityPreview::requestBetaStats(bool force){
 if(!betaLinked()||thread_>=0)return false;
 if(candidate&&!force){
  auto saved=accountStatsCache_.get(wanted_);
  if(saved.valid){betaStats_=saved;betaStatsId_=wanted_;return true;}
 }
 return launchBeta(BetaJob::stats);
}
bool CommunityPreview::sendBetaComment(const std::string& draft,const std::string& parent,const std::string& stickerId){
 if(!betaLinked()||thread_>=0)return false;
 if(!stickerId.empty()&&(!candidate||!stickersEnabled_||!community_stickers::validId(stickerId)))return false;
 std::string payload;
 if(!comment_detail::replyParentId(parent,candidate)||
     !accountCommentPayload(draft,!stickerId.empty(),payload)){betaMessage_="COMM_BETA_ERROR";return false;}
 unsigned char random[16];
 if(RAND_bytes(random,sizeof(random))!=1){betaMessage_="COMM_BETA_ERROR";return false;}
 random[6]=static_cast<unsigned char>((random[6]&15)|64);
 random[8]=static_cast<unsigned char>((random[8]&63)|128);
 constexpr char hex[]="0123456789abcdef";
 std::string uuid;uuid.reserve(36);
 for(unsigned i=0;i<16;i++){
  if(i==4||i==6||i==8||i==10)uuid+='-';
  uuid+=hex[random[i]>>4];uuid+=hex[random[i]&15];
 }
 payload.pop_back();payload+=",\"request_id\":\""+uuid+"\",\"parent_id\":"+(parent.empty()?"null":"\""+parent+"\"")+"}";
 if(!stickerId.empty()){payload.pop_back();payload+=",\"sticker_id\":\""+stickerId+"\"}";}
 betaCommentCountConfirmed_=false;betaCommentCountReply_.reset();betaReplyPosted_=false;
 betaPayload_=std::move(payload);betaMessage_="COMM_COMMENT_SENDING";
 if(!launchBeta(BetaJob::post))return false;
 commentCache_.forget(wanted_);
 betaPostedApp_=wanted_;betaPostedParent_=parent;betaCommentCheckPending_=false;
 return true;
}
bool CommunityPreview::sendBetaRating(int halfTicks){
 if(!betaLinked()||thread_>=0||betaRatingRefresh_||halfTicks<1||halfTicks>10)return false;
 betaPayload_="{\"score\":"+std::to_string(halfTicks/2)+(halfTicks%2?".5":"")+"}";
 betaMessage_="COMM_RATING_SENDING";
 if(!launchBeta(BetaJob::vote))return false;
 publicStatsCache_.forget(wanted_);
 accountStatsCache_.forget(wanted_);
 return true;
}
void CommunityPreview::runBeta(){
 if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)return;
 using ::psva::beta::Route;
 ::psva::beta::Reply reply;
 if(!betaTransport_.verified()){
  const bool healthy=betaTransport_.request(Route::health,{},{},{},{},cancel_,reply);
  if(reply.attempted)logWorkerRequest("account-health",reply.status,reply.transport);
  if(!healthy){
   code_=reply.transport;
   if(reply.status==429||reply.status>=500)http_=static_cast<int>(reply.status);
   return;
  }
 }
 Route route=Route::health;
 std::string_view id, page, token=betaJobToken_;
 std::string payload;
 switch(betaJob_){
  case BetaJob::start: route=Route::deviceStart;token={};break;
  case BetaJob::exchange:route=Route::deviceExchange;token={};payload="{\"device_code\":\""+betaJobSecret_+"\"}";break;
  case BetaJob::comments:case BetaJob::replies:
   route=betaJob_==BetaJob::comments?Route::comments:Route::replies;id=commentTarget_;page=commentCursor_;break;
  case BetaJob::stats:route=Route::stats;id=active_;break;
  case BetaJob::post:route=Route::postComment;id=active_;payload=betaPayload_;break;
  case BetaJob::vote:route=Route::vote;id=active_;payload=betaPayload_;break;
  case BetaJob::signout:route=Route::signout;break;
  case BetaJob::activity:route=Route::accountActivity;break;
  case BetaJob::recovery:route=Route::rotateRecovery;break;
  case BetaJob::replyNoticeSeen:route=Route::replyNoticeSeen;payload=betaPayload_;break;
  case BetaJob::downloadTrial:route=Route::downloadTrial;id=active_;payload=betaPayload_;break;
  default:return;
 }
 const bool optIn=stickersJob_&&(route==Route::comments||route==Route::replies);
 const bool omitTotal=commentOmitTotalJob_&&(route==Route::comments||route==Route::replies);
 const bool wantReplies=route==Route::accountActivity&&!replyNoticeJobCursor_.value.empty();
 bool received=betaTransport_.request(route,id,page,token,payload,cancel_,reply,optIn,omitTotal,
  wantReplies?std::string_view(replyNoticeJobCursor_.value):std::string_view{},
  wantReplies?std::string_view(replyNoticeJobCursor_.account):std::string_view{},candidate&&wantReplies);
 const char* label="account-other";
 switch(route){
  case Route::deviceStart:label="account-link-start";break;
  case Route::deviceExchange:label="account-link-exchange";break;
  case Route::comments:label="account-comments";break;
  case Route::replies:label="account-replies";break;
  case Route::stats:label="account-stats";break;
  case Route::postComment:label="account-comment-write";break;
  case Route::vote:label="account-rating-write";break;
  case Route::signout:label="account-signout";break;
  case Route::accountActivity:label=wantReplies?"account-activity-with-notices":"account-activity";break;
  case Route::rotateRecovery:label="account-recovery";break;
  case Route::replyNoticeSeen:label="account-reply-notice-seen";break;
  case Route::downloadTrial:label="download-receipt";break;
  default:break;
 }
 if(reply.attempted)logWorkerRequest(label,reply.status,reply.transport);
 if(omitTotal&&received&&reply.status==400&&!cancel_.load()){
    commentOmitLegacy_.store(true);
    received=betaTransport_.request(route,id,page,token,payload,cancel_,reply,optIn);
    if(reply.attempted)logWorkerRequest("account-comments-total-fallback",reply.status,reply.transport);
 }else if(optIn&&received&&reply.status==400&&!cancel_.load()){
    stickersLegacy_.store(true);
    received=betaTransport_.request(route,id,page,token,payload,cancel_,reply);
    if(reply.attempted)logWorkerRequest("account-comments-sticker-fallback",reply.status,reply.transport);
 }else if(omitTotal)commentOmitSucceeded_=received&&reply.status==200;
 beta_profile::clear(payload);
 code_=reply.transport;http_=static_cast<int>(reply.status);
 if(!received)return;
 if(betaJob_==BetaJob::start&&http_==201){
  if(!beta_profile::begin(reply.body,betaLinkReceived_,accountPortalPath))beta_profile::clear(betaLinkReceived_.secret);
 }else if(betaJob_==BetaJob::exchange&&http_==201){
  if(!beta_profile::linked(reply.body,betaSessionReceived_,betaSecondsReceived_))beta_profile::clear(betaSessionReceived_);
 }else if((betaJob_==BetaJob::comments||betaJob_==BetaJob::replies)&&http_==200){
  parseCommunityPage(reply.body,commentTarget_,betaJob_==BetaJob::replies,receivedPage_);
 }else if(betaJob_==BetaJob::recovery&&http_==201){
  betaRecoveryReceivedValid_=beta_profile::recovery(reply.body,betaRecoveryReceived_);
 }else if(betaJob_==BetaJob::activity&&http_==200){
  beta_profile::activity(reply.body,betaActivityReceived_,wantReplies?&replyNoticesReceived_:nullptr);
 }else if(betaJob_==BetaJob::downloadTrial&&(http_==200||http_==201)){
  unsigned count=0;
  if(beta_profile::downloadTrialCount(reply.body,count,candidate))betaDownloadReply_=count;
 }else if((betaJob_==BetaJob::stats||betaJob_==BetaJob::vote)&&http_==200){
  parseCommunityStats(reply.body,active_,received_);
 }else if(betaJob_==BetaJob::post&&(http_==200||http_==201)){
  unsigned count=0;
  if(beta_profile::commentReceiptCount(reply.body,count))betaCommentCountReply_=count;
 }
}
void CommunityPreview::finishBeta(uint64_t now,bool good){
 if(betaJob_==BetaJob::replyNoticeSeen){
  if(good&&code_==CURLE_OK&&http_==200&&replySeenSending_.account==replyNotices_.account){
   const auto path=replyPendingPath(replySeenSending_.account);
   const auto pending=loadReplyNoticeCursor(path.c_str());
   if(!path.empty()&&pending.account==replySeenSending_.account&&
      !reply_notices::cursorBefore(replySeenSending_.value,pending.value))sceIoRemove(path.c_str());
   if(reply_notices::cursorBefore(replyNotices_.seenCursor,replySeenSending_.value))
    replyNotices_.seenCursor=replySeenSending_.value;
  }
  replySeenSending_={};betaJob_=BetaJob::none;
  beta_profile::clear(betaJobToken_);beta_profile::clear(betaJobSecret_);beta_profile::clear(betaPayload_);
  return;
 }
 if(betaJob_==BetaJob::downloadTrial){
  const bool accepted=good&&code_==CURLE_OK&&betaDownloadReply_.has_value();
  betaDownloadRetryAt_=accepted?0:now+60000000ULL;
  if(accepted){
   betaDownloadConfirmed_=betaDownloadReply_;
   betaDownloadConfirmedApp_=active_;
   if(betaStatsId_==active_&&betaStats_.valid)
    betaStats_.downloads=std::max(betaStats_.downloads,*betaDownloadReply_);
   if(candidate){
    publicStatsCache_.confirmedDownload(active_,*betaDownloadReply_);
    accountStatsCache_.confirmedDownload(active_,*betaDownloadReply_);
    if(visible_.valid&&active_==wanted_)visible_.downloads=std::max(visible_.downloads,*betaDownloadReply_);
    catalogFacts_.confirmedDownload(active_,*betaDownloadReply_,now);
    confirmedRankChange(active_,CatalogRankRow{0,0,*betaDownloadReply_},now);
    // The server acknowledged the new total; no second catalog request.
    auto row=rankingVisible_.find(active_);
    if(row!=rankingVisible_.end())row->second.downloads=std::max(row->second.downloads,*betaDownloadReply_);
    else if(rankingVisible_.size()<4096&&catalogRankingId(active_)&&*betaDownloadReply_)
     rankingVisible_.emplace(active_,CatalogRankRow{0,0,*betaDownloadReply_});
   }
   betaDownloadAck_.swap(betaDownloadId_);
  }
  betaDownloadReply_.reset();
  betaDownloadId_.clear();
  if(!accepted||PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS)diagnostics::log(std::string("[Community Download] ")+(accepted?"count accepted":"waiting")+
   "; HTTP="+std::to_string(http_));
 }
 if(good){
  if(http_==401){
   if(!betaSession_.empty())diagnostics::log("[Community Account] session cleared: server rejected session");
   removeBetaSession();clearBetaRecovery();betaRestoring_=false;betaSessionPersisted_=false;betaActivity_={};
   ++betaSessionRevision_;replyNotices_={};replySeenToSend_={};replySeenSending_={};replyHistory_.clear();replyNoticeOptInIssued_=betaActivityDirty_=false;accountStatsCache_.clear();commentCache_.clearAccount();beta_profile::clear(betaSession_);resetBetaLink();betaStats_={};betaDownloadConfirmed_.reset();betaRatingRefresh_=false;betaDetailStatsAttempted_=false;betaMessage_="COMM_BETA_SIGNED_OUT";
  }else if(betaJob_==BetaJob::start){
   if(!betaLinkReceived_.secret.empty()){
    betaLink_=std::move(betaLinkReceived_);
    betaUntil_=now+uint64_t(betaLink_.expires)*1000000ULL;
    betaPollAt_=now+uint64_t(betaLink_.interval)*1000000ULL;
    betaMessage_="COMM_BETA_APPROVE";
   }else betaMessage_="COMM_BETA_ERROR";
  }else if(betaJob_==BetaJob::exchange){
   if(!betaSessionReceived_.empty()){
    ++betaSessionRevision_;replyNotices_={};replySeenToSend_={};replySeenSending_={};replyHistory_.clear();replyNoticeOptInIssued_=betaActivityDirty_=false;accountStatsCache_.clear();commentCache_.clearAccount();betaSession_.swap(betaSessionReceived_);
    if(!candidate)betaSessionUntil_=now+uint64_t(betaSecondsReceived_)*1000000ULL;
    betaRestoreRead_=true;betaSessionPersisted_=saveBetaSession(betaSession_);
    resetBetaLink();betaMessage_="COMM_BETA_LINKED";betaPosted_=true;
   }else if(http_==409){resetBetaLink();betaMessage_="COMM_BETA_EXPIRED";}
   else if(http_!=202){betaMessage_="COMM_BETA_ERROR";betaPollAt_=now+15000000ULL;}
  }else if(betaJob_==BetaJob::recovery){
   if(betaRecoveryVisible_){
    if(betaRecoveryReceivedValid_){
     betaRecoveryCodes_.swap(betaRecoveryReceived_);betaMessage_.clear();
    }else betaMessage_=http_==429?"COMM_RECOVERY_LIMIT":"COMM_RECOVERY_SEND_ERROR";
   }
  }else if(betaJob_==BetaJob::activity){
   if(betaActivityReceived_.valid){
    betaActivity_=std::move(betaActivityReceived_);betaActivityDirty_=false;
    if(replyNoticesReceived_.valid){
     replyNotices_=std::move(replyNoticesReceived_);
     replyHistory_=loadReplyHistory(replyNotices_.account);
     if(replyNotices_.sharedSeen){
      const auto path=replyPendingPath(replyNotices_.account);
      const auto pending=loadReplyNoticeCursor(path.c_str());
      if(pending.account==replyNotices_.account){
       if(reply_notices::cursorBefore(replyNotices_.seenCursor,pending.value)){
        replySeenToSend_=pending;
        if(!reply_notices::cursorBefore(pending.value,replyNotices_.cursor))
         for(auto& item:replyNotices_.items)item.opened=true;
       }else sceIoRemove(path.c_str());
      }
      // If the whole bounded window is hidden, advance it once per normal
      // startup so a long hidden prefix cannot permanently hide new replies.
      if(replyNotices_.items.empty()&&replyNotices_.more&&replySeenToSend_.value.empty())queueReplySeen();
     }

     const auto after=replyNoticeJobCursor_.account==replyNotices_.account?
      std::string_view(replyNoticeJobCursor_.value):std::string_view("0");
     if(!replyHistory_.empty()||!replyNotices_.items.empty()){
      reply_notices::mergeHistory(replyHistory_,replyNotices_,after);
      saveReplyHistory(replyNotices_.account,replyHistory_);
      if(!replyNotices_.items.empty()&&!replyNotices_.unread())saveReplyNoticeCursor(replyNotices_);
     }
    }
    if(betaRestoring_){
     if(!candidate)betaSessionUntil_=now+86400000000ULL; // Beta retains its TTL.
     betaRestoring_=false;betaMessage_="COMM_BETA_LINKED";
    }else if(betaMessage_=="COMM_ACCOUNT_ACTIVITY_ERROR")betaMessage_="COMM_BETA_LINKED";
   }else{
    if(!replyNoticeJobCursor_.value.empty())replyNoticeOptInIssued_=false;
    betaMessage_="COMM_ACCOUNT_ACTIVITY_ERROR";
   }
  }else if(betaJob_==BetaJob::signout){
   if(code_==CURLE_OK&&http_==200){
    removeBetaSession();betaSessionPersisted_=false;betaActivity_={};
    ++betaSessionRevision_;replyNotices_={};replySeenToSend_={};replySeenSending_={};replyHistory_.clear();replyNoticeOptInIssued_=betaActivityDirty_=false;accountStatsCache_.clear();commentCache_.clearAccount();beta_profile::clear(betaSession_);resetBetaLink();betaStats_={};betaDownloadConfirmed_.reset();betaRatingRefresh_=false;betaDetailStatsAttempted_=false;betaMessage_="COMM_BETA_SIGNED_OUT";
   }else betaMessage_="COMM_ACCOUNT_SIGN_OUT_ERROR";
  }else if(betaJob_==BetaJob::comments||betaJob_==BetaJob::replies){
   const bool loaded=receivedPage_.valid&&http_==200&&code_==CURLE_OK;
   finishCommentRead(now,loaded,true);
   if(!loaded)diagnostics::log(std::string("[Community] account GET ")+
    (commentReplies_?"replies":"comments")+" curl="+std::to_string(code_)+
    " HTTP="+std::to_string(http_)+" retry="+std::to_string(commentRetryPending()));
   if(betaCommentChecking_)betaMessage_=loaded?"COMM_COMMENT_CHECKED":"COMM_COMMENT_NOT_CONFIRMED";
   else if(betaCommentRefresh_)betaMessage_=loaded?"COMM_COMMENT_PUBLISHED":"COMM_COMMENT_REFRESH_FAILED";
  }else if(betaJob_==BetaJob::stats||betaJob_==BetaJob::vote){
   const bool vote=betaJob_==BetaJob::vote;
   if(vote&&code_==CURLE_OK&&http_==200)betaActivityDirty_=true;
   if(received_.valid){
    betaStats_=received_;betaStatsId_=active_;
    if(candidate){
     accountStatsCache_.remember(active_,received_);
     catalogFacts_.remember(active_,received_,now);
     if(!vote&&!betaCommentCountConfirmed_&&betaMessage_=="COMM_COMMENT_PUBLISHED"&&catalogRankingId(active_)){
      auto row=rankingVisible_.find(active_);
      if(row==rankingVisible_.end()&&rankingVisible_.size()<4096)
       row=rankingVisible_.emplace(active_,CatalogRankRow{}).first;
      if(row!=rankingVisible_.end()){row->second.comments=received_.comments;row->second.commentsConfirmed=true;}
     }
     if((betaRatingRefresh_||vote)&&received_.votes&&received_.average>=0.5&&received_.average<=5.0&&catalogRankingId(active_)){
      const auto score=static_cast<unsigned>(std::lround(received_.average*100.0));
      auto row=rankingVisible_.find(active_);
      if(row!=rankingVisible_.end()){
       row->second={score,received_.votes,std::max(row->second.downloads,received_.downloads),
                     received_.comments,true};
      }else if(rankingVisible_.size()<4096){
       rankingVisible_.emplace(active_,CatalogRankRow{score,received_.votes,received_.downloads,received_.comments,true});
      }
     }
    }
   }
   if((vote||betaRatingRefresh_)&&received_.valid&&received_.votes&&received_.average>=0.5&&received_.average<=5.0)
    confirmedRankChange(active_,CatalogRankRow{static_cast<unsigned>(std::lround(received_.average*100.0)),
                        received_.votes,received_.downloads},now);
   if(vote){
    // Old servers return only the saved score; read stats once in that case.
    betaRatingRefresh_=http_==200&&code_==CURLE_OK&&!received_.valid;
    betaMessage_=received_.valid?"COMM_RATING_SAVED":
      betaRatingRefresh_?"COMM_RATING_SENDING":"COMM_RATING_FAILED";
   }else if(betaRatingRefresh_){
    betaRatingRefresh_=false;
    if(betaMessage_!="COMM_RATING_UNCONFIRMED")
     betaMessage_=received_.valid?"COMM_RATING_SAVED":"COMM_RATING_REFRESH_FAILED";
   }
  }else if(betaJob_==BetaJob::post){
   betaPosted_=(http_==201||http_==200)&&code_==CURLE_OK;
   betaReplyPosted_=betaPosted_&&http_==201&&!betaPostedParent_.empty();
   betaCommentCountConfirmed_=betaPosted_&&betaCommentCountReply_.has_value();
   if(betaPosted_&&candidate){betaActivityDirty_=true;rankingRefresh_.change(now);}
   if(betaCommentCountConfirmed_){
    confirmedRankChange(active_,CatalogRankRow{0,0,0,*betaCommentCountReply_,true},now);
    auto row=rankingVisible_.find(active_);
    if(row==rankingVisible_.end()&&rankingVisible_.size()<4096&&catalogRankingId(active_))
     row=rankingVisible_.emplace(active_,CatalogRankRow{}).first;
    if(row!=rankingVisible_.end()){row->second.comments=*betaCommentCountReply_;row->second.commentsConfirmed=true;}
    if(betaStatsId_==active_&&betaStats_.valid)betaStats_.comments=*betaCommentCountReply_;
    if(visible_.valid&&active_==wanted_)visible_.comments=*betaCommentCountReply_;
    publicStatsCache_.confirmedCommentCount(active_,*betaCommentCountReply_);
    accountStatsCache_.confirmedCommentCount(active_,*betaCommentCountReply_);
   }
   betaCommentCheckPending_=!betaPosted_;
   betaMessage_=betaPosted_?"COMM_COMMENT_REFRESH":"COMM_COMMENT_NOT_CONFIRMED";
   diagnostics::log("[Community Comment] HTTP="+std::to_string(http_)+"; transport="+std::to_string(code_));
  }
 }else if(betaJob_==BetaJob::activity){
  if(!replyNoticeJobCursor_.value.empty())replyNoticeOptInIssued_=false;
  if(betaRestoring_)betaMessage_="COMM_ACCOUNT_ACTIVITY_ERROR";
 }else if(betaJob_==BetaJob::signout){
  betaMessage_="COMM_ACCOUNT_SIGN_OUT_ERROR";
 }else if(betaJob_==BetaJob::vote){
  if(candidate)betaActivityDirty_=true;
  // The server might have accepted a request that was cancelled locally.
  // Resync on next eligible view without repeating it.
  betaRatingRefresh_=true;betaMessage_="COMM_RATING_UNCONFIRMED";
 }else if(betaJob_==BetaJob::post){
  if(candidate)betaActivityDirty_=true;
  betaCommentCheckPending_=true;
  betaMessage_="COMM_COMMENT_NOT_CONFIRMED";
  diagnostics::log("[Community Comment] unconfirmed; HTTP="+std::to_string(http_)+"; transport="+std::to_string(code_));
 }else if(betaCommentRefresh_){
  betaMessage_=betaCommentChecking_?"COMM_COMMENT_NOT_CONFIRMED":"COMM_COMMENT_REFRESH_FAILED";
 }
 betaCommentChecking_=false;
 beta_profile::clear(betaRecoveryReceived_);betaRecoveryReceivedValid_=false;
 betaCommentRefresh_=false;betaActivityReceived_={};replyNoticesReceived_={};replyNoticeJobCursor_={};
 beta_profile::clear(betaSessionReceived_);beta_profile::clear(betaLinkReceived_.secret);
 beta_profile::clear(betaJobToken_);beta_profile::clear(betaJobSecret_);beta_profile::clear(betaPayload_);
 betaLinkReceived_={};betaSecondsReceived_=0;betaJob_=BetaJob::none;
}

}
