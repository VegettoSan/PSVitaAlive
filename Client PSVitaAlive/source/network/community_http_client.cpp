#include "network/community_http_client.hpp"
#include <curl/curl.h>
#include <cstdio>
#include <limits>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <openssl/sha.h>
#include <vector>
#include <cstring>
namespace psvitaalive {
namespace {
constexpr const char* URL="https://api-psvitaalive.vegettosandev.com/v1/health";
constexpr const char* CA="app0:community/ca-bundle.pem";
constexpr const char* CA_SHA256="e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12";
constexpr size_t MAX_CA_BYTES=512*1024;
// Read with Vita's native filesystem API. OpenSSL must never resolve app0: itself.
bool loadBundle(std::vector<unsigned char>& bytes,CommunityProbeResult& out,const std::atomic<bool>& cancel) {
    const SceUID fd=sceIoOpen(CA,SCE_O_RDONLY,0);
    if(fd<0){out.detail="CA open failed: "+std::to_string(fd);return false;}
    SceIoStat stat{};
    const int statRc=sceIoGetstat(CA,&stat);
    if(statRc<0||stat.st_size<=0||static_cast<unsigned long long>(stat.st_size)>MAX_CA_BYTES){
        sceIoClose(fd);out.detail="CA size/stat rejected: "+std::to_string(statRc);return false;
    }
    bytes.resize(static_cast<size_t>(stat.st_size));
    size_t offset=0;
    while(offset<bytes.size()&&!cancel.load()){
        const int n=sceIoRead(fd,bytes.data()+offset,bytes.size()-offset);
        if(n<=0){sceIoClose(fd);out.detail="CA read failed: "+std::to_string(n);return false;}
        offset+=static_cast<size_t>(n);
    }
    unsigned char extra=0;
    const int end=sceIoRead(fd,&extra,1);
    const int closeRc=sceIoClose(fd);
    out.caBytes=offset;
    if(cancel.load()||offset!=bytes.size()||end!=0||closeRc<0){out.detail="CA read incomplete/cancelled";return false;}
    unsigned char hash[SHA256_DIGEST_LENGTH]={};
    if(!SHA256(bytes.data(),bytes.size(),hash)){out.detail="CA SHA256 failed";return false;}
    char hex[65]={};
    for(size_t i=0;i<sizeof(hash);i++)std::snprintf(hex+2*i,3,"%02x",static_cast<unsigned>(hash[i]));
    out.caHashOk=std::strcmp(hex,CA_SHA256)==0;
    if(!out.caHashOk){out.detail="CA SHA256 mismatch";return false;}
    return true;
}
struct Context { std::string body; const std::atomic<bool>* cancel; };
size_t writeBody(char* data,size_t size,size_t count,void* opaque) {
    auto& c=*static_cast<Context*>(opaque);
    if(size && count>std::numeric_limits<size_t>::max()/size)return 0;
    const size_t n=size*count;
    if(n>4096-c.body.size()||c.cancel->load())return 0;
    c.body.append(data,n);return n;
}
int progress(void* opaque,curl_off_t,curl_off_t,curl_off_t,curl_off_t){
    return static_cast<const std::atomic<bool>*>(opaque)->load()?1:0;
}
}
CommunityProbeResult probeCommunityHealth(CommunityProbeMode mode,const std::atomic<bool>& cancel){
    CommunityProbeResult out;
    const CURLcode init=curl_global_init(CURL_GLOBAL_DEFAULT);
    if(init!=CURLE_OK){out.curlCode=init;out.detail="Global init failed";return out;}
    const auto* ver=curl_version_info(CURLVERSION_NOW);
    if(ver){out.backend=std::string(ver->version?ver->version:"?")+" / "+(ver->ssl_version?ver->ssl_version:"no TLS");}
    std::vector<unsigned char> ca;
    if(!loadBundle(ca,out,cancel)){
        out.curlCode=cancel.load()?CURLE_ABORTED_BY_CALLBACK:CURLE_SSL_CACERT_BADFILE;
        return out;
    }
    // Negative control uses deliberately invalid PEM, not absence of a path.
    // Real trust data was checked above; never fall back to OS roots or no verification.
    char invalid[]="not a PEM certificate";
    curl_blob blob{};
    blob.data=mode==CommunityProbeMode::InvalidCA?static_cast<void*>(invalid):static_cast<void*>(ca.data());
    blob.len=mode==CommunityProbeMode::InvalidCA?sizeof(invalid)-1:ca.size();
    blob.flags=CURL_BLOB_NOCOPY; // Both buffers outlive curl_easy_cleanup().
    CURL* h=curl_easy_init();
    if(!h){out.detail="Easy init failed";return out;}
    Context ctx{{},&cancel};
    char error[CURL_ERROR_SIZE]={};
    CURLcode rc=CURLE_OK;
#define SET(option,value) do { rc=curl_easy_setopt(h,option,value); if(rc!=CURLE_OK){out.detail=#option;out.curlCode=rc;curl_easy_cleanup(h);return out;} } while(0)
    SET(CURLOPT_URL,URL);
    SET(CURLOPT_SSL_VERIFYPEER,1L);
    SET(CURLOPT_SSL_VERIFYHOST,2L);
    SET(CURLOPT_CAINFO,static_cast<const char*>(nullptr));
    SET(CURLOPT_CAINFO_BLOB,&blob);
    SET(CURLOPT_CAPATH,static_cast<const char*>(nullptr));
    SET(CURLOPT_SSLVERSION,CURL_SSLVERSION_TLSv1_2);
#if LIBCURL_VERSION_NUM >= 0x075500
    SET(CURLOPT_PROTOCOLS_STR,"https");
    SET(CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
    SET(CURLOPT_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));
    SET(CURLOPT_REDIR_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));
#endif
    SET(CURLOPT_FOLLOWLOCATION,0L);
    SET(CURLOPT_PROXY,"");
    SET(CURLOPT_NOSIGNAL,1L);
    SET(CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);
    SET(CURLOPT_HTTP_VERSION,CURL_HTTP_VERSION_1_1);
    SET(CURLOPT_CONNECTTIMEOUT,5L);
    SET(CURLOPT_TIMEOUT,10L);
    SET(CURLOPT_HTTPGET,1L);
    SET(CURLOPT_USERAGENT,"PSVitaAlive/CommunityTLS-Diagnostic");
    SET(CURLOPT_WRITEFUNCTION,writeBody);
    SET(CURLOPT_WRITEDATA,&ctx);
    SET(CURLOPT_NOPROGRESS,0L);
    SET(CURLOPT_XFERINFOFUNCTION,progress);
    SET(CURLOPT_XFERINFODATA,&cancel);
    SET(CURLOPT_ERRORBUFFER,error);
#undef SET
    rc=cancel.load()?CURLE_ABORTED_BY_CALLBACK:curl_easy_perform(h);
    out.curlCode=rc;
    double seconds=0;
    curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&out.httpStatus);
    curl_easy_getinfo(h,CURLINFO_SSL_VERIFYRESULT,&out.verifyResult);
    curl_easy_getinfo(h,CURLINFO_TOTAL_TIME,&seconds);
    out.elapsedMs=seconds*1000;
    curl_easy_cleanup(h);
    if(mode==CommunityProbeMode::InvalidCA){
        out.ok=rc==CURLE_SSL_CACERT_BADFILE&&out.httpStatus==0;
        out.detail=out.ok?"Expected invalid PEM rejection":"Unexpected negative-test result";
    }else{
        out.ok=rc==CURLE_OK&&out.httpStatus==200&&out.verifyResult==0&&validCommunityHealth(ctx.body);
        out.detail=out.ok?"Verified HTTPS and health JSON":rc==CURLE_OK?"Unexpected HTTP/health contract":curl_easy_strerror(rc);
    }
    // No raw body, credentials or untrusted server text in logs.
    return out;
}
}
