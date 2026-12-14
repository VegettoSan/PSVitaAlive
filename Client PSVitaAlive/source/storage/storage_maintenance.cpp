#include "storage/storage_maintenance.hpp"
#include "storage/storage_manager.hpp"
#include "storage/storage_cleanup_policy.hpp"
#include "storage/saved_zip_metadata.hpp"
#include "diagnostic_logger.hpp"
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace psvitaalive { namespace storage {
namespace {
constexpr const char* kJobs = "ux0:data/psvitaalive/downloads/jobs";
constexpr const char* kManual = "ux0:data/psvitaalive/manual";
constexpr const char* kTmp = "ux0:data/psvitaalive/tmp";
constexpr const char* kVpk = "ux0:data/psva_vpk";
constexpr size_t kMaxItems = 512;
constexpr unsigned kMaxDepth = 24;

bool starts(const std::string& s,const char* p) { return s.compare(0,std::strlen(p),p)==0; }
bool ends(const std::string& s,const char* p) { const size_t n=std::strlen(p); return s.size()>=n && s.compare(s.size()-n,n,p)==0; }
bool safeName(const std::string& s) {
    if(s.empty() || s=="." || s==".." || s.find('/')!=std::string::npos ||
       s.find('\\')!=std::string::npos || s.find(':')!=std::string::npos) return false;
    for(unsigned char c:s) if(c<32) return false;
    return true;
}
std::vector<std::string> entries(const std::string& dir) {
    std::vector<std::string> v;
    SceUID d=sceIoDopen(dir.c_str());
    if(d<0) return v;
    SceIoDirent e{};
    while(sceIoDread(d,&e)>0 && v.size()<4096) {
        if(safeName(e.d_name)) v.push_back(e.d_name);
    }
    sceIoDclose(d);
    return v;
}
uint64_t measureTree(const std::string& path,unsigned depth,uint32_t& visited,bool& complete,
                     const SceIoStat* known=nullptr) {
    if(depth>kMaxDepth || visited>=200000) {complete=false;return 0;}
    ++visited;
    SceIoStat st{};
    if(known && (known->st_mode & SCE_S_IFMT)) st=*known;
    else if(sceIoGetstat(path.c_str(),&st)<0) {complete=false;return 0;}
    const auto type=st.st_mode & SCE_S_IFMT;
    if(type==SCE_S_IFREG) return st.st_size>0?static_cast<uint64_t>(st.st_size):0;
    if(type!=SCE_S_IFDIR) {complete=false;return 0;}
    SceUID d=sceIoDopen(path.c_str());
    if(d<0) {complete=false;return 0;}
    uint64_t bytes=0;
    SceIoDirent e{};
    int rc=0;
    while((rc=sceIoDread(d,&e))>0) {
        if(std::strcmp(e.d_name,".")==0 || std::strcmp(e.d_name,"..")==0) continue;
        if(!safeName(e.d_name)) {complete=false;continue;}
        if(visited>=200000) {complete=false;break;}
        const uint64_t part=measureTree(path+"/"+e.d_name,depth+1,visited,complete,&e.d_stat);
        bytes=part>UINT64_MAX-bytes?UINT64_MAX:bytes+part;
    }
    if(rc<0)complete=false;
    sceIoDclose(d);
    return bytes;
}
uint64_t measure(const std::string& root,uint64_t* entries=nullptr,bool* known=nullptr) {
    uint32_t visited=0;bool complete=true;
    const auto bytes=measureTree(root,0,visited,complete);
    if(entries)*entries+=visited;
    if(known)*known=*known && complete;
    return bytes;
}
bool eraseTree(const std::string& root,unsigned depth=0,unsigned knownMode=0,
               std::atomic<uint64_t>* removedEntries=nullptr) {
    if(depth>kMaxDepth) return false;
    unsigned mode=knownMode;
    if(!(mode & SCE_S_IFMT)) {
        SceIoStat st{};
        const int rc=sceIoGetstat(root.c_str(),&st);
        if(rc<0) return static_cast<uint32_t>(rc)==0x80010002u;
        mode=st.st_mode;
    }
    const auto type=mode & SCE_S_IFMT;
    if(type==SCE_S_IFREG) {
        const bool ok=sceIoRemove(root.c_str())>=0;
        if(ok && removedEntries) removedEntries->fetch_add(1,std::memory_order_relaxed);
        return ok;
    }
    if(type!=SCE_S_IFDIR || depth>=kMaxDepth) return false;
    struct Child { std::string name; unsigned mode; };
    // Enumerate in bounded batches, then close before mutating the directory.
    // d_stat already identifies ordinary files; do not stat them again.
    constexpr size_t batchLimit=1024;
    uint32_t visited=0;
    for(;;) {
        const SceUID d=sceIoDopen(root.c_str());
        if(d<0) return false;
        SceIoDirent e{};
        std::vector<Child> batch;
        int rc=0;
        bool ok=true;
        while(batch.size()<batchLimit && (rc=sceIoDread(d,&e))>0) {
            if(std::strcmp(e.d_name,".")==0 || std::strcmp(e.d_name,"..")==0) continue;
            if(!safeName(e.d_name) || ++visited>200000) {ok=false;break;}
            batch.push_back({e.d_name,static_cast<unsigned>(e.d_stat.st_mode)});
        }
        sceIoDclose(d);
        if(rc<0 || !ok) return false;
        if(batch.empty()) {
            const bool ok=sceIoRmdir(root.c_str())>=0;
            if(ok && removedEntries) removedEntries->fetch_add(1,std::memory_order_relaxed);
            return ok;
        }
        for(const auto& child:batch)
            if(!eraseTree(root+"/"+child.name,depth+1,child.mode,removedEntries))return false;
    }
}
void add(UsageSnapshot& snap,const std::string& path,const std::string& label,bool saved,
         bool measureSizes, const std::vector<std::string>& paths={}) {
    if(snap.items.size()>=kMaxItems) return;
    UsageItem item;
    item.path=path; item.label=label; item.savedZip=saved;
    item.ownedPaths=paths.empty()?std::vector<std::string>{path}:paths;
    item.entriesKnown=measureSizes;
    if(measureSizes) for(const auto& p:item.ownedPaths)
        item.bytes+=measure(p,&item.entries,&item.entriesKnown);
    if(saved) snap.savedZipBytes+=item.bytes;
    else snap.temporaryBytes+=item.bytes;
    snap.items.push_back(std::move(item));
}
unsigned readPartCount(const std::string& info, std::string& data) {
    StorageManager st;
    const int64_t sz=st.fileSize(info);
    if(sz<=0 || sz>8192) return 0;
    if(!st.readTextFile(info,data)) return 0;
    const std::string key="Archive parts: ";
    const size_t i=data.find(key);
    if(i==std::string::npos) return 1; // previous single-ZIP sidecars
    const char c=i+key.size()<data.size()?data[i+key.size()]:'0';
    if(c=='1') return 1;
    if(c=='2') return 2;
    if(c=='4') return 4;
    if(c=='6') return 6;
    return 0;
}
void scanSaved(UsageSnapshot& snap,bool measureSizes) {
    StorageManager st;
    for(const auto& folder:entries(kManual)) {
        const std::string dir=std::string(kManual)+"/"+folder;
        if(!st.isDirectory(dir)) continue;
        for(const auto& name:entries(dir)) {
            if(!ends(name,".zip.info.txt")) continue;
            const std::string info=dir+"/"+name;
            std::string metadata;
            const unsigned count=readPartCount(info, metadata);
            if(count!=1 && count!=2 && count!=4 && count!=6) continue;
            const std::string zip=dir+"/"+name.substr(0,name.size()-9);
            std::vector<std::string> paths;
            bool complete=true;
            for(unsigned i=0;i<count;i++) {
                const std::string part=count==1?zip:
                    zip+"."+ (i+1<10?"00":"") + std::to_string(i+1);
                if(st.fileSize(part)<=0) {complete=false;break;}
                paths.push_back(part);
            }
            if(!complete) continue;
            paths.push_back(info);
            const auto before = snap.items.size();
            add(snap,info,"ZIP: "+folder+"/"+name.substr(0,name.size()-9),true,measureSizes,paths);
            if (snap.items.size() != before) {
                auto& item = snap.items.back();
                item.appId = savedZipField(metadata, "App ID: ");
                item.titleId = savedZipField(metadata, "Title ID: ");
                item.appName = savedZipField(metadata, "App: ");
                // Use the actual validated filename, not an untrusted path in the sidecar.
                item.archiveName = name.substr(0,name.size()-9);
            }
        }
    }
}
std::atomic<bool> queueDownloadProtected{false};
void scanJobs(UsageSnapshot& snap,bool measureSizes) {
    if(queueDownloadProtected.load(std::memory_order_acquire))return;
    StorageManager st;
    for(const auto& name:entries(kJobs)) {
        if(!starts(name,"job_")) continue;
        const std::string dir=std::string(kJobs)+"/"+name;
        if(!st.isDirectory(dir)) continue;
        const bool kept=st.exists(dir+"/.psva_keep_zip");
        std::string metadata;
        st.readTextFile(dir+"/metadata.json",metadata);
        const bool legacy=metadata.find("\"cleanup_protocol\": 2")==std::string::npos &&
            metadata.find("\"state\": \"Completed\"")!=std::string::npos &&
            (metadata.find(".zip")!=std::string::npos || metadata.find(".ZIP")!=std::string::npos);
        add(snap,dir,kept||legacy?"Recovery job: "+name:"Download job: "+name,kept||legacy,measureSizes);
    }
}
void scanTmp(UsageSnapshot& snap,bool measureSizes) {
    StorageManager st;
    for(const auto& name:entries(kTmp)) {
        // Strict allowlist: do not delete a user-created file merely because it lives under tmp/.
        if(!isOwnedTempName(name)) continue;
        const std::string path=std::string(kTmp)+"/"+name;
        if(st.exists(path)) add(snap,path,"Temporary: "+name,false,measureSizes);
    }
}
void scanDeepStages(UsageSnapshot& snap,const char* root,bool measureSizes) {
    StorageManager st;
    for(const auto& name:entries(root)) {
        if(!starts(name,"PSVA_ZIP_STAGE_")) continue;
        const std::string path=std::string(root)+"/"+name;
        if(isOwnedZipStagePath(path) && st.isDirectory(path))
            add(snap,path,"ZIP staging: "+name,false,measureSizes);
    }
}
UsageSnapshot scanInventory(bool includeReadOnlyCache, bool includeSavedZip,bool measureSizes) {
    UsageSnapshot snap;
    scanJobs(snap,measureSizes);
    scanTmp(snap,measureSizes);
    StorageManager st;
    if(st.isDirectory(kVpk)) add(snap,kVpk,"VPK promotion staging",false,measureSizes);
    scanDeepStages(snap,"ux0:data",measureSizes);
    scanDeepStages(snap,"uma0:data",measureSizes);
    if (includeSavedZip) scanSaved(snap,measureSizes);
    // Display caches for transparency without offering to delete them.
    if (includeReadOnlyCache) {
        snap.catalogBytes=measure("ux0:data/psvitaalive/cache/catalog");
        snap.imageBytes=measure("ux0:data/psvitaalive/cache/images");
    }
    return snap;
}
} // namespace

void StorageMaintenance::setQueueDownloadProtection(bool protectedSession) {
    queueDownloadProtected.store(protectedSession,std::memory_order_release);
}
UsageSnapshot StorageMaintenance::scan(bool includeReadOnlyCache, bool includeSavedZip) {
    return scanInventory(includeReadOnlyCache,includeSavedZip,true);
}
bool StorageMaintenance::removeSelected(const UsageItem& selected,std::atomic<uint64_t>* removedEntries) {
    // A fresh inventory checks both ownership and the exact set of known paths.
    // Revalidate identity and exact ownership, not the byte size of every unrelated tree.
    const UsageSnapshot fresh=scanInventory(false, selected.savedZip,false);
    const auto it=std::find_if(fresh.items.begin(),fresh.items.end(),
        [&](const UsageItem& item) {
            return item.path==selected.path && item.savedZip==selected.savedZip &&
                   item.ownedPaths==selected.ownedPaths;
        });
    if(it==fresh.items.end()) return false;
    bool ok=true;
    for(const auto& path:it->ownedPaths) {
        const uint64_t started=sceKernelGetProcessTimeWide();
        const bool erased=eraseTree(path,0,0,removedEntries);
        diagnostics::log("[StorageDelete] root="+path+" ms="+std::to_string((sceKernelGetProcessTimeWide()-started)/1000ULL)+" ok="+(erased?"1":"0"));
        if(!erased) {
            ok=false;
            diagnostics::log("[StorageMaintenance] removal failed: "+path);
        }
    }
    return ok;
}
bool StorageMaintenance::removeOwnedZipStage(const std::string& path) {
    if(!isOwnedZipStagePath(path)) return false;
    return eraseTree(path);
}
uint32_t StorageMaintenance::cleanupTransient() {
    const UsageSnapshot snap=scanInventory(false, false,false);
    uint32_t removed=0;
    for(const auto& item:snap.items) {
        if(!item.savedZip && removeSelected(item)) ++removed;
    }
    diagnostics::log("[StorageMaintenance] startup transient cleanup removed="+std::to_string(removed));
    return removed;
}
}} // namespace psvitaalive::storage
