#include "performance_diagnostics.hpp"
#include "ui/controller_input.hpp"
#include "ui/skin_hints.hpp"
namespace skin = psvitaalive::skin;
/* PSVitaAlive - native client entry point. */
#include "localization/localization.hpp"
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#include <psp2/apputil.h>
#include <psp2/message_dialog.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <vita2d.h>
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include "diagnostic_logger.hpp"
#include "storage/storage_manager.hpp"
#include "storage/storage_maintenance.hpp"
#include "storage/installed_data_manager.hpp"
#include "storage/installed_directory_cache.hpp"
#include "installer/install_controller.hpp"
#include "installer/queue_coordinator.hpp"
#include "installer/queue_history.hpp"
#include "installer/queue_recovery.hpp"
#include <ctime>
#include "update/installed_release_tracker.hpp"
#include "installer/install_archive_policy.hpp"
#include "ui/ui_font.hpp"
#include "ui/full_catalog_screen.hpp"
#include "ui/image_cache.hpp"
#include "ui/queue_image_policy.hpp"
#include "catalog/catalog_manager.hpp"
#include "catalog/catalog_trace.hpp"
#include "update/startup_update_manager.hpp"
#include "network/archive_service_probe.hpp"
#include "network/connectivity_state.hpp"
#include "update/update_checker.hpp"
#include "installer/install_space_policy.hpp"

namespace {
std::string installStatusText(const psvitaalive::InstallStatus&s){using S=psvitaalive::InstallStatus::State;if(s.state==S::Idle)return{};char b[384];uint64_t p=s.total?std::min<uint64_t>(100,(s.current*100)/s.total):0;sceClibSnprintf(b,sizeof(b),"%s | %s | %llu%% | %s",s.stage.c_str(),s.fileName.empty()?"file":s.fileName.c_str(),(unsigned long long)p,s.message.c_str());return b;}
bool peekFrontTouch(int& outX, int& outY, bool& down) {
    static bool touchInited = false;
    if (!touchInited) {
        sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
        touchInited = true;
    }
    SceTouchData td{};
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) <= 0) {
        down = false;
        return false;
    }
    if (td.reportNum <= 0) {
        down = false;
        return false;
    }
    outX = td.report[0].x * 960 / 1920;
    outY = td.report[0].y * 544 / 1088;
    down = true;
    return true;
}

// In-app ZIP destination picker (matches PSVitaAlive look).
// Quick paths avoid the system IME; "Escribir ruta..." still uses IME for custom paths.
enum class ZipDestChoice {
    Cancel = 0,
    QuickData,
    QuickApp,
    QuickRepatch,
    QuickPspIso,   // ux0:pspemu/ISO/  (ISO/CSO)
    QuickPspGame,  // ux0:pspemu/PSP/GAME/  (PSP/PS1 PBP)
    CustomIme
};

ZipDestChoice promptZipDestinationChoice() {
    constexpr unsigned SURFACE2 = RGBA8(0x2A, 0x2A, 0x2A, 255);
    constexpr unsigned PANEL = RGBA8(0x20, 0x20, 0x20, 255);
    constexpr unsigned ACCENT = RGBA8(0x3B, 0xFF, 0, 255);
    constexpr unsigned ACCENT_SOFT = RGBA8(0x2A, 0xB0, 0, 255);
    constexpr unsigned TEXT = RGBA8(0xAA, 0xAA, 0xAA, 255);
    constexpr unsigned WHITE = RGBA8(255, 255, 255, 255);
    constexpr unsigned DIM = RGBA8(0x6E, 0x6E, 0x6E, 255);
    constexpr unsigned ROW_BG = RGBA8(0x2E, 0x2E, 0x2E, 255);
    constexpr int SW = 960, SH = 544;

    struct ZipOption {
        const char* path;
        const char* descKey;
    };
    static const ZipOption kOptions[] = {
        { "ux0:data/",            "ZIP_DEST_DATA_DESC" },
        { "ux0:app/",             "ZIP_DEST_APP_DESC" },
        { "ux0:repatch/",         "ZIP_DEST_REPATCH_DESC" },
        { "ux0:pspemu/ISO/",      "ZIP_DEST_PSP_ISO_DESC" },
        { "ux0:pspemu/PSP/GAME/", "ZIP_DEST_PSP_GAME_DESC" },
        { nullptr,       "ZIP_DEST_CUSTOM_DESC" },
    };
    constexpr int kCount = 6;

    ::psvitaalive::ui::UiFont font = ::psvitaalive::ui::loadDefaultUiFont();
    if (!font) return ZipDestChoice::Cancel;

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    ::psvitaalive::ui::discardClientControllerActions();

    int focus = 0;
    ZipDestChoice result = ZipDestChoice::Cancel;
    bool decided = false;
    static bool touchWasDown = false;

    auto choiceFromFocus = [](int f) -> ZipDestChoice {
        switch (f) {
            case 0: return ZipDestChoice::QuickData;
            case 1: return ZipDestChoice::QuickApp;
            case 2: return ZipDestChoice::QuickRepatch;
            case 3: return ZipDestChoice::QuickPspIso;
            case 4: return ZipDestChoice::QuickPspGame;
            default: return ZipDestChoice::CustomIme;
        }
    };

    while (!decided) {
        SceCtrlData pad{};
        uint32_t pressed = 0;
        ::psvitaalive::ui::readClientControllerActions(pad, pressed);

        if (pressed & SCE_CTRL_UP) {
            focus = (focus > 0) ? (focus - 1) : (kCount - 1);
        }
        if (pressed & SCE_CTRL_DOWN) {
            focus = (focus + 1 < kCount) ? (focus + 1) : 0;
        }
        if (pressed & SCE_CTRL_CROSS) {
            result = choiceFromFocus(focus);
            decided = true;
        } else if (pressed & SCE_CTRL_CIRCLE) {
            result = ZipDestChoice::Cancel;
            decided = true;
        }

        const int boxW = 720;
        const int boxH = 500;
        const int boxX = (SW - boxW) / 2;
        const int boxY = (SH - boxH) / 2;
        const int rowH = 56;
        const int listTop = boxY + 92;
        const int listLeft = boxX + 22;
        const int listW = boxW - 44;

        {
            int tx = 0, ty = 0;
            bool touchDown = false;
            peekFrontTouch(tx, ty, touchDown);
            if (touchDown && !touchWasDown) {
                const bool inside =
                    tx >= boxX && tx < boxX + boxW &&
                    ty >= boxY && ty < boxY + boxH;
                if (!inside) {
                    result = ZipDestChoice::Cancel;
                    decided = true;
                } else {
                    for (int i = 0; i < kCount; ++i) {
                        const int ry = listTop + i * rowH;
                        if (ty >= ry && ty < ry + rowH - 4 &&
                            tx >= listLeft && tx < listLeft + listW) {
                            focus = i;
                            result = choiceFromFocus(focus);
                            decided = true;
                            break;
                        }
                    }
                }
            }
            touchWasDown = touchDown;
        }

        skin::beginFrame();
        if (vita2d_get_clipping_enabled()) vita2d_disable_clipping();
        vita2d_set_clear_color(RGBA8(0x12, 0x12, 0x12, 255));
        vita2d_clear_screen();
        vita2d_draw_rectangle(0, 0, SW, SH, RGBA8(0, 0, 0, 120));

        skin::surface(skin::ui_atlas::ui_dialog,boxX,boxY,boxW,boxH,PANEL);
        skin::focus(boxX,boxY,boxW,boxH,ACCENT);

        ::psvitaalive::ui::uiDrawText(&font, boxX + 28, boxY + 32, ACCENT, 0.62f, "PSVitaAlive");
        ::psvitaalive::ui::uiDrawText(&font, boxX + 28, boxY + 58, WHITE, 1.00f, ::psvitaalive::L("ZIP_DEST_TITLE"));
        ::psvitaalive::ui::uiDrawText(&font, boxX + 28, boxY + 80, TEXT, 0.58f,
            ::psvitaalive::L("ZIP_DEST_SUBTITLE"));

        for (int i = 0; i < kCount; ++i) {
            const int ry = listTop + i * rowH;
            const bool on = (i == focus);
            skin::surface(skin::ui_atlas::ui_card,listLeft,ry,listW,rowH-6,on?ROW_BG:SURFACE2);
            if (on) skin::focus(listLeft,ry,listW,rowH-6,ACCENT);
            const unsigned pathCol = on ? ACCENT : WHITE;
            const unsigned descCol = on ? TEXT : DIM;
            ::psvitaalive::ui::uiDrawText(&font, listLeft + 16, ry + 18, pathCol, 0.72f, kOptions[i].path ? kOptions[i].path : ::psvitaalive::L("ZIP_DEST_CUSTOM"));
            ::psvitaalive::ui::uiDrawText(&font, listLeft + 16, ry + 38, descCol, 0.52f, ::psvitaalive::L(kOptions[i].descKey));
        }

        skin::surface(skin::ui_atlas::ui_panel_inset,boxX+1,boxY+boxH-36,boxW-2,35,SURFACE2);
        skin::hint(&font,boxX+28,boxY+boxH-14,boxW-56,DIM,.52f,
            ::psvitaalive::L("ZIP_DEST_HINT"));

        vita2d_end_drawing();
        vita2d_swap_buffers();
        sceKernelDelayThread(16 * 1000);
    }

    touchWasDown = false;
    vita2d_wait_rendering_done();
    font.reset();
    return result;
}

