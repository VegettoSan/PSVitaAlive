#include "network/community_preview.hpp"
#include "diagnostic_logger.hpp"
#include <curl/curl.h>
#include <psp2/kernel/processmgr.h>
#include <limits>
namespace psvitaalive {
namespace {
struct Buffer{std::string body;std::atomic<bool>* cancel;size_t max;};
size_t writeCb(char* p,size_t a,size_t b,void* u){auto& x=*static_cast<Buffer*>(u);if(a&&b>std::numeric_limits<size_t>::max()/a)return 0;size_t n=a*b;if(n>x.max-x.body.size()||x.cancel->load())return 0;x.body.append(p,n);return n;}
int progress(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<std::atomic<bool>*>(p)->load()?1:0;}
}
bool CommunityPreview::start(bool sending,bool comments){
 if(thread_>=0||wanted_.empty()||wanted_.size()>128)return false;
 active_=wanted_;sending_=sending;fetchingComments_=comments;receivedPage_={};done_.store(false);cancel_.store(false);received_={};http_=code_=0;
 thread_=sceKernelCreateThread("PSVACommunity",entry,0x10000100,128*1024,0,0,nullptr);
 if(thread_<0){status_="COMM_STATUS_WORKER";return false;}
 CommunityPreview* self=this;
 if(sceKernelStartThread(thread_,sizeof(self),&self)<0){sceKernelDeleteThread(thread_);thread_=-1;status_="COMM_STATUS_WORKER";return false;}
 if(!comments)status_=sending?"COMM_STATUS_SENDING":"COMM_STATUS_LOADING";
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
 url+=fetchingComments_&&commentReplies_?"comments/":"apps/";
 url+=escaped;curl_free(escaped);
 if(fetchingComments_){
  url+=commentReplies_?"/replies?limit=4":"/comments?limit=4";
  if(!commentCursor_.empty())url+="&cursor="+commentCursor_; // Validated base64url.
 }else url+="/stats";
 curl_slist* headers=nullptr;
 auto cleanup=[&](){curl_slist_free_all(headers);curl_easy_cleanup(h);};
#define OPT(k,v) do{rc=curl_easy_setopt(h,k,v);if(rc!=CURLE_OK){code_=rc;cleanup();return;}}while(0)
 OPT(CURLOPT_URL,url.c_str());OPT(CURLOPT_SSL_VERIFYPEER,0L);OPT(CURLOPT_SSL_VERIFYHOST,0L);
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
 if(sending_){
  headers=curl_slist_append(nullptr,"Content-Type: application/json");
  if(!headers){code_=CURLE_OUT_OF_MEMORY;cleanup();return;}
  OPT(CURLOPT_HTTPHEADER,headers);OPT(CURLOPT_POST,1L);OPT(CURLOPT_POSTFIELDS,"{\"test\":true}");OPT(CURLOPT_POSTFIELDSIZE,13L);
 }else OPT(CURLOPT_HTTPGET,1L);
#undef OPT
 rc=cancel_.load()?CURLE_ABORTED_BY_CALLBACK:curl_easy_perform(h);
 curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&http);http_=static_cast<int>(http);code_=rc;cleanup();
 if(!sending_&&rc==CURLE_OK&&http==200){
  if(fetchingComments_)parseCommunityPage(buf.body,commentTarget_,commentReplies_,receivedPage_);
  else parseCommunityStats(buf.body,active_,received_);
 }
}
void CommunityPreview::tick(const std::string& id,bool allowed){
 const auto now=sceKernelGetProcessTimeWide();
 if(id!=wanted_){wanted_=id;visible_={};status_.clear();attempted_=false;due_=now+650000;cancel_.store(true);}
 if(!allowed)cancel_.store(true);
 if(thread_>=0&&done_.load(std::memory_order_acquire)){
  sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;
  if(active_==wanted_&&!cancel_.load()){
   if(fetchingComments_){
    if(receivedPage_.valid)commentPage_=std::move(receivedPage_);
    commentStatus_=commentPage_.valid&&code_==0&&http_==200?"COMM_PAGE_LIVE":"COMM_PAGE_ERROR";
    diagnostics::log("[Community] GET "+std::string(commentReplies_?"replies":"comments")+" curl="+std::to_string(code_)+" HTTP="+std::to_string(http_)+" parsed="+std::to_string(commentPage_.valid&&code_==0&&http_==200));
   }else if(sending_)status_=code_==0&&http_==405?"COMM_STATUS_POST_OK":code_==CURLE_SSL_CONNECT_ERROR?"COMM_STATUS_TLS":"COMM_STATUS_POST_FAIL";
   else{visible_=received_;status_=visible_.valid?"COMM_STATUS_LIVE":http_==404?"COMM_STATUS_MISSING":code_==CURLE_SSL_CONNECT_ERROR?"COMM_STATUS_TLS":"COMM_STATUS_UNAVAILABLE";}
   if(!fetchingComments_)diagnostics::log("[Community] "+active_+" "+(sending_?"POST":"GET")+" curl="+std::to_string(code_)+" HTTP="+std::to_string(http_)+(sending_?std::string(" expected405=")+std::to_string(code_==0&&http_==405):std::string(" parsed=")+std::to_string(received_.valid)));
  }else if(active_==wanted_&&!sending_&&!fetchingComments_){attempted_=false;due_=now+650000;}
  sending_=false;fetchingComments_=false;active_.clear();received_={};receivedPage_={};
 }
 if(allowed&&!wanted_.empty()&&wanted_.size()<=128&&!attempted_&&thread_<0&&now>=due_){attempted_=true;start(false);}
}
void CommunityPreview::refresh(){if(thread_<0){attempted_=false;due_=0;}}
bool CommunityPreview::sendTest(){return start(true);}
bool CommunityPreview::requestComments(const std::string& target,bool replies,const std::string& cursor){
 if(thread_>=0||!comment_detail::routeId(target)||cursor.size()>2048||(!replies&&target!=wanted_))return false;
 for(const char c:cursor)if(!((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'||c=='-'))return false;
 commentTarget_=target;commentReplies_=replies;commentCursor_=cursor;commentPage_={};
 if(!start(false,true)){commentStatus_="COMM_PAGE_ERROR";return false;}
 commentStatus_="COMM_STATUS_LOADING";return true;
}
void CommunityPreview::clearComments(){
 if(commentsBusy())cancel_.store(true);
 commentPage_={};commentStatus_.clear();
}
void CommunityPreview::shutdown(){cancel_.store(true);if(thread_>=0){sceKernelWaitThreadEnd(thread_,nullptr,nullptr);sceKernelDeleteThread(thread_);thread_=-1;}}
}
