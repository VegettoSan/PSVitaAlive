#pragma once
// Candidate for the Vita community worker; not wired into the VPK yet.
// The integration must take this config only from the signed/packaged build,
// never from a catalog entry, user preference, URL or server response.
#include <curl/curl.h>
#include <atomic>
#include <cstddef>
#include <string>
#include <string_view>

namespace psva::beta {
enum class Route { health, deviceStart, deviceExchange, signout, accountActivity, rotateRecovery, downloadTrial,
                   comments, replies, stats, postComment, editComment, vote, report, replyNoticeSeen };
struct Config { std::string_view origin, caPem; };
struct Target { std::string path; const char* method; bool bearer; bool body; };
inline bool hostChar(char c) {
    return (c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-';
}
inline bool trustedBuildOrigin(std::string_view origin) {
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    return origin=="https://accounts.vegettosandev.com";
#else
    constexpr std::string_view prefix="https://";
    if(origin.size()<=prefix.size()||origin.substr(0,prefix.size())!=prefix||
        origin=="https://api-psvitaalive.vegettosandev.com"||
        origin=="https://psvitaalive-dbtb-preview.juanpinzon500.workers.dev") return false;
    bool dot=false, labelStart=true;
    char prev=0;
    for(char c:origin.substr(prefix.size())){
        if(c=='.'){
            if(labelStart||prev=='-')return false;
            dot=true;labelStart=true;
        }else {
            if(!hostChar(c)||(labelStart&&c=='-'))return false;
            labelStart=false;
        }
        prev=c;
    }
    return dot&&!labelStart&&prev!='-'&&origin.size()<=140;
#endif
}
inline bool validSession(std::string_view value) {
    if(value.size()!=64)return false;
    for(char c:value)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    return true;
}
inline std::string urlSegment(std::string_view id) {
    if(id.empty()||id.size()>128||id=="."||id==".."||id.front()==' '||id.back()==' ')return {};
    std::string out;
    for(unsigned char c:id){
        if(c<32||c==127||c=='/'||c=='\\')return {};
        if(hostChar(static_cast<char>(c))||(c>='A'&&c<='Z')||c=='_'||c=='.'||c=='~')out+=char(c);
        else{constexpr char h[]="0123456789ABCDEF";out+='%';out+=h[c>>4];out+=h[c&15];}
    }
    return out;
}
inline Target target(Route route,std::string_view id={},std::string_view page={},bool stickers=false,bool omitTotal=false) {
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    constexpr auto p="/v1/accounts/";
#else
    constexpr auto p="/v1/beta/";
#endif
    if(route==Route::health)return {std::string(p)+"health","GET",false,false};
    if(route==Route::deviceStart)return {std::string(p)+"device/start","POST",false,false};
    if(route==Route::deviceExchange)return {std::string(p)+"device/exchange","POST",false,true};
    if(route==Route::signout)return {std::string(p)+"auth/logout","POST",true,false};
    if(route==Route::accountActivity)return {std::string(p)+"me/activity","GET",true,false};
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    if(route==Route::replyNoticeSeen)return {std::string(p)+"reply-notices/seen","POST",true,true};
#else
    if(route==Route::downloadTrial)return {std::string(p)+"download-trial","POST",true,true};
#endif
    if(route==Route::rotateRecovery)return {std::string(p)+"me/recovery-codes","POST",true,false};
    const auto key=urlSegment(id);
    if(key.empty()||page.size()>512)return {};
    std::string query="?limit=10";
    for(const char c:page)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return {};
    if(!page.empty())query+="&cursor="+std::string(page);
    const bool commentPage=route==Route::comments||route==Route::replies;
    if(stickers&&commentPage)query+="&stickers=1";
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    if(omitTotal&&commentPage&&!page.empty())query+="&total=omit";
#else
    (void)omitTotal;
#endif
    if(route==Route::comments)return {std::string(p)+"apps/"+key+"/comments"+query,"GET",true,false};
    if(route==Route::replies)return {std::string(p)+"comments/"+key+"/replies"+query,"GET",true,false};
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    if(route==Route::downloadTrial)return {std::string(p)+"apps/"+key+"/download-events","POST",true,true};
#endif
    if(route==Route::stats)return {std::string(p)+"apps/"+key+"/stats","GET",true,false};
    if(route==Route::postComment)return {std::string(p)+"apps/"+key+"/comments","POST",true,true};
    if(route==Route::editComment)return {std::string(p)+"comments/"+key,"PATCH",true,true};
    if(route==Route::vote)return {std::string(p)+"apps/"+key+"/rating","PUT",true,true};
    if(route==Route::report)return {std::string(p)+"comments/"+key+"/report","POST",true,true};
    return {};
}
inline void wipe(char* p,std::size_t n) {
    volatile char* bytes=p;
    for(std::size_t i=0;i<n;++i)bytes[i]=0;
}
struct Reply {
    CURLcode transport=CURLE_FAILED_INIT;
    long status=0;
    bool attempted=false;
    std::string body; // May hold a one-time device code or session; do not log or persist.
    void clear(){wipe(body.data(),body.size());body.clear();status=0;}
    ~Reply(){clear();}
    Reply()=default;
    Reply(const Reply&)=delete;
    Reply& operator=(const Reply&)=delete;
};
class Transport {
    Config config_;
    bool verified_=false;
    struct Output { Reply* reply; const std::atomic<bool>* cancel; std::size_t limit; };
    static std::size_t read(char* data,std::size_t size,std::size_t count,void* pointer){
        auto& ctx=*static_cast<Output*>(pointer);
        const auto remaining=ctx.limit-ctx.reply->body.size();
        if(ctx.cancel->load()||(count&&size>remaining/count))return 0;
        const auto n=size*count;ctx.reply->body.append(data,n);return n;
    }
    static int progress(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t){
        return static_cast<const std::atomic<bool>*>(p)->load()?1:0;
    }
public:
    explicit Transport(Config config):config_(config){}
    bool verified()const{return verified_;}
    // Invoke off render in the existing queue-aware worker. Caller must have
    // initialized the existing shared curl lifecycle and must discard replies
    // that complete after a UI/account change. No automatic retry.
    bool request(Route op,std::string_view id,std::string_view page,
                 std::string_view token,std::string_view jsonBody,
                 const std::atomic<bool>& cancel,Reply& reply,bool stickers=false,bool omitTotal=false,
                 std::string_view replyCursor={},std::string_view replyAccount={},bool sharedSeen=false) {
        reply.clear();
        reply.transport=CURLE_FAILED_INIT;
        reply.attempted=false;
        const auto dest=target(op,id,page,stickers,omitTotal);
        if(op==Route::health)verified_=false;
        const auto safeHeader=[](std::string_view value){
            if(value.size()>80)return false;
            for(char c:value)if(!hostChar(c)&&!(c>='A'&&c<='Z')&&c!='_')return false;
            return true;
        };
        if(sharedSeen&&(op!=Route::accountActivity||replyCursor.empty()))return false;
        if((!replyCursor.empty()||!replyAccount.empty())&&
            (op!=Route::accountActivity||replyCursor.empty()||!safeHeader(replyCursor)||!safeHeader(replyAccount)))return false;
        if(cancel.load()||dest.path.empty()||!trustedBuildOrigin(config_.origin)||
            config_.caPem.empty()||config_.caPem.size()>524288||
            config_.caPem.find("-----BEGIN CERTIFICATE-----")==std::string_view::npos||
            (op!=Route::health&&!verified_)||
            (dest.bearer?!validSession(token):!token.empty())||
            (dest.body?(jsonBody.empty()||jsonBody.size()>4096):!jsonBody.empty()))return false;
#if LIBCURL_VERSION_NUM < 0x074d00
        reply.transport=CURLE_NOT_BUILT_IN;return false;
#else
        CURL* curl=curl_easy_init();
        if(!curl)return false;
        curl_slist* list=nullptr;
        auto done=[&](){
            for(auto* v=list;v;v=v->next){std::size_t n=0;while(v->data[n])++n;wipe(v->data,n);}
            curl_slist_free_all(list);curl_easy_cleanup(curl);
        };
        const std::string url=std::string(config_.origin)+dest.path;
        curl_blob ca{const_cast<char*>(config_.caPem.data()),config_.caPem.size(),CURL_BLOB_NOCOPY};
        Output output{&reply,&cancel,(op==Route::comments||op==Route::replies||!replyCursor.empty())?32768U:4096U};
#define PSVA_BETA_OPT(option,value) do { reply.transport=curl_easy_setopt(curl,option,value); \
         if(reply.transport!=CURLE_OK){verified_=false;done();return false;} } while(0)
        PSVA_BETA_OPT(CURLOPT_URL,url.c_str());
        PSVA_BETA_OPT(CURLOPT_SSL_VERIFYPEER,1L);
        PSVA_BETA_OPT(CURLOPT_SSL_VERIFYHOST,2L);
        PSVA_BETA_OPT(CURLOPT_CAINFO_BLOB,&ca);
        PSVA_BETA_OPT(CURLOPT_CAINFO,static_cast<const char*>(nullptr));
        PSVA_BETA_OPT(CURLOPT_CAPATH,static_cast<const char*>(nullptr));
        PSVA_BETA_OPT(CURLOPT_SSLVERSION,CURL_SSLVERSION_TLSv1_2);
#if LIBCURL_VERSION_NUM >= 0x075500
        PSVA_BETA_OPT(CURLOPT_PROTOCOLS_STR,"https");
        PSVA_BETA_OPT(CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
        PSVA_BETA_OPT(CURLOPT_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));
        PSVA_BETA_OPT(CURLOPT_REDIR_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));
#endif
        PSVA_BETA_OPT(CURLOPT_FOLLOWLOCATION,0L);
        PSVA_BETA_OPT(CURLOPT_PROXY,"");
        PSVA_BETA_OPT(CURLOPT_NOSIGNAL,1L);
        PSVA_BETA_OPT(CURLOPT_CONNECTTIMEOUT,5L);
        PSVA_BETA_OPT(CURLOPT_TIMEOUT,10L);
        PSVA_BETA_OPT(CURLOPT_WRITEFUNCTION,read);
        PSVA_BETA_OPT(CURLOPT_WRITEDATA,&output);
        PSVA_BETA_OPT(CURLOPT_NOPROGRESS,0L);
        PSVA_BETA_OPT(CURLOPT_XFERINFOFUNCTION,progress);
        PSVA_BETA_OPT(CURLOPT_XFERINFODATA,&cancel);
        // Credentials are attached only after the strict TLS options succeeded.
        if(dest.bearer){
            std::string header="Authorization: Bearer "+std::string(token);
            list=curl_slist_append(nullptr,header.c_str());wipe(header.data(),header.size());
            if(!list){done();return false;}
        }
        if(sharedSeen){
            auto* next=curl_slist_append(list,"X-PSVA-Reply-Protocol: 2");
            if(!next){done();return false;} list=next;
        }
        if(!replyCursor.empty()){
            const std::string header="X-PSVA-Reply-Cursor: "+std::string(replyCursor);
            auto* next=curl_slist_append(list,header.c_str());
            if(!next){done();return false;} list=next;
            if(!replyAccount.empty()){
                const std::string accountHeader="X-PSVA-Reply-Account: "+std::string(replyAccount);
                next=curl_slist_append(list,accountHeader.c_str());
                if(!next){done();return false;} list=next;
            }
        }
        if(op==Route::comments||op==Route::replies||op==Route::stats||op==Route::vote){
            auto* next=curl_slist_append(list,"X-PSVA-Comment-Rating: 3");
            if(!next){done();return false;} list=next;
        }
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        if(op==Route::postComment||op==Route::vote){
            auto* next=curl_slist_append(list,"X-PSVA-Mutation-Stats: 1");
            if(!next){done();return false;} list=next;
        }
#endif
        if(dest.body){
            auto* next=curl_slist_append(list,"Content-Type: application/json");
            if(!next){done();return false;} list=next;
            PSVA_BETA_OPT(CURLOPT_POSTFIELDS,jsonBody.data());
            PSVA_BETA_OPT(CURLOPT_POSTFIELDSIZE,static_cast<long>(jsonBody.size()));
        }
        if(list)PSVA_BETA_OPT(CURLOPT_HTTPHEADER,list);
        PSVA_BETA_OPT(CURLOPT_CUSTOMREQUEST,dest.method);
#undef PSVA_BETA_OPT
        reply.attempted=!cancel.load();
        reply.transport=reply.attempted?curl_easy_perform(curl):CURLE_ABORTED_BY_CALLBACK;
        curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&reply.status);
        done();
        if(reply.transport!=CURLE_OK){verified_=false;reply.clear();return false;}
        if(op==Route::health){
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
            verified_=reply.status==200&&reply.body=="{\"service\":\"PSVitaAlive Accounts\",\"protocol\":1}";
#else
            verified_=reply.status==200&&reply.body=="{\"service\":\"PSVitaAlive Private Beta\",\"protocol\":1}";
#endif
            return verified_;
        }
        if(reply.status>=300&&reply.status<400){verified_=false;reply.clear();return false;}
        return true;
#endif
    }
};
}
