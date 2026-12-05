#pragma once
#include "network/community_sticker_manifest.hpp"
#include "network/community_sticker_crop.hpp"
#include <atomic>
#include <psp2/kernel/threadmgr.h>
namespace psvitaalive::community_stickers {
// One cancellable, low-priority worker. Disk, transfer and PNG decoding are
// off the render/input loop. GPU textures are owned separately by the screen.
class Cache {
public:
    struct Pixels {
        std::vector<unsigned char> rgba;
        unsigned width=0,height=0;
        std::string url;
        ThumbCrop crop{};
    };
    ~Cache(){shutdown();}
    const Manifest& manifest()const{return visible_;}
    unsigned generation()const{return generation_;}
    void refresh(){refreshPending_=true;}
    void tick(bool needed,bool networkAllowed);
    bool requestThumbnail(const std::string& url);
    bool thumbnailLoading(std::string_view url)const {
        return (worker_>=0&&job_==Job::thumbnail&&wantedUrl_==url)||readyPixels_.url==url;
    }
    bool thumbnailWorkAllowed()const{return networkAllowed_;}
    bool takePixels(Pixels& out);
    void shutdown();
private:
    enum class Job{none,local,refresh,thumbnail};
    static int entry(SceSize,void*);
    bool start(Job job);
    void run();
    SceUID worker_=-1;
    std::atomic<bool> cancel_{false},done_{false};
    Job job_=Job::none;
    Manifest visible_,result_;
    Pixels pixels_,readyPixels_;
    std::string wantedUrl_;
    bool localDone_=false,refreshPending_=false,networkAllowed_=false;
    unsigned generation_=0;
};
}
