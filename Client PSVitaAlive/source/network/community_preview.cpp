#include "network/community_preview.hpp"
#include "diagnostic_logger.hpp"
#include "network/community_stage.hpp"
#ifdef PSVA_COMMENT_STAGE_ENABLED
#include "community_stage_config.hpp"
#else
namespace psvitaalive::stage_config { inline constexpr char origin[]="", ca[]=""; }
#endif
#include <curl/curl.h>
#include <psp2/kernel/processmgr.h>
#include <limits>
namespace psvitaalive {
namespace {
struct Buffer{std::string body;std::atomic<bool>* cancel;size_t max;};
size_t writeCb(char* p,size_t a,size_t b,void* u){auto& x=*static_cast<Buffer*>(u);if(a&&b>std::numeric_limits<size_t>::max()/a)return 0;size_t n=a*b;if(n>x.max-x.body.size()||x.cancel->load())return 0;x.body.append(p,n);return n;}
int progress(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<std::atomic<bool>*>(p)->load()?1:0;}
}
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
void CommunityPreview::tick(const std::string& id,bool allowed){
 const auto now=sceKernelGetProcessTimeWide();
 if(id!=wanted_){stageReady_=false;wanted_=id;visible_={};status_.clear();attempted_=false;due_=now+650000;cancel_.store(true);}
 if(!allowed)cancel_.store(true);
 if(thread_>=0&&done_.load(std::memory_order_acquire)){
  sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;
  if(active_==wanted_&&!cancel_.load()){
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
 if(allowed&&!wanted_.empty()&&wanted_.size()<=128&&!attempted_&&thread_<0&&now>=due_){attempted_=true;start(false);}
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
 stageReady_=false;stageSent_=false;stageStatus_.clear();stageStats_={};
 commentPage_={};commentStatus_.clear();
}
void CommunityPreview::shutdown(){cancel_.store(true);if(thread_>=0){sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;}clearStageCode(stageCode_);stagePayload_.clear();}
}
