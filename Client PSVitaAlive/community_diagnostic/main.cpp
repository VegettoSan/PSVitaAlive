#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <vita2d.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "network/community_http_client.hpp"
using namespace psvitaalive;
CommunityProbeResult probeUnverifiedPublicHealth(const std::atomic<bool>& cancel);
namespace {
std::atomic<bool> done{true}, cancel{false};
CommunityProbeMode mode=CommunityProbeMode::Normal;
bool compatibilityOnly=false;
CommunityProbeResult result;
SceUID worker=-1;
char line[512]={};
void logLine(const char* msg){
    sceIoMkdir("ux0:data/psva_tls_diag",0777);
    const auto fd=sceIoOpen("ux0:data/psva_tls_diag/result.log",SCE_O_WRONLY|SCE_O_CREAT|SCE_O_APPEND,0666);
    if(fd>=0){sceIoWrite(fd,msg,std::strlen(msg));sceIoWrite(fd,"\n",1);sceIoClose(fd);}
}
int run(SceSize,void*){
    result=compatibilityOnly?probeUnverifiedPublicHealth(cancel):probeCommunityHealth(mode,cancel);
    std::snprintf(line,sizeof(line),"mode=%s pass=%d curl=%d HTTP=%ld verify=%ld ms=%.0f ca_bytes=%lu ca_sha256_ok=%d backend=%s detail=%s",
        compatibilityOnly?"unverified-public-health":mode==CommunityProbeMode::Normal?"normal":"invalid-ca",result.ok?1:0,result.curlCode,result.httpStatus,result.verifyResult,result.elapsedMs,static_cast<unsigned long>(result.caBytes),result.caHashOk?1:0,result.backend.c_str(),result.detail.c_str());
    logLine(line);
    done.store(true,std::memory_order_release);return 0;
}
}
int main(){
    vita2d_init();
    vita2d_set_clear_color(RGBA8(17,22,29,255));
    auto* font=vita2d_load_default_pgf();
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    const int load=sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    void* mem=std::malloc(1024*1024);
    SceNetInitParam param{};param.memory=mem;param.size=1024*1024;param.flags=0;
    const int net=mem?sceNetInit(&param):-1;
    const int ctl=net>=0?sceNetCtlInit():-1;
    std::snprintf(line,sizeof(line),"diagnostic=01.02 network load=%d init=%d ctl=%d",load,net,ctl);logLine(line);
    const bool ready=net>=0&&ctl>=0;
    std::string message=ready?"Ready - select a test":"Network initialization failed";
    uint32_t previous=0;
    bool exit=false;
    while(!exit){
        SceCtrlData pad{};sceCtrlPeekBufferPositive(0,&pad,1);
        const auto pressed=pad.buttons&~previous;previous=pad.buttons;
        if(worker>=0&&done.load(std::memory_order_acquire)){
            sceKernelWaitThreadEnd(worker,nullptr,nullptr);sceKernelDeleteThread(worker);worker=-1;
            message=result.ok?"PASS: "+result.detail:"FAIL: "+result.detail;
        }
        if(pressed&SCE_CTRL_CIRCLE){if(worker>=0){cancel.store(true);message="Cancelling...";}else exit=true;}
        if(ready&&worker<0&&(pressed&(SCE_CTRL_CROSS|SCE_CTRL_TRIANGLE|SCE_CTRL_SQUARE))){
            compatibilityOnly=(pressed&SCE_CTRL_SQUARE)!=0;
            mode=(pressed&SCE_CTRL_TRIANGLE)?CommunityProbeMode::InvalidCA:CommunityProbeMode::Normal;
            cancel.store(false);done.store(false);
            worker=sceKernelCreateThread("PSVACommunityTLS",run,0x10000100,256*1024,0,0,nullptr);
            if(worker<0||sceKernelStartThread(worker,0,nullptr)<0){
                if(worker>=0)sceKernelDeleteThread(worker);
                worker=-1;done.store(true);message="Worker start failed";
            }else message=compatibilityOnly?"Running UNVERIFIED connectivity test...":"Running verified HTTPS test...";
        }
        vita2d_start_drawing();vita2d_clear_screen();
        if(font){
            const auto white=RGBA8(232,239,246,255), accent=RGBA8(92,226,136,255);
            vita2d_pgf_draw_text(font,44,65,accent,1.1f,"PSVitaAlive Community TLS 01.02");
            vita2d_pgf_draw_text(font,44,117,white,0.85f,"X: verified GET /v1/health");
            vita2d_pgf_draw_text(font,44,151,white,0.85f,"Triangle: invalid CA (must reject)");
            vita2d_pgf_draw_text(font,44,185,white,0.85f,"Square: unverified public GET (diagnostic only)");
            vita2d_pgf_draw_text(font,44,219,white,0.85f,"Circle: cancel / exit");
            vita2d_pgf_draw_text(font,44,280,white,0.9f,message.c_str());
            if(worker<0&&result.curlCode>=0){
                char summary[160];std::snprintf(summary,sizeof(summary),"curl=%d HTTP=%ld verify=%ld ms=%.0f",result.curlCode,result.httpStatus,result.verifyResult,result.elapsedMs);
                vita2d_pgf_draw_text(font,44,324,white,0.8f,summary);
                vita2d_pgf_draw_text(font,44,358,white,0.65f,result.backend.c_str());
            }
            vita2d_pgf_draw_text(font,44,470,white,0.7f,"Log: ux0:data/psva_tls_diag/result.log");
            vita2d_pgf_draw_text(font,44,510,white,0.65f,"Read-only test. No downloads or account data.");
        }
        vita2d_end_drawing();vita2d_swap_buffers();sceKernelDelayThread(16000);
    }
    if(ctl>=0)sceNetCtlTerm();
    if(net>=0)sceNetTerm();
    std::free(mem);
    if(load>=0)sceSysmoduleUnloadModule(SCE_SYSMODULE_NET);
    if(font)vita2d_free_pgf(font);
    vita2d_fini();sceKernelExitProcess(0);return 0;
}