bool promptZipDestination(std::string& dst, psvitaalive::ui::FullCatalogScreen& screen) {
    const ZipDestChoice choice = promptZipDestinationChoice();
    if (choice == ZipDestChoice::Cancel) {
        psvitaalive::diagnostics::log("[UI] ZIP destination cancelled at path picker");
        return false;
    }
    if (choice == ZipDestChoice::QuickData) {
        dst = "ux0:data/";
        return true;
    }
    if (choice == ZipDestChoice::QuickApp) {
        dst = "ux0:app/";
        return true;
    }
    if (choice == ZipDestChoice::QuickRepatch) {
        dst = "ux0:repatch/";
        return true;
    }
    if (choice == ZipDestChoice::QuickPspIso) {
        dst = "ux0:pspemu/ISO/";
        return true;
    }
    if (choice == ZipDestChoice::QuickPspGame) {
        dst = "ux0:pspemu/PSP/GAME/";
        return true;
    }

    // Custom path uses the same embedded keyboard as catalog search.
    std::string custom = dst.empty() ? "ux0:data/" : dst;
    if (!screen.promptTextBlocking(custom, ::psvitaalive::L("KEYBOARD_ZIP_TITLE"), custom)) {
        return false;
    }
    for (char& c : custom) {
        if (c == '\\') c = '/';
    }
    while (custom.size() > 1 && custom.back() == '/') {
        custom.pop_back();
    }
    if (custom.empty()) return false;
    dst = custom;
    return true;
}


uint64_t parseCatalogSizeBytes(const std::string& raw) {
    if (raw.empty()) return 0;
    std::string s;
    s.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t') continue;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        s.push_back(static_cast<char>(c));
    }
    if (s.empty()) return 0;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return 0;
    std::string u = end ? std::string(end) : std::string();
    uint64_t mul = 1;
    if (u.empty() || u == "b") {
        if (s.find('.') == std::string::npos) {
            uint64_t n = 0;
            for (char c : s) {
                if (c < '0' || c > '9') break;
                n = n * 10ULL + static_cast<uint64_t>(c - '0');
            }
            if (n > 0) return n;
        }
        mul = 1;
    } else if (u == "k" || u == "kb" || u == "kib") mul = 1024ULL;
    else if (u == "m" || u == "mb" || u == "mib") mul = 1024ULL * 1024ULL;
    else if (u == "g" || u == "gb" || u == "gib") mul = 1024ULL * 1024ULL * 1024ULL;
    else if (u == "t" || u == "tb" || u == "tib") mul = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    else return 0;
    if (v <= 0.0) return 0;
    return static_cast<uint64_t>(v * static_cast<double>(mul) + 0.5);
}

