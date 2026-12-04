#include "network/community_preview.hpp"
#include "diagnostic_logger.hpp"
#include "network/community_stage.hpp"
#ifdef PSVA_COMMENT_STAGE_ENABLED
#include "community_stage_config.hpp"
#else
namespace psvitaalive::stage_config { inline constexpr char origin[]="", ca[]="", betaOrigin[]=""; }
#endif
#include <curl/curl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/apputil.h>
#include <array>
#include <limits>
#include <openssl/rand.h>
namespace psvitaalive {
namespace {
// The title save partition is the only persistence backend. AppUtil uses a
// save-relative filename; direct reads need the canonical mount/root separator.
constexpr char betaSessionName[]="psva-accounts-beta-v1.session";
constexpr char betaSessionFile[]="savedata0:/psva-accounts-beta-v1.session";
constexpr char betaSessionTemp[]="savedata0:/psva-accounts-beta-v1.tmp";
constexpr char betaLegacyFile[]="savedata0:psva-accounts-beta-v1.session";
void removeBetaSession(){
 SceAppUtilSaveDataRemoveItem file{};
 file.dataPath=betaSessionName;
 sceAppUtilSaveDataDataRemove(nullptr,&file,1,nullptr);
 sceIoRemove(betaSessionTemp);sceIoRemove(betaSessionFile);sceIoRemove(betaLegacyFile);
}
int readBetaSession(const char* path,std::string& out){
 std::array<char,65> bytes{};
 const auto fd=sceIoOpen(path,SCE_O_RDONLY,0);
 if(fd<0)return fd;
 const auto n=sceIoRead(fd,bytes.data(),bytes.size());
 const auto closed=sceIoClose(fd);
 if(n==64&&closed>=0)out.assign(bytes.data(),64);
 for(volatile char& byte:bytes)byte=0;
 return closed<0?closed:n;
}
bool saveBetaSession(const std::string& token){
 if(!beta_profile::secretFormat(token))return false;
 auto verified=[&](){
  std::string saved;
  const bool match=readBetaSession(betaSessionFile,saved)==64&&saved==token;
  beta_profile::clear(saved);
  return match;
 };
 SceAppUtilSaveDataFile file{};
 file.filePath=betaSessionName; // relative to this title's save
 std::string payload=token;
 file.buf=payload.data();file.bufSize=static_cast<SceSize>(payload.size());
 file.mode=SCE_APPUTIL_SAVEDATA_DATA_SAVE_MODE_FILE;
 const int result=sceAppUtilSaveDataDataSave(nullptr,&file,1,nullptr,nullptr);
 beta_profile::clear(payload);
 if(result>=0&&verified())return true;
 // Some homebrew launchers expose savedata through I/O but not AppUtil.
 const auto fd=sceIoOpen(betaSessionTemp,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0600);
 if(fd>=0){
  const auto written=sceIoWrite(fd,token.data(),token.size());
  const auto closed=sceIoClose(fd);
  if(written==64&&closed>=0){
   if(sceIoRename(betaSessionTemp,betaSessionFile)<0){
    sceIoRemove(betaSessionFile);
    sceIoRename(betaSessionTemp,betaSessionFile);
   }
   sceIoSync("savedata0:",0);
  }
  sceIoRemove(betaSessionTemp);
  if(verified())return true;
 }
 diagnostics::log("[Community Account] savedata write not verified; AppUtil="+std::to_string(result));
 return false;
}
struct Buffer{std::string body;std::atomic<bool>* cancel;size_t max;};
size_t writeCb(char* p,size_t a,size_t b,void* u){auto& x=*static_cast<Buffer*>(u);if(a&&b>std::numeric_limits<size_t>::max()/a)return 0;size_t n=a*b;if(n>x.max-x.body.size()||x.cancel->load())return 0;x.body.append(p,n);return n;}
int progress(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<std::atomic<bool>*>(p)->load()?1:0;}
}
CommunityPreview::CommunityPreview():betaTransport_({stage_config::betaOrigin,stage_config::ca}){}
bool CommunityPreview::start(bool sending,bool comments,bool stage,bool stagePost){
 if(thread_>=0||wanted_.empty()||wanted_.size()>128)return false;
 active_=wanted_;sending_=sending;fetchingComments_=comments;stage_=stage;stagePost_=stagePost;receivedPage_={};done_.store(false);cancel_.store(false);received_={};http_=code_=0;
 thread_=sceKernelCreateThread("PSVACommunity",entry,0x10000100,128*1024,0,0,nullptr);
 if(thread_<0){status_="COMM_STATUS_WORKER";return false;}
 CommunityPreview* self=this;
 if(sceKernelStartThread(thread_,sizeof(self),&self)<0){sceKernelDeleteThread(thread_);thread_=-1;status_="COMM_STATUS_WORKER";return false;}
 if(!comments&&!stage)status_=sending?"COMM_STATUS_SENDING":"COMM_STATUS_LOADING";
 return true;
}
int CommunityPreview::entry(SceSize,void* arg){auto* self=*static_cast<CommunityPreview**>(arg);self->run();self->done_.store(true,std::memory_order_release);return 0;}
void CommunityPreview::run(){
 if(betaJob_!=BetaJob::none){runBeta();return;}
 auto rc=curl_global_init(CURL_GLOBAL_DEFAULT);if(rc!=CURLE_OK){code_=rc;return;}
 CURL* h=curl_easy_init();if(!h){code_=CURLE_FAILED_INIT;return;}
 Buffer buf{{},&cancel_,fetchingComments_?CommunityPageBytes:4096};long http=0;
 const auto& target=fetchingComments_?commentTarget_:active_;
 char* escaped=curl_easy_escape(h,target.c_str(),static_cast<int>(target.size()));
 if(!escaped){curl_easy_cleanup(h);code_=CURLE_OUT_OF_MEMORY;return;}
 std::string url="https://api-psvitaalive.vegettosandev.com/v1/";
 if(stage_)url=std::string(stage_config::origin)+"/v1/";
 url+=fetchingComments_&&commentReplies_?"comments/":"apps/";
 url+=escaped;curl_free(escaped);
 if(fetchingComments_){
  url+=commentReplies_?"/replies?limit=4":"/comments?limit=4";
  if(!commentCursor_.empty())url+="&cursor="+commentCursor_; // Validated base64url.
 }else url+="/stats";
 if(stagePost_)url=std::string(stage_config::origin)+"/v1/preview/vita-comment";
 curl_slist* headers=nullptr;
 auto cleanup=[&](){curl_slist_free_all(headers);curl_easy_cleanup(h);};
#define OPT(k,v) do{rc=curl_easy_setopt(h,k,v);if(rc!=CURLE_OK){code_=rc;cleanup();return;}}while(0)
 OPT(CURLOPT_URL,url.c_str());
 if(stage_){
#if LIBCURL_VERSION_NUM >= 0x074d00
  curl_blob ca{const_cast<char*>(stage_config::ca),sizeof(stage_config::ca)-1,CURL_BLOB_NOCOPY};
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
 rc=cancel_.load()?CURLE_ABORTED_BY_CALLBACK:curl_easy_perform(h);
 curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&http);http_=static_cast<int>(http);code_=rc;cleanup();
 if(!sending_&&!stagePost_&&rc==CURLE_OK&&http==200){
  if(fetchingComments_)parseCommunityPage(buf.body,commentTarget_,commentReplies_,receivedPage_);
  else parseCommunityStats(buf.body,active_,received_);
 }
}
void CommunityPreview::tick(const std::string& id,bool allowed,bool loadPublicStats){
 const auto now=sceKernelGetProcessTimeWide();
 if(id!=wanted_){resetBetaLink();stageReady_=false;wanted_=id;visible_={};status_.clear();attempted_=false;due_=now+650000;cancel_.store(true);}
 if(!allowed)cancel_.store(true);
 if(betaLinked()&&now>=betaSessionUntil_&&thread_<0){
  removeBetaSession();betaSessionPersisted_=false;betaActivity_={};
  beta_profile::clear(betaSession_);betaStats_={};betaMessage_="COMM_BETA_SIGNED_OUT";
 }
 if(thread_>=0&&done_.load(std::memory_order_acquire)){
  sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;
  if(betaJob_!=BetaJob::none){
   finishBeta(now,active_==wanted_&&!cancel_.load());
  }else if(active_==wanted_&&!cancel_.load()){
   if(stagePost_){
    stageSent_=code_==CURLE_OK&&http_==201;
    stageStatus_=stageSent_?"COMM_STAGE_SENT":"COMM_STAGE_SEND_ERROR";
    diagnostics::log("[Community Stage] POST curl="+std::to_string(code_)+" HTTP="+std::to_string(http_));
   }else if(fetchingComments_){
    if(stage_)stageReady_=receivedPage_.valid&&code_==CURLE_OK&&http_==200;
    if(receivedPage_.valid)commentPage_=std::move(receivedPage_);
    commentStatus_=commentPage_.valid&&code_==0&&http_==200?"COMM_PAGE_LIVE":"COMM_PAGE_ERROR";
    diagnostics::log("[Community] GET "+std::string(commentReplies_?"replies":"comments")+" curl="+std::to_string(code_)+" HTTP="+std::to_string(http_)+" parsed="+std::to_string(commentPage_.valid&&code_==0&&http_==200));
   }else if(stage_){
    stageStats_=received_;
    diagnostics::log("[Community Stage] GET stats curl="+std::to_string(code_)+" HTTP="+std::to_string(http_));
   }else if(sending_)status_=code_==0&&http_==405?"COMM_STATUS_POST_OK":code_==CURLE_SSL_CONNECT_ERROR?"COMM_STATUS_TLS":"COMM_STATUS_POST_FAIL";
   else{visible_=received_;status_=visible_.valid?"COMM_STATUS_LIVE":http_==404?"COMM_STATUS_MISSING":code_==CURLE_SSL_CONNECT_ERROR?"COMM_STATUS_TLS":"COMM_STATUS_UNAVAILABLE";}
   if(!fetchingComments_&&!stage_)diagnostics::log("[Community] "+active_+" "+(sending_?"POST":"GET")+" curl="+std::to_string(code_)+" HTTP="+std::to_string(http_)+(sending_?std::string(" expected405=")+std::to_string(code_==0&&http_==405):std::string(" parsed=")+std::to_string(received_.valid)));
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
 if(loadPublicStats&&allowed&&!wanted_.empty()&&wanted_.size()<=128&&!attempted_&&thread_<0&&now>=due_){attempted_=true;start(false);}
}
void CommunityPreview::refresh(){if(thread_<0){attempted_=false;due_=0;}}
bool CommunityPreview::sendTest(){return start(true);}
bool CommunityPreview::stageAvailable(){
#if LIBCURL_VERSION_NUM >= 0x074d00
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
bool CommunityPreview::requestComments(const std::string& target,bool replies,const std::string& cursor,bool stage){
 if(thread_>=0||!comment_detail::routeId(target)||cursor.size()>2048)return false;
 if(stage){
  if(!stageAvailable()||wanted_!="dragon-ball-tap-battle"||target!=(replies?"psva-preview-root":"dragon-ball-tap-battle"))return false;
 }else if(!replies&&target!=wanted_)return false;
 for(const char c:cursor)if(!((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'||c=='-'))return false;
 commentTarget_=target;commentReplies_=replies;commentCursor_=cursor;commentPage_={};
 if(!start(false,true,stage)){commentStatus_="COMM_PAGE_ERROR";return false;}
 commentStatus_="COMM_STATUS_LOADING";return true;
}
void CommunityPreview::clearComments(){
 if(commentsBusy()||(thread_>=0&&stage_))cancel_.store(true);
 if(thread_>=0&&(betaJob_==BetaJob::start||betaJob_==BetaJob::exchange||betaJob_==BetaJob::stats))cancel_.store(true);
 stageReady_=false;stageSent_=false;stageStatus_.clear();stageStats_={};
 commentPage_={};commentStatus_.clear();
 if(betaMessage_=="COMM_COMMENT_REFRESH")betaMessage_="COMM_BETA_SAVED";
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
void CommunityPreview::loadBetaSession(){
 if(betaRestoreRead_||!accountBetaAvailable()||thread_>=0||wanted_!="dragon-ball-tap-battle")return;
 betaRestoreRead_=true;
 if(!betaSession_.empty())return;
 std::string stored;
 int n=readBetaSession(betaSessionFile,stored);
 if(n<0)n=readBetaSession(betaLegacyFile,stored);
 if(n==64&&beta_profile::secretFormat(stored)){
  betaSession_.swap(stored);betaSessionPersisted_=true;betaRestoring_=true;
 }else if(n>=0)removeBetaSession();
 else diagnostics::log("[Community Account] no readable savedata session; I/O="+std::to_string(n));
 beta_profile::clear(stored);
}
bool CommunityPreview::requestBetaActivity(){
 if(betaSession_.empty()||thread_>=0||!launchBeta(BetaJob::activity))return false;
 if(betaRestoring_)betaMessage_="COMM_ACCOUNT_RESTORING";
 return true;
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
 if(!accountBetaAvailable()||thread_>=0||wanted_!="dragon-ball-tap-battle")return false;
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
bool CommunityPreview::requestBetaComments(const std::string& target,bool replies,const std::string& cursor,bool keepPage){
 if(!betaLinked()||thread_>=0||!comment_detail::routeId(target)||(!replies&&target!=wanted_)||cursor.size()>512)return false;
 commentTarget_=target;commentCursor_=cursor;commentReplies_=replies;
 if(!keepPage)commentPage_={};
 if(!launchBeta(replies?BetaJob::replies:BetaJob::comments)){
  if(keepPage)betaMessage_="COMM_COMMENT_REFRESH_FAILED";
  return false;
 }
 betaCommentRefresh_=keepPage;
 if(!keepPage)commentStatus_="COMM_STATUS_LOADING";
 return true;
}
bool CommunityPreview::requestBetaStats(){
 return betaLinked()&&thread_<0&&launchBeta(BetaJob::stats);
}
bool CommunityPreview::sendBetaComment(const std::string& draft,const std::string& parent){
 if(!betaLinked()||thread_>=0)return false;
 std::string payload;
 if((!parent.empty()&&(parent.size()!=69||parent.compare(0,5,"beta-")!=0||!beta_profile::secretFormat(parent.substr(5))))||
     !stageCommentPayload(draft,payload,betaCommentMaxCharacters)){betaMessage_="COMM_BETA_ERROR";return false;}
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
 betaPayload_=std::move(payload);betaMessage_="COMM_COMMENT_SENDING";
 return launchBeta(BetaJob::post);
}
bool CommunityPreview::sendBetaRating(int score){
 if(!betaLinked()||thread_>=0||score<1||score>5)return false;
 betaPayload_="{\"score\":"+std::to_string(score)+"}";betaMessage_="COMM_STAGE_SENDING";
 return launchBeta(BetaJob::vote);
}
void CommunityPreview::runBeta(){
 if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)return;
 using ::psva::beta::Route;
 ::psva::beta::Reply reply;
 if(!betaTransport_.verified()&&!betaTransport_.request(Route::health,{},{},{},{},cancel_,reply)){
  code_=reply.transport;return;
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
  default:return;
 }
 const bool received=betaTransport_.request(route,id,page,token,payload,cancel_,reply);
 beta_profile::clear(payload);
 code_=reply.transport;http_=static_cast<int>(reply.status);
 if(!received)return;
 if(betaJob_==BetaJob::start&&http_==201){
  if(!beta_profile::begin(reply.body,betaLinkReceived_))beta_profile::clear(betaLinkReceived_.secret);
 }else if(betaJob_==BetaJob::exchange&&http_==201){
  if(!beta_profile::linked(reply.body,betaSessionReceived_,betaSecondsReceived_))beta_profile::clear(betaSessionReceived_);
 }else if((betaJob_==BetaJob::comments||betaJob_==BetaJob::replies)&&http_==200){
  parseCommunityPage(reply.body,commentTarget_,betaJob_==BetaJob::replies,receivedPage_);
 }else if(betaJob_==BetaJob::recovery&&http_==201){
  betaRecoveryReceivedValid_=beta_profile::recovery(reply.body,betaRecoveryReceived_);
 }else if(betaJob_==BetaJob::activity&&http_==200){
  beta_profile::activity(reply.body,betaActivityReceived_);
 }else if(betaJob_==BetaJob::stats&&http_==200){
  parseCommunityStats(reply.body,active_,received_);
 }
}
void CommunityPreview::finishBeta(uint64_t now,bool good){
 if(good){
  if(http_==401){
   removeBetaSession();clearBetaRecovery();betaRestoring_=false;betaSessionPersisted_=false;betaActivity_={};
   beta_profile::clear(betaSession_);resetBetaLink();betaStats_={};betaMessage_="COMM_BETA_SIGNED_OUT";
  }else if(betaJob_==BetaJob::start){
   if(!betaLinkReceived_.secret.empty()){
    betaLink_=std::move(betaLinkReceived_);
    betaUntil_=now+uint64_t(betaLink_.expires)*1000000ULL;
    betaPollAt_=now+uint64_t(betaLink_.interval)*1000000ULL;
    betaMessage_="COMM_BETA_APPROVE";
   }else betaMessage_="COMM_BETA_ERROR";
  }else if(betaJob_==BetaJob::exchange){
   if(!betaSessionReceived_.empty()){
    betaSession_.swap(betaSessionReceived_);betaSessionUntil_=now+uint64_t(betaSecondsReceived_)*1000000ULL;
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
    betaActivity_=std::move(betaActivityReceived_);
    if(betaRestoring_){
     betaSessionUntil_=now+86400000000ULL; // Server expiry/revocation remains authoritative.
     betaRestoring_=false;betaMessage_="COMM_BETA_LINKED";
    }else if(betaMessage_=="COMM_ACCOUNT_ACTIVITY_ERROR")betaMessage_="COMM_BETA_LINKED";
   }else betaMessage_="COMM_ACCOUNT_ACTIVITY_ERROR";
  }else if(betaJob_==BetaJob::signout){
   if(code_==CURLE_OK&&http_==200){
    removeBetaSession();betaSessionPersisted_=false;betaActivity_={};
    beta_profile::clear(betaSession_);resetBetaLink();betaStats_={};betaMessage_="COMM_BETA_SIGNED_OUT";
   }else betaMessage_="COMM_ACCOUNT_SIGN_OUT_ERROR";
  }else if(betaJob_==BetaJob::comments||betaJob_==BetaJob::replies){
   const bool loaded=receivedPage_.valid;
   if(loaded)commentPage_=std::move(receivedPage_);
   commentStatus_=loaded?"COMM_PAGE_LIVE":"COMM_PAGE_ERROR";
   if(betaCommentRefresh_)betaMessage_=loaded?"COMM_COMMENT_PUBLISHED":"COMM_COMMENT_REFRESH_FAILED";
  }else if(betaJob_==BetaJob::stats){
   if(received_.valid)betaStats_=received_;
  }else if(betaJob_==BetaJob::post||betaJob_==BetaJob::vote){
   const bool sent=(http_==201||http_==200)&&code_==CURLE_OK;
   betaPosted_=sent;
   betaMessage_=betaJob_==BetaJob::post
    ?(sent?"COMM_COMMENT_REFRESH":"COMM_STAGE_SEND_ERROR")
    :(sent?"COMM_BETA_SAVED":"COMM_BETA_ERROR");
  }
 }else if(betaJob_==BetaJob::activity){
  if(betaRestoring_)betaMessage_="COMM_ACCOUNT_ACTIVITY_ERROR";
 }else if(betaJob_==BetaJob::signout){
  betaMessage_="COMM_ACCOUNT_SIGN_OUT_ERROR";
 }else if(betaJob_==BetaJob::post){
  betaMessage_="COMM_STAGE_SEND_ERROR";
 }else if(betaCommentRefresh_){
  betaMessage_="COMM_COMMENT_REFRESH_FAILED";
 }
 beta_profile::clear(betaRecoveryReceived_);betaRecoveryReceivedValid_=false;
 betaCommentRefresh_=false;betaActivityReceived_={};
 beta_profile::clear(betaSessionReceived_);beta_profile::clear(betaLinkReceived_.secret);
 beta_profile::clear(betaJobToken_);beta_profile::clear(betaJobSecret_);beta_profile::clear(betaPayload_);
 betaLinkReceived_={};betaSecondsReceived_=0;betaJob_=BetaJob::none;
}

}
