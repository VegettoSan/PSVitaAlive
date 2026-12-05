#include "network/community_sticker_cache.hpp"
#include "storage/storage_manager.hpp"
#include <curl/curl.h>
#include <png.h>
#include <psp2/io/fcntl.h>
#include <cstdio>
#include <utility>

namespace psvitaalive::community_stickers {
namespace {
constexpr char Root[]="ux0:data/psvitaalive/cache/community_stickers";
constexpr char Trust[]="app0:network/sticker-ca.pem";
constexpr std::size_t MaxPng=96*1024;
constexpr unsigned SlotCount=128;
constexpr std::size_t MaxUrl=220;
// 128 * (96 KiB + bounded identity), plus manifest < 13 MiB on disk.
constexpr char ManifestName[]="/manifest.json";
constexpr std::string_view ManifestUrl="https://vegettosan.github.io/PSVitaAlive/community/stickers.json";
bool readFile(const std::string& path,std::size_t limit,std::string& result){
    std::FILE* file=std::fopen(path.c_str(),"rb");
    if(!file)return false;
    result.clear();
    char chunk[2048];
    bool ok=true;
    for(;;){
        const auto n=std::fread(chunk,1,sizeof(chunk),file);
        if(n>limit-result.size()){ok=false;break;}
        result.append(chunk,n);
        if(n<sizeof(chunk)){ok=!std::ferror(file);break;}
    }
    std::fclose(file);
    if(!ok)result.clear();
    return ok;
}
void saveFile(const std::string& path,const std::string& bytes){
    const std::string temp=path+".tmp";
    if(auto* file=std::fopen(temp.c_str(),"wb")){
        const bool wrote=std::fwrite(bytes.data(),1,bytes.size(),file)==bytes.size();
        const bool closed=std::fclose(file)==0;
        if(wrote&&closed){
            if(sceIoRename(temp.c_str(),path.c_str())>=0)return;
            // Vita rename may not replace. Preserve the prior valid data on failure.
            const std::string old=path+".old";
            sceIoRemove(old.c_str());
            if(sceIoRename(path.c_str(),old.c_str())>=0){
                if(sceIoRename(temp.c_str(),path.c_str())<0)sceIoRename(old.c_str(),path.c_str());
                else sceIoRemove(old.c_str());
            }
        }
        sceIoRemove(temp.c_str());
    }
}
std::string thumbnailPath(std::string_view url){
    uint32_t hash=2166136261u;
    for(unsigned char c:url){hash^=c;hash*=16777619u;}
    return std::string(Root)+"/thumb-"+std::to_string(hash%SlotCount)+".cache";
}
struct Buffer{std::string bytes;std::size_t limit;const std::atomic<bool>* cancel;};
std::size_t receive(char* data,std::size_t size,std::size_t count,void* user){
    auto& b=*static_cast<Buffer*>(user);
    if(b.cancel->load()||(count&&size>(b.limit-b.bytes.size())/count))return 0;
    const std::size_t n=size*count;
    b.bytes.append(data,n);
    return n;
}
int stopped(void* user,curl_off_t,curl_off_t,curl_off_t,curl_off_t){
    return static_cast<const std::atomic<bool>*>(user)->load()?1:0;
}
bool fetch(std::string_view url,std::size_t limit,const std::atomic<bool>& cancel,std::string& result){
#if LIBCURL_VERSION_NUM < 0x074d00
    (void)url;(void)limit;(void)cancel;(void)result;
    return false;
#else
    if(cancel.load()||(url!=ManifestUrl&&normalizedUrl(url)!=url))return false;
    std::string trust;
    if(!readFile(Trust,32*1024,trust)||trust.empty()||curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)return false;
    CURL* h=curl_easy_init();
    if(!h)return false;
    Buffer b{{},limit,&cancel};
    const std::string addr(url);
    curl_blob ca{trust.data(),trust.size(),CURL_BLOB_NOCOPY};
#define CHECK(option,value) do{if(curl_easy_setopt(h,option,value)!=CURLE_OK){curl_easy_cleanup(h);return false;}}while(0)
    CHECK(CURLOPT_URL,addr.c_str());
    CHECK(CURLOPT_CAINFO_BLOB,&ca);
    CHECK(CURLOPT_SSL_VERIFYPEER,1L); CHECK(CURLOPT_SSL_VERIFYHOST,2L);
    CHECK(CURLOPT_SSLVERSION,CURL_SSLVERSION_TLSv1_2);
    CHECK(CURLOPT_FOLLOWLOCATION,0L); CHECK(CURLOPT_PROXY,"");
    CHECK(CURLOPT_NOSIGNAL,1L); CHECK(CURLOPT_CONNECTTIMEOUT,4L); CHECK(CURLOPT_TIMEOUT,7L);
    CHECK(CURLOPT_WRITEFUNCTION,receive); CHECK(CURLOPT_WRITEDATA,&b);
    CHECK(CURLOPT_NOPROGRESS,0L); CHECK(CURLOPT_XFERINFOFUNCTION,stopped); CHECK(CURLOPT_XFERINFODATA,&cancel);
    CHECK(CURLOPT_USERAGENT,"PSVitaAlive (stickers)");
#undef CHECK
    const auto rc=curl_easy_perform(h);
    long status=0;
    curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&status);
    curl_easy_cleanup(h);
    if(rc!=CURLE_OK||status!=200||cancel.load())return false;
    result=std::move(b.bytes);
    return true;
#endif
}
bool decode(const std::string& png,Cache::Pixels& pixels){
    if(png.empty()||png.size()>MaxPng)return false;
    png_image img{};
    img.version=PNG_IMAGE_VERSION;
    if(!png_image_begin_read_from_memory(&img,png.data(),png.size()))return false;
    if(!img.width||!img.height||img.width>128||img.height>128){png_image_free(&img);return false;}
    img.format=PNG_FORMAT_RGBA;
    std::vector<unsigned char> rgba(PNG_IMAGE_SIZE(img));
    const bool ok=png_image_finish_read(&img,nullptr,rgba.data(),0,nullptr)!=0;
    if(ok){
        pixels.width=img.width;pixels.height=img.height;
        pixels.crop=centerCrop(rgba.data(),img.width,img.height);
        pixels.rgba=std::move(rgba);
    }
    png_image_free(&img);
    return ok;
}
}
bool Cache::start(Job job){
    if(worker_>=0)return false;
    job_=job;
    done_.store(false);cancel_.store(false);
    worker_=sceKernelCreateThread("psva.stickers",entry,0x10000110,64*1024,0,0,nullptr);
    if(worker_<0){job_=Job::none;return false;}
    auto* self=this;
    if(sceKernelStartThread(worker_,sizeof(self),&self)<0){sceKernelDeleteThread(worker_);worker_=-1;job_=Job::none;return false;}
    return true;
}
int Cache::entry(SceSize,void* arg){
    auto* self=*static_cast<Cache**>(arg);
    self->run();
    self->done_.store(true,std::memory_order_release);
    return 0;
}
void Cache::run(){
    const std::string manifest=std::string(Root)+ManifestName;
    std::string bytes;
    if(job_==Job::local){
        if(!readFile(manifest,MaxManifestBytes,bytes))readFile(manifest+".old",MaxManifestBytes,bytes);
        parse(bytes,result_);
        return;
    }
    if(job_==Job::refresh){
        if(fetch(ManifestUrl,MaxManifestBytes,cancel_,bytes)&&parse(bytes,result_)&&!cancel_.load()){
            StorageManager storage;
            if(storage.createDirectories(Root))saveFile(manifest,bytes);
        }
        return;
    }
    if(job_!=Job::thumbnail)return;
    const std::string url=wantedUrl_,path=thumbnailPath(url);
    const std::string prefix=url+"\n";
    if(readFile(path,MaxPng+MaxUrl+1,bytes)&&bytes.compare(0,prefix.size(),prefix)==0&&
       decode(bytes.substr(prefix.size()),pixels_)){pixels_.url=url;return;}
    if(!fetch(url,MaxPng,cancel_,bytes)||!decode(bytes,pixels_)||cancel_.load())return;
    pixels_.url=url;
    StorageManager storage;
    if(storage.createDirectories(Root))saveFile(path,prefix+bytes);
}
void Cache::tick(bool needed,bool networkAllowed){
    networkAllowed_=needed&&networkAllowed;
    if(worker_>=0&&(!needed||!networkAllowed_)&&job_!=Job::local)cancel_.store(true);
    if(worker_>=0&&done_.load(std::memory_order_acquire)){
        sceKernelWaitThreadEnd(worker_,nullptr,nullptr);
        sceKernelDeleteThread(worker_);worker_=-1;
        if(result_.ready&&!cancel_.load()){
            visible_=std::move(result_);
            ++generation_;
        }
        result_={};
        if(!pixels_.url.empty()&&networkAllowed_&&!cancel_.load())readyPixels_=std::move(pixels_);
        pixels_={};
        if(job_==Job::local)localDone_=true;
        if(job_==Job::refresh&&cancel_.load())refreshPending_=true;
        job_=Job::none;
    }
    if(needed&&worker_<0&&!localDone_){if(!start(Job::local))localDone_=true;return;}
    if(networkAllowed_&&worker_<0&&refreshPending_){refreshPending_=false;start(Job::refresh);}
}
bool Cache::requestThumbnail(const std::string& url){
    if(!networkAllowed_||worker_>=0||!readyPixels_.url.empty()||url.empty()||normalizedUrl(url)!=url||url.size()>MaxUrl)return false;
    wantedUrl_=url;
    return start(Job::thumbnail);
}
bool Cache::takePixels(Pixels& out){
    if(readyPixels_.url.empty())return false;
    out=std::move(readyPixels_);readyPixels_={};return true;
}
void Cache::shutdown(){
    cancel_.store(true);
    if(worker_>=0){sceKernelWaitThreadEnd(worker_,nullptr,nullptr);sceKernelDeleteThread(worker_);worker_=-1;}
}
}