int hexValue(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
std::string urlDecodePath(std::string value){for(int pass=0;pass<2;++pass){std::string out;out.reserve(value.size());bool changed=false;for(size_t i=0;i<value.size();++i){if(value[i]=='%'&&i+2<value.size()){const int h=hexValue(value[i+1]);const int l=hexValue(value[i+2]);if(h>=0&&l>=0){out.push_back(static_cast<char>((h<<4)|l));i+=2;changed=true;continue;}}out.push_back(value[i]);}value.swap(out);if(!changed)break;}return value;}
std::string fileNameFromUrl(const std::string&url,const std::string&id){
    std::string clean=url;const size_t q=clean.find('?');if(q!=std::string::npos)clean.erase(q);const size_t f=clean.find('#');if(f!=std::string::npos)clean.erase(f);
    std::string name;const size_t media=clean.find("mediafire.com");const size_t marker=clean.find("/file/",media==std::string::npos?0:media);
    if(media!=std::string::npos&&marker!=std::string::npos){const size_t idEnd=clean.find('/',marker+6);if(idEnd!=std::string::npos){const size_t nameEnd=clean.find('/',idEnd+1);name=clean.substr(idEnd+1,nameEnd==std::string::npos?std::string::npos:nameEnd-(idEnd+1));}}
    if(name.empty()){const size_t slash=clean.find_last_of('/');name=slash==std::string::npos?clean:clean.substr(slash+1);if(name=="file"&&slash!=std::string::npos){const size_t prev=clean.find_last_of('/',slash-1);if(prev!=std::string::npos)name=clean.substr(prev+1,slash-prev-1);}}
    name=urlDecodePath(name);return name.empty()||name=="file"?id+".bin":name;
}
bool isZipName(const std::string&name){if(name.size()<4)return false;std::string ext=name.substr(name.size()-4);for(char&c:ext){if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');}return ext==".zip";}
// Translate catalog progress at the UI boundary; manager messages also
// contain internal markers used for state transitions.
static std::string catalogStatusText(const std::string& message) {
    if (message == "Switching catalog — please wait...")
        return ::psvitaalive::L("LOADING_CATALOG_FALLBACK");
    if (message == "Updating catalog from network — please wait..." ||
        message == "Downloading catalog from network — please wait...")
        return ::psvitaalive::L("CATALOG_SYNC_DOWNLOADING");
    if (message == "Processing updated catalog..." ||
        message == "Processing downloaded catalog...")
        return ::psvitaalive::L("CATALOG_SYNC_APPLYING");
    if (message == "Unable to load catalog")
        return ::psvitaalive::L(::psvitaalive::TextId::UnableToLoadCatalog);
    return message;
}

std::string progressMessage(uint64_t current,uint64_t total,const std::string&prefix,const std::string&file){char b[320];const uint64_t pct=total?std::min<uint64_t>(100,(current*100)/total):0;sceClibSnprintf(b,sizeof(b),"%s | %llu%% | %llu / %llu%s%s",prefix.c_str(),(unsigned long long)pct,(unsigned long long)current,(unsigned long long)total,file.empty()?"":" | ",file.c_str());return b;}
}

int main(){
    psvitaalive::diagnostics::init();
    psvitaalive::diagnostics::log("============================================================");
    psvitaalive::diagnostics::log("PSVitaAlive session BEGIN");
    PSVA_TRACE_EVENT("build_marker", PSVITAALIVE_VERSION);
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    const uint64_t catTraceStarted=psvitaalive::catalog_trace::nowUs();
#endif
    psvitaalive::diagnostics::log("TitleID=PSVAS1178");

    // AppUtil stays initialized for other console services, never for a Sony keyboard.
    {
        SceAppUtilInitParam params{};
        SceAppUtilBootParam boot{};
        if(sceAppUtilInit(&params, &boot) < 0)
            psvitaalive::diagnostics::log("[System] AppUtil initialization failed");
    }

    psvitaalive::StorageManager storage;storage.initProjectDirs();
    psvitaalive::InstallController installer;psvitaalive::CatalogManager catalogs;psvitaalive::ui::ImageCache images;
    if(!installer.init())psvitaalive::diagnostics::log("[System] InstallController init failed");
    if (!psvitaalive::LocalizationManager::instance().initialize(installer.settings())) {
        psvitaalive::diagnostics::log("[System] LocalizationManager initialize failed — English fallback");
    } else {
        psvitaalive::diagnostics::log(std::string("[System] UI language=") +
            psvitaalive::LocalizationManager::instance().currentLanguageName());
    }

    namespace q = psvitaalive::queue;
    q::History queueHistory;
    q::HistoryStore<psvitaalive::StorageManager> historyStore(storage,"ux0:data/psvitaalive/queue_history");
    if(!historyStore.load(queueHistory)) psvitaalive::diagnostics::log("[Queue] history unavailable; starting empty");
    bool historyDirty=false;
    q::Recovery recovery;
    q::HistoryStore<psvitaalive::StorageManager,q::Recovery> recoveryStore(storage,"ux0:data/psvitaalive/queue_checkpoint");
    if(!recoveryStore.load(recovery)) psvitaalive::diagnostics::log("[Queue] checkpoint unavailable; no automatic replay");
    bool recoveryDirty=false;
    psvitaalive::ui::FullCatalogScreen screen;screen.setImageCache(&images);
    screen.setQueueHistory(&queueHistory);
    screen.setQueueRecovery(&recovery);
    using QueueAction=psvitaalive::ui::FullCatalogScreen::QueueAction;
    q::Coordinator<psvitaalive::InstallController,psvitaalive::CatalogManager> queue(installer,catalogs);
    auto syncRecovery=[&](const q::Session& session) {
        recoveryDirty=recovery.observe(session)||recoveryDirty;
        if(!recoveryDirty)return true;
        if(!recoveryStore.save(recovery)) {
            psvitaalive::diagnostics::log("[Queue] checkpoint write failed; previous valid slot retained");return false;
        }
        recoveryDirty=false;return true;
    };
    queue.setBeforeStart(syncRecovery);
    // Return 1 accepted, 0 rejected, -1 legacy-only route while idle.
    auto submitQueue=[&](q::Job job,bool allowLegacy=true)->int {
        if(!screen.guardCatalogAction()) return 0;
        if(!screen.queueExternalReady()) {
            screen.showToast(psvitaalive::L("QUEUE_BUSY"),4500); return 0;
        }
        const auto plan=installer.prepareQueuedJob(job);
        if(plan!=psvitaalive::InstallController::QueuePlan::Ready) {
            if(allowLegacy && !queue.protectedSession() && !queue.reportReady() &&
               plan!=psvitaalive::InstallController::QueuePlan::Invalid) return -1;
            screen.showToast(psvitaalive::L("QUEUE_UNSUPPORTED"),5600); return 0;
        }
        recoveryDirty=recovery.observe(queue.session())||recoveryDirty;
        if(!recovery.canAdmit()) {screen.showToast(psvitaalive::L("QUEUE_BUSY"),4500);return 0;}
        const bool first=!queue.protectedSession();
        psvitaalive::diagnostics::log("[Queue] admission request steps="+std::to_string(job.steps.size())+
            " provisional="+std::to_string(job.provisionalSpace)+" exclusiveTail="+std::to_string(job.exclusiveTail));
        const std::string warningName=job.name;
        const auto warningCatalog=static_cast<psvitaalive::ui::CatalogType>(job.catalogType);
        const std::string warningAppId=job.appId, warningTitleId=job.titleId;
        const std::string warningFile=job.steps.size()==1?job.steps.front().fileName:std::string();
        bool temporary=false, finalKnown=!job.steps.empty();
        uint64_t finalEstimate=0;
        for(const auto& step:job.steps) {
            const bool unpack=step.component==q::Component::App || step.component==q::Component::GameFiles || step.component==q::Component::DataFiles;
            temporary=temporary || unpack;
            if(!unpack || !step.expectedBytes) finalKnown=false;
            finalEstimate=psvitaalive::saturatingSpaceAdd(finalEstimate,step.expectedBytes);
        }
        if(!finalKnown || finalEstimate==UINT64_MAX) finalEstimate=0;
        const auto result=queue.submit(std::move(job),screen.queueExternalReady());
        if(result.code!=q::SubmitCode::Accepted) {
            psvitaalive::diagnostics::log("[Queue] admission rejected code="+std::to_string(static_cast<int>(result.code))+
                " admission="+std::to_string(static_cast<int>(result.admission)));
            if(result.admission==q::Admission::UnknownSpace) {
                for(const auto& pending:queue.session().jobs()) {
                    if(pending.state!=q::State::Waiting && pending.state!=q::State::Running)continue;
                    psvitaalive::diagnostics::log("[Queue] existing job="+std::to_string(pending.id)+
                        " provisional="+std::to_string(pending.provisionalSpace)+
                        " exclusiveTail="+std::to_string(pending.exclusiveTail));
                }
            }
            if(first && result.admission==q::Admission::NoSpace && !queue.protectedSession() && !queue.reportReady()) {
                static const char* mounts[]={"ux0:","uma0:","ur0:","imc0:","xmc0:"};
                for(size_t i=0;i<result.required.size();++i) {
                    if(result.required[i]<=result.free[i])continue;
                    if(screen.showAdmissionSpaceWarning(warningName,warningFile,mounts[i],result.required[i],result.free[i],
                        finalEstimate,temporary,warningCatalog,warningAppId,warningTitleId))return 0;
                    break;
                }
                screen.showToast(psvitaalive::L(temporary?"SPACE_WARN_SHORT":"SPACE_WARN_TITLE"),5600);
                return 0;
            }
            const char* key=result.code==q::SubmitCode::CatalogBusy?"CATALOG_ACTION_WAIT":
                result.admission==q::Admission::Duplicate?"QUEUE_DUPLICATE":
                result.admission==q::Admission::NoSpace?"QUEUE_NO_SPACE":
                result.admission==q::Admission::UnknownSpace?"QUEUE_UNKNOWN_SPACE":"QUEUE_BUSY";
            screen.showToast(psvitaalive::L(key),5600); return 0;
        }
        const auto admittedId=queue.session().jobs().back().id;
        if(!syncRecovery(queue.session())) {
            queue.cancel(admittedId); syncRecovery(queue.session());
            screen.showToast(psvitaalive::L("QUEUE_CHECKPOINT_FAILED"),5600);return 0;
        }
        if(first) {
            images.setQueueImagePolicy(true,true);
            images.cancelQueuedRequests();
            screen.setQueueFrame(true,false,{},false,false);
        }
        screen.queueAccepted(queue.session().jobs().back().id,first);
        return 1;
    };
    auto newJob=[&screen,&images](const psvitaalive::ui::CatalogItem& item,bool all) {
        q::Job job; job.appId=item.id; job.titleId=item.titleId; job.name=item.name;
        job.version=item.version; job.versionDate=item.versionDate;
        job.iconUrl=item.icon.empty()?item.cover:item.icon;
        job.iconCacheKey=q::historyIconKeyFromPath(images.pathFor(job.iconUrl,"app"));
        job.dataRevision=item.dataRevision; job.installAll=all;
        job.catalogType=static_cast<uint8_t>(screen.activeCatalog());
        // Keep ordinary Install All failure continuation, not cancellation.
        job.continueIndependentOnFailure=all; return job;
    };
    screen.setCatalogActionBlockCallback([&catalogs](){ return catalogs.actionBlockedByCatalog(); });
    screen.setCatalogChangeCallback([&](psvitaalive::ui::CatalogType next,
        psvitaalive::ui::CatalogType previous, std::vector<psvitaalive::ui::CatalogItem>& outgoing){
        if(installer.busy() || installer.queueProtectionActive() || screen.catalogWorkExcluded()) return false;
        psvitaalive::diagnostics::log(std::string("[UI] catalog requested: ")+psvitaalive::ui::catalogName(next));
        if(!catalogs.request(next, false, previous, &outgoing)) return false;
        images.cancelQueuedRequests();
        return true;
    });
    screen.setSearchCallback([&screen](const std::string& current){
        screen.openSearchKeyboard(current);
    });
    screen.setInstallCancelCallback([&installer](){ installer.cancel(); });
    screen.setInstallPauseCallbacks([&installer](){ return installer.pauseDownload(); },
                                    [&installer](){ return installer.resumeDownload(); });
    screen.setInstalledDataProtectionCallbacks([&installer](){ return installer.beginInstalledDataProtection(); },
        [&installer](){ installer.endInstalledDataProtection(); });
    screen.setStorageBusyCallback([&installer, &queue](){
        return installer.busy() || queue.reportReady() ||
            (queue.protectedSession() && !queue.maintenanceAllowed());
    });
    screen.setStorageAppDisplayCallback([&catalogs](const std::string& appId,
        const std::string& titleId, std::string& name, std::string& icon) {
        return catalogs.savedZipAppDisplay(appId, titleId, name, icon);
    });
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    screen.setBetaDownloadTrialCallbacks(
        [&installer](bool enabled){installer.setBetaDownloadTrialEnabled(enabled);},
        [&installer](){return installer.peekCommunityDownload();},
        [&installer](const std::string& id){installer.acknowledgeBetaDownloadTrial(id);});
#endif
    screen.setInstallAcknowledgeCallback([&installer](){ installer.acknowledgeResult(); });
    screen.setInstallZipRecoveryCallback([&installer, &screen](bool keep, std::string& savedPath){ const bool resolved=installer.resolveZipRecovery(keep, &savedPath); if(resolved) screen.requestUx0SpaceRefresh(); return resolved; });
    screen.setDeleteSavedZipCallback([&installer, &screen](const std::string& appId, const std::string& titleId, const std::string& archivePath){
        const bool removed=installer.deleteSavedZip(appId,titleId,archivePath);
        if(removed) screen.requestUx0SpaceRefresh();
        return removed;
    });
    screen.setSavedZipCallbacks(
        [&installer](const psvitaalive::ui::CatalogItem& item) {
            std::vector<psvitaalive::ui::FullCatalogScreen::SavedZipOption> options;
            for (const auto& archive : installer.savedZips(item.id, item.titleId))
                options.push_back({archive.fileName, archive.archivePath, archive.partCount});
            return options;
        },
        [&installer, &screen, &submitQueue, &newJob](const psvitaalive::ui::CatalogItem& item,
                             const std::string& archivePath) {
            if (!screen.guardCatalogAction()) return false;
            auto job=newJob(item,false); q::Step step;
            step.savedZipPath=archivePath;
            job.steps.push_back(std::move(step));
            const int queued=submitQueue(std::move(job));
            if(queued>=0) return queued==1;
            if (screen.queueActive()) { screen.showToast(psvitaalive::L("QUEUE_BUSY"),4500); return false; }
            screen.setInstallDisplayItem(item);
            screen.prepareForHeavyWork();
            const bool started = installer.requestSavedZipExtraction(
                item.id, item.titleId, archivePath);
            if (started) screen.requestUx0SpaceRefresh();
            else screen.clearInstallDisplayItem();
            return started;
        });
    screen.setInstallCallbacks([&installer, &screen, &submitQueue, &newJob](const psvitaalive::ui::CatalogItem&item){
    if (!screen.guardCatalogAction()) return false;
    if (const char* blocked = psvitaalive::downloadPreflightStatusKey(psvitaalive::queryLinkConnectivity())) {
        screen.showToast(psvitaalive::L(blocked), 5600);
        return false; // Before opening any ZIP destination or error modal.
    }
    psvitaalive::diagnostics::log("[UI] INSTALL REQUEST name="+item.name+" title_id="+item.titleId+" url="+item.downloadUrl);
    if(item.downloadUrl.empty()||item.downloadFileName.empty())return false;
        std::string zrif;std::string ltype;std::string cid;std::string extractPath;
        for(const auto&L:item.linkDetails){if(L.url==item.downloadUrl){zrif=L.zrif;ltype=L.type;cid=L.contentId;extractPath=L.extractPath;break;}}
        std::string zipDestination;
        if(isZipName(item.downloadFileName) || psvitaalive::isDataOrGameFilesLinkType(ltype)){
            if(!extractPath.empty()){
                zipDestination=extractPath;
                psvitaalive::diagnostics::log(std::string("[UI] ZIP extract_path from catalog: ")+zipDestination);
            }else{
                zipDestination="ux0:data/";
                if(!promptZipDestination(zipDestination, screen)){psvitaalive::diagnostics::log("[UI] ZIP destination cancelled");return false;}
            }
        }
        {
            uint64_t exp = parseCatalogSizeBytes(item.size);
            for (const auto& link : item.linkDetails) {
                if (link.url == item.downloadUrl) {
                    exp = psvitaalive::chooseSelectedLinkSizeBytes(
                        parseCatalogSizeBytes(link.size), exp,
                        link.url, item.downloadUrl);
                    break;
                }
            }
            auto job=newJob(item,false); q::Step step;
            step.url=item.downloadUrl; step.fileName=item.downloadFileName;
            step.destination=zipDestination; step.zrif=zrif; step.linkType=ltype;
            step.contentId=cid; step.expectedBytes=exp;
            bool primaryHomebrewDownload=false;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
            primaryHomebrewDownload=screen.activeCatalog()==psvitaalive::ui::CatalogType::Homebrew;
            step.primaryHomebrewDownload=primaryHomebrewDownload;
#endif
            job.steps.push_back(std::move(step));
            const int queued=submitQueue(std::move(job));
            if(queued>=0) return queued==1;
            installer.setPendingCatalogMeta(item.id, item.version, item.versionDate, 0, item.titleId);
            screen.setInstallDisplayItem(item);
            screen.prepareForHeavyWork();
            const bool started = installer.requestInstall(item.downloadUrl,item.downloadFileName,zipDestination,zrif,ltype,cid,item.name,exp,
                {},{},false,primaryHomebrewDownload);
            if (!started) screen.clearInstallDisplayItem();
            return started;
        }},[&installer](){return installStatusText(installer.status());});
    auto makeStep=[&screen](const psvitaalive::ui::CatalogItem&item,const psvitaalive::ui::CatalogLink&link,q::Step& step)->bool {
        if (!screen.guardCatalogAction()) return false;
        const std::string type=link.type;
        const bool isPlugin=(type=="Plugin"||type=="plugin"||type=="Plugins"||type=="plugins");
        const bool actionable=isPlugin||(type=="Download"||type=="download"||type=="Downloads"||type=="Mirror"||type=="mirror"||type=="DLC"||type=="dlc"||type=="Data Files"||type=="Game Files"||link.url.find(".vpk")!=std::string::npos||link.url.find(".pkg")!=std::string::npos||link.url.find(".zip")!=std::string::npos||link.url.find(".pbp")!=std::string::npos||link.url.find(".iso")!=std::string::npos||link.url.find(".cso")!=std::string::npos||link.url.find(".suprx")!=std::string::npos||link.url.find(".skprx")!=std::string::npos);
        if(!actionable){psvitaalive::diagnostics::log(std::string("[UI] link is informational only: ")+link.url);return false;}
        if (const char* blocked = psvitaalive::downloadPreflightStatusKey(psvitaalive::queryLinkConnectivity())) {
            screen.showToast(psvitaalive::L(blocked), 5600);
            return false; // Never open a download/extraction dialog while disconnected.
        }
        psvitaalive::ui::CatalogItem requestItem=item;requestItem.downloadUrl=link.url;requestItem.downloadFileName=fileNameFromUrl(link.url,item.id);
        // Plugin: keep a stable on-device name (e.g. kubridge.skprx) even if the remote
        // URL uses a versioned filename like "kubridge v0.3.1 hotfix.skprx".
        if(isPlugin){
            auto baseFrom = [](const std::string& s)->std::string{
                if(s.empty()) return {};
                std::string u=s;
                const size_t q=u.find('?'); if(q!=std::string::npos) u.resize(q);
                const size_t slash=u.find_last_of("/\\");
                std::string n=(slash==std::string::npos)?u:u.substr(slash+1);
                // decode minimal %20 for readability in job paths only when still needed
                return n;
            };
            if(!link.line.empty()){
                const std::string n=baseFrom(link.line);
                if(!n.empty()) requestItem.downloadFileName=n;
            }else if(!link.name.empty() && (link.name.find(".skprx")!=std::string::npos || link.name.find(".suprx")!=std::string::npos || link.name.find(".skprx")!=std::string::npos)){
                requestItem.downloadFileName=link.name;
            }
        }
        psvitaalive::diagnostics::log(std::string("[UI] LINK INSTALL name=")+item.name+" type="+link.type+" url="+link.url);
        std::string zipDestination;
        if(isPlugin){
            zipDestination = link.extractPath.empty() ? "ur0:tai/" : link.extractPath;
            psvitaalive::diagnostics::log(std::string("[UI] Plugin extract_path: ")+zipDestination+" section="+link.section+" line="+link.line);
        } else if(isZipName(requestItem.downloadFileName) || psvitaalive::isDataOrGameFilesLinkType(link.type)){
            // Prefer per-link extract_path when present; otherwise ask the user.
            if(!link.extractPath.empty()){
                zipDestination=link.extractPath;
                psvitaalive::diagnostics::log(std::string("[UI] ZIP extract_path from catalog: ")+zipDestination);
            }else{
                zipDestination="ux0:data/";
                if(!promptZipDestination(zipDestination, screen)){
                    psvitaalive::diagnostics::log("[UI] ZIP destination cancelled");
                    return false;
                }
            }
        }
        step.url=requestItem.downloadUrl; step.fileName=requestItem.downloadFileName;
        step.destination=zipDestination; step.zrif=link.zrif; step.linkType=link.type;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        step.primaryHomebrewDownload=screen.activeCatalog()==psvitaalive::ui::CatalogType::Homebrew &&
            ((!item.downloadUrl.empty()&&link.url==item.downloadUrl)||
             psvitaalive::beta_download::isCountableDataLink(link.type)||
             psvitaalive::beta_download::isCountablePluginLink(link.type));
#endif
        step.contentId=link.contentId; step.pluginSection=link.section; step.pluginLine=link.line;
        step.expectedBytes=psvitaalive::chooseSelectedLinkSizeBytes(
            parseCatalogSizeBytes(link.size),parseCatalogSizeBytes(item.size),link.url,item.downloadUrl);
        return screen.guardCatalogAction();
    };
    screen.setLinkActionCallback([&](const psvitaalive::ui::CatalogItem& item,const psvitaalive::ui::CatalogLink& link){
        q::Step step;
        if(!makeStep(item,link,step)) return false;
        // Legacy batch/essential flows are exclusive and already own their cursor.
        if(!screen.installAllSpaceApproved() && !screen.isEssentialPluginsInstalling()) {
            auto job=newJob(item,false); job.steps.push_back(step);
            const int queued=submitQueue(std::move(job));
            if(queued>=0) return queued==1;
        }
        if(queue.protectedSession() || queue.reportReady()) return false;
        installer.setPendingCatalogMeta(item.id,item.version,item.versionDate,0,item.titleId);
        screen.setInstallDisplayItem(item); screen.prepareForHeavyWork();
        const bool started=installer.requestInstall(step.url,step.fileName,step.destination,
            step.zrif,step.linkType,step.contentId,item.name,step.expectedBytes,
            step.pluginSection,step.pluginLine,screen.installAllSpaceApproved(),
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
            step.primaryHomebrewDownload&&!screen.installAllSpaceApproved()
#else
            false
#endif
        );
        if(!started) screen.clearInstallDisplayItem();
        return started;
    });
    // Recovery reselects only an untouched, known internal Homebrew request.
    // Never deserialize a URL, zRIF, custom path, plugin line or backend token.
    auto restoreRecovery=[&](uint64_t id)->bool {
        const auto reject=[&]() {screen.showToast(psvitaalive::L("QUEUE_RECOVERY_MANUAL"),5600);return false;};
        if(!id || id>recovery.entries().size() || queue.protectedSession() || queue.reportReady() ||
           !screen.guardCatalogAction() || !screen.queueExternalReady())return reject();
        const auto record=recovery.entries()[static_cast<size_t>(id-1)];
        if(!record.restorable || record.interrupted ||
           record.routing!=q::recoveryRouting(q::Routing::capture(installer.settings())))return reject();
        psvitaalive::ui::CatalogItem item;
        if(!screen.queueRecoveryItem(record,item))return reject();
        if(record.systemDeferred) {
            // The explicit confirmation says to check the OS finished. A
            // local app marker is an additional guard, not a proof of version.
            std::string tid=item.titleId;
            if(tid.size()!=9)return reject();
            for(char& c:tid) { if(c>='a' && c<='z')c=static_cast<char>(c-'a'+'A');
                if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')))return reject(); }
            if(!storage.exists("ux0:app/"+tid+"/sce_sys/param.sfo")) {
                screen.showToast(psvitaalive::L("QUEUE_SYSTEM_NOT_INSTALLED"),5600);return false;
            }
        }
        if(const char* blocked=psvitaalive::downloadPreflightStatusKey(psvitaalive::queryLinkConnectivity())) {
            screen.showToast(psvitaalive::L(blocked),5600);return false;
        }
        auto job=newJob(item,record.installAll);
        for(const auto& saved:record.steps) {
            q::Step chosen; unsigned matches=0;
            for(const auto& link:item.linkDetails) {
                if(!link.zrif.empty() || !link.section.empty() || !link.line.empty() ||
                   q::recoverySource(link.url,link.type,link.contentId)!=saved.source)continue;
                q::Step step;step.url=link.url;step.fileName=fileNameFromUrl(link.url,item.id);
                step.linkType=link.type;step.contentId=link.contentId;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
                step.primaryHomebrewDownload=job.catalogType==static_cast<uint8_t>(psvitaalive::ui::CatalogType::Homebrew) &&
                    !item.downloadUrl.empty() && link.url==item.downloadUrl;
#endif
                if(isZipName(step.fileName) || psvitaalive::isDataOrGameFilesLinkType(link.type)) {
                    if(link.extractPath.empty())continue; // user-picked destinations require manual review
                    step.destination=link.extractPath;
                }
                step.expectedBytes=psvitaalive::chooseSelectedLinkSizeBytes(
                    parseCatalogSizeBytes(link.size),parseCatalogSizeBytes(item.size),link.url,item.downloadUrl);
                if(q::recoveryRequest(step)!=saved.request && link.url==item.downloadUrl)
                    step.fileName=item.downloadFileName;
                if(q::recoveryRequest(step)!=saved.request)continue;
                chosen=std::move(step);++matches;
            }
            if(matches!=1)return reject();
            job.steps.push_back(std::move(chosen));
        }
        if(installer.prepareQueuedJob(job)!=psvitaalive::InstallController::QueuePlan::Ready ||
           !q::recoveryRestorable(job) || job.steps.size()!=record.steps.size())return reject();
        for(size_t i=0;i<job.steps.size();++i)
            if(q::recoveryRequest(job.steps[i])!=record.steps[i].request)return reject();
        q::RecoveryEntry removed;
        const size_t index=static_cast<size_t>(id-1);
        if(!recovery.take(index,removed))return reject();
        recoveryDirty=true;
        if(submitQueue(std::move(job),false)==1)return true;
        recovery.insert(index,std::move(removed));recoveryDirty=true;syncRecovery(queue.session());
        return false;
    };
    screen.setQueueCallbacks(&queue.session(),
        [&](const psvitaalive::ui::CatalogItem& item,const std::vector<psvitaalive::ui::CatalogLink>& links,q::UpdateKind kind){
            auto job=newJob(item,kind!=q::UpdateKind::Vpk);
            job.updateKind=kind;
            // Resolve every selected destination once, before admission.
            for(const auto& link:links) {
                q::Step step;
                if(!makeStep(item,link,step)) return 0;
                job.steps.push_back(std::move(step));
            }
            return submitQueue(std::move(job),kind==q::UpdateKind::Vpk);
        },
        [&](QueueAction action,uint64_t id) {
            const auto token=queue.session().activeToken();
            switch(action) {
            case QueueAction::Cancel: {
                if(!queue.cancel(id))return false;
                if(!syncRecovery(queue.session()))screen.showToast(psvitaalive::L("QUEUE_CHECKPOINT_FAILED"),5600);
                return true;
            }
            case QueueAction::Pause:
                if(id && id==token.job)return queue.pause(token);
                if(!queue.pauseWaiting(id))return false;
                if(!syncRecovery(queue.session()))screen.showToast(psvitaalive::L("QUEUE_CHECKPOINT_FAILED"),5600);
                return true;
            case QueueAction::Resume:
                if(id!=token.job || !token.job) {
                    const auto* pending=queue.session().find(id);
                    if(!pending || pending->state!=q::State::Waiting)return false;
                    if(pending->hold==q::Hold::None && !pending->suspended) {
                        queue.retryCapacity();return true;
                    }
                    if(!queue.resumeWaiting(id,sceKernelGetProcessTimeWide()))return false;
                    if(!syncRecovery(queue.session()))screen.showToast(psvitaalive::L("QUEUE_CHECKPOINT_FAILED"),5600);
                    else if(queue.takeManualCapacityFailure())screen.showToast(psvitaalive::L("QUEUE_NO_SPACE"),5600);
                    return true;
                }
                if(queue.resume(token))return true;
                if(installer.queuedResumeCapacityDenied()) {
                    screen.showToast(psvitaalive::L("QUEUE_NO_SPACE"),5600);
                    return true; // handled; don't replace the capacity toast with QUEUE_BUSY
                }
                return false;
            case QueueAction::KeepZip: return id==token.job && queue.resolveZip(token,true);
            case QueueAction::DeleteZip: return id==token.job && queue.resolveZip(token,false);
            case QueueAction::RetrySpace: queue.retryCapacity(); return true;
            case QueueAction::ToggleGlobalPause: return queue.setGlobalPaused(!queue.globalPaused());
            case QueueAction::CloseReport: return queue.acknowledgeReport();
            case QueueAction::RestoreRecovery: return restoreRecovery(id);
            case QueueAction::DiscardRecovery: {
                if(!id || queue.protectedSession() || queue.reportReady())return false;
                q::RecoveryEntry removed;const size_t index=static_cast<size_t>(id-1);
                if(!recovery.take(index,removed))return false;
                recoveryDirty=true;
                if(syncRecovery(queue.session()))return true;
                recovery.insert(index,std::move(removed));recoveryDirty=true;return false;
            }
            }
            return false;
        });

    if(!screen.init()){psvitaalive::diagnostics::log("[System] UI initialization failed");installer.shutdown();catalogs.shutdown();images.shutdown();psvitaalive::diagnostics::shutdown();sceKernelExitProcess(1);return 1;}

    // Visible, offline-only startup maintenance. No catalog, image or download
    // worker is running here; every orphan job is exclusively owned by cleanup.
    screen.setCatalogLoading(true, ::psvitaalive::L("STARTUP_DOWNLOAD_CLEANUP_LABEL"),
                             0, 0, ::psvitaalive::L("STARTUP_DOWNLOAD_CLEANUP_CHECKING"));
    screen.updateAndDraw();
    installer.cleanupStartupDownloads([&screen](
        uint64_t completed, uint64_t total, const std::string& fileName, bool deleting) {
        const char* label = ::psvitaalive::L(deleting
            ? "STARTUP_DOWNLOAD_CLEANUP_DELETING"
            : "STARTUP_DOWNLOAD_CLEANUP_CHECKING");
        std::string message(label);
        if (!fileName.empty())
            message += " " + fileName.substr(0, 72);
        screen.setCatalogLoading(true, ::psvitaalive::L("STARTUP_DOWNLOAD_CLEANUP_LABEL"),
                                 completed, total, message);
        screen.updateAndDraw();
    });
    // PSVitaAlive-owned abandoned staging only; saved ZIPs remain untouched.
    psvitaalive::storage::StorageMaintenance::cleanupTransient();
    screen.requestUx0SpaceRefresh();

    screen.setCatalogLoading(true, ::psvitaalive::L("STARTUP_DOWNLOAD_CLEANUP_LABEL"),
                             1, 1, ::psvitaalive::L("STARTUP_DOWNLOAD_CLEANUP_READY"));
    screen.updateAndDraw();

    // VitaShell pattern: remove temporary self-update helper bubble if present.
    psvitaalive::UpdateChecker::cleanupUpdaterBubble();

    if (installer.settings().startupUpdateCheck) {
        psvitaalive::diagnostics::log("[Startup] update check enabled by config");
        psvitaalive::StartupUpdateManager startupUpdate;
        screen.setCatalogLoading(true, ::psvitaalive::L(::psvitaalive::TextId::StartupUpdateLabel), 0, 0, ::psvitaalive::L(::psvitaalive::TextId::CheckingForAppUpdates));
        if(!startupUpdate.start(PSVITAALIVE_VERSION)){
            screen.showToast(::psvitaalive::L(::psvitaalive::TextId::UpdateStartupUnavailable), 1800);
        }else{
            while(startupUpdate.isBusy()){
                const auto us = startupUpdate.snapshot();
                screen.setCatalogLoading(true, ::psvitaalive::L(::psvitaalive::TextId::StartupUpdateLabel), us.current, us.total,
                                          us.message.empty()?::psvitaalive::L(::psvitaalive::TextId::UpdatingApplicationMsg):us.message);
                if(!screen.updateAndDraw()){
                    startupUpdate.requestCancel();
                    break;
                }
                sceKernelDelayThread(16 * 1000);
            }
            startupUpdate.wait();
            const auto us = startupUpdate.snapshot();
            if(us.restartRequired){
                // Launch PSVAUPDT1 exactly like updater launches PSVAS1178:
                // LaunchAppByUri + ExitProcess (see updater/main.c launchClientAndExit).
                // Avoid DestroyOtherApp and heavy teardown that can hang client→updater.
                screen.setCatalogLoading(true, ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateLabel), 1, 1, ::psvitaalive::L(::psvitaalive::TextId::StartingUpdaterMsg));
                screen.updateAndDraw();
                psvitaalive::diagnostics::log("[Startup] main-thread handoff to PSVAUPDT1 (updater-style)");
                // Stop background workers so Shell is not fighting live threads.
                catalogs.shutdown();
                images.shutdown();
                installer.shutdown();
                screen.shutdown();
                psvitaalive::diagnostics::log("PSVitaAlive session END — launching updater");
                psvitaalive::diagnostics::shutdown();
                psvitaalive::UpdateChecker::launchUpdaterAndExit(); // LaunchAppByUri + ExitProcess
            }
            if(us.state == psvitaalive::StartupUpdateManager::State::Failed)
                screen.showToast(::psvitaalive::L(::psvitaalive::TextId::UpdateUnavailableContinue), 1800);
            else if(us.state == psvitaalive::StartupUpdateManager::State::Cancelled)
                screen.showToast(::psvitaalive::L("UPDATE_CANCELLED_CONTINUE"), 1600);
        }
    } else {
        psvitaalive::diagnostics::log("[Startup] update check disabled by config");
    }

    psvitaalive::diagnostics::log("[Startup] update phase finished — starting catalogs");


#ifndef PSVITAALIVE_STARTUP_HOMEBREW_ONLY
#define PSVITAALIVE_STARTUP_HOMEBREW_ONLY 1
#endif

    // Catalog and image workers do not exist until the startup update phase is finished.
    {
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        const uint64_t t=psvitaalive::catalog_trace::nowUs();
#endif
        const bool ok=catalogs.init();
        PSVA_TRACE_DURATION("catalog_manager_init",t,std::string("ok=")+(ok?"1":"0"));
        if(!ok)psvitaalive::diagnostics::log("[System] CatalogManager init failed");
    }
    auto imageCacheStartupProgress=[&screen](psvitaalive::ui::ImageCache::StartupMaintenancePhase phase,uint64_t current,uint64_t total){
        const char*message=::psvitaalive::L("IMAGE_CACHE_CHECKING");
        if(phase==psvitaalive::ui::ImageCache::StartupMaintenancePhase::Cleaning)message=::psvitaalive::L("IMAGE_CACHE_CLEANING");
        else if(phase==psvitaalive::ui::ImageCache::StartupMaintenancePhase::Ready)message=::psvitaalive::L("IMAGE_CACHE_READY");
        screen.setCatalogLoading(true,::psvitaalive::L("IMAGE_CACHE_LABEL"),current,total,message);
        screen.updateAndDraw();
    };
    {
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        const uint64_t t=psvitaalive::catalog_trace::nowUs();
#endif
        const bool ok=images.init(imageCacheStartupProgress);
        PSVA_TRACE_DURATION("image_cache_startup_init",t,std::string("ok=")+(ok?"1":"0"));
        if(!ok)psvitaalive::diagnostics::log("[System] ImageCache init failed");
    }
    screen.setImageCache(&images);

    const int catalogCount=(int)psvitaalive::ui::CatalogType::Count;
    int preloadIndex=0;bool startupCatalogs=true;bool homebrewReady=false;bool startupThemePending=false;bool startupNewsPending=false;bool startupEssentialPending=false;

    screen.setActiveCatalog(psvitaalive::ui::CatalogType::Homebrew);
    screen.setCatalogLoading(true,psvitaalive::ui::catalogName(psvitaalive::ui::CatalogType::Homebrew),0,0,::psvitaalive::L(::psvitaalive::TextId::LoadingHomebrewCatalogMsg));
    PSVA_TRACE_EVENT("startup_homebrew_request");
    screen.beginCatalogLoadMeasurement();
    if(!catalogs.request(psvitaalive::ui::CatalogType::Homebrew)){startupCatalogs=false;screen.setCatalogError(::psvitaalive::L(::psvitaalive::TextId::UnableToStartCatalogCheck));}

        
    screen.setAppSettings(installer.settings());
    screen.setPluginStatus(installer.plugins());
    screen.setSettingsSaveCallback([&installer, &screen](const psvitaalive::AppSettingsData& s) {
        installer.setSettings(s);
        screen.setAppSettings(s);
        psvitaalive::LocalizationManager::instance().setMode(s.languageMode, s.language);
    });

    // Defer plugin warning toasts until the UI has drawn at least once.
    // Showing toasts before the main loop has crashed on some Vita3K setups when
    // NoPspEmuDrm is missing (detection itself is fine — see PluginDetector logs).
    bool pluginWarnPending =
        installer.settings().startupPluginDetection && installer.settings().warnMissingPlugins;
    int pluginWarnFrames = 0;
    psvitaalive::diagnostics::log("[Startup] entering main loop (pluginWarnPending=" +
        std::string(pluginWarnPending ? "1" : "0") + ")");

    // Refresh UX0 only when a USER download or install finishes a phase.
    // ImageCache thumbnails/captures are deliberately excluded.
    using StorageInstallState = psvitaalive::InstallStatus::State;
    StorageInstallState previousStorageInstallState = installer.status().state;
    psvitaalive::ArchiveServiceProbe archiveProbe;
    bool archiveProbeStarted = false;
    uint64_t catalogHandoffStartupDueUs = 0;
    bool archiveProbeHandled = false;
    bool emptyCatalogRecoveryRequested[static_cast<int>(psvitaalive::ui::CatalogType::Count)] = {};
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    // Browsing and queue frame telemetry: bounded counters, at most one summary
    // every 10 seconds (or on a phase change), and only if slow frames occurred.
    // Keep UI draw time distinct from the rest of the main-loop interval.
    struct QueueFrameStats {
        uint64_t start=0, previous=0, frames=0, slow=0, verySlow=0, maxLoop=0, maxUi=0, maxOther=0, lastUi=0;
        std::string phase;
    } frameStats;
    auto flushFrameStats=[&]() {
        if(frameStats.slow)psvitaalive::diagnostics::log(std::string(frameStats.phase=="Browsing"?"[UiPerf] phase=":"[QueuePerf] phase=")+frameStats.phase+
            " frames="+std::to_string(frameStats.frames)+" over50ms="+std::to_string(frameStats.slow)+
            " over100ms="+std::to_string(frameStats.verySlow)+" max_loop_ms="+std::to_string(frameStats.maxLoop/1000)+
            " max_ui_ms="+std::to_string(frameStats.maxUi/1000)+" max_other_ms="+std::to_string(frameStats.maxOther/1000));
        frameStats.frames=frameStats.slow=frameStats.verySlow=frameStats.maxLoop=frameStats.maxUi=frameStats.maxOther=0;
    };
#endif
while(true){
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        const bool measureQueue=queue.protectedSession();
        const uint64_t frameBegin=sceKernelGetProcessTimeWide();
        if(frameStats.previous && frameBegin>=frameStats.previous) {
            const uint64_t interval=frameBegin-frameStats.previous;
            ++frameStats.frames;
            if(interval>=50000ULL)++frameStats.slow;
            if(interval>=100000ULL)++frameStats.verySlow;
            frameStats.maxLoop=std::max(frameStats.maxLoop,interval);
            frameStats.maxUi=std::max(frameStats.maxUi,frameStats.lastUi);
            frameStats.maxOther=std::max<uint64_t>(frameStats.maxOther,interval>frameStats.lastUi?interval-frameStats.lastUi:0ULL);
        }
        {
            static const std::string browseStage="Browsing";
            const auto& stage=measureQueue?queue.observation().status.stage:browseStage;
            if(!frameStats.start || frameStats.phase!=stage || frameBegin-frameStats.start>=10000000ULL) {
                flushFrameStats();
                frameStats.phase=stage;frameStats.start=frameBegin;
            }
            frameStats.previous=frameBegin;
        }
#endif
        if (!screen.updateAndDraw()) break;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        frameStats.lastUi=sceKernelGetProcessTimeWide()-frameBegin;
#endif

        // After a few frames, surface plugin warnings safely.        // After a few frames, surface plugin warnings safely.
        if (pluginWarnPending) {
            ++pluginWarnFrames;
            if (pluginWarnFrames >= 3) {
                pluginWarnPending = false;
                const auto& pl = installer.plugins();
                psvitaalive::diagnostics::log(
                    std::string("[Startup] plugin warn toast nonpdrm=") +
                    (pl.nonpdrm ? "1" : "0") +
                    " nopspK=" + (pl.nopspemudrmKern ? "1" : "0") +
                    " nopspU=" + (pl.nopspemudrmUser ? "1" : "0"));
                // NoPspEmuDrm missing: no startup toast (still detected in Settings + install path).
                if (!pl.nonpdrm) {
                    screen.showToast(::psvitaalive::L("WARN_NONPDRM_MISSING"), 4500);
                }
            }
        }
        const uint64_t now=sceKernelGetSystemTimeWide();
        psvitaalive::CatalogManager::Status cs=catalogs.status();
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        {
            static uint64_t lastTraceUs=0;
            const uint64_t traceNow=psvitaalive::catalog_trace::nowUs();
            if(traceNow-catTraceStarted<20000000ULL &&
               (lastTraceUs==0 || traceNow-lastTraceUs>=300000ULL)){
                lastTraceUs=traceNow;
                PSVA_TRACE_EVENT("startup_poll",
                    std::string("startup=")+(startupCatalogs?"1":"0")+
                    " state="+std::to_string((int)cs.state)+
                    " soft="+std::to_string(cs.softRefresh?1:0)+
                    " homebrew_ready="+std::to_string(homebrewReady?1:0)+
                    " progress="+std::to_string(cs.current)+"/"+std::to_string(cs.total));
            }
        }
#endif
        if(startupCatalogs&&cs.state==psvitaalive::CatalogManager::State::Loading){screen.setCatalogLoading(true,cs.label,cs.current,cs.total,progressMessage(cs.current,cs.total,catalogStatusText(cs.message),""));}
        else if(startupCatalogs&&cs.state==psvitaalive::CatalogManager::State::Failed){
            psvitaalive::diagnostics::log(std::string("[Startup] catalog failed: ")+cs.label+" error="+cs.error);
#if PSVITAALIVE_STARTUP_HOMEBREW_ONLY
            startupCatalogs=false;
            startupThemePending=true;
            // Preserve the existing image cache; images load while browsing.
            screen.setCatalogLoading(false,"",0,0,
                homebrewReady?(::psvitaalive::L(::psvitaalive::TextId::CatalogReadyMsg)):(::psvitaalive::L(::psvitaalive::TextId::CatalogUnavailableMsg)));
            if(!homebrewReady)
                screen.setCatalogError(cs.error.empty()?::psvitaalive::L(::psvitaalive::TextId::UnableToLoadCatalog):cs.error);
            psvitaalive::diagnostics::log("[Startup] homebrew-only startup finished (failed path)");
#else
            ++preloadIndex;
            if(preloadIndex<catalogCount){const auto next=(psvitaalive::ui::CatalogType)preloadIndex;screen.setCatalogLoading(true,psvitaalive::ui::catalogName(next),0,0,::psvitaalive::L(::psvitaalive::TextId::CheckingCatalogOfflineOk));catalogs.request(next);}
            else{
                startupCatalogs=false;startupThemePending=true;screen.setCatalogLoading(false,"",0,0,::psvitaalive::L(::psvitaalive::TextId::CatalogsReadyMsg));psvitaalive::diagnostics::log("[Startup] all catalogs processed; images load on demand");
            }
#endif
        }

        std::vector<psvitaalive::ui::CatalogItem> ready;psvitaalive::ui::CatalogType readyCatalog;
        if(catalogs.takeReady(ready,readyCatalog) && !ready.empty()){
            psvitaalive::diagnostics::log(std::string("[System] catalog ready: ")+psvitaalive::ui::catalogName(readyCatalog));
            PSVA_TRACE_EVENT("main_received_ready",
                std::string("catalog=")+psvitaalive::ui::catalogName(readyCatalog)+
                " items="+std::to_string(ready.size())+
                " startup="+std::to_string(startupCatalogs?1:0));
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
            const size_t readyCount=ready.size();
#endif
            if(startupCatalogs){
                if(readyCatalog==psvitaalive::ui::CatalogType::Homebrew){
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
                    const uint64_t uiBegan=psvitaalive::catalog_trace::nowUs();
#endif
                    screen.setCatalogItems(std::move(ready));
                    screen.setActiveCatalog(psvitaalive::ui::CatalogType::Homebrew);
                    PSVA_TRACE_DURATION("startup_screen_first_set",uiBegan,
                        "items="+std::to_string(readyCount));
                    homebrewReady=true;
                }
#if PSVITAALIVE_STARTUP_HOMEBREW_ONLY
                if(readyCatalog==psvitaalive::ui::CatalogType::Homebrew){
                    startupCatalogs=false;
                    startupThemePending=true;
                    // Catalog images are requested on demand by the UI.
                    screen.setCatalogLoading(false,"",0,0,::psvitaalive::L(::psvitaalive::TextId::CatalogReadyMsg));
                    psvitaalive::diagnostics::log("[Startup] homebrew ready (no multi-catalog preload)");
                }
#else
                ++preloadIndex;
                if(preloadIndex<catalogCount){const auto next=(psvitaalive::ui::CatalogType)preloadIndex;screen.setCatalogLoading(true,psvitaalive::ui::catalogName(next),0,0,::psvitaalive::L(::psvitaalive::TextId::CheckingCatalogOfflineOk));catalogs.request(next);}
                else{startupCatalogs=false;startupThemePending=true;screen.setCatalogLoading(false,"",0,0,::psvitaalive::L(::psvitaalive::TextId::CatalogsReadyMsg));psvitaalive::diagnostics::log("[Startup] all catalogs ready; images load on demand");}
#endif
            }else{
                // Runtime tab load or soft-refresh hot-swap.
                const auto readyStatus=catalogs.status();
                if(readyStatus.message=="Catalog updated" && readyCatalog==screen.activeCatalog()){
                    screen.refreshCatalogItems(std::move(ready));
                    // Avoid stacking one-off startup checks on the swap frame.
                    catalogHandoffStartupDueUs = sceKernelGetProcessTimeWide() + 900000ULL;
                }else{
                    screen.setCatalogItems(std::move(ready));
                    screen.setActiveCatalog(readyCatalog);
                }
                if(catalogs.isBusy()){
                    screen.setCatalogLoading(true,psvitaalive::ui::catalogName(readyCatalog),0,0,::psvitaalive::L("LOADING_CATALOG_FALLBACK"));
                }else{
                    screen.setCatalogLoading(false,psvitaalive::ui::catalogName(readyCatalog),1,1,"Ready");
                    // The shared catalog sync indicator owns the update toast.
                }
            }
        }

        // A Ready status must correspond to a real, unfiltered catalog.
        // Never treat a search with zero matches as a damaged cache.
        const auto recoveryStatus = catalogs.status();
        const auto recoveryCatalog = screen.activeCatalog();
        const int recoveryIndex = static_cast<int>(recoveryCatalog);
        if (recoveryStatus.state == psvitaalive::CatalogManager::State::Ready &&
            recoveryStatus.catalog == recoveryCatalog &&
            !screen.hasUnfilteredCatalogItems() && !catalogs.isBusy() &&
            !catalogs.actionBlockedByCatalog() &&
            !installer.busy() && !installer.queueProtectionActive() && !screen.catalogWorkExcluded() &&
            recoveryIndex >= 0 && recoveryIndex < catalogCount &&
            !emptyCatalogRecoveryRequested[recoveryIndex]) {
            emptyCatalogRecoveryRequested[recoveryIndex] = true;
            psvitaalive::diagnostics::log(std::string("[CatalogRecovery] Ready without items; force download: ") +
                psvitaalive::ui::catalogName(recoveryCatalog));
            screen.setCatalogLoading(true, psvitaalive::ui::catalogName(recoveryCatalog),
                0, 0, ::psvitaalive::L(::psvitaalive::TextId::LoadingCatalog));
            if (!catalogs.request(recoveryCatalog, true)) {
                startupCatalogs = false;
                screen.setCatalogError(::psvitaalive::L(::psvitaalive::TextId::UnableToLoadCatalog));
            }
        }

        if(!startupCatalogs){
            const auto csBusy=catalogs.status();
            if(catalogs.isBusy()||csBusy.state==psvitaalive::CatalogManager::State::Loading){
                const char* fallback =
                    csBusy.softRefresh
                        ? ::psvitaalive::L("CATALOG_SYNC_DOWNLOADING")
                        : ::psvitaalive::L("LOADING_CATALOG_FALLBACK");
                screen.setCatalogLoading(true,
                    csBusy.label.empty()?psvitaalive::ui::catalogName(csBusy.catalog):csBusy.label,
                    csBusy.current,csBusy.total,
                    csBusy.message.empty()?fallback:catalogStatusText(csBusy.message));
            } else {
                screen.setCatalogLoading(false, "", 0, 0, "");
                if (csBusy.state == psvitaalive::CatalogManager::State::Failed &&
                    csBusy.catalog == screen.activeCatalog() && !screen.hasUnfilteredCatalogItems())
                    screen.setCatalogError(::psvitaalive::L(::psvitaalive::TextId::UnableToLoadCatalog));
            }
        }

        // Only actual transfers trigger the thin divider and the three sync toasts.
        // The existing cache-first path, tabs and install/download UI remain untouched.
        {
            using Phase = psvitaalive::CatalogManager::RefreshPhase;
            static unsigned seenSerial = 0;
            static Phase lastToastPhase = Phase::None;
            static uint64_t completedAtMs = 0;
            const auto sync = catalogs.status();
            const uint64_t nowMs = sceKernelGetProcessTimeWide() / 1000ULL;
            if (sync.refreshSerial != seenSerial) {
                seenSerial = sync.refreshSerial;
                lastToastPhase = Phase::None;
                completedAtMs = 0;
            }
            const bool visibleCatalog = !startupCatalogs &&
                sync.catalog == screen.activeCatalog();
            if (visibleCatalog && sync.refreshPhase != lastToastPhase) {
                if (sync.refreshPhase == Phase::Downloading)
                    screen.showCatalogSyncToast(::psvitaalive::L("CATALOG_SYNC_DOWNLOADING"));
                else if (sync.refreshPhase == Phase::Applying)
                    screen.showCatalogSyncToast(::psvitaalive::L("CATALOG_SYNC_APPLYING"));
                else if (sync.refreshPhase == Phase::Updated)
                    screen.showCatalogSyncToast(::psvitaalive::L("CATALOG_SYNC_UPDATED"));
                lastToastPhase = sync.refreshPhase;
            }
            if (sync.refreshPhase == Phase::Updated && completedAtMs == 0)
                completedAtMs = nowMs;
            if (sync.refreshPhase != Phase::Updated) completedAtMs = 0;

            if (!visibleCatalog) {
                screen.setCatalogSyncProgress(false, 0.f);
            } else if (sync.refreshPhase == Phase::Downloading) {
                const float progress = sync.total > 0
                    ? 0.9f * std::min(1.0, (double)sync.current / (double)sync.total)
                    : 0.f;
                screen.setCatalogSyncProgress(true, progress, sync.total == 0);
            } else if (sync.refreshPhase == Phase::Applying) {
                // Parsing has no byte-level progress callback: hold at downloaded 90%.
                screen.setCatalogSyncProgress(true, 0.9f);
            } else {
                const bool complete = sync.refreshPhase == Phase::Updated &&
                    nowMs - completedAtMs < 750ULL;
                screen.setCatalogSyncProgress(complete, complete ? 1.f : 0.f);
            }
        }

        if(queue.protectedSession() || queue.reportReady()) {
            const auto queueNow=sceKernelGetProcessTimeWide();
            // Association is sampled, not a blocking Internet request. The
            // worker corroborates WAN failures with its bounded probes.
            static uint64_t linkSampleAt=0,linkStableSince=0;
            static bool queueLinkReady=true;
            if(!linkSampleAt || queueNow<linkSampleAt || queueNow-linkSampleAt>=500000ULL) {
                linkSampleAt=queueNow;
                if(psvitaalive::downloadPreflightStatusKey(psvitaalive::queryLinkConnectivity())) {
                    queueLinkReady=false;linkStableSince=0;
                } else if(!queueLinkReady) {
                    if(!linkStableSince)linkStableSince=queueNow;
                    if(queueNow>=linkStableSince && queueNow-linkStableSince>=3000000ULL)
                        queueLinkReady=true;
                }
            }
            const auto event=queue.tick(screen.queueExternalReady(),queueNow,queueLinkReady);
            if(event.state==q::TickState::Suspended)screen.requestUx0SpaceRefresh();
            if(queue.takeManualCapacityFailure())
                screen.showToast(psvitaalive::L("QUEUE_NO_SPACE"),5600);
            if(event.state==q::TickState::Settled || event.state==q::TickState::StartFailed) {
                if(const auto* job=queue.session().find(event.job)) {
                    if(event.step<job->steps.size()) {
                        const auto& step=job->steps[event.step];
                        if(step.state==q::State::Completed) {
                            if(step.component==q::Component::App)
                                psvitaalive::storage::InstalledDataManager::invalidateCachedPackageTitle(job->titleId);
                            if(step.component==q::Component::PspMedia)
                                psvitaalive::storage::InstalledDirectoryCache::invalidateMediaId(job->titleId);
                            if(step.component==q::Component::GameFiles || step.component==q::Component::DataFiles)
                                psvitaalive::storage::InstalledDataManager::invalidateCachedTitle(job->titleId);
                        }
                    }
                    // After the VPK is promoted, persist an explicit data obligation
                    // before the next step. Unknown dr alone still never creates one.
                    if(job->updateKind==q::UpdateKind::All && event.step<job->steps.size() &&
                       job->steps[event.step].component==q::Component::App &&
                       job->steps[event.step].state==q::State::Completed &&
                       job->dataRevision>0 && !q::shouldWriteDataRevision(*job)) {
                        if(!psvitaalive::update::InstalledReleaseTracker::writePendingDataRevision(
                           job->titleId,job->appId,job->version,job->dataRevision))
                            psvitaalive::diagnostics::log("[Queue] pending data revision receipt write failed");
                    }
                    bool dataReceiptOk=true;
                    if(q::shouldWriteDataRevision(*job)) {
                        dataReceiptOk=psvitaalive::update::InstalledReleaseTracker::writeDataRevision(job->titleId,job->appId,job->dataRevision);
                        if(!dataReceiptOk) psvitaalive::diagnostics::log("[Queue] data revision receipt write failed");
                    }
                    screen.queueJobSettled(*job,dataReceiptOk);
                }
                screen.requestUx0SpaceRefresh();
            }
            const bool recoveryChanged=recovery.observe(queue.session());
            recoveryDirty=recoveryDirty||recoveryChanged;
            if(recoveryDirty && !queue.session().activeToken().job &&
               (recoveryChanged || event.state==q::TickState::Settled || event.state==q::TickState::StartFailed ||
                event.state==q::TickState::Finished))syncRecovery(queue.session());
            // Capture display-only terminal records on lifecycle changes, never per-frame I/O.
            bool historyChanged=false;
            if(queueHistory.observedGeneration()!=queue.session().generation()) {
                const auto now=std::time(nullptr);
                historyChanged=queueHistory.observe(queue.session(),now>0?static_cast<uint64_t>(now):0);
                historyDirty=historyDirty||historyChanged;
            }
            if(historyDirty && !queue.session().activeToken().job &&
               (historyChanged || event.state==q::TickState::Settled ||
                event.state==q::TickState::StartFailed || event.state==q::TickState::Finished)) {
                if(historyStore.save(queueHistory)) historyDirty=false;
                else psvitaalive::diagnostics::log("[Queue] history save failed; previous valid slot retained");
            }
            screen.setQueueFrame(queue.protectedSession(),queue.reportReady(),queue.observation().status,
                event.state==q::TickState::WaitingSpace,event.state==q::TickState::InvariantBlocked,
                event.state==q::TickState::WaitingNetwork,queue.globalPaused(),queue.pauseTransition());
            const auto& imageStatus=queue.observation().status;
            const bool imageTransfer=imageStatus.state==psvitaalive::InstallStatus::State::Downloading &&
                imageStatus.stage=="Downloading" && !imageStatus.zipRecoveryAvailable;
            const bool imageKeyboard=screen.keyboardVisible();
            // Only the ordinary payload transfer admits visible screenshots.
            // Preserve the existing cached-icon exception in heavy phases.
            const bool imageShots=queue.protectedSession() &&
                psvitaalive::ui::queueScreenshotTransferAllowed(
                    imageStatus.state==psvitaalive::InstallStatus::State::Downloading,
                    imageStatus.stage=="Downloading",imageStatus.zipRecoveryAvailable,
                    queue.pauseTransition()||queue.globalPaused(),imageKeyboard);
            images.setQueueImagePolicy(imageKeyboard || (queue.protectedSession() && !imageTransfer),!imageKeyboard,imageShots);
            continue;
        }
        // Clear the report/view after an explicit acknowledgement in input.
        screen.setQueueFrame(false,false,{},false,false);
        installer.pollDownloadRecovery();
const psvitaalive::InstallStatus cur=installer.status();using InstallState=psvitaalive::InstallStatus::State;
        // One refresh on Downloading -> Installing (download finished), and
        // one on any terminal install outcome (success/error/cancel/cleanup).
        // State-edge detection prevents refreshing on every UI frame.
        if (cur.state != previousStorageInstallState) {
            if (cur.state == StorageInstallState::Failed &&
                cur.archiveSourceUnavailable) {
                // Defer the notice until the user acknowledges the existing
                // install error dialog; never obscure failure details/recovery.
                screen.queueArchiveServiceWarning(true);
                psvitaalive::diagnostics::log("[ArchiveProbe] user download failed on Archive.org; notice queued");
            }
            const bool downloaded = previousStorageInstallState == InstallState::Downloading
                                    && cur.state == InstallState::Installing;
            const bool finished = cur.state == InstallState::Completed
                               || cur.state == InstallState::Failed
                               || cur.state == InstallState::Cancelled;
            if (downloaded || finished) screen.requestUx0SpaceRefresh();
            if (cur.state == InstallState::Completed && !cur.titleId.empty()) {
                // Invalidate only what the completed installer wrote. A VPK
                // reinstall must not discard the Game Files size cache.
                if (cur.installPath.compare(0, 8, "ux0:app/") == 0)
                    psvitaalive::storage::InstalledDataManager::
                        invalidateCachedPackageTitle(cur.titleId);
                else if (cur.installPath.compare(0, 9, "ux0:data/") == 0)
                    psvitaalive::storage::InstalledDataManager::
                        invalidateCachedTitle(cur.titleId);
                else if(cur.installPath.compare(0,12,"ux0:pspemu/")==0 || cur.installPath.compare(0,12,"uma0:pspemu/")==0 ||
                    cur.installPath.find("pspemu/")!=std::string::npos)
                    psvitaalive::storage::InstalledDirectoryCache::invalidateMediaId(cur.titleId);
            }
            previousStorageInstallState = cur.state;
        }
        images.setNetworkPaused(screen.keyboardVisible()||cur.state==InstallState::Downloading||cur.state==InstallState::Paused||cur.state==InstallState::Installing);const bool active=cur.state==InstallState::Downloading||cur.state==InstallState::Paused||cur.state==InstallState::Installing||cur.state==InstallState::Completed||cur.state==InstallState::Failed||cur.state==InstallState::Cancelled;int outcome=0;if(cur.state==InstallState::Completed)outcome=1;else if(cur.state==InstallState::Cancelled)outcome=3;else if(cur.state==InstallState::Failed)outcome=2;screen.setInstallSpaceNotice(cur);screen.setInstallProgress(active,cur.current,cur.total,cur.bytesPerSecond,cur.stage,cur.fileName,cur.message,outcome,cur.liveAreaOk,cur.installPath,cur.titleId,cur.resultAutoCloseRemainingMs,cur.needsReboot,cur.zipRecoveryAvailable,cur.zipRecoveryPath,cur.zipRecoveryExtractPath,cur.zipRecoveryMayBeCorrupt,cur.archiveSourceUnavailable,
            (cur.state==InstallState::Downloading && cur.stage=="Downloading") ||
            cur.state==InstallState::Paused);
        // A ready or failed initial request has reached its terminal state.
        // The UI still waits for its visible splash to fade, except for
        // interactive first-run dialogs drawn above it.
        if (!startupCatalogs) screen.finishInitialCatalogInput();
        if(startupThemePending && !active && !screen.isThemeSetupVisible()){
            screen.openThemeSetupIfNeeded();
            if(!screen.isThemeSetupVisible()){
                // Already done or just closed without showing
                startupThemePending=false;
                startupNewsPending=true;
            }
        }
        // While theme modal is open, wait (do not open News yet).
        if(startupThemePending && screen.isThemeSetupVisible()){
            // stay pending until user saves
        } else if(startupThemePending && !screen.isThemeSetupVisible()){
            startupThemePending=false;
            startupNewsPending=true;
        }
        if(startupNewsPending && !active && !screen.isNewsVisible() && !screen.isThemeSetupVisible()){
            screen.runNewsCheck(false);
            if(screen.isNewsCheckDone() || screen.isNewsVisible()){
                startupNewsPending=false;
                startupEssentialPending=true;
            }
        }
        // After theme + news: recommend kubridge / fd_fix / libshacccg if missing
        if(startupEssentialPending && sceKernelGetProcessTimeWide() >= catalogHandoffStartupDueUs
           && !active && !catalogs.actionBlockedByCatalog()
           && !screen.isNewsVisible() && !screen.isThemeSetupVisible()
           && !screen.isEssentialPluginsVisible() && !screen.isEssentialPluginsInstalling()
           && !screen.isPluginRebootModal()){
            if(!screen.essentialPluginsPromptDone()){
                screen.tryShowEssentialPluginsPrompt();
            }
            if(screen.essentialPluginsPromptDone()
               && !screen.isEssentialPluginsVisible()
               && !screen.isEssentialPluginsInstalling()){
                startupEssentialPending=false;
            }
        }

        // Only start the one-shot server probe after THE ENTIRE startup modal
        // sequence (theme, news, recommended plugins) has finished.
        // It runs in a bounded background thread; never in render/input work.
        const bool startupDialogsFinished =
            !startupCatalogs && !startupThemePending && !startupNewsPending &&
            !startupEssentialPending &&
            !screen.isThemeSetupVisible() && !screen.isNewsVisible() &&
            !screen.isEssentialPluginsVisible() && !screen.isEssentialPluginsInstalling() &&
            !screen.isPluginRebootModal();
        // START shortcuts become available only after the startup sequence.
        // The gate also requires a released START sample before accepting it.
        if (startupDialogsFinished)
            ::psvitaalive::ui::finishClientControllerStartup();
        if (startupDialogsFinished && !archiveProbeStarted &&
            sceKernelGetProcessTimeWide() >= catalogHandoffStartupDueUs) {
            archiveProbeStarted = true;
            if (archiveProbe.start())
                psvitaalive::diagnostics::log("[ArchiveProbe] startup check launched");
            else
                psvitaalive::diagnostics::log("[ArchiveProbe] startup check unavailable");
        }
        if (archiveProbeStarted && !archiveProbeHandled &&
            archiveProbe.result() != psvitaalive::ArchiveServiceProbe::Result::Pending) {
            archiveProbeHandled = true;
            if (archiveProbe.result() == psvitaalive::ArchiveServiceProbe::Result::Unreachable)
                screen.queueArchiveServiceWarning(false);
        }
        if (startupDialogsFinished && !active)
            screen.openArchiveServiceWarningIfReady();
    }

    screen.setInstallProgress(false,0,0,0,"","","",0,false,"","");screen.shutdown();installer.shutdown();catalogs.shutdown();images.shutdown();sceAppUtilShutdown();psvitaalive::diagnostics::log("PSVitaAlive session END");psvitaalive::diagnostics::shutdown();sceKernelExitProcess(0);return 0;
}
