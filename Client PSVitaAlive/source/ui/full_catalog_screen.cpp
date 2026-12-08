#include "performance_diagnostics.hpp"
#include "catalog/catalog_memory_policy.hpp"
#include "ui/filter_grid.hpp"
#include "network/community_stage.hpp"
#include "ui/community_comment_layout.hpp"
#include "ui/controller_input.hpp"
#include "ui/skin_hints.hpp"
#include "ui/full_catalog_screen.hpp"
#include "ui/community_sticker_grid.hpp"
#include "ui/community_catalog_identity.hpp"
#include "ui/queue_progress_policy.hpp"
#include "ui/panel_reveal.hpp"
#include "ui/queue_image_policy.hpp"
#include <ctime>
#include "ui/catalog_grid_navigation.hpp"
#include "ui/feedback_scroll_math.hpp"
#include "ui/game_files_notice_policy.hpp"
#include "ui/detail_screenshot_visibility.hpp"
#include "ui/installed_game_index.hpp"
#include "ui/storage_catalog_policy.hpp"
#include "ui/installed_data_texture_policy.hpp"
#include "catalog/catalog_trace.hpp"
#include "ui/mascot_manager.hpp"
#include "ui/news_markdown.hpp"
#include "ui/web_page_link.hpp"
#include "ui/qr_code.hpp"
#include "qrcodegen.h"
#include "ui/web_qr_guide.hpp"
#include "installer/app_settings.hpp"
#include "installer/install_space_policy.hpp"
#include "storage/storage_manager.hpp"
#include "storage/installed_data_policy.hpp"
#include "installer/plugin_detector.hpp"
#include "installer/tai_config_editor.hpp"
#include "localization/localization.hpp"
#include "ui/ui_font.hpp"
#include "update/update_checker.hpp"
#include "update/update_decision.hpp"
#include "update/installed_release_tracker.hpp"
#include "update/data_revision_policy.hpp"
#include "update/data_revision_tracker.hpp"

#ifndef PSVITAALIVE_VERSION
#define PSVITAALIVE_VERSION "01.00"
#endif
#include "diagnostic_logger.hpp"
#include "network/error_reporter.hpp"
#include "network/connectivity_state.hpp"
#include "network/http_client.hpp"
#include "network/news_manager.hpp"
#include <psp2/ctrl.h>
#include <psp2/power.h>
#include <psp2/appmgr.h>
#include <psp2/touch.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/rtc.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/devctl.h>
#include <psp2/kernel/threadmgr.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <set>
#include <unordered_set>
#include <utility>
#include <string>
#include <vector>
namespace psvitaalive::ui { namespace {

std::string communityAverage(double value);

// Shared header/modal geometry: touch and rendering MUST use the same values.
// Shared UX0 footer width: render, Discord/Report placement and touch must match.
constexpr int UX0_FOOTER_PANEL_W = 280;
constexpr int QUEUE_CHIP_W=66, QUEUE_CHIP_RESERVE=QUEUE_CHIP_W+8;
constexpr int FILTER_CHIP_W = 192;
constexpr int FILTER_CHIP_Y = 8;
constexpr int FILTER_CHIP_H = 36;
constexpr int FILTER_CHIP_GAP = 8;
constexpr int HEADER_ACCOUNT_W=48, HEADER_ACCOUNT_Y=4, HEADER_ACCOUNT_H=44;
constexpr int HEADER_ACCOUNT_MARGIN=8, HEADER_BATTERY_W=90;
int headerStatusReserve(bool account){
    return HEADER_BATTERY_W+(account?HEADER_ACCOUNT_W+HEADER_ACCOUNT_MARGIN:0);
}
constexpr int FILTER_MODAL_W = 700, FILTER_MODAL_H = 500;
constexpr int FILTER_MODAL_X = (SCREEN_W-FILTER_MODAL_W)/2, FILTER_MODAL_Y = (SCREEN_H-FILTER_MODAL_H)/2;
constexpr int FILTER_GRID_X = FILTER_MODAL_X+(FILTER_MODAL_W-filter_grid::width)/2;
constexpr int FILTER_GRID_Y = FILTER_MODAL_Y+62;
static_assert(FILTER_GRID_Y+filter_grid::height<=FILTER_MODAL_Y+FILTER_MODAL_H-35);
// Experimental download-only touch action. Keep a single layout definition
// shared by touch hit-testing and progress-overlay rendering.
constexpr int DOWNLOAD_TOUCH_PANEL_W = 900;
constexpr int DOWNLOAD_TOUCH_PANEL_H = 508;
constexpr int DOWNLOAD_TOUCH_GROUP_W = 520;
constexpr int DOWNLOAD_TOUCH_PAUSE_W = 250;
constexpr int DOWNLOAD_TOUCH_GAP = 20;
constexpr int DOWNLOAD_TOUCH_BUTTON_H = 50;
constexpr int DOWNLOAD_TOUCH_Y = 410;
// Shared geometry for rendering and touch in the existing space warning.
struct SpaceWarningButtons {
    int y,h=54,storageX=0,storageW=0,webX=0,webW=0,closeX=0,closeW=0;
    SpaceWarningButtons(int x,int top,int w,int hgt,bool storage,bool web):
        y(top+hgt-88) {
        const int count=1+static_cast<int>(storage)+static_cast<int>(web);
        const int gap=count==3?12:22;
        const int width=count==1?280:(w-56-gap*(count-1))/count;
        int next=x+(w-(width*count+gap*(count-1)))/2;
        if(storage){storageX=next;storageW=width;next+=width+gap;}
        if(web){webX=next;webW=width;next+=width+gap;}
        closeX=next;closeW=width;
    }
};


// Only active queue frames, and only genuinely slow calls. Each call site
// owns a separate rate limit; logging never happens for normal frames.
extern bool gQueueSessionProtection;
void startAsyncInstallProbe();
void stopAsyncInstallProbe();
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
struct QueueUiSpan {
    const char* label;
    uint64_t& lastLog;
    uint64_t begin;
    QueueUiSpan(const char* name,uint64_t& last):label(name),lastLog(last),
        begin(sceKernelGetProcessTimeWide()){}
    ~QueueUiSpan(){
        if(!begin)return;
        const uint64_t now=sceKernelGetProcessTimeWide();
        if(now-begin<100000ULL || (lastLog && now-lastLog<5000000ULL))return;
        lastLog=now;
        diagnostics::log(std::string(gQueueSessionProtection?"[QueueUiPerf] operation=":"[UiPerf] operation=")+label+" ms="+std::to_string((now-begin)/1000ULL));
    }
};
#endif
// The catalog and its embedded keyboard render with vita2d only.
inline void startSkinFrame() {
    // Preserve the verified GPU arena lifetime and scissor safety.
    skin::beginFrame();
    if (vita2d_get_clipping_enabled()) vita2d_disable_clipping();
}
inline void finishFrame() {
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    static uint64_t lastLog=0;
    QueueUiSpan perf("gpu_present",lastLog);
#endif
    if (vita2d_get_clipping_enabled()) vita2d_disable_clipping();
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

constexpr uint32_t NAV_DIRECTION_MASK =
    SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT;

uint32_t leftStickNavMask(const SceCtrlData& pad) {
    return ::psvitaalive::ui::clientStickDirections(pad);
}


std::string formatBytesShort(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL * 1024ULL)
        sceClibSnprintf(buf, sizeof(buf), "%.2fG", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024ULL * 1024ULL)
        sceClibSnprintf(buf, sizeof(buf), "%.1fM", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ULL)
        sceClibSnprintf(buf, sizeof(buf), "%lluK", (unsigned long long)(bytes / 1024ULL));
    else
        sceClibSnprintf(buf, sizeof(buf), "%lluB", (unsigned long long)bytes);
    return buf;
}

struct Ux0SpaceInfo {
    bool ok = false;
    uint64_t freeBytes = 0;
    uint64_t totalBytes = 0;
};

// Disk queries may take hundreds of milliseconds under ux0 I/O pressure.
// Never call sceIoDevctl from drawFooterBar() or another render-path consumer.
// The small mutex only protects a copy of three in-memory snapshot fields.
SceUID gUx0SnapshotMutex = -1;
SceUID gUx0SnapshotSema = -1;
SceUID gUx0SnapshotThread = -1;
std::atomic<bool> gUx0SnapshotStop{false};
std::atomic<uint32_t> gUx0SnapshotQueries{0};
std::atomic<uint32_t> gUx0SnapshotSlowQueries{0};
std::atomic<uint32_t> gUx0SnapshotLongestMs{0};
Ux0SpaceInfo gUx0Snapshot{};

int ux0SnapshotWorker(SceSize, void*) {
    while (true) {
        // Sleeps in the kernel until startup or a completed user transfer.
        // Automatic icon/screenshot downloads never signal this semaphore.
        if (sceKernelWaitSema(gUx0SnapshotSema, 1, nullptr) < 0) break;
        if (gUx0SnapshotStop.load(std::memory_order_relaxed)) break;
        struct {
            uint64_t max_size;
            uint64_t free_size;
            uint32_t cluster_size;
            void* unk;
        } info{};
        const uint64_t beginUs = sceKernelGetProcessTimeWide();
        const int rc = sceIoDevctl("ux0:", 0x3001, nullptr, 0, &info, sizeof(info));
        const uint64_t endUs = sceKernelGetProcessTimeWide();
        const uint32_t elapsedMs = endUs >= beginUs
            ? static_cast<uint32_t>((endUs - beginUs) / 1000ULL) : 0;
        gUx0SnapshotQueries.fetch_add(1, std::memory_order_relaxed);
        if (elapsedMs >= 150) gUx0SnapshotSlowQueries.fetch_add(1, std::memory_order_relaxed);
        if (elapsedMs > gUx0SnapshotLongestMs.load(std::memory_order_relaxed))
            gUx0SnapshotLongestMs.store(elapsedMs, std::memory_order_relaxed);

        if (rc >= 0 && !gUx0SnapshotStop.load(std::memory_order_relaxed)) {
            sceKernelLockMutex(gUx0SnapshotMutex, 1, nullptr);
            gUx0Snapshot.ok = true;
            gUx0Snapshot.freeBytes = info.free_size;
            gUx0Snapshot.totalBytes = info.max_size > 0 ? info.max_size : info.free_size;
            sceKernelUnlockMutex(gUx0SnapshotMutex, 1);
        }
    }
    return 0;
}

// Notification is nonblocking even if ux0 is very busy. The one-slot
// semaphore coalesces overlapping completions into one pending refresh.
void signalUx0SnapshotRefresh() {
    if (gUx0SnapshotSema < 0 || gUx0SnapshotStop.load(std::memory_order_relaxed)) return;
    sceKernelSignalSema(gUx0SnapshotSema, 1);
}

void startUx0SnapshotWorker() {
    if (gUx0SnapshotThread >= 0) return;
    gUx0Snapshot = {};
    gUx0SnapshotStop.store(false, std::memory_order_relaxed);
    gUx0SnapshotQueries.store(0, std::memory_order_relaxed);
    gUx0SnapshotSlowQueries.store(0, std::memory_order_relaxed);
    gUx0SnapshotLongestMs.store(0, std::memory_order_relaxed);
    gUx0SnapshotMutex = sceKernelCreateMutex("PSVitaAliveUx0Space", 0, 0, nullptr);
    if (gUx0SnapshotMutex < 0) {
        diagnostics::log("[Ux0Space] snapshot mutex unavailable; footer shows ux0 n/a");
        return;
    }
    gUx0SnapshotSema = sceKernelCreateSema("PSVitaAliveUx0Trigger", 0, 0, 1, nullptr);
    if (gUx0SnapshotSema < 0) {
        sceKernelDeleteMutex(gUx0SnapshotMutex);
        gUx0SnapshotMutex = -1;
        diagnostics::log("[Ux0Space] trigger semaphore unavailable; footer shows ux0 n/a");
        return;
    }
    gUx0SnapshotThread = sceKernelCreateThread(
        "PSVitaAliveUx0Space", ux0SnapshotWorker, 0x10000110, 16 * 1024, 0, 0, nullptr);
    if (gUx0SnapshotThread < 0) {
        sceKernelDeleteSema(gUx0SnapshotSema);
        gUx0SnapshotSema = -1;
        sceKernelDeleteMutex(gUx0SnapshotMutex);
        gUx0SnapshotMutex = -1;
        diagnostics::log("[Ux0Space] snapshot worker unavailable; footer shows ux0 n/a");
        return;
    }
    if (sceKernelStartThread(gUx0SnapshotThread, 0, nullptr) < 0) {
        sceKernelDeleteThread(gUx0SnapshotThread);
        gUx0SnapshotThread = -1;
        sceKernelDeleteSema(gUx0SnapshotSema);
        gUx0SnapshotSema = -1;
        sceKernelDeleteMutex(gUx0SnapshotMutex);
        gUx0SnapshotMutex = -1;
        diagnostics::log("[Ux0Space] snapshot worker start failed; footer shows ux0 n/a");
        return;
    }
    signalUx0SnapshotRefresh(); // Exactly one initial capacity query.
    diagnostics::log("[Ux0Space] async worker started mode=events startup=1 after_transfer=1 periodic=0");
}

void stopUx0SnapshotWorker() {
    gUx0SnapshotStop.store(true, std::memory_order_relaxed);
    if (gUx0SnapshotThread >= 0) {
        sceKernelSignalSema(gUx0SnapshotSema, 1); // Wake idle worker before joining.
        sceKernelWaitThreadEnd(gUx0SnapshotThread, nullptr, nullptr);
        sceKernelDeleteThread(gUx0SnapshotThread);
        gUx0SnapshotThread = -1;
        char msg[170];
        sceClibSnprintf(msg, sizeof(msg),
            "[Ux0Space] async worker stopped queries=%u slow_ge_150ms=%u longest_ms=%u",
            (unsigned)gUx0SnapshotQueries.load(std::memory_order_relaxed),
            (unsigned)gUx0SnapshotSlowQueries.load(std::memory_order_relaxed),
            (unsigned)gUx0SnapshotLongestMs.load(std::memory_order_relaxed));
        diagnostics::log(msg);
    }
    if (gUx0SnapshotSema >= 0) {
        sceKernelDeleteSema(gUx0SnapshotSema);
        gUx0SnapshotSema = -1;
    }
    if (gUx0SnapshotMutex >= 0) {
        sceKernelDeleteMutex(gUx0SnapshotMutex);
        gUx0SnapshotMutex = -1;
    }
    gUx0Snapshot = {};
}

Ux0SpaceInfo queryUx0Space() {
    if (gUx0SnapshotMutex < 0) return {};
    sceKernelLockMutex(gUx0SnapshotMutex, 1, nullptr);
    const Ux0SpaceInfo cached = gUx0Snapshot;
    sceKernelUnlockMutex(gUx0SnapshotMutex, 1);
    return cached;
}

std::string ux0FreeSpaceLabel() {
    const Ux0SpaceInfo s = queryUx0Space();
    if (!s.ok) return "ux0 --";
    char buf[64];
    sceClibSnprintf(buf, sizeof(buf), "%s/%s",
                    formatBytesShort(s.freeBytes).c_str(),
                    formatBytesShort(s.totalBytes).c_str());
    return buf;
}


/** Best human-readable size for a catalog card (item.size or first download link size). */
std::string itemDisplaySize(const CatalogItem& it) {
    if (!it.size.empty()) return it.size;
    for (const auto& link : it.linkDetails) {
        if (link.recommended && !link.size.empty()) return link.size;
    }
    for (const auto& link : it.linkDetails) {
        if (!link.size.empty()) return link.size;
    }
    return std::string();
}

/** Normalize link.type for comparisons (lowercase, collapse spaces). */
std::string normalizeLinkType(std::string t) {
    for (char& c : t) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c == '_' || c == '-') c = ' ';
    }
    std::string out;
    out.reserve(t.size());
    bool space = false;
    for (char c : t) {
        if (c == ' ') {
            if (!space && !out.empty()) {
                out.push_back(' ');
                space = true;
            }
        } else {
            out.push_back(c);
            space = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}


/** True when link name indicates Data/Game Files (case-insensitive, normalized). */
bool linkNameSuggestsDataFiles(const CatalogLink& l) {
    const std::string n = normalizeLinkType(l.name);
    if (n.empty()) return false;
    if (n == "data" || n == "datafiles") return true;
    if (n.find("data files") != std::string::npos) return true;
    if (n.find("data file") != std::string::npos) return true;
    return false;
}

bool linkNameSuggestsGameFiles(const CatalogLink& l) {
    const std::string n = normalizeLinkType(l.name);
    if (n.empty()) return false;
    if (n == "gamefiles") return true;
    if (n.find("game files") != std::string::npos) return true;
    if (n.find("game file") != std::string::npos) return true;
    return false;
}

bool isDownloadLikeType(const std::string& t) {
    return t == "download" || t == "downloads" || t == "mirror";
}

bool itemHasLinkType(const CatalogItem& it, const char* needle) {
    const std::string want = needle;
    for (const auto& link : it.linkDetails) {
        const std::string t = normalizeLinkType(link.type);
        if (t == want) return true;
        if (want == "data files" || want == "data file") {
            if (t == "data files" || t == "data file" || t == "datafiles" || t == "data") return true;
            // Download-type links named like "Game/Data Files ..." also count.
            if (isDownloadLikeType(t) && linkNameSuggestsDataFiles(link)) return true;
            continue;
        }
        if (want == "game files" || want == "game file") {
            if (t == "game files" || t == "game file" || t == "gamefiles") return true;
            if (isDownloadLikeType(t) && linkNameSuggestsGameFiles(link)) return true;
            continue;
        }
        if (want == "dlc" && (t == "dlcs" || t == "downloadable content")) return true;
        if (want == "mod" && (t == "mods")) return true;
        if (want == "mods" && (t == "mod")) return true;
        if (want == "update" && (t == "updates")) return true;
        if (want == "updates" && (t == "update")) return true;
        if (want == "pkg" && (t == "pkgs")) return true;
        if (want == "download" && (t == "downloads" || t == "mirror")) return true;
        if (want == "downloads" && (t == "download" || t == "mirror")) return true;
    }
    return false;
}

/** Size from first Data Files / Game Files link (prefer Game Files). */
std::string itemExtraDataGameSize(const CatalogItem& it) {
    std::string dataSz;
    for (const auto& link : it.linkDetails) {
        if (link.size.empty()) continue;
        const std::string typ = normalizeLinkType(link.type);
        const bool gameByType = (typ == "game files" || typ == "game file" || typ == "gamefiles");
        const bool dataByType = (typ == "data files" || typ == "data file" || typ == "datafiles" || typ == "data");
        const bool gameByName = isDownloadLikeType(typ) && linkNameSuggestsGameFiles(link);
        const bool dataByName = isDownloadLikeType(typ) && linkNameSuggestsDataFiles(link);
        if (gameByType || gameByName)
            return link.size;
        if ((dataByType || dataByName) && dataSz.empty())
            dataSz = link.size;
    }
    return dataSz;
}

/**
 * Card size label: app size, or "16 MB + 1.5 GB" when a Data/Game Files
 * payload size is also known (and different from the main size).
 */
std::string itemCardSizeLabel(const CatalogItem& it) {
    std::string base;
    if (!it.size.empty()) {
        base = it.size;
    } else {
        for (const auto& link : it.linkDetails) {
            if (link.size.empty()) continue;
            const std::string typ = normalizeLinkType(link.type);
            if (typ == "data files" || typ == "data file" || typ == "datafiles" || typ == "data"
                || typ == "game files" || typ == "game file" || typ == "gamefiles")
                continue;
            if (isDownloadLikeType(typ) && (linkNameSuggestsDataFiles(link) || linkNameSuggestsGameFiles(link)))
                continue;
            if (link.recommended) {
                base = link.size;
                break;
            }
            if (base.empty()) base = link.size;
        }
    }
    const std::string extra = itemExtraDataGameSize(it);
    if (base.empty()) return extra.empty() ? itemDisplaySize(it) : extra;
    if (extra.empty() || extra == base) return base;
    return base + " + " + extra;
}

// LiveArea brand palette (mutable - ColorTheme swaps accent/surfaces at runtime)
unsigned BG=RGBA8(0x0A,0x0A,0x0A,255);
unsigned SURFACE=RGBA8(0x1A,0x1A,0x1A,255);
unsigned SURFACE2=RGBA8(0x12,0x12,0x14,255);
unsigned PANEL=RGBA8(0x0E,0x0E,0x10,255);
unsigned BORDER=RGBA8(0x2A,0x2A,0x2E,255);
unsigned TEXT=RGBA8(0xAA,0xAA,0xAA,255);
unsigned DIM=RGBA8(0x66,0x66,0x6A,255);
unsigned ACCENT=RGBA8(0x3B,0xFF,0x00,255);       // #3BFF00 default
unsigned ACCENT_DIM=RGBA8(0x3B,0xFF,0x00,90);
unsigned ACCENT_SOFT=RGBA8(0x3B,0xFF,0x00,40);
unsigned WHITE=RGBA8(0xF0,0xF0,0xF0,255);
unsigned SILVER=RGBA8(0xC8,0xC8,0xCC,255);

// Header and OLED protection share a cached power reading (not a per-frame SDK call).
struct BatteryDisplayState {
    int percent = -1; // unknown: never present an error as 0%
    bool charging = false;
};

BatteryDisplayState batteryDisplayState() {
    static BatteryDisplayState cached{};
    static uint64_t lastPollMs = 0;
    const uint64_t nowMs = sceKernelGetProcessTimeWide() / 1000ULL;
    if (lastPollMs == 0 || nowMs < lastPollMs || nowMs - lastPollMs >= 15000ULL) {
        const int percent = scePowerGetBatteryLifePercent();
        cached.percent = percent >= 0 && percent <= 100 ? percent : -1;
        cached.charging = cached.percent >= 0 && scePowerIsBatteryCharging() > 0;
        lastPollMs = nowMs;
    }
    return cached;
}

// Atlas-backed outline, live charge fill and unchanged 15-second battery polling.
void drawBatteryIndicator(const ::psvitaalive::ui::UiFont* font,
                          int anchorX, int topY, float textScale, bool centered) {
    const BatteryDisplayState state = batteryDisplayState();
    char label[12];
    if (state.percent >= 0)
        sceClibSnprintf(label, sizeof(label), "%d%%", state.percent);
    else
        sceClibSnprintf(label, sizeof(label), "--%%");
    const int labelWidth = ::psvitaalive::ui::uiTextWidth(font, textScale, label);
    const int x = centered ? anchorX - (28 + labelWidth) / 2 : anchorX;
    const unsigned levelColor = state.percent >= 0 && state.percent <= 15
        ? RGBA8(0xE0, 0x55, 0x48, 255) : ACCENT;
    if (skin::ready()) {
        // Empty battery frame from the atlas; only the level is live geometry.
        // A 30px sprite maps the SVG's inner bounds to this existing 28px slot.
        const float ix=x-4.f, iy=topY-7.f;
        if (state.percent > 0) {
            const float charge=std::min(100,state.percent)/100.f;
            vita2d_draw_rectangle(ix+7.f,iy+11.f,15.f*charge,9.f,levelColor);
        }
        skin::icon(skin::icons_atlas::icon_battery,ix,iy,30.f,levelColor);
        if (state.charging)
            skin::icon(skin::icons_atlas::icon_charging,ix,iy,30.f,WHITE);
    } else {
        vita2d_draw_rectangle(x, topY + 1, 22, 14, levelColor);
        vita2d_draw_rectangle(x + 2, topY + 3, 18, 10, SURFACE2);
        vita2d_draw_rectangle(x + 22, topY + 5, 3, 6, levelColor);
        if (state.percent > 0) {
            const int fill = 18 * state.percent / 100;
            if (fill > 0) vita2d_draw_rectangle(x + 2, topY + 3, fill, 10, levelColor);
        }
        if (state.charging) {
            // A small plus denotes charging without a special font character.
            vita2d_draw_rectangle(x + 9, topY + 7, 6, 2, WHITE);
            vita2d_draw_rectangle(x + 11, topY + 5, 2, 6, WHITE);
        }
    }
    ::psvitaalive::ui::uiDrawText(font, x + 28, topY + 14,
                                  state.percent >= 0 ? SILVER : DIM, textScale, label);
}


// OLED protection mode for long-running download / extract / install phases.
// It only affects rendering/input; installer, curl, power locks and job control stay untouched.
enum class ProtectionPhase {
    None = 0,
    Downloading,
    Extracting,
    Installing,
    Deleting
};

constexpr uint64_t kProtectionDelayMs = 60ULL * 1000ULL;
constexpr uint64_t kProtectionMoveMs = 2ULL * 60ULL * 1000ULL;
constexpr int kProtectionBlockW = 430;
constexpr int kProtectionBlockH = 150;
constexpr int kQueueProtectionBlockW = 560, kQueueProtectionBlockH = 250;
constexpr int kDeleteProtectionBlockH = 282;
constexpr int kProtectionMargin = 16;
constexpr int kProtectionMinMoveX = 140;
constexpr int kProtectionMinMoveY = 80;

ProtectionPhase gProtectionPhase = ProtectionPhase::None;
bool gProtectionActive = false;
bool gQueueSessionProtection = false;
bool gProtectionTouchConsumeUntilRelease = false;
uint64_t gProtectionPhaseStartMs = 0;
uint64_t gProtectionLastMoveMs = 0;
int gProtectionX = (SCREEN_W - kProtectionBlockW) / 2;
int gProtectionY = (SCREEN_H - kProtectionBlockH) / 2;
uint32_t gProtectionRngState = 0;
::psvitaalive::ui::MascotManager gProtectionMascotManager;
std::string gProtectionMascotSelection = "random";
bool gProtectionMascotStartPending = false;
bool gProtectionMascotStopPending = false;

uint64_t protectionNowMs() {
    return sceKernelGetProcessTimeWide() / 1000ULL;
}

uint32_t protectionRandom() {
    if (gProtectionRngState == 0) {
        const uint64_t t = sceKernelGetProcessTimeWide();
        gProtectionRngState = static_cast<uint32_t>(t ^ (t >> 32) ^ 0x9E3779B9u);
        if (gProtectionRngState == 0) gProtectionRngState = 0xA341316Cu;
    }
    uint32_t x = gProtectionRngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    gProtectionRngState = x ? x : 0xA341316Cu;
    return gProtectionRngState;
}

void protectionChoosePosition(bool forceDifferent) {
    const int minX = kProtectionMargin;
    const int minY = kProtectionMargin;
    const bool wide = gQueueSessionProtection || gProtectionPhase==ProtectionPhase::Deleting;
    const int maxX = SCREEN_W - (wide?kQueueProtectionBlockW:kProtectionBlockW) - kProtectionMargin;
    const int blockH=gProtectionPhase==ProtectionPhase::Deleting?kDeleteProtectionBlockH:
        wide?kQueueProtectionBlockH:kProtectionBlockH;
    const int maxY = SCREEN_H - blockH - kProtectionMargin;
    const int spanX = std::max(1, maxX - minX + 1);
    const int spanY = std::max(1, maxY - minY + 1);
    const int oldX = gProtectionX;
    const int oldY = gProtectionY;

    for (int attempt = 0; attempt < 12; ++attempt) {
        const int nx = minX + static_cast<int>(protectionRandom() % static_cast<uint32_t>(spanX));
        const int ny = minY + static_cast<int>(protectionRandom() % static_cast<uint32_t>(spanY));
        const bool movedEnough = std::abs(nx - oldX) >= kProtectionMinMoveX ||
                                 std::abs(ny - oldY) >= kProtectionMinMoveY;
        if (!forceDifferent || movedEnough || attempt == 11) {
            gProtectionX = nx;
            gProtectionY = ny;
            return;
        }
    }
}

ProtectionPhase protectionPhaseForStage(bool active, int outcome, const std::string& stage) {
    if (!active || outcome != 0) return ProtectionPhase::None;
    if(stage=="Deleting") return ProtectionPhase::Deleting;

    const bool extracting =
        stage.find("Extract") != std::string::npos ||
        stage.find("extract") != std::string::npos ||
        stage.find("ZIP") != std::string::npos ||
        stage.find("Unzip") != std::string::npos ||
        stage.find("Unpack") != std::string::npos;
    if (extracting) return ProtectionPhase::Extracting;

    const bool installing =
        stage == "Installing" ||
        stage == "Promoting" ||
        stage == "Cleaning" ||
        stage.find("Install") != std::string::npos ||
        stage.find("Promote") != std::string::npos ||
        stage.find("promote") != std::string::npos ||
        stage.find("Converting") != std::string::npos ||
        stage.find("Convert") != std::string::npos ||
        stage.find("ISO") != std::string::npos ||
        stage.find("Finishing") != std::string::npos;
    if (installing) return ProtectionPhase::Installing;

    const bool downloading =
        stage == "Downloading" ||
        stage == "Verifying" ||
        stage == "Cancelling" ||
        stage.empty();
    return downloading ? ProtectionPhase::Downloading : ProtectionPhase::None;
}

void protectionUpdateForJob(bool active, int outcome, const std::string& stage) {
    const ProtectionPhase next = protectionPhaseForStage(active, outcome, stage);
    const uint64_t now = protectionNowMs();

    if (next == ProtectionPhase::None) {
        if (gProtectionActive) diagnostics::log("[UI] OLED protection left: job phase ended");
        gProtectionPhase = ProtectionPhase::None;
        gProtectionActive = false;
        gProtectionPhaseStartMs = 0;
        gProtectionLastMoveMs = 0;
        gProtectionMascotStartPending = false;
        gProtectionMascotStopPending = true;
        return;
    }

    if (next != gProtectionPhase || gProtectionPhaseStartMs == 0) {
        gProtectionPhase = next;
        gProtectionActive = false;
        gProtectionPhaseStartMs = now;
        gProtectionLastMoveMs = 0;
        gProtectionMascotStartPending = false;
        gProtectionMascotStopPending = true;
        protectionChoosePosition(false);
        diagnostics::log("[UI] OLED protection phase timer started");
    }
}

void protectionTick() {
    if (gProtectionPhase == ProtectionPhase::None || gProtectionPhaseStartMs == 0) return;
    const uint64_t now = protectionNowMs();

    if (!gProtectionActive) {
        if (now >= gProtectionPhaseStartMs && (now - gProtectionPhaseStartMs) >= kProtectionDelayMs) {
            gProtectionActive = true;
            protectionChoosePosition(false);
            gProtectionLastMoveMs = now;
            gProtectionMascotStartPending = true;
            diagnostics::log("[UI] OLED protection entered");
        }
        return;
    }

    if (now >= gProtectionLastMoveMs && (now - gProtectionLastMoveMs) >= kProtectionMoveMs) {
        protectionChoosePosition(true);
        gProtectionLastMoveMs = now;
        diagnostics::log("[UI] OLED protection block moved");
    }
}

void protectionDismiss() {
    if (!gProtectionActive) return;
    gProtectionActive = false;
    gProtectionPhaseStartMs = protectionNowMs();
    gProtectionLastMoveMs = 0;
    gProtectionMascotStartPending = false;
    gProtectionMascotStopPending = true;
    diagnostics::log("[UI] OLED protection dismissed by user; grace timer restarted");
}

void protectionServiceMascot() {
    const uint64_t now = protectionNowMs();
    if (gProtectionMascotStopPending) {
        gProtectionMascotManager.stop();
        gProtectionMascotStopPending = false;
    }
    if (gProtectionMascotStartPending) {
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        static uint64_t lastLog=0;
        QueueUiSpan perf("mascot_start",lastLog);
#endif
        if (gProtectionActive) gProtectionMascotManager.start(gProtectionMascotSelection, now);
        gProtectionMascotStartPending = false;
    }
    if (gProtectionActive && gProtectionMascotManager.active())
        gProtectionMascotManager.update(now);
}

/** Rebuild RGBA with a new alpha; keeps RGB from c (vita2d RGBA8 = A<<24 | B<<16 | G<<8 | R). */
unsigned withAlpha(unsigned c, unsigned a) {
    return (c & 0x00FFFFFFu) | ((a & 0xFFu) << 24);
}

/** Full UI palette snapshot for smooth theme cross-fades. */
struct ThemePalette {
    unsigned bg = 0, surface = 0, surface2 = 0, panel = 0, border = 0;
    unsigned text = 0, dim = 0, white = 0, silver = 0;
    unsigned accent = 0, accentDim = 0, accentSoft = 0;
};

ThemePalette g_themeFrom{};
ThemePalette g_themeTo{};
bool g_themeBlending = false;
uint64_t g_themeBlendStartMs = 0;
constexpr float kThemeBlendMs = 420.f; // ~0.42s ease

ThemePalette captureThemePalette() {
    ThemePalette p;
    p.bg = BG; p.surface = SURFACE; p.surface2 = SURFACE2; p.panel = PANEL;
    p.border = BORDER; p.text = TEXT; p.dim = DIM; p.white = WHITE; p.silver = SILVER;
    p.accent = ACCENT; p.accentDim = ACCENT_DIM; p.accentSoft = ACCENT_SOFT;
    return p;
}

void applyThemePalette(const ThemePalette& p) {
    BG = p.bg; SURFACE = p.surface; SURFACE2 = p.surface2; PANEL = p.panel;
    BORDER = p.border; TEXT = p.text; DIM = p.dim; WHITE = p.white; SILVER = p.silver;
    ACCENT = p.accent; ACCENT_DIM = p.accentDim; ACCENT_SOFT = p.accentSoft;
}

unsigned lerpColorU(unsigned a, unsigned b, float t) {
    if (t <= 0.f) return a;
    if (t >= 1.f) return b;
    // vita2d RGBA8 layout: A<<24 | B<<16 | G<<8 | R
    const int ar = (int)(a & 0xFFu), ag = (int)((a >> 8) & 0xFFu), ab = (int)((a >> 16) & 0xFFu), aa = (int)((a >> 24) & 0xFFu);
    const int br = (int)(b & 0xFFu), bg = (int)((b >> 8) & 0xFFu), bb = (int)((b >> 16) & 0xFFu), ba = (int)((b >> 24) & 0xFFu);
    const int r = ar + (int)((br - ar) * t + 0.5f);
    const int g = ag + (int)((bg - ag) * t + 0.5f);
    const int bl = ab + (int)((bb - ab) * t + 0.5f);
    const int al = aa + (int)((ba - aa) * t + 0.5f);
    return RGBA8((unsigned)r, (unsigned)g, (unsigned)bl, (unsigned)al);
}

ThemePalette lerpThemePalette(const ThemePalette& a, const ThemePalette& b, float t) {
    ThemePalette o;
    o.bg = lerpColorU(a.bg, b.bg, t);
    o.surface = lerpColorU(a.surface, b.surface, t);
    o.surface2 = lerpColorU(a.surface2, b.surface2, t);
    o.panel = lerpColorU(a.panel, b.panel, t);
    o.border = lerpColorU(a.border, b.border, t);
    o.text = lerpColorU(a.text, b.text, t);
    o.dim = lerpColorU(a.dim, b.dim, t);
    o.white = lerpColorU(a.white, b.white, t);
    o.silver = lerpColorU(a.silver, b.silver, t);
    o.accent = lerpColorU(a.accent, b.accent, t);
    o.accentDim = lerpColorU(a.accentDim, b.accentDim, t);
    o.accentSoft = lerpColorU(a.accentSoft, b.accentSoft, t);
    return o;
}

void tickThemeBlend() {
    if (!g_themeBlending) return;
    const uint64_t now = sceKernelGetProcessTimeWide() / 1000ULL;
    float t = (float)(now - g_themeBlendStartMs) / kThemeBlendMs;
    if (t >= 1.f) {
        applyThemePalette(g_themeTo);
        g_themeBlending = false;
        return;
    }
    if (t < 0.f) t = 0.f;
    // Smoothstep ease-in-out
    t = t * t * (3.f - 2.f * t);
    applyThemePalette(lerpThemePalette(g_themeFrom, g_themeTo, t));
}

/** Brand art (full-color logo/splash) only for the original PSVitaAlive theme. */
bool isBrandColorTheme(::psvitaalive::ColorTheme t) {
    return t == ::psvitaalive::ColorTheme::NeonLime;
}

const char* colorThemeDisplayName(::psvitaalive::ColorTheme t) {
    switch (t) {
        case ::psvitaalive::ColorTheme::Cyan: return "Cyan";
        case ::psvitaalive::ColorTheme::Rose: return "Rose";
        case ::psvitaalive::ColorTheme::Amber: return "Amber";
        case ::psvitaalive::ColorTheme::Violet: return "Violet";
        case ::psvitaalive::ColorTheme::Mono: return "Mono";
        case ::psvitaalive::ColorTheme::Oled: return "OLED";
        case ::psvitaalive::ColorTheme::PsVita: return "PS Vita";
        case ::psvitaalive::ColorTheme::Crimson: return "Crimson";
        case ::psvitaalive::ColorTheme::Coffee: return "Coffee";
        case ::psvitaalive::ColorTheme::Gold: return "Gold";
        case ::psvitaalive::ColorTheme::Emerald: return "Emerald";
        case ::psvitaalive::ColorTheme::Coral: return "Coral";
        case ::psvitaalive::ColorTheme::Teal: return "Teal";
        case ::psvitaalive::ColorTheme::Indigo: return "Indigo";
        case ::psvitaalive::ColorTheme::Sky: return "Sky";
        case ::psvitaalive::ColorTheme::Magenta: return "Magenta";
        case ::psvitaalive::ColorTheme::Mint: return "Mint";
        case ::psvitaalive::ColorTheme::Sunset: return "Sunset";
        case ::psvitaalive::ColorTheme::Ocean: return "Ocean";
        case ::psvitaalive::ColorTheme::Lavender: return "Lavender";
        case ::psvitaalive::ColorTheme::Cherry: return "Cherry";
        case ::psvitaalive::ColorTheme::Sand: return "Sand";
        case ::psvitaalive::ColorTheme::Forest: return "Forest";
        case ::psvitaalive::ColorTheme::Ice: return "Ice";
        case ::psvitaalive::ColorTheme::Grape: return "Grape";
        case ::psvitaalive::ColorTheme::Peach: return "Peach";
        case ::psvitaalive::ColorTheme::Azure: return "Azure";
        case ::psvitaalive::ColorTheme::Steel: return "Steel";
        case ::psvitaalive::ColorTheme::Honey: return "Honey";
        case ::psvitaalive::ColorTheme::Midnight: return "Midnight";
        case ::psvitaalive::ColorTheme::Sakura: return "Sakura";
        case ::psvitaalive::ColorTheme::Matrix: return "Matrix";
        case ::psvitaalive::ColorTheme::Scarlet: return "Scarlet";
        case ::psvitaalive::ColorTheme::Orange: return "Orange";
        case ::psvitaalive::ColorTheme::White: return "White";
        case ::psvitaalive::ColorTheme::Snow: return "Snow";
        case ::psvitaalive::ColorTheme::Ivory: return "Ivory";
        case ::psvitaalive::ColorTheme::Khaki: return "Khaki";
        case ::psvitaalive::ColorTheme::Terracotta: return "Terracotta";
        case ::psvitaalive::ColorTheme::Ruby: return "Ruby";
        case ::psvitaalive::ColorTheme::Copper: return "Copper";
        case ::psvitaalive::ColorTheme::Olive: return "Olive";
        case ::psvitaalive::ColorTheme::Maroon: return "Maroon";
        case ::psvitaalive::ColorTheme::Turquoise: return "Turquoise";
        case ::psvitaalive::ColorTheme::Lemon: return "Lemon";
        case ::psvitaalive::ColorTheme::Plum: return "Plum";
        case ::psvitaalive::ColorTheme::Navy: return "Navy";
        case ::psvitaalive::ColorTheme::Rust: return "Rust";
        case ::psvitaalive::ColorTheme::Champagne: return "Champagne";
        case ::psvitaalive::ColorTheme::Graphite: return "Graphite";
        case ::psvitaalive::ColorTheme::NeonLime:
        default: return "PSVitaAlive";
    }
}

/** Accent RGB for a theme (does not mutate global palette). */
void colorThemeAccentRgb(::psvitaalive::ColorTheme t, unsigned& ar, unsigned& ag, unsigned& ab) {
    ar = 0x3B; ag = 0xFF; ab = 0x00;
    switch (t) {
        case ::psvitaalive::ColorTheme::Cyan:       ar=0x00; ag=0xE5; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Rose:       ar=0xFF; ag=0x5C; ab=0xA8; break;
        case ::psvitaalive::ColorTheme::Amber:      ar=0xFF; ag=0xB0; ab=0x20; break;
        case ::psvitaalive::ColorTheme::Violet:     ar=0xB2; ag=0x4D; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Mono:       ar=0xC8; ag=0xC8; ab=0xCC; break;
        case ::psvitaalive::ColorTheme::Oled:       ar=0x5C; ag=0xFF; ab=0x9A; break;
        case ::psvitaalive::ColorTheme::PsVita:     ar=0x00; ag=0x9A; ab=0xDE; break;
        case ::psvitaalive::ColorTheme::Crimson:    ar=0xDC; ag=0x14; ab=0x3C; break;
        case ::psvitaalive::ColorTheme::Coffee:     ar=0xA0; ag=0x72; ab=0x3C; break;
        case ::psvitaalive::ColorTheme::Gold:       ar=0xFF; ag=0xD0; ab=0x00; break;
        case ::psvitaalive::ColorTheme::Emerald:    ar=0x00; ag=0xD4; ab=0x7A; break;
        case ::psvitaalive::ColorTheme::Coral:      ar=0xFF; ag=0x7A; ab=0x66; break;
        case ::psvitaalive::ColorTheme::Teal:       ar=0x00; ag=0xC4; ab=0xB0; break;
        case ::psvitaalive::ColorTheme::Indigo:     ar=0x5A; ag=0x4C; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Sky:        ar=0x7E; ag=0xD0; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Magenta:    ar=0xFF; ag=0x00; ab=0xCC; break;
        case ::psvitaalive::ColorTheme::Mint:       ar=0x98; ag=0xFF; ab=0xCC; break;
        case ::psvitaalive::ColorTheme::Sunset:     ar=0xFF; ag=0x55; ab=0x20; break;
        case ::psvitaalive::ColorTheme::Ocean:      ar=0x00; ag=0x6A; ab=0xB8; break;
        case ::psvitaalive::ColorTheme::Lavender:   ar=0xC8; ag=0xA8; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Cherry:     ar=0xFF; ag=0x2D; ab=0x6A; break;
        case ::psvitaalive::ColorTheme::Sand:       ar=0xE0; ag=0xC2; ab=0x7A; break;
        case ::psvitaalive::ColorTheme::Forest:     ar=0x1E; ag=0x6B; ab=0x3A; break;
        case ::psvitaalive::ColorTheme::Ice:        ar=0xD0; ag=0xF0; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Grape:      ar=0x8E; ag=0x2D; ab=0xE2; break;
        case ::psvitaalive::ColorTheme::Peach:      ar=0xFF; ag=0xB3; ab=0x8A; break;
        case ::psvitaalive::ColorTheme::Azure:      ar=0x1E; ag=0x90; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Steel:      ar=0x8A; ag=0x9B; ab=0xB0; break;
        case ::psvitaalive::ColorTheme::Honey:      ar=0xFF; ag=0xB3; ab=0x00; break;
        case ::psvitaalive::ColorTheme::Midnight:   ar=0x3A; ag=0x5C; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Sakura:     ar=0xFF; ag=0x8A; ab=0xC4; break;
        case ::psvitaalive::ColorTheme::Matrix:     ar=0x00; ag=0xFF; ab=0x66; break;
        case ::psvitaalive::ColorTheme::Scarlet:    ar=0xFF; ag=0x00; ab=0x00; break;
        case ::psvitaalive::ColorTheme::Orange:     ar=0xFF; ag=0x7A; ab=0x00; break;
        case ::psvitaalive::ColorTheme::White:      ar=0xF5; ag=0xF5; ab=0xF5; break;
        case ::psvitaalive::ColorTheme::Snow:       ar=0xFF; ag=0xFF; ab=0xFF; break;
        case ::psvitaalive::ColorTheme::Ivory:      ar=0xFF; ag=0xF5; ab=0xE0; break;
        case ::psvitaalive::ColorTheme::Khaki:      ar=0xC3; ag=0xB0; ab=0x91; break;
        case ::psvitaalive::ColorTheme::Terracotta: ar=0xE2; ag=0x72; ab=0x5B; break;
        case ::psvitaalive::ColorTheme::Ruby:       ar=0x9B; ag=0x00; ab=0x2E; break;
        case ::psvitaalive::ColorTheme::Copper:     ar=0xB8; ag=0x73; ab=0x33; break;
        case ::psvitaalive::ColorTheme::Olive:      ar=0x6B; ag=0x8E; ab=0x23; break;
        case ::psvitaalive::ColorTheme::Maroon:     ar=0x6B; ag=0x1E; ab=0x2A; break;
        case ::psvitaalive::ColorTheme::Turquoise:  ar=0x40; ag=0xE0; ab=0xD0; break;
        case ::psvitaalive::ColorTheme::Lemon:      ar=0xF7; ag=0xE7; ab=0x33; break;
        case ::psvitaalive::ColorTheme::Plum:       ar=0x8E; ag=0x45; ab=0x85; break;
        case ::psvitaalive::ColorTheme::Navy:       ar=0x2A; ag=0x5C; ab=0x9E; break;
        case ::psvitaalive::ColorTheme::Rust:       ar=0xB7; ag=0x41; ab=0x0E; break;
        case ::psvitaalive::ColorTheme::Champagne:  ar=0xE8; ag=0xC8; ab=0x8A; break;
        case ::psvitaalive::ColorTheme::Graphite:   ar=0x90; ag=0x94; ab=0x98; break;
        case ::psvitaalive::ColorTheme::NeonLime:
        default: ar=0x3B; ag=0xFF; ab=0x00; break;
    }
}

void applyColorTheme(::psvitaalive::ColorTheme t, bool animate = true) {
    // Snapshot current on-screen colors as blend source (supports interrupting mid-fade).
    const ThemePalette fromPal = captureThemePalette();

    // Neutral baseline (overridden per theme for stronger identity).
    BG = RGBA8(0x0A,0x0A,0x0A,255);
    SURFACE = RGBA8(0x1A,0x1A,0x1A,255);
    SURFACE2 = RGBA8(0x12,0x12,0x14,255);
    PANEL = RGBA8(0x0E,0x0E,0x10,255);
    BORDER = RGBA8(0x2A,0x2A,0x2E,255);
    TEXT = RGBA8(0xAA,0xAA,0xAA,255);
    DIM = RGBA8(0x66,0x66,0x6A,255);
    WHITE = RGBA8(0xF0,0xF0,0xF0,255);
    SILVER = RGBA8(0xC8,0xC8,0xCC,255);

    unsigned ar=0x3B, ag=0xFF, ab=0x00;
    colorThemeAccentRgb(t, ar, ag, ab);

    switch (t) {
        case ::psvitaalive::ColorTheme::Oled:
            BG = RGBA8(0x00,0x00,0x00,255);
            SURFACE = RGBA8(0x0A,0x0A,0x0A,255);
            SURFACE2 = RGBA8(0x06,0x06,0x06,255);
            PANEL = RGBA8(0x03,0x03,0x03,255);
            BORDER = RGBA8(0x22,0x22,0x22,255);
            break;
        case ::psvitaalive::ColorTheme::Matrix:
            // Terminal phosphor: pure black + green-tinted chrome (not brand lime).
            BG = RGBA8(0x00,0x05,0x00,255);
            SURFACE = RGBA8(0x05,0x10,0x08,255);
            SURFACE2 = RGBA8(0x03,0x0C,0x06,255);
            PANEL = RGBA8(0x02,0x08,0x04,255);
            BORDER = RGBA8(0x10,0x38,0x1C,255);
            TEXT = RGBA8(0x8A,0xC8,0x9A,255);
            DIM = RGBA8(0x3A,0x6A,0x48,255);
            break;
        case ::psvitaalive::ColorTheme::PsVita:
            BG = RGBA8(0x08,0x0C,0x14,255);
            SURFACE = RGBA8(0x12,0x18,0x24,255);
            SURFACE2 = RGBA8(0x0E,0x14,0x1E,255);
            PANEL = RGBA8(0x0A,0x10,0x18,255);
            BORDER = RGBA8(0x28,0x38,0x4C,255);
            break;
        case ::psvitaalive::ColorTheme::Ocean:
        case ::psvitaalive::ColorTheme::Navy:
            BG = RGBA8(0x06,0x0A,0x14,255);
            SURFACE = RGBA8(0x0E,0x16,0x28,255);
            SURFACE2 = RGBA8(0x0A,0x12,0x20,255);
            PANEL = RGBA8(0x08,0x0E,0x1A,255);
            BORDER = RGBA8(0x24,0x34,0x50,255);
            break;
        case ::psvitaalive::ColorTheme::Azure:
        case ::psvitaalive::ColorTheme::Sky:
            BG = RGBA8(0x0A,0x10,0x16,255);
            SURFACE = RGBA8(0x14,0x1C,0x28,255);
            SURFACE2 = RGBA8(0x10,0x18,0x22,255);
            PANEL = RGBA8(0x0C,0x14,0x1C,255);
            BORDER = RGBA8(0x30,0x40,0x52,255);
            break;
        case ::psvitaalive::ColorTheme::Ice:
        case ::psvitaalive::ColorTheme::Snow:
            BG = RGBA8(0x0C,0x10,0x14,255);
            SURFACE = RGBA8(0x18,0x1E,0x24,255);
            SURFACE2 = RGBA8(0x12,0x18,0x1E,255);
            PANEL = RGBA8(0x0E,0x14,0x18,255);
            BORDER = RGBA8(0x3A,0x48,0x54,255);
            TEXT = RGBA8(0xC8,0xD4,0xE0,255);
            break;
        case ::psvitaalive::ColorTheme::White:
            BG = RGBA8(0x12,0x12,0x12,255);
            SURFACE = RGBA8(0x22,0x22,0x22,255);
            SURFACE2 = RGBA8(0x1A,0x1A,0x1A,255);
            PANEL = RGBA8(0x16,0x16,0x16,255);
            BORDER = RGBA8(0x48,0x48,0x48,255);
            TEXT = RGBA8(0xD8,0xD8,0xD8,255);
            DIM = RGBA8(0x88,0x88,0x88,255);
            break;
        case ::psvitaalive::ColorTheme::Ivory:
            // Soft cream / paper — light warm gray surfaces
            BG = RGBA8(0x12,0x10,0x0E,255);
            SURFACE = RGBA8(0x22,0x1E,0x1A,255);
            SURFACE2 = RGBA8(0x1A,0x18,0x14,255);
            PANEL = RGBA8(0x16,0x14,0x12,255);
            BORDER = RGBA8(0x4A,0x42,0x38,255);
            TEXT = RGBA8(0xE0,0xD8,0xC8,255);
            DIM = RGBA8(0x90,0x86,0x78,255);
            break;
        case ::psvitaalive::ColorTheme::Champagne:
            // Golden toast — stronger gold/amber wash (not cream)
            BG = RGBA8(0x10,0x0C,0x06,255);
            SURFACE = RGBA8(0x20,0x18,0x0C,255);
            SURFACE2 = RGBA8(0x18,0x12,0x08,255);
            PANEL = RGBA8(0x14,0x0E,0x06,255);
            BORDER = RGBA8(0x50,0x3C,0x1C,255);
            TEXT = RGBA8(0xE0,0xC8,0x90,255);
            DIM = RGBA8(0x8A,0x72,0x48,255);
            break;
        case ::psvitaalive::ColorTheme::Scarlet:
            BG = RGBA8(0x12,0x04,0x04,255);
            SURFACE = RGBA8(0x22,0x0A,0x0A,255);
            SURFACE2 = RGBA8(0x1A,0x08,0x08,255);
            PANEL = RGBA8(0x14,0x06,0x06,255);
            BORDER = RGBA8(0x50,0x18,0x18,255);
            break;
        case ::psvitaalive::ColorTheme::Crimson:
            // Classic crimson — cool red-purple base
            BG = RGBA8(0x10,0x04,0x08,255);
            SURFACE = RGBA8(0x20,0x08,0x12,255);
            SURFACE2 = RGBA8(0x18,0x06,0x0E,255);
            PANEL = RGBA8(0x12,0x05,0x0A,255);
            BORDER = RGBA8(0x4C,0x14,0x28,255);
            break;
        case ::psvitaalive::ColorTheme::Cherry:
            // Candy cherry — warmer pink-red surfaces
            BG = RGBA8(0x12,0x06,0x0C,255);
            SURFACE = RGBA8(0x24,0x0E,0x18,255);
            SURFACE2 = RGBA8(0x1C,0x0A,0x12,255);
            PANEL = RGBA8(0x16,0x08,0x10,255);
            BORDER = RGBA8(0x58,0x20,0x38,255);
            TEXT = RGBA8(0xE0,0xA0,0xB4,255);
            break;
        case ::psvitaalive::ColorTheme::Ruby:
            // Jewel ruby — very dark, slight blue-red
            BG = RGBA8(0x08,0x02,0x06,255);
            SURFACE = RGBA8(0x14,0x04,0x0C,255);
            SURFACE2 = RGBA8(0x0E,0x03,0x08,255);
            PANEL = RGBA8(0x0A,0x02,0x06,255);
            BORDER = RGBA8(0x38,0x08,0x18,255);
            break;
        case ::psvitaalive::ColorTheme::Maroon:
            // Brown-maroon — earthy, less saturated
            BG = RGBA8(0x0C,0x06,0x06,255);
            SURFACE = RGBA8(0x18,0x0C,0x0C,255);
            SURFACE2 = RGBA8(0x12,0x0A,0x0A,255);
            PANEL = RGBA8(0x0E,0x08,0x08,255);
            BORDER = RGBA8(0x3A,0x1E,0x1E,255);
            TEXT = RGBA8(0xC0,0x98,0x98,255);
            DIM = RGBA8(0x70,0x50,0x50,255);
            break;
        case ::psvitaalive::ColorTheme::Orange:
        case ::psvitaalive::ColorTheme::Sunset:
            BG = RGBA8(0x12,0x08,0x04,255);
            SURFACE = RGBA8(0x22,0x12,0x08,255);
            SURFACE2 = RGBA8(0x1A,0x0E,0x06,255);
            PANEL = RGBA8(0x14,0x0A,0x04,255);
            BORDER = RGBA8(0x50,0x2C,0x14,255);
            break;
        case ::psvitaalive::ColorTheme::Amber:
        case ::psvitaalive::ColorTheme::Honey:
        case ::psvitaalive::ColorTheme::Gold:
        case ::psvitaalive::ColorTheme::Lemon:
            BG = RGBA8(0x0E,0x0C,0x04,255);
            SURFACE = RGBA8(0x1C,0x18,0x08,255);
            SURFACE2 = RGBA8(0x14,0x12,0x06,255);
            PANEL = RGBA8(0x10,0x0E,0x04,255);
            BORDER = RGBA8(0x48,0x3C,0x14,255);
            break;
        case ::psvitaalive::ColorTheme::Coffee:
        case ::psvitaalive::ColorTheme::Copper:
        case ::psvitaalive::ColorTheme::Rust:
            BG = RGBA8(0x0E,0x0A,0x06,255);
            SURFACE = RGBA8(0x1C,0x14,0x0C,255);
            SURFACE2 = RGBA8(0x16,0x10,0x0A,255);
            PANEL = RGBA8(0x12,0x0C,0x08,255);
            BORDER = RGBA8(0x42,0x30,0x1C,255);
            TEXT = RGBA8(0xC4,0xA8,0x88,255);
            break;
        case ::psvitaalive::ColorTheme::Terracotta:
        case ::psvitaalive::ColorTheme::Sand:
        case ::psvitaalive::ColorTheme::Khaki:
            BG = RGBA8(0x10,0x0C,0x08,255);
            SURFACE = RGBA8(0x1E,0x18,0x12,255);
            SURFACE2 = RGBA8(0x18,0x14,0x0E,255);
            PANEL = RGBA8(0x14,0x10,0x0C,255);
            BORDER = RGBA8(0x46,0x38,0x28,255);
            TEXT = RGBA8(0xC8,0xB8,0xA0,255);
            DIM = RGBA8(0x80,0x70,0x58,255);
            break;
        case ::psvitaalive::ColorTheme::Peach:
        case ::psvitaalive::ColorTheme::Coral:
            BG = RGBA8(0x12,0x0A,0x0A,255);
            SURFACE = RGBA8(0x22,0x14,0x12,255);
            SURFACE2 = RGBA8(0x1A,0x10,0x0E,255);
            PANEL = RGBA8(0x14,0x0C,0x0C,255);
            BORDER = RGBA8(0x4C,0x30,0x28,255);
            break;
        case ::psvitaalive::ColorTheme::Rose:
        case ::psvitaalive::ColorTheme::Sakura:
        case ::psvitaalive::ColorTheme::Magenta:
            BG = RGBA8(0x10,0x08,0x0E,255);
            SURFACE = RGBA8(0x20,0x10,0x1A,255);
            SURFACE2 = RGBA8(0x18,0x0C,0x14,255);
            PANEL = RGBA8(0x12,0x0A,0x10,255);
            BORDER = RGBA8(0x48,0x28,0x3C,255);
            break;
        case ::psvitaalive::ColorTheme::Emerald:
        case ::psvitaalive::ColorTheme::Mint:
            BG = RGBA8(0x06,0x0E,0x0A,255);
            SURFACE = RGBA8(0x0C,0x1A,0x14,255);
            SURFACE2 = RGBA8(0x0A,0x14,0x10,255);
            PANEL = RGBA8(0x08,0x10,0x0C,255);
            BORDER = RGBA8(0x24,0x40,0x32,255);
            break;
        case ::psvitaalive::ColorTheme::Forest:
        case ::psvitaalive::ColorTheme::Olive:
            BG = RGBA8(0x06,0x0A,0x06,255);
            SURFACE = RGBA8(0x0E,0x16,0x0E,255);
            SURFACE2 = RGBA8(0x0A,0x12,0x0A,255);
            PANEL = RGBA8(0x08,0x0E,0x08,255);
            BORDER = RGBA8(0x2A,0x3A,0x22,255);
            break;
        case ::psvitaalive::ColorTheme::Teal:
        case ::psvitaalive::ColorTheme::Turquoise:
            BG = RGBA8(0x04,0x0C,0x0C,255);
            SURFACE = RGBA8(0x0C,0x1A,0x1A,255);
            SURFACE2 = RGBA8(0x08,0x14,0x14,255);
            PANEL = RGBA8(0x06,0x10,0x10,255);
            BORDER = RGBA8(0x24,0x40,0x40,255);
            break;
        case ::psvitaalive::ColorTheme::Violet:
        case ::psvitaalive::ColorTheme::Grape:
        case ::psvitaalive::ColorTheme::Plum:
            BG = RGBA8(0x0C,0x08,0x12,255);
            SURFACE = RGBA8(0x18,0x10,0x22,255);
            SURFACE2 = RGBA8(0x12,0x0C,0x1A,255);
            PANEL = RGBA8(0x0E,0x0A,0x14,255);
            BORDER = RGBA8(0x3A,0x28,0x4C,255);
            break;
        case ::psvitaalive::ColorTheme::Indigo:
        case ::psvitaalive::ColorTheme::Midnight:
            BG = RGBA8(0x08,0x08,0x14,255);
            SURFACE = RGBA8(0x12,0x12,0x24,255);
            SURFACE2 = RGBA8(0x0E,0x0E,0x1C,255);
            PANEL = RGBA8(0x0A,0x0A,0x16,255);
            BORDER = RGBA8(0x2C,0x2C,0x4C,255);
            break;
        case ::psvitaalive::ColorTheme::Lavender:
            BG = RGBA8(0x0E,0x0C,0x14,255);
            SURFACE = RGBA8(0x1A,0x16,0x24,255);
            SURFACE2 = RGBA8(0x14,0x12,0x1C,255);
            PANEL = RGBA8(0x10,0x0E,0x16,255);
            BORDER = RGBA8(0x3C,0x34,0x50,255);
            break;
        case ::psvitaalive::ColorTheme::Steel:
        case ::psvitaalive::ColorTheme::Graphite:
        case ::psvitaalive::ColorTheme::Mono:
            BG = RGBA8(0x0C,0x0C,0x0E,255);
            SURFACE = RGBA8(0x1A,0x1A,0x1E,255);
            SURFACE2 = RGBA8(0x14,0x14,0x16,255);
            PANEL = RGBA8(0x10,0x10,0x12,255);
            BORDER = RGBA8(0x3A,0x3A,0x40,255);
            break;
        case ::psvitaalive::ColorTheme::Cyan:
            BG = RGBA8(0x06,0x0C,0x10,255);
            SURFACE = RGBA8(0x0C,0x18,0x1E,255);
            SURFACE2 = RGBA8(0x0A,0x14,0x18,255);
            PANEL = RGBA8(0x08,0x10,0x14,255);
            BORDER = RGBA8(0x28,0x40,0x48,255);
            break;
        case ::psvitaalive::ColorTheme::NeonLime:
            // Brand PSVitaAlive — neutral near-black (not green-tinted like Matrix)
            BG = RGBA8(0x0A,0x0A,0x0A,255);
            SURFACE = RGBA8(0x1A,0x1A,0x1A,255);
            SURFACE2 = RGBA8(0x12,0x12,0x14,255);
            PANEL = RGBA8(0x0E,0x0E,0x10,255);
            BORDER = RGBA8(0x2A,0x2A,0x2E,255);
            TEXT = RGBA8(0xAA,0xAA,0xAA,255);
            DIM = RGBA8(0x66,0x66,0x6A,255);
            break;
        default:
            break;
    }

    ACCENT = RGBA8(ar, ag, ab, 255);
    ACCENT_DIM = RGBA8(ar, ag, ab, 90);
    ACCENT_SOFT = RGBA8(ar, ag, ab, 40);

    const ThemePalette toPal = captureThemePalette();
    if (!animate) {
        g_themeBlending = false;
        applyThemePalette(toPal);
        return;
    }
    // Cross-fade: restore "from", then tickThemeBlend interpolates each frame.
    g_themeFrom = fromPal;
    g_themeTo = toPal;
    g_themeBlendStartMs = sceKernelGetProcessTimeWide() / 1000ULL;
    g_themeBlending = true;
    applyThemePalette(fromPal);
}

/** Thin neon frame used across cards, panels, and modals (uses current ACCENT). */
void drawNeonFrame(int x, int y, int w, int h, unsigned alphaOuter = 70, unsigned alphaInner = 180) {
    const unsigned outer = withAlpha(ACCENT, alphaOuter);
    const unsigned inner = withAlpha(ACCENT, alphaInner);
    vita2d_draw_rectangle(x - 1, y - 1, w + 2, 1, outer);
    vita2d_draw_rectangle(x - 1, y + h, w + 2, 1, outer);
    vita2d_draw_rectangle(x - 1, y - 1, 1, h + 2, outer);
    vita2d_draw_rectangle(x + w, y - 1, 1, h + 2, outer);
    vita2d_draw_rectangle(x, y, w, 1, inner);
    vita2d_draw_rectangle(x, y + h - 1, w, 1, inner);
    vita2d_draw_rectangle(x, y, 1, h, inner);
    vita2d_draw_rectangle(x + w - 1, y, 1, h, inner);
}


namespace {
// One fixed geometry shared by drawing and touch. Vita native viewport = 960x544.
// Left: QR + manual URL. Right: contextual help and independent scroll.
constexpr int WEB_QR_MODAL_X = 24;
constexpr int WEB_QR_MODAL_Y = 6;
constexpr int WEB_QR_MODAL_W = 912;
constexpr int WEB_QR_MODAL_H = 532;
constexpr int WEB_QR_LEFT_X = 44;
constexpr int WEB_QR_LEFT_W = 388;
constexpr int WEB_QR_HELP_X = 483;
constexpr int WEB_QR_HELP_W = 414;
constexpr int WEB_QR_HELP_TOP = 100;
constexpr int WEB_QR_HELP_BOTTOM = 473;
constexpr int WEB_QR_HELP_VIEW_H = WEB_QR_HELP_BOTTOM - WEB_QR_HELP_TOP;
constexpr int WEB_QR_BTN_X = 356;
constexpr int WEB_QR_BTN_Y = 494;
constexpr int WEB_QR_BTN_W = 248;
constexpr int WEB_QR_BTN_H = 35;
// Three clearly readable URL lines fit below the QR; long URLs scroll horizontally
// via LEFT/RIGHT as before, one wrapped line at a time.
constexpr int WEB_QR_URL_VISIBLE_LINES = 3;
constexpr float WEB_QR_URL_FONT_SCALE = 0.92f;
constexpr int WEB_QR_URL_TEXT_X = WEB_QR_LEFT_X + 12;
constexpr int WEB_QR_URL_TEXT_W = WEB_QR_LEFT_W - 24;
constexpr int WEB_QR_URL_FIRST_Y = 423;
constexpr int WEB_QR_URL_LINE_H = 25;
}

constexpr int FULL_CARD_H=136,SPLIT_CARD_H=DetailExpandedLayout::compactRow,
    DETAIL_HEADER_H=DetailExpandedLayout::header,DETAIL_SECTION_H=DetailExpandedLayout::section,
    DETAIL_SECTION_GAP=DetailExpandedLayout::gap,TRANSITION_MS=340,LINK_ROW_H=56,LINK_GAP=6;
constexpr int DETAIL_PANEL_W=DetailExpandedLayout::detailWidth,CATALOG_PANEL_W=DetailExpandedLayout::catalogWidth;
constexpr float DETAIL_BODY_SCALE=.92f;
inline int detailLineHeight(){return DetailExpandedLayout::bodyLine*std::max(100,getUiFontScalePercent())/100;}
inline int detailMetaHeight(){return DetailExpandedLayout::meta*std::max(100,getUiFontScalePercent())/100;}
constexpr size_t MAX_APP_TEXTURES=18,MAX_SCREENSHOT_TEXTURES=6;
constexpr int CATALOG_SWITCH_COOLDOWN_FRAMES=50; // ~0.83s at 60fps
constexpr uint64_t CATALOG_SWITCH_MIN_MS=900; // hard debounce against L/R spam
constexpr size_t MAX_DEFERRED_FREES_PER_FRAME=8;constexpr uint64_t DIRECTION_REPEAT_DELAY_US=320000,DIRECTION_REPEAT_INTERVAL_US=420000;
constexpr uint64_t IMAGE_NAV_RELEASE_GRACE_US=150000; // keep image work paused briefly after vertical navigation
const char* extOf(const std::string&p){const size_t d=p.find_last_of('.');return d==std::string::npos?"":p.c_str()+d;}std::string formatBytes(uint64_t b){char o[64];double v=(double)b;if(b>=1024ULL*1024ULL*1024ULL)sceClibSnprintf(o,sizeof(o),"%.2f GB",v/(1024.0*1024.0*1024.0));else if(b>=1024ULL*1024ULL)sceClibSnprintf(o,sizeof(o),"%.2f MB",v/(1024.0*1024.0));else if(b>=1024ULL)sceClibSnprintf(o,sizeof(o),"%.2f KB",v/1024.0);else sceClibSnprintf(o,sizeof(o),"%llu B",(unsigned long long)b);return o;}std::string lowerAscii(std::string s){for(char&c:s)c=(char)std::tolower((unsigned char)c);return s;}std::string ellipsize(const std::string&s,size_t n){if(s.size()<=n)return s;if(n<=3)return s.substr(0,n);return s.substr(0,n-3)+"...";}

/** Soft horizontal marquee for long titles when focused (list card + detail header).
 *  parentClip* = outer panel/card scissor; animated path intersects name strip with it
 *  so glyphs never paint outside the catalog panel while scrolling. */
void drawMarqueeText(const ::psvitaalive::ui::UiFont* font, int x, int y, int maxW, unsigned color, float scale,
                     const std::string& text, bool animate,
                     int parentClipL = 0, int parentClipT = 0,
                     int parentClipR = SCREEN_W, int parentClipB = SCREEN_H) {
    if (!font || text.empty() || maxW <= 8) return;
    const int tw = ::psvitaalive::ui::uiTextWidth(font, scale, text.c_str());
    // IMPORTANT: do not disable global clipping on the static path — parent panels
    // (catalog grid / detail body) rely on their scissor staying active.
    if (tw <= maxW) {
        ::psvitaalive::ui::uiDrawText(font, x, y, color, scale, text.c_str());
        return;
    }
    if (!animate) {
        // Static: pixel-accurate ellipsis so long names never spill past maxW.
        std::string s = text;
        const char* dots = "...";
        const int dotsW = ::psvitaalive::ui::uiTextWidth(font, scale, dots);
        // Truncate at a complete UTF-8 glyph; never feed a partial glyph to PGF/FT.
        while (!s.empty() && ::psvitaalive::ui::uiTextWidth(font, scale, s.c_str()) + dotsW > maxW) {
            size_t cut=s.size()-1;
            while(cut>0&&(static_cast<unsigned char>(s[cut])&0xC0)==0x80)--cut;
            s.resize(cut);
        }
        if(dotsW>maxW)return;
        while (!s.empty() && (unsigned char)s.back() < 0x80 && (s.back() == ' ' || s.back() == '.'))
            s.pop_back();
        s += dots;
        ::psvitaalive::ui::uiDrawText(font, x, y, color, scale, s.c_str());
        return;
    }
    // Animated marquee: scissor = name strip ∩ parent panel (never leave panel).
    const int gap = 48;
    const int cycle = tw + gap;
    const uint64_t ms = sceKernelGetProcessTimeWide() / 1000ULL;
    const uint64_t period = static_cast<uint64_t>(cycle) * 28ULL + 1200ULL;
    const uint64_t t = ms % period;
    int offset = 0;
    if (t > 1200ULL) offset = static_cast<int>((t - 1200ULL) / 28ULL);
    if (offset > cycle) offset = cycle;
    int x0 = x;
    int y0 = y - std::max(20,static_cast<int>(13.f*scale*getUiFontScalePercent()/100.f)+12);
    int x1 = x + maxW;
    int y1 = y + 6;
    if (x0 < parentClipL) x0 = parentClipL;
    if (y0 < parentClipT) y0 = parentClipT;
    if (x1 > parentClipR) x1 = parentClipR;
    if (y1 > parentClipB) y1 = parentClipB;
    if (x1 <= x0 || y1 <= y0) {
        // Fully outside parent panel — restore parent scissor and skip draw.
        vita2d_enable_clipping();
        vita2d_set_clip_rectangle(parentClipL, parentClipT, parentClipR, parentClipB);
        return;
    }
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x0, y0, x1, y1);
    ::psvitaalive::ui::uiDrawText(font, x - offset, y, color, scale, text.c_str());
    ::psvitaalive::ui::uiDrawText(font, x - offset + cycle, y, color, scale, text.c_str());
    // Restore parent panel/card scissor (never full-screen).
    vita2d_set_clip_rectangle(parentClipL, parentClipT, parentClipR, parentClipB);
}

/** Word-wrap text to max pixel width (vita2d_pgf). Long tokens are hard-split. */
std::vector<std::string> wrapTextToWidth(const ::psvitaalive::ui::UiFont* font, float scale, const std::string& text, int maxW) {
    std::vector<std::string> out;
    if (!font || maxW < 8) {
        out.push_back(text);
        return out;
    }
    if (text.empty()) {
        out.push_back("");
        return out;
    }
    auto widthOf = [&](const std::string& s) -> int {
        return ::psvitaalive::ui::uiTextWidth(font, scale, s.c_str());
    };
    // Split into words keeping spaces attached to following word for simple rebuild
    size_t i = 0;
    std::string line;
    while (i < text.size()) {
        // Skip leading spaces on a new line only when line empty? keep single spaces between words
        size_t start = i;
        if (text[i] == ' ' || text[i] == '\t') {
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
            if (line.empty()) continue; // trim leading
            // treat as space before next word
            start = i;
        }
        while (i < text.size() && text[i] != ' ' && text[i] != '\t') ++i;
        std::string word = text.substr(start, i - start);
        if (word.empty()) continue;

        std::string candidate = line.empty() ? word : (line + " " + word);
        if (widthOf(candidate) <= maxW) {
            line = std::move(candidate);
            continue;
        }
        // word alone may exceed maxW
        if (line.empty()) {
            // hard-split word
            std::string chunk;
            for (char c : word) {
                std::string tryChunk = chunk + c;
                if (!chunk.empty() && widthOf(tryChunk) > maxW) {
                    out.push_back(chunk);
                    chunk = std::string(1, c);
                } else {
                    chunk = std::move(tryChunk);
                }
            }
            if (!chunk.empty()) line = chunk;
        } else {
            out.push_back(line);
            // place word on new line (hard-split if needed)
            if (widthOf(word) <= maxW) {
                line = word;
            } else {
                std::string chunk;
                for (char c : word) {
                    std::string tryChunk = chunk + c;
                    if (!chunk.empty() && widthOf(tryChunk) > maxW) {
                        out.push_back(chunk);
                        chunk = std::string(1, c);
                    } else {
                        chunk = std::move(tryChunk);
                    }
                }
                line = chunk;
            }
        }
    }
    if (!line.empty() || out.empty()) out.push_back(line);
    return out;
}
bool actionableLink(const CatalogLink&l){
    // Types shown as install/download buttons in detail view.
    std::string t=normalizeLinkType(l.type);
    if(t=="download"||t=="downloads"||t=="mirror")return true;
    if(t=="data files"||t=="data file"||t=="datafiles"||t=="data")return true;
    if(t=="game files"||t=="game file"||t=="gamefiles")return true;
    if(t=="mod"||t=="mods")return true;
    if(t=="dlc")return true;
    if(t=="update"||t=="updates")return true;
    if(t=="pkg"||t=="pkgs")return true;
    if(t=="plugin"||t=="plugins")return true;
    // Fallback: actionable by file extension in URL.
    std::string u=lowerAscii(l.url);
    return u.find(".vpk")!=std::string::npos||u.find(".pkg")!=std::string::npos||u.find(".zip")!=std::string::npos||u.find(".pbp")!=std::string::npos||u.find(".iso")!=std::string::npos||u.find(".cso")!=std::string::npos||u.find(".suprx")!=std::string::npos||u.find(".skprx")!=std::string::npos;
}
bool isDownloadLink(const CatalogLink&l){
    // Which links appear in the detail download button list.
    std::string t=normalizeLinkType(l.type);
    if(t=="download"||t=="downloads"||t=="mirror")return true;
    if(t=="data files"||t=="data file"||t=="datafiles"||t=="data")return true;
    if(t=="game files"||t=="game file"||t=="gamefiles")return true;
    if(t=="mod"||t=="mods")return true;
    if(t=="dlc")return true;
    if(t=="update"||t=="updates")return true;
    if(t=="pkg"||t=="pkgs")return true;
    if(t=="plugin"||t=="plugins")return true;
    return false;
}

/** Section order for detail link list (△ navigation follows this order). */
enum class LinkSection : int {
    Downloads = 0,
    DataFiles,
    GameFiles,
    Mods,
    Dlc,
    Updates,
    Pkg,
    Plugins,
    Other,
    Count
};

LinkSection classifyLinkSection(const CatalogLink& l) {
    const std::string t = normalizeLinkType(l.type);
    if (t == "download" || t == "downloads" || t == "mirror") {
        // Name can reclassify a Download link into Game/Data Files sections.
        if (linkNameSuggestsGameFiles(l)) return LinkSection::GameFiles;
        if (linkNameSuggestsDataFiles(l)) return LinkSection::DataFiles;
        return LinkSection::Downloads;
    }
    if (t == "data files" || t == "data file" || t == "datafiles" || t == "data") return LinkSection::DataFiles;
    if (t == "game files" || t == "game file" || t == "gamefiles") return LinkSection::GameFiles;
    if (t == "mod" || t == "mods") return LinkSection::Mods;
    if (t == "dlc") return LinkSection::Dlc;
    if (t == "update" || t == "updates") return LinkSection::Updates;
    if (t == "pkg" || t == "pkgs") return LinkSection::Pkg;
    if (t == "plugin" || t == "plugins") return LinkSection::Plugins;
    return LinkSection::Other;
}

const char* linkSectionTitle(LinkSection s) {
    using TID = ::psvitaalive::TextId;
    switch (s) {
        case LinkSection::Downloads: return ::psvitaalive::L(TID::SectionDownloads);
        case LinkSection::DataFiles: return ::psvitaalive::L(TID::SectionDataFiles);
        case LinkSection::GameFiles: return ::psvitaalive::L(TID::SectionGameFiles);
        case LinkSection::Mods: return ::psvitaalive::L(TID::SectionMods);
        case LinkSection::Dlc: return ::psvitaalive::L(TID::SectionDlc);
        case LinkSection::Updates: return ::psvitaalive::L(TID::SectionUpdatesLinks);
        case LinkSection::Pkg: return ::psvitaalive::L(TID::SectionPkg);
        case LinkSection::Plugins: return ::psvitaalive::L(TID::SectionPlugins);
        default: return ::psvitaalive::L(TID::SectionOther);
    }
}

const char* linkSectionMetaLabel(LinkSection s) {
    using TID = ::psvitaalive::TextId;
    switch (s) {
        case LinkSection::Downloads: return ::psvitaalive::L(TID::MetaDownload);
        case LinkSection::DataFiles: return ::psvitaalive::L(TID::MetaDataFiles);
        case LinkSection::GameFiles: return ::psvitaalive::L(TID::MetaGameFiles);
        case LinkSection::Mods: return ::psvitaalive::L(TID::MetaMod);
        case LinkSection::Dlc: return ::psvitaalive::L(TID::MetaDlc);
        case LinkSection::Updates: return ::psvitaalive::L(TID::MetaUpdate);
        case LinkSection::Pkg: return ::psvitaalive::L(TID::MetaPkg);
        case LinkSection::Plugins: return ::psvitaalive::L(TID::MetaPlugin);
        default: return ::psvitaalive::L(TID::MetaDownload);
    }
}

/** Downloadable links grouped by section (stable focus order for △). */
std::vector<int> downloadLinkIndices(const CatalogItem& it) {
    std::vector<int> buckets[static_cast<int>(LinkSection::Count)];
    for (size_t i = 0; i < it.linkDetails.size(); ++i) {
        if (!isDownloadLink(it.linkDetails[i])) continue;
        const int b = static_cast<int>(classifyLinkSection(it.linkDetails[i]));
        buckets[b].push_back(static_cast<int>(i));
    }
    std::vector<int> out;
    for (int s = 0; s < static_cast<int>(LinkSection::Count); ++s) {
        for (int idx : buckets[s]) out.push_back(idx);
    }
    return out;
}

/** One row in the visual list: section header or a focusable link. */
struct LinkLayoutRow {
    bool isSection = false;
    LinkSection section = LinkSection::Other;
    int focusIndex = -1;   // 0..n-1 for links; -1 for headers
    int detailIndex = -1;  // index into CatalogItem::linkDetails
    int y = 0;
    int h = 0;
};

static const int LINK_SECTION_H = 34;
static const int WEB_QR_BLOCK_H = LINK_SECTION_H + 4 + LINK_ROW_H + 8;

std::vector<LinkLayoutRow> buildLinkLayout(const CatalogItem& it) {
    std::vector<int> buckets[static_cast<int>(LinkSection::Count)];
    for (size_t i = 0; i < it.linkDetails.size(); ++i) {
        if (!isDownloadLink(it.linkDetails[i])) continue;
        buckets[static_cast<int>(classifyLinkSection(it.linkDetails[i]))].push_back(static_cast<int>(i));
    }
    std::vector<LinkLayoutRow> rows;
    int focus = 0;
    int y = 10;
    for (int s = 0; s < static_cast<int>(LinkSection::Count); ++s) {
        if (buckets[s].empty()) continue;
        LinkLayoutRow header;
        header.isSection = true;
        header.section = static_cast<LinkSection>(s);
        header.y = y;
        header.h = LINK_SECTION_H;
        rows.push_back(header);
        y += LINK_SECTION_H + 4;
        for (int di : buckets[s]) {
            LinkLayoutRow row;
            row.isSection = false;
            row.section = static_cast<LinkSection>(s);
            row.focusIndex = focus++;
            row.detailIndex = di;
            row.y = y;
            row.h = LINK_ROW_H;
            rows.push_back(row);
            y += LINK_ROW_H + LINK_GAP;
        }
    }
    return rows;
}

int linkLayoutTotalHeight(const std::vector<LinkLayoutRow>& rows) {
    if (rows.empty()) return 0;
    const LinkLayoutRow& last = rows.back();
    return last.y + last.h + 8;
}

int yOfLinkFocus(const std::vector<LinkLayoutRow>& rows, int focusIndex) {
    for (const auto& row : rows) {
        if (!row.isSection && row.focusIndex == focusIndex) return row.y;
    }
    return 10;
}


bool itemHasDataOrGameFiles(const CatalogItem& it) {
    return itemHasLinkType(it, "data files") || itemHasLinkType(it, "game files")
        || itemHasLinkType(it, "data file") || itemHasLinkType(it, "game file");
}

bool itemHasDlc(const CatalogItem& it) {
    return itemHasLinkType(it, "dlc");
}


/** Only Games and Ports may request Data/Game Files. */
bool categoryWantsDataFiles(const std::string& category) {
    const std::string c = lowerAscii(category);
    return c == "games" || c == "ports";
}


bool isDownloadTypeLink(const CatalogLink& l) {
    const std::string t = normalizeLinkType(l.type);
    if (!(t == "download" || t == "downloads")) return false;
    // Named Game/Data Files downloads belong to those categories, not VPK downloads.
    if (linkNameSuggestsGameFiles(l) || linkNameSuggestsDataFiles(l)) return false;
    return true;
}

bool isGameFilesTypeLink(const CatalogLink& l) {
    const std::string t = normalizeLinkType(l.type);
    if (t == "game files" || t == "game file" || t == "gamefiles") return true;
    if (isDownloadLikeType(t) && linkNameSuggestsGameFiles(l)) return true;
    return false;
}

bool isDataFilesTypeLink(const CatalogLink& l) {
    const std::string t = normalizeLinkType(l.type);
    if (t == "data files" || t == "data file" || t == "datafiles" || t == "data") return true;
    if (isDownloadLikeType(t) && linkNameSuggestsDataFiles(l)) return true;
    return false;
}


bool isPluginTypeLink(const CatalogLink& l) {
    const std::string t = normalizeLinkType(l.type);
    return t == "plugin" || t == "plugins";
}

bool isDlcTypeLink(const CatalogLink& l) {
    const std::string t = normalizeLinkType(l.type);
    return t == "dlc";
}

/** Resolved on-disk path for a Plugin link (line path preferred, else extract_path + basename). */
std::string pluginInstallFilePath(const CatalogLink& l) {
    auto trim = [](std::string s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
        return s;
    };
    const std::string line = trim(l.line);
    if (line.find(':') != std::string::npos) return line;

    std::string dir = trim(l.extractPath);
    if (dir.empty()) dir = "ur0:tai/";
    if (!dir.empty() && dir.back() != '/' && dir.back() != ':') dir.push_back('/');

    std::string name;
    if (!line.empty()) {
        const size_t slash = line.find_last_of("/\\");
        name = (slash == std::string::npos) ? line : line.substr(slash + 1);
    }
    if (name.empty() && !l.url.empty()) {
        std::string u = l.url;
        const size_t q = u.find('?');
        if (q != std::string::npos) u.resize(q);
        const size_t slash = u.find_last_of('/');
        name = (slash == std::string::npos) ? u : u.substr(slash + 1);
    }
    if (name.empty()) return {};
    return dir + name;
}

bool isPluginAlreadyInstalled(const CatalogLink& l) {
    if (!isPluginTypeLink(l)) return false;
    const std::string path = pluginInstallFilePath(l);
    if (path.empty()) return false;
    SceIoStat st{};
    if (sceIoGetstat(path.c_str(), &st) < 0 || st.st_size <= 0) return false;
    // A file left behind by AutoPlugin is not an enabled taiHEN plugin.
    // "none" (or an omitted section) deliberately installs file-only plugins.
    std::string section = l.section;
    const size_t first = section.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return true;
    section = section.substr(first, section.find_last_not_of(" \t\r\n") - first + 1);
    for (char& ch : section)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (section == "none") return true;
    if (l.line.empty()) return false;
    return ::psvitaalive::TaiConfigEditor::configContainsLine(l.line);
}

bool itemHasPluginLinks(const CatalogItem& it) {
    for (const auto& l : it.linkDetails) {
        if (isPluginTypeLink(l) && !l.url.empty()) return true;
    }
    return false;
}

bool essentialFilePresent(const std::vector<std::string>& paths) {
    SceIoStat st{};
    for (const auto& path : paths) {
        if (path.empty()) continue;
        if (sceIoGetstat(path.c_str(), &st) >= 0 && st.st_size > 0) return true;
    }
    return false;
}

// Known kubridge.skprx builds (file size fingerprint — skprx has no public version API):
// - TheOfficialFloW v0.1 (outdated): 5075 bytes  (was on archive.org /plugins-ps-vita)
// - bythos14 v0.3.1 Hotfix (recommended): 11630 bytes
constexpr long long kKubridgeOutdatedTheFlowSize = 5075LL;
constexpr long long kKubridgeBythos031HotfixSize = 11630LL;

/** True when an on-disk kubridge is the recommended bythos14 build (or a larger modern fork). */
bool isKubridgeFileCurrent(const std::vector<std::string>& paths) {
    SceIoStat st{};
    for (const auto& path : paths) {
        if (path.empty()) continue;
        if (sceIoGetstat(path.c_str(), &st) < 0 || st.st_size <= 0) continue;
        const long long sz = static_cast<long long>(st.st_size);
        if (sz == kKubridgeBythos031HotfixSize) {
            diagnostics::log(std::string("[UI] kubridge OK (bythos14 v0.3.1 Hotfix) path=") + path +
                             " size=" + std::to_string(sz));
            return true;
        }
        if (sz == kKubridgeOutdatedTheFlowSize) {
            diagnostics::log(std::string("[UI] kubridge OUTDATED (TheFlow v0.1) path=") + path +
                             " size=" + std::to_string(sz) + " — will offer reinstall");
            return false;
        }
        // Larger than TheFlow baseline: accept as a modern fork/build.
        if (sz > kKubridgeOutdatedTheFlowSize + 1024LL) {
            diagnostics::log(std::string("[UI] kubridge OK (unknown modern build) path=") + path +
                             " size=" + std::to_string(sz));
            return true;
        }
        diagnostics::log(std::string("[UI] kubridge unexpected size path=") + path +
                         " size=" + std::to_string(sz) + " — treat as missing");
        return false;
    }
    return false;
}

bool pathsLookLikeKubridge(const std::string& line, const std::vector<std::string>& paths) {
    auto hasKub = [](const std::string& s) {
        std::string low = s;
        for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return low.find("kubridge") != std::string::npos;
    };
    if (hasKub(line)) return true;
    for (const auto& pth : paths) if (hasKub(pth)) return true;
    return false;
}

/** File on disk, and for taiHEN plugins also the config.txt line must exist. */
bool essentialPluginFullyInstalled(const std::string& section,
                                   const std::string& line,
                                   const std::vector<std::string>& paths) {
    // kubridge: presence alone is not enough — reject known outdated TheFlow v0.1.
    if (pathsLookLikeKubridge(line, paths)) {
        if (!isKubridgeFileCurrent(paths)) return false;
    } else {
        if (!essentialFilePresent(paths)) return false;
    }
    // libshacccg and anything with section=none: file presence only
    std::string sec = section;
    for (char& c : sec) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (sec.empty() || sec == "none") return true;
    if (line.empty()) return true;
    return ::psvitaalive::TaiConfigEditor::configContainsLine(line);
}


/** Extra height for Install All button block at top of links. */
static const int INSTALL_ALL_BLOCK_H = 72;

uint64_t parseUiSizeBytes(const std::string& raw) {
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
    if (u.empty() || u == "b" || u == "byte" || u == "bytes") mul = 1;
    else if (u == "k" || u == "kb" || u == "kib") mul = 1024ULL;
    else if (u == "m" || u == "mb" || u == "mib") mul = 1024ULL * 1024ULL;
    else if (u == "g" || u == "gb" || u == "gib") mul = 1024ULL * 1024ULL * 1024ULL;
    else return 0;
    if (v <= 0.0) return 0;
    return static_cast<uint64_t>(v * static_cast<double>(mul) + 0.5);
}

std::string formatLinkSizeLabel(const CatalogLink&l,const CatalogItem&it){if(!l.size.empty())return l.size;if(!it.size.empty())return it.size;return {};}
}
bool isInsufficientSpaceError(const std::string& msg) {
    // Match InstallController pre-flight and any similar free-space failures.
    // Language-agnostic: English + Spanish (es.lang pure or bilingual) + common variants.
    // InstallController always setStage("Space") for this path; call sites also check stage.
    std::string m = msg;
    for (char& c : m) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return m.find("not enough free space") != std::string::npos
        || m.find("insufficient space") != std::string::npos
        || m.find("no space left") != std::string::npos
        || m.find("disk full") != std::string::npos
        // Spanish (es.lang): "No hay espacio libre en ux0. Se necesitan ~X libres..."
        || m.find("no hay espacio") != std::string::npos
        || m.find("espacio libre en ux0") != std::string::npos
        || m.find("libera unos") != std::string::npos
        // Portuguese (if translated later)
        || m.find("espaco insuficiente") != std::string::npos
        || m.find("espaço livre") != std::string::npos
        || m.find("espaco livre") != std::string::npos;
}

/** Errors the user can fix without a Discord report (space, offline, incomplete DL). */
bool isNonReportableInstallError(const std::string& msg) {
    if (isInsufficientSpaceError(msg)) return true;
    std::string m = msg;
    for (char& c : m) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return m.find("no internet connection") != std::string::npos
        // Spanish: "Sin conexión a internet..." (ASCII fold leaves ó; "sin conex" still matches)
        || m.find("sin conex") != std::string::npos
        || m.find("sin internet") != std::string::npos
        || m.find("download incomplete") != std::string::npos
        || m.find("connection lost before finish") != std::string::npos
        || m.find("network error") != std::string::npos
        || m.find("could not resolve host") != std::string::npos
        || m.find("connection timed out") != std::string::npos
        || m.find("failed to connect") != std::string::npos;
}

std::string formatEta(uint64_t seconds){if(seconds==0)return "--";uint64_t h=seconds/3600,m=(seconds%3600)/60,sec=seconds%60;char o[64];if(h)sceClibSnprintf(o,sizeof(o),"%llu:%02llu:%02llu",(unsigned long long)h,(unsigned long long)m,(unsigned long long)sec);else sceClibSnprintf(o,sizeof(o),"%02llu:%02llu",(unsigned long long)m,(unsigned long long)sec);return o;}
std::string FullCatalogScreen::deletionTimingText(bool measurable,uint64_t done,uint64_t total) {
    const uint64_t now=sceKernelGetProcessTimeWide();
    const uint64_t end=deletionFinishedUs_?deletionFinishedUs_:now;
    const uint64_t elapsed=end>=deletionStartedUs_?(end-deletionStartedUs_)/1000000ULL:0;
    const uint64_t eta=deletionEta_.update(now,measurable,done,total);
    return std::string(::psvitaalive::L("LABEL_ELAPSED"))+": "+(elapsed?formatEta(elapsed):"00:00")+
        "  |  "+::psvitaalive::L(::psvitaalive::TextId::LabelEta)+": "+(eta?"~"+formatEta(eta):"--");
}
FullCatalogScreen::FullCatalogScreen()=default;FullCatalogScreen::~FullCatalogScreen(){shutdown();}



void FullCatalogScreen::closeNewsModal(bool markSeen) {
    if (markSeen && !newsId_.empty()) {
        ::psvitaalive::NewsManager::saveSeenId(newsId_);
    }
    newsVisible_ = false;
    newsMarkSeenOnClose_ = false;
}



/** Keep theme picker focus row inside the visible window (like clampCatalogScroll). */
// One geometry for both rendering and touch; coordinates are in Vita pixels.
struct ThemePickerLayout {
    static constexpr int w=920,h=508,cols=3,btnW=250,btnH=52,gapX=14,gapY=12;
    static constexpr int gridW=cols*btnW+(cols-1)*gapX,rowH=btnH+gapY;
    static constexpr int top=118,bottom=h-108,visibleRows=(bottom-top)/rowH;
    static constexpr int saveW=260,saveH=44,saveY=h-96;
};
static void clampThemePickerScroll(int focus, int& scrollRow, int themeCount, int cols, int visibleRows) {
    if (themeCount <= 0) { scrollRow = 0; return; }
    const int rows = (themeCount + cols - 1) / cols;
    const int maxScroll = std::max(0, rows - visibleRows);
    if (focus >= 0 && focus < themeCount) {
        const int fr = focus / cols;
        if (fr < scrollRow) scrollRow = fr;
        if (fr >= scrollRow + visibleRows) scrollRow = fr - visibleRows + 1;
    }
    if (scrollRow < 0) scrollRow = 0;
    if (scrollRow > maxScroll) scrollRow = maxScroll;
}

void FullCatalogScreen::openThemePicker() {
    themeSetupVisible_ = true;
    const int n = static_cast<int>(::psvitaalive::ColorTheme::Count);
    themeSetupFocus_ = static_cast<int>(settingsEdit_.colorTheme);
    if (themeSetupFocus_ < 0 || themeSetupFocus_ >= n) themeSetupFocus_ = 0;
    themeSetupScrollRow_ = 0;
    visualThemeSetupScroll_ = 0.f;
    themeSetupAppliedFocus_ = themeSetupFocus_; // current theme already active
    // Keep focused row roughly in view
    const int cols = ThemePickerLayout::cols;
    themeSetupScrollRow_ = std::max(0, themeSetupFocus_ / cols - 1);
    clampThemePickerScroll(themeSetupFocus_,themeSetupScrollRow_,n,cols,ThemePickerLayout::visibleRows);
    visualThemeSetupScroll_ = static_cast<float>(themeSetupScrollRow_);
    applyColorTheme(settingsEdit_.colorTheme, false);
    diagnostics::log("[UI] theme picker opened");
}

void FullCatalogScreen::openThemeSetupIfNeeded() {
    if (themeSetupChecked_) return;
    themeSetupChecked_ = true;
    if (settingsEdit_.themeSetupDone) {
        diagnostics::log("[UI] theme setup skipped (already done)");
        return;
    }
    openThemePicker();
    diagnostics::log("[UI] theme setup modal shown (first run)");
}

void FullCatalogScreen::applyThemeSetupFocus() {
    const int n = static_cast<int>(::psvitaalive::ColorTheme::Count);
    if (themeSetupFocus_ < 0 || themeSetupFocus_ >= n) return;
    const auto t = static_cast<::psvitaalive::ColorTheme>(themeSetupFocus_);
    settingsEdit_.colorTheme = t;
    themeSetupAppliedFocus_ = themeSetupFocus_;
    applyColorTheme(t);
    showToast(std::string(::psvitaalive::L(::psvitaalive::TextId::ThemeAppliedPrefix)) + ": " +
              colorThemeDisplayName(t), 1400);
}

void FullCatalogScreen::closeThemeSetup(bool save) {
    if (!themeSetupVisible_) return;
    if (save) {
        // Persist only the active palette (initial theme or explicitly applied
        // preview). Moving the navigation focus must never change the theme.
        settingsEdit_.themeSetupDone = true;
        applyColorTheme(settingsEdit_.colorTheme, false);
        if (settingsSave_) settingsSave_(settingsEdit_);
        diagnostics::log(std::string("[UI] theme setup saved theme=") +
                         ::psvitaalive::AppSettings::toString(settingsEdit_.colorTheme));
        showToast(::psvitaalive::L(::psvitaalive::TextId::ThemeSavedToast), 2200);
    }
    themeSetupVisible_ = false;
}

void FullCatalogScreen::drawThemeSetupOverlay() {
    if (!themeSetupVisible_ || !font_) return;

    using TID = ::psvitaalive::TextId;
    const int themeCount = static_cast<int>(::psvitaalive::ColorTheme::Count);
    using P=ThemePickerLayout;
    constexpr int cols=P::cols,btnW=P::btnW,btnH=P::btnH,gapX=P::gapX,gapY=P::gapY,gridW=P::gridW;
    const int rows = (themeCount + cols - 1) / cols;
    constexpr int w=P::w,h=P::h;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;

    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 170));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,PANEL);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, PANEL);
        vita2d_draw_rectangle(x, y, w, 3, ACCENT);
        vita2d_draw_rectangle(x, y + 3, 3, h - 6, ACCENT);
        vita2d_draw_rectangle(x + w - 3, y + 3, 3, h - 6, BORDER);
        vita2d_draw_rectangle(x, y + h - 3, w, 3, BORDER);
    }

    skin::icon(skin::ui_atlas::icon_customization,x+24,y+12,36,ACCENT,skin::Atlas::Ui);
    drawMarqueeText(&font_,x+70,y+36,w-94,WHITE,1.12f,
        ::psvitaalive::L(TID::ThemeSetupTitle),false);
    drawMarqueeText(&font_,x+24,y+68,w-48,TEXT,.90f,
        ::psvitaalive::L(TID::ThemeSetupBody1),false);
    skin::hint(&font_,x+24,y+96,w-48,TEXT,.84f,::psvitaalive::L(TID::ThemeSetupBody2));

    const int gridTop = y + P::top;
    const int gridBottom = y + P::bottom;
    const int gridH = gridBottom - gridTop;
    const int rowH = btnH + gapY;
    const int visibleRows = std::max(1, gridH / rowH);
    const int maxScroll = std::max(0, rows - visibleRows);
    if (themeSetupScrollRow_ < 0) themeSetupScrollRow_ = 0;
    if (themeSetupScrollRow_ > maxScroll) themeSetupScrollRow_ = maxScroll;
    if (visualThemeSetupScroll_ < 0.f) visualThemeSetupScroll_ = 0.f;
    if (visualThemeSetupScroll_ > (float)maxScroll) visualThemeSetupScroll_ = (float)maxScroll;

    if (themeSetupFocus_ < themeCount) {
        const int fr = themeSetupFocus_ / cols;
        if (fr < themeSetupScrollRow_) themeSetupScrollRow_ = fr;
        if (fr >= themeSetupScrollRow_ + visibleRows)
            themeSetupScrollRow_ = fr - visibleRows + 1;
    }

    const float vs = visualThemeSetupScroll_;
    const int startRow = (int)std::floor(vs);
    const int gridX = x + (w - gridW) / 2;
    // Follow the active palette (including its existing cross-fade), never
    // the candidate under the cursor. Keep the interior dark and use a
    // four-pixel rounded frame from the existing filled button sprite.
    constexpr int focusBorder = 4;
    const unsigned focusAccent = ACCENT;
    const unsigned focusEdge = lerpColorU(focusAccent, RGBA8(255,255,255,255), .22f);
    const auto drawPickerButton = [&](int bx, int by, int bw, int bh,
                                      unsigned tile, unsigned idleBorder, bool focused) {
        if (focused) {
            skin::surface(skin::ui_atlas::ui_button_primary,bx,by,bw,bh,focusAccent);
            skin::surface(skin::ui_atlas::ui_button_primary,
                bx+focusBorder,by+focusBorder,bw-2*focusBorder,bh-2*focusBorder,
                lerpColorU(tile,focusAccent,.10f));
            skin::focus(bx+focusBorder,by+focusBorder,bw-2*focusBorder,bh-2*focusBorder,focusEdge);
        } else {
            skin::surface(skin::ui_atlas::ui_button_secondary,bx,by,bw,bh,tile);
            skin::focus(bx,by,bw,bh,idleBorder);
        }
    };

    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x + 12, gridTop, x + w - 12, gridBottom);

    for (int r = startRow - 1; r <= startRow + visibleRows + 1; ++r) {
        if (r < 0 || r >= rows) continue;
        const int ry = gridTop + (int)(((float)r - vs) * (float)rowH);
        if(ry+btnH<=gridTop || ry>=gridBottom) continue;
        for (int c = 0; c < cols; ++c) {
            const int idx = r * cols + c;
            if (idx < 0 || idx >= themeCount) continue;
            const auto th = static_cast<::psvitaalive::ColorTheme>(idx);
            unsigned ar, ag, ab;
            colorThemeAccentRgb(th, ar, ag, ab);
            const unsigned accent = RGBA8(ar, ag, ab, 255);
            // Each palette is visible without focus; opaque dark tint keeps
            // white names legible even for white, gold and very dark themes.
            const unsigned tile=RGBA8(18+ar/5,18+ag/5,22+ab/5,255);
            const int bx = gridX + c * (btnW + gapX);
            const int by = ry;
            const bool focused = (themeSetupFocus_ == idx);
            const bool selected = (settingsEdit_.colorTheme == th);

            drawPickerButton(bx,by,btnW,btnH,tile,withAlpha(accent,100),focused);
            skin::surface(skin::ui_atlas::ui_badge,bx+10,by+9,34,btnH-18,accent);
            if(selected) {
                const unsigned mark=(ar*299+ag*587+ab*114)>140000 ? RGBA8(12,12,12,255):RGBA8(255,255,255,255);
                if(!skin::icon(skin::icons_atlas::icon_check,bx+15,by+14,24,mark))
                    ::psvitaalive::ui::uiDrawText(&font_,bx+18,by+34,mark,.9f,"X");
            }
            const char* name = colorThemeDisplayName(th);
            drawMarqueeText(&font_,bx+55,by+34,btnW-69,RGBA8(248,248,248,255),
                .94f,name,focused,x+12,gridTop,x+w-12,gridBottom);
        }
    }
    vita2d_disable_clipping();

    if (maxScroll > 0) {
        const int tx = x + w - 14, ty = gridTop, th = gridH;
        skin::surface(skin::ui_atlas::ui_scroll_track,tx,ty,4,th,BORDER);
        const int thumb = std::max(20, th * visibleRows / std::max(1, rows));
        const float scrollT = std::min(1.f, visualThemeSetupScroll_ / (float)std::max(1, maxScroll));
        const int yy = ty + (int)((th - thumb) * scrollT);
        skin::surface(skin::ui_atlas::ui_scroll_thumb,tx,yy,4,thumb,ACCENT);
    }

    constexpr int saveW=P::saveW,saveH=P::saveH;
    const int saveX = x + (w - saveW) / 2;
    const int saveY = y + P::saveY;
    const bool saveFocus = (themeSetupFocus_ == themeCount);
    drawPickerButton(saveX,saveY,saveW,saveH,SURFACE2,BORDER,saveFocus);
    skin::action(&font_,saveX,saveY,saveW,saveH,WHITE,.96f,
        skin::controls_atlas::ctrl_cross_classic,::psvitaalive::L(TID::BtnSave),::psvitaalive::L(TID::BtnSave));
    skin::hint(&font_,x+24,y+h-17,w-48,TEXT,.82f,::psvitaalive::L(TID::ThemeSetupNavHint),true,22);
}

void FullCatalogScreen::runNewsCheck(bool forceShow) {
    if (newsVisible_ || themeSetupVisible_) return;
    if (!forceShow && newsCheckedOnce_) return;

    ::psvitaalive::NewsItem item = ::psvitaalive::NewsManager::fetchRemote();
    if (!item.valid) {
        item = ::psvitaalive::NewsManager::loadCached();
    }
    if (!item.valid || !item.enabled) {
        if (forceShow) {
            newsCheckedOnce_ = true;
            showToast(::psvitaalive::L(::psvitaalive::TextId::ToastNoNews), 1600);
            diagnostics::log("[UI] news check: no valid item (force)");
            return;
        }
        // Soft retry: network may not be ready right after catalog load
        ++newsFetchAttempts_;
        diagnostics::log(std::string("[UI] news check: no valid item yet attempts=") +
                         std::to_string(newsFetchAttempts_));
        if (newsFetchAttempts_ >= 5) {
            newsCheckedOnce_ = true;
            diagnostics::log("[UI] news check: giving up auto-show for this session");
        }
        return;
    }

    newsCheckedOnce_ = true;
    newsId_ = item.id;
    newsTitle_ = item.title.empty() ? ::psvitaalive::L(::psvitaalive::TextId::ChipNews) : item.title;
    newsBody_ = item.body;
    newsLines_.clear();
    {
        // Markdown-lite: headings, lists, HR, **bold**, *italic*, `code`.
        const int maxTextW = 600;
        size_t pos = 0;
        const std::string& b = newsBody_;
        while (pos <= b.size()) {
            size_t endLine = b.find('\n', pos);
            std::string raw;
            if (endLine == std::string::npos) {
                raw = b.substr(pos);
                pos = b.size() + 1;
            } else {
                raw = b.substr(pos, endLine - pos);
                pos = endLine + 1;
            }

            news_md::ParsedLine pl = news_md::classifyRawLine(raw);

            NewsDrawLine base;
            base.color = 0;
            if (pl.kind == news_md::Kind::Blank) {
                base.isBlank = true;
                base.heightPx = 12;
                base.text.clear();
                newsLines_.push_back(base);
                if (endLine == std::string::npos) break;
                continue;
            }
            if (pl.kind == news_md::Kind::Hr) {
                base.isHr = true;
                base.heightPx = 16;
                base.text.clear();
                newsLines_.push_back(base);
                if (endLine == std::string::npos) break;
                continue;
            }

            float scale = 0.70f;
            int height = 28;
            int indent = 0;
            bool emphasize = false;
            if (pl.kind == news_md::Kind::H1) {
                scale = 1.04f; height = 38; emphasize = true;
            } else if (pl.kind == news_md::Kind::H2) {
                scale = 0.90f; height = 34; emphasize = true;
            } else if (pl.kind == news_md::Kind::H3) {
                scale = 0.80f; height = 30; emphasize = true;
            } else if (pl.kind == news_md::Kind::List) {
                scale = 0.70f; height = 28; indent = 12; emphasize = true;
            }

            std::string content = pl.text;
            if (pl.kind == news_md::Kind::List)
                content = std::string("• ") + content;

            if (font_) {
                const std::string measure = news_md::plainForWidth(content);
                auto wrapped = wrapTextToWidth(&font_, scale, measure, maxTextW - indent);
                if (wrapped.size() <= 1) {
                    NewsDrawLine dl = base;
                    dl.text = content;
                    dl.scale = scale;
                    dl.heightPx = height;
                    dl.indentPx = indent;
                    dl.emphasize = emphasize;
                    newsLines_.push_back(std::move(dl));
                } else {
                    for (size_t wi = 0; wi < wrapped.size(); ++wi) {
                        NewsDrawLine dl = base;
                        dl.text = wrapped[wi];
                        dl.scale = scale;
                        dl.heightPx = (wi == 0 ? height : 22);
                        dl.indentPx = indent + (wi > 0 && pl.kind == news_md::Kind::List ? 14 : 0);
                        dl.emphasize = emphasize;
                        newsLines_.push_back(std::move(dl));
                    }
                }
            } else {
                NewsDrawLine dl = base;
                dl.text = content;
                dl.scale = scale;
                dl.heightPx = height;
                dl.indentPx = indent;
                dl.emphasize = emphasize;
                newsLines_.push_back(std::move(dl));
            }
            if (endLine == std::string::npos) break;
        }
        if (newsLines_.empty()) {
            NewsDrawLine dl;
            dl.isBlank = true;
            dl.heightPx = 12;
            newsLines_.push_back(dl);
        }
    }
    newsScrollLine_ = 0;
    visualNewsScroll_ = 0.f;

    const bool autoShow = ::psvitaalive::NewsManager::shouldAutoShow(item);
    if (forceShow || autoShow) {
        newsVisible_ = true;
        newsMarkSeenOnClose_ = true;
        diagnostics::log(std::string("[UI] news modal show id=") + newsId_ +
                         (forceShow ? " (manual)" : " (auto)"));
    } else {
        diagnostics::log(std::string("[UI] news not shown (already seen) id=") + newsId_);
    }
}

void FullCatalogScreen::drawDiscordChip() {
    // Geometry matches the existing footer hitbox.
    const int panelX = SCREEN_W - UX0_FOOTER_PANEL_W - 6;
    const int chipW = 100, reportW = 100, chipH = FOOTER_H - 8;
    const int chipX = panelX - QUEUE_CHIP_RESERVE - (updateChipVisible()?QUEUE_CHIP_RESERVE:0) - reportW - 8 - chipW - 8;
    const int chipY = SCREEN_H - FOOTER_H + 4;
    if (!font_) return;
    // Discord's palette remains fixed regardless of the UI color theme.
    const unsigned blurple = RGBA8(0x58, 0x65, 0xF2, 255);
    const unsigned edge = RGBA8(0x79, 0x83, 0xF5, 255);
    const unsigned white = RGBA8(255, 255, 255, 255);
    skin::surface(skin::ui_atlas::ui_button_primary,chipX,chipY,chipW,chipH,blurple);
    if (!skin::ready()) skin::focus(chipX,chipY,chipW,chipH,edge);
    const char* label = "Discord";
    const float scale = 0.70f;
    const int tw = ::psvitaalive::ui::uiTextWidth(&font_, scale, label);
    ::psvitaalive::ui::uiDrawText(&font_, chipX + (chipW - tw)/2,
        chipY + (chipH + 20)/2 - 2, white, scale, label);
    drawChromeFocus(FocusZone::Footer, 0, chipX, chipY, chipW, chipH);
}

void FullCatalogScreen::drawNewsOverlay() {
    if (!newsVisible_ || !font_) return;
    const unsigned BLACK = RGBA8(0, 0, 0, 255);
    const unsigned CODE_COL = RGBA8(0x7E, 0xC8, 0xFF, 255);
    const int w = 700, h = 420;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 140));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,PANEL);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, PANEL);
        vita2d_draw_rectangle(x, y, w, 3, ACCENT);
        vita2d_draw_rectangle(x, y + 3, 3, h - 6, ACCENT);
        vita2d_draw_rectangle(x + w - 3, y + 3, 3, h - 6, BORDER);
        vita2d_draw_rectangle(x, y + h - 3, w, 3, BORDER);
    }

    ::psvitaalive::ui::uiDrawText(&font_, x + 24, y + 36, ACCENT, 0.82f, ::psvitaalive::L(::psvitaalive::TextId::NewsTitle));
    ::psvitaalive::ui::uiDrawText(&font_, x + 24, y + 68, WHITE, 1.00f,
                         ellipsize(newsTitle_, 52).c_str());

    const int textTop = y + 96;
    const int textBottom = y + h - 60;
    const int lineH = 26;
    const int maxVisible = std::max(1, (textBottom - textTop) / lineH);
    int total = (int)newsLines_.size();
    const int maxScroll = std::max(0, total - maxVisible);
    if (newsScrollLine_ < 0) newsScrollLine_ = 0;
    if (newsScrollLine_ > maxScroll) newsScrollLine_ = maxScroll;
    if (visualNewsScroll_ < 0.f) visualNewsScroll_ = 0.f;
    if (visualNewsScroll_ > (float)maxScroll) visualNewsScroll_ = (float)maxScroll;

    const float vs = visualNewsScroll_;
    const int start = (int)std::floor(vs);
    const float frac = vs - (float)start;

    auto heightAt = [&](int idx) -> int {
        if (idx < 0 || idx >= total) return lineH;
        int hp = newsLines_[(size_t)idx].heightPx;
        return hp > 0 ? hp : lineH;
    };

    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x + 20, textTop, x + w - 22, textBottom);
    int cursorY = textTop - (int)(frac * (float)heightAt(start));
    if (start > 0) cursorY -= heightAt(start - 1);
    for (int i = std::max(0, start - 1); i < total; ++i) {
        const NewsDrawLine& nl = newsLines_[(size_t)i];
        const int hp = heightAt(i);
        if (cursorY > textBottom + hp) break;
        if (cursorY + hp >= textTop - hp) {
            if (nl.isHr) {
                const int hy = cursorY + hp / 2;
                vita2d_draw_rectangle(x + 28, hy, w - 56, 2, BORDER);
            } else if (!nl.isBlank && !nl.text.empty()) {
                float scale = nl.scale > 0.01f ? nl.scale : 0.55f;
                unsigned baseCol = TEXT;
                unsigned boldCol = WHITE;
                if (nl.emphasize) baseCol = WHITE;
                if (scale >= 0.90f) baseCol = ACCENT;
                else if (scale >= 0.78f) baseCol = WHITE;
                const int tx = x + 28 + nl.indentPx;
                const int baseY = cursorY + std::min(hp - 4, (int)(scale * 18.f) + 4);
                news_md::drawInlineMarkdown(&font_, tx, baseY, scale, baseCol, boldCol, CODE_COL, nl.text);
            }
        }
        cursorY += hp;
        if (i >= start + maxVisible + 3) break;
    }
    vita2d_disable_clipping();

    if (total > maxVisible) {
        const int trackX = x + w - 16;
        const int trackY = textTop;
        const int trackH = textBottom - textTop;
        vita2d_draw_rectangle(trackX, trackY, 4, trackH, BORDER);
        const float thumbH = std::max(22.f, (float)trackH * ((float)maxVisible / (float)total));
        const float thumbT = (maxScroll > 0) ? (vs / (float)maxScroll) : 0.f;
        const int thumbY = trackY + (int)(thumbT * ((float)trackH - thumbH));
        vita2d_draw_rectangle(trackX, thumbY, 4, (int)thumbH, ACCENT);
        char scr[32];
        sceClibSnprintf(scr, sizeof(scr), "%d/%d", std::min(total, start + 1), total);
        ::psvitaalive::ui::uiDrawText(&font_, x + w - 96, y + 36, DIM, 0.58f, scr);
    }

    const int by = y + h - 48, bw = 220, bh = 36;
    skin::surface(skin::ui_atlas::ui_button_primary,x + (w - bw) / 2, by, bw, bh, ACCENT);
    {
        const char* clab = ::psvitaalive::L(::psvitaalive::TextId::BtnOClose);
        const float sc = 0.68f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, clab);
        ::psvitaalive::ui::uiDrawText(&font_, x + (w - bw) / 2 + (bw - tw) / 2, by + 25, BLACK, sc, clab);
    }
    skin::hint(&font_,x+24,y+h-14,w-48,DIM,.72f,::psvitaalive::L(::psvitaalive::TextId::NewsNavHint));
}

void FullCatalogScreen::drawReportChip() {
    const int panelW = UX0_FOOTER_PANEL_W;
    const int panelX = SCREEN_W - panelW - 6;
    const int chipW = 100;
    const int chipH = FOOTER_H - 8;
    const int chipX = panelX - QUEUE_CHIP_RESERVE - (updateChipVisible()?QUEUE_CHIP_RESERVE:0) - chipW - 8;
    const int chipY = SCREEN_H - FOOTER_H + 4;
    if (!font_) return;

    const unsigned BLACK = RGBA8(0, 0, 0, 255);
    const unsigned GREEN = RGBA8(0x3B, 0xD9, 0x60, 255);
    const unsigned RED = RGBA8(0xE0, 0x32, 0x32, 255);

    // Expire transient Sent/Fail chip state
    if (reportUiState_ >= 2 && reportUiUntilMs_ > 0) {
        const uint64_t now = sceKernelGetProcessTimeWide() / 1000ULL;
        if (now >= reportUiUntilMs_) {
            reportUiState_ = 0;
            reportUiMsg_[0] = 0;
        }
    }

    unsigned fill = RED;
    unsigned textCol = WHITE;
    const char* lab = ::psvitaalive::L(::psvitaalive::TextId::ChipReport);
    if (reportUiState_ == 1) {
        fill = SURFACE;
        textCol = WHITE;
        lab = ""; // progress bar instead
    } else if (reportUiState_ == 2) {
        fill = GREEN;
        textCol = BLACK;
        lab = ::psvitaalive::L(::psvitaalive::TextId::ChipSent);
    } else if (reportUiState_ == 3) {
        fill = RED;
        textCol = WHITE;
        lab = ::psvitaalive::L(::psvitaalive::TextId::ChipFail);
    }

    skin::surface(skin::ui_atlas::ui_button_secondary,chipX,chipY,chipW,chipH,fill);

    if (reportUiState_ == 1) {
        // Indeterminate bar (same idea as image loading placeholders)
        const int barX = chipX + 10;
        const int barW = chipW - 16;
        const int barH = 8;
        const int barY = chipY + (chipH - barH) / 2;
        skin::surface(skin::ui_atlas::ui_progress_track,barX,barY,barW,barH,BORDER);
        const float t = (float)(sceKernelGetProcessTimeWide() / 1000ULL % 1000) / 1000.f;
        const float phase = t < 0.5f ? (t * 2.f) : (2.f - t * 2.f);
        const int fillW = (int)(barW * (0.25f + 0.55f * phase));
        if (fillW > 0) skin::surface(skin::ui_atlas::ui_progress_fill,barX,barY,fillW,barH,RED);
    } else {
        const float scale = 0.70f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, scale, lab);
        const int th = 20;
        ::psvitaalive::ui::uiDrawText(&font_, chipX + (chipW - tw) / 2, chipY + (chipH + th) / 2 - 2, textCol, scale, lab);
    }
    drawChromeFocus(FocusZone::Footer, 1, chipX, chipY, chipW, chipH);
}



namespace {
// Match the QR window's readable two-column design. Never shrink information
// to make the full content fit: both panels own their scroll state.
constexpr int FB_X = 30, FB_Y = 16, FB_W = 900, FB_H = 512;
constexpr int FB_INFO_X = FB_X + 18, FB_INFO_W = 302;
constexpr int FB_FORM_X = FB_INFO_X + FB_INFO_W + 14, FB_FORM_W = 548;
constexpr int FB_VIEW_Y = FB_Y + 94, FB_VIEW_H = 348;
constexpr int FB_FORM_FIELD_X = FB_FORM_X + 14, FB_FORM_FIELD_W = FB_FORM_W - 36;
constexpr int FB_BODY_H = 148;
// Body lines begin at y+30 and finish 12 px above the field's lower edge.
// Keep the scrollable span in sync with the 27 px rendered line spacing.
constexpr int FB_BODY_TEXT_H = feedbackVisibleTextSpan(FB_BODY_H, 30, 12, 27);
constexpr int FB_ACTION_Y = FB_Y + FB_H - 58, FB_ACTION_H = 43;
struct FeedbackFormRects {
    int typeY = 0, appY = 0, appH = 0;
    int titleLabelY = 0, titleY = 0;
    int bodyLabelY = 0, bodyY = 0;
    int noticeY = 0, noticeH = 0;
    int contentH = 0;
};
FeedbackFormRects feedbackFormRects(bool withApp, size_t nameLines, size_t noticeLines) {
    FeedbackFormRects r;
    int cursor = FB_VIEW_Y + 12;
    r.typeY = cursor; cursor += 54;
    if (withApp) {
        r.appY = cursor;
        r.appH = 87 + static_cast<int>(nameLines) * 25;
        cursor += r.appH + 12;
    }
    r.titleLabelY = cursor + 17; r.titleY = cursor + 26;
    cursor += 82;
    r.bodyLabelY = cursor + 17; r.bodyY = cursor + 26;
    cursor += FB_BODY_H + 45;
    if (noticeLines != 0) {
        r.noticeY = cursor;
        r.noticeH = 20 + static_cast<int>(noticeLines) * 25 + 15;
        cursor += r.noticeH + 14;
    }
    r.contentH = cursor - FB_VIEW_Y + 10;
    return r;
}
} // namespace

void FullCatalogScreen::clampFeedbackPanelScroll() {
    const auto rect = feedbackFormRects(!feedbackAppName_.empty(),
        feedbackAppNameLines_.size(), feedbackNoticeLines_.size());
    const int infoMax = std::max(0, feedbackInfoContentH_ - FB_VIEW_H);
    const int formMax = std::max(0, rect.contentH - FB_VIEW_H);
    feedbackInfoScrollY_ = std::max(0, std::min(feedbackInfoScrollY_, infoMax));
    feedbackFormScrollY_ = std::max(0, std::min(feedbackFormScrollY_, formMax));
    // When the selected report type shortens a pane, an old eased position
    // must not leave its scrollbar or contents below the newly valid range.
    feedbackInfoVisualY_ = std::max(0.f, std::min(feedbackInfoVisualY_,
        static_cast<float>(infoMax)));
    feedbackFormVisualY_ = std::max(0.f, std::min(feedbackFormVisualY_,
        static_cast<float>(formMax)));
}

void FullCatalogScreen::refreshFeedbackGuidance() {
    feedbackInfoLines_.clear();
    feedbackInfoContentH_ = 18;
    auto add = [&](const char* key, bool heading) {
        if (!feedbackInfoLines_.empty()) {
            feedbackInfoLines_.emplace_back("", false);
            feedbackInfoContentH_ += 12;
        }
        const auto lines = wrapTextToWidth(&font_, heading ? .87f : .81f,
            ::psvitaalive::L(key), FB_INFO_W - 35);
        for (const auto& line : lines) {
            feedbackInfoLines_.emplace_back(line, heading);
            feedbackInfoContentH_ += heading ? 29 : 25;
        }
    };
    if (feedbackSuggestion_) {
        add("FEEDBACK_INFO_SUGGEST_HEAD", true);
        add("FEEDBACK_INFO_SUGGEST_BODY", false);
        add("FEEDBACK_INFO_SUGGEST_TIP", false);
    } else {
        add("FEEDBACK_INFO_PROBLEM_HEAD", true);
        add("FEEDBACK_INFO_PROBLEM_BODY", false);
        add("FEEDBACK_INFO_PORT_HEAD", true);
        add("FEEDBACK_INFO_PORT_BODY", false);
    }
    add("FEEDBACK_NAV_HINT", false);
    feedbackInfoContentH_ += 18;
    feedbackNoticeLines_.clear();
    if (!feedbackSuggestion_) {
        feedbackNoticeLines_ = wrapTextToWidth(&font_, .80f,
            ::psvitaalive::L("FEEDBACK_PORT_WARNING"), FB_FORM_FIELD_W - 38);
    }
    feedbackAppNameLines_.clear();
    if (!feedbackAppName_.empty()) {
        feedbackAppNameLines_ = wrapTextToWidth(&font_, .90f,
            feedbackAppName_, FB_FORM_FIELD_W - 32);
    }
    clampFeedbackPanelScroll();
}

void FullCatalogScreen::setFeedbackSuggestion(bool suggestion) {
    if (feedbackSending_ || feedbackSuggestion_ == suggestion) return;
    feedbackSuggestion_ = suggestion;
    feedbackInfoScrollY_ = 0;
    feedbackInfoVisualY_ = 0.f;
    refreshFeedbackGuidance();
    ensureFeedbackFocusVisible();
}

void FullCatalogScreen::ensureFeedbackFocusVisible() {
    if (feedbackPanel_ != 1 || feedbackFocus_ > 2) return;
    const auto r = feedbackFormRects(!feedbackAppName_.empty(),
        feedbackAppNameLines_.size(), feedbackNoticeLines_.size());
    const int top = feedbackFocus_ == 0 ? r.typeY :
        feedbackFocus_ == 1 ? r.titleLabelY - 15 : r.bodyLabelY - 15;
    const int bottom = feedbackFocus_ == 0 ? r.typeY + 42 :
        feedbackFocus_ == 1 ? r.titleY + 46 : r.bodyY + FB_BODY_H;
    if (top - feedbackFormScrollY_ < FB_VIEW_Y + 7)
        feedbackFormScrollY_ = top - FB_VIEW_Y - 7;
    else if (bottom - feedbackFormScrollY_ > FB_VIEW_Y + FB_VIEW_H - 8)
        feedbackFormScrollY_ = bottom - (FB_VIEW_Y + FB_VIEW_H - 8);
    clampFeedbackPanelScroll();
}

void FullCatalogScreen::openReportConfirm() {
    if(reportUiState_==1 || reportBusy_.load() || reportThread_>=0 ||
       reportConfirmVisible_ || keyboard_.active()) return;
    if(newsVisible_ || themeSetupVisible_ || installProgressActive_ ||
       catalogLoading_ || storageVisible_ || dataRequestConfirmVisible_ ||
       installAllPhase_!=InstallAllPhase::Hidden || isTransitioning()) return;
    feedbackTitle_.clear();
    feedbackBody_.clear();
    feedbackWrapped_.clear();
    feedbackSuggestion_=false;
    feedbackSending_=false;
    feedbackFocus_=1;
    feedbackKeyboardField_=0;
    feedbackScrollY_=0;
    feedbackPanel_=1;
    feedbackInfoScrollY_=feedbackFormScrollY_=0;
    feedbackInfoVisualY_=feedbackFormVisualY_=0.f;
    feedbackAppName_.clear();
    feedbackAppId_.clear();
    feedbackAppTitleId_.clear();
    feedbackAppVersion_.clear();
    // Selection alone in FULL_CATALOG must never attach unrelated app context.
    if (state_.mode == UiMode::SPLIT_DETAIL) {
        const int index = selectedIndex();
        if (index >= 0) {
            const CatalogItem& item = catalogView()[index];
            feedbackAppName_ = item.name;
            feedbackAppId_ = item.id;
            feedbackAppTitleId_ = item.titleId;
            feedbackAppVersion_ = item.version;
        }
    }
    refreshFeedbackGuidance();
    touchDown_=false;
    reportConfirmVisible_=true;
}
void FullCatalogScreen::closeReportConfirm() {
    // Never discard an in-flight message; let the normal worker finish.
    if(feedbackSending_) return;
    reportConfirmVisible_=false;
    feedbackTitle_.clear();
    feedbackBody_.clear();
    feedbackWrapped_.clear();
    feedbackScrollY_=0;
    feedbackKeyboardField_=0;
    feedbackInfoLines_.clear();
    feedbackNoticeLines_.clear();
    feedbackAppNameLines_.clear();
    feedbackAppName_.clear();
    feedbackAppId_.clear();
    feedbackAppTitleId_.clear();
    feedbackAppVersion_.clear();
    touchDown_=false;
}
void FullCatalogScreen::clampFeedbackScroll() {
    const int contentH=static_cast<int>(feedbackWrapped_.size())*27;
    feedbackScrollY_=std::max(0,std::min(feedbackScrollY_,std::max(0,contentH-FB_BODY_TEXT_H)));
}
void FullCatalogScreen::refreshFeedbackWrap() {
    feedbackWrapped_=wrapTextToWidth(&font_,.81f,feedbackBody_,FB_FORM_FIELD_W-34);
    clampFeedbackScroll();
}
void FullCatalogScreen::openFeedbackKeyboard(int field) {
    if(!reportConfirmVisible_ || feedbackSending_ || keyboard_.active()) return;
    const bool title=field==1;
    if(keyboard_.open(title?feedbackTitle_:feedbackBody_,
                      ::psvitaalive::L(title?"FEEDBACK_TITLE_KEYBOARD":"FEEDBACK_BODY_KEYBOARD"),
                      title?64:700,false,!title)) {
        feedbackKeyboardField_=field;
        feedbackFocus_=field;
    }
}
void FullCatalogScreen::sendManualFeedbackFromForm() {
    if(!reportConfirmVisible_ || feedbackSending_ || reportBusy_.load() ||
       reportThread_>=0) return;
    const auto nonblank=[](const std::string& v) {
        return v.find_first_not_of(" \t\r\n")!=std::string::npos;
    };
    if(!nonblank(feedbackTitle_) || !nonblank(feedbackBody_)) {
        showToast(::psvitaalive::L("FEEDBACK_FIELDS_REQUIRED"),2800);
        return;
    }
    const uint64_t cool=::psvitaalive::errorReportCooldownRemainingMs();
    if(cool>0) {
        showToast(::psvitaalive::L("FEEDBACK_COOLDOWN"),2400);
        return;
    }
    feedbackSending_=true;
    reportBusy_.store(true);
    reportDone_.store(false);
    reportOk_.store(false);
    reportUiState_=1;
    reportResultMsg_[0]=0;
    reportThread_=sceKernelCreateThread("PSVA_Feedback",reportWorkerEntry,
                                       0x10000100,0x10000,0,0,nullptr);
    if(reportThread_<0) {
        feedbackSending_=false;
        reportBusy_.store(false);
        reportUiState_=3;
        showToast(::psvitaalive::L("FEEDBACK_SEND_FAILED"),2400);
        return;
    }
    FullCatalogScreen* self=this;
    if(sceKernelStartThread(reportThread_,sizeof(self),&self)<0) {
        sceKernelDeleteThread(reportThread_);
        reportThread_=-1;
        feedbackSending_=false;
        reportBusy_.store(false);
        reportUiState_=3;
        showToast(::psvitaalive::L("FEEDBACK_SEND_FAILED"),2400);
    }
}
void FullCatalogScreen::activateFeedbackFocus() {
    if(feedbackSending_) return;
    switch(feedbackFocus_) {
    case 0: setFeedbackSuggestion(!feedbackSuggestion_); break;
    case 1: openFeedbackKeyboard(1); break;
    case 2: openFeedbackKeyboard(2); break;
    case 3: sendManualFeedbackFromForm(); break;
    case 4: closeReportConfirm(); break;
    default:break;
    }
}


bool FullCatalogScreen::itemEligibleForDataRequest(const CatalogItem& item) const {
    // Data/Game Files requests only make sense for homebrew ports/games/emulators.
    if (state_.catalog != CatalogType::Homebrew) return false;
    if (itemHasDataOrGameFiles(item)) return false;
    return categoryWantsDataFiles(item.category);
}

void FullCatalogScreen::openDataRequestConfirm() {
    if (dataRequestBusy_.load() || reportConfirmVisible_ || newsVisible_) return;
    if (installAllPhase_ != InstallAllPhase::Hidden) return;
    const int i = selectedIndex();
    if (i < 0) return;
    const CatalogItem& it = catalogView()[i];
    if (!itemEligibleForDataRequest(it)) return;
    dataReqName_ = it.name;
    dataReqTitleId_ = it.titleId;
    dataReqVersion_ = it.version;
    dataReqDate_ = it.versionDate;
    dataRequestConfirmVisible_ = true;
}

void FullCatalogScreen::closeDataRequestConfirm() {
    dataRequestConfirmVisible_ = false;
}

void FullCatalogScreen::drawDataRequestConfirmOverlay() {
    if (!dataRequestConfirmVisible_ || !font_) return;
    const auto m=DetailConfirmationLayout::request;
    const auto cancel=DetailConfirmationLayout::requestCancel,send=DetailConfirmationLayout::requestSend;
    vita2d_disable_clipping();
    vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,180));
    skin::surface(skin::ui_atlas::ui_dialog,m.x,m.y,m.w,m.h,PANEL);
    skin::focus(m.x,m.y,m.w,m.h,withAlpha(ACCENT,165));
    skin::hint(&font_,m.x+28,m.y+44,m.w-56,ACCENT,1.20f,::psvitaalive::L(::psvitaalive::TextId::DataRequestTitle));
    vita2d_draw_rectangle(m.x+28,m.y+61,m.w-56,1,BORDER);
    // One cached layout for the entire message, preserving the localized lines.
    using T=::psvitaalive::TextId;
    const std::string body=std::string(::psvitaalive::L(T::DataRequestBody1))+"\n"+
        ::psvitaalive::L(T::DataRequestBody2)+"\n"+::psvitaalive::L(T::DataRequestBody3)+" "+
        ::psvitaalive::L(T::DataRequestBody4);
    const auto& lines=wrapDetailLines(body,m.w-64,false);
    const int first=m.y+98;
    const int available=cancel.y-18-first;
    const int lineH=std::min(detailLineHeight(),available/std::max(1,static_cast<int>(lines.size())-1));
    int ty=first;
    for(const auto& line:lines){
        ::psvitaalive::ui::uiDrawText(&font_,m.x+32,ty,WHITE,DETAIL_BODY_SCALE,line.c_str());
        ty+=lineH;
    }
    skin::surface(skin::ui_atlas::ui_button_secondary,cancel.x,cancel.y,cancel.w,cancel.h,SURFACE2);
    skin::focus(cancel.x,cancel.y,cancel.w,cancel.h,BORDER);
    skin::hint(&font_,cancel.x+10,cancel.y+35,cancel.w-20,WHITE,1.0f,::psvitaalive::L(T::BtnOCancel),true,28);
    skin::surface(skin::ui_atlas::ui_button_secondary,send.x,send.y,send.w,send.h,SURFACE2);
    skin::focus(send.x,send.y,send.w,send.h,ACCENT);
    skin::hint(&font_,send.x+10,send.y+35,send.w-20,ACCENT,1.0f,::psvitaalive::L(T::DataRequestSend),true,28);
}

namespace {
// Same Discord webhook as error reports (rotate if abused).
constexpr const char* kDataRequestWebhookUrl =
    "https://discord.com/api/webhooks/1544111419895840772/"
    "hoqpAh5rNz_lt6-T7UroKCwPBRTRZ1RtXlGlsruyO3T--7yIk3jgx_ml0y2OuC9Bgqef";

std::string dataReqJsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                sceClibSnprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}
} // namespace

int FullCatalogScreen::dataRequestWorkerEntry(SceSize args, void* argp) {
    (void)args;
    FullCatalogScreen* self = *reinterpret_cast<FullCatalogScreen**>(argp);
    if (!self) return 0;

    auto esc = dataReqJsonEscape;
    std::string body = "{";
    body += "\"embeds\":[{";
    body += "\"title\":\"Data / Game Files request\",";
    body += "\"color\":3447003,";
    body += "\"fields\":[";
    body += "{\"name\":\"App\",\"value\":\"" + esc(self->dataReqName_.empty() ? "(unknown)" : self->dataReqName_) + "\",\"inline\":true},";
    body += "{\"name\":\"Title ID\",\"value\":\"" + esc(self->dataReqTitleId_.empty() ? "—" : self->dataReqTitleId_) + "\",\"inline\":true},";
    body += "{\"name\":\"Version\",\"value\":\"" + esc(self->dataReqVersion_.empty() ? "—" : self->dataReqVersion_) + "\",\"inline\":true},";
    body += "{\"name\":\"Date\",\"value\":\"" + esc(self->dataReqDate_.empty() ? "—" : self->dataReqDate_) + "\",\"inline\":true},";
    body += "{\"name\":\"Message\",\"value\":\"User requested Data/Game Files for this app (may take days).\",\"inline\":false}";
    body += "]";
    body += "}]";
    body += "}";

    HttpClient http;
    bool ok = false;
    if (http.init() == HttpResult::Ok) {
        const HttpResult hr = http.postJson(kDataRequestWebhookUrl, body);
        ok = (hr == HttpResult::Ok);
        if (!ok) {
            diagnostics::log(std::string("[DataRequest] webhook failed: ") + http.lastError());
        } else {
            diagnostics::log("[DataRequest] sent name=" + self->dataReqName_ + " tid=" + self->dataReqTitleId_);
        }
        http.shutdown();
    } else {
        diagnostics::log("[DataRequest] HTTP init failed");
    }

    sceClibSnprintf(self->dataRequestResultMsg_, sizeof(self->dataRequestResultMsg_),
                    ok ? "Request sent" : "Request failed");
    self->dataRequestOk_.store(ok);
    self->dataRequestDone_.store(true);
    self->dataRequestBusy_.store(false);
    return 0;
}

void FullCatalogScreen::trySendDataRequest() {
    if (dataRequestBusy_.load()) {
        showToast(::psvitaalive::L(::psvitaalive::TextId::ToastRequestInProgress), 1500);
        return;
    }
    dataRequestBusy_.store(true);
    dataRequestDone_.store(false);
    dataRequestOk_.store(false);
    dataRequestResultMsg_[0] = '\0';

    FullCatalogScreen* self = this;
    dataRequestThread_ = sceKernelCreateThread(
        "PSVitaAliveDataReq", &FullCatalogScreen::dataRequestWorkerEntry,
        0x10000100, 32 * 1024, 0, 0, nullptr);
    if (dataRequestThread_ < 0) {
        dataRequestBusy_.store(false);
        showToast(::psvitaalive::L(::psvitaalive::TextId::ToastCouldNotStartRequest), 1800);
        return;
    }
    sceKernelStartThread(dataRequestThread_, sizeof(self), &self);
    showToast(::psvitaalive::L(::psvitaalive::TextId::ToastSendingRequest), 1200);
}

void FullCatalogScreen::pollDataRequestWorker() {
    if (!dataRequestDone_.load()) return;
    dataRequestDone_.store(false);
    if (dataRequestThread_ >= 0) {
        sceKernelWaitThreadEnd(dataRequestThread_, nullptr, nullptr);
        sceKernelDeleteThread(dataRequestThread_);
        dataRequestThread_ = -1;
    }
    showToast(dataRequestResultMsg_[0] ? dataRequestResultMsg_ : (dataRequestOk_.load() ? ::psvitaalive::L(::psvitaalive::TextId::ToastRequestSent) : ::psvitaalive::L(::psvitaalive::TextId::ToastRequestFailed)),
              2200);
}


void FullCatalogScreen::drawReportConfirmOverlay() {
    if (!reportConfirmVisible_ || !font_) return;
    // Interpolate only two scalar offsets, without allocating or re-wrapping
    // strings in the render path. Both are clamped after input changes.
    auto ease = [](float& visual, int target) {
        visual += (static_cast<float>(target) - visual) * .28f;
        if (std::abs(visual - target) < .7f) visual = static_cast<float>(target);
    };
    ease(feedbackInfoVisualY_, feedbackInfoScrollY_);
    ease(feedbackFormVisualY_, feedbackFormScrollY_);
    const int infoScroll = static_cast<int>(feedbackInfoVisualY_);
    const int formScroll = static_cast<int>(feedbackFormVisualY_);
    const auto r = feedbackFormRects(!feedbackAppName_.empty(),
        feedbackAppNameLines_.size(), feedbackNoticeLines_.size());

    vita2d_disable_clipping();
    vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,215));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,FB_X,FB_Y,FB_W,FB_H,PANEL);
        skin::focus(FB_X,FB_Y,FB_W,FB_H,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(FB_X,FB_Y,FB_W,FB_H,PANEL);
        vita2d_draw_rectangle(FB_X,FB_Y,FB_W,3,ACCENT);
    }
    ::psvitaalive::ui::uiDrawText(&font_, FB_X+20, FB_Y+38, ACCENT,1.09f,
        ::psvitaalive::L("FEEDBACK_HEADING"));

    // Each pane has its own focus border, viewport clip and scroll indicator.
    const int panelY = FB_Y+52;
    const int panelH = FB_VIEW_Y + FB_VIEW_H - panelY + 5;
    for (int panel=0;panel<2;++panel) {
        const int px=panel==0?FB_INFO_X:FB_FORM_X;
        const int pw=panel==0?FB_INFO_W:FB_FORM_W;
        skin::surface(skin::ui_atlas::ui_panel,px,panelY,pw,panelH,SURFACE2);
        skin::focus(px,panelY,pw,panelH,feedbackPanel_==panel?ACCENT:BORDER);
        ::psvitaalive::ui::uiDrawText(&font_,px+12,FB_VIEW_Y-14,
            feedbackPanel_==panel?ACCENT:WHITE,.91f,
            ::psvitaalive::L(panel==0?"FEEDBACK_INFO_PANEL":"FEEDBACK_FORM_PANEL"));
    }

    // Active stencil clip is required to contain scrolled content.
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(FB_INFO_X+9,FB_VIEW_Y,
        FB_INFO_X+FB_INFO_W-14,FB_VIEW_Y+FB_VIEW_H);
    int infoY=FB_VIEW_Y+25-infoScroll;
    for (const auto& entry : feedbackInfoLines_) {
        if (entry.first.empty()) {
            infoY+=12;
            continue;
        }
        const int lineH=entry.second?29:25;
        if (infoY>FB_VIEW_Y-8 && infoY<FB_VIEW_Y+FB_VIEW_H+18)
            ::psvitaalive::ui::uiDrawText(&font_,FB_INFO_X+14,infoY,
                entry.second?ACCENT:TEXT,entry.second?.87f:.81f,entry.first.c_str());
        infoY+=lineH;
    }
    vita2d_disable_clipping();

    // Right column: selected type, optional frozen app context, title, body,
    // and the Homebrew responsibility notice. All content can be scrolled.
    const int fieldX=FB_FORM_FIELD_X, fieldW=FB_FORM_FIELD_W;
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(FB_FORM_X+8,FB_VIEW_Y,
        FB_FORM_X+FB_FORM_W-13,FB_VIEW_Y+FB_VIEW_H);
    const int ty=r.typeY-formScroll;
    const char* types[]={::psvitaalive::L("FEEDBACK_PROBLEM"),
                         ::psvitaalive::L("FEEDBACK_SUGGESTION")};
    for (int i=0;i<2;++i) {
        const int x=fieldX+i*(fieldW/2+5),w=fieldW/2-5;
        const bool selected=(feedbackSuggestion_==(i==1));
        skin::surface(selected?skin::ui_atlas::ui_button_primary:skin::ui_atlas::ui_button_secondary,
                      x,ty,w,40,selected?ACCENT:SURFACE);
        if (feedbackPanel_==1 && feedbackFocus_==0 && selected)
            skin::focus(x,ty,w,40,BG);
        const int tw=::psvitaalive::ui::uiTextWidth(&font_,.82f,types[i]);
        ::psvitaalive::ui::uiDrawText(&font_,x+(w-tw)/2,ty+27,
            selected?BG:WHITE,.82f,types[i]);
    }

    if (!feedbackAppName_.empty()) {
        const int y=r.appY-formScroll;
skin::surface(skin::ui_atlas::ui_panel,fieldX,y,fieldW,r.appH,SURFACE);
        ::psvitaalive::ui::uiDrawText(&font_,fieldX+14,y+20,ACCENT,.78f,
            ::psvitaalive::L("FEEDBACK_APP_LABEL"));
        int rowY=y+46;
        for (const auto& line : feedbackAppNameLines_) {
            ::psvitaalive::ui::uiDrawText(&font_,fieldX+14,rowY,WHITE,.90f,line.c_str());
            rowY+=25;
        }
        const std::string titleId=std::string(::psvitaalive::L("FEEDBACK_APP_TITLEID"))+
            ": "+(feedbackAppTitleId_.empty()?"—":feedbackAppTitleId_);
        const std::string version=std::string(::psvitaalive::L("FEEDBACK_APP_VERSION"))+
            ": "+(feedbackAppVersion_.empty()?"—":feedbackAppVersion_);
        ::psvitaalive::ui::uiDrawText(&font_,fieldX+14,rowY+2,TEXT,.78f,titleId.c_str());
        ::psvitaalive::ui::uiDrawText(&font_,fieldX+14,rowY+26,TEXT,.78f,version.c_str());
    }

    char count[32];
    ::psvitaalive::ui::uiDrawText(&font_,fieldX,r.titleLabelY-formScroll,WHITE,.85f,
        ::psvitaalive::L("FEEDBACK_TITLE_LABEL"));
    sceClibSnprintf(count,sizeof(count),"%u/64",(unsigned)feedbackTitle_.size());
    ::psvitaalive::ui::uiDrawText(&font_,fieldX+fieldW-62,r.titleLabelY-formScroll,DIM,.75f,count);
    const int titleY=r.titleY-formScroll;
    skin::surface(skin::ui_atlas::ui_input,fieldX,titleY,fieldW,46,SURFACE);
    skin::focus(fieldX,titleY,fieldW,46,feedbackPanel_==1 && feedbackFocus_==1?ACCENT:BORDER);
    // Intersect field and panel to keep both horizontal and vertical clipping.
    if (titleY+43>FB_VIEW_Y && titleY+3<FB_VIEW_Y+FB_VIEW_H) {
        vita2d_set_clip_rectangle(fieldX+12,std::max(FB_VIEW_Y,titleY+3),
            fieldX+fieldW-12,std::min(FB_VIEW_Y+FB_VIEW_H,titleY+43));
        ::psvitaalive::ui::uiDrawText(&font_,fieldX+14,titleY+29,
            feedbackTitle_.empty()?DIM:WHITE,.85f,
            feedbackTitle_.empty()?::psvitaalive::L("FEEDBACK_TITLE_PLACEHOLDER"):
                                   feedbackTitle_.c_str());
    }

    // Reapply the parent's enabled viewport after the title's narrow clip.
    vita2d_set_clip_rectangle(FB_FORM_X+8,FB_VIEW_Y,
        FB_FORM_X+FB_FORM_W-13,FB_VIEW_Y+FB_VIEW_H);
    ::psvitaalive::ui::uiDrawText(&font_,fieldX,r.bodyLabelY-formScroll,WHITE,.85f,
        ::psvitaalive::L("FEEDBACK_BODY_LABEL"));
    sceClibSnprintf(count,sizeof(count),"%u/700",(unsigned)feedbackBody_.size());
    ::psvitaalive::ui::uiDrawText(&font_,fieldX+fieldW-72,r.bodyLabelY-formScroll,DIM,.75f,count);
    const int bodyY=r.bodyY-formScroll;
    skin::surface(skin::ui_atlas::ui_input,fieldX,bodyY,fieldW,FB_BODY_H,SURFACE);
    skin::focus(fieldX,bodyY,fieldW,FB_BODY_H,feedbackPanel_==1 && feedbackFocus_==2?ACCENT:BORDER);
    const int clipTop=std::max(FB_VIEW_Y,bodyY+8);
    const int clipBot=std::min(FB_VIEW_Y+FB_VIEW_H,bodyY+FB_BODY_H-8);
    if (clipBot>clipTop) {
        vita2d_set_clip_rectangle(fieldX+12,clipTop,fieldX+fieldW-24,clipBot);
        if (feedbackBody_.empty()) {
            ::psvitaalive::ui::uiDrawText(&font_,fieldX+16,bodyY+32,DIM,.81f,
                ::psvitaalive::L("FEEDBACK_BODY_PLACEHOLDER"));
        } else {
            int lineY=bodyY+30-feedbackScrollY_;
            for (const auto& line : feedbackWrapped_) {
                if(lineY>clipTop-12 && lineY<clipBot+22)
                    ::psvitaalive::ui::uiDrawText(&font_,fieldX+16,lineY,TEXT,.81f,line.c_str());
                lineY+=27;
            }
        }
    }
    // The inner message clip must not leak into the outer form contents.
    vita2d_set_clip_rectangle(FB_FORM_X+8,FB_VIEW_Y,
        FB_FORM_X+FB_FORM_W-13,FB_VIEW_Y+FB_VIEW_H);
    const int bodyH=static_cast<int>(feedbackWrapped_.size())*27;
    if(bodyH>FB_BODY_TEXT_H && bodyY+FB_BODY_H>FB_VIEW_Y &&
       bodyY<FB_VIEW_Y+FB_VIEW_H) {
        const int trackH=FB_BODY_H-20,thumbH=std::max(20,trackH*FB_BODY_TEXT_H/bodyH);
        const int thumbY=(feedbackScrollY_*(trackH-thumbH))/
            std::max(1,bodyH-FB_BODY_TEXT_H);
        skin::surface(skin::ui_atlas::ui_scroll_track,fieldX+fieldW-13,bodyY+10,4,trackH,BORDER);
        skin::surface(skin::ui_atlas::ui_scroll_thumb,fieldX+fieldW-13,bodyY+10+thumbY,4,thumbH,ACCENT);
    }

    // Keep clipping active around the warning panel at all scroll offsets.
    if (!feedbackNoticeLines_.empty()) {
        const int nY=r.noticeY-formScroll;
skin::surface(skin::ui_atlas::ui_panel,fieldX,nY,fieldW,r.noticeH,SURFACE);
        int lineY=nY+27;
        for(const auto& line:feedbackNoticeLines_){
            ::psvitaalive::ui::uiDrawText(&font_,fieldX+14,lineY,TEXT,.80f,line.c_str());
            lineY+=25;
        }
    }
    // Scrollbars and action buttons are fixed outside the scrolled view.
    vita2d_disable_clipping();

    // Independent scrollbar for each pane; unlike the description scrollbar,
    // these indicate the entire pane's content extent.
    auto drawScrollbar=[&](int x,int scroll,int contentH) {
        const int maxScroll=std::max(0,contentH-FB_VIEW_H);
        if(maxScroll<=0)return;
        const int trackH=FB_VIEW_H-12;
        const int thumbH=std::max(24,(trackH*FB_VIEW_H)/contentH);
        const int safeScroll=std::max(0,std::min(scroll,maxScroll));
        const int thumbY=(safeScroll*(trackH-thumbH))/maxScroll;
        skin::surface(skin::ui_atlas::ui_scroll_track,x,FB_VIEW_Y+6,4,trackH,BORDER);
        skin::surface(skin::ui_atlas::ui_scroll_thumb,x,FB_VIEW_Y+6+thumbY,4,thumbH,ACCENT);
    };
    drawScrollbar(FB_INFO_X+FB_INFO_W-10,infoScroll,feedbackInfoContentH_);
    drawScrollbar(FB_FORM_X+FB_FORM_W-10,formScroll,r.contentH);

    // These controls never scroll out of view.
    const int sendX=FB_FORM_FIELD_X,sendW=284;
    const int cancelX=sendX+sendW+12,cancelW=FB_FORM_FIELD_W-sendW-12;
    skin::surface(feedbackSending_?skin::ui_atlas::ui_button_disabled:skin::ui_atlas::ui_button_secondary,
        sendX,FB_ACTION_Y,sendW,FB_ACTION_H,feedbackPanel_==1 && feedbackFocus_==3?ACCENT:SURFACE2);
    skin::surface(skin::ui_atlas::ui_button_secondary,cancelX,FB_ACTION_Y,cancelW,FB_ACTION_H,
        feedbackPanel_==1 && feedbackFocus_==4?ACCENT:SURFACE2);
    const char* sendLabel=::psvitaalive::L(feedbackSending_?"FEEDBACK_SENDING":"FEEDBACK_SEND");
    const char* cancelLabel=::psvitaalive::L("FEEDBACK_CANCEL");
    ::psvitaalive::ui::uiDrawText(&font_,
        sendX+(sendW-::psvitaalive::ui::uiTextWidth(&font_,.80f,sendLabel))/2,
        FB_ACTION_Y+29,feedbackPanel_==1 && feedbackFocus_==3?BG:WHITE,.80f,sendLabel);
    ::psvitaalive::ui::uiDrawText(&font_,
        cancelX+(cancelW-::psvitaalive::ui::uiTextWidth(&font_,.80f,cancelLabel))/2,
        FB_ACTION_Y+29,feedbackPanel_==1 && feedbackFocus_==4?BG:WHITE,.80f,cancelLabel);
}

int FullCatalogScreen::reportWorkerEntry(SceSize args, void* argp) {
    (void)args;
    FullCatalogScreen* self = *reinterpret_cast<FullCatalogScreen**>(argp);
    if (!self) return 0;
    if(self->feedbackSending_) {
        ::psvitaalive::ManualFeedbackRequest req;
        req.title=self->feedbackTitle_;
        req.body=self->feedbackBody_;
        req.suggestion=self->feedbackSuggestion_;
        req.app.name=self->feedbackAppName_;
        req.app.id=self->feedbackAppId_;
        req.app.titleId=self->feedbackAppTitleId_;
        req.app.version=self->feedbackAppVersion_;
        const auto res=::psvitaalive::sendManualFeedback(req);
        self->reportOk_.store(res.ok);
        sceClibSnprintf(self->reportResultMsg_,sizeof(self->reportResultMsg_),"%s",
                        res.message.c_str());
        self->reportDone_.store(true);
        self->reportBusy_.store(false);
        return 0;
    }
    ::psvitaalive::ErrorReportRequest req;
    req.title = self->reportTitle_;
    req.context = self->reportContext_;
    req.app.name = self->reportAppName_;
    req.app.titleId = self->reportAppTitleId_;
    req.app.version = self->reportAppVersion_;
    req.fileName = self->reportFileName_;
    {
        std::string low = req.title;
        for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (low.find("manual") != std::string::npos)
            req.kind = ::psvitaalive::ErrorReportKind::Manual;
        else if (low.find("install") != std::string::npos)
            req.kind = ::psvitaalive::ErrorReportKind::InstallFailed;
        else if (low.find("download") != std::string::npos)
            req.kind = ::psvitaalive::ErrorReportKind::DownloadFailed;
        else if (low.find("catalog") != std::string::npos)
            req.kind = ::psvitaalive::ErrorReportKind::Catalog;
        else if (low.find("self-update") != std::string::npos || low.find("self update") != std::string::npos)
            req.kind = ::psvitaalive::ErrorReportKind::SelfUpdate;
        else
            req.kind = ::psvitaalive::ErrorReportKind::Other;
    }
    const auto res = ::psvitaalive::sendErrorReport(req);
    self->reportOk_.store(res.ok);
    sceClibSnprintf(self->reportResultMsg_, sizeof(self->reportResultMsg_), "%s",
                    res.message.empty() ? (res.ok ? ::psvitaalive::L(::psvitaalive::TextId::ToastReportSent) : ::psvitaalive::L(::psvitaalive::TextId::ToastReportFailed)) : res.message.c_str());
    self->reportDone_.store(true);
    self->reportBusy_.store(false);
    return 0;
}

void FullCatalogScreen::pollReportWorker() {
    if (!reportDone_.load()) return;
    reportDone_.store(false);
    if (reportThread_ >= 0) {
        sceKernelWaitThreadEnd(reportThread_, nullptr, nullptr);
        sceKernelDeleteThread(reportThread_);
        reportThread_ = -1;
    }
    const bool ok = reportOk_.load();
    if(feedbackSending_) {
        feedbackSending_=false;
        if(ok) closeReportConfirm(); // clears the form only after success
    }
    reportUiState_ = ok ? 2 : 3;
    sceClibSnprintf(reportUiMsg_, sizeof(reportUiMsg_), "%s", reportResultMsg_);
    reportUiUntilMs_ = sceKernelGetProcessTimeWide() / 1000ULL + 3500ULL;
    if (installAllReportSendingIndex_ >= 0) {
        if (ok && installAllReportSendingGeneration_ == installAllReportGeneration_ &&
            installAllPhase_ == InstallAllPhase::Summary &&
            installAllReportSendingIndex_ < (int)installAllResults_.size()) {
            installAllResults_[installAllReportSendingIndex_].reported = true;
        }
        installAllReportSendingIndex_ = -1;
    }
    if(queueReportSendingJob_) {
        if(ok && queueSession_ && queueSession_->find(queueReportSendingJob_))
            queueReportedSteps_.emplace_back(queueReportSendingJob_,queueReportSendingStep_);
        queueReportSendingJob_=0;
    }
    showToast(ok ? (reportResultMsg_[0] ? reportResultMsg_ : ::psvitaalive::L(::psvitaalive::TextId::ToastReportSent))
                 : (reportResultMsg_[0] ? reportResultMsg_ : ::psvitaalive::L(::psvitaalive::TextId::ToastReportFailed)),
              2200);
    diagnostics::log(std::string("[UI] error report finished ok=") + (ok ? "1" : "0") +
                     " msg=" + reportResultMsg_);
}

void FullCatalogScreen::trySendErrorReport(const std::string& title, const std::string& context,
                                           const ReportTargetOverrides* target, bool asyncOnly) {
    if (reportUiState_ == 1 || reportBusy_.load()) return;
    if (reportThread_ >= 0) return;

    // Hard block: user-fixable space / offline errors must never hit Discord.
    // Covers install overlay Report, SQUARE shortcut, and footer Report chip.
    {
        // Preserve the original guard for all existing report entry points.
        // Only summary reports have a complete, immutable per-step context,
        // and must not inherit the LAST step's unrelated progress message.
        const bool useLiveProgress = target == nullptr;
        const bool spaceBlocked = (useLiveProgress && installProgressStage_ == "Space")
            || (useLiveProgress && isInsufficientSpaceError(installProgressMessage_))
            || isInsufficientSpaceError(context)
            || isInsufficientSpaceError(title);
        const bool otherNonReportable =
            (useLiveProgress && isNonReportableInstallError(installProgressMessage_))
            || isNonReportableInstallError(context)
            || isNonReportableInstallError(title);
        if (spaceBlocked || otherNonReportable) {
            diagnostics::log(std::string("[UI] error report blocked (non-reportable")
                             + (spaceBlocked ? ": space" : ": offline/network")
                             + "): " + title);
            if (spaceBlocked)
                showToast(::psvitaalive::L(::psvitaalive::TextId::FreeSpaceHint1), 2200);
            return;
        }
    }

    reportTitle_ = title;
    reportContext_ = context;
    reportAppName_.clear();
    reportAppTitleId_.clear();
    reportAppVersion_.clear();
    reportFileName_.clear();
    // Prefer current catalog selection + any install result titleId.
    {
        const int si = selectedIndex();
        if (si >= 0 && si < (int)catalogView().size()) {
            const CatalogItem& it = catalogView()[si];
            reportAppName_ = it.name;
            reportAppTitleId_ = it.titleId;
            reportAppVersion_ = it.version;
        }
        if (reportAppTitleId_.empty() && !installResultTitleId_.empty())
            reportAppTitleId_ = installResultTitleId_;
        if (!installProgressFile_.empty())
            reportFileName_ = installProgressFile_;
    }
    // Install All summary reports target the immutable batch, not a possibly
    // changed selected catalog card or the final step's stale progress fields.
    if(target) {
        reportAppName_ = target->appName;
        reportAppTitleId_ = target->titleId;
        reportAppVersion_ = target->version;
        reportFileName_ = target->fileName;
    }
    reportUiState_ = 1;
    reportUiUntilMs_ = 0;
    reportDone_.store(false);
    reportOk_.store(false);
    reportResultMsg_[0] = 0;
    sceClibSnprintf(reportUiMsg_, sizeof(reportUiMsg_), "Sending...");
    diagnostics::log("[UI] error report requested: " + title);

    reportBusy_.store(true);
    reportThread_ = sceKernelCreateThread("PSVA_Report", reportWorkerEntry, 0x10000100, 0x10000, 0, 0, nullptr);
    if (reportThread_ < 0) {
        reportBusy_.store(false);
        reportUiState_ = 0;
        if(asyncOnly) {
            showToast(::psvitaalive::L(::psvitaalive::TextId::ToastReportFailedStart),1800);
            return;
        }
        // Fallback: synchronous send
        ::psvitaalive::ErrorReportRequest req;
        req.title = reportTitle_;
        req.context = reportContext_;
        req.app.name = reportAppName_;
        req.app.titleId = reportAppTitleId_;
        req.app.version = reportAppVersion_;
        req.fileName = reportFileName_;
        {
            std::string low = req.title;
            for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (low.find("manual") != std::string::npos)
                req.kind = ::psvitaalive::ErrorReportKind::Manual;
            else if (low.find("install") != std::string::npos)
                req.kind = ::psvitaalive::ErrorReportKind::InstallFailed;
            else if (low.find("download") != std::string::npos)
                req.kind = ::psvitaalive::ErrorReportKind::DownloadFailed;
            else if (low.find("catalog") != std::string::npos)
                req.kind = ::psvitaalive::ErrorReportKind::Catalog;
            else if (low.find("self-update") != std::string::npos || low.find("self update") != std::string::npos)
                req.kind = ::psvitaalive::ErrorReportKind::SelfUpdate;
            else
                req.kind = ::psvitaalive::ErrorReportKind::Other;
        }
        const auto res = ::psvitaalive::sendErrorReport(req);
        reportUiState_ = res.ok ? 2 : 3;
        reportUiUntilMs_ = sceKernelGetProcessTimeWide() / 1000ULL + 3500ULL;
        showToast(res.ok ? ::psvitaalive::L(::psvitaalive::TextId::ToastReportSent) : (res.message.empty() ? ::psvitaalive::L(::psvitaalive::TextId::ToastReportFailed) : res.message), 2200);
        return;
    }
    FullCatalogScreen* self = this;
    if (sceKernelStartThread(reportThread_, sizeof(self), &self) < 0) {
        sceKernelDeleteThread(reportThread_);
        reportThread_ = -1;
        reportBusy_.store(false);
        reportUiState_ = 0;
        showToast(::psvitaalive::L(::psvitaalive::TextId::ToastReportFailedStart), 1800);
    }
}


void FullCatalogScreen::setInstallCallbacks(InstallRequestFn r,InstallStatusFn s){installRequest_=std::move(r);installStatusText_=std::move(s);}void FullCatalogScreen::setInstallCancelCallback(InstallCancelFn c){installCancel_=std::move(c);}void FullCatalogScreen::setInstallAcknowledgeCallback(InstallAcknowledgeFn c){installAcknowledge_=std::move(c);}void FullCatalogScreen::setCatalogChangeCallback(CatalogChangeFn c){catalogChange_=std::move(c);}void FullCatalogScreen::setSearchCallback(SearchRequestFn c){searchRequest_=std::move(c);}void FullCatalogScreen::setLinkActionCallback(LinkActionFn c){linkAction_=std::move(c);}void FullCatalogScreen::setImageCache(ImageCache*c){imageCache_=c;}
void FullCatalogScreen::completeSearch(const std::string& query){
    applySearch(query);
}
void FullCatalogScreen::openSearchKeyboard(const std::string& query){
    if(keyboard_.open(query, ::psvitaalive::L("KEYBOARD_SEARCH_TITLE")))
        diagnostics::log("[Keyboard] vita2d search opened");
}
bool FullCatalogScreen::promptTextBlocking(const std::string& initial,
                                           const std::string& title, std::string& output){
    if(!keyboard_.open(initial, title)) return false;
    // Used only by ZIP custom destination. UI thread owns the prompt.
    while(keyboard_.active()){
        keyboard_.update();
        draw();
        sceKernelDelayThread(16 * 1000);
    }
    std::string result;
    bool accepted=false;
    if(!keyboard_.takeResult(result, accepted)||!accepted) return false;
    output=result;
    return true;
}

void FullCatalogScreen::beginCatalogLoadMeasurement(uint64_t beganUs) {
#if PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS
    catalogLoadBeganUs_ = beganUs ? beganUs : sceKernelGetProcessTimeWide();
    catalogLoadPreviousFrameUs_ = catalogLoadWorstFrameUs_ = 0;
    catalogLoadGridDrawn_ = catalogLoadCoverDrawn_ = catalogLoadGridThisFrame_ = catalogLoadCoverThisFrame_ = false;
#else
    (void)beganUs;
#endif
}

#if PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS
void FullCatalogScreen::reportCatalogLoadPresentation() {
    if (!catalogLoadBeganUs_) return;
    const auto time = sceKernelGetProcessTimeWide();
    const bool unobscured = !catalogLoading_ && !startupCatalogInputPending_ &&
        catalogSplashAlpha_ <= 0.01f && !panelRevealActive() && !installProgressActive_ &&
        !newsVisible_ && !themeSetupVisible_ &&
        !essentialPluginsModal_ && !pspSetupModal_ && !pluginRebootModal_ &&
        !pluginChoiceModal_ && !filterModalOpen_ && !archiveWarningVisible_ &&
        !reportConfirmVisible_ && !dataRequestConfirmVisible_ && !webQrVisible_ &&
        !admissionSpaceNotice_.visible && !keyboard_.active() &&
        installAllPhase_ == InstallAllPhase::Hidden;
    const bool grid = !catalogLoadGridDrawn_ && unobscured && catalogLoadGridThisFrame_;
    const bool cover = !catalogLoadCoverDrawn_ && unobscured && catalogLoadCoverThisFrame_;
    if (catalogLoadPreviousFrameUs_)
        catalogLoadWorstFrameUs_ = std::max(catalogLoadWorstFrameUs_, time - catalogLoadPreviousFrameUs_);
    const bool timeout = time - catalogLoadBeganUs_ >= 12000000ULL;
    if (!grid && !cover && !timeout && catalogError_.empty()) return;
    const char* stage = grid && cover ? "grid_and_cover_presented" : grid ? "grid_presented" :
        cover ? "cover_presented" : !catalogError_.empty() ? "catalog_failed" :
        catalogLoadGridDrawn_ ? "cover_timeout" : "grid_timeout";
    diagnostics::log(std::string("[CatalogOpen] phase=") + stage +
        " catalog=" + catalogName(state_.catalog) +
        " ms=" + std::to_string((time - catalogLoadBeganUs_) / 1000ULL) +
        " worst_frame_ms=" + std::to_string(catalogLoadWorstFrameUs_ / 1000ULL));
    catalogLoadGridDrawn_ |= grid;
    catalogLoadCoverDrawn_ |= cover;
    if (timeout || !catalogError_.empty() || (catalogLoadGridDrawn_ && catalogLoadCoverDrawn_))
        catalogLoadBeganUs_ = 0;
}
#endif

void FullCatalogScreen::setCatalogItems(std::vector<CatalogItem>items){
    const uint64_t traceBegin=psvitaalive::catalog_trace::nowUs();
    PSVA_TRACE_EVENT("ui_set_items_begin",
        "items="+std::to_string(items.size()));
    // Textures for the previous tab may still be draining; only schedule free if needed.
    releaseTextures();
    const uint64_t released=psvitaalive::catalog_trace::nowUs();
    PSVA_TRACE_DURATION("ui_release_textures",traceBegin);
    installStatusCache_.clear();
    detailGameFilesCheckMs_ = 0;
    resetUpdateScan(true);
    allItems_=std::move(items);
    if(queueVisible_ && queueHistoryMode())refreshQueueHistoryIcons();
    sortCatalogOrder();
    const uint64_t sorted=psvitaalive::catalog_trace::nowUs();
    PSVA_TRACE_DURATION("ui_sort_items",released,
        "items="+std::to_string(allItems_.size()));
    items_.clear();
    applySearch(searchQuery_);
    PSVA_TRACE_DURATION("ui_apply_search",sorted);
    visualCatalogScroll_=0.f;
    visualDetailScroll_=0.f;
    visualFocusIndex_=0.f;
    detailCrossfade_=1.f;
    detailCrossfadeFrom_=-1;
    contentFade_=0.4f;
    catalogLoading_=false;
    catalogError_.clear();
    // Give the catalog/UI time to settle before any ux0:app probes begin.
    installStatusWarmupUntilMs_ = sceKernelGetProcessTimeWide() / 1000ULL + 1500ULL;
    // Instant memory-cache hits clear loading quickly; keep debounce so spam L/R cannot thrash.
    if(catalogSwitchCooldownFrames_<CATALOG_SWITCH_COOLDOWN_FRAMES/2)
        catalogSwitchCooldownFrames_=CATALOG_SWITCH_COOLDOWN_FRAMES/2;
    catalogHandoffAtUs_=sceKernelGetProcessTimeWide();
    lastCatalogSwitchMs_=catalogHandoffAtUs_/1000ULL;
    PSVA_TRACE_DURATION("ui_set_items_complete",traceBegin,
        "items="+std::to_string(allItems_.size()));
}

void FullCatalogScreen::refreshCatalogItems(std::vector<CatalogItem> items) {
    const uint64_t t=psvitaalive::catalog_trace::nowUs();
    const auto& oldView=catalogView();
    const int oldIndex=selectedIndex();
    std::string selectedId, selectedTitleId;
    if(oldIndex>=0){
        selectedId=oldView[(size_t)oldIndex].id;
        selectedTitleId=oldView[(size_t)oldIndex].titleId;
    }
    const int oldScroll=state_.catalogScrollRow;
    const int oldDetailScroll=state_.detailScroll;
    const int oldLinkFocus=state_.linkFocus;
    const bool oldLinkNavigation=state_.linkNavigation;
    detailGameFilesCheckMs_ = 0;
    // Existing GPU textures stay cached: identical URLs remain visible.
    // prepareVisibleTextures() evicts textures that become off-screen.
    resetUpdateScan(true);
    // Preserve one old snapshot without synchronously walking its strings in
    // the swap frame. A second immediate publication still has a bounded slot.
    retiredCatalogItems_ = std::move(allItems_);
    retiredFilteredItems_ = std::move(items_);
    allItems_ = std::move(items);
    if(queueVisible_ && queueHistoryMode())refreshQueueHistoryIcons();
    sortCatalogOrder();
    rebuildFilteredItems(); // unlike applySearch(), does not reset focus/scroll
    const auto& newView=catalogView();
    int found=-1;
    for(size_t i=0;i<newView.size();++i){
        const auto& app=newView[i];
        if((!selectedId.empty() && app.id==selectedId) ||
           (selectedId.empty() && !selectedTitleId.empty() && app.titleId==selectedTitleId)){
            found=(int)i;
            break;
        }
    }
    if(found>=0)state_.focusIndex=found;
    else{
        clampCatalogFocus();
        // A removed application cannot remain open in the detail view.
        if(state_.mode!=UiMode::FULL_CATALOG){
            state_.mode=UiMode::FULL_CATALOG;
            state_.linkNavigation=false;
            state_.linkFocus=-1;
            state_.detailScroll=0;
        }
    }
    state_.catalogScrollRow=oldScroll;
    clampCatalogScroll();
    visualCatalogScroll_=catalogScrollTarget();
    visualFocusIndex_=(float)state_.focusIndex;
    if(found>=0){
        state_.detailScroll=oldDetailScroll;
        state_.linkFocus=oldLinkFocus;
        state_.linkNavigation=oldLinkNavigation;
    }
    installStatusCache_.clear(); // versions might have changed
    installStatusWarmupUntilMs_=sceKernelGetProcessTimeWide()/1000ULL+1500ULL;
    catalogLoading_=false;
    catalogError_.clear();
    catalogHandoffAtUs_ = psvitaalive::catalog_trace::nowUs();
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    diagnostics::log(std::string("[CatalogPerf] ui_refresh items=") + std::to_string(allItems_.size()) +
        " ms=" + std::to_string((psvitaalive::catalog_trace::nowUs()-t)/1000ULL));
#endif
    PSVA_TRACE_DURATION("ui_refresh_preserve_state",t,
        "items="+std::to_string(allItems_.size())+
        " selected_found="+std::to_string(found>=0?1:0));
}

void FullCatalogScreen::setActiveCatalog(CatalogType c){
    // Textures usually already released in changeCatalog; release again only if any remain.
    if(!textures_.empty() || !deferredFreeTextures_.empty()){
        releaseTextures();
    }
    state_.catalog=c;
    navigationFocus_.catalog();
    // Check removable media / external installers after switching catalogs.
    invalidateInstallStatus("");
    installStatusWarmupUntilMs_ = sceKernelGetProcessTimeWide() / 1000ULL + 1500ULL;
    searchQuery_.clear();
    filterMode_ = ContentFilter::All;
    catalogOrder_=pendingCatalogOrder_=CatalogOrder::Default;catalogRankingRequested_=false;
    filterCategory_ = "";
    closeFilterMenu();
    items_.clear(); // browse via allItems_ (catalogView) — no duplicate
    state_.focusIndex=0;
    state_.catalogScrollRow=0;
    state_.detailScroll=0;
    visualCatalogScroll_=0.f;
    visualDetailScroll_=0.f;
    contentFade_=0.45f;
    
    state_.linkFocus=-1;
    state_.linkNavigation=false;
}
void FullCatalogScreen::setCatalogSyncProgress(bool active, float progress, bool indeterminate) {
    catalogSyncActive_ = active;
    catalogSyncIndeterminate_ = active && indeterminate;
    catalogSyncProgress_ = std::max(0.f, std::min(1.f, progress));
}
void FullCatalogScreen::setCatalogLoading(bool l,const std::string&lab,uint64_t cur,uint64_t tot,const std::string&msg){
    if(catalogLoading_ != l) {
        PSVA_TRACE_EVENT("ui_loading_toggle",
            std::string("loading=")+(l?"1":"0")+" label="+lab);
    }
    if (l) {
        catalogLoading_ = true;
        catalogSplashAlpha_ = 1.f;
        catalogError_.clear();
    } else {
        catalogLoading_ = false;
        // Keep splash visible until fade-out completes in updateAnimations / drawLoadingOverlay
        if (catalogSplashAlpha_ < 0.05f) catalogSplashAlpha_ = 0.f;
    }
    catalogLoadingLabel_=lab;
    catalogLoadingCurrent_=cur;
    catalogLoadingTotal_=tot;
    catalogLoadingMessage_=msg;
}void FullCatalogScreen::setCatalogError(const std::string&e){catalogLoading_=false;catalogError_=e;}void FullCatalogScreen::setInstallProgress(
    bool active,
    uint64_t current,
    uint64_t total,
    uint64_t bytesPerSecond,
    const std::string& stage,
    const std::string& fileName,
    const std::string& message,
    int outcome,
    bool liveAreaOk,
    const std::string& installPath,
    const std::string& titleId,
    uint64_t resultAutoCloseRemainingMs,
    bool needsReboot,
    bool zipRecoveryAvailable,
    const std::string& zipRecoveryPath,
    const std::string& zipRecoveryExtractPath,
    bool zipRecoveryMayBeCorrupt,
    bool archiveSourceUnavailable,
    bool pauseSupported)
{
    // Keep the catalog behind a result dialog stable until it closes.
    // A terminal installer status may be polled for hundreds of UI frames.
    const bool newTerminalResult = active && (outcome == 1 || outcome == 2) &&
        (!installProgressActive_ || installOutcome_ != outcome || installResultTitleId_ != titleId);
    if (newTerminalResult && !titleId.empty() &&
        std::find(pendingInstallStatusRefreshIds_.begin(),
                  pendingInstallStatusRefreshIds_.end(), titleId) ==
                  pendingInstallStatusRefreshIds_.end()) {
        pendingInstallStatusRefreshIds_.push_back(titleId);
    }
    // Adrenaline ISO/PBP/PKG installs often have no dispatcher Title ID.
    // Refresh the cached mount index once the result is dismissed.
    if (newTerminalResult && outcome == 1 &&
        (state_.catalog == CatalogType::PspGames ||
         state_.catalog == CatalogType::Ps1Games))
        pendingGameInstallRefresh_ = true;
    if (!active && installProgressActive_ && installAllPhase_ != InstallAllPhase::Running)
        clearInstallDisplayItem();
    installProgressActive_ = active;
    installPauseSupported_ = active && pauseSupported && outcome == 0;
    if (needsReboot && outcome == 1) {
        if (essentialInstallRunning_) {
            // Sequential essential-plugin installs keep their existing reboot flow.
            essentialPluginsTryAdvanceFromProgress(outcome);
        } else if (installAllPhase_ != InstallAllPhase::Running &&
                   installAllPhase_ != InstallAllPhase::Summary) {
            // Individual plugin install: reboot as before. Install All must wait
            // for its entire queue AND for the final result to be acknowledged.
            pluginRebootModal_ = true;
        }
    }
    installProgressCurrent_ = current;
    installProgressTotal_ = total;
    installProgressSpeed_ = bytesPerSecond;
    if ((!installProgressActive_ || stage != installProgressStage_) && active)
        installPhaseStartedUs_ = sceKernelGetProcessTimeWide();
    if (!active) installPhaseStartedUs_ = 0;

    // Classify only when a terminal failure changes, not on every UI frame.
    if (active && outcome == 2 &&
        (installOutcome_ != 2 || installProgressMessage_ != message ||
         installProgressStage_ != stage)) {
        installFailureKind_ = classifyInstallFailure(message, stage);
        // Link ready means the console obtained a network connection; it
        // does NOT prove that Internet access or this source is available.
        installFailureNetworkLinked_ = queryLinkConnectivity() == LinkConnectivity::Ready;
    } else if (!active || outcome == 0) {
        installFailureKind_ = InstallFailureKind::Other;
        installFailureNetworkLinked_ = false;
    }
    installProgressStage_ = stage;
    installProgressFile_ = fileName;
    installProgressMessage_ = message;
    installResultAutoCloseMs_ = resultAutoCloseRemainingMs;
    installArchiveSourceUnavailable_ = archiveSourceUnavailable && active && outcome == 2;

    if (outcome != 0 && outcome != installOutcome_) savedZipProbeAtUs_ = 0;
    const bool pluginFinishedNow = active && outcome == 1 && installOutcome_ != 1 && needsReboot;
    installOutcome_ = outcome;
    // Update the cached badges only on a completed plugin job, never per frame.
    if (pluginFinishedNow) refreshDetailPluginStatus();
    installLiveAreaOk_ = liveAreaOk;
    // Idle installer frames must not restart the independent deletion timer.
    if (!installedDataProtected_ && !(storageWorker_>=0 && storageAction_!=-1) &&
        gProtectionPhase!=ProtectionPhase::Deleting)
        protectionUpdateForJob(active, outcome, stage);
    installResultPath_ = installPath;
    installResultTitleId_ = titleId;
    installZipRecoveryAvailable_ = zipRecoveryAvailable;
    installZipRecoveryPath_ = zipRecoveryPath;
    installZipRecoveryExtractPath_ = zipRecoveryExtractPath;
    installZipRecoveryMayBeCorrupt_ = zipRecoveryMayBeCorrupt;
    // Re-probe installed badges only once the result overlay has closed.
    // Rebuilding an Updates filter on every Completed frame causes flicker.
    if (!active && (pendingGameInstallRefresh_ ||
                    !pendingInstallStatusRefreshIds_.empty())) {
        if (pendingGameInstallRefresh_)
            installedGameIndex().invalidate();
        pendingGameInstallRefresh_ = false;
        for (const std::string& completedTitleId : pendingInstallStatusRefreshIds_)
            invalidateInstallStatus(completedTitleId);
        pendingInstallStatusRefreshIds_.clear();
        if (isInstallStateFilter()) rebuildFilteredItems();
    }

    // Install All records every terminal outcome; recoverable ZIP failures pause the queue.
    installAllTryAdvanceFromProgress(outcome, needsReboot);
    if (essentialInstallRunning_ && outcome != 1) {
        essentialPluginsTryAdvanceFromProgress(outcome);
    }
    updateMediaTextureSuspension();
}
bool FullCatalogScreen::init(){
    vita2d_init_advanced(skin::framePoolBytes);
    vita2d_set_clear_color(BG);
    ::psvitaalive::ui::setUiFontScalePercent(settingsEdit_.uiFontScalePct);
    detailWrapCache_.clear();
    font_ = ::psvitaalive::ui::loadUiFont(settingsEdit_.uiFontStyle, settingsEdit_.uiFontFile);
    if(!font_) font_=::psvitaalive::ui::loadDefaultUiFont();
    if(!font_)return false;
    diagnostics::log(skin::load() ? "[UI] skin loaded: 125 sprites, 1572864 nominal bytes" : "[UI] skin unavailable: using legacy rendering");
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    // Optional full-screen catalog splash (bundled in VPK as ui/catalog_loading.png)
    catalogLoadingTex_ = vita2d_load_PNG_file("app0:ui/catalog_loading.png");
    if (!catalogLoadingTex_) {
        catalogLoadingTex_ = vita2d_load_PNG_file("app0:ui/catalog_loading.PNG");
    }
    if (catalogLoadingTex_) {
        diagnostics::log("[UI] catalog_loading.png loaded");
    } else {
        diagnostics::log("[UI] catalog_loading.png not found (fallback overlay)");
    }
    catalogLoadingMonoTex_ = vita2d_load_PNG_file("app0:ui/catalog_loading_mono.png");
    if (catalogLoadingMonoTex_) {
        diagnostics::log("[UI] catalog_loading_mono.png loaded");
    } else {
        diagnostics::log("[UI] catalog_loading_mono.png not found (tint fallback to color art)");
    }
    headerLogoTex_ = vita2d_load_PNG_file("app0:ui/PSVitaAlive_Store_logo_text.png");
    if (!headerLogoTex_) {
        headerLogoTex_ = vita2d_load_PNG_file("app0:ui/logo.png");
    }
    if (headerLogoTex_) {
        diagnostics::log("[UI] header logo loaded");
    } else {
        diagnostics::log("[UI] header logo not found (text fallback)");
    }
    headerLogoMonoTex_ = vita2d_load_PNG_file("app0:ui/PSVitaAlive_Store_logo_text_mono.png");
    if (headerLogoMonoTex_) {
        diagnostics::log("[UI] header logo mono loaded");
    } else {
        diagnostics::log("[UI] header logo mono not found (tint fallback to color art)");
    }
    if(::psvitaalive::CommunityPreview::accountBetaAvailable())
        headerAccountTex_=vita2d_load_PNG_file("app0:ui/account-avatar.png");
    state_=UiState{};
    startUx0SnapshotWorker();
    startAsyncInstallProbe();
    ready_=true;
    diagnostics::log("[UI] initialized");
    return true;
}void FullCatalogScreen::scheduleTextureFree(vita2d_texture* texture){
    if(!texture)return;
    deferredFreeTextures_.push_back(texture);
}
void FullCatalogScreen::flushDeferredTextureFrees(){
    if(deferredFreeTextures_.empty())return;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    static uint64_t lastLog=0;
    QueueUiSpan perf("gpu_free",lastLog);
#endif
    // Previous frame has been presented; safe to return memory to vita2d.
    // Cap per frame so spam L/R cannot free dozens of textures in one shot (Vita3K crash).
    vita2d_wait_rendering_done();
    // The GPU is already idle here, so recycling is free of additional waits.
    skin::recycleAfterIdle();
    size_t n=0;
    while(!deferredFreeTextures_.empty() && n<MAX_DEFERRED_FREES_PER_FRAME){
        vita2d_texture* t=deferredFreeTextures_.front();
        deferredFreeTextures_.erase(deferredFreeTextures_.begin());
        if(t)vita2d_free_texture(t);
        ++n;
    }
}
void FullCatalogScreen::clearInstallDisplayItem() {
    if (installDisplayTexture_) scheduleTextureFree(installDisplayTexture_);
    installDisplayTexture_ = nullptr;
    installDisplayName_.clear();
    installDisplayId_.clear();
    installDisplayUrl_.clear();
    installResultSpaceWeb_={};
}
void FullCatalogScreen::setInstallDisplayItem(const CatalogItem& item) {
    const std::string& url = item.icon.empty() ? item.cover : item.icon;
    if (item.id == installDisplayId_ && url == installDisplayUrl_ && installDisplayTexture_) {
        installDisplayName_ = item.name;
        installResultSpaceWeb_=makeSpaceWarningWebTarget(state_.catalog,item);
        return;
    }
    clearInstallDisplayItem();
    installResultSpaceWeb_=makeSpaceWarningWebTarget(state_.catalog,item);
    installDisplayName_ = item.name;
    installDisplayId_ = item.id;
    installDisplayUrl_ = url;
    if (!imageCache_ || url.empty()) return;
    const auto path = imageCache_->pathFor(url, "app");
    if (path.empty()) return;
    // Transfer ownership of a single already-resident texture before heavy-work
    // suspension releases the rest of the catalog. No new network request.
    auto it = textures_.find(path);
    if (it != textures_.end() && it->second) {
        installDisplayTexture_ = it->second;
        textures_.erase(it);
        textureOrder_.erase(std::remove(textureOrder_.begin(), textureOrder_.end(), path), textureOrder_.end());
        return;
    }
    // If the icon is not resident, only decode a completed local cache file.
    // No network request, and no additional full-catalog texture residency.
    if (!imageCache_->isReady(path) || imageCache_->isFailed(path)) return;
    SceIoStat st{};
    if (sceIoGetstat(path.c_str(), &st) < 0 || st.st_size <= 0 || st.st_size > 512*1024) return;
    const char* e = extOf(path);
    auto* t = (std::strcmp(e, ".jpg")==0 || std::strcmp(e, ".jpeg")==0)
        ? vita2d_load_JPEG_file(path.c_str()) : vita2d_load_PNG_file(path.c_str());
    if (t && (vita2d_texture_get_width(t)>128 || vita2d_texture_get_height(t)>128)) {
        vita2d_free_texture(t);
        t = nullptr;
    }
    installDisplayTexture_ = t;
}
void FullCatalogScreen::prepareForHeavyWork(){
    // Called on the UI thread before starting a transfer, never by an install worker.
    // This includes icon, cover and screenshot GPU textures, but not on-disk files.
    if(mediaTexturesSuspended_)return;
    // Give installs the same memory budget as before soft-refresh retirement.
    std::vector<CatalogItem>().swap(retiredCatalogItems_);
    std::vector<CatalogItem>().swap(retiredFilteredItems_);
    mediaTexturesSuspended_=true;
    const size_t resident=textures_.size();
    const size_t deferred=deferredFreeTextures_.size();
    releaseTextures(); // Wait for outstanding rendering and drain all deferred GPU frees.
    if(imageCache_)imageCache_->cancelAll(); // Stop only image fetches, not the user's installer.
    char msg[180];
    sceClibSnprintf(msg,sizeof(msg),
        "[UI] catalog media suspended released_textures=%u deferred_before=%u",
        (unsigned)resident,(unsigned)deferred);
    diagnostics::log(msg);
}
void FullCatalogScreen::updateMediaTextureSuspension(){
    // Keep memory free across Install All / plugin steps and during self-update.
    const bool busy=(installProgressActive_&&installOutcome_==0)
        ||selfUpdateBusy_.load()
        ||installAllPhase_==InstallAllPhase::Running
        ||essentialInstallRunning_;
    if(busy){
        prepareForHeavyWork();
    }else if(mediaTexturesSuspended_){
        mediaTexturesSuspended_=false;
        diagnostics::log("[UI] catalog media resumed (lazy on-demand textures)");
    }
}
void FullCatalogScreen::releaseTextures(){
    if(textures_.empty()){
        textureOrder_.clear();
    } else {
        for(auto& e:textures_){
            if(e.second){
                scheduleTextureFree(e.second);
                e.second=nullptr;
            }
        }
        textures_.clear();
        textureOrder_.clear();
    }
    // Catalog switches free many textures at once — drain immediately after GPU
    // wait so the next catalog does not pile deferred frees / UAF under load.
    if(!deferredFreeTextures_.empty()){
        vita2d_wait_rendering_done();
        while(!deferredFreeTextures_.empty()){
            vita2d_texture* t=deferredFreeTextures_.front();
            deferredFreeTextures_.erase(deferredFreeTextures_.begin());
            if(t)vita2d_free_texture(t);
        }
    }
}
void FullCatalogScreen::releaseScreenshotTextures(){
    bool any=false;
    for(const auto& kv:textures_){
        if(kv.first.find("/shot_")!=std::string::npos){any=true;break;}
    }
    if(!any)return;
    for(auto i=textures_.begin();i!=textures_.end();){
        if(i->first.find("/shot_")!=std::string::npos){
            scheduleTextureFree(i->second);
            i=textures_.erase(i);
        }else ++i;
    }
    textureOrder_.erase(std::remove_if(textureOrder_.begin(),textureOrder_.end(),[](const std::string& p){
        return p.find("/shot_")!=std::string::npos;
    }),textureOrder_.end());
}
void FullCatalogScreen::releaseTexturesNotIn(const std::unordered_set<std::string>& keep){
    // App/icon textures intentionally survive outside the viewport and are evicted only by
    // evictTextureIfNeeded("app") at MAX_APP_TEXTURES. This avoids free/decode churn when
    // reversing direction. Screenshots remain aggressive because they are much larger.
    bool any=false;
    for(const auto& kv:textures_){
        if(kv.first.find("/shot_")!=std::string::npos&&keep.find(kv.first)==keep.end()){any=true;break;}
    }
    if(!any)return;
    for(auto i=textures_.begin();i!=textures_.end();){
        const bool screenshot=i->first.find("/shot_")!=std::string::npos;
        if(screenshot&&keep.find(i->first)==keep.end()){
            scheduleTextureFree(i->second);
            i=textures_.erase(i);
        }else ++i;
    }
    textureOrder_.erase(std::remove_if(textureOrder_.begin(),textureOrder_.end(),[&](const std::string& p){
        return p.find("/shot_")!=std::string::npos&&keep.find(p)==keep.end();
    }),textureOrder_.end());
}
void FullCatalogScreen::touchTexture(const std::string& p){
    auto i=std::find(textureOrder_.begin(),textureOrder_.end(),p);
    if(i!=textureOrder_.end())textureOrder_.erase(i);
    textureOrder_.push_back(p);
}
void FullCatalogScreen::evictTextureIfNeeded(const std::string& ns){
    const size_t lim=(ns=="shot")?(queueProtected_?2:MAX_SCREENSHOT_TEXTURES):(queueProtected_?9:MAX_APP_TEXTURES);
    const char* marker=(ns=="shot")?"/shot_":"/app_";
    size_t c=0;
    for(const auto& p:textureOrder_)if(p.find(marker)!=std::string::npos)++c;
    while(c>=lim){
        bool removed=false;
        for(auto i=textureOrder_.begin();i!=textureOrder_.end();++i){
            if(i->find(marker)==std::string::npos)continue;
            auto t=textures_.find(*i);
            if(t!=textures_.end()){
                scheduleTextureFree(t->second);
                textures_.erase(t);
            }
            textureOrder_.erase(i);
            --c;
            removed=true;
            break;
        }
        if(!removed)break;
    }
}
void FullCatalogScreen::requestUx0SpaceRefresh() {
    signalUx0SnapshotRefresh();
}


// Lightweight, deduplicated view of known Homebrew measurements.
 // No recursive walks here. App/data presence comes from freshly checked
 // Title IDs and catalog-owned paths; cached bytes remain historical.
static void applyInstalledStorageSummary(
    ::psvitaalive::storage::UsageSnapshot& usage,
    const ::psvitaalive::storage::InstalledDataSnapshot& installed) {
    using ::psvitaalive::storage::InstalledDataManager;
    usage.installedBytes = InstalledDataManager::knownExternalBytes(installed) +
                           InstalledDataManager::knownPackageBytes(installed);
    usage.installedFound = false;
    usage.installedPartial = !installed.complete;
    usage.installedHistorical = false;
    for (const auto& app : installed.apps) {
        if (app.packagePresent) {
            usage.installedFound = true;
            if (!app.packageSizeKnown) usage.installedPartial = true;
            if (app.packageSizeCached) usage.installedHistorical = true;
        }
        for (const auto& path : app.paths) {
            if (!path.exists) continue;
            usage.installedFound = true;
            if (!path.sizeKnown) usage.installedPartial = true;
            if (path.sizeCached) usage.installedHistorical = true;
        }
    }
}

int FullCatalogScreen::spaceWarningMode() const {
    if(admissionSpaceNotice_.visible) return 1;
    if(installAllPhase_==InstallAllPhase::SpaceWarning) return 2;
    if(installProgressActive_ && installOutcome_==2 &&
       installFailureKind_==InstallFailureKind::Space && !installZipRecoveryAvailable_ &&
       !installArchiveSourceUnavailable_ && installAllPhase_==InstallAllPhase::Hidden &&
       !essentialInstallRunning_ && !essentialPluginsModal_) return 3;
    return 0;
}
bool FullCatalogScreen::spaceWarningStorageAvailable() const {
    const int mode=spaceWarningMode();
    return mode && !(mode==2 && installAllSpaceProbeFailed_) &&
        !queueProtected_ && !queueReport_ && !(queueSession_ && queueSession_->protectedSession()) &&
        !selfUpdateBusy_.load() && !storageVisible_ && !installedDataVisible_ &&
        storageWorker_<0 && installedDataWorker_<0 && storageInstallerBusy_ && !storageInstallerBusy_();
}
FullCatalogScreen::SpaceWarningWebTarget FullCatalogScreen::makeSpaceWarningWebTarget(
    CatalogType catalog,const CatalogItem& item) const {
    SpaceWarningWebTarget target;
    if(webPageUrl(catalog,item).empty())return target;
    target.catalog=catalog;
    target.item.id=item.id;
    target.item.titleId=item.titleId;
    target.item.linkDetails=item.linkDetails;
    target.available=true;
    return target;
}
const FullCatalogScreen::SpaceWarningWebTarget* FullCatalogScreen::spaceWarningWebTarget() const {
    if(queueProtected_ || queueReport_ || queueVisible_ ||
       (queueSession_ && queueSession_->protectedSession()) || selfUpdateBusy_.load())return nullptr;
    const int mode=spaceWarningMode();
    const SpaceWarningWebTarget* target=mode==1?&admissionSpaceWeb_:
        mode==2?&installAllSpaceWeb_:mode==3?&installResultSpaceWeb_:nullptr;
    return target && target->available?target:nullptr;
}
void FullCatalogScreen::openSpaceWarningWeb() {
    const auto* target=spaceWarningWebTarget();
    if(!target || webQrVisible_)return;
    openWebQrModal(target->catalog,target->item);
    if(webQrVisible_) {
        webQrFromSpaceWarning_=true;
        spaceWarningTouchAwaitRelease_=true;
        chromeConfirmAwaitRelease_=true;
    }
}
bool FullCatalogScreen::showAdmissionSpaceWarning(const std::string& name,const std::string& file,
    const std::string& mount,uint64_t required,uint64_t free,uint64_t finalEstimate,bool temporary,
    CatalogType catalog,const std::string& appId,const std::string& titleId) {
    if(required<=free || queueProtected_ || queueReport_ || queueVisible_ || updateCenterVisible_ ||
       storageVisible_ || installedDataVisible_ || keyboard_.active() || installProgressActive_ ||
       (state_.mode!=UiMode::FULL_CATALOG && state_.mode!=UiMode::SPLIT_DETAIL))return false;
    admissionSpaceNotice_={name,file,mount,required,free,finalEstimate,temporary,true};
    admissionSpaceWeb_={};
    if(catalog==state_.catalog && (!appId.empty() || !titleId.empty())) {
        const CatalogItem* match=nullptr;
        for(const auto& item:allItems_) {
            if(item.id!=appId || item.titleId!=titleId)continue;
            if(match){match=nullptr;break;}
            match=&item;
        }
        if(match)admissionSpaceWeb_=makeSpaceWarningWebTarget(catalog,*match);
    }
    touchDown_=touchMoved_=false;
    spaceWarningTouchAwaitRelease_=true;
    chromeConfirmAwaitRelease_=true;
    return true;
}
void FullCatalogScreen::closeSpaceWarning(bool storage) {
    const int mode=spaceWarningMode();
    if(!mode || (storage && !spaceWarningStorageAvailable()))return;
    if(mode==1) {admissionSpaceNotice_={};admissionSpaceWeb_={};}
    else if(mode==2) closeInstallAllWizard(true);
    else {
        if(installAcknowledge_)installAcknowledge_();
        reportUiState_=0;
    }
    touchDown_=touchMoved_=false;
    spaceWarningTouchAwaitRelease_=true;
    chromeConfirmAwaitRelease_=true;
    // Use the normal administrator, not a nested modal or automatic retry.
    if(storage)openStorageMenu();
}
void FullCatalogScreen::openStorageMenu() {
    if(queueReport_ || (queueProtected_ && (!storageInstallerBusy_ || storageInstallerBusy_()))) {
        showToast(::psvitaalive::L("QUEUE_BUSY"),4500); return;
    }
    if (installedDataVisible_ || storageVisible_ || installAllPhase_ != InstallAllPhase::Hidden ||
        (installProgressActive_ && installOutcome_ == 0) || catalogLoading_ ||
        newsVisible_ || reportConfirmVisible_ || dataRequestConfirmVisible_ ||
        themeSetupVisible_ || pluginRebootModal_ || essentialPluginsModal_ ||
        savedZipActionVisible_ || (storageInstallerBusy_ && storageInstallerBusy_())) {
        showToast(::psvitaalive::L("STORAGE_BUSY"), 2200);
        return;
    }
    storageGameMode_=static_cast<unsigned>(state_.catalog);
    if (!storageGameMode_) rebuildInstalledDataCandidates();
    storageGamesSnapshot_={};
    storageVisible_ = true;
    storageTransitionUs_=sceKernelGetProcessTimeWide();
    storageConfirm_ = false;
    storagePendingAction_ = -1;
    storageFocus_ = 0;
    storageScrollY_ = 0;
    touchDown_ = false;
    startStorageOperation(-1);
}
void FullCatalogScreen::closeStorageMenu() {
    if(storageWorker_>=0)return;
    storageVisible_=false;
    storageGamesSnapshot_={};
    gameStorageCandidates_.clear();
    gameStorageCandidates_.shrink_to_fit();
    storageGameMode_=0;
}
void FullCatalogScreen::startStorageOperation(int action) {
    if (storageWorker_ >= 0) {
        if (!storageWorkerDone_.load(std::memory_order_acquire)) return;
        sceKernelWaitThreadEnd(storageWorker_, nullptr, nullptr);
        sceKernelDeleteThread(storageWorker_);
        storageWorker_ = -1;
        if(storageAction_!=-1) releaseInstalledDataProtection();
    }
    const auto scope = static_cast<CatalogType>(storageGameMode_);
    if (!storageShowsSavedZips(scope) && action == -4) return;
    if (action >= 0 && (static_cast<size_t>(action) >= storageSnapshot_.items.size() ||
        !storageCleanupItemAllowed(scope, storageSnapshot_.items[static_cast<size_t>(action)].savedZip))) return;
    action = storageCatalogCleanupAction(scope, action);
    // Queue maintenance is limited to abandoned temporary files. Never
    // delete saved ZIP inputs, installed data, or run a combined cleanup.
    if(queueProtected_) {
        const bool temporary = action == -3 || (action >= 0 &&
            static_cast<size_t>(action) < storageSnapshot_.items.size() &&
            !storageSnapshot_.items[static_cast<size_t>(action)].savedZip);
        if(!storageInstallerBusy_ || storageInstallerBusy_() || (action != -1 && !temporary)) {
            showToast(::psvitaalive::L("STORAGE_PROTECTED"),2800); return;
        }
    }
    if (action != -1 && storageInstallerBusy_ && storageInstallerBusy_()) {
        showToast(::psvitaalive::L("STORAGE_BUSY"), 2300);
        return;
    }
    // Copy only compact identity fields on explicit storage open/refresh.
    gameStorageCandidates_.clear();
    if(storageGameMode_) {
        gameStorageCandidates_.reserve(allItems_.size());
        for(const auto& item:allItems_)
            gameStorageCandidates_.push_back({item.id,item.titleId,item.alternateTitleIds,item.name,
                item.icon.empty()?item.cover:item.icon});
    }
    // The queue already owns shell protection when cleaning space for it.
    // Otherwise acquire the same lock/keep-awake used by installed-data deletion.
    if(action!=-1 && !queueProtected_) {
        if(!installedDataAcquireProtection_ || !installedDataReleaseProtection_ ||
           !installedDataAcquireProtection_()) {
            showToast(::psvitaalive::L("STORAGE_BUSY"),2800); return;
        }
        installedDataProtected_=true;
    }
    storageOperationLabel_=action>=0?storageSnapshot_.items[static_cast<size_t>(action)].label:
        ::psvitaalive::L(action==-3?"STORAGE_TEMP":action==-4?"STORAGE_ZIPS":"STORAGE_CLEAN_ALL");
    storageDeleteDone_.store(0,std::memory_order_relaxed);
    storageDeleteTotal_=0;
    if(action!=-1) {
        bool known=true;
        for(size_t i=0;i<storageSnapshot_.items.size();++i) {
            const auto& item=storageSnapshot_.items[i];
            if(!storageCleanupItemAllowed(scope,item.savedZip) ||
               (action>=0 && i!=static_cast<size_t>(action)) ||
               (action==-3 && item.savedZip) || (action==-4 && !item.savedZip)) continue;
            known=known && item.entriesKnown;
            storageDeleteTotal_+=item.entries;
        }
        if(!known)storageDeleteTotal_=0;
        deletionStartedUs_=sceKernelGetProcessTimeWide();
        deletionFinishedUs_=0;deletionEta_.reset();
    }
    storageAction_ = action;
    storageWorkPhase_.store(action == -1 ? StorageWorkPhase::ScanStorage :
        StorageWorkPhase::Cleaning, std::memory_order_relaxed);
    storageWorkerDone_.store(false, std::memory_order_release);
    storageWorkerOk_.store(false, std::memory_order_release);
    storageWorker_ = sceKernelCreateThread("PSVAStorageScan",
        &FullCatalogScreen::storageWorkerEntry, 0x10000110, 96 * 1024, 0, 0, nullptr);
    if (storageWorker_ < 0) {
        if(action!=-1) releaseInstalledDataProtection();
        storageWorkerDone_.store(true, std::memory_order_release);
        return;
    }
    FullCatalogScreen* self = this;
    if (sceKernelStartThread(storageWorker_, sizeof(self), &self) < 0) {
        sceKernelDeleteThread(storageWorker_);
        storageWorker_ = -1;
        if(action!=-1) releaseInstalledDataProtection();
        storageWorkerDone_.store(true, std::memory_order_release);
    }
}
int FullCatalogScreen::storageWorkerEntry(SceSize, void* argp) {
    FullCatalogScreen* self = nullptr;
    if (argp) std::memcpy(&self, argp, sizeof(self));
    if (!self) return -1;
    bool ok = true;
    // Operations are requested only when InstallController is idle, and
    // this overlay prevents new installs until the worker finishes.
    if (self->storageAction_ == -2 || self->storageAction_ == -3 ||
        self->storageAction_ == -4) {
        const auto existing = self->storageSnapshot_.items;
        for (const auto& item : existing) {
            if (!storageCleanupItemAllowed(static_cast<CatalogType>(self->storageGameMode_), item.savedZip)) continue;
            if (self->storageAction_ == -3 && item.savedZip) continue;
            if (self->storageAction_ == -4 && !item.savedZip) continue;
            if (!::psvitaalive::storage::StorageMaintenance::removeSelected(item,&self->storageDeleteDone_))
                ok = false;
        }
    } else if (self->storageAction_ >= 0) {
        const size_t index = static_cast<size_t>(self->storageAction_);
        if (index < self->storageSnapshot_.items.size() &&
            storageCleanupItemAllowed(static_cast<CatalogType>(self->storageGameMode_), self->storageSnapshot_.items[index].savedZip)) {
            ok = ::psvitaalive::storage::StorageMaintenance::removeSelected(
                self->storageSnapshot_.items[index],&self->storageDeleteDone_);
        } else ok = false;
    }
    self->storageWorkPhase_.store(StorageWorkPhase::ScanStorage, std::memory_order_relaxed);
    const bool homebrew = storageShowsSavedZips(static_cast<CatalogType>(self->storageGameMode_));
    self->storageSnapshot_ = ::psvitaalive::storage::StorageMaintenance::scan(true, homebrew);
    // Resolve only display fields from the already-loaded catalog cache.
    // The exact ownedPaths/path used by cleanup are never changed.
    if (homebrew && self->storageAppDisplay_) {
        self->storageWorkPhase_.store(StorageWorkPhase::ResolveZips, std::memory_order_relaxed);
        for (auto& item : self->storageSnapshot_.items) {
            if (!item.savedZip) continue;
            if (item.appId.empty() && item.titleId.empty()) continue;
            self->storageAppDisplay_(item.appId, item.titleId, item.appName, item.icon);
        }
    }
    // Root Getstat checks only: reuse the same persistent measurements
    // already generated by the sequential per-Homebrew inspector.
    self->storageWorkPhase_.store(StorageWorkPhase::ScanInstalled, std::memory_order_relaxed);
    if(self->storageGameMode_) {
        self->storageGamesSnapshot_=::psvitaalive::storage::InstalledDataManager::scanGames(
            self->gameStorageCandidates_,self->storageGameMode_);
        applyInstalledStorageSummary(self->storageSnapshot_,self->storageGamesSnapshot_);
    } else {
        const auto installed = ::psvitaalive::storage::InstalledDataManager::scan(
            self->installedDataCandidates_, "", nullptr, 8000000ULL, false);
        applyInstalledStorageSummary(self->storageSnapshot_, installed);
    }
    self->storageWorkerOk_.store(ok, std::memory_order_release);
    self->storageWorkerDone_.store(true, std::memory_order_release);
    return 0;
}
// Four always-visible categories; individual files appear beneath their owner
// without ever exposing catalog/image/cache/config paths as deletion targets.
void FullCatalogScreen::rebuildStorageRows() {
    storageRows_.clear();
    storageRows_.reserve(storageSnapshot_.items.size() + 5);
    storageRows_.push_back({5,-1}); // installed Game/Data Files, first section
    storageRows_.push_back({0,-1}); // temporary files
    for(size_t i=0;i<storageSnapshot_.items.size();++i)
        if(!storageSnapshot_.items[i].savedZip)
            storageRows_.push_back({4,static_cast<int>(i)});
    if (storageShowsSavedZips(static_cast<CatalogType>(storageGameMode_))) {
        storageRows_.push_back({1,-1}); // saved ZIP
        for(size_t i=0;i<storageSnapshot_.items.size();++i)
            if(storageSnapshot_.items[i].savedZip)
                storageRows_.push_back({4,static_cast<int>(i),true});
    }
    storageRows_.push_back({2,-1}); // catalog, read-only
    storageRows_.push_back({3,-1}); // images, read-only
    if(storageFocus_>=static_cast<int>(storageRows_.size()))
        storageFocus_=std::max(0,static_cast<int>(storageRows_.size())-1);
    ensureStorageFocusVisible();
}
int FullCatalogScreen::storageContentHeight() const {
    int h=0;
    for(const auto& row:storageRows_) h+=StorageLayout::rowHeight(row.kind,row.savedZip);
    return h;
}
void FullCatalogScreen::clampStorageScroll() {
    constexpr int viewportHeight=StorageLayout::viewportHeight;
    storageScrollY_=std::max(0,std::min(storageScrollY_,
        std::max(0,storageContentHeight()-viewportHeight)));
}
void FullCatalogScreen::ensureStorageFocusVisible() {
    constexpr int viewportHeight=StorageLayout::viewportHeight;
    int offset=0;
    for(int i=0;i<storageFocus_ && i<static_cast<int>(storageRows_.size());++i)
        offset+=StorageLayout::rowHeight(storageRows_[i].kind,storageRows_[i].savedZip);
    const int rowHeight=storageFocus_>=0 &&
        storageFocus_<static_cast<int>(storageRows_.size()) ?
        StorageLayout::rowHeight(storageRows_[storageFocus_].kind,storageRows_[storageFocus_].savedZip) : 0;
    if(offset<storageScrollY_) storageScrollY_=offset;
    else if(offset+rowHeight>storageScrollY_+viewportHeight)
        storageScrollY_=offset+rowHeight-viewportHeight;
    clampStorageScroll();
}
void FullCatalogScreen::pollStorageOperation() {
    if (storageWorker_ < 0 || !storageWorkerDone_.load(std::memory_order_acquire)) return;
    sceKernelWaitThreadEnd(storageWorker_, nullptr, nullptr);
    sceKernelDeleteThread(storageWorker_);
    storageWorker_ = -1;
    gameStorageCandidates_.clear();
    gameStorageCandidates_.shrink_to_fit();
    if (storageAction_ != -1) {
        deletionFinishedUs_=sceKernelGetProcessTimeWide();
        releaseInstalledDataProtection();
        showToast(::psvitaalive::L(storageWorkerOk_.load(std::memory_order_acquire)
            ? "STORAGE_REMOVED" : "STORAGE_REMOVE_FAILED"), 2600);
        requestUx0SpaceRefresh();
    }
    rebuildStorageRows();
    storageConfirm_ = false;
    storagePendingAction_ = -1;
}
void FullCatalogScreen::executeStorageSelection() {
    if (storageWorker_ >= 0 || (storageInstallerBusy_ && storageInstallerBusy_())) return;
    if (storageFocus_ < 0 || storageFocus_ >= static_cast<int>(storageRows_.size()))
        return;
    const StorageDisplayRow row = storageRows_[storageFocus_];
    if(queueProtected_ && (row.kind==5 || row.kind==1 || (row.kind==4 && row.savedZip))) {
        storageConfirm_=false; storagePendingAction_=-1;
        showToast(::psvitaalive::L("STORAGE_PROTECTED"),2800); return;
    }
    if(row.kind==5){storageConfirm_=false;storagePendingAction_=-1;openInstalledDataMenu(true,"");return;}
    int action=-1;
    if (row.kind==0 && storageSnapshot_.temporaryBytes>0) action=-3;
    else if (row.kind==1 && storageSnapshot_.savedZipBytes>0) action=-4;
    else if (row.kind==4 && row.itemIndex>=0 &&
             row.itemIndex<static_cast<int>(storageSnapshot_.items.size()))
        action=row.itemIndex;
    if(action==-1) {
        showToast(::psvitaalive::L(row.kind>=2 && row.kind<=3 ?
            "STORAGE_PROTECTED" : "STORAGE_EMPTY"),2000);
        storageConfirm_=false;
        storagePendingAction_=-1;
        return;
    }
    if (!storageConfirm_ || storagePendingAction_!=action) {
        storageConfirm_ = true;
        storagePendingAction_ = action;
        return;
    }
    storageConfirm_ = false;
    storagePendingAction_=-1;
    startStorageOperation(action);
}
void FullCatalogScreen::executeStorageAll() {
    if(queueProtected_) { showToast(::psvitaalive::L("STORAGE_PROTECTED"),2800); return; }
    if (storageWorker_ >= 0 || (storageInstallerBusy_ && storageInstallerBusy_()))
        return;
    if(storageSnapshot_.temporaryBytes+storageSnapshot_.savedZipBytes==0)
        return;
    if(!storageConfirm_ || storagePendingAction_!=-2) {
        storagePendingAction_=-2;
        storageConfirm_=true;
        return;
    }
    storageConfirm_=false;
    storagePendingAction_=-1;
    startStorageOperation(-2);
}
void FullCatalogScreen::drawStorageOverlay() {
    if (!storageVisible_) return;
    using Layout = StorageLayout;
    constexpr int w=Layout::width,h=Layout::height;
    const int x=(SCREEN_W-w)/2,y=(SCREEN_H-h)/2;
    constexpr int viewportH=Layout::viewportHeight;
    const int listTop=y+Layout::listOffset;
    const int listBottom=listTop+viewportH;
    vita2d_disable_clipping();
    vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,190));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,PANEL);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x,y,w,h,PANEL);
        vita2d_draw_rectangle(x,y,w,3,ACCENT);
        vita2d_draw_rectangle(x,y+3,3,h-6,ACCENT);
        vita2d_draw_rectangle(x+w-3,y+3,3,h-6,BORDER);
        vita2d_draw_rectangle(x,y+h-3,w,3,BORDER);
    }
    drawMarqueeText(&font_,x+26,y+39,w-160,WHITE,1.13f,
        ::psvitaalive::L("STORAGE_TITLE"),false);
    if (storageWorker_ >= 0) {
        // The recursive scan has no known total. Show activity, never an
        // invented percentage. Phase text comes from actual worker stages.
        const auto phase=storageWorkPhase_.load(std::memory_order_relaxed);
        const char* phaseKey=phase==StorageWorkPhase::ScanInstalled?(storageInstalledSectionKey(static_cast<CatalogType>(storageGameMode_))):
            phase==StorageWorkPhase::ResolveZips?"STORAGE_ZIPS":
            phase==StorageWorkPhase::ScanStorage?"STORAGE_TOTAL":nullptr;
        constexpr int cardW=w-96,cardH=260;
        const int cardX=x+(w-cardW)/2,cardY=y+112;
        skin::surface(skin::ui_atlas::ui_panel_inset,cardX,cardY,cardW,cardH,SURFACE);
        skin::icon(skin::icons_atlas::icon_storage,cardX+24,cardY+24,40,ACCENT);
        drawMarqueeText(&font_,cardX+80,cardY+49,cardW-104,ACCENT,1.05f,
            ::psvitaalive::L("STORAGE_WORKING"),false);
        if(phaseKey)
            drawMarqueeText(&font_,cardX+28,cardY+91,cardW-56,TEXT,.98f,
                ::psvitaalive::L(phaseKey),false);
        const int barX=cardX+28,barY=cardY+117,barW=cardW-56,barH=22;
        const int segment=Layout::loadingSegmentWidth(barW);
        const int offset=Layout::loadingSegmentOffset(barW,sceKernelGetProcessTimeWide()/1000ULL);
        skin::surface(skin::ui_atlas::ui_progress_track,barX,barY,barW,barH,BORDER);
        skin::surface(skin::ui_atlas::ui_progress_fill,barX+offset,barY,segment,barH,ACCENT);
        if(storageAction_!=-1) drawMarqueeText(&font_,cardX+28,cardY+171,cardW-56,WHITE,.94f,
            deletionTimingText(phase==StorageWorkPhase::Cleaning,storageDeleteDone_.load(std::memory_order_relaxed),storageDeleteTotal_),false);
        drawMarqueeText(&font_,cardX+28,cardY+218,cardW-56,DIM,.94f,
            ::psvitaalive::L("STORAGE_WAIT"),false);
        return;
    }
    const auto& snap=storageSnapshot_;
    const bool estimated = snap.installedPartial || snap.installedHistorical;
    const std::string summaryTotal = formatBytesShort(snap.totalBytes()) +
        (estimated ? "*" : "");
    // Separate summary from the scroll region. Total and its explanation
    // occupy independent columns so long translations do not collide.
    skin::surface(skin::ui_atlas::ui_panel_inset,x+21,y+53,w-42,58,SURFACE);
    drawMarqueeText(&font_,x+37,y+75,250,ACCENT,.86f,
        ::psvitaalive::L(storageGameMode_ ? "STORAGE_VISIBLE_TOTAL" : "STORAGE_TOTAL"),false);
    drawMarqueeText(&font_,x+37,y+100,250,WHITE,1.06f,summaryTotal,false);
    vita2d_draw_rectangle(x+308,y+63,1,38,BORDER);
    const char* summaryHint=::psvitaalive::L(snap.installedPartial ?
        "ID_TOTAL_PARTIAL" : snap.installedHistorical ?
        "ID_LAST_MEASURED" : "STORAGE_SELECT_HINT");
    const auto summaryLines=wrapTextToWidth(&font_,.88f,summaryHint,w-359);
    for (int i=0;i<(int)summaryLines.size()&&i<2;++i)
        drawMarqueeText(&font_,x+329,y+76+i*22,w-359,DIM,.88f,summaryLines[i],false);

    // Cards are fully visible or skipped, just like touch hit testing.
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x+21,listTop,x+w-34,listBottom);
    int cy=listTop-storageScrollY_;
    for(size_t i=0;i<storageRows_.size();++i) {
        const auto& row=storageRows_[i];
        const int rh=Layout::rowHeight(row.kind,row.savedZip);
        if(cy>=listBottom) break;
        if(!Layout::fullyVisible(cy-listTop+storageScrollY_,rh,storageScrollY_)) {
            cy+=rh;continue;
        }
        const bool file=row.kind==4;
        const int bx=x+21+(file?24:0),bw=w-59-(file?24:0);
        const int cardH=rh-Layout::gap;
        const bool active=static_cast<int>(i)==storageFocus_;
        if (skin::ready()) {
            skin::surface(skin::ui_atlas::ui_card,bx,cy,bw,cardH,active?SURFACE2:SURFACE);
            if (active) skin::focus(bx,cy,bw,cardH,ACCENT);
        } else {
            vita2d_draw_rectangle(bx,cy,bw,cardH,active?SURFACE2:SURFACE);
            vita2d_draw_rectangle(bx,cy,bw,1,active?ACCENT:BORDER);
            vita2d_draw_rectangle(bx,cy+cardH-1,bw,1,active?ACCENT:BORDER);
            if(active) vita2d_draw_rectangle(bx,cy,4,cardH,ACCENT);
        }
        const int sizeX=bx+bw-177;
        const auto sizeLabel=[&](const std::string& value,int baseline) {
            drawMarqueeText(&font_,sizeX,baseline,158,active?ACCENT:WHITE,
                .93f,value,false);
        };
        if(file && row.itemIndex>=0 && row.itemIndex<(int)snap.items.size()) {
            const auto& item=snap.items[static_cast<size_t>(row.itemIndex)];
            if(item.savedZip) {
                // Use exactly the same tagged catalog icon URL and "app"
                // namespace as installed-data rows and catalog cards.
                if(!item.icon.empty()) drawImage(item.icon,"app",bx+15,cy+11,64,64);
                else {
                    vita2d_draw_rectangle(bx+15,cy+11,64,64,SURFACE2);
                    drawMarqueeText(&font_,bx+25,cy+50,44,DIM,.90f,"ZIP",false);
                }
                const std::string& title = item.appName.empty() ?
                    (item.archiveName.empty()?item.label:item.archiveName) : item.appName;
                const std::string& archive = item.archiveName.empty()?item.label:item.archiveName;
                drawMarqueeText(&font_,bx+94,cy+31,bw-290,active?WHITE:TEXT,
                    1.02f,title,active,x+21,listTop,x+w-34,listBottom);
                if(archive!=title)
                    drawMarqueeText(&font_,bx+94,cy+61,bw-290,DIM,.88f,archive,
                        active,x+21,listTop,x+w-34,listBottom);
                sizeLabel(formatBytesShort(item.bytes),cy+43);
            } else {
                drawMarqueeText(&font_,bx+20,cy+33,bw-218,active?WHITE:TEXT,
                    .92f,item.label,active,x+21,listTop,x+w-34,listBottom);
                sizeLabel(formatBytesShort(item.bytes),cy+33);
            }
        } else if(!file) {
            const char* title=row.kind==0?::psvitaalive::L("STORAGE_TEMP"):
                row.kind==1?::psvitaalive::L("STORAGE_ZIPS"):
                row.kind==2?::psvitaalive::L("STORAGE_CATALOG_PROTECTED"):
                row.kind==3?::psvitaalive::L("STORAGE_IMAGES_PROTECTED"):
                            ::psvitaalive::L(storageInstalledSectionKey(static_cast<CatalogType>(storageGameMode_)));
            const uint64_t bytes=row.kind==0?snap.temporaryBytes:
                row.kind==1?snap.savedZipBytes:
                row.kind==2?snap.catalogBytes:
                row.kind==3?snap.imageBytes:snap.installedBytes;
            const int iconPad=skin::ready()?40:0;
            if (skin::ready()) {
                if(row.kind==0) skin::icon(skin::ui_atlas::icon_clean,bx+18,cy+10,32,TEXT,skin::Atlas::Ui);
                else if(row.kind==1) skin::icon(skin::ui_atlas::icon_zip,bx+18,cy+10,32,TEXT,skin::Atlas::Ui);
                else if(row.kind==2||row.kind==3) skin::icon(skin::ui_atlas::icon_lock,bx+18,cy+10,32,DIM,skin::Atlas::Ui);
                else skin::icon(skin::icons_atlas::icon_storage,bx+18,cy+10,32,TEXT);
            }
            drawMarqueeText(&font_,bx+20+iconPad,cy+29,bw-218-iconPad,active?WHITE:TEXT,
                1.0f,title,active,x+21,listTop,x+w-34,listBottom);
            const bool measuredPending = row.kind==5 &&
                snap.installedFound && snap.installedBytes==0;
            const std::string rowSize = measuredPending ?
                std::string(::psvitaalive::L("ID_SIZE_PENDING")) :
                formatBytesShort(bytes)+(row.kind==5&&estimated?"*":"");
            sizeLabel(rowSize,cy+29);
            const char* action=queueProtected_&&(row.kind==5||row.kind==1)?::psvitaalive::L("STORAGE_PROTECTED"):
                row.kind==5?::psvitaalive::L("ID_SECTION_HINT"):
                row.kind>=2?::psvitaalive::L("STORAGE_PROTECTED"):
                bytes==0?::psvitaalive::L("STORAGE_EMPTY"):
                ::psvitaalive::L("STORAGE_CLEAR_SECTION");
            drawMarqueeText(&font_,bx+20+iconPad,cy+56,bw-42-iconPad,
                ((row.kind==5||(row.kind<2&&bytes>0)) && !(queueProtected_&&(row.kind==5||row.kind==1)))?ACCENT:DIM,.88f,action,false);
        }
        cy+=rh;
    }
    vita2d_disable_clipping();
    const int totalH=storageContentHeight();
    if(totalH>viewportH) {
        const int trackX=x+w-31;
        skin::surface(skin::ui_atlas::ui_scroll_track,trackX,listTop,4,viewportH,BORDER);
        const int thumbH=std::max(32,(viewportH*viewportH)/totalH);
        const int thumbY=listTop+(storageScrollY_*(viewportH-thumbH))/
            std::max(1,totalH-viewportH);
        skin::surface(skin::ui_atlas::ui_scroll_thumb,trackX,thumbY,4,thumbH,ACCENT);
    }

    // The footer is a dedicated region: instructions on their own lines,
    // buttons below. Confirmation stays prominent without overlapping rows.
    vita2d_draw_rectangle(x+21,listBottom+9,w-42,1,BORDER);
    const bool hasCleanable=!queueProtected_ && snap.temporaryBytes+snap.savedZipBytes>0;
    const char* help=storageConfirm_?
        ::psvitaalive::L(storagePendingAction_==-2 ?
            (storageGameMode_ ? "STORAGE_CONFIRM_TEMP_ONLY" : "STORAGE_CONFIRM_ALL") : "STORAGE_CONFIRM"):
        ::psvitaalive::L("STORAGE_CONTROLS");
    const auto helpLines=wrapTextToWidth(&font_,.87f,help,w-56);
    for(int i=0;i<(int)helpLines.size()&&i<2;++i)
        skin::hint(&font_,x+28,y+472+i*18,w-56,storageConfirm_?ACCENT:TEXT,.87f,helpLines[i].c_str());
    const int by=y+Layout::buttonOffset,bh=Layout::buttonHeight;
    skin::surface(skin::ui_atlas::ui_button_secondary,x+21,by,Layout::closeWidth,bh,SURFACE2);
    if (!skin::ready()) vita2d_draw_rectangle(x+21,by,Layout::closeWidth,1,BORDER);
    skin::hint(&font_,x+33,by+24,Layout::closeWidth-24,WHITE,.92f,
        ::psvitaalive::L(storageConfirm_?"ID_CONFIRM_CANCEL_BUTTON":"BTN_O_CLOSE"),true);
    if(hasCleanable) {
        const int bx=x+w-21-Layout::cleanWidth;
        skin::surface(skin::ui_atlas::ui_button_primary,bx,by,Layout::cleanWidth,bh,ACCENT);
        drawMarqueeText(&font_,bx+12,by+24,Layout::cleanWidth-24,BG,.92f,
            ::psvitaalive::L("STORAGE_CLEAN_ALL"),false);
    }
}

void FullCatalogScreen::shutdown(){
    communityStickerCache_.shutdown();
    releaseCommunityStickerTextures();
    community_.shutdown();
    stopAsyncInstallProbe();
    if(installedDataWorker_>=0){
        sceKernelWaitThreadEnd(installedDataWorker_,nullptr,nullptr);
        sceKernelDeleteThread(installedDataWorker_);
        installedDataWorker_=-1;
    }
    clearInstalledDataOperationDisplay();
    if (storageWorker_ >= 0) {
        sceKernelWaitThreadEnd(storageWorker_, nullptr, nullptr);
        sceKernelDeleteThread(storageWorker_);
        storageWorker_ = -1;
    }
    releaseInstalledDataProtection();
    closeWebQrModal();
    stopUx0SnapshotWorker();
    gProtectionMascotStartPending = false;
    gProtectionMascotStopPending = false;
    gProtectionMascotManager.stop();
    clearInstallDisplayItem();
    releaseTextures();
    flushDeferredTextureFrees();
    skin::release();
    if (catalogLoadingTex_) {
        vita2d_free_texture(catalogLoadingTex_);
        catalogLoadingTex_ = nullptr;
    }
    if (catalogLoadingMonoTex_) {
        vita2d_free_texture(catalogLoadingMonoTex_);
        catalogLoadingMonoTex_ = nullptr;
    }
    if (headerLogoTex_) {
        vita2d_free_texture(headerLogoTex_);
        headerLogoTex_ = nullptr;
    }
    if (headerLogoMonoTex_) {
        vita2d_free_texture(headerLogoMonoTex_);
        headerLogoMonoTex_ = nullptr;
    }
    if(headerAccountTex_){
        vita2d_free_texture(headerAccountTex_);
        headerAccountTex_=nullptr;
    }
    detailWrapCache_.clear();
    font_.reset();
    if(ready_){vita2d_fini();ready_=false;}
    diagnostics::log("[UI] shutdown");
}
float FullCatalogScreen::catalogScrollTarget() const {
    if (state_.mode != UiMode::FULL_CATALOG)
        return static_cast<float>(state_.catalogScrollRow);
    constexpr int viewport = SCREEN_H - HEADER_H - TABS_H - FOOTER_H;
    return catalogGridScrollTarget(state_.catalogScrollRow, state_.focusIndex / GRID_COLS,
                                   totalRows(), viewport, FULL_CARD_H, CARD_GAP, GRID_PAD + 2);
}

int FullCatalogScreen::totalRows()const{return catalogView().empty()?0:(int(catalogView().size())+2)/3;}int FullCatalogScreen::visibleRowsFull()const{return 3;}int FullCatalogScreen::visibleRowsSplit()const{const int usable=SCREEN_H-HEADER_H-TABS_H-FOOTER_H-GRID_PAD*2;return std::max(1,(usable+CARD_GAP)/(SPLIT_CARD_H+CARD_GAP));}int FullCatalogScreen::selectedIndex()const{return catalogView().empty()?-1:std::max(0,std::min(state_.focusIndex,(int)catalogView().size()-1));}void FullCatalogScreen::clampCatalogFocus(){if(catalogView().empty())state_.focusIndex=0;else state_.focusIndex=std::max(0,std::min(state_.focusIndex,(int)catalogView().size()-1));}void FullCatalogScreen::clampCatalogScroll(){if(catalogView().empty()){state_.catalogScrollRow=0;return;}int v=state_.mode==UiMode::FULL_CATALOG?visibleRowsFull():visibleRowsSplit();if(state_.mode==UiMode::FULL_CATALOG){int r=state_.focusIndex/3;if(r<state_.catalogScrollRow)state_.catalogScrollRow=r;if(r>=state_.catalogScrollRow+v)state_.catalogScrollRow=r-v+1;state_.catalogScrollRow=std::max(0,std::min(state_.catalogScrollRow,std::max(0,totalRows()-v)));}else{int m=std::max(0,(int)catalogView().size()-v);if(state_.focusIndex<state_.catalogScrollRow)state_.catalogScrollRow=state_.focusIndex;if(state_.focusIndex>=state_.catalogScrollRow+v)state_.catalogScrollRow=state_.focusIndex-v+1;state_.catalogScrollRow=std::max(0,std::min(state_.catalogScrollRow,m));}}
void FullCatalogScreen::sortItemsByDate(std::vector<CatalogItem>& v) const {
    const auto before = [](const CatalogItem& a, const CatalogItem& b) {
        if (a.versionDate != b.versionDate) return a.versionDate > b.versionDate;
        return catalogNameCompare(a.name, b.name) < 0;
    };
    // Published catalogs are already largely ordered. Avoid allocating
    // lowercase strings for comparisons or sorting an already-ordered list.
    if (!std::is_sorted(v.begin(), v.end(), before))
        std::stable_sort(v.begin(), v.end(), before);
}
bool FullCatalogScreen::matchesSearch(const CatalogItem&i,const std::string&q)const{if(q.empty())return true;std::string x=lowerAscii(q),h=lowerAscii(i.name+"\n"+i.titleId+"\n"+i.author+"\n"+i.description+"\n"+i.longDescription+"\n"+i.category+"\n"+i.subcategory);return h.find(x)!=std::string::npos;}bool FullCatalogScreen::isInstallStateFilter() const {
    return filterMode_ == ContentFilter::Installed ||
           filterMode_ == ContentFilter::Updates ||
           filterMode_ == ContentFilter::Unrecognized;
}

void FullCatalogScreen::rebuildFilteredItems() {
    items_.clear();
    installFilterScanNext_ = 0;
    // Never perform a synchronous whole-catalog filesystem probe on filter input.
    if (isInstallStateFilter()) return;
    if (searchQuery_.empty() && filterMode_ == ContentFilter::All) {
        // No extra catalog copy; keep the existing RAM behavior unchanged.
        return;
    }
    items_.reserve(allItems_.size() > 256 ? 256 : allItems_.size());
    for (const auto& item : allItems_) {
        if (!itemMatchesCurrentFilter(item)) continue;
        if (!matchesSearch(item, searchQuery_)) continue;
        items_.push_back(item);
    }
}

bool FullCatalogScreen::itemMatchesCurrentFilter(const CatalogItem& item) {
    switch (filterMode_) {
        case ContentFilter::All: return true;
        case ContentFilter::Installed: {
            const LocalInstallState state = queryLocalInstall(item).state;
            // Both updates and unrecognized installed releases are INSTALLED.
            return state == LocalInstallState::Installed ||
                   state == LocalInstallState::UpdateAvailable ||
                   state == LocalInstallState::InstalledUnknown;
        }
        case ContentFilter::Updates: {
            if (state_.catalog != CatalogType::Homebrew) return false;
            const auto local = queryLocalInstall(item);
            return local.state == LocalInstallState::UpdateAvailable ||
                   (local.dataUpdateAvailable && itemHasDataOrGameFiles(item));
        }
        case ContentFilter::Unrecognized:
            return state_.catalog == CatalogType::Homebrew &&
                   queryLocalInstall(item).state == LocalInstallState::InstalledUnknown;
        case ContentFilter::DataOrGame: return state_.catalog == CatalogType::Homebrew && itemHasDataOrGameFiles(item);
        case ContentFilter::Dlc:
            return (state_.catalog == CatalogType::VitaGames || state_.catalog == CatalogType::PspGames) && itemHasDlc(item);
        case ContentFilter::Category: return item.category == filterCategory_;
        case ContentFilter::Genre:
            // Game catalogs carry genre IDs in subcategory_ids; the parser
            // already keeps their first value in CatalogItem::subcategory.
            return item.subcategory == filterCategory_;
        case ContentFilter::Order:
        case ContentFilter::Heading: return true; // Never an active filter.
    }
    return true;
}

void FullCatalogScreen::advanceInstallFilterScan() {
    if (queueProtected_ || !isInstallStateFilter() || catalogLoading_ || installProgressActive_ ||
        state_.mode == UiMode::SETTINGS || installFilterScanNext_ >= allItems_.size())
        return;
    const uint64_t nowMs = sceKernelGetProcessTimeWide() / 1000ULL;
    if (nowMs < installStatusWarmupUntilMs_) return;
    // Time-slice the work; Homebrew retains the existing SFO probe throttle.
    // Unknown means a pending probe, NOT a negative installation result.
    unsigned examined = 0;
    while (installFilterScanNext_ < allItems_.size() && examined < 64) {
        const CatalogItem& item = allItems_[installFilterScanNext_];
        const LocalInstallInfo probe = queryLocalInstall(item);
        if (probe.state == LocalInstallState::Unknown && !item.titleId.empty())
            break;
        ++installFilterScanNext_;
        ++examined;
        if (matchesSearch(item, searchQuery_) && itemMatchesCurrentFilter(item))
            items_.push_back(item);
    }
}

void FullCatalogScreen::applyContentFilter(ContentFilter mode, const char* category) {
    if (mode==ContentFilter::Heading||mode==ContentFilter::Order) return;
    const bool clearOrder = mode==ContentFilter::All &&
        (catalogOrder_!=CatalogOrder::Default || pendingCatalogOrder_!=CatalogOrder::Default);
    if (!clearOrder && filterMode_ == mode && std::strcmp(filterCategory_, category) == 0) return;
    if (clearOrder) {
        catalogOrder_=pendingCatalogOrder_=CatalogOrder::Default;
        catalogRankingRequested_=false;
        sortCatalogOrder();
        resetUpdateScan(true);
    }
    filterMode_ = mode;
    filterCategory_ = (mode == ContentFilter::Category || mode == ContentFilter::Genre)
        ? category : "";
    rebuildFilteredItems();
    state_.focusIndex = 0;
    state_.catalogScrollRow = 0;
    state_.detailScroll = 0;
    
    state_.linkFocus = -1;
    state_.linkNavigation = false;
    visualCatalogScroll_ = 0.f;
    diagnostics::log("[UI] filter selected; results=" + std::to_string(catalogView().size()));
    showToast(::psvitaalive::L(mode == ContentFilter::All ? "FILTER_CLEARED" : "FILTERS_APPLIED"), 1700);
}

bool FullCatalogScreen::clearCatalogFilters() {
    // A pending ranking is also a filter: clearing must prevent its async
    // response from reapplying an order after the user presses Circle.
    const bool hasFilters = filterMode_ != ContentFilter::All ||
        catalogOrder_ != CatalogOrder::Default || pendingCatalogOrder_ != CatalogOrder::Default;
    if (hasFilters) {
        searchQuery_.clear();
        applyContentFilter(ContentFilter::All);
    } else if (!searchQuery_.empty()) {
        applySearch("");
        showToast(::psvitaalive::L(::psvitaalive::TextId::ToastFiltersCleared), 1200);
    } else {
        return false;
    }
    return true;
}

void FullCatalogScreen::sortCatalogOrder(){
    if(catalogOrder_==CatalogOrder::Default){sortItemsByDate(allItems_);return;}
    const auto order=catalogOrder_;
    const auto& ranks=community_.catalogRanking();
    const bool summaryV2=community_.hasCatalogSummary();
    // One reusable key buffer, not a heap allocation per comparator call.
    std::string scopedKey;
    if(isRankOrder(order))scopedKey.reserve(128);
    const auto rankFor=[&](const CatalogItem& item)->const CatalogRankRow*{
        return writeCommunityCatalogKey(state_.catalog,item.id,scopedKey)?
            findCatalogRankRow(ranks,scopedKey):nullptr;
    };
    std::sort(allItems_.begin(),allItems_.end(),[&](const CatalogItem& a,const CatalogItem& b){
        if(isRankOrder(order)){
            const auto* left=rankFor(a);
            const auto* right=rankFor(b);
            const int rank=catalogRankCompare(order,left,right,summaryV2);
            if(rank)return rank>0;
        }
        const int name=catalogNameCompare(a.name,b.name);
        if(name)return order==CatalogOrder::ZA?name>0:name<0;
        if(a.versionDate!=b.versionDate)return a.versionDate>b.versionDate;
        if(a.id!=b.id)return a.id<b.id;
        return a.titleId<b.titleId;
    });
}

void FullCatalogScreen::chooseCatalogOrder(CatalogOrder order){
    order=toggleCatalogOrder(order,catalogOrder_,pendingCatalogOrder_);
    pendingCatalogOrder_=CatalogOrder::Default;catalogRankingRequested_=false;
    if(isRankOrder(order)){
        if(!CommunityPreview::accountBetaAvailable())return;
        if(!community_.catalogRankingAvailable()){
            pendingCatalogOrder_=order;
            showToast(::psvitaalive::L("FILTER_ORDER_LOADING"),1800);
            return;
        }
        if(!catalogRankOrderAvailable(order,true,community_.hasCatalogSummary(),state_.catalog==CatalogType::Homebrew)){
            showToast(::psvitaalive::L("FILTER_ORDER_UNAVAILABLE"),2600);
            return;
        }
    }
    applyCatalogOrder(order);
}

void FullCatalogScreen::applyCatalogOrder(CatalogOrder order){
    catalogOrder_=order;
    sortCatalogOrder();resetUpdateScan(true);rebuildFilteredItems();
    state_.focusIndex=state_.catalogScrollRow=state_.detailScroll=0;
    visualCatalogScroll_=0.f;visualFocusIndex_=0.f;
    showToast(::psvitaalive::L(order==CatalogOrder::Default?"FILTER_CLEARED":"FILTER_ORDER_APPLIED"),1500);
}

bool FullCatalogScreen::filterOptionSelected(const FilterOption& option) const {
    if(option.mode==ContentFilter::Order)return option.order==catalogOrder_;
    if(option.mode==ContentFilter::All &&
       (catalogOrder_!=CatalogOrder::Default || pendingCatalogOrder_!=CatalogOrder::Default))return false;
    return option.mode==filterMode_&&
        ((option.mode!=ContentFilter::Category&&option.mode!=ContentFilter::Genre)||
         std::strcmp(option.category,filterCategory_)==0);
}

bool FullCatalogScreen::canShowFilterButton() const {
    // Same guard for rendering, pad activation and front touch. Never steal a modal/report input.
    return state_.mode == UiMode::FULL_CATALOG && !isTransitioning()
        && !catalogLoading_ && catalogSplashAlpha_ <= 0.01f && !installProgressActive_
        && installAllPhase_ == InstallAllPhase::Hidden
        && !newsVisible_ && !themeSetupVisible_ && !reportConfirmVisible_
        && !dataRequestConfirmVisible_ && !webQrVisible_ && !essentialPluginsModal_
        && !pspSetupModal_ && !pluginRebootModal_ && !gProtectionActive;
}

const FullCatalogScreen::FilterOption* FullCatalogScreen::filterOptionsForCatalog(int& count) const {
    // Compiled-in menu tables: no catalog scan, vector, or heap allocations on open.

    static constexpr FilterOption homebrew[] = {
        {ContentFilter::Heading, "", "FILTER_SECTION_QUICK"},
        {ContentFilter::All, "", "FILTERS_ALL"},
        {ContentFilter::DataOrGame, "", "FILTERS_ANY_FILES"},
        {ContentFilter::Heading, "", "FILTER_SECTION_CATEGORIES"},
        {ContentFilter::Category, "customization", "FILTER_CATEGORY_CUSTOMIZATION"},
        {ContentFilter::Category, "emulators", "FILTER_CATEGORY_EMULATORS"},
        {ContentFilter::Category, "games", "FILTER_CATEGORY_GAMES"},
        {ContentFilter::Category, "media", "FILTER_CATEGORY_MEDIA"},
        {ContentFilter::Category, "networking", "FILTER_CATEGORY_NETWORKING"},
        {ContentFilter::Category, "plugins", "FILTER_CATEGORY_PLUGINS"},
        {ContentFilter::Category, "ports", "FILTER_CATEGORY_PORTS"},
        {ContentFilter::Category, "utilities", "FILTER_CATEGORY_UTILITIES"},
        {ContentFilter::Heading, "", "FILTER_SECTION_INSTALLATION"},
        {ContentFilter::Installed, "", "FILTERS_INSTALLED"},
        {ContentFilter::Updates, "", "FILTERS_UPDATES"},
        {ContentFilter::Unrecognized, "", "FILTERS_VERSION_UNKNOWN"},
        {ContentFilter::Heading, "", "FILTER_SECTION_SORT"},
        {ContentFilter::Order, "", "FILTER_ORDER_AZ",CatalogOrder::AZ},
        {ContentFilter::Order, "", "FILTER_ORDER_ZA",CatalogOrder::ZA},
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        {ContentFilter::Order, "", "FILTER_ORDER_RATED",CatalogOrder::Rated},
        {ContentFilter::Order, "", "FILTER_ORDER_RATED_ASC",CatalogOrder::RatedAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS",CatalogOrder::Downloads},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS_ASC",CatalogOrder::DownloadsAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS",CatalogOrder::Comments},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS_ASC",CatalogOrder::CommentsAsc},
#endif
    };

    static constexpr FilterOption vita[] = {
        {ContentFilter::Heading, "", "FILTER_SECTION_QUICK"},
        {ContentFilter::All, "", "FILTERS_ALL"},
        {ContentFilter::Dlc, "", "FILTERS_DLC"},
        {ContentFilter::Heading, "", "FILTERS_GENRES_HEADING"},
        {ContentFilter::Genre, "action", "FILTER_GENRE_ACTION"},
        {ContentFilter::Genre, "adventure", "FILTER_GENRE_ADVENTURE"},
        {ContentFilter::Genre, "arcade", "FILTER_GENRE_ARCADE"},
        {ContentFilter::Genre, "fighting", "FILTER_GENRE_FIGHTING"},
        {ContentFilter::Genre, "horror", "FILTER_GENRE_HORROR"},
        {ContentFilter::Genre, "music", "FILTER_GENRE_MUSIC"},
        {ContentFilter::Genre, "other", "FILTER_GENRE_OTHER"},
        {ContentFilter::Genre, "platformer", "FILTER_GENRE_PLATFORMER"},
        {ContentFilter::Genre, "puzzle", "FILTER_GENRE_PUZZLE"},
        {ContentFilter::Genre, "racing", "FILTER_GENRE_RACING"},
        {ContentFilter::Genre, "rpg", "FILTER_GENRE_RPG"},
        {ContentFilter::Genre, "shooter", "FILTER_GENRE_SHOOTER"},
        {ContentFilter::Genre, "simulation", "FILTER_GENRE_SIMULATION"},
        {ContentFilter::Genre, "sports", "FILTER_GENRE_SPORTS"},
        {ContentFilter::Genre, "strategy", "FILTER_GENRE_STRATEGY"},
        {ContentFilter::Heading, "", "FILTER_SECTION_INSTALLATION"},
        {ContentFilter::Installed, "", "FILTERS_INSTALLED"},
        {ContentFilter::Heading, "", "FILTER_SECTION_SORT"},
        {ContentFilter::Order, "", "FILTER_ORDER_AZ",CatalogOrder::AZ},
        {ContentFilter::Order, "", "FILTER_ORDER_ZA",CatalogOrder::ZA},
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        {ContentFilter::Order, "", "FILTER_ORDER_RATED",CatalogOrder::Rated},
        {ContentFilter::Order, "", "FILTER_ORDER_RATED_ASC",CatalogOrder::RatedAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS",CatalogOrder::Downloads},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS_ASC",CatalogOrder::DownloadsAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS",CatalogOrder::Comments},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS_ASC",CatalogOrder::CommentsAsc},
#endif
    };

    static constexpr FilterOption psp[] = {
        {ContentFilter::Heading, "", "FILTER_SECTION_QUICK"},
        {ContentFilter::All, "", "FILTERS_ALL"},
        {ContentFilter::Dlc, "", "FILTERS_DLC"},
        {ContentFilter::Heading, "", "FILTERS_GENRES_HEADING"},
        {ContentFilter::Genre, "action", "FILTER_GENRE_ACTION"},
        {ContentFilter::Genre, "adventure", "FILTER_GENRE_ADVENTURE"},
        {ContentFilter::Genre, "arcade", "FILTER_GENRE_ARCADE"},
        {ContentFilter::Genre, "fighting", "FILTER_GENRE_FIGHTING"},
        {ContentFilter::Genre, "horror", "FILTER_GENRE_HORROR"},
        {ContentFilter::Genre, "music", "FILTER_GENRE_MUSIC"},
        {ContentFilter::Genre, "other", "FILTER_GENRE_OTHER"},
        {ContentFilter::Genre, "platformer", "FILTER_GENRE_PLATFORMER"},
        {ContentFilter::Genre, "puzzle", "FILTER_GENRE_PUZZLE"},
        {ContentFilter::Genre, "racing", "FILTER_GENRE_RACING"},
        {ContentFilter::Genre, "rpg", "FILTER_GENRE_RPG"},
        {ContentFilter::Genre, "shooter", "FILTER_GENRE_SHOOTER"},
        {ContentFilter::Genre, "sports", "FILTER_GENRE_SPORTS"},
        {ContentFilter::Genre, "strategy", "FILTER_GENRE_STRATEGY"},
        {ContentFilter::Heading, "", "FILTER_SECTION_INSTALLATION"},
        {ContentFilter::Installed, "", "FILTERS_INSTALLED"},
        {ContentFilter::Heading, "", "FILTER_SECTION_SORT"},
        {ContentFilter::Order, "", "FILTER_ORDER_AZ",CatalogOrder::AZ},
        {ContentFilter::Order, "", "FILTER_ORDER_ZA",CatalogOrder::ZA},
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        {ContentFilter::Order, "", "FILTER_ORDER_RATED",CatalogOrder::Rated},
        {ContentFilter::Order, "", "FILTER_ORDER_RATED_ASC",CatalogOrder::RatedAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS",CatalogOrder::Downloads},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS_ASC",CatalogOrder::DownloadsAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS",CatalogOrder::Comments},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS_ASC",CatalogOrder::CommentsAsc},
#endif
    };

    static constexpr FilterOption ps1[] = {
        {ContentFilter::Heading, "", "FILTER_SECTION_QUICK"},
        {ContentFilter::All, "", "FILTERS_ALL"},
        {ContentFilter::Heading, "", "FILTERS_GENRES_HEADING"},
        {ContentFilter::Genre, "action", "FILTER_GENRE_ACTION"},
        {ContentFilter::Genre, "adventure", "FILTER_GENRE_ADVENTURE"},
        {ContentFilter::Genre, "arcade", "FILTER_GENRE_ARCADE"},
        {ContentFilter::Genre, "fighting", "FILTER_GENRE_FIGHTING"},
        {ContentFilter::Genre, "horror", "FILTER_GENRE_HORROR"},
        {ContentFilter::Genre, "other", "FILTER_GENRE_OTHER"},
        {ContentFilter::Genre, "platformer", "FILTER_GENRE_PLATFORMER"},
        {ContentFilter::Genre, "puzzle", "FILTER_GENRE_PUZZLE"},
        {ContentFilter::Genre, "racing", "FILTER_GENRE_RACING"},
        {ContentFilter::Genre, "rpg", "FILTER_GENRE_RPG"},
        {ContentFilter::Genre, "shooter", "FILTER_GENRE_SHOOTER"},
        {ContentFilter::Genre, "sports", "FILTER_GENRE_SPORTS"},
        {ContentFilter::Heading, "", "FILTER_SECTION_INSTALLATION"},
        {ContentFilter::Installed, "", "FILTERS_INSTALLED"},
        {ContentFilter::Heading, "", "FILTER_SECTION_SORT"},
        {ContentFilter::Order, "", "FILTER_ORDER_AZ",CatalogOrder::AZ},
        {ContentFilter::Order, "", "FILTER_ORDER_ZA",CatalogOrder::ZA},
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
        {ContentFilter::Order, "", "FILTER_ORDER_RATED",CatalogOrder::Rated},
        {ContentFilter::Order, "", "FILTER_ORDER_RATED_ASC",CatalogOrder::RatedAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS",CatalogOrder::Downloads},
        {ContentFilter::Order, "", "FILTER_ORDER_DOWNLOADS_ASC",CatalogOrder::DownloadsAsc},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS",CatalogOrder::Comments},
        {ContentFilter::Order, "", "FILTER_ORDER_COMMENTS_ASC",CatalogOrder::CommentsAsc},
#endif
    };
    const FilterOption* options = homebrew;
    count = static_cast<int>(sizeof(homebrew) / sizeof(homebrew[0]));
    switch (state_.catalog) {
        case CatalogType::VitaGames:
            options = vita;
            count = static_cast<int>(sizeof(vita) / sizeof(vita[0]));
            break;
        case CatalogType::PspGames:
            options = psp;
            count = static_cast<int>(sizeof(psp) / sizeof(psp[0]));
            break;
        case CatalogType::Ps1Games:
            options = ps1;
            count = static_cast<int>(sizeof(ps1) / sizeof(ps1[0]));
            break;
        default: break;
    }
    return options;
}

void FullCatalogScreen::openFilterMenu() {
    if (!canShowFilterButton() || filterModalOpen_) return;
    int count=0,slot=0,activeOrder=-1,activeContent=-1;
    const auto* options=filterOptionsForCatalog(count);
    for(int i=0;i<count;++i){
        const auto& option=options[i];
        if(option.mode==ContentFilter::Heading)continue;
        if(filterOptionSelected(option)){
            if(option.mode==ContentFilter::Order)activeOrder=slot;
            else activeContent=slot;
        }
        ++slot;
    }
    filterFocus_=activeContent>=0?activeContent:std::max(0,activeOrder);
    const auto grid=filter_grid::layout(options,count,ContentFilter::Heading);
    filterScrollRow_=grid.revealSlot(filterFocus_,0);
    filterVisualScroll_=static_cast<float>(grid.offset(filterScrollRow_));
    touchDown_=touchMoved_=false;
    touchAccumY_=0.f;
    filterModalOpen_=true;
}

void FullCatalogScreen::closeFilterMenu() {
    filterModalOpen_=false;
    filterFocus_=filterScrollRow_=0;
    filterVisualScroll_=0.f;
    touchDown_=touchMoved_=false;
    touchAccumY_=0.f;
}

void FullCatalogScreen::moveFilterFocus(int dx,int dy) {
    int count=0;
    const auto* options=filterOptionsForCatalog(count);
    const auto grid=filter_grid::layout(options,count,ContentFilter::Heading);
    filterFocus_=grid.moveSlot(filterFocus_,dx,dy);
    filterScrollRow_=grid.revealSlot(filterFocus_,filterScrollRow_);
}

void FullCatalogScreen::selectFilterOption(int slot) {
    if(slot<0)return;
    int count=0;
    const auto* options=filterOptionsForCatalog(count);
    for(int i=0;i<count;++i){
        const auto& option=options[i];
        if(option.mode==ContentFilter::Heading)continue;
        if(slot--!=0)continue;
        closeFilterMenu();
        if(option.mode==ContentFilter::Order)chooseCatalogOrder(option.order);
        else applyContentFilter(option.mode,option.category);
        return;
    }
}

const char* FullCatalogScreen::filterOptionLabel(const FilterOption& option) const {
    // All category and genre IDs/translation keys are frozen at compile time.
    return ::psvitaalive::L(option.labelKey);
}

// Draw localized labels within a pixel-accurate clipping strip. The animated
// path never slices UTF-8 and the static fallback trims whole code points.
// Pixel clipping for static labels and animation for a focused long label.
// Text pointers are provided by the preloaded localization table; no
// std::string creation or copy is needed per row/frame.
void drawFilterMarqueeText(const ::psvitaalive::ui::UiFont* font,
                           int x, int baseline, int maxWidth, int clipTop, int clipBottom,
                           unsigned color, float scale, const char* label, bool animate, bool center=false) {
    if (!font || !label || !*label || maxWidth <= 8) return;
    const int fullWidth = ::psvitaalive::ui::uiTextWidth(font, scale, label);
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x, clipTop, x + maxWidth, clipBottom);
    if (fullWidth <= maxWidth || !animate) {
        // For a long unfocused label, the clip hides overflow; focusing it
        // activates the marquee without creating temporary strings.
        ::psvitaalive::ui::uiDrawText(font, x+(center?std::max(0,(maxWidth-fullWidth)/2):0), baseline, color, scale, label);
    } else {
        const int cycle = fullWidth + 48;
        const uint64_t t = (sceKernelGetProcessTimeWide() / 1000ULL) %
                           (static_cast<uint64_t>(cycle) * 28ULL + 1200ULL);
        const int offset = t <= 1200ULL ? 0 :
            std::min(cycle, static_cast<int>((t - 1200ULL) / 28ULL));
        ::psvitaalive::ui::uiDrawText(font, x - offset, baseline, color, scale, label);
        ::psvitaalive::ui::uiDrawText(font, x - offset + cycle, baseline, color, scale, label);
    }
    vita2d_disable_clipping();
}

void FullCatalogScreen::drawFilterOverlay() {
    if(!filterModalOpen_)return;
    using namespace skin;
    using namespace filter_grid;
    constexpr int x=FILTER_MODAL_X,y=FILTER_MODAL_Y,w=FILTER_MODAL_W,h=FILTER_MODAL_H;
    constexpr int gridBottom=FILTER_GRID_Y+height;
    const bool styled=skin::ready();
    int count=0,slot=0;
    const auto* options=filterOptionsForCatalog(count);
    const auto grid=layout(options,count,ContentFilter::Heading);
    const float target=static_cast<float>(grid.offset(filterScrollRow_));
    filterVisualScroll_+=(target-filterVisualScroll_)*0.23f;
    if(std::abs(target-filterVisualScroll_)<0.55f)filterVisualScroll_=target;
    const int drawn=static_cast<int>(filterVisualScroll_+0.5f);
    vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,184));
    if(styled){
        surface(ui_atlas::ui_dialog,x,y,w,h,SURFACE2);
        focus(x,y,w,h,withAlpha(ACCENT,125));
    }else{
        vita2d_draw_rectangle(x,y,w,h,SURFACE2);
        vita2d_draw_rectangle(x,y,w,3,ACCENT);
    }
    drawFilterMarqueeText(&font_,x+29,y+42,w-58,y+6,y+53,
        WHITE,1.25f,::psvitaalive::L("FILTERS_MENU_TITLE"),false);
    skin::hint(&font_,x+30,y+h-14,w-60,DIM,.84f,::psvitaalive::L("FILTERS_HINT"));
    for(int n=0;n<grid.rowCount;++n){
        const auto& row=grid.row[n];
        if(!row.heading)continue;
        const int top=FILTER_GRID_Y+grid.anchor(n)-drawn;
        const int bottom=top+headingHeight;
        if(bottom<=FILTER_GRID_Y||top>=gridBottom)continue;
        const int clipTop=std::max(FILTER_GRID_Y,top),clipBottom=std::min(gridBottom,bottom);
        const char* title=::psvitaalive::L(row.heading);
        drawFilterMarqueeText(&font_,FILTER_GRID_X+3,top+20,width-6,clipTop,clipBottom,
                             TEXT,.91f,title,false);
        const int ruleX=FILTER_GRID_X+3+
            ::psvitaalive::ui::uiTextWidth(&font_,.91f,title)+11;
        const int ruleY=top+17;
        if(ruleY>=clipTop&&ruleY<clipBottom&&ruleX<FILTER_GRID_X+width)
            vita2d_draw_rectangle(ruleX,ruleY,FILTER_GRID_X+width-ruleX,1,withAlpha(DIM,95));
    }
    for(int index=0;index<count;++index){
        const auto& option=options[index];
        if(option.mode==ContentFilter::Heading)continue;
        const int current=slot++;
        const auto& row=grid.row[grid.rowFor(current)];
        const int tx=FILTER_GRID_X+(current-row.first)*pitchX;
        const int ty=FILTER_GRID_Y+row.top-drawn;
        if(ty+tile<=FILTER_GRID_Y||ty>=gridBottom)continue;
        const bool focused=current==filterFocus_, active=filterOptionSelected(option);
        const Sprite* symbol=&icons_atlas::icon_grid;
        Atlas atlas=Atlas::Icons;
        int trend=0;
        const char* letters=nullptr;
        switch (option.mode) {
            case ContentFilter::Installed: symbol=&icons_atlas::icon_installed; break;
            case ContentFilter::Updates: symbol=&icons_atlas::icon_update; break;
            case ContentFilter::Unrecognized: symbol=&ui_atlas::icon_unknown; atlas=Atlas::Ui; break;
            case ContentFilter::DataOrGame: symbol=&ui_atlas::icon_data; atlas=Atlas::Ui; break;
            case ContentFilter::Dlc: symbol=&ui_atlas::icon_dlc; atlas=Atlas::Ui; break;
            case ContentFilter::Order:
                switch(option.order){
                    case CatalogOrder::AZ: case CatalogOrder::ZA:
                        letters=option.order==CatalogOrder::AZ?"A-Z":"Z-A";break;
                    case CatalogOrder::Rated: case CatalogOrder::RatedAsc:
                        symbol=&controls_atlas::icon_community_star;atlas=Atlas::Controls;
                        trend=option.order==CatalogOrder::Rated?1:-1;break;
                    case CatalogOrder::Downloads: case CatalogOrder::DownloadsAsc:
                        symbol=&icons_atlas::icon_download;
                        trend=option.order==CatalogOrder::Downloads?1:-1;break;
                    case CatalogOrder::Comments: case CatalogOrder::CommentsAsc:
                        symbol=&controls_atlas::icon_community_comment;atlas=Atlas::Controls;
                        trend=option.order==CatalogOrder::Comments?1:-1;break;
                    default: break;
                }
                break;
            case ContentFilter::Category:
            case ContentFilter::Genre: {
                struct Entry { const char* id; const Sprite* sprite; Atlas atlas; };
                static const Entry map[] = {
                    {"customization",&ui_atlas::icon_customization,Atlas::Ui},
                    {"emulators",&ui_atlas::icon_emulator,Atlas::Ui},
                    {"games",&icons_atlas::icon_gamepad,Atlas::Icons},
                    {"media",&ui_atlas::icon_media,Atlas::Ui},
                    {"networking",&icons_atlas::icon_wifi,Atlas::Icons},
                    {"plugins",&ui_atlas::icon_plugin,Atlas::Ui},
                    {"ports",&ui_atlas::icon_port,Atlas::Ui},
                    {"utilities",&icons_atlas::icon_settings,Atlas::Icons},
                    {"action",&ui_atlas::icon_genre_action,Atlas::Ui},
                    {"adventure",&ui_atlas::icon_genre_adventure,Atlas::Ui},
                    {"arcade",&icons_atlas::icon_play,Atlas::Icons},
                    {"fighting",&icons_atlas::icon_verified,Atlas::Icons},
                    {"horror",&ui_atlas::icon_genre_horror,Atlas::Ui},
                    {"music",&ui_atlas::icon_genre_music,Atlas::Ui},
                    {"other",&icons_atlas::icon_list,Atlas::Icons},
                    {"platformer",&ui_atlas::icon_chevron_up,Atlas::Ui},
                    {"puzzle",&ui_atlas::icon_genre_puzzle,Atlas::Ui},
                    {"racing",&ui_atlas::icon_genre_racing,Atlas::Ui},
                    {"rpg",&icons_atlas::icon_user,Atlas::Icons},
                    {"shooter",&icons_atlas::icon_report,Atlas::Icons},
                    {"simulation",&ui_atlas::icon_customization,Atlas::Ui},
                    {"sports",&ui_atlas::icon_genre_sport,Atlas::Ui},
                    {"strategy",&ui_atlas::icon_genre_strategy,Atlas::Ui}
                };
                for (const auto& e : map) if (std::strcmp(option.category,e.id)==0) {
                    symbol=e.sprite; atlas=e.atlas; break;
                }
                break;
            }
            default: break;
        }
        const int clipTop=std::max(FILTER_GRID_Y,ty), clipBottom=std::min(gridBottom,ty+tile);
        vita2d_enable_clipping();
        vita2d_set_clip_rectangle(tx,clipTop,tx+tile,clipBottom);
        const unsigned surfaceColor=focused?SURFACE:SURFACE2;
        if(styled){
            surface(ui_atlas::ui_card,tx,ty,tile,tile,surfaceColor);
            if(focused)focus(tx,ty,tile,tile,ACCENT);
        }else{
            vita2d_draw_rectangle(tx,ty,tile,tile,surfaceColor);
            const unsigned stroke=focused?ACCENT:BORDER;
            const int edge=focused?3:1;
            vita2d_draw_rectangle(tx,ty,tile,edge,stroke);
            vita2d_draw_rectangle(tx,ty+tile-edge,tile,edge,stroke);
            vita2d_draw_rectangle(tx,ty,edge,tile,stroke);
            vita2d_draw_rectangle(tx+tile-edge,ty,edge,tile,stroke);
        }
        if(active&&!focused)vita2d_draw_rectangle(tx+2,ty+2,tile-4,tile-4,withAlpha(ACCENT,18));
        vita2d_draw_rectangle(tx+10,ty+80,tile-20,1,withAlpha(DIM,75));
        if(letters){
            const int badgeWidth=::psvitaalive::ui::uiTextWidth(&font_,1.44f,letters);
            ::psvitaalive::ui::uiDrawText(&font_,tx+(tile-badgeWidth)/2,ty+63,ACCENT,1.44f,letters);
        }else if(styled){
            icon(*symbol,tx+(tile-43)/2-(trend?8:0),ty+24,43,focused?WHITE:TEXT,atlas);
        }else{
            const char* mark=trend?(option.order==CatalogOrder::Rated||option.order==CatalogOrder::RatedAsc?"*":
              option.order==CatalogOrder::Comments||option.order==CatalogOrder::CommentsAsc?"...":"v"):"+";
            ::psvitaalive::ui::uiDrawText(&font_,tx+48,ty+59,TEXT,1.25f,mark);
        }
        if(trend){
            if(styled)icon(trend>0?ui_atlas::icon_chevron_up:ui_atlas::icon_chevron_down,
                tx+75,ty+42,22,ACCENT,Atlas::Ui);
            else ::psvitaalive::ui::uiDrawText(&font_,tx+78,ty+60,ACCENT,.9f,trend>0?"^":"v");
        }
        if(active){
            // The solid check badge means applied; the outside frame is focus.
            vita2d_draw_fill_circle(tx+tile-16,ty+16,10,ACCENT);
            if(styled)icon(icons_atlas::icon_check,tx+tile-24,ty+8,16,BG);
            else ::psvitaalive::ui::uiDrawText(&font_,tx+tile-21,ty+21,BG,.65f,"+");
        }
        vita2d_disable_clipping();
        if(ty+115>clipTop&&ty+84<clipBottom)
            drawFilterMarqueeText(&font_,tx+8,ty+104,tile-16,
                std::max(clipTop,ty+83),std::min(clipBottom,ty+119),
                focused?WHITE:TEXT,.88f,filterOptionLabel(option),focused,true);
    }
    const int maxRow=maxScrollRow(slot);
    if(maxRow>0){
        const int sx=FILTER_GRID_X+width+22, thumb=height*visibleRows/rows(slot);
        const int offset=drawn*(height-thumb)/(maxRow*pitchY);
        vita2d_draw_rectangle(sx,FILTER_GRID_Y,3,height,withAlpha(DIM,65));
        vita2d_draw_rectangle(sx-1,FILTER_GRID_Y+offset,5,thumb,ACCENT);
    }
}

void FullCatalogScreen::applySearch(const std::string& q) {
    searchQuery_ = q;
    rebuildFilteredItems();
    state_.focusIndex = 0;
    state_.catalogScrollRow = 0;
    state_.detailScroll = 0;
    
    state_.linkFocus = -1;
    state_.linkNavigation = false;
    char m[256];
    sceClibSnprintf(m, sizeof(m), "[UI] search query='%s' filter=%d results=%u",
                    q.c_str(), (int)filterMode_, (unsigned)catalogView().size());
    diagnostics::log(m);
}
const std::vector<FullCatalogScreen::SavedZipOption>&
FullCatalogScreen::savedZipsFor(const CatalogItem& item) {
    if(queuedJobFor(item)) { static const std::vector<SavedZipOption> empty; return empty; }
    const std::string key = item.id + "|" + item.titleId;
    if(queueStorageContended() || (queueProtected_ && queuePassiveRead_)) {
        static const std::vector<SavedZipOption> empty;
        return key==savedZipProbeKey_?savedZipProbeResult_:empty;
    }
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (key != savedZipProbeKey_ || savedZipProbeAtUs_ == 0 ||
        now < savedZipProbeAtUs_ || now - savedZipProbeAtUs_ >= 5000000ULL) {
        savedZipProbeKey_ = key;
        savedZipProbeResult_.clear();
        if (savedZipList_ && (!item.id.empty() || !item.titleId.empty())) {
            savedZipProbeResult_ = savedZipList_(item);
        }
        savedZipProbeAtUs_ = sceKernelGetProcessTimeWide();
    }
    return savedZipProbeResult_;
}

bool FullCatalogScreen::hasSavedZipFor(const CatalogItem& item) {
    return !savedZipsFor(item).empty();
}

int FullCatalogScreen::savedZipCountFor(const CatalogItem& item) {
    return static_cast<int>(savedZipsFor(item).size());
}

int FullCatalogScreen::savedZipBlockHeight(const CatalogItem& item) {
    const int count = savedZipCountFor(item);
    return count ? LINK_SECTION_H + 4 + LINK_ROW_H * count + 8 : 0;
}
const std::vector<std::string>& FullCatalogScreen::wrapDetailLines(
    const std::string& text, int contentWidth, bool bullets) const {
    return detailWrapCache_.get(text, contentWidth, bullets,
        ::psvitaalive::ui::getUiFontScalePercent(), [&] {
        std::vector<std::string> lines;
        // Preserve source paragraph/newline boundaries and split bullet items.
        // The old character-count wrapper ignored real PGF glyph widths and cut
        // requirements/URLs off at the right edge of the detail viewport.
        std::string normalized;
        normalized.reserve(text.size() + 8);
        for (size_t p = 0; p < text.size(); ++p) {
            if (bullets && text[p] == '-' &&
                (p == 0 || text[p - 1] == ' ') &&
                p + 1 < text.size() && text[p + 1] == ' ' &&
                !normalized.empty() && normalized.back() != '\n')
                normalized.push_back('\n');
            normalized.push_back(text[p]);
        }
        const int maxWidth = std::max(32, contentWidth - 6);
        size_t begin = 0;
        while (begin <= normalized.size()) {
            const size_t end = normalized.find('\n', begin);
            const std::string paragraph = normalized.substr(begin,
                end == std::string::npos ? std::string::npos : end - begin);
            const auto wrapped = wrapTextToWidth(&font_, DETAIL_BODY_SCALE, paragraph, maxWidth);
            lines.insert(lines.end(), wrapped.begin(), wrapped.end());
            if (end == std::string::npos) break;
            begin = end + 1;
        }
        return lines;
    });
}

int FullCatalogScreen::detailContentHeight(const CatalogItem& i, int w) {
    const int cw = std::max(1, w - 36);
    auto bodyLines = [&](const std::string& text, bool bullets = false) -> int {
        return static_cast<int>(wrapDetailLines(text, cw, bullets).size());
    };

    int h = linkLayoutTotalHeight((queuedJobFor(i)?std::vector<LinkLayoutRow>{}:buildLinkLayout(i))) + WEB_QR_BLOCK_H +
        savedZipBlockHeight(i);
    if (primaryActionFor(i) != PrimaryAction::None) h += LINK_SECTION_H + 4 + INSTALL_ALL_BLOCK_H + 8;

    auto addSection = [&](int body) {
        if (body <= 0) return;
        h += DETAIL_SECTION_H + body * detailLineHeight() + DETAIL_SECTION_GAP;
    };
    addSection(bodyLines(i.description));
    addSection(bodyLines(i.longDescription));

    const int sc = std::min(5, (int)i.screenshots.size());
    if (sc > 0) h += DETAIL_SECTION_H + DetailExpandedLayout::galleryBlock + DETAIL_SECTION_GAP;

    addSection(bodyLines(i.requirements, true));

    int meta = 0;
    if (!i.titleId.empty()) ++meta;
    if (!i.version.empty()) ++meta;
    if (!i.titleId.empty()) ++meta; // install row
    if (!i.versionDate.empty()) ++meta;
    if (!i.category.empty()) ++meta;
    if (!i.subcategory.empty()) ++meta;
    if (!i.size.empty()) ++meta;
    if (!i.status.empty()) ++meta;
    if (meta > 0) h += DETAIL_SECTION_H + 8 + meta * detailMetaHeight() + 12 + DETAIL_SECTION_GAP;

    addSection(bodyLines(i.changelog));
    return h + 24;
}

int FullCatalogScreen::detailLinkScrollLimit(const CatalogItem&i,int w,int h){
    (void)w;
    const auto rows = (queuedJobFor(i)?std::vector<LinkLayoutRow>{}:buildLinkLayout(i));
    const bool hasAction=primaryActionFor(i)!=PrimaryAction::None;
    int lh=linkLayoutTotalHeight(rows) + WEB_QR_BLOCK_H +
        savedZipBlockHeight(i);
    if(hasAction)lh+=LINK_SECTION_H+4+INSTALL_ALL_BLOCK_H+8;
    const int v = std::max(1, h - DETAIL_HEADER_H - 18);
    return std::max(0, lh - v);
}
int FullCatalogScreen::detailLinkFocusCount(const CatalogItem& item){
    return (queuedJobFor(item)?0:static_cast<int>(downloadLinkIndices(item).size()))+
        (primaryActionFor(item)!=PrimaryAction::None?1:0)+savedZipCountFor(item)+1; // Web QR.
}
void FullCatalogScreen::clampDetailScroll(){
    const int i=selectedIndex();
    if(i<0){state_.detailScroll=0;exitLinkNavigation();return;}
    const auto& item=catalogView()[i];
    constexpr int visible=SCREEN_H-HEADER_H-TABS_H-FOOTER_H-DETAIL_HEADER_H-18;
    state_.detailScroll=std::clamp(state_.detailScroll,0,std::max(0,detailContentHeight(item,DETAIL_PANEL_W)-visible));
    if(state_.linkNavigation){
        const int count=detailLinkFocusCount(item);
        if(state_.linkFocus<0||state_.linkFocus>=count)exitLinkNavigation();
    }
}
void FullCatalogScreen::moveCatalogFocus(int d){if(catalogView().empty())return;if(state_.mode!=UiMode::FULL_CATALOG){releaseScreenshotTextures();gallery_.reset();galleryItemId_.clear();}if(state_.mode==UiMode::FULL_CATALOG){state_.focusIndex=moveCatalogGridVertical(state_.focusIndex,static_cast<int>(catalogView().size()),d);}else{if(d<0&&state_.focusIndex>0)--state_.focusIndex;if(d>0&&state_.focusIndex+1<(int)catalogView().size())++state_.focusIndex;}clampCatalogFocus();clampCatalogScroll();state_.detailScroll=0;communityHeaderFocus_=false;state_.linkFocus=-1;state_.linkNavigation=false;if(state_.mode==UiMode::SPLIT_DETAIL)refreshDetailPluginStatus();}
void FullCatalogScreen::moveDetailScroll(int d){
    exitLinkNavigation();
    communityHeaderFocus_=false;
    state_.detailScroll+=d<0?-72:72;
    clampDetailScroll();
    updateGalleryFocus();
}
void FullCatalogScreen::exitLinkNavigation(){
    // Link focus no longer owns the body scroll.
    state_.linkNavigation=false;
    state_.linkFocus=-1;
}
void FullCatalogScreen::focusDetailLink(int index){
    const int i=selectedIndex();
    if(i<0)return;
    const auto& item=catalogView()[i];
    const int off=primaryActionFor(item)!=PrimaryAction::None?1:0;
    const int saved=savedZipCountFor(item);
    const auto rows=queuedJobFor(item)?std::vector<LinkLayoutRow>{}:buildLinkLayout(item);
    const int count=detailLinkFocusCount(item);
    state_.linkFocus=std::clamp(index,0,count-1);
    state_.linkNavigation=true;
    communityHeaderFocus_=false;
    gallery_.focused=false;
    const int primaryH=off?LINK_SECTION_H+4+INSTALL_ALL_BLOCK_H+8:0;
    int top=0,height=LINK_ROW_H;
    if(off&&state_.linkFocus==0){
        top=LINK_SECTION_H+4;height=INSTALL_ALL_BLOCK_H;
    }else if(state_.linkFocus<off+saved){
        top=primaryH+LINK_SECTION_H+4+(state_.linkFocus-off)*LINK_ROW_H;
    }else if(state_.linkFocus==off+saved){
        top=primaryH+savedZipBlockHeight(item)+LINK_SECTION_H+4;
    }else{
        top=yOfLinkFocus(rows,state_.linkFocus-off-saved-1)+primaryH+WEB_QR_BLOCK_H+savedZipBlockHeight(item);
    }
    constexpr int visible=SCREEN_H-HEADER_H-TABS_H-FOOTER_H-DETAIL_HEADER_H-18;
    if(top<state_.detailScroll)state_.detailScroll=top;
    if(top+height>state_.detailScroll+visible)state_.detailScroll=top+height-visible;
    clampDetailScroll();
}
void FullCatalogScreen::moveDetailFocus(int direction){
    const int i=selectedIndex();
    if(i<0)return;
    const auto& item=catalogView()[i];
    const bool communityAvailable=!communityCatalogKey(state_.catalog,item.id).empty();
    const int count=detailLinkFocusCount(item);
    auto focusComments=[&](){
        exitLinkNavigation();gallery_.focused=false;state_.detailScroll=0;
        communityHeaderFocus_=communityAvailable;communityRatings_=false;
    };
    if(communityHeaderFocus_&&communityAvailable){
        if(direction<0)communityRatings_=true;
        else if(communityRatings_)communityRatings_=false;
        else focusDetailLink(0);
        return;
    }
    if(state_.linkNavigation){
        const int next=state_.linkFocus+direction;
        if(next<0){if(communityAvailable)focusComments();return;}
        if(next<count){focusDetailLink(next);return;}
        const int previous=state_.detailScroll;
        moveDetailScroll(1);
        // A short detail can already fit in its viewport: stay on the last
        // control if there is neither more content to reveal nor a gallery.
        if(state_.detailScroll==previous&&!gallery_.focused)focusDetailLink(count-1);
        return;
    }
    if(state_.detailScroll==0&&!gallery_.focused){
        if(direction<0){if(communityAvailable)focusComments();}
        else focusDetailLink(0);
        return;
    }
    const int linkEnd=detailLinkScrollLimit(item,DETAIL_PANEL_W,SCREEN_H-HEADER_H-TABS_H-FOOTER_H);
    if(direction<0&&state_.detailScroll<=linkEnd+72){
        focusDetailLink(count-1);
        return;
    }
    moveDetailScroll(direction);
}
void FullCatalogScreen::activateFocusedLink(){
    int i=selectedIndex();
    if(i<0||state_.linkFocus<0)return;
    const CatalogItem& item = catalogView()[i];
    const bool hasAll=primaryActionFor(item)!=PrimaryAction::None;
    if(hasAll && state_.linkFocus==0){activatePrimaryAction(item);return;}
    const int off = hasAll ? 1 : 0;
    const auto& savedZips = savedZipsFor(item);
    const int savedCount = static_cast<int>(savedZips.size());
    if (state_.linkFocus >= off && state_.linkFocus < off + savedCount) {
        if (!guardCatalogAction()) return;
        if (installProgressActive_ || !savedZipRetry_) {
            showToast(::psvitaalive::L(::psvitaalive::TextId::ToastWaitOperation), 1800);
            return;
        }
        const SavedZipOption& selected = savedZips[state_.linkFocus - off];
        savedZipActionAppId_ = item.id;
        savedZipActionTitleId_ = item.titleId;
        savedZipActionPath_ = selected.archivePath;
        savedZipActionName_ = selected.fileName;
        savedZipActionParts_ = selected.partCount;
        savedZipActionDeleteConfirm_ = false;
        savedZipActionFocus_ = 0;
        savedZipActionAwaitRelease_ = true;
        savedZipActionVisible_ = true;
        diagnostics::log("[UI] saved ZIP action dialog opened: " + savedZipActionPath_);
        return;
    }
    if(state_.linkFocus == off + savedCount) { openWebQrModal(); return; }
    const auto idxs=(queuedJobFor(item)?std::vector<int>{}:downloadLinkIndices(item));
    const int li = state_.linkFocus - off - 1 - savedCount;
    if(li<0||li>=(int)idxs.size())return;
    const int linkDetailIndex = idxs[li];
    const CatalogLink&l=item.linkDetails[linkDetailIndex];
    if(!linkAction_||!actionableLink(l)){diagnostics::log(std::string("[UI] non-download link selected: ")+l.url);return;}
    if (!guardCatalogAction()) return;
    if ((state_.catalog == CatalogType::PspGames || state_.catalog == CatalogType::Ps1Games)
        && !settingsEdit_.pspSetupDone) {
        openPspSetupWizard(false, i, linkDetailIndex);
        return;
    }
    applyPspLiveAreaPluginGateOrRun(false, i, linkDetailIndex);
}

void FullCatalogScreen::resolveSavedZipAction(int action) {
    if (!savedZipActionVisible_) return;
    if (action == 2) {
        savedZipActionVisible_ = false;
        savedZipActionDeleteConfirm_ = false;
        return;
    }
    if (action == 1) {
        if (!savedZipActionDeleteConfirm_) {
            savedZipActionDeleteConfirm_ = true;
            savedZipActionFocus_ = 2;
            return;
        }
        const bool deleted = deleteSavedZip_ && deleteSavedZip_(
            savedZipActionAppId_, savedZipActionTitleId_, savedZipActionPath_);
        if (!deleted) {
            showToast(::psvitaalive::L("ZIP_SAVED_DELETE_FAILED"), 3200);
            return;
        }
        savedZipActionVisible_ = false;
        savedZipActionDeleteConfirm_ = false;
        savedZipProbeAtUs_ = 0;
        showToast(::psvitaalive::L("ZIP_SAVED_DELETED"), 2400);
        return;
    }
    if (action != 0 || savedZipActionDeleteConfirm_ || installProgressActive_) return;
    if (!guardCatalogAction()) return;
    const CatalogItem* item = nullptr;
    for (const auto& candidate : catalogView()) {
        if (candidate.id == savedZipActionAppId_ &&
            candidate.titleId == savedZipActionTitleId_) {
            item = &candidate;
            break;
        }
    }
    if (!item || !savedZipRetry_) {
        showToast(::psvitaalive::L("ZIP_SAVED_UNAVAILABLE"), 2800);
        return;
    }
    // Queue admission owns memory policy. The legacy callback performs
    // heavy-work preparation itself only if it actually dispatches.
    if (!savedZipRetry_(*item, savedZipActionPath_)) {
        showToast(::psvitaalive::L("ZIP_SAVED_UNAVAILABLE"), 2800);
        return;
    }
    diagnostics::log("[UI] saved ZIP extraction requested path=" + savedZipActionPath_);
    savedZipActionVisible_ = false;
    savedZipProbeAtUs_ = 0;
}

void FullCatalogScreen::drawSavedZipActionOverlay() {
    if (!savedZipActionVisible_) return;
    vita2d_disable_clipping();
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0,0,0,205));
    const int w = 720, h = 395, x = (SCREEN_W-w)/2, y = (SCREEN_H-h)/2;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE2);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, SURFACE2);
        vita2d_draw_rectangle(x, y, w, 3, ACCENT);
    }
    ::psvitaalive::ui::uiDrawText(&font_, x+25, y+42, ACCENT, 1.02f,
        ::psvitaalive::L("ZIP_SAVED_ACTION_TITLE"));
    ::psvitaalive::ui::uiDrawText(&font_, x+25, y+83, WHITE, 0.83f,
        ellipsize(savedZipActionName_, 58).c_str());
    const std::string type = savedZipActionParts_ > 1
        ? std::string(::psvitaalive::L("ZIP_SAVED_PARTS_META")) +
          " (" + std::to_string(savedZipActionParts_) + ")"
        : std::string(::psvitaalive::L("ZIP_SAVED_COMPLETE_META"));
    ::psvitaalive::ui::uiDrawText(&font_, x+25, y+116, DIM, 0.70f, type.c_str());
    ::psvitaalive::ui::uiDrawText(&font_, x+25, y+153, TEXT, 0.79f,
        ::psvitaalive::L(savedZipActionDeleteConfirm_
            ? "ZIP_SAVED_CONFIRM_DELETE" : "ZIP_SAVED_ACTION_QUESTION"));
    const int btnX=x+45, btnW=w-90, btnY=y+182, btnH=50;
    const int count=savedZipActionDeleteConfirm_?2:3;
    for (int n=0;n<count;++n) {
        const int choice=savedZipActionDeleteConfirm_?(n==0?1:2):n;
        const bool focus=savedZipActionFocus_==choice;
        const char* label=::psvitaalive::L(choice==0?"ZIP_SAVED_ACTION_RETRY":
            choice==1?(savedZipActionDeleteConfirm_?"ZIP_SAVED_CONFIRM_BUTTON":
                        "ZIP_SAVED_ACTION_DELETE"):"ZIP_SAVED_ACTION_CANCEL");
        const int by=btnY+n*62;
        skin::surface(skin::ui_atlas::ui_button_secondary,btnX,by,btnW,btnH,focus?ACCENT:SURFACE);
        const int tw=::psvitaalive::ui::uiTextWidth(&font_,0.81f,label);
        ::psvitaalive::ui::uiDrawText(&font_,btnX+(btnW-tw)/2,by+33,
            focus?BG:WHITE,0.81f,label);
    }
}

bool FullCatalogScreen::guardPspPs1SetupOrProceed(bool forInstallAll, int itemIndex, int linkDetailIndex) {
    if ((state_.catalog != CatalogType::PspGames && state_.catalog != CatalogType::Ps1Games))
        return true;
    if (settingsEdit_.pspSetupDone) return true;
    openPspSetupWizard(forInstallAll, itemIndex, linkDetailIndex);
    return false;
}

void FullCatalogScreen::openPspSetupWizard(bool forInstallAll, int itemIndex, int linkDetailIndex) {
    pspSetupModal_ = true;
    pspSetupPendingInstallAll_ = forInstallAll;
    pspSetupPendingItemIndex_ = itemIndex;
    pspSetupPendingLinkIndex_ = linkDetailIndex;
    pspSetupTarget_ = settingsEdit_.pspTarget;
    pspSetupMedia_ = settingsEdit_.pspMediaFormat;
    pspSetupStorage_ = settingsEdit_.pspStorage;
    pspSetupFocus_ = (pspSetupTarget_ == ::psvitaalive::PspTarget::LiveArea) ? 0 : 1;
    diagnostics::log("[UI] PSP/PS1 setup wizard opened");
}

void FullCatalogScreen::applyPspLiveAreaPluginGateOrRun(bool forInstallAll, int itemIndex, int linkDetailIndex) {
    if (!guardCatalogAction()) return;
    if (itemIndex < 0 || itemIndex >= (int)catalogView().size()) return;
    const CatalogItem& item = catalogView()[itemIndex];

    if (forInstallAll) {
        openInstallAllWizard();
        return;
    }
    if (linkDetailIndex < 0 || linkDetailIndex >= (int)item.linkDetails.size()) return;
    const CatalogLink& l = item.linkDetails[linkDetailIndex];
    if (!linkAction_ || !actionableLink(l)) return;
    // Download-capable links include plugins that normally open a consent
    // dialog; warn offline users before showing any of those dialogs.
    if (const char* offline = downloadPreflightStatusKey(queryLinkConnectivity())) {
        showToast(::psvitaalive::L(offline), 5600);
        return;
    }

    if (state_.catalog == CatalogType::PspGames && isDlcTypeLink(l)
        && settingsEdit_.pspTarget == ::psvitaalive::PspTarget::Adrenaline
        && settingsEdit_.pspMediaFormat == ::psvitaalive::PspMediaFormat::Iso) {
        showToast(::psvitaalive::L(::psvitaalive::TextId::PspDlcBlocked), 3600);
        diagnostics::log("[UI] blocked PSP DLC install: Adrenaline + ISO mode");
        return;
    }
    if ((state_.catalog == CatalogType::PspGames || state_.catalog == CatalogType::Ps1Games)
        && settingsEdit_.pspTarget == ::psvitaalive::PspTarget::LiveArea) {
        const bool noPspEmuDrmReady =
            pluginsStatus_.nopspemudrmKern && pluginsStatus_.nopspemudrmUser;
        if (!noPspEmuDrmReady) {
            showToast(::psvitaalive::L(::psvitaalive::TextId::PspLiveAreaNeedsNoPspEmuDrm), 6500);
            diagnostics::log(std::string("[UI] blocked PSP/PS1 LiveArea download: NoPspEmuDrm incomplete")
                             + " kern=" + std::to_string(pluginsStatus_.nopspemudrmKern ? 1 : 0)
                             + " user=" + std::to_string(pluginsStatus_.nopspemudrmUser ? 1 : 0));
            return;
        }
    }
    // Catalog Plugin links require explicit consent even for required plugins.
    // Startup essential-plugin installs use a separate trusted workflow.
    if (isPluginTypeLink(l)) {
        pluginChoiceWasInstalled_ = isPluginAlreadyInstalled(l);
        pluginChoiceItemIndex_ = itemIndex;
        pluginChoiceLinkIndex_ = linkDetailIndex;
        // Do not default to overwriting an installed plugin, even if required.
        pluginChoiceFocus_ = pluginChoiceWasInstalled_ ? 1
            : (l.pluginRequirement == CatalogLink::PluginRequirement::Required ? 0 : 1);
        refreshPluginChoiceConflicts(l);
        pluginChoiceModal_ = true;
        touchDown_ = false;
        diagnostics::log(std::string("[UI] Plugin consent requested (single): ") +
                         l.name + (pluginChoiceWasInstalled_ ? " (installed, version unknown)" : ""));
        return;
    }
    if (linkAction_(item, l)) exitLinkNavigation();
}

void FullCatalogScreen::closePspSetupWizard(bool confirm) {
    if (!pspSetupModal_) return;
    if (!confirm) {
        pspSetupModal_ = false;
        diagnostics::log("[UI] PSP/PS1 setup wizard cancelled");
        pspSetupPendingInstallAll_ = false;
        pspSetupPendingItemIndex_ = -1;
        pspSetupPendingLinkIndex_ = -1;
        return;
    }
    if (!guardCatalogAction()) return;
    // LiveArea without NoPspEmuDrm: keep modal open, do not save, explain options.
    if (pspSetupTarget_ == ::psvitaalive::PspTarget::LiveArea) {
        pluginsStatus_ = ::psvitaalive::PluginDetector::scan();
        if (!(pluginsStatus_.nopspemudrmKern && pluginsStatus_.nopspemudrmUser)) {
            showToast(::psvitaalive::L(::psvitaalive::TextId::PspSetupLiveAreaBlocked), 7500);
            diagnostics::log("[UI] PSP setup blocked: LiveArea selected without NoPspEmuDrm — modal stays open");
            return;
        }
    }
    pspSetupModal_ = false;
    settingsEdit_.pspTarget = pspSetupTarget_;
    settingsEdit_.pspMediaFormat = (pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline)
        ? pspSetupMedia_ : settingsEdit_.pspMediaFormat;
    if (pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline)
        settingsEdit_.pspStorage = pspSetupStorage_;
    settingsEdit_.pspSetupDone = true;
    if (settingsSave_) settingsSave_(settingsEdit_);
    diagnostics::log(std::string("[UI] PSP/PS1 setup saved target=")
                     + ::psvitaalive::AppSettings::toString(settingsEdit_.pspTarget)
                     + " media=" + ::psvitaalive::AppSettings::toString(settingsEdit_.pspMediaFormat)
                     + " storage=" + ::psvitaalive::AppSettings::toString(settingsEdit_.pspStorage));

    const bool forAll = pspSetupPendingInstallAll_;
    const int itemIndex = pspSetupPendingItemIndex_;
    const int linkIndex = pspSetupPendingLinkIndex_;
    pspSetupPendingInstallAll_ = false;
    pspSetupPendingItemIndex_ = -1;
    pspSetupPendingLinkIndex_ = -1;
    applyPspLiveAreaPluginGateOrRun(forAll, itemIndex, linkIndex);
}

void FullCatalogScreen::changeCatalog(int d){
    // Reject before releasing textures or discarding the current catalog.
    if(queueProtected_) { showToast(::psvitaalive::L("QUEUE_CATALOG_LOCK"),5600); return; }
    if(catalogWorkExcluded() || storageVisible_ || installedDataVisible_ || storageWorker_ >= 0 || installedDataWorker_ >= 0) return;
    if(catalogLoading_||installProgressActive_||isTransitioning())return;
    if(catalogSwitchCooldownFrames_>0)return;

    const uint64_t switchStartedUs=sceKernelGetProcessTimeWide();

    // Drain any pending texture frees before switching (do not soft-skip the input).
    if(!deferredFreeTextures_.empty()){
        vita2d_wait_rendering_done();
        while(!deferredFreeTextures_.empty()){
            vita2d_texture* t=deferredFreeTextures_.front();
            deferredFreeTextures_.erase(deferredFreeTextures_.begin());
            if(t)vita2d_free_texture(t);
        }
    }

    const uint64_t nowMs=sceKernelGetProcessTimeWide()/1000ULL;
    if(lastCatalogSwitchMs_!=0 && nowMs>=lastCatalogSwitchMs_ &&
       (nowMs-lastCatalogSwitchMs_)<CATALOG_SWITCH_MIN_MS){
        return;
    }

    int v=(int)state_.catalog+d,c=(int)CatalogType::Count;
    if(v<0)v=c-1;if(v>=c)v=0;
    CatalogType n=(CatalogType)v;
    if(n==state_.catalog)return;

    const CatalogType previous = state_.catalog;
    // Ask the loader before changing the tab, focus, textures or payload.
    // A transfer may start between UI frames; request() decides atomically.
    catalogLoading_=true;
    if(catalogChange_ && !catalogChange_(n, previous, allItems_)){
        catalogLoading_=false;
        showToast(::psvitaalive::L(::psvitaalive::TextId::LockedCannotSwitchCatalog), 2600);
        return;
    }

    if(state_.mode!=UiMode::FULL_CATALOG){
        exitLinkNavigation();
        state_.mode=UiMode::FULL_CATALOG;
        state_.activePanel=UiPanel::Catalog;
        state_.detailScroll=0;
        releaseScreenshotTextures();
    }

    // Accepted request: now update the visible navigation state.
    beginCatalogLoadMeasurement(switchStartedUs);
    catalogLoadingLabel_=catalogName(n);
    catalogLoadingCurrent_=0;
    catalogLoadingTotal_=0;
    catalogLoadingMessage_=::psvitaalive::L(::psvitaalive::TextId::CheckingCatalogCache);
    catalogError_.clear();
    showToast(std::string(::psvitaalive::L(::psvitaalive::TextId::LoadingCatalog)) + " " + catalogName(n) + "...", 2200);
    resetUpdateScan(true);
    state_.catalog=n;
    navigationFocus_.catalog();
    std::vector<CatalogItem>().swap(items_);
    // The Homebrew inspector is rebuilt on demand; don't keep its metadata
    // while browsing another catalog. Never touch worker-owned candidates.
    if (n != CatalogType::Homebrew && !storageVisible_ && !installedDataVisible_ &&
        storageWorker_ < 0 && installedDataWorker_ < 0)
        std::vector<::psvitaalive::storage::InstalledDataApp>().swap(installedDataCandidates_);
    // The accepted loader request has retained or released the outgoing
    // payload. Also clear it for the no-callback fallback.
    std::vector<CatalogItem>().swap(allItems_);
    state_.focusIndex=0;
    state_.catalogScrollRow=0;
    releaseTextures();
    installStatusCache_.clear();
    catalogSwitchCooldownFrames_=CATALOG_SWITCH_COOLDOWN_FRAMES;
    lastCatalogSwitchMs_=nowMs;
    installStatusWarmupUntilMs_=nowMs+1500ULL;

    if(catalogChange_) return;
    setActiveCatalog(n);
    catalogLoading_=false;
}
bool FullCatalogScreen::isTransitioning()const{return state_.mode==UiMode::OPENING_DETAIL||state_.mode==UiMode::CLOSING_DETAIL;}
void FullCatalogScreen::refreshDetailPluginStatus() {
    detailPluginInstalled_.clear();
    const int i = selectedIndex();
    if (i < 0 || i >= static_cast<int>(catalogView().size())) return;
    const auto& links = catalogView()[i].linkDetails;
    detailPluginInstalled_.resize(links.size(), false);
    for (size_t n = 0; n < links.size(); ++n) {
        if (isPluginTypeLink(links[n]))
            detailPluginInstalled_[n] = isPluginAlreadyInstalled(links[n]);
    }
}
void FullCatalogScreen::startOpeningDetail(){if(state_.mode!=UiMode::FULL_CATALOG||catalogLoading_||installProgressActive_||selectedIndex()<0)return;refreshDetailPluginStatus();state_.detailScroll=0;state_.linkFocus=-1;state_.linkNavigation=false;state_.transitionStart=sceKernelGetProcessTimeWide();gallery_.reset();galleryItemId_.clear();state_.mode=UiMode::OPENING_DETAIL;state_.catalogScrollRow=std::max(0,std::min(state_.focusIndex,static_cast<int>(catalogView().size())-visibleRowsSplit()));visualCatalogScroll_=catalogScrollTarget();}void FullCatalogScreen::startClosingDetail(){
    if(state_.mode!=UiMode::SPLIT_DETAIL)return;
    exitLinkNavigation();
    gallery_.reset();galleryItemId_.clear();
    state_.transitionStart=sceKernelGetProcessTimeWide();
    state_.mode=UiMode::CLOSING_DETAIL;
    
}float FullCatalogScreen::transitionProgress()const{
    if(!isTransitioning())return 1.0f;
    uint64_t e=sceKernelGetProcessTimeWide()-state_.transitionStart;
    float t=std::max(0.0f,std::min(1.0f,(float)e/(float)(TRANSITION_MS*1000)));
    return easeInOut(t);
}void FullCatalogScreen::updateTransition(){
    if(!isTransitioning()||transitionProgress()<1.0f)return;
    const bool closing=(state_.mode==UiMode::CLOSING_DETAIL);
    const bool opening = (state_.mode == UiMode::OPENING_DETAIL);
    state_.mode = opening ? UiMode::SPLIT_DETAIL : UiMode::FULL_CATALOG;
    // The highlighted header item or first link is actionable immediately.
    state_.activePanel = opening ? UiPanel::Detail : UiPanel::Catalog;
    communityHeaderFocus_=false;
    if(opening){
        const int i=selectedIndex();
        if(i>=0&&!communityCatalogKey(state_.catalog,catalogView()[i].id).empty()){
            communityHeaderFocus_=true;communityRatings_=false;
        }else if(i>=0)focusDetailLink(0);
    }
    clampCatalogScroll();
    visualCatalogScroll_=catalogScrollTarget();
    if(closing){
        releaseScreenshotTextures();
        catalogSwitchCooldownFrames_=2;
        
    }
}
void FullCatalogScreen::handleTouch() {
    if (isTransitioning()) return;

    SceTouchData td{};
    const int touchRet = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1);
    if(spaceWarningTouchAwaitRelease_) {
        if(touchRet>0 && td.reportNum==0)spaceWarningTouchAwaitRelease_=false;
        return;
    }
    if (panelRevealActive()) return;
    if (panelRevealTouchAwaitRelease_) {
        if (touchRet > 0 && td.reportNum == 0) panelRevealTouchAwaitRelease_=false;
        return;
    }
    if (queueVisible_) { if(touchRet>0) handleQueueTouch(td); return; }
    if(updateCenterVisible_) { if(touchRet>0)handleUpdateTouch(td);return; }
    if(communityVisible_){if(touchRet>0)handleCommunityTouch(td);return;}
    if (touchRet > 0 && td.reportNum > 0) navigationFocus_.touch();
    if (archiveWarningVisible_) {
        if (touchRet > 0 && td.reportNum > 0) {
            touchDown_ = true;
        } else if (touchDown_) {
            touchDown_ = false;
            archiveWarningVisible_ = false;
            archiveWarningDownload_ = false;
            diagnostics::log("[UI] Archive.org warning dismissed by touch");
        }
        return; // Never leak a modal touch into catalog/install actions.
    }
    if (touchRet <= 0) {
        if (gProtectionTouchConsumeUntilRelease) gProtectionTouchConsumeUntilRelease = false;
        return;
    }

    // A touch may wake the protection screen too, but never leaks into the
    // underlying download/install controls. Consume until the finger is released.
    if (gProtectionTouchConsumeUntilRelease) {
        if (td.reportNum <= 0) gProtectionTouchConsumeUntilRelease = false;
        return;
    }
    if (gProtectionActive) {
        if (td.reportNum > 0) {
            protectionDismiss();
            gProtectionTouchConsumeUntilRelease = true;
            touchDown_ = false;
            touchMoved_ = false;
            touchAccumY_ = 0.f;
        }
        return;
    }

    // Vita front touch is typically 1920x1088 logical units.
    auto mapX = [](int tx) { return tx * SCREEN_W / 1920; };
    auto mapY = [](int ty) { return ty * SCREEN_H / 1088; };
    auto hit = [](int x, int y, int rx, int ry, int rw, int rh) {
        return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
    };

    // Touch drag scrolls only the right-hand instructions; QR/URL stay fixed.
    if (webQrVisible_) {
        if (td.reportNum <= 0) {
            if (touchDown_ && !touchMoved_ &&
                hit(touchStartX_, touchStartY_, WEB_QR_BTN_X, WEB_QR_BTN_Y,
                    WEB_QR_BTN_W, WEB_QR_BTN_H))
                closeWebQrModal();
            touchDown_ = touchMoved_ = false;
            return;
        }
        const int x = mapX(td.report[0].x), y = mapY(td.report[0].y);
        if (!touchDown_) {
            touchDown_ = true; touchStartX_ = x; touchStartY_ = y;
            touchLastY_ = y;
            touchMoved_ = false;
        } else {
            const int delta = touchLastY_ - y;
            if (std::abs(x-touchStartX_) > 13 || std::abs(y-touchStartY_) > 13)
                touchMoved_ = true;
            if (touchStartX_ >= WEB_QR_HELP_X && touchStartX_ <= WEB_QR_HELP_X+WEB_QR_HELP_W
                && touchStartY_ >= WEB_QR_HELP_TOP && touchStartY_ <= WEB_QR_HELP_BOTTOM)
                scrollWebQrHelp(delta);
            touchLastY_ = y;
        }
        return;
    }
    if(const int mode=spaceWarningMode()) {
        if(td.reportNum>0) {
            const int x=mapX(td.report[0].x),y=mapY(td.report[0].y);
            if(!touchDown_){touchDown_=true;touchStartX_=x;touchStartY_=y;touchMoved_=false;}
            else if(std::abs(x-touchStartX_)>16 || std::abs(y-touchStartY_)>16)touchMoved_=true;
        } else if(touchDown_) {
            const bool moved=touchMoved_;touchDown_=touchMoved_=false;
            if(!moved) {
                const int w=mode==2?820:900,h=mode==2?460:508;
                const bool storage=spaceWarningStorageAvailable();
                const bool web=spaceWarningWebTarget()!=nullptr;
                const SpaceWarningButtons b((SCREEN_W-w)/2,(SCREEN_H-h)/2,w,h,storage,web);
                if(storage && hit(touchStartX_,touchStartY_,b.storageX,b.y,b.storageW,b.h))closeSpaceWarning(true);
                else if(web && hit(touchStartX_,touchStartY_,b.webX,b.y,b.webW,b.h))openSpaceWarningWeb();
                else if(hit(touchStartX_,touchStartY_,b.closeX,b.y,b.closeW,b.h))closeSpaceWarning(false);
            }
        }
        return;
    }
    if(galleryGestureBlocked_){
        if(td.reportNum==0){galleryGestureBlocked_=false;touchDown_=false;galleryModalTouch_=false;}
        return;
    }
    if(gallery_.modalActive()){
        if(gallery_.viewer!=DetailGalleryState::Viewer::Open){galleryGestureBlocked_=td.reportNum>0;return;}
        if(td.reportNum>0){
            const int px=mapX(td.report[0].x),py=mapY(td.report[0].y);
            if(!galleryModalTouch_){galleryModalTouch_=true;galleryTouchX_=px;galleryTouchY_=py;}
            galleryTouchLastX_=px;
        }else if(galleryModalTouch_){
            galleryModalTouch_=false;
            const int delta=galleryTouchLastX_-galleryTouchX_;
            const auto m=DetailExpandedLayout::modal,im=DetailExpandedLayout::modalImage;
            if(std::abs(delta)>=45 && im.contains(galleryTouchX_,galleryTouchY_))
                changeGallery(gallery_.index+(delta<0?1:-1));
            else if(std::abs(delta)<20){
                if(galleryTouchY_>=m.y+m.h-36&&galleryTouchX_<m.x+220)
                    gallery_.close(sceKernelGetProcessTimeWide());
                else if(galleryTouchY_>=im.y&&galleryTouchY_<im.y+im.h){
                    if(galleryTouchX_>=m.x&&galleryTouchX_<im.x)changeGallery(gallery_.index-1);
                    else if(galleryTouchX_>=im.x+im.w&&galleryTouchX_<m.x+m.w)changeGallery(gallery_.index+1);
                }
            }
        }
        return;
    }

    // Touch scroll follows the pane in which the gesture began. The form's
    // long description has its own inner scrollbar; other swipes move the form.
    if (reportConfirmVisible_) {
        const auto rect=feedbackFormRects(!feedbackAppName_.empty(),
            feedbackAppNameLines_.size(),feedbackNoticeLines_.size());
        auto inPane=[&](int x,int y,int px,int pw) {
            return hit(x,y,px,FB_VIEW_Y,pw,FB_VIEW_H);
        };
        if(td.reportNum>0) {
            const int px=mapX(td.report[0].x),py=mapY(td.report[0].y);
            if(!touchDown_) {
                touchDown_=true;touchStartX_=px;touchStartY_=py;
                touchLastY_=py;touchMoved_=false;
            } else {
                if(std::abs(px-touchStartX_)>14||std::abs(py-touchStartY_)>14)
                    touchMoved_=true;
                if(touchMoved_&&!feedbackSending_) {
                    const int delta=touchLastY_-py;
                    if(inPane(touchStartX_,touchStartY_,FB_INFO_X,FB_INFO_W)) {
                        feedbackPanel_=0;
                        feedbackInfoScrollY_+=delta;
                    } else if(inPane(touchStartX_,touchStartY_,FB_FORM_X,FB_FORM_W)) {
                        feedbackPanel_=1;
                        const int initialBodyY=rect.bodyY-
                            static_cast<int>(feedbackFormVisualY_);
                        const int maxBodyScroll=std::max(0,
                            static_cast<int>(feedbackWrapped_.size())*27-FB_BODY_TEXT_H);
                        if(hit(touchStartX_,touchStartY_,
                               FB_FORM_FIELD_X,initialBodyY,FB_FORM_FIELD_W,FB_BODY_H)
                           &&maxBodyScroll>0) {
                            // Forward the unused drag to the outer form once
                            // the description reaches its top or bottom.
                            const auto next=feedbackApplyNestedScroll(
                                feedbackScrollY_,maxBodyScroll,feedbackFormScrollY_,
                                std::max(0,rect.contentH-FB_VIEW_H),delta);
                            feedbackScrollY_=next.inner;
                            feedbackFormScrollY_=next.outer;
                        } else {
                            feedbackFormScrollY_+=delta;
                        }
                    }
                    clampFeedbackPanelScroll();
                }
                touchLastY_=py;
            }
        } else if(touchDown_) {
            const int px=touchStartX_,py=touchStartY_;
            const bool moved=touchMoved_;
            touchDown_=false;touchMoved_=false;
            if(moved||feedbackSending_)return;
            if(hit(px,py,FB_FORM_FIELD_X,FB_ACTION_Y,284,FB_ACTION_H)){
                feedbackPanel_=1;feedbackFocus_=3;sendManualFeedbackFromForm();
            }else if(hit(px,py,FB_FORM_FIELD_X+296,FB_ACTION_Y,
                          FB_FORM_FIELD_W-296,FB_ACTION_H)){
                closeReportConfirm();
            }else if(inPane(px,py,FB_INFO_X,FB_INFO_W)){
                feedbackPanel_=0;
            }else if(inPane(px,py,FB_FORM_X,FB_FORM_W)){
                feedbackPanel_=1;
                const int contentY=py+static_cast<int>(feedbackFormVisualY_);
                if(hit(px,contentY,FB_FORM_FIELD_X,rect.typeY,
                       FB_FORM_FIELD_W/2-5,40)){
                    feedbackFocus_=0;setFeedbackSuggestion(false);
                }else if(hit(px,contentY,FB_FORM_FIELD_X+FB_FORM_FIELD_W/2+5,
                             rect.typeY,FB_FORM_FIELD_W/2-5,40)){
                    feedbackFocus_=0;setFeedbackSuggestion(true);
                }else if(hit(px,contentY,FB_FORM_FIELD_X,rect.titleY,
                             FB_FORM_FIELD_W,46)){
                    feedbackFocus_=1;openFeedbackKeyboard(1);
                }else if(hit(px,contentY,FB_FORM_FIELD_X,rect.bodyY,
                             FB_FORM_FIELD_W,FB_BODY_H)){
                    feedbackFocus_=2;openFeedbackKeyboard(2);
                }
            }
        }
        return;
    }

    if (installedDataVisible_) {
        constexpr int w=InstalledDataLayout::width,h=InstalledDataLayout::height,
            ROW=InstalledDataLayout::rowHeight,VISIBLE=InstalledDataLayout::visibleRows;
        const int ox=(SCREEN_W-w)/2,oy=(SCREEN_H-h)/2;
        if(td.reportNum>0) {
            const int px=mapX(td.report[0].x),py=mapY(td.report[0].y);
            if(!touchDown_) {
                touchDown_=true;touchStartX_=px;touchStartY_=py;
                touchLastY_=py;touchMoved_=false;touchAccumY_=0.f;
            }else{
                const int dy=py-touchLastY_;
                touchLastY_=py;
                if(std::abs(px-touchStartX_)>20||std::abs(py-touchStartY_)>20)
                    touchMoved_=true;
                // Scroll the names of ALL catalog users in the deletion
                // warning without requiring a button press or changing focus.
                if (touchMoved_ && installedDataConfirm_ &&
                    installedDataShareLabels_.size()>3) {
                    constexpr int dialogW=InstalledDataLayout::confirmWidth,dialogH=InstalledDataLayout::confirmHeight;
                    const int dx=(SCREEN_W-dialogW)/2,dy0=(SCREEN_H-dialogH)/2;
                    if(touchStartX_>=dx+22 && touchStartX_<=dx+dialogW-22 &&
                       touchStartY_>=dy0+274 && touchStartY_<dy0+367) {
                        touchAccumY_+=static_cast<float>(dy);
                        const int limit=static_cast<int>(
                            installedDataShareLabels_.size())-3;
                        while(touchAccumY_<=-26.f){
                            touchAccumY_+=26.f;
                            installedDataShareScroll_=std::min(limit,installedDataShareScroll_+1);
                        }
                        while(touchAccumY_>=26.f){
                            touchAccumY_-=26.f;
                            installedDataShareScroll_=std::max(0,installedDataShareScroll_-1);
                        }
                    }
                }
                // Match catalog swipes: accumulate movement across frames;
                // each 48 px moves one focused row, including slow drags.
                if(touchMoved_&&(installedDataWorker_<0||installedDataAction_==-3)&&
                   !installedDataDetail_&&!installedDataConfirm_&&!installedDataResultVisible_&&
                   touchStartX_>=ox+23&&touchStartX_<=ox+w-23&&
                   touchStartY_>=oy+140&&touchStartY_<oy+140+VISIBLE*ROW){
                    touchAccumY_+=static_cast<float>(dy);
                    const int count=static_cast<int>(installedDataVisibleRows_.size());
                    while(touchAccumY_<=-48.f) {
                        touchAccumY_+=48.f;
                        installedDataListFocus_=std::min(std::max(0,count-1),
                            installedDataListFocus_+1);
                    }
                    while(touchAccumY_>=48.f) {
                        touchAccumY_-=48.f;
                        installedDataListFocus_=std::max(0,installedDataListFocus_-1);
                    }
                    if(installedDataListFocus_<installedDataScroll_)
                        installedDataScroll_=installedDataListFocus_;
                    if(installedDataListFocus_>=installedDataScroll_+VISIBLE)
                        installedDataScroll_=installedDataListFocus_-VISIBLE+1;
                }
            }
        }else if(touchDown_){
            const int px=touchStartX_,py=touchStartY_;
            const bool moved=touchMoved_;
            touchDown_=touchMoved_=false;touchAccumY_=0.f;
            if(installedDataWorker_>=0 && installedDataAction_!=-3){
                if(!moved && installedDataAction_<0 && py>oy+h-55)
                    installedDataScanProgress_.cancelRequested.store(
                        true,std::memory_order_release);
                return;
            }
            if(moved)return;
            if(installedDataResultVisible_){
                if(hit(px,py,ox+30,oy+381,w-60,62) || py>oy+h-55)
                    finishInstalledDataResult();
                return;
            }
            if(installedDataConfirm_){
                // The confirmation dialog is intentionally smaller than the
                // installed-data browser. Keep touch targets in exact sync
                // with drawInstalledDataOverlay() and controller actions.
                constexpr int dialogW=InstalledDataLayout::confirmWidth,dialogH=InstalledDataLayout::confirmHeight,buttonW=244,gap=22;
                const int dialogX=(SCREEN_W-dialogW)/2;
                const int dialogY=(SCREEN_H-dialogH)/2;
                const int firstX=dialogX+(dialogW-(buttonW*2+gap))/2;
                const int buttonY=dialogY+dialogH-59;
                if(hit(px,py,firstX,buttonY,buttonW,46))
                    installedDataConfirm_=false;
                else if(hit(px,py,firstX+buttonW+gap,buttonY,buttonW,46))
                    activateInstalledDataSelection();
                else if(hit(px,py,dialogX+30,dialogY+274,dialogW-60,93) &&
                        installedDataShareLabels_.size()>3) {
                    const int maxScroll=static_cast<int>(
                        installedDataShareLabels_.size())-3;
                    if(py<dialogY+320)
                        installedDataShareScroll_=std::max(0,installedDataShareScroll_-1);
                    else
                        installedDataShareScroll_=std::min(maxScroll,installedDataShareScroll_+1);
                }else if(!hit(px,py,dialogX,dialogY,dialogW,dialogH))
                    installedDataConfirm_=false;
                return;
            }
            if(!installedDataDetail_){
                if(hit(px,py,ox+23,oy+140,w-46,VISIBLE*ROW)){
                    const int row=(py-(oy+140))/ROW+installedDataScroll_;
                    if(row>=0&&row<(int)installedDataVisibleRows_.size()){
                        installedDataListFocus_=row;
                        activateInstalledDataSelection();
                    }
                }else if(py>oy+h-55)closeInstalledDataMenu();
            }else{
                if(hit(px,py,ox+24,oy+341,w-48,28)){
                    if(installedDataWorker_>=0)
                        showToast(::psvitaalive::L("ID_SCAN_FINISHING"),2800);
                    else startInstalledDataOperation(-2);
                    return;
                }
                const ::psvitaalive::storage::InstalledDataApp* app=nullptr;
                for(const auto& candidate:installedDataSnapshot_.apps)
                    if(candidate.titleId==installedDataTargetId_){
                        app=&candidate;
                        break;
                    }
                bool hasData=false;
                if(app)for(const auto& p:app->paths)hasData=hasData||p.exists;
                const bool canApp=app&&app->packagePresent&&app->titleId!="PSVAS1178";
                const bool canData=app&&hasData&&
                    ::psvitaalive::storage::installedDataCanOfferExternalDelete(*app);
                const int count=(canApp?1:0)+(canData?1:0)+((canApp&&canData)?1:0);
                const int buttonW=count==1?420:260;
                const int firstX=ox+(w-count*buttonW-(count-1)*12)/2;
                for(int action=0;action<3;action++){
                    const int slot=::psvitaalive::storage::installedDataActionSlot(
                        action,canApp,canData);
                    if(slot<0)continue;
                    if(hit(px,py,firstX+slot*(buttonW+12),oy+382,buttonW,61)){
                        installedDataActionFocus_=action;
                        activateInstalledDataSelection();
                        break;
                    }
                }
                if(py>oy+h-55){
                    if(installedDataPreferredId_.empty())installedDataDetail_=false;
                    else closeInstalledDataMenu();
                }
            }
        }
        return;
    }

    if (storageVisible_) {
        using Layout=StorageLayout;
        constexpr int w=Layout::width,h=Layout::height,viewportH=Layout::viewportHeight;
        const int ox=(SCREEN_W-w)/2,oy=(SCREEN_H-h)/2;
        const int listTop=oy+Layout::listOffset,listBottom=listTop+viewportH;
        if (td.reportNum>0) {
            const int px=mapX(td.report[0].x),py=mapY(td.report[0].y);
            if(!touchDown_) {
                touchDown_=true;
                touchStartX_=px;touchStartY_=py;touchLastY_=py;touchMoved_=false;
            } else {
                if(std::abs(px-touchStartX_)>13 || std::abs(py-touchStartY_)>13)
                    touchMoved_=true;
                if(touchMoved_ && storageWorker_<0 &&
                   touchStartY_>=listTop && touchStartY_<listBottom) {
                    storageScrollY_+=touchLastY_-py;
                    imageWorkResumeAfterUs_=sceKernelGetProcessTimeWide()+IMAGE_NAV_RELEASE_GRACE_US;
                    clampStorageScroll();
                    storageConfirm_=false;
                    storagePendingAction_=-1;
                }
                touchLastY_=py;
            }
        } else if(touchDown_) {
            const int px=touchStartX_,py=touchStartY_;
            const bool moved=touchMoved_;
            touchDown_=false;touchMoved_=false;
            if(moved || storageWorker_>=0) return;
            if(!queueProtected_ && storageSnapshot_.temporaryBytes+storageSnapshot_.savedZipBytes>0 &&
               hit(px,py,ox+w-21-Layout::cleanWidth,oy+Layout::buttonOffset,
                   Layout::cleanWidth,Layout::buttonHeight)) {
                executeStorageAll();
                return;
            }
            if(hit(px,py,ox+21,listTop,w-42,viewportH)) {
                int offset=0;
                for(size_t i=0;i<storageRows_.size();++i) {
                    const auto& row=storageRows_[i];
                    const int rh=Layout::rowHeight(row.kind,row.savedZip);
                    const int left=ox+21+(row.kind==4?24:0);
                    if(px>=left && px<ox+w-38 &&
                       Layout::rowHit(py-listTop,offset,rh,storageScrollY_)) {
                        if(static_cast<int>(i)!=storageFocus_) {
                            storageFocus_=static_cast<int>(i);
                            storageConfirm_=false;
                            storagePendingAction_=-1;
                        }
                        // First tap arms deletion (when eligible), second
                        // tap confirms. Empty/protected rows remain harmless.
                        executeStorageSelection();
                        break;
                    }
                    offset+=rh;
                }
            } else if(hit(px,py,ox+21,oy+Layout::buttonOffset,
                          Layout::closeWidth,Layout::buttonHeight)) {
                if(storageConfirm_) {
                    storageConfirm_=false;
                    storagePendingAction_=-1;
                } else closeStorageMenu();
            }
        }
        return;
    }

    // Saved ZIP actions own touch input; never pass a tap to the catalog.
    if (savedZipActionVisible_) {
        if (td.reportNum > 0) {
            const int px=mapX(td.report[0].x), py=mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_=true; touchStartX_=px; touchStartY_=py; touchMoved_=false;
            } else if (std::abs(px-touchStartX_)>18 || std::abs(py-touchStartY_)>18) {
                touchMoved_=true;
            }
        } else if (touchDown_) {
            const int px=touchStartX_, py=touchStartY_;
            const bool moved=touchMoved_;
            touchDown_=false; touchMoved_=false;
            if (!moved) {
                const int bx=(SCREEN_W-720)/2+45, by=(SCREEN_H-395)/2+182;
                const int count=savedZipActionDeleteConfirm_?2:3;
                for (int n=0;n<count;++n) {
                    if (hit(px,py,bx,by+n*62,630,50)) {
                        const int choice=savedZipActionDeleteConfirm_?(n==0?1:2):n;
                        resolveSavedZipAction(choice);
                        break;
                    }
                }
            }
        }
        return;
    }

    // The grid owns touch until it closes; separators and empty tiles are inert.
    if(filterModalOpen_){
        if(td.reportNum>0){
            const int px=mapX(td.report[0].x),py=mapY(td.report[0].y);
            if(!touchDown_){
                touchDown_=true;touchStartX_=px;touchStartY_=touchLastY_=py;
                touchMoved_=false;touchAccumY_=0.f;
            }else{
                const int dy=py-touchLastY_;touchLastY_=py;
                if(std::abs(px-touchStartX_)>14||std::abs(py-touchStartY_)>14)touchMoved_=true;
                if(touchMoved_){
                    touchAccumY_+=static_cast<float>(dy);
                    constexpr float step=56.f;
                    const int rows=static_cast<int>(touchAccumY_/step);
                    if(rows){
                        int count=0;
                        const auto* options=filterOptionsForCatalog(count);
                        const auto grid=filter_grid::layout(options,count,ContentFilter::Heading);
                        filterScrollRow_=grid.clampRow(filterScrollRow_-rows);
                        touchAccumY_-=static_cast<float>(rows)*step;
                        filterFocus_=grid.keepVisible(filterFocus_,filterScrollRow_);
                    }
                }
            }
        }else if(touchDown_){
            const int px=touchStartX_,py=touchStartY_;
            const bool dragged=touchMoved_;
            touchDown_=touchMoved_=false;touchAccumY_=0.f;
            if(!dragged){
                if(!hit(px,py,FILTER_MODAL_X,FILTER_MODAL_Y,FILTER_MODAL_W,FILTER_MODAL_H))closeFilterMenu();
                else {
                    int count=0;
                    const auto* options=filterOptionsForCatalog(count);
                    const auto grid=filter_grid::layout(options,count,ContentFilter::Heading);
                    selectFilterOption(grid.hitSlot(px-FILTER_GRID_X,py-FILTER_GRID_Y,
                        static_cast<int>(filterVisualScroll_+.5f)));
                }
            }
        }
        return;
    }

    // Block all underlying UI while reboot modal is up (only Restart button is live).
    if (pluginRebootModal_) {
        if (td.reportNum <= 0) {
            if (touchDown_ && !touchMoved_) {
                // Must match drawPluginRebootOverlay() exactly.
                const int w = 820, h = 408;
                const int ox = (SCREEN_W - w) / 2, oy = (SCREEN_H - h) / 2;
                const int bx = ox + 28, by = oy + h - 84, bw = w - 56, bh = 54;
                if (hit(touchStartX_, touchStartY_, bx, by, bw, bh)) {
                    diagnostics::log("[UI] Plugin reboot modal: soft reset (touch release)");
                    scePowerRequestColdReset();
                }
            }
            touchDown_ = false;
            return;
        }
        const int x = mapX(td.report[0].x);
        const int y = mapY(td.report[0].y);
        if (!touchDown_) {
            touchDown_ = true;
            touchStartX_ = x;
            touchStartY_ = y;
            touchMoved_ = false;
        } else {
            if (std::abs(x - touchStartX_) > 18 || std::abs(y - touchStartY_) > 18) touchMoved_ = true;
        }
        return;
    }

    // Per-link plugin consent: touches never pass to the catalog underneath.
    if (pluginChoiceModal_) {
        if (td.reportNum > 0) {
            const int x = mapX(td.report[0].x), y = mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_ = true;
                touchStartX_ = x;
                touchStartY_ = touchLastY_ = y;
                touchMoved_ = false;
                touchAccumY_ = 0.f;
            } else {
                if (std::abs(x - touchStartX_) > 18 || std::abs(y - touchStartY_) > 18)
                    touchMoved_ = true;
                if (touchMoved_ && y >= (SCREEN_H - 460) / 2 + 113 &&
                    y <= (SCREEN_H - 460) / 2 + 340) {
                    touchAccumY_ += static_cast<float>(touchLastY_ - y);
                    while (touchAccumY_ >= 24.f) {
                        pluginChoiceScrollLine_ = std::min(pluginChoiceMaxScrollLine_, pluginChoiceScrollLine_ + 1);
                        touchAccumY_ -= 24.f;
                    }
                    while (touchAccumY_ <= -24.f) {
                        pluginChoiceScrollLine_ = std::max(0, pluginChoiceScrollLine_ - 1);
                        touchAccumY_ += 24.f;
                    }
                }
                touchLastY_ = y;
            }
        } else if (touchDown_) {
            const int x = touchStartX_, y = touchStartY_;
            const bool moved = touchMoved_;
            touchDown_ = false;
            touchAccumY_ = 0.f;
            if (!moved) {
                const int w = 820, h = 460;
                const int ox = (SCREEN_W - w) / 2, oy = (SCREEN_H - h) / 2;
                const int bw = 300, bh = 55, by = oy + h - 96;
                if (hit(x, y, ox + 28, by, bw, bh)) resolveIndividualPluginChoice(true);
                else if (hit(x, y, ox + w - 28 - bw, by, bw, bh)) resolveIndividualPluginChoice(false);
            }
        }
        return;
    }

    // Essential plugins prompt
    if (essentialPluginsModal_) {
        if (td.reportNum <= 0) {
            if (touchDown_ && !touchMoved_) {
                const int w = 820, h = 460;
                const int ox = (SCREEN_W - w) / 2, oy = (SCREEN_H - h) / 2;
                const int btnH = 58, gap = 14;
                const int btnY = oy + h - 82;
                const int btnW = (w - 56 - gap) / 2;
                const int x0 = ox + 28;
                const int x1 = x0 + btnW + gap;
                if (hit(touchStartX_, touchStartY_, x0, btnY, btnW, btnH)) {
                    closeEssentialPluginsPrompt(true);
                } else if (hit(touchStartX_, touchStartY_, x1, btnY, btnW, btnH)) {
                    closeEssentialPluginsPrompt(false);
                }
            }
            touchDown_ = false;
            return;
        }
        const int x = mapX(td.report[0].x);
        const int y = mapY(td.report[0].y);
        if (!touchDown_) {
            touchDown_ = true;
            touchStartX_ = x;
            touchStartY_ = y;
            touchMoved_ = false;
        } else {
            if (std::abs(x - touchStartX_) > 18 || std::abs(y - touchStartY_) > 18) touchMoved_ = true;
        }
        return;
    }

    // First-time PSP/PS1 install method wizard: same card geometry as render.
    if (pspSetupModal_) {
        if (td.reportNum <= 0) {
            if (touchDown_ && !touchMoved_) {
                const int w = 936, h = 532;
                const int ox = (SCREEN_W - w) / 2, oy = (SCREEN_H - h) / 2;
                const int gap = 12, pad = 20;
                const int boxW = (w - pad * 2 - gap) / 2;
                const int introCount = static_cast<int>(std::min<size_t>(2,
                    wrapTextToWidth(&font_, 0.90f, ::psvitaalive::L(::psvitaalive::TextId::PspSetupIntro), w - pad * 2).size()));
                const int rowY = oy + 56 + 24 * introCount + 10;
                const int targetH = 108;
                const int mediaY = rowY + targetH + 12;
                const int mediaH = 88;
                const int storageY = mediaY + mediaH + 12;
                const int storageH = 54;
                const int px = touchStartX_, py = touchStartY_;
                if (hit(px, py, ox + pad, rowY, boxW, targetH)) {
                    pspSetupTarget_ = ::psvitaalive::PspTarget::LiveArea;
                    pspSetupFocus_ = 0;
                } else if (hit(px, py, ox + pad + boxW + gap, rowY, boxW, targetH)) {
                    pspSetupTarget_ = ::psvitaalive::PspTarget::Adrenaline;
                    pspSetupFocus_ = 1;
                } else if (pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline &&
                           hit(px, py, ox + pad, mediaY, boxW, mediaH)) {
                    pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Folder;
                    pspSetupFocus_ = 2;
                } else if (pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline &&
                           hit(px, py, ox + pad + boxW + gap, mediaY, boxW, mediaH)) {
                    pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Iso;
                    pspSetupFocus_ = 3;
                } else if (pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline &&
                           hit(px, py, ox + pad, storageY, boxW, storageH)) {
                    pspSetupStorage_ = ::psvitaalive::PspStorage::Ux0;
                    pspSetupFocus_ = 4;
                } else if (pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline &&
                           hit(px, py, ox + pad + boxW + gap, storageY, boxW, storageH)) {
                    pspSetupStorage_ = ::psvitaalive::PspStorage::Uma0;
                    pspSetupFocus_ = 5;
                }
                const int btnH = 58, btnGap = 14;
                const int btnY = oy + h - 74;
                const int btnW = (w - pad * 2 - btnGap) / 2;
                const int x0 = ox + pad, x1 = x0 + btnW + btnGap;
                if (hit(px, py, x0, btnY, btnW, btnH)) closePspSetupWizard(true);
                else if (hit(px, py, x1, btnY, btnW, btnH)) closePspSetupWizard(false);
            }
            touchDown_ = false;
            return;
        }
        const int x = mapX(td.report[0].x);
        const int y = mapY(td.report[0].y);
        if (!touchDown_) {
            touchDown_ = true;
            touchStartX_ = x;
            touchStartY_ = y;
            touchMoved_ = false;
        } else {
            if (std::abs(x - touchStartX_) > 18 || std::abs(y - touchStartY_) > 18) touchMoved_ = true;
        }
        return;
    }

    // --- First-run theme setup: scroll grid + tap theme / Save ---
    if (themeSetupVisible_) {
        const int themeCount = static_cast<int>(::psvitaalive::ColorTheme::Count);
        using P=ThemePickerLayout;
        constexpr int cols=P::cols,btnW=P::btnW,btnH=P::btnH,gapX=P::gapX,gapY=P::gapY,gridW=P::gridW;
        const int rows = (themeCount + cols - 1) / cols;
        constexpr int ow=P::w,oh=P::h;
        const int ox = (SCREEN_W - ow) / 2, oy = (SCREEN_H - oh) / 2;
        const int gridTop = oy + P::top;
        const int gridBottom = oy + P::bottom;
        const int gridH = gridBottom - gridTop;
        const int rowH = btnH + gapY;
        const int visibleRows = std::max(1, gridH / rowH);
        const int maxScroll = std::max(0, rows - visibleRows);
        const int gridX = ox + (ow - gridW) / 2;
        constexpr int saveW=P::saveW,saveH=P::saveH;
        const int saveX = ox + (ow - saveW) / 2;
        const int saveY = oy + P::saveY;

        if (td.reportNum > 0) {
            const int px = mapX(td.report[0].x);
            const int py = mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_ = true;
                touchStartX_ = px;
                touchStartY_ = py;
                touchLastY_ = py;
                touchMoved_ = false;
                touchAccumY_ = 0.f;
            } else {
                const int dy = py - touchLastY_;
                touchLastY_ = py;
                if (std::abs(px - touchStartX_) > 14 || std::abs(py - touchStartY_) > 14)
                    touchMoved_ = true;
                // Same as main catalog / D-Pad: drag steps move focus (grid rows + Save)
                if (touchMoved_) {
                    constexpr float kScrollPx = 48.f;
                    touchAccumY_ += static_cast<float>(dy);
                    auto afterMove = [&]() {
                        clampThemePickerScroll(themeSetupFocus_, themeSetupScrollRow_, themeCount, cols, visibleRows);
                    };
                    while (touchAccumY_ <= -kScrollPx) {
                        touchAccumY_ += kScrollPx;
                        // finger up → next row (like D-Pad DOWN)
                        if (themeSetupFocus_ < themeCount) {
                            const int n = themeSetupFocus_ + cols;
                            if (n < themeCount) themeSetupFocus_ = n;
                            else themeSetupFocus_ = themeCount; // Save button
                        }
                        afterMove();
                    }
                    while (touchAccumY_ >= kScrollPx) {
                        touchAccumY_ -= kScrollPx;
                        // finger down → previous row (like D-Pad UP)
                        if (themeSetupFocus_ == themeCount) {
                            themeSetupFocus_ = std::max(0, themeCount - 1);
                        } else if (themeSetupFocus_ >= cols) {
                            themeSetupFocus_ -= cols;
                        }
                        afterMove();
                    }
                }
                (void)maxScroll;
                (void)rowH;
            }
        } else if (touchDown_) {
            const int px = touchStartX_, py = touchStartY_;
            const bool wasMoved = touchMoved_;
            touchDown_ = false;
            touchAccumY_ = 0.f;
            if (!wasMoved) {
                if (hit(px, py, saveX, saveY, saveW, saveH)) {
                    closeThemeSetup(true);
                } else if(py>=gridTop && py<gridBottom) {
                    for (int r = 0; r < rows; ++r) {
                        for (int c = 0; c < cols; ++c) {
                            const int idx = r * cols + c;
                            if (idx >= themeCount) continue;
                            const int bx = gridX + c * (btnW + gapX);
                            const int by = gridTop + (int)(((float)r - visualThemeSetupScroll_) * (float)rowH);
                            if (hit(px, py, bx, by, btnW, btnH)) {
                                themeSetupFocus_ = idx;
                                if (themeSetupAppliedFocus_ == themeSetupFocus_) {
                                    closeThemeSetup(true);
                                } else {
                                    applyThemeSetupFocus();
                                    showToast(::psvitaalive::L(::psvitaalive::TextId::ThemePreviewToast), 1800);
                                }
                                return; // one touch, one card
                            }
                        }
                    }
                }
            }
        }
        return;
    }

    // --- News modal: drag to scroll + Close tap ---
    if (newsVisible_) {
        const int ow = 700, oh = 420, ox = (SCREEN_W - ow) / 2, oy = (SCREEN_H - oh) / 2;
        const int textTop = oy + 88;
        const int textBottom = oy + oh - 56;
        const int lineH = 22;
        const int maxVisible = std::max(1, (textBottom - textTop) / lineH);
        const int total = (int)newsLines_.size();
        const int maxScroll = std::max(0, total - maxVisible);

        if (td.reportNum > 0) {
            const int x = mapX(td.report[0].x);
            const int yy = mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_ = true;
                touchStartX_ = x;
                touchStartY_ = yy;
                touchLastY_ = yy;
                touchMoved_ = false;
                touchAccumY_ = 0.f;
            } else {
                const int dy = yy - touchLastY_;
                touchLastY_ = yy;
                if (std::abs(x - touchStartX_) > 14 || std::abs(yy - touchStartY_) > 14)
                    touchMoved_ = true;
                // Finger up → content up (increase scroll). Soft sensitivity.
                touchAccumY_ += static_cast<float>(-dy);
                const float step = 18.f;
                while (touchAccumY_ >= step) {
                    if (newsScrollLine_ < maxScroll) ++newsScrollLine_;
                    touchAccumY_ -= step;
                }
                while (touchAccumY_ <= -step) {
                    if (newsScrollLine_ > 0) --newsScrollLine_;
                    touchAccumY_ += step;
                }
                if (newsScrollLine_ < 0) newsScrollLine_ = 0;
                if (newsScrollLine_ > maxScroll) newsScrollLine_ = maxScroll;
            }
        } else if (touchDown_) {
            const int x = touchStartX_, y = touchStartY_;
            const bool wasMoved = touchMoved_;
            touchDown_ = false;
            touchAccumY_ = 0.f;
            if (!wasMoved) {
                const int by = oy + oh - 48, bw = 220, bh = 36;
                const int bx = ox + (ow - bw) / 2;
                if (hit(x, y, bx - 12, by - 12, bw + 24, bh + 24))
                    closeNewsModal(newsMarkSeenOnClose_);
            }
        }
        return;
    }


    // --- Install All wizard overlay ---
    if (installAllPhase_ != InstallAllPhase::Hidden && installAllPhase_ != InstallAllPhase::Running) {
        if (td.reportNum > 0) {
            const int px=mapX(td.report[0].x),py=mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_ = true;
                touchStartX_ = px;
                touchStartY_ = py;
                touchLastY_ = py;
                touchMoved_ = false;
                touchAccumY_ = 0.f;
            } else if(installAllPhase_==InstallAllPhase::Summary) {
                if(std::abs(px-touchStartX_)>17 || std::abs(py-touchStartY_)>17)
                    touchMoved_=true;
                if(touchMoved_ && py>=(SCREEN_H-508)/2+103 &&
                   py<(SCREEN_H-508)/2+328) {
                    touchAccumY_+=float(touchLastY_-py);
                    const int count=static_cast<int>(installAllResults_.size());
                    while(touchAccumY_>75.f && installAllSummarySelected_<count-1) {
                        ++installAllSummarySelected_;
                        touchAccumY_-=75.f;
                    }
                    while(touchAccumY_<-75.f && installAllSummarySelected_>0) {
                        --installAllSummarySelected_;
                        touchAccumY_+=75.f;
                    }
                }
                touchLastY_=py;
            } else if (installAllPhase_ == InstallAllPhase::PickPlugin) {
                if (std::abs(px - touchStartX_) > 18 || std::abs(py - touchStartY_) > 18)
                    touchMoved_ = true;
                if (touchMoved_ && py >= (SCREEN_H - 460) / 2 + 113 &&
                    py <= (SCREEN_H - 460) / 2 + 340) {
                    touchAccumY_ += static_cast<float>(touchLastY_ - py);
                    while (touchAccumY_ >= 24.f) {
                        pluginChoiceScrollLine_ = std::min(pluginChoiceMaxScrollLine_, pluginChoiceScrollLine_ + 1);
                        touchAccumY_ -= 24.f;
                    }
                    while (touchAccumY_ <= -24.f) {
                        pluginChoiceScrollLine_ = std::max(0, pluginChoiceScrollLine_ - 1);
                        touchAccumY_ += 24.f;
                    }
                }
                touchLastY_ = py;
            }
        } else if (touchDown_) {
            const int x = touchStartX_, y = touchStartY_;
            touchDown_ = false;
            touchAccumY_=0.f;
            if (touchMoved_) {touchMoved_=false;return;}
            const int ow = 820, oh = 460;
            const int ox = (SCREEN_W - ow) / 2, oy = (SCREEN_H - oh) / 2;
            if (installAllPhase_ == InstallAllPhase::Summary) {
                const int sw = 900, sh = 508;
                const int sx = (SCREEN_W - sw) / 2, sy = (SCREEN_H - sh) / 2;
                if (installAllSummaryDeleteConfirm_) {
                    // Explicit second confirmation, never pass through to Restart.
                    const int dw = 700, dx = (SCREEN_W - dw) / 2;
                    const int dby = sy + 282, dbw = 260, dbh = 46;
                    if (hit(x, y, dx + 36, dby, dbw, dbh))
                        installAllSummaryZipChoice(false);
                    else if (hit(x, y, dx + dw - 36 - dbw, dby, dbw, dbh))
                        installAllSummaryDeleteConfirm_ = false;
                    return;
                }
                if (hit(x, y, sx + 25, sy + 352, 400, 40)) {
                    installAllSummaryZipChoice(true);
                    return;
                }
                if (hit(x, y, sx + 475, sy + 352, 400, 40)) {
                    installAllSummaryZipChoice(false);
                    return;
                }
                const int bw = 370, bh = 42, by = sy + 448;
                if (hit(x, y, sx + (sw - bw) / 2, by, bw, bh)) {
                    if (installAllPluginInstalled_) {
                        diagnostics::log("[UI] Install All summary: restart requested by touch");
                        scePowerRequestColdReset();
                    } else closeInstallAllWizard(false);
                    return;
                }
                const int rowTop = sy + 103, rowH = 75, visible = 3;
                const int start = std::max(0, installAllSummarySelected_ - visible + 1);
                for (int n = 0; n < visible; ++n) {
                    const int index = start + n;
                    if (index >= static_cast<int>(installAllResults_.size())) break;
                    const int rx=sx+22,ry=rowTop+n*rowH,rw=sw-44;
                    if (!hit(x, y, rx, ry, rw, rowH - 5)) continue;
                    installAllSummarySelected_ = index;
                    // The red inline Reportar button is part of THIS failed
                    // file's row. No extra popup or catalog selection changes.
                    if(hit(x,y,rx+rw-136-12,ry+36,136,32)) {
                        sendInstallAllResultReport(index);
                    }
                    return;
                }
                return;
            }
            if (installAllPhase_ == InstallAllPhase::SpaceWarning) {
                closeInstallAllWizard(true); // no download was ever enqueued
                return;
            }
            if (installAllPhase_ == InstallAllPhase::Confirm) {
                if(DetailConfirmationLayout::installContinue.contains(x,y)){installAllFocus_=0;installAllAdvancePick();return;}
                if(DetailConfirmationLayout::installCancel.contains(x,y)){closeInstallAllWizard(true);return;}
                return;
            }
            if (installAllPhase_ == InstallAllPhase::PickPlugin) {
                const int bw = 300, bh = 55, by = oy + oh - 96;
                if (hit(x, y, ox + 28, by, bw, bh)) installAllAdvancePluginPick(true);
                else if (hit(x, y, ox + ow - 28 - bw, by, bw, bh)) installAllAdvancePluginPick(false);
                return;
            }
            if (installAllItemIndex_ >= 0 && installAllItemIndex_ < (int)catalogView().size()) {
                const int listTop = oy + 98;
                const int rowH = 46 + 6; // Unchanged Install All picker.
                const int maxVis = 5;
                int start = 0;
                if (installAllFocus_ >= maxVis) start = installAllFocus_ - maxVis + 1;
                for (int n = 0; n < maxVis; ++n) {
                    const int idx = start + n;
                    if (idx >= (int)installAllOptions_.size()) break;
                    const int ry = listTop + n * (rowH + 6);
                    if (hit(x, y, ox + 20, ry, ow - 40, rowH)) {
                        installAllFocus_ = idx;
                        const int di = installAllOptions_[idx];
                        if (installAllPhase_ == InstallAllPhase::PickDownload) installAllChosenDownload_ = di;
                        else if (installAllPhase_ == InstallAllPhase::PickGameFiles) installAllChosenGameFiles_ = di;
                        else if (installAllPhase_ == InstallAllPhase::PickDataFiles) installAllChosenDataFiles_ = di;
                        installAllAdvancePick();
                        return;
                    }
                }
            }
        }
        return;
    }

    // --- Install overlay: only the explicit button is tappable ---
    // (Tapping the whole card used to cancel mid-download → "Download cancelled".)
    if (installProgressActive_) {
        if (td.reportNum > 0) {
            const int tx = mapX(td.report[0].x);
            const int ty = mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_ = true;
                touchStartX_ = tx;
                touchStartY_ = ty;
                touchMoved_ = false;
            } else if (std::abs(tx - touchStartX_) > 18 ||
                       std::abs(ty - touchStartY_) > 18) {
                // Never treat a swipe across the progress dialog as a tap.
                touchMoved_ = true;
            }
        } else if (touchDown_) {
            const int x = touchStartX_, y = touchStartY_;
            touchDown_ = false;
            if (touchMoved_) { touchMoved_ = false; return; }
            const int ow = DOWNLOAD_TOUCH_PANEL_W, oh = DOWNLOAD_TOUCH_PANEL_H;
            const int ox = (SCREEN_W - ow) / 2, oy = (SCREEN_H - oh) / 2;
            const int resultBy = oy + 360, runningBy = oy + DOWNLOAD_TOUCH_Y;
            const int bh = DOWNLOAD_TOUCH_BUTTON_H;
            if (installOutcome_ == 3) {
                // Cancelled: only Close (centered), no Report
                const int bwClose = 280;
                const int bxClose = ox + (ow - bwClose) / 2;
                if (hit(x, y, bxClose - 8, resultBy - 8, bwClose + 16, 40 + 16)) {
                    if (installAcknowledge_) installAcknowledge_();
                    reportUiState_ = 0;
                }
                return;
            }
            if (installOutcome_ == 2) {
      if (installZipRecoveryAvailable_) {
          const int bw = 250, gap = 15;
          const int totalW = bw * 3 + gap * 2;
          const int bx0 = ox + (ow - totalW) / 2;
          const int bx1 = bx0 + bw + gap;
          const int bx2 = bx1 + bw + gap;
          if (hit(x, y, bx0 - 8, resultBy - 8, bw + 16, bh + 16)) {
              if (installAllPhase_ == InstallAllPhase::Running && installAllWaitingRecovery_) {
                  installAllResolveRecovery(true);
                  return;
              }
              std::string keptPath;
              const bool ok = installZipRecovery_ ? installZipRecovery_(true, keptPath) : false;
              showToast(::psvitaalive::L(ok ? "ZIP_RECOVERY_KEPT" : "ZIP_RECOVERY_KEEP_FAILED"), 3200);
              return;
          }
          if (hit(x, y, bx1 - 8, resultBy - 8, bw + 16, bh + 16)) {
              if (installAllPhase_ == InstallAllPhase::Running && installAllWaitingRecovery_) {
                  installAllResolveRecovery(false);
                  return;
              }
              std::string ignoredPath;
              const bool ok = installZipRecovery_ ? installZipRecovery_(false, ignoredPath) : false;
              showToast(::psvitaalive::L(ok ? "ZIP_RECOVERY_DELETED" : "ZIP_RECOVERY_DELETE_FAILED"), 3200);
              return;
          }
          if (hit(x, y, bx2 - 8, resultBy - 8, bw + 16, bh + 16)) {
              trySendErrorReport(
                  "ZIP extraction failed",
                  installProgressMessage_ + " | file=" + installProgressFile_ +
                  " | recovery=" + installZipRecoveryPath_ +
                  " | extract_target=" + installZipRecoveryExtractPath_);
              return;
          }
          return;
      }
      const bool spaceErr = installArchiveSourceUnavailable_ ||
                    !shouldReportInstallFailure(installFailureKind_) ||
                    isNonReportableInstallError(installProgressMessage_) ||
                    installProgressStage_ == "Space";
                if (spaceErr) {
                    const int bwClose = 280;
                    const int bxClose = ox + (ow - bwClose) / 2;
                    if (hit(x, y, bxClose - 8, resultBy - 8, bwClose + 16, 40 + 16)) {
                        if (installAcknowledge_) installAcknowledge_();
                        reportUiState_ = 0;
                    }
                    return;
                }
                const int bwReport = 200, bwClose = 200;
                const int bxReport = ox + 28, bxClose = ox + ow - 28 - bwClose;
                if (hit(x, y, bxReport - 8, resultBy - 8, bwReport + 16, 40 + 16)) {
                    trySendErrorReport(
                        "Installation failed",
                        installProgressMessage_ + " | file=" + installProgressFile_);
                    return;
                }
                if (hit(x, y, bxClose - 8, resultBy - 8, bwClose + 16, 40 + 16)) {
                    if (installAcknowledge_) installAcknowledge_();
                    reportUiState_ = 0;
                    return;
                }
                return;
            }
            const int bw = 280;
            if (installOutcome_ == 1) {
                if (!hit(x, y, ox + 20, resultBy - 8, bw + 16, 40 + 16)) return;
                if (installAcknowledge_) installAcknowledge_();
                if (installAllFinishedToast_) {
                    installAllFinishedToast_ = false;
                    showToast(::psvitaalive::L(::psvitaalive::TextId::ToastAllInstalled), 2800);
                }
            } else {
                // Keep the two touch zones stable while an async pause is
                // settling; otherwise Cancel would temporarily expand over
                // the just-tapped Pause area.
                const bool showPause = installPauseSupported_ ||
                    (installOutcome_ == 0 && installProgressStage_ == "Pausing");
                const int buttonX = ox + (ow - DOWNLOAD_TOUCH_GROUP_W) / 2;
                if (showPause && hit(x, y, buttonX - 8, runningBy - 8,
                                     DOWNLOAD_TOUCH_PAUSE_W + 16, bh + 16)) {
                    bool handled = false;
                    if (installProgressStage_ == "Paused") {
                        const char* offline = downloadPreflightStatusKey(queryLinkConnectivity());
                        if (offline) showToast(::psvitaalive::L(offline), 4300);
                        else handled = installResume_ && installResume_();
                        diagnostics::log(handled ? "[UI] touch resume accepted" : "[UI] touch resume not ready");
                    } else if (installProgressStage_ == "Downloading") {
                        handled = installPause_ && installPause_();
                        diagnostics::log(handled ? "[UI] touch pause accepted" : "[UI] touch pause not ready");
                    }
                    return; // Touch is never forwarded to Cancel or catalog actions.
                }
                const int cancelX = showPause
                    ? buttonX + DOWNLOAD_TOUCH_PAUSE_W + DOWNLOAD_TOUCH_GAP : buttonX;
                const int cancelW = showPause ? DOWNLOAD_TOUCH_PAUSE_W : DOWNLOAD_TOUCH_GROUP_W;
                if (!hit(x, y, cancelX - 8, runningBy - 8, cancelW + 16, bh + 16)) return;
                if (installCancel_) installCancel_();
            }
        }
        return;
    }

    // --- Settings: must run before generic drag/scroll handling ---
    if (state_.mode == UiMode::SETTINGS) {
        const int margin = 20;
        const int contentTop = HEADER_H + 56 + static_cast<int>((1.f-settingsEnter_)*28.f);
        const int listClipBottom=SCREEN_H-FOOTER_H-14;
        const int colW = SCREEN_W - margin * 2;
        const int listX = margin;
        const int listW = (colW * 58) / 100;
        const int sideX = listX + listW + 12;
        struct Meta { bool sectionStart; const char* section; };
        // Must match opts[10] section breaks in drawSettings.
        Meta meta[11] = {
            {true, "INSTALL"}, {false, ""}, {false, ""}, {false, ""},
            {true, "INTERFACE"}, {false, ""}, {false, ""}, {false, ""}, {false, ""}, {false, ""},
            {true, "UPDATES"}
        };
        int rowY[11];
        int y = contentTop - static_cast<int>(settingsScrollY_);
        for (int i = 0; i < 11; ++i) {
            if (settingsEdit_.pspTarget != ::psvitaalive::PspTarget::Adrenaline && (i == 2 || i == 3)) {
                rowY[i] = -10000;
                continue;
            }
            if (meta[i].sectionStart && meta[i].section[0]) y += 22;
            rowY[i] = y;
            y += 52 + 8;
        }
        const int rowH = 52;
        const int measured = (settingsEdit_.pspTarget == ::psvitaalive::PspTarget::Adrenaline ? 11 : 9) * (52 + 8) + 3 * 22;
        const int listViewH = listClipBottom-contentTop;
        const float maxScroll = static_cast<float>(std::max(0, measured - listViewH));

        if (td.reportNum > 0) {
            const int x = mapX(td.report[0].x);
            const int yy = mapY(td.report[0].y);
            if (!touchDown_) {
                touchDown_ = true;
                touchStartX_ = x;
                touchStartY_ = yy;
                touchLastY_ = yy;
                touchMoved_ = false;
                touchAccumY_ = 0.f;
            } else {
                const int dy = yy - touchLastY_;
                touchLastY_ = yy;
                if (std::abs(x - touchStartX_) > 20 || std::abs(yy - touchStartY_) > 20)
                    touchMoved_ = true;
                if(touchMoved_ && touchStartX_>=sideX && touchStartY_>=contentTop && touchStartY_<listClipBottom){
                    settingsInfoScrollY_=std::max(0.f,std::min(settingsInfoMaxScroll_,settingsInfoScrollY_-dy));
                    return;
                }
                // Same as main catalog: drag steps move focus like D-Pad up/down
                if (touchMoved_ && touchStartX_>=listX && touchStartX_<listX+listW &&
                    touchStartY_>=contentTop && touchStartY_<listClipBottom) {
                    constexpr float kScrollPx = 48.f;
                    constexpr int kRows = 11;
                    touchAccumY_ += static_cast<float>(dy);
                    while (touchAccumY_ <= -kScrollPx) {
                        touchAccumY_ += kScrollPx;
                        do { settingsFocus_ = (settingsFocus_ + 1) % kRows; }
                        while (settingsEdit_.pspTarget != ::psvitaalive::PspTarget::Adrenaline && (settingsFocus_ == 2 || settingsFocus_ == 3));
                    }
                    while (touchAccumY_ >= kScrollPx) {
                        touchAccumY_ -= kScrollPx;
                        do { settingsFocus_ = (settingsFocus_ + kRows - 1) % kRows; }
                        while (settingsEdit_.pspTarget != ::psvitaalive::PspTarget::Adrenaline && (settingsFocus_ == 2 || settingsFocus_ == 3));
                    }
                    settingsInfoScrollY_=0.f;
                    (void)maxScroll; // auto-scroll in drawSettings follows focus
                }
            }
        } else if (touchDown_) {
            const int x = touchStartX_, yy = touchStartY_;
            touchDown_ = false;
            if(touchMoved_){touchMoved_=false;touchAccumY_=0.f;return;}
            for (int i = 0; i < 11; ++i) {
                if (yy>=contentTop && yy<listClipBottom && hit(x, yy, listX, rowY[i], listW, rowH)) {
                    if (settingsFocus_ == i) cycleSettingsOption(i, +1);
                    else {settingsFocus_ = i;settingsInfoScrollY_=0.f;}
                    return;
                }
            }
            if (yy>=HEADER_H && yy<contentTop && x>=SCREEN_W-430) {
                closeSettings(true);
                return;
            }
        }
        return;
    }

    if (catalogLoading_) return;

    constexpr int kDragSlop = 20;       // px before a gesture counts as drag
    constexpr float kScrollPx = 48.f;   // pixels of drag per catalog step

    if (td.reportNum > 0) {
        const int x = mapX(td.report[0].x);
        const int y = mapY(td.report[0].y);
        if (!touchDown_) {
            touchDown_ = true;
            touchStartX_ = x;
            touchStartY_ = y;
            touchLastY_ = y;
            touchMoved_ = false;
            touchAccumY_ = 0.f;
            touchDownMs_ = sceKernelGetProcessTimeWide() / 1000ULL;
            galleryGesture_=false;galleryGestureAxis_=0;galleryTouchLastX_=x;
            const int si=selectedIndex();
            if(state_.mode==UiMode::SPLIT_DETAIL&&si>=0&&!catalogView()[si].screenshots.empty()&&
               y>=HEADER_H+TABS_H+DETAIL_HEADER_H+10&&y<SCREEN_H-FOOTER_H-10)
                galleryGesture_=DetailExpandedLayout::galleryTouch(galleryPreview(catalogView()[si],static_cast<int>(visualDetailScroll_)),std::min(5,static_cast<int>(catalogView()[si].screenshots.size()))).contains(x,y);
        } else {
            const bool firstDrag=!touchMoved_;
            const int dy = y - touchLastY_;
            touchLastY_ = y;
            if (std::abs(x - touchStartX_) > kDragSlop || std::abs(y - touchStartY_) > kDragSlop)
                touchMoved_ = true;

            if (!touchMoved_) return;
            if(galleryGesture_){
                galleryTouchLastX_=x;
                if(!galleryGestureAxis_)galleryGestureAxis_=std::abs(x-touchStartX_)>std::abs(y-touchStartY_)?1:2;
                if(galleryGestureAxis_==1)return;
            }

            if(state_.mode==UiMode::SPLIT_DETAIL&&touchStartX_>=CATALOG_PANEL_W){
                // Start from the rendered position if the controller was
                // already animating; after that the body tracks the finger.
                if(firstDrag)state_.detailScroll=static_cast<int>(visualDetailScroll_);
                state_.activePanel=UiPanel::Detail;
                exitLinkNavigation();communityHeaderFocus_=false;
                state_.detailScroll-=firstDrag?y-touchStartY_:dy;
                clampDetailScroll();
                visualDetailScroll_=static_cast<float>(state_.detailScroll);
                updateGalleryFocus();
                return;
            }
            touchAccumY_+=static_cast<float>(dy);
            if(state_.mode==UiMode::SPLIT_DETAIL)state_.activePanel=UiPanel::Catalog;
            while(touchAccumY_<=-kScrollPx){touchAccumY_+=kScrollPx;moveCatalogFocus(1);}
            while(touchAccumY_>=kScrollPx){touchAccumY_-=kScrollPx;moveCatalogFocus(-1);}
        }
        return;
    }

    if (!touchDown_) return;

    // Finger lifted
    const int x = touchStartX_;
    const int y = touchStartY_;
    const bool wasDrag = touchMoved_;
    touchDown_ = false;
    touchAccumY_ = 0.f;
    if(galleryGesture_&&galleryGestureAxis_==1){
        const int delta=galleryTouchLastX_-touchStartX_;galleryGesture_=false;galleryGestureAxis_=0;
        if(std::abs(delta)>=40){state_.activePanel=UiPanel::Detail;exitLinkNavigation();communityHeaderFocus_=false;gallery_.focused=true;changeGallery(gallery_.index+(delta<0?1:-1));}
        return;
    }
    galleryGesture_=false;galleryGestureAxis_=0;
    if (wasDrag) return;

    // Data/Game Files request confirmation modal touch
    if(dataRequestConfirmVisible_){
        if(DetailConfirmationLayout::requestCancel.contains(x,y)){
            closeDataRequestConfirm();return;
        }
        if(DetailConfirmationLayout::requestSend.contains(x,y)){
            closeDataRequestConfirm();trySendDataRequest();return;
        }
        return;
    }

    if (updateChipVisible() && hit(x,y,SCREEN_W-UX0_FOOTER_PANEL_W-6-2*QUEUE_CHIP_RESERVE,SCREEN_H-FOOTER_H+4,QUEUE_CHIP_W,FOOTER_H-8)) { openUpdateCenter(); return; }
    if (hit(x,y,SCREEN_W-UX0_FOOTER_PANEL_W-6-QUEUE_CHIP_RESERVE,SCREEN_H-FOOTER_H+4,QUEUE_CHIP_W,FOOTER_H-8)) { openQueue(); return; }
    // UX0 capacity card is also the Storage Management entry point.
    if (hit(x, y, SCREEN_W - UX0_FOOTER_PANEL_W - 6,
            SCREEN_H - FOOTER_H + 2, UX0_FOOTER_PANEL_W, FOOTER_H - 4)) {
        openStorageMenu();
        return;
    }

    // Footer Discord + Report chips (left of ux0 space panel)
    {
        const int panelW = UX0_FOOTER_PANEL_W;
        const int panelX = SCREEN_W - panelW - 6;
        const int reportW = 100;
        const int newsW = 100;
        const int chipH = FOOTER_H - 8;
        const int reportX = panelX - QUEUE_CHIP_RESERVE - (updateChipVisible()?QUEUE_CHIP_RESERVE:0) - reportW - 8;
        const int newsX = reportX - newsW - 8;
        const int chipY = SCREEN_H - FOOTER_H + 4;
        if (hit(x, y, newsX, chipY, newsW, chipH)) {
            openDiscordQrModal();
            return;
        }
        if (hit(x, y, reportX, chipY, reportW, chipH)) {
            openReportConfirm();
            return;
        }
    }

// --- Header search + filters; hitbox mirrors drawHeader() ---
    if (y < HEADER_H) {
        const int barY = 10, barH = 32;
        const bool account=::psvitaalive::CommunityPreview::accountBetaAvailable();
        if(account&&hit(x,y,SCREEN_W-HEADER_ACCOUNT_MARGIN-HEADER_ACCOUNT_W,
                       HEADER_ACCOUNT_Y,HEADER_ACCOUNT_W,HEADER_ACCOUNT_H)){
            openCommunityAccount();return;
        }
        const int statusReserve=headerStatusReserve(account);
        const int filterGap = FILTER_CHIP_GAP;
        // Match drawHeader exactly so the visual search box and touch hitbox stay aligned.
        int barX = 200;
        vita2d_texture* logoTex = (isBrandColorTheme(settingsEdit_.colorTheme) || !headerLogoMonoTex_)
            ? headerLogoTex_ : headerLogoMonoTex_;
        if (logoTex) {
            const float lw = (float)vita2d_texture_get_width(logoTex);
            const float lh = (float)vita2d_texture_get_height(logoTex);
            const float maxH = (float)(HEADER_H - 10);
            const float maxW = 190.f;
            float sc = maxH / (lh > 1.f ? lh : 1.f);
            if (lw * sc > maxW) sc = maxW / (lw > 1.f ? lw : 1.f);
            barX = (int)(10.f + lw * sc + 12.f);
            if (barX < 160) barX = 160;
        }
        const bool showContentFilter = canShowFilterButton();
        const int gdW = FILTER_CHIP_W;
        const int barW = std::max(100, SCREEN_W - barX - statusReserve -
            (showContentFilter ? (gdW + filterGap) : 0));
        const int gdX = barX + barW + filterGap;
        if (showContentFilter && hit(x, y, gdX, FILTER_CHIP_Y, gdW, FILTER_CHIP_H)) {
            openFilterMenu();
            return;
        }
        if (hit(x, y, barX, barY, barW, barH)) {
            // Right edge of bar clears text filter when active
            if (!searchQuery_.empty() && x > barX + barW - 56) {
                applySearch("");
                return;
            }
            if (searchRequest_) searchRequest_(searchQuery_);
            return;
        }
        return;
    }

    // --- Tabs (L/R equivalent) ---
    if (y >= HEADER_H && y < HEADER_H + TABS_H) {
        const float tw = static_cast<float>(SCREEN_W) / static_cast<float>(CatalogType::Count);
        const int tab = std::min((int)CatalogType::Count - 1, std::max(0, (int)(x / tw)));
        const int delta = tab - (int)state_.catalog;
        if (delta != 0) changeCatalog(delta);
        return;
    }

    const int panelTop = HEADER_H + TABS_H;
    const int panelBottom = SCREEN_H - FOOTER_H;
    if (y < panelTop || y >= panelBottom) {
        // Header/footer chrome only — do not open search from footer taps.
        return;
    }

    // --- Full catalog grid ---
    if (state_.mode == UiMode::FULL_CATALOG) {
        const int cw = (SCREEN_W - GRID_PAD * 2 - CARD_GAP * 2) / 3;
        const float rowH = static_cast<float>(FULL_CARD_H + CARD_GAP);
        const int localX = x - GRID_PAD;
        const int localY = y - (panelTop + GRID_PAD);
        if (localX < 0) return;
        const int col = localX / (cw + CARD_GAP);
        const float visualRow = localY / rowH + visualCatalogScroll_;
        if (visualRow < 0.f || col >= GRID_COLS || localX % (cw + CARD_GAP) >= cw) return;
        const int row = static_cast<int>(visualRow + 1.f / rowH);
        const int cardTop = static_cast<int>(panelTop + GRID_PAD + (row - visualCatalogScroll_) * rowH);
        if (y < cardTop || y >= cardTop + FULL_CARD_H) return;
        const int idx = row * GRID_COLS + col;
        if (idx < 0 || idx >= (int)catalogView().size()) return;
        if (idx == state_.focusIndex) startOpeningDetail();
        else {
            state_.focusIndex = idx;
            clampCatalogFocus();
            clampCatalogScroll();
        }
        return;
    }

    if (state_.mode != UiMode::SPLIT_DETAIL) return;

    const int mid = CATALOG_PANEL_W;

    // --- Left list ---
    if (x < mid) {
        const float rowH = static_cast<float>(SPLIT_CARD_H + CARD_GAP);
        const int localY = y - (panelTop + GRID_PAD);
        const float row = localY / rowH + visualCatalogScroll_;
        const int idx = static_cast<int>(std::floor(row));
        // Use the same visible card geometry as drawCatalogPanel; gaps
        // and scrollbar taps do not activate the detail panel.
        const float rowY = static_cast<float>(panelTop + GRID_PAD) +
            (static_cast<float>(idx)-visualCatalogScroll_)*rowH;
        if (x >= GRID_PAD && x < mid-GRID_PAD-4 &&
            y >= static_cast<int>(rowY) && y < static_cast<int>(rowY)+SPLIT_CARD_H &&
            idx >= 0 && idx < (int)catalogView().size()) {
            if(idx != state_.focusIndex) {
                releaseScreenshotTextures();gallery_.reset();galleryItemId_.clear();
                state_.focusIndex = idx;
                state_.detailScroll = 0;
                visualDetailScroll_ = 0.f;
                
                state_.linkNavigation=false;
                state_.linkFocus=-1;
                clampCatalogFocus();
                clampCatalogScroll();
                refreshDetailPluginStatus();
            }
            state_.activePanel = UiPanel::Detail;
            if(state_.detailScroll==0&&!state_.linkNavigation){
                if(!communityCatalogKey(state_.catalog,catalogView()[idx].id).empty()){
                    communityHeaderFocus_=true;communityRatings_=false;
                }else focusDetailLink(0);
            }else if(!state_.linkNavigation)updateGalleryFocus();
        } else {
            state_.activePanel = UiPanel::Catalog;
        }
        return;
    }

    // --- Right detail panel ---
    state_.activePanel = UiPanel::Detail;
    const int dx = mid, dy = panelTop;
    const int dw = SCREEN_W - mid, dh = panelBottom - panelTop;

    // Close detail: tap top-left of detail header strip or outside-ish
    // Contextual header action; exactly the same geometry used for drawing.
    if (const int i=selectedIndex();i>=0){
        const auto& tapItem=catalogView()[i];
        if(!communityCatalogKey(state_.catalog,tapItem.id).empty()){
            if(DetailExpandedLayout::ratings(dx,dy,dw).contains(x,y)){openCommunity(true);return;}
            if(DetailExpandedLayout::comments(dx,dy,dw).contains(x,y)){openCommunity(false);return;}
        }
        const auto action=DetailExpandedLayout::action(dx,dy,dw);
        const auto local=queryLocalInstall(tapItem);
        const bool uninstallButton=state_.catalog==CatalogType::Homebrew && tapItem.titleId!="PSVAS1178" &&
            (local.state==LocalInstallState::Installed||local.state==LocalInstallState::UpdateAvailable||local.state==LocalInstallState::InstalledUnknown);
        if(action.contains(x,y)){
            if(uninstallButton){openInstalledDataMenu(false,tapItem.titleId);return;}
            if(itemEligibleForDataRequest(tapItem)){openDataRequestConfirm();return;}
        }
    }

    // Tap in header left → close detail (○)
    if (y < dy + DETAIL_HEADER_H && x < dx + 90) {
        startClosingDetail();
        return;
    }

    if(y<dy+DETAIL_HEADER_H+10 || y>=panelBottom-10)return;
    if(handleGalleryTap(x,y))return;
    // One tap selects the exact control; a second tap on it confirms.
    // Never launch a different download just because another link had focus.
    {
        const int i = selectedIndex();
        if (i >= 0) {
            const CatalogItem& it = catalogView()[i];
            const bool hasAll=primaryActionFor(it)!=PrimaryAction::None;
            auto select=[&](int focus){
                if(state_.linkNavigation&&state_.linkFocus==focus)activateFocusedLink();
                else focusDetailLink(focus);
            };
            const int primaryH=hasAll?(LINK_SECTION_H+4+INSTALL_ALL_BLOCK_H+8):0;
            const int savedCount = savedZipCountFor(it);
            const int savedH = savedZipBlockHeight(it);
            const int yOff=primaryH+WEB_QR_BLOCK_H+savedH;
            const int listTop = dy + DETAIL_HEADER_H + 10 - (int)visualDetailScroll_;
            const int allBtnY = listTop + (hasAll ? (LINK_SECTION_H + 4) : 0);
            if (hasAll && hit(x, y, dx + 18, allBtnY, dw - 36, INSTALL_ALL_BLOCK_H)) {
                select(0);
                return;
            }
            const int savedY = listTop + primaryH + LINK_SECTION_H + 4;
            for (int z = 0; z < savedCount; ++z) {
                if (hit(x, y, dx + 18, savedY + z * LINK_ROW_H, dw - 36, LINK_ROW_H)) {
                    const int savedFocus = (hasAll ? 1 : 0) + z;
                    select(savedFocus);
                    return;
                }
            }
            const int qrY = savedY + savedH;
            if (hit(x, y, dx + 18, qrY, dw - 36, LINK_ROW_H)) {
                const int qrFocus = (hasAll ? 1 : 0) + savedCount;
                select(qrFocus);
                return;
            }
            const auto rows = (queuedJobFor(it)?std::vector<LinkLayoutRow>{}:buildLinkLayout(it));
            const int focusOff = (hasAll ? 1 : 0) + 1 + savedCount;
            for (const auto& row : rows) {
                if (row.isSection) continue;
                const int ry = listTop + yOff + row.y;
                if (hit(x, y, dx + 18, ry, dw - 36, LINK_ROW_H)) {
                    const int focus = row.focusIndex + focusOff;
                    select(focus);
                    return;
                }
            }
        }
    }
}



void FullCatalogScreen::setAppSettings(const ::psvitaalive::AppSettingsData& settings) {
    settingsEdit_ = settings;
    if (settingsEdit_.mascotSelection.empty()) settingsEdit_.mascotSelection = "random";
    gProtectionMascotSelection = settingsEdit_.mascotSelection;
    applyColorTheme(settingsEdit_.colorTheme, false);
    ::psvitaalive::ui::setUiFontScalePercent(settingsEdit_.uiFontScalePct);
    // Apply saved typeface (init may have run with defaults before settings were injected).
    vita2d_wait_rendering_done();
    {
        auto nf = ::psvitaalive::ui::loadUiFont(settingsEdit_.uiFontStyle, settingsEdit_.uiFontFile);
        if (nf) {
            detailWrapCache_.clear();
            font_ = std::move(nf);
        }
    }
}

void FullCatalogScreen::setPluginStatus(const ::psvitaalive::PluginStatus& plugins) {
    pluginsStatus_ = plugins;
}

void FullCatalogScreen::setSettingsSaveCallback(SettingsSaveFn callback) {
    settingsSave_ = std::move(callback);
}

void FullCatalogScreen::openSettings() {
    if(queueProtected_ || queueReport_) { showToast(::psvitaalive::L("QUEUE_BUSY"),4500); return; }
    if (installProgressActive_ || catalogLoading_ || selfUpdateBusy_.load()) {
        showToast(::psvitaalive::L(::psvitaalive::TextId::LockedFinishJob), 2800);
        return;
    }
    if (state_.mode == UiMode::SETTINGS) return;

    // Settings must be render-only after entry: cancel catalog image work and perform
    // filesystem-backed plugin detection exactly once instead of from drawSettings().
    if (imageCache_) {
        static const std::unordered_set<std::string> emptyImageKeep;
        imageCache_->cancelQueuedExcept(emptyImageKeep);
    }
    gProtectionMascotManager.scan();
    pluginsStatus_ = ::psvitaalive::PluginDetector::scan();
    settingsKubridgeOk_ = essentialPluginFullyInstalled(
        "*KERNEL", "ur0:tai/kubridge.skprx", {"ur0:tai/kubridge.skprx"});
    settingsRepatchOk_ = pluginsStatus_.repatch;
    settingsFdFixOk_ = pluginsStatus_.fdFix || settingsRepatchOk_;
    settingsLibshacccgOk_ = essentialFilePresent({
        "ur0:/data/libshacccg.suprx", "ur0:data/libshacccg.suprx", "ux0:data/libshacccg.suprx"});

    settingsReturnMode_ = (state_.mode == UiMode::SPLIT_DETAIL) ? UiMode::SPLIT_DETAIL : UiMode::FULL_CATALOG;
    settingsFocus_ = 0;
    settingsInfoScrollY_ = 0.f;
    settingsEnter_ = 0.f;
    settingsFocusY_ = 0.f;
    settingsScrollY_ = 0.f;
    state_.mode = UiMode::SETTINGS;
    diagnostics::log("[UI] settings opened (plugin status snapshot ready)");
}

void FullCatalogScreen::closeSettings(bool save) {
    if (state_.mode != UiMode::SETTINGS) return;
    if (save) {
        if (settingsEdit_.mascotSelection.empty()) settingsEdit_.mascotSelection = "random";
        if (settingsEdit_.mascotSelection != "random" && settingsEdit_.mascotSelection != "off" &&
            !gProtectionMascotManager.find(settingsEdit_.mascotSelection)) {
            diagnostics::log("[Mascot] saved selection disappeared; fallback=random");
            settingsEdit_.mascotSelection = "random";
        }
        gProtectionMascotSelection = settingsEdit_.mascotSelection;
        if (settingsSave_) settingsSave_(settingsEdit_);
        showToast(::psvitaalive::L(::psvitaalive::TextId::SettingsSaved), 1600);
        diagnostics::log("[UI] settings saved");
    }
    state_.mode = settingsReturnMode_;
}


void FullCatalogScreen::pollSelfUpdateProgress() {
    if (!selfUpdateBusy_.load() && !selfUpdateDone_.load()) return;

    if (selfUpdateBusy_.load()) {
        const uint64_t cur = selfUpdateCur_.load();
        const uint64_t tot = selfUpdateTot_.load();
        setInstallProgress(
            true,
            cur,
            tot,
            0,
            ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStage),
            "PSVitaAlive.vpk",
            selfUpdateMsg_[0] ? selfUpdateMsg_ : "Updating...",
            0,
            false
        );
        return;
    }

    if (selfUpdateDone_.load()) {
        const bool ok = selfUpdateOk_.load();
        setInstallProgress(
            true,
            1,
            1,
            0,
            ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStage),
            "PSVitaAlive.vpk",
            selfUpdateMsg_[0] ? selfUpdateMsg_ : (ok ? "Update installed — close from LiveArea, then reopen" : "Update failed"),
            ok ? 1 : 2,
            false
        );
        selfUpdateDone_.store(false);
        if (selfUpdateThread_ >= 0) {
            sceKernelWaitThreadEnd(selfUpdateThread_, nullptr, nullptr);
            sceKernelDeleteThread(selfUpdateThread_);
            selfUpdateThread_ = -1;
        }
    }
}

int FullCatalogScreen::selfUpdateWorkerEntry(SceSize args, void* argp) {
    (void)args;
    FullCatalogScreen* self = *reinterpret_cast<FullCatalogScreen**>(argp);
    if (!self) return 0;

    auto onProg = [self](const ::psvitaalive::UpdateChecker::ApplyProgress& p) {
        self->selfUpdateCur_.store(p.current);
        self->selfUpdateTot_.store(p.total);
        sceClibSnprintf(self->selfUpdateMsg_, sizeof(self->selfUpdateMsg_), "%s", p.message.c_str());
    };

    const bool ok = ::psvitaalive::UpdateChecker::applyUpdate(self->selfUpdateInfo_, onProg, nullptr);
    self->selfUpdateOk_.store(ok);
    if (ok) {
        sceClibSnprintf(self->selfUpdateMsg_, sizeof(self->selfUpdateMsg_),
                        "Update installed — close from LiveArea, then reopen");
    } else if (self->selfUpdateMsg_[0] == 0) {
        sceClibSnprintf(self->selfUpdateMsg_, sizeof(self->selfUpdateMsg_), "Update failed");
    }
    self->selfUpdateBusy_.store(false);
    self->selfUpdateDone_.store(true);
    return 0;
}

void FullCatalogScreen::triggerSelfUpdateAction() {
    if (!guardCatalogAction()) return;
    if (selfUpdateBusy_.load() || installProgressActive_) {
        showToast(::psvitaalive::L(::psvitaalive::TextId::LockedStillRunning), 2800);
        return;
    }

    if (selfUpdateChecked_ &&
        selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpdateAvailable &&
        !selfUpdateInfo_.downloadUrl.empty()) {
        // Start VitaDB-style in-place install on a worker thread.
        selfUpdateBusy_.store(true);
        selfUpdateDone_.store(false);
        selfUpdateOk_.store(false);
        selfUpdateCur_.store(0);
        selfUpdateTot_.store(selfUpdateInfo_.assetSize);
        sceClibSnprintf(selfUpdateMsg_, sizeof(selfUpdateMsg_), "%s", ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStarting));
        closeSettings(true);
        setInstallProgress(true, 0, selfUpdateInfo_.assetSize, 0, ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStage), "PSVitaAlive.vpk",
                           ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStarting), 0, false);

        FullCatalogScreen* self = this;
        selfUpdateThread_ = sceKernelCreateThread(
            "PSVitaAliveSelfUpdate",
            &FullCatalogScreen::selfUpdateWorkerEntry,
            0x10000100,
            64 * 1024,
            0,
            0,
            nullptr
        );
        if (selfUpdateThread_ < 0) {
            selfUpdateBusy_.store(false);
            setInstallProgress(true, 0, 0, 0, ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStage), "PSVitaAlive.vpk",
                               ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateThreadFailed), 2, false);
            showToast(::psvitaalive::L(::psvitaalive::TextId::ToastUpdateThreadFailed), 2000);
            return;
        }
        const int st = sceKernelStartThread(selfUpdateThread_, sizeof(self), &self);
        if (st < 0) {
            sceKernelDeleteThread(selfUpdateThread_);
            selfUpdateThread_ = -1;
            selfUpdateBusy_.store(false);
            setInstallProgress(true, 0, 0, 0, ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateStage), "PSVitaAlive.vpk",
                               ::psvitaalive::L(::psvitaalive::TextId::SelfUpdateThreadFailed), 2, false);
            return;
        }
        diagnostics::log("[UI] self-update apply started");
        return;
    }

    showToast(::psvitaalive::L(::psvitaalive::TextId::ToastCheckingUpdates), 1200);
    selfUpdateInfo_ = ::psvitaalive::UpdateChecker::checkLatest(PSVITAALIVE_VERSION);
    selfUpdateChecked_ = true;
    if (selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpdateAvailable) {
        showToast(std::string(::psvitaalive::L(::psvitaalive::TextId::ToastUpdateAvailablePrefix)) + selfUpdateInfo_.remoteVersion + ::psvitaalive::L(::psvitaalive::TextId::ToastUpdateAvailableSuffix), 2800);
    } else if (selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpToDate) {
        showToast(std::string(::psvitaalive::L(::psvitaalive::TextId::ToastUpToDatePrefix)) + selfUpdateInfo_.localVersion + ::psvitaalive::L(::psvitaalive::TextId::ToastUpToDateSuffix), 2200);
    } else {
        showToast(selfUpdateInfo_.error.empty() ? ::psvitaalive::L(::psvitaalive::TextId::UpdateCheckFailed) : selfUpdateInfo_.error, 2600);
    }
}

void FullCatalogScreen::cycleSettingsOption(int row, int delta) {
    if (delta == 0) return;
    if (row == 0) {
        int v = static_cast<int>(settingsEdit_.installMethod);
        v = (v + delta) % 3;
        if (v < 0) v += 3;
        settingsEdit_.installMethod = static_cast<::psvitaalive::InstallMethod>(v);
    } else if (row == 1) {
        settingsEdit_.pspTarget = (settingsEdit_.pspTarget == ::psvitaalive::PspTarget::Adrenaline)
            ? ::psvitaalive::PspTarget::LiveArea : ::psvitaalive::PspTarget::Adrenaline;
    } else if (row == 2) {
        if (settingsEdit_.pspTarget != ::psvitaalive::PspTarget::Adrenaline) return;
        settingsEdit_.pspMediaFormat = (settingsEdit_.pspMediaFormat == ::psvitaalive::PspMediaFormat::Folder)
            ? ::psvitaalive::PspMediaFormat::Iso : ::psvitaalive::PspMediaFormat::Folder;
    } else if (row == 3) {
        if (settingsEdit_.pspTarget != ::psvitaalive::PspTarget::Adrenaline) return;
        settingsEdit_.pspStorage = settingsEdit_.pspStorage == ::psvitaalive::PspStorage::Ux0
            ? ::psvitaalive::PspStorage::Uma0 : ::psvitaalive::PspStorage::Ux0;
    } else if (row == 4) {
        // Language: System → each available language → System …
        auto& loc = ::psvitaalive::LocalizationManager::instance();
        std::vector<::psvitaalive::Language> langs = loc.availableLanguages();
        // Build cycle entries: index 0 = system, then manual codes
        const int n = 1 + static_cast<int>(langs.size());
        int idx = 0;
        if (settingsEdit_.languageMode == ::psvitaalive::LanguageMode::Manual) {
            idx = 1;
            for (size_t i = 0; i < langs.size(); ++i) {
                if (settingsEdit_.language == ::psvitaalive::languageCode(langs[i])) {
                    idx = 1 + static_cast<int>(i);
                    break;
                }
            }
        }
        idx = (idx + delta) % n;
        if (idx < 0) idx += n;
        if (idx == 0) {
            settingsEdit_.languageMode = ::psvitaalive::LanguageMode::System;
            settingsEdit_.language = "en";
        } else {
            settingsEdit_.languageMode = ::psvitaalive::LanguageMode::Manual;
            settingsEdit_.language = ::psvitaalive::languageCode(langs[static_cast<size_t>(idx - 1)]);
        }
        loc.setMode(settingsEdit_.languageMode, settingsEdit_.language);
        diagnostics::log(std::string("[UI] language set mode=") +
                         ::psvitaalive::AppSettings::toString(settingsEdit_.languageMode) +
                         " code=" + settingsEdit_.language);
    } else if (row == 5) {
        // Dynamic list: Default + every *.pgf found in app0:font/ and ux0:.../fonts/
        std::vector<std::string> fonts = ::psvitaalive::ui::listAvailableUiFonts();
        // entries: index 0 = Default (empty file), then each basename
        const int n = 1 + static_cast<int>(fonts.size());
        int idx = 0;
        if (!settingsEdit_.uiFontFile.empty()) {
            for (size_t i = 0; i < fonts.size(); ++i) {
                if (fonts[i] == settingsEdit_.uiFontFile) {
                    idx = 1 + static_cast<int>(i);
                    break;
                }
            }
        }
        idx = (idx + delta) % n;
        if (idx < 0) idx += n;
        if (idx == 0) {
            settingsEdit_.uiFontFile.clear();
            settingsEdit_.uiFontStyle = ::psvitaalive::UiFontStyle::Default;
        } else {
            settingsEdit_.uiFontFile = fonts[static_cast<size_t>(idx - 1)];
            // Map known preferred names to legacy style; others stay Default+file
            settingsEdit_.uiFontStyle = ::psvitaalive::AppSettings::parseUiFontStyle(
                settingsEdit_.uiFontFile.size() > 4
                    ? settingsEdit_.uiFontFile.substr(0, settingsEdit_.uiFontFile.size() - 4)
                    : settingsEdit_.uiFontFile);
        }
        vita2d_wait_rendering_done();
        auto nf = ::psvitaalive::ui::loadUiFont(settingsEdit_.uiFontStyle, settingsEdit_.uiFontFile);
        if (nf) {
            detailWrapCache_.clear();
            font_ = std::move(nf);
            diagnostics::log(std::string("[UI] font file=") +
                             (settingsEdit_.uiFontFile.empty() ? "(default)" : settingsEdit_.uiFontFile));
        }
    } else if (row == 6) {
        int pct = settingsEdit_.uiFontScalePct + (delta > 0 ? 5 : -5);
        if (pct < 50) pct = 50;
        if (pct > 150) pct = 150;
        settingsEdit_.uiFontScalePct = pct;
        ::psvitaalive::ui::setUiFontScalePercent(pct);
    } else if (row == 7) {
        (void)delta;
        openThemePicker(); // same palette window as first-run setup
    } else if (row == 8) {
        settingsEdit_.mascotSelection = gProtectionMascotManager.cycleSelection(
            settingsEdit_.mascotSelection.empty() ? "random" : settingsEdit_.mascotSelection, delta);
    } else if (row == 9) {
        settingsEdit_.warnMissingPlugins = !settingsEdit_.warnMissingPlugins;
    } else if (row == 10) {
        triggerSelfUpdateAction();
    }
}

void FullCatalogScreen::handleSettingsInput(uint32_t pressed, uint32_t nav) {
    constexpr int kRows = 11;
    const bool adrenaline = settingsEdit_.pspTarget == ::psvitaalive::PspTarget::Adrenaline;
    if(pressed&SCE_CTRL_LTRIGGER){settingsInfoScrollY_=std::max(0.f,settingsInfoScrollY_-100.f);return;}
    if(pressed&SCE_CTRL_RTRIGGER){settingsInfoScrollY_=std::min(settingsInfoMaxScroll_,settingsInfoScrollY_+100.f);return;}
    if (nav & SCE_CTRL_UP) {
        do { settingsFocus_ = (settingsFocus_ + kRows - 1) % kRows; }
        while (!adrenaline && (settingsFocus_ == 2 || settingsFocus_ == 3));
        settingsInfoScrollY_ = 0.f;
    }
    if (nav & SCE_CTRL_DOWN) {
        do { settingsFocus_ = (settingsFocus_ + 1) % kRows; }
        while (!adrenaline && (settingsFocus_ == 2 || settingsFocus_ == 3));
        settingsInfoScrollY_ = 0.f;
    }
    if ((nav & SCE_CTRL_LEFT) || (pressed & SCE_CTRL_SQUARE)) {
        cycleSettingsOption(settingsFocus_, -1);
    }
    if ((nav & SCE_CTRL_RIGHT) || (pressed & SCE_CTRL_CROSS)) {
        cycleSettingsOption(settingsFocus_, +1);
    }
    if (pressed & SCE_CTRL_CIRCLE) {
        closeSettings(true);
        return;
    }
    if (pressed & SCE_CTRL_SELECT) {
        closeSettings(true);
        return;
    }
}

void FullCatalogScreen::drawSettings() {
    const float enter = settingsEnter_;
    const int slide = static_cast<int>((1.f - enter) * 28.f);
    startSkinFrame();
    vita2d_set_clear_color(BG);vita2d_clear_screen();
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, BG);
    drawHeader(SCREEN_W);



    const int margin = 20;
    const int contentTop = HEADER_H + 56 + slide;
    const int contentH = SCREEN_H - contentTop - FOOTER_H - 6;
    const int listClipBottom = contentTop + contentH - 8;

    using TID = ::psvitaalive::TextId;
    auto methodLabel = [&]() -> std::string {
        if (settingsEdit_.installMethod == ::psvitaalive::InstallMethod::Auto)
            return ::psvitaalive::L(TID::Auto);
        if (settingsEdit_.installMethod == ::psvitaalive::InstallMethod::Direct)
            return ::psvitaalive::L(TID::Direct);
        return "BGDL";
    };
    auto pspLabel = [&]() -> std::string {
        return settingsEdit_.pspTarget == ::psvitaalive::PspTarget::Adrenaline
            ? ::psvitaalive::L(TID::Adrenaline) : ::psvitaalive::L(TID::LiveArea);
    };
    auto storageLabel = [&]() -> std::string { return ::psvitaalive::AppSettings::toString(settingsEdit_.pspStorage); };
    auto mediaFormatLabel = [&]() -> std::string {
        return settingsEdit_.pspMediaFormat == ::psvitaalive::PspMediaFormat::Iso
            ? ::psvitaalive::L(TID::Iso) : ::psvitaalive::L(TID::Folder);
    };
    auto languageLabel = [&]() -> std::string {
        if (settingsEdit_.languageMode == ::psvitaalive::LanguageMode::System)
            return ::psvitaalive::L(TID::SystemAutomatic);
        // Show native name for any installed pack (fr, de, it, pt-BR, ru, …).
        ::psvitaalive::Language lang = ::psvitaalive::Language::English;
        if (::psvitaalive::languageFromCode(settingsEdit_.language, lang))
            return ::psvitaalive::languageName(lang);
        return settingsEdit_.language.empty() ? ::psvitaalive::L(TID::English) : settingsEdit_.language;
    };
    auto updateLabel = [&]() -> std::string {
        if (selfUpdateBusy_.load()) return ::psvitaalive::L(TID::UpdateWorking);
        if (selfUpdateChecked_ && selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpdateAvailable) {
            return std::string(::psvitaalive::L(TID::UpdateInstallPrefix)) + " " + selfUpdateInfo_.remoteVersion;
        }
        if (selfUpdateChecked_ && selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpToDate) {
            return ::psvitaalive::L(TID::UpdateUpToDate);
        }
        if (selfUpdateChecked_ && selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::Failed) {
            return ::psvitaalive::L(TID::UpdateCheckFailed);
        }
        return std::string("v") + PSVITAALIVE_VERSION;
    };
    auto themeLabel = [&]() -> std::string {
        return std::string(colorThemeDisplayName(settingsEdit_.colorTheme));
    };
    auto yesNo = [&](bool v) -> std::string {
        return v ? ::psvitaalive::L(TID::Yes) : ::psvitaalive::L(TID::No);
    };
    auto mascotLabel = [&]() -> std::string {
        const std::string selection = settingsEdit_.mascotSelection.empty() ? "random" : settingsEdit_.mascotSelection;
        if (selection == "random") return ::psvitaalive::L("MASCOT_RANDOM");
        if (selection == "off") return ::psvitaalive::L("MASCOT_OFF");
        const ::psvitaalive::ui::MascotInfo* info = gProtectionMascotManager.find(selection);
        return info ? info->name : ::psvitaalive::L("MASCOT_RANDOM");
    };

    struct Opt {
        const char* section;
        const char* label;
        std::string value;
        const char* hint;
        bool sectionStart;
    };
    auto fontLabel = [&]() -> std::string {
        if (!settingsEdit_.uiFontFile.empty()) {
            // Show basename without .pgf for a cleaner button
            const std::string& f = settingsEdit_.uiFontFile;
            if (f.size() > 4 && (f.compare(f.size() - 4, 4, ".pgf") == 0 ||
                                 f.compare(f.size() - 4, 4, ".PGF") == 0))
                return f.substr(0, f.size() - 4);
            return f;
        }
        switch (settingsEdit_.uiFontStyle) {
            case ::psvitaalive::UiFontStyle::Serif: return ::psvitaalive::L(TID::FontSerif);
            case ::psvitaalive::UiFontStyle::Sans: return ::psvitaalive::L(TID::FontSans);
            case ::psvitaalive::UiFontStyle::SerifBold: return ::psvitaalive::L(TID::FontSerifBold);
            case ::psvitaalive::UiFontStyle::SansBold: return ::psvitaalive::L(TID::FontSansBold);
            default: return ::psvitaalive::L(TID::FontDefault);
        }
    };
    Opt opts[11] = {
        {::psvitaalive::L(TID::SectionInstall), ::psvitaalive::L(TID::InstallMethod), methodLabel(), ::psvitaalive::L(TID::HintInstallMethod), true},
        {"", ::psvitaalive::L(TID::PspPs1Target), pspLabel(), ::psvitaalive::L(TID::HintPspTarget), false},
        {"", ::psvitaalive::L(TID::PspMediaAdrenaline), mediaFormatLabel(), ::psvitaalive::L(TID::HintPspMedia), false},
        {"", ::psvitaalive::L("PSP_STORAGE_DESTINATION"), storageLabel(), ::psvitaalive::L("HINT_PSP_STORAGE"), false},
        {::psvitaalive::L(TID::SectionInterface), ::psvitaalive::L(TID::Language), languageLabel(), ::psvitaalive::L(TID::HintLanguage), true},
        {"", ::psvitaalive::L(TID::UiFont), fontLabel(), ::psvitaalive::L(TID::HintUiFont), false},
        {"", ::psvitaalive::L(TID::UiFontSize), (std::to_string(settingsEdit_.uiFontScalePct) + "%"), ::psvitaalive::L(TID::HintUiFontSize), false},
        {"", ::psvitaalive::L(TID::ColorTheme), themeLabel() + "  >", ::psvitaalive::L(TID::HintColorTheme), false},
        {"", ::psvitaalive::L("MASCOT"), mascotLabel(), ::psvitaalive::L("HINT_MASCOT"), false},
        {"", ::psvitaalive::L(TID::WarnMissingPlugins), yesNo(settingsEdit_.warnMissingPlugins), ::psvitaalive::L(TID::HintWarnPlugins), false},
        {::psvitaalive::L(TID::SectionUpdates), ::psvitaalive::L(TID::CheckForUpdates), updateLabel(), ::psvitaalive::L(TID::HintSelfUpdate), true},
    };

    // List (left) + contextual help panel (right)
    const int colW = SCREEN_W - margin * 2;
    const int listX = margin;
    const int listW = (colW * 58) / 100;
    const int sideX = listX + listW + 12;
    const int sideW = colW - listW - 12;
    const int rowH = 52;
    const int sectionH = 22;
    const int rowGap = 8;

    const bool showAdrenalineRows = settingsEdit_.pspTarget == ::psvitaalive::PspTarget::Adrenaline;
    int measured = 0;
    for (int i = 0; i < 11; ++i) {
        if (!showAdrenalineRows && (i == 2 || i == 3)) continue;
        if (opts[i].sectionStart && opts[i].section[0]) measured += sectionH;
        measured += rowH + rowGap;
    }
    const int listViewH = listClipBottom - contentTop;
    const float maxScroll = static_cast<float>(std::max(0, measured - listViewH));
    if (settingsScrollY_ < 0.f) settingsScrollY_ = 0.f;
    if (settingsScrollY_ > maxScroll) settingsScrollY_ = maxScroll;

    {
        int fy = 0;
        for (int i = 0; i <= settingsFocus_ && i < 11; ++i) {
            if (!showAdrenalineRows && (i == 2 || i == 3)) continue;
            if (opts[i].sectionStart && opts[i].section[0]) fy += sectionH;
            if (i < settingsFocus_) fy += rowH + rowGap;
        }
        const float rowTop = static_cast<float>(fy);
        const float rowBot = rowTop + static_cast<float>(rowH);
        if (rowTop < settingsScrollY_) settingsScrollY_ = rowTop;
        if (rowBot > settingsScrollY_ + static_cast<float>(listViewH))
            settingsScrollY_ = rowBot - static_cast<float>(listViewH);
        if (settingsScrollY_ < 0.f) settingsScrollY_ = 0.f;
        if (settingsScrollY_ > maxScroll) settingsScrollY_ = maxScroll;
    }

    /* Clip list so scrolled rows never paint over the Settings title bar or footer. */
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(listX, contentTop, listX + listW, listClipBottom);

    int rowY[11] = {};
    int y = contentTop - static_cast<int>(settingsScrollY_);
    for (int i = 0; i < 11; ++i) {
        if (!showAdrenalineRows && (i == 2 || i == 3)) continue;
        if (opts[i].sectionStart && opts[i].section[0]) {
            if(y+sectionH>contentTop && y<listClipBottom)
                drawMarqueeText(&font_,listX+8,y+17,listW-16,ACCENT,.78f,opts[i].section,false);
            y += sectionH;
        }
        rowY[i] = y;
        const bool focus = (settingsFocus_ == i);
        if(y+rowH>contentTop && y<listClipBottom) {
            skin::surface(skin::ui_atlas::ui_card,listX,y,listW,rowH,focus?SURFACE:SURFACE2);
            if (focus) skin::focus(listX,y,listW,rowH,ACCENT);
            const skin::Sprite* symbol=&skin::icons_atlas::icon_settings;
            skin::Atlas atlas=skin::Atlas::Icons;
            if(i==0)symbol=&skin::icons_atlas::icon_download;
            else if(i==1||i==2)symbol=&skin::icons_atlas::icon_gamepad;
            else if(i==3)symbol=&skin::icons_atlas::icon_storage;
            else if(i==7){symbol=&skin::ui_atlas::icon_customization;atlas=skin::Atlas::Ui;}
            else if(i==8)symbol=&skin::icons_atlas::icon_user;
            else if(i==9){symbol=&skin::ui_atlas::icon_plugin;atlas=skin::Atlas::Ui;}
            else if(i==10)symbol=&skin::icons_atlas::icon_update;
            skin::icon(*symbol,listX+13,y+11,30,focus?ACCENT:TEXT,atlas);
            const int tx=listX+56, textW=listW-76;
            drawMarqueeText(&font_,tx,y+21,textW,WHITE,.88f,opts[i].label,focus,
                listX,contentTop,listX+listW,listClipBottom);
            // Two separate lines prevent translated values covering the label.
            if(i==9) {
                skin::surface(settingsEdit_.warnMissingPlugins?skin::ui_atlas::ui_toggle_on:skin::ui_atlas::ui_toggle_off,
                    listX+listW-58,y+23,44,25,settingsEdit_.warnMissingPlugins?ACCENT:TEXT);
            }
            drawMarqueeText(&font_,tx,y+42,textW-(i==9?58:0),ACCENT,.84f,opts[i].value,focus,
                listX,contentTop,listX+listW,listClipBottom);
        }
        y += rowH + rowGap;
    }
    vita2d_disable_clipping();

    /* Repaint Settings title strip so nothing from the list can sit on top of it. */
    skin::surface(skin::ui_atlas::ui_panel_inset,20,HEADER_H+slide+4,SCREEN_W-40,44,SURFACE2);
    skin::icon(skin::icons_atlas::icon_settings,34,HEADER_H+slide+11,30,ACCENT);
    drawMarqueeText(&font_,74,HEADER_H+slide+34,400,WHITE,1.10f,::psvitaalive::L(TID::Settings),false);
    skin::hint(&font_,SCREEN_W-430,HEADER_H+slide+33,390,TEXT,.80f,::psvitaalive::L(TID::SettingsSaveBack),true,22);

    {
        const int panelH = listClipBottom - contentTop;
        skin::surface(skin::ui_atlas::ui_panel,sideX,contentTop,sideW,panelH,SURFACE2);
        skin::surface(skin::ui_atlas::ui_panel_inset,sideX+8,contentTop+7,sideW-16,34,SURFACE);
        skin::icon(skin::icons_atlas::icon_info,sideX+16,contentTop+12,24,ACCENT);
        drawMarqueeText(&font_,sideX+48,contentTop+30,sideW-62,WHITE,.92f,::psvitaalive::L(TID::Info),false);

        const char* title = opts[settingsFocus_].label;
        const char* body1 = "";
        const char* body2 = "";
        const char* body3 = "";
        switch (settingsFocus_) {
        case 0:
            body1 = ::psvitaalive::L(TID::InfoInstallMethod1);
            body2 = ::psvitaalive::L(TID::InfoInstallMethod2);
            body3 = ::psvitaalive::L(TID::InfoInstallMethod3);
            break;
        case 1:
            body1 = ::psvitaalive::L(TID::InfoPspTarget1);
            body2 = ::psvitaalive::L(TID::InfoPspTarget2);
            body3 = ::psvitaalive::L(TID::InfoPspTarget3);
            break;
        case 2:
            body1 = ::psvitaalive::L(TID::InfoPspMedia1);
            body2 = ::psvitaalive::L(TID::InfoPspMedia2);
            body3 = ::psvitaalive::L(TID::InfoPspMedia3);
            break;
        case 3:
            body1 = ::psvitaalive::L("INFO_PSP_STORAGE_1");
            body2 = ::psvitaalive::L("INFO_PSP_STORAGE_2");
            body3 = ::psvitaalive::L("INFO_PSP_STORAGE_3");
            break;
        case 4:
            body1 = ::psvitaalive::L(TID::InfoLanguage1);
            body2 = ::psvitaalive::L(TID::InfoLanguage2);
            body3 = ::psvitaalive::L(TID::InfoLanguage3);
            break;
        case 5:
            body1 = ::psvitaalive::L(TID::InfoFont1);
            body2 = ::psvitaalive::L(TID::InfoFont2);
            body3 = ::psvitaalive::L(TID::InfoFont3);
            break;
        case 6:
            body1 = ::psvitaalive::L(TID::InfoFontSize1);
            body2 = ::psvitaalive::L(TID::InfoFontSize2);
            body3 = ::psvitaalive::L(TID::InfoFontSize3);
            break;
        case 7:
            body1 = ::psvitaalive::L(TID::InfoColorTheme1);
            body2 = ::psvitaalive::L(TID::InfoColorTheme2);
            body3 = ::psvitaalive::L(TID::InfoColorTheme3);
            break;
        case 8:
            body1 = ::psvitaalive::L("INFO_MASCOT_1");
            body2 = ::psvitaalive::L("INFO_MASCOT_2");
            body3 = ::psvitaalive::L("INFO_MASCOT_3");
            break;
        case 9:
            body1 = ::psvitaalive::L(TID::InfoWarnPlugins1);
            body2 = ::psvitaalive::L(TID::InfoWarnPlugins2);
            body3 = ::psvitaalive::L(TID::InfoWarnPlugins3);
            break;
        case 10:
            body1 = ::psvitaalive::L(TID::InfoSelfUpdate1);
            body2 = ::psvitaalive::L(TID::InfoSelfUpdate2);
            body3 = ::psvitaalive::L(TID::InfoSelfUpdate3);
            break;
        default: break;
        }
        // INFO body: wrap long lines + vertical scroll (touch / fits large fonts)
        {
            const int infoPadX = 16;
            const int infoTextW = std::max(40, sideW - infoPadX * 2-8);
            const float titleSc = .98f;
            const float bodySc = .85f;
            const float plugSc = .80f;
            const int titleLH = 29;
            const int bodyLH = 25;
            const int plugLH = 24;

            struct InfoLine {
                std::string text;
                unsigned color;
                float scale;
                int lineH;
            };
            std::vector<InfoLine> lines;
            auto pushWrapped = [&](const char* s, unsigned col, float sc, int lh) {
                if (!s || !s[0]) return;
                auto wrapped = wrapTextToWidth(&font_, sc, s, infoTextW);
                for (const auto& w : wrapped) {
                    if (w.empty()) continue;
                    lines.push_back({w, col, sc, lh});
                }
            };
            pushWrapped(title, WHITE, titleSc, titleLH);
            pushWrapped(opts[settingsFocus_].value.c_str(),ACCENT,.90f,26);
            lines.push_back({"", TEXT, bodySc, 8}); // small gap
            pushWrapped(body1, TEXT, bodySc, bodyLH);
            pushWrapped(body2, TEXT, bodySc, bodyLH);
            pushWrapped(body3, TEXT, bodySc, bodyLH);
            lines.push_back({"", TEXT, bodySc, 10});
            pushWrapped(::psvitaalive::L(TID::System), ACCENT, .88f, 27);

            auto pushPlug = [&](const char* label, bool ok) {
                char plug[96];
                sceClibSnprintf(plug, sizeof(plug), "%s: %s", label,
                                ok ? ::psvitaalive::L(TID::StatusOk) : ::psvitaalive::L(TID::StatusMissing));
                pushWrapped(plug, ok ? WHITE : ACCENT, plugSc, plugLH);
            };
            pushPlug("NoNpDrm", pluginsStatus_.nonpdrm);
            pushPlug("NoPspEmuDrm", pluginsStatus_.nopspemudrmKern);
            // Pure RAM reads: disk/config probing is snapshotted once in openSettings().
            pushPlug("kubridge", settingsKubridgeOk_);
            pushPlug("RePatch", settingsRepatchOk_);
            pushPlug("fd_fix", settingsFdFixOk_);
            pushPlug("libshacccg", settingsLibshacccgOk_);
            if (!pluginsStatus_.configPathUsed.empty()) {
                pushWrapped(pluginsStatus_.configPathUsed.c_str(), TEXT, .80f, 24);
            }
            if (settingsFocus_ == 10) {
                char ver[96];
                sceClibSnprintf(ver, sizeof(ver), "%s: v%s",
                                ::psvitaalive::L(TID::LocalVersion), PSVITAALIVE_VERSION);
                pushWrapped(ver, ACCENT, plugSc, plugLH);
                if (selfUpdateChecked_) {
                    if (selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpdateAvailable)
                        sceClibSnprintf(ver, sizeof(ver), "%s: v%s", ::psvitaalive::L(TID::RemoteVersion),
                                        selfUpdateInfo_.remoteVersion.c_str());
                    else if (selfUpdateInfo_.state == ::psvitaalive::UpdateChecker::State::UpToDate)
                        sceClibSnprintf(ver, sizeof(ver), "%s: %s", ::psvitaalive::L(TID::RemoteVersion),
                                        ::psvitaalive::L(TID::RemoteUpToDate));
                    else
                        sceClibSnprintf(ver, sizeof(ver), "%s: %s", ::psvitaalive::L(TID::RemoteVersion),
                                        ::psvitaalive::L(TID::RemoteCheckFailed));
                    pushWrapped(ver, TEXT, plugSc, plugLH);
                }
            }

            int contentH = 0;
            for (const auto& ln : lines) contentH += ln.lineH;
            const int viewTop = contentTop + 49;
            const int viewBot = listClipBottom - 4;
            const int viewH = std::max(1, viewBot - viewTop);
            settingsInfoMaxScroll_ = static_cast<float>(std::max(0, contentH - viewH));
            if (settingsInfoScrollY_ < 0.f) settingsInfoScrollY_ = 0.f;
            if (settingsInfoScrollY_ > settingsInfoMaxScroll_) settingsInfoScrollY_ = settingsInfoMaxScroll_;

            vita2d_enable_clipping();
            vita2d_set_clip_rectangle(sideX + 2, viewTop, sideX + sideW - 2, viewBot);
            int iy = viewTop - static_cast<int>(settingsInfoScrollY_);
            for (const auto& ln : lines) {
                if (!ln.text.empty() && iy+ln.lineH>viewTop && iy<viewBot) {
                    ::psvitaalive::ui::uiDrawText(&font_, sideX + infoPadX, iy + ln.lineH - 4,
                                                  ln.color, ln.scale, ln.text.c_str());
                }
                iy += ln.lineH;
            }
            vita2d_disable_clipping();

            if (settingsInfoMaxScroll_ > 1.f) {
                const float ratio = settingsInfoScrollY_ / settingsInfoMaxScroll_;
                const int trackH = viewH - 8;
                const int thumbH = std::max(20, trackH * viewH / std::max(1,contentH));
                const int thumbY = viewTop + 4 + static_cast<int>(ratio * (trackH - thumbH));
                skin::surface(skin::ui_atlas::ui_scroll_track,sideX+sideW-8,viewTop+4,4,trackH,BORDER);
                skin::surface(skin::ui_atlas::ui_scroll_thumb,sideX+sideW-8,thumbY,4,thumbH,ACCENT);
            }
        }
    }

    if (maxScroll > 1.f) {
        const float ratio = settingsScrollY_ / maxScroll;
        const int trackH = listViewH - 8;
        const int thumbH = std::max(24, trackH * listViewH / std::max(1,measured));
        const int thumbY = contentTop + 4 + static_cast<int>(ratio * (trackH - thumbH));
        skin::surface(skin::ui_atlas::ui_scroll_track,listX+listW+3,contentTop+4,4,trackH,BORDER);
        skin::surface(skin::ui_atlas::ui_scroll_thumb,listX+listW+3,thumbY,4,thumbH,ACCENT);
    }

    vita2d_draw_rectangle(0, SCREEN_H - FOOTER_H, SCREEN_W, FOOTER_H, SURFACE2);
    {
        const char* sf = ::psvitaalive::L(TID::SettingsFooter);
        // Keep clear of any right-side chrome (match catalog footer reserve)
        const int maxW = SCREEN_W - 40;
        skin::footer(&font_,12,SCREEN_H-FOOTER_H,maxW,FOOTER_H,TEXT,sf);
    }
    if (themeSetupVisible_) drawThemeSetupOverlay();
    if (essentialPluginsModal_) drawEssentialPluginsOverlay();
    if (pluginRebootModal_) drawPluginRebootOverlay();
    drawToast();
    finishUiFrame();

    // Expose row geometry for touch via static (same frame layout)
    // Stored for handleTouch — simple approach: recompute same math there.
    (void)rowY;
}

bool FullCatalogScreen::chromeNavigationAvailable() const {
    return !queueVisible_ && !updateCenterVisible_ && (state_.mode == UiMode::FULL_CATALOG || state_.mode == UiMode::SPLIT_DETAIL)
        && !startupCatalogInputPending_ && !catalogLoading_ && catalogSplashAlpha_ <= 0.01f
        && !installProgressActive_ && !selfUpdateBusy_.load() && !gProtectionActive
        && !newsVisible_ && !themeSetupVisible_ && !keyboard_.active()
        && !reportConfirmVisible_ && !dataRequestConfirmVisible_ && !filterModalOpen_
        && !webQrVisible_ && !essentialPluginsModal_ && !essentialInstallRunning_
        && !pluginRebootModal_ && !pluginChoiceModal_ && !pspSetupModal_
        && !savedZipActionVisible_ && !archiveWarningVisible_
        && !storageVisible_ && !installedDataVisible_
        && installAllPhase_ == InstallAllPhase::Hidden;
}

bool FullCatalogScreen::chromeFocusVisible(FocusZone zone) const {
    return navigationFocus_.visible && navigationFocus_.zone == zone &&
        chromeNavigationAvailable();
}

void FullCatalogScreen::drawChromeFocus(FocusZone zone, int index,
                                        int x, int y, int w, int h) const {
    if (!chromeFocusVisible(zone) || navigationFocus_.index != index || w < 8 || h < 8)
        return;
    // One thin, steady theme-colored frame; the dark inner edge makes it
    // readable on bright buttons too. No extra textures or flashing.
    const auto frame = [](int px, int py, int pw, int ph, int t, unsigned color) {
        vita2d_draw_rectangle(px, py, pw, t, color);
        vita2d_draw_rectangle(px, py + ph - t, pw, t, color);
        vita2d_draw_rectangle(px, py, t, ph, color);
        vita2d_draw_rectangle(px + pw - t, py, t, ph, color);
    };
    if (skin::ready()) { skin::focus(x,y,w,h,ACCENT); return; }
    frame(x + 1, y + 1, w - 2, h - 2, 2, ACCENT);
    frame(x + 3, y + 3, w - 6, h - 6, 1, BG);
}

bool FullCatalogScreen::handleChromeNavigation(uint32_t pressed, uint32_t nav,
                                               uint32_t direct) {
    if (!chromeNavigationAvailable()) return false;
    const bool filters = canShowFilterButton();
    const bool clear = !searchQuery_.empty();
    const int tabs = static_cast<int>(CatalogType::Count);
    const int activeTab = static_cast<int>(state_.catalog);
    const bool account=::psvitaalive::CommunityPreview::accountBetaAvailable();
    navigationFocus_.normalize(clear, filters, tabs, updateChipVisible(),account);
    if (pressed & SCE_CTRL_START) {
        navigationFocus_.controller();
        navigationFocus_.cycle();
        return true;
    }
    // Existing shortcuts retain priority over chrome selection.
    if (pressed & (SCE_CTRL_TRIANGLE | SCE_CTRL_SQUARE)) {
        navigationFocus_.catalog();
        return false;
    }
    if (navigationFocus_.zone == FocusZone::Catalog) {
        if (state_.mode != UiMode::FULL_CATALOG) return false;
        const int count = static_cast<int>(catalogView().size());
        // Only a fresh directional edge crosses a zone boundary. Holding
        // Down still scrolls the list rather than skipping through buttons.
        if ((direct & SCE_CTRL_UP) && !(direct & SCE_CTRL_DOWN) &&
            (count == 0 || state_.focusIndex < GRID_COLS)) {
            navigationFocus_.tab(activeTab);
            return true;
        }
        if ((direct & SCE_CTRL_DOWN) && !(direct & SCE_CTRL_UP) &&
            (count == 0 || state_.focusIndex / GRID_COLS == (count - 1) / GRID_COLS)) {
            navigationFocus_.footer();
            return true;
        }
        return false;
    }
    if (pressed & SCE_CTRL_CIRCLE) {
        navigationFocus_.catalog();
        return true;
    }
    if (pressed & SCE_CTRL_CROSS) {
        switch (navigationFocus_.zone) {
        case FocusZone::Header:
            if (navigationFocus_.index == 0 && searchRequest_) searchRequest_(searchQuery_);
            else if (navigationFocus_.index == 1 && clear) {
                applySearch("");
                navigationFocus_.header();
            } else if (navigationFocus_.index == 2 && filters) openFilterMenu();
            else if(navigationFocus_.index==3&&account)openCommunityAccount();
            break;
        case FocusZone::Tabs:
            if (navigationFocus_.index != activeTab)
                changeCatalog(navigationFocus_.index - activeTab);
            else navigationFocus_.catalog();
            break;
        case FocusZone::Footer:
            if (navigationFocus_.index == 0) openDiscordQrModal();
            else if (navigationFocus_.index == 1) openReportConfirm();
            else if (navigationFocus_.index == 2) openQueue();
            else if (navigationFocus_.index == 3) openStorageMenu();
            else if (navigationFocus_.index == 4 && updateChipVisible()) openUpdateCenter();
            break;
        case FocusZone::Catalog: break;
        }
        // Do not let the same held X activate a newly opened modal.
        chromeConfirmAwaitRelease_ = true;
        return true;
    }
    // Fresh Up/Down only between zones; left/right can repeat within a row.
    if (nav & SCE_CTRL_LEFT)
        navigationFocus_.move(FocusDirection::Left, clear, filters, activeTab, tabs, updateChipVisible(),account);
    else if (nav & SCE_CTRL_RIGHT)
        navigationFocus_.move(FocusDirection::Right, clear, filters, activeTab, tabs, updateChipVisible(),account);
    else if (direct & SCE_CTRL_UP)
        navigationFocus_.move(FocusDirection::Up, clear, filters, activeTab, tabs, updateChipVisible(),account);
    else if (direct & SCE_CTRL_DOWN)
        navigationFocus_.move(FocusDirection::Down, clear, filters, activeTab, tabs, updateChipVisible(),account);
    return true;
}

void FullCatalogScreen::handleInput(){
    static bool analogSamplingEnabled = false;
    if (!analogSamplingEnabled) {
        sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
        analogSamplingEnabled = true;
    }
    SceCtrlData controllerPad{};
    uint32_t framePressed = 0;
    if (::psvitaalive::ui::readClientControllerActions(controllerPad, framePressed) <= 0) return;
    // Consume button edges during the fade without delaying queue service.
    if (panelRevealActive()) return;
    if(queueVisible_) { handleQueueInput(framePressed, controllerPad.buttons | leftStickNavMask(controllerPad)); return; }
    if (chromeConfirmAwaitRelease_) {
        if (controllerPad.buttons & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_START | SCE_CTRL_TRIANGLE))
            return;
        chromeConfirmAwaitRelease_ = false;
    }
    if(communityVisible_){
        const uint32_t held=(controllerPad.buttons&NAV_DIRECTION_MASK)|leftStickNavMask(controllerPad);
        const uint32_t direct=((framePressed&NAV_DIRECTION_MASK)|held)&~communityHeldDirections_;
        const uint64_t now=sceKernelGetProcessTimeWide();
        uint32_t repeat=0;
        if(!held)communityRepeatAtUs_=0;
        else if(direct)communityRepeatAtUs_=now+DIRECTION_REPEAT_DELAY_US;
        else if(communityRepeatAtUs_&&now>=communityRepeatAtUs_){
            repeat=held;
            communityRepeatAtUs_=now+DIRECTION_REPEAT_INTERVAL_US;
        }
        communityHeldDirections_=held;
        handleCommunityInput((framePressed&~NAV_DIRECTION_MASK)|direct|repeat);
        return;
    }
    communityHeldDirections_=0;
    communityRepeatAtUs_=0;
    // The child QR owns input while the original warning remains intact.
    if(webQrFromSpaceWarning_ && webQrVisible_) {
        const uint32_t held=(controllerPad.buttons&NAV_DIRECTION_MASK)|leftStickNavMask(controllerPad);
        static uint32_t previous=0;
        static uint64_t repeatAt=0;
        const uint32_t direct=(framePressed&NAV_DIRECTION_MASK)|(held&~previous);
        const uint64_t now=sceKernelGetProcessTimeWide();
        uint32_t repeat=0;
        if(!held)repeatAt=0;
        else if(direct)repeatAt=now+DIRECTION_REPEAT_DELAY_US;
        else if(repeatAt && now>=repeatAt){repeat=held;repeatAt=now+DIRECTION_REPEAT_INTERVAL_US;}
        previous=held;
        handleWebQrNavigation(framePressed,direct|repeat);
        return;
    }
    if(spaceWarningMode() && !storageVisible_ && !installedDataVisible_) {
        if(framePressed&SCE_CTRL_CIRCLE)closeSpaceWarning(false);
        else if(framePressed&SCE_CTRL_CROSS && spaceWarningStorageAvailable())closeSpaceWarning(true);
        else if(framePressed&SCE_CTRL_TRIANGLE)openSpaceWarningWeb();
        return;
    }
    if(updateCenterVisible_) {handleUpdateInput(framePressed,controllerPad.buttons|leftStickNavMask(controllerPad));return;}
    if (installedDataVisible_) {
        const SceCtrlData& pad=controllerPad;
        static uint32_t prevIdAnalog=0;
        static uint64_t idRepeatAt=0;
        const uint32_t pressed=framePressed;
        const uint32_t analog=leftStickNavMask(pad);
        const uint32_t direct=(pressed & NAV_DIRECTION_MASK)|
                              (analog & ~prevIdAnalog);
        const uint32_t held=(pad.buttons & NAV_DIRECTION_MASK)|analog;
        const uint64_t now=sceKernelGetProcessTimeWide();
        uint32_t repeat=0;
        if(!held) idRepeatAt=0;
        else if(direct) idRepeatAt=now+330000ULL;
        else if(idRepeatAt&&now>=idRepeatAt){
            repeat=held;idRepeatAt=now+130000ULL;
        }
        prevIdAnalog=analog;
        handleInstalledDataInput(pressed,direct|repeat);
        return;
    }
    if (storageVisible_) {
        const SceCtrlData& pad=controllerPad;
        static uint32_t prevStorageAnalog=0;
        static uint64_t storageRepeatAt=0;
        const uint32_t pressed=framePressed;
        const uint32_t analog=leftStickNavMask(pad);
        const uint32_t direct=(pressed & NAV_DIRECTION_MASK) |
                              (analog & ~prevStorageAnalog);
        const uint32_t held=(pad.buttons & NAV_DIRECTION_MASK)|analog;
        const uint64_t now=sceKernelGetProcessTimeWide();
        verticalNavHeld_=(held&(SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_LEFT|SCE_CTRL_RIGHT))!=0;
        if(verticalNavHeld_) imageWorkResumeAfterUs_=now+IMAGE_NAV_RELEASE_GRACE_US;
        uint32_t repeat=0;
        if(!held) storageRepeatAt=0;
        else if(direct) storageRepeatAt=now+330000ULL;
        else if(storageRepeatAt && now>=storageRepeatAt) {
            repeat=held;
            storageRepeatAt=now+130000ULL;
        }
        prevStorageAnalog=analog;
        if(pressed & SCE_CTRL_CIRCLE) {
            if(storageConfirm_) {
                storageConfirm_=false;
                storagePendingAction_=-1;
            } else if(storageWorker_<0) closeStorageMenu();
            return;
        }
        if(storageWorker_>=0) return;
        if(pressed & SCE_CTRL_TRIANGLE) {
            executeStorageAll();
            return;
        }
        const uint32_t nav=direct|repeat;
        if(nav & (SCE_CTRL_UP|SCE_CTRL_LEFT)) {
            const int step=(nav&SCE_CTRL_LEFT)?4:1;
            storageFocus_=std::max(0,storageFocus_-step);
            storageConfirm_=false;
            storagePendingAction_=-1;
            ensureStorageFocusVisible();
        }
        if(nav & (SCE_CTRL_DOWN|SCE_CTRL_RIGHT)) {
            const int step=(nav&SCE_CTRL_RIGHT)?4:1;
            storageFocus_=std::min(static_cast<int>(storageRows_.size())-1,
                                   storageFocus_+step);
            storageConfirm_=false;
            storagePendingAction_=-1;
            ensureStorageFocusVisible();
        }
        if(pressed & SCE_CTRL_CROSS) {
            if(storageConfirm_ && storagePendingAction_==-2) executeStorageAll();
            else executeStorageSelection();
        }
        return;
    }
    // Modal uses the shared edges; retain its explicit release guard.
    if (savedZipActionVisible_) {
        const SceCtrlData& pad=controllerPad;
        const uint32_t pressed=framePressed;
        if (savedZipActionAwaitRelease_) {
            if (!(pad.buttons & (SCE_CTRL_CROSS|SCE_CTRL_CIRCLE)))
                savedZipActionAwaitRelease_=false;
            return;
        }
        if (pressed & SCE_CTRL_CIRCLE) {
            resolveSavedZipAction(2);
            return;
        }
        if (savedZipActionDeleteConfirm_) {
            if (pressed & (SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_LEFT|SCE_CTRL_RIGHT))
                savedZipActionFocus_ = savedZipActionFocus_==1?2:1;
        } else {
            if (pressed & (SCE_CTRL_UP|SCE_CTRL_LEFT))
                savedZipActionFocus_=(savedZipActionFocus_+2)%3;
            if (pressed & (SCE_CTRL_DOWN|SCE_CTRL_RIGHT))
                savedZipActionFocus_=(savedZipActionFocus_+1)%3;
        }
        if (pressed & SCE_CTRL_CROSS)
            resolveSavedZipAction(savedZipActionFocus_);
        return;
    }
    if (archiveWarningVisible_) {
        const uint32_t pressed=framePressed;
        if (pressed & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)) {
            archiveWarningVisible_ = false;
            archiveWarningDownload_ = false;
            diagnostics::log("[UI] Archive.org warning dismissed");
        }
        return;
    }
    if (pluginRebootModal_) {
        // Soft restart only — do not allow LiveArea exit or underlying UI.
        // Touch is handled exclusively in handleTouch() so it cannot leak through.
        const uint32_t pressed=framePressed;
        if (pressed & SCE_CTRL_CROSS) {
            diagnostics::log("[UI] Plugin reboot modal: soft reset requested");
            scePowerRequestColdReset();
        }
        return;
    }
    if (pluginChoiceModal_) {
        const uint32_t pressed=framePressed;
        static uint32_t prevPluginAnalog=0;
        const uint32_t analog=leftStickNavMask(controllerPad);
        const uint32_t direction=(pressed & NAV_DIRECTION_MASK) | (analog & ~prevPluginAnalog);
        prevPluginAnalog=analog;
        if (direction & SCE_CTRL_UP) pluginChoiceScrollLine_ = std::max(0, pluginChoiceScrollLine_ - 1);
        if (direction & SCE_CTRL_DOWN) pluginChoiceScrollLine_ = std::min(pluginChoiceMaxScrollLine_, pluginChoiceScrollLine_ + 1);
        if (direction & SCE_CTRL_LEFT) pluginChoiceFocus_ = 0;
        if (direction & SCE_CTRL_RIGHT) pluginChoiceFocus_ = 1;
        if (pressed & SCE_CTRL_CIRCLE) resolveIndividualPluginChoice(false);
        else if (pressed & SCE_CTRL_CROSS) resolveIndividualPluginChoice(pluginChoiceFocus_ == 0);
        return;
    }
    if (essentialPluginsModal_) {
        const uint32_t pressed=framePressed;
        static uint32_t prevAnalogEss=0;
        const uint32_t analog=leftStickNavMask(controllerPad);
        const uint32_t navPressed=(pressed & NAV_DIRECTION_MASK) | (analog & ~prevAnalogEss);
        prevAnalogEss=analog;
        if (navPressed & SCE_CTRL_LEFT) essentialPluginsFocus_ = 0;
        if (navPressed & SCE_CTRL_RIGHT) essentialPluginsFocus_ = 1;
        if (pressed & SCE_CTRL_CROSS) closeEssentialPluginsPrompt(essentialPluginsFocus_ == 0);
        if (pressed & SCE_CTRL_CIRCLE) closeEssentialPluginsPrompt(false);
        return;
    }
    if (pspSetupModal_) {
        const uint32_t pressed=framePressed;
        static uint32_t prevAnalogPsp=0;
        const uint32_t analog=leftStickNavMask(controllerPad);
        const uint32_t navPressed=(pressed & NAV_DIRECTION_MASK) | (analog & ~prevAnalogPsp);
        prevAnalogPsp=analog;
        const bool adrenaline = pspSetupTarget_ == ::psvitaalive::PspTarget::Adrenaline;
        if (pressed & SCE_CTRL_CIRCLE) { closePspSetupWizard(false); return; }
        if (navPressed & SCE_CTRL_LEFT) {
            if (pspSetupFocus_ == 1) { pspSetupFocus_ = 0; pspSetupTarget_ = ::psvitaalive::PspTarget::LiveArea; }
            else if (pspSetupFocus_ == 3) { pspSetupFocus_ = 2; pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Folder; }
            else if (pspSetupFocus_ == 5) { pspSetupFocus_ = 4; pspSetupStorage_ = ::psvitaalive::PspStorage::Ux0; }
            else if (pspSetupFocus_ == 7) pspSetupFocus_ = 6;
            return;
        }
        if (navPressed & SCE_CTRL_RIGHT) {
            if (pspSetupFocus_ == 0) { pspSetupFocus_ = 1; pspSetupTarget_ = ::psvitaalive::PspTarget::Adrenaline; }
            else if (pspSetupFocus_ == 2) { pspSetupFocus_ = 3; pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Iso; }
            else if (pspSetupFocus_ == 4) { pspSetupFocus_ = 5; pspSetupStorage_ = ::psvitaalive::PspStorage::Uma0; }
            else if (pspSetupFocus_ == 6) pspSetupFocus_ = 7;
            return;
        }
        if (navPressed & SCE_CTRL_UP) {
            if (pspSetupFocus_ >= 6) pspSetupFocus_ = adrenaline ? (pspSetupStorage_ == ::psvitaalive::PspStorage::Uma0 ? 5 : 4) : 0;
            else if (pspSetupFocus_ >= 4) pspSetupFocus_ = pspSetupMedia_ == ::psvitaalive::PspMediaFormat::Iso ? 3 : 2;
            else if (pspSetupFocus_ >= 2) pspSetupFocus_ = 1;
            return;
        }
        if (navPressed & SCE_CTRL_DOWN) {
            if (pspSetupFocus_ <= 1) pspSetupFocus_ = adrenaline ? (pspSetupMedia_ == ::psvitaalive::PspMediaFormat::Iso ? 3 : 2) : 6;
            else if (pspSetupFocus_ <= 3) pspSetupFocus_ = pspSetupStorage_ == ::psvitaalive::PspStorage::Uma0 ? 5 : 4;
            else if (pspSetupFocus_ <= 5) pspSetupFocus_ = 6;
            return;
        }
        if (pressed & SCE_CTRL_CROSS) {
            if (pspSetupFocus_ == 0) { pspSetupTarget_ = ::psvitaalive::PspTarget::LiveArea; pspSetupFocus_ = 6; }
            else if (pspSetupFocus_ == 1) { pspSetupTarget_ = ::psvitaalive::PspTarget::Adrenaline; pspSetupFocus_ = 2; }
            else if (pspSetupFocus_ == 2) { pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Folder; pspSetupFocus_ = 4; }
            else if (pspSetupFocus_ == 3) { pspSetupMedia_ = ::psvitaalive::PspMediaFormat::Iso; pspSetupFocus_ = 4; }
            else if (pspSetupFocus_ == 4) { pspSetupStorage_ = ::psvitaalive::PspStorage::Ux0; pspSetupFocus_ = 6; }
            else if (pspSetupFocus_ == 5) { pspSetupStorage_ = ::psvitaalive::PspStorage::Uma0; pspSetupFocus_ = 6; }
            else if (pspSetupFocus_ == 6) closePspSetupWizard(true);
            else if (pspSetupFocus_ == 7) closePspSetupWizard(false);
            return;
        }
        return;
    }
    // Modal X/O presses use shared edges. Consume a held confirm/
    // cancel button until release to avoid immediately re-opening the link.
    if (pluginChoiceAwaitRelease_) {
        if (controllerPad.buttons & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)) return;
        pluginChoiceAwaitRelease_ = false;
    }
if(isTransitioning())return;const SceCtrlData& p=controllerPad;static uint32_t prevAnalog=0;static uint64_t repeatAt=0;const uint32_t analogNav=leftStickNavMask(p);const uint32_t heldNav=(p.buttons&NAV_DIRECTION_MASK)|analogNav;uint32_t pressed=framePressed,direct=(pressed&NAV_DIRECTION_MASK)|(analogNav&~prevAnalog);uint64_t now=sceKernelGetProcessTimeWide(),repeat=0;verticalNavHeld_=(heldNav&(SCE_CTRL_UP|SCE_CTRL_DOWN))!=0;if(verticalNavHeld_)imageWorkResumeAfterUs_=now+IMAGE_NAV_RELEASE_GRACE_US;if(heldNav==0)repeatAt=0;else if(direct)repeatAt=now+DIRECTION_REPEAT_DELAY_US;else if(repeatAt&&now>=repeatAt){repeat=heldNav;repeatAt=now+DIRECTION_REPEAT_INTERVAL_US;}prevAnalog=analogNav;uint32_t nav=direct|repeat;
if (pressed || nav) navigationFocus_.controller();
if(gallery_.modalActive()&&!gProtectionActive&&!archiveWarningVisible_){
    if(pressed&SCE_CTRL_CIRCLE)gallery_.close(now);
    else if(nav&SCE_CTRL_LEFT)changeGallery(gallery_.index-1);
    else if(nav&SCE_CTRL_RIGHT)changeGallery(gallery_.index+1);
    return;
}
if (!themeSetupVisible_ && !newsVisible_ &&
    (p.buttons & (SCE_CTRL_SELECT | SCE_CTRL_SQUARE)) ==
        (SCE_CTRL_SELECT | SCE_CTRL_SQUARE) &&
    (pressed & (SCE_CTRL_SELECT | SCE_CTRL_SQUARE))) {
    openStorageMenu(); return; // controller / PS TV access to the UX0 footer
}
if(webQrVisible_){
    handleWebQrNavigation(pressed,nav);
    return;
}if(gProtectionActive&&(pressed!=0||direct!=0)){protectionDismiss();return;}if(themeSetupVisible_){
    const int themeCount=static_cast<int>(::psvitaalive::ColorTheme::Count);
    constexpr int cols=ThemePickerLayout::cols;
    auto afterMove=[&](){clampThemePickerScroll(themeSetupFocus_,themeSetupScrollRow_,themeCount,cols,ThemePickerLayout::visibleRows);};
    if(pressed&SCE_CTRL_CIRCLE){closeThemeSetup(true);return;}
    if(nav&SCE_CTRL_LEFT){if(themeSetupFocus_<themeCount&&themeSetupFocus_%cols>0)--themeSetupFocus_;afterMove();return;}
    if(nav&SCE_CTRL_RIGHT){if(themeSetupFocus_<themeCount&&themeSetupFocus_%cols<cols-1&&themeSetupFocus_+1<themeCount)++themeSetupFocus_;afterMove();return;}
    if(nav&SCE_CTRL_UP){if(themeSetupFocus_==themeCount)themeSetupFocus_=std::max(0,themeCount-1);else if(themeSetupFocus_>=cols)themeSetupFocus_-=cols;afterMove();return;}
    if(nav&SCE_CTRL_DOWN){
        if(themeSetupFocus_<themeCount){
            const int next=themeSetupFocus_+cols;
            if(next<themeCount)themeSetupFocus_=next;
            else if(themeSetupFocus_/cols<(themeCount-1)/cols)themeSetupFocus_=themeCount-1;
            else themeSetupFocus_=themeCount;
        }
        afterMove();return;
    }
    if(pressed&SCE_CTRL_CROSS){
        if(themeSetupFocus_==themeCount||themeSetupAppliedFocus_==themeSetupFocus_)closeThemeSetup(true);
        else{applyThemeSetupFocus();}
        return;
    }
    return;
}if (filterModalOpen_) {
        if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_SQUARE)) { closeFilterMenu(); return; }
        if (nav & SCE_CTRL_UP) { moveFilterFocus(0,-1); return; }
        if (nav & SCE_CTRL_DOWN) { moveFilterFocus(0,1); return; }
        if (nav & SCE_CTRL_LEFT) { moveFilterFocus(-1,0); return; }
        if (nav & SCE_CTRL_RIGHT) { moveFilterFocus(1,0); return; }
        if (pressed & SCE_CTRL_CROSS) { selectFilterOption(filterFocus_); return; }
        return; // Filters have modal input priority over SELECT/L/R and catalog actions.
    }
    // News owns its input before SELECT or shoulder shortcuts.
    if(newsVisible_){if(pressed&SCE_CTRL_CIRCLE){closeNewsModal(newsMarkSeenOnClose_);return;}if(pressed&SCE_CTRL_UP||(nav&SCE_CTRL_UP)){if(newsScrollLine_>0)--newsScrollLine_;return;}if(pressed&SCE_CTRL_DOWN||(nav&SCE_CTRL_DOWN)){const int mv=std::max(1,(420-56-88)/22);const int ms=std::max(0,(int)newsLines_.size()-mv);if(newsScrollLine_<ms)++newsScrollLine_;return;}return;}
    if(state_.mode==UiMode::SETTINGS){handleSettingsInput(pressed,nav);return;}
// The final Install All report remains modal until Continue/Restart. Do not
// let SELECT open Settings behind it (and hide the fixed summary).
if (installAllPhase_ == InstallAllPhase::Summary && (pressed & SCE_CTRL_SELECT)) return;
if(pressed&SCE_CTRL_SELECT){openSettings();return;}
if((pressed&SCE_CTRL_LTRIGGER)||(pressed&SCE_CTRL_RTRIGGER)){
        // The shoulder buttons belong to an open modal, never to the
        // catalog underneath it. In the written-feedback dialog they select
        // the report category regardless of the currently focused field.
        if(reportConfirmVisible_) {
            if(!feedbackSending_) {
                if(pressed&SCE_CTRL_LTRIGGER) setFeedbackSuggestion(false);
                else if(pressed&SCE_CTRL_RTRIGGER) setFeedbackSuggestion(true);
            }
            return;
        }
        const bool modalOpen =
            newsVisible_ || themeSetupVisible_ || dataRequestConfirmVisible_ ||
            filterModalOpen_ || essentialPluginsModal_ || pluginRebootModal_ ||
            pluginChoiceModal_ || pspSetupModal_ || webQrVisible_ ||
            savedZipActionVisible_ || archiveWarningVisible_ || storageVisible_ ||
            installAllPhase_!=InstallAllPhase::Hidden;
        if(modalOpen) return;
        const bool canSwitch=!catalogLoading_&&!installProgressActive_&&!isTransitioning()
            &&catalogSwitchCooldownFrames_<=0&&deferredFreeTextures_.empty();
        if(canSwitch){
            if(pressed&SCE_CTRL_LTRIGGER)changeCatalog(-1);else changeCatalog(1);
        }else if(installProgressActive_){
            showToast(::psvitaalive::L(::psvitaalive::TextId::LockedCannotSwitchCatalog), 2600);
        }else if(catalogLoading_){
            showToast(::psvitaalive::L(::psvitaalive::TextId::ChangingCatalog), 2200);
        }else if(catalogSwitchCooldownFrames_>0||!deferredFreeTextures_.empty()){
            showToast(::psvitaalive::L(::psvitaalive::TextId::ToastPleaseWait), 900);
        }
        return;
    }if(installAllPhase_!=InstallAllPhase::Hidden&&installAllPhase_!=InstallAllPhase::Running){
        if (installAllPhase_ == InstallAllPhase::Summary) {
            if (installAllSummaryDeleteConfirm_) {
                if (nav & SCE_CTRL_LEFT) installAllSummaryDeleteFocus_ = 0;
                if (nav & SCE_CTRL_RIGHT) installAllSummaryDeleteFocus_ = 1;
                if (pressed & SCE_CTRL_CIRCLE) installAllSummaryDeleteConfirm_ = false;
                else if (pressed & SCE_CTRL_CROSS) {
                    if (installAllSummaryDeleteFocus_ == 0) installAllSummaryZipChoice(false);
                    else installAllSummaryDeleteConfirm_ = false;
                }
                return;
            }
            if ((nav & SCE_CTRL_UP) && installAllSummarySelected_ > 0)
                --installAllSummarySelected_;
            if ((nav & SCE_CTRL_DOWN) &&
                installAllSummarySelected_ + 1 < static_cast<int>(installAllResults_.size()))
                ++installAllSummarySelected_;
            if (pressed & SCE_CTRL_TRIANGLE) { installAllSummaryZipChoice(true); return; }
            if (pressed & SCE_CTRL_SQUARE) { installAllSummaryZipChoice(false); return; }
            // SELECT reports the highlighted failed step; SQUARE and TRIANGLE
            // preserve the existing saved-ZIP delete/keep controller shortcuts.
            if (pressed & SCE_CTRL_SELECT) {
                sendInstallAllResultReport(installAllSummarySelected_);
                return;
            }
            if (pressed & SCE_CTRL_CROSS) {
                if (installAllPluginInstalled_) {
                    diagnostics::log("[UI] Install All summary: restart requested");
                    scePowerRequestColdReset();
                } else closeInstallAllWizard(false);
            } else if ((pressed & SCE_CTRL_CIRCLE) && !installAllPluginInstalled_) {
                closeInstallAllWizard(false);
            }
            return;
        }
        if (installAllPhase_ == InstallAllPhase::SpaceWarning) {
            if (pressed & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE))
                closeInstallAllWizard(true);
            return;
        }
        if (installAllPhase_ == InstallAllPhase::PickPlugin) {
            if (nav & SCE_CTRL_UP) pluginChoiceScrollLine_ = std::max(0, pluginChoiceScrollLine_ - 1);
            if (nav & SCE_CTRL_DOWN) pluginChoiceScrollLine_ = std::min(pluginChoiceMaxScrollLine_, pluginChoiceScrollLine_ + 1);
            if (nav & SCE_CTRL_LEFT) installAllFocus_ = 0;
            if (nav & SCE_CTRL_RIGHT) installAllFocus_ = 1;
            if (pressed & SCE_CTRL_CIRCLE) { installAllAdvancePluginPick(false); return; }
            if (pressed & SCE_CTRL_CROSS) { installAllAdvancePluginPick(installAllFocus_ == 0); return; }
            return;
        }
        if(pressed&SCE_CTRL_CIRCLE){closeInstallAllWizard(true);return;}
        if(installAllPhase_==InstallAllPhase::Confirm){
            if(nav&SCE_CTRL_LEFT||nav&SCE_CTRL_RIGHT||nav&SCE_CTRL_UP||nav&SCE_CTRL_DOWN){
                installAllFocus_ = 1 - installAllFocus_;
                return;
            }
            if(pressed&SCE_CTRL_CROSS){
                if(installAllFocus_==1){closeInstallAllWizard(true);return;}
                installAllAdvancePick();
                return;
            }
            return;
        }
        // Pick lists
        if(nav&SCE_CTRL_UP){if(installAllFocus_>0)--installAllFocus_;return;}
        if(nav&SCE_CTRL_DOWN){if(installAllFocus_+1<(int)installAllOptions_.size())++installAllFocus_;return;}
        if(pressed&SCE_CTRL_CROSS){
            if(installAllFocus_>=0&&installAllFocus_<(int)installAllOptions_.size()){
                const int di = installAllOptions_[installAllFocus_];
                if(installAllPhase_==InstallAllPhase::PickDownload) installAllChosenDownload_ = di;
                else if(installAllPhase_==InstallAllPhase::PickGameFiles) installAllChosenGameFiles_ = di;
                else if(installAllPhase_==InstallAllPhase::PickDataFiles) installAllChosenDataFiles_ = di;
                installAllAdvancePick();
            }
            return;
        }
        return;
    }if(dataRequestConfirmVisible_){if(pressed&SCE_CTRL_CIRCLE){closeDataRequestConfirm();return;}if(pressed&SCE_CTRL_CROSS){closeDataRequestConfirm();trySendDataRequest();return;}return;}if(reportConfirmVisible_){
    if(pressed&SCE_CTRL_CIRCLE){closeReportConfirm();return;}
    if(feedbackSending_) return;
    if(pressed&SCE_CTRL_TRIANGLE) {
        feedbackPanel_=1-feedbackPanel_;
        if(feedbackPanel_==1)ensureFeedbackFocusVisible();
        return;
    }
    if(feedbackPanel_==0){
        if(nav&SCE_CTRL_UP)feedbackInfoScrollY_-=43;
        if(nav&SCE_CTRL_DOWN)feedbackInfoScrollY_+=43;
        clampFeedbackPanelScroll();
        if(pressed&SCE_CTRL_CROSS){feedbackPanel_=1;ensureFeedbackFocusVisible();}
        return;
    }
    const int previousFeedbackFocus=feedbackFocus_;
    if(nav&SCE_CTRL_UP) feedbackFocus_=std::max(0,feedbackFocus_-1);
    if(nav&SCE_CTRL_DOWN) feedbackFocus_=std::min(4,feedbackFocus_+1);
    if(feedbackFocus_==0 && (nav&(SCE_CTRL_LEFT|SCE_CTRL_RIGHT)))
        setFeedbackSuggestion(!!(nav&SCE_CTRL_RIGHT));
    else if(feedbackFocus_==2 && (nav&(SCE_CTRL_LEFT|SCE_CTRL_RIGHT))){
        const int delta=(nav&SCE_CTRL_RIGHT)?27:-27;
        const auto rect=feedbackFormRects(!feedbackAppName_.empty(),
            feedbackAppNameLines_.size(),feedbackNoticeLines_.size());
        const auto next=feedbackApplyNestedScroll(
            feedbackScrollY_,std::max(0,static_cast<int>(feedbackWrapped_.size())*27-FB_BODY_TEXT_H),
            feedbackFormScrollY_,std::max(0,rect.contentH-FB_VIEW_H),delta);
        feedbackScrollY_=next.inner;
        feedbackFormScrollY_=next.outer;
    }else if(nav&(SCE_CTRL_LEFT|SCE_CTRL_RIGHT)){
        feedbackFormScrollY_+=(nav&SCE_CTRL_RIGHT)?43:-43;
        clampFeedbackPanelScroll();
    }
    // Auto-scroll only when navigating to another field. Manual left/right
    // scrolling must not snap straight back to the previously focused field.
    if(feedbackFocus_!=previousFeedbackFocus)ensureFeedbackFocusVisible();
    if(pressed&SCE_CTRL_CROSS)activateFeedbackFocus();
    return;
}if(installProgressActive_&&installOutcome_==2&&installZipRecoveryAvailable_){
    if(pressed&SCE_CTRL_TRIANGLE){
        if (installAllPhase_ == InstallAllPhase::Running && installAllWaitingRecovery_) {
            installAllResolveRecovery(true);
            return;
        }
        std::string path;
        const bool ok=installZipRecovery_?installZipRecovery_(true,path):false;
        if(ok)showToast(::psvitaalive::L("ZIP_RECOVERY_KEPT"),3000);
        else showToast(::psvitaalive::L("ZIP_RECOVERY_KEEP_FAILED"),3400);
        return;
    }
    if(pressed&SCE_CTRL_CROSS){
        if (installAllPhase_ == InstallAllPhase::Running && installAllWaitingRecovery_) {
            installAllResolveRecovery(false);
            return;
        }
        std::string path;
        const bool ok=installZipRecovery_?installZipRecovery_(false,path):false;
        if(ok)showToast(::psvitaalive::L("ZIP_RECOVERY_DELETED"),2800);
        else showToast(::psvitaalive::L("ZIP_RECOVERY_DELETE_FAILED"),3400);
        return;
    }
    if(pressed&SCE_CTRL_SQUARE){
        trySendErrorReport("ZIP extraction failed",
  installProgressMessage_+" | file="+installProgressFile_+
  " | recovery="+installZipRecoveryPath_+
  " | extract_target="+installZipRecoveryExtractPath_);
        return;
    }
    if(pressed&SCE_CTRL_CIRCLE){
        showToast(::psvitaalive::L("ZIP_RECOVERY_CHOOSE_ACTION"),2800);
        return;
    }
    return;
}if(installProgressActive_ && installOutcome_ == 0 && installPauseSupported_ &&
    (pressed & SCE_CTRL_SQUARE)) {
    if (installProgressStage_ == "Paused") {
        const char* offline = downloadPreflightStatusKey(queryLinkConnectivity());
        if (offline) showToast(::psvitaalive::L(offline), 4300);
        else if (installResume_) installResume_();
    } else if (installProgressStage_ == "Downloading") {
        if (installPause_) installPause_();
    }
    return;
}if(installProgressActive_&&(pressed&SCE_CTRL_SQUARE)&&(installOutcome_==2)&&!installArchiveSourceUnavailable_&&shouldReportInstallFailure(installFailureKind_)&&!isNonReportableInstallError(installProgressMessage_)&&installProgressStage_!="Space"){trySendErrorReport("Installation failed",installProgressMessage_+" | file="+installProgressFile_);return;}if(installProgressActive_&&(pressed&SCE_CTRL_CIRCLE)){if(installOutcome_==1||installOutcome_==2||installOutcome_==3){if(installAcknowledge_)installAcknowledge_();if(installOutcome_==1&&installAllFinishedToast_){installAllFinishedToast_=false;showToast(::psvitaalive::L(::psvitaalive::TextId::ToastAllInstalled),2800);}reportUiState_=0;}else if(installCancel_)installCancel_();return;}if(installProgressActive_){if(pressed&(SCE_CTRL_CROSS|SCE_CTRL_TRIANGLE|SCE_CTRL_SQUARE|SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_LEFT|SCE_CTRL_RIGHT)){if(installOutcome_==0)showToast(::psvitaalive::L(::psvitaalive::TextId::ToastLockedCircleOnly),2400);}return;}if(catalogLoading_)return;
// As with content filters, Circle restores the unfiltered catalog in one
// press, even if focus has moved to the header, tabs or footer.
if (state_.mode == UiMode::FULL_CATALOG && (pressed & SCE_CTRL_CIRCLE) &&
    clearCatalogFilters()) {
    navigationFocus_.catalog();
    return;
}
if (handleChromeNavigation(pressed, nav, direct)) return;
if((pressed&SCE_CTRL_TRIANGLE)&&state_.mode==UiMode::SPLIT_DETAIL&&
   state_.activePanel==UiPanel::Detail&&
   state_.catalog==CatalogType::Homebrew){
    const int i=selectedIndex();
    if(i>=0){
        const auto& item=catalogView()[i];
        const auto local=queryLocalInstall(item);
        if(item.titleId!="PSVAS1178" &&
           (local.state==LocalInstallState::Installed ||
            local.state==LocalInstallState::UpdateAvailable ||
            local.state==LocalInstallState::InstalledUnknown)){
            openInstalledDataMenu(false,item.titleId);
            return;
        }
    }
}
if(pressed&SCE_CTRL_SQUARE){if(canShowFilterButton()){openFilterMenu();return;}if(state_.mode==UiMode::SPLIT_DETAIL&&state_.activePanel==UiPanel::Detail){const int si=selectedIndex();if(si>=0&&itemEligibleForDataRequest(catalogView()[si])){openDataRequestConfirm();return;}}return;}if(state_.mode==UiMode::FULL_CATALOG){if(pressed&SCE_CTRL_CIRCLE)return;if(pressed&SCE_CTRL_TRIANGLE){if(searchRequest_)searchRequest_(searchQuery_);return;}if(nav&SCE_CTRL_LEFT&&state_.focusIndex%3>0)--state_.focusIndex;if(nav&SCE_CTRL_RIGHT&&state_.focusIndex%3<2&&state_.focusIndex+1<(int)catalogView().size())++state_.focusIndex;if(nav&SCE_CTRL_UP)moveCatalogFocus(-1);if(nav&SCE_CTRL_DOWN)moveCatalogFocus(1);clampCatalogScroll();if(pressed&SCE_CTRL_CROSS)startOpeningDetail();return;}if(state_.mode!=UiMode::SPLIT_DETAIL)return;
if(pressed&SCE_CTRL_CIRCLE){startClosingDetail();return;}
if(state_.activePanel==UiPanel::Catalog){
    if(nav&SCE_CTRL_UP)moveCatalogFocus(-1);
    if(nav&SCE_CTRL_DOWN)moveCatalogFocus(1);
    if(((nav&SCE_CTRL_RIGHT)||(pressed&SCE_CTRL_CROSS))&&selectedIndex()>=0){
        state_.activePanel=UiPanel::Detail;
        if(state_.detailScroll==0&&!state_.linkNavigation){
            if(!communityCatalogKey(state_.catalog,catalogView()[selectedIndex()].id).empty()){
                communityHeaderFocus_=true;communityRatings_=false;
            }else focusDetailLink(0);
        }else updateGalleryFocus();
    }
    return;
}
if((nav&SCE_CTRL_UP)&&!(nav&SCE_CTRL_DOWN)){moveDetailFocus(-1);return;}
if((nav&SCE_CTRL_DOWN)&&!(nav&SCE_CTRL_UP)){moveDetailFocus(1);return;}
if(gallery_.focused){
    const int count=selectedIndex()>=0?static_cast<int>(catalogView()[selectedIndex()].screenshots.size()):0;
    if((nav&SCE_CTRL_LEFT)&&count>1&&gallery_.index>0){changeGallery(gallery_.index-1);return;}
    if(nav&SCE_CTRL_RIGHT){changeGallery(gallery_.index+1);return;}
}
if(nav&SCE_CTRL_LEFT){state_.activePanel=UiPanel::Catalog;gallery_.focused=false;return;}
if(pressed&SCE_CTRL_CROSS){
    if(communityHeaderFocus_)openCommunity(communityRatings_);
    else if(state_.linkNavigation)activateFocusedLink();
    else if(gallery_.focused)openGalleryViewer();
}
}
unsigned FullCatalogScreen::colorForStatus(const std::string&s)const{if(s=="Verified")return ACCENT;if(s=="Legacy")return TEXT;if(s=="Archive")return DIM;return TEXT;}void FullCatalogScreen::drawHeader(int w){
    // Near-black bar + dual neon edge (LiveArea brand)
    vita2d_draw_rectangle(0, 0, w, HEADER_H, SURFACE2);
    vita2d_draw_rectangle(0, 0, w, 2, ACCENT);
    vita2d_draw_rectangle(0, HEADER_H - 1, w, 1, ACCENT_SOFT);
    // Brand: logo image (preferred) or compact text fallback
    int searchLeft = 200;
    {
        const bool brand = isBrandColorTheme(settingsEdit_.colorTheme);
        vita2d_texture* logoTex = (brand || !headerLogoMonoTex_) ? headerLogoTex_ : headerLogoMonoTex_;
        if (logoTex) {
        const float lw = (float)vita2d_texture_get_width(logoTex);
        const float lh = (float)vita2d_texture_get_height(logoTex);
        const float maxH = (float)(HEADER_H - 10);
        const float maxW = 190.f;
        float sc = maxH / (lh > 1.f ? lh : 1.f);
        if (lw * sc > maxW) sc = maxW / (lw > 1.f ? lw : 1.f);
        const float dw = lw * sc;
        const float dh = lh * sc;
        const float dx = 10.f;
        const float dy = ((float)HEADER_H - dh) * 0.5f;
        if (brand || !headerLogoMonoTex_)
            vita2d_draw_texture_scale(logoTex, dx, dy, sc, sc);
        else
            vita2d_draw_texture_tint_scale(logoTex, dx, dy, sc, sc, ACCENT);
        searchLeft = (int)(dx + dw + 12.f);
        if (searchLeft < 160) searchLeft = 160;
        } else {
        ::psvitaalive::ui::uiDrawText(&font_, 14, 30, ACCENT, 0.98f, "PSVitaAlive");
        searchLeft = 200;
        }
    }
    // Keep filter dimensions. Account replaces the clock at the far right.
    const bool account=::psvitaalive::CommunityPreview::accountBetaAvailable();
    const int barY = 10, barH = 32;
    const int barX = searchLeft;
    const bool showContentFilter = canShowFilterButton();
    const int gdW = FILTER_CHIP_W;
    const int barW = std::max(100, w - barX - headerStatusReserve(account) -
        (showContentFilter ? gdW + FILTER_CHIP_GAP : 0));
    const int gdX = barX + barW + FILTER_CHIP_GAP;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_input,barX,barY,barW,barH,SURFACE);
        if (searchQuery_.empty()) skin::icon(skin::icons_atlas::icon_search,barX+7,barY+5,22,DIM);
    } else {
        vita2d_draw_rectangle(barX, barY, barW, barH, SURFACE);
        vita2d_draw_rectangle(barX - 1, barY - 1, barW + 2, 1, withAlpha(ACCENT, 50));
        vita2d_draw_rectangle(barX - 1, barY + barH, barW + 2, 1, withAlpha(ACCENT, 50));
        vita2d_draw_rectangle(barX - 1, barY - 1, 1, barH + 2, withAlpha(ACCENT, 50));
        vita2d_draw_rectangle(barX + barW, barY - 1, 1, barH + 2, withAlpha(ACCENT, 50));
        vita2d_draw_rectangle(barX, barY, barW, 1, withAlpha(ACCENT, 140));
        vita2d_draw_rectangle(barX, barY + barH - 1, barW, 1, withAlpha(ACCENT, 140));
        vita2d_draw_rectangle(barX, barY, 1, barH, withAlpha(ACCENT, 140));
        vita2d_draw_rectangle(barX + barW - 1, barY, 1, barH, withAlpha(ACCENT, 140));
    }
    if (searchQuery_.empty()) {
        const char* placeholder=::psvitaalive::L(::psvitaalive::TextId::SearchPlaceholder);
        if (skin::ready()) {
            std::string label=placeholder;
            const auto suffix=label.rfind('(');
            if(suffix!=std::string::npos) label.erase(suffix);
            while(!label.empty() && label.back()==' ') label.pop_back();
            skin::hint(&font_,barX+32,barY+22,std::max(1,barW-66),DIM,.66f,label.c_str());
            skin::control(skin::controls_atlas::ctrl_triangle_classic,barX+barW-30,barY+3,26);
        } else ::psvitaalive::ui::uiDrawText(&font_,barX+12,barY+22,DIM,.66f,placeholder);
    } else {
        ::psvitaalive::ui::uiDrawText(&font_, barX + 12, barY + 22, ACCENT, 0.64f, ::psvitaalive::L(::psvitaalive::TextId::FilterActiveLabel));
        ::psvitaalive::ui::uiDrawText(&font_, barX + 78, barY + 22, WHITE, 0.66f, ellipsize(searchQuery_, 20).c_str());
        skin::hint(&font_,barX+barW-54,barY+21,52,DIM,.56f,::psvitaalive::L(::psvitaalive::TextId::FilterClearHint),true,20);
    }
    const int clearWidth = searchQuery_.empty() ? 0 : 56;
    drawChromeFocus(FocusZone::Header, 0, barX, barY, barW - clearWidth, barH);
    if (clearWidth)
        drawChromeFocus(FocusZone::Header, 1, barX + barW - clearWidth, barY, clearWidth, barH);
    // Square is drawn geometrically: it works even if a .pgf font lacks '□'.
    // The label gets its own clipping strip and scrolls if localized text overflows.
    if (showContentFilter) {
        const char* contentLabel=nullptr;
        const char* orderLabel=nullptr;
        const bool filtered=filterMode_!=ContentFilter::All||catalogOrder_!=CatalogOrder::Default;
        if(filtered){
            int count=0;
            const auto* options=filterOptionsForCatalog(count);
            for(int i=0;i<count;++i){
                const auto& option=options[i];
                if(option.mode==ContentFilter::All||option.mode==ContentFilter::Heading||
                    !filterOptionSelected(option))continue;
                if(option.mode==ContentFilter::Order)orderLabel=filterOptionLabel(option);
                else contentLabel=filterOptionLabel(option);
            }
        }
        char bothLabels[256];
        const char* activeFilterLabel=contentLabel?contentLabel:
            orderLabel?orderLabel : ::psvitaalive::L("FILTERS_MENU_TITLE");
        if(contentLabel&&orderLabel){
            sceClibSnprintf(bothLabels,sizeof(bothLabels),"%s  /  %s",contentLabel,orderLabel);
            activeFilterLabel=bothLabels;
        }
        const unsigned chipBg=filtered?SURFACE:SURFACE2;
        const unsigned chipFg=filtered?WHITE:ACCENT;
        if (skin::ready()) {
            skin::surface(skin::ui_atlas::ui_button_secondary,gdX,FILTER_CHIP_Y,gdW,FILTER_CHIP_H,chipBg);
            skin::control(skin::controls_atlas::ctrl_square_classic,gdX+9,FILTER_CHIP_Y+4,28);
        } else {
            vita2d_draw_rectangle(gdX, FILTER_CHIP_Y, gdW, FILTER_CHIP_H, chipBg);
            vita2d_draw_rectangle(gdX, FILTER_CHIP_Y, gdW, 3, ACCENT);
            vita2d_draw_rectangle(gdX, FILTER_CHIP_Y, 3, FILTER_CHIP_H, ACCENT);
            vita2d_draw_rectangle(gdX + gdW - 2, FILTER_CHIP_Y, 2, FILTER_CHIP_H, ACCENT);
            vita2d_draw_rectangle(gdX, FILTER_CHIP_Y + FILTER_CHIP_H - 2, gdW, 2, ACCENT);
            constexpr int side = 17;
            const int sx = gdX + 13, sy = FILTER_CHIP_Y + (FILTER_CHIP_H - side) / 2;
            vita2d_draw_rectangle(sx, sy, side, 2, chipFg);
            vita2d_draw_rectangle(sx, sy + side - 2, side, 2, chipFg);
            vita2d_draw_rectangle(sx, sy, 2, side, chipFg);
            vita2d_draw_rectangle(sx + side - 2, sy, 2, side, chipFg);
        }
        drawFilterMarqueeText(&font_, gdX + 43, FILTER_CHIP_Y + 26,
            gdW - 54, FILTER_CHIP_Y + 3, FILTER_CHIP_Y + FILTER_CHIP_H - 3,
            chipFg, 0.89f, activeFilterLabel, true);
        drawChromeFocus(FocusZone::Header, 2, gdX, FILTER_CHIP_Y, gdW, FILTER_CHIP_H);
    }
    const int accountX=w-HEADER_ACCOUNT_MARGIN-HEADER_ACCOUNT_W;
    const int batteryRight=account?accountX:w;
    drawBatteryIndicator(&font_,batteryRight-HEADER_BATTERY_W/2,17,.72f,true);
    if(account){
        const int cx=accountX+HEADER_ACCOUNT_W/2,cy=HEADER_ACCOUNT_Y+HEADER_ACCOUNT_H/2;
        const bool focus = chromeFocusVisible(FocusZone::Header) && navigationFocus_.index == 3;
        const bool linked = community_.betaLinked();
        const auto chamferedSquare = [cx, cy](int size, int cut, unsigned color) {
            const int x = cx - size / 2, y = cy - size / 2;
            vita2d_draw_rectangle(x, y + cut, size, size - 2 * cut, color);
            for (int row = 0; row < cut; ++row) {
                const int inset = cut - row;
                vita2d_draw_rectangle(x + inset, y + row, size - 2 * inset, 1, color);
                vita2d_draw_rectangle(x + inset, y + size - 1 - row, size - 2 * inset, 1, color);
            }
        };
        if (focus) {
            chamferedSquare(42, 7, ACCENT);
            chamferedSquare(38, 6, SURFACE);
        } else if(linked&&community_.replyNotices().unread()){
            // Unread is a fine amber pulse, not the thick selection outline.
            const unsigned phase=static_cast<unsigned>(sceKernelGetProcessTimeWide()/8000ULL%200ULL);
            const unsigned strength=phase<=100?phase:200-phase;
            chamferedSquare(40,7,withAlpha(RGBA8(247,181,90,255),65+strength));
            chamferedSquare(37,6,SURFACE);
        }
        if (headerAccountTex_) {
            constexpr float tileSize = 36.f;
            const float sx = tileSize / vita2d_texture_get_width(headerAccountTex_);
            const float sy = tileSize / vita2d_texture_get_height(headerAccountTex_);
            vita2d_draw_texture_scale(headerAccountTex_, cx - tileSize / 2, cy - tileSize / 2, sx, sy);
        } else {
            chamferedSquare(34, 5, SURFACE);
            vita2d_draw_fill_circle(cx, cy - 5, 4, TEXT);
            vita2d_draw_fill_circle(cx, cy + 7, 8, TEXT);
            vita2d_draw_rectangle(cx - 9, cy + 9, 18, 8, SURFACE);
        }
        if (linked) {
            vita2d_draw_fill_circle(cx + 11, cy + 11, 4, BG);
            vita2d_draw_fill_circle(cx + 11, cy + 11, 3, ACCENT);
        }
    }
}

void FullCatalogScreen::drawTabs(int w){
    vita2d_draw_rectangle(0, HEADER_H, w, TABS_H, SURFACE2);
    vita2d_draw_rectangle(0, HEADER_H, w, 1, BORDER);
    float tw = (float)w / (int)CatalogType::Count;
    // Sliding neon underline under active tab
    vita2d_draw_rectangle((int)tabIndicatorX_ + 8, HEADER_H + TABS_H - 3, (int)tw - 16, 3, ACCENT);
    vita2d_draw_rectangle((int)tabIndicatorX_ + 8, HEADER_H + TABS_H - 5, (int)tw - 16, 2, ACCENT_SOFT);
    for (int i = 0; i < (int)CatalogType::Count; ++i) {
        int x = (int)(i * tw);
        bool a = (int)state_.catalog == i;
        if (a) {
            skin::surface(skin::ui_atlas::ui_tab_idle,x + 4, HEADER_H + 4, (int)tw - 8, TABS_H - 8, SURFACE);
        }
        const char* name = catalogName((CatalogType)i);
        // Count only on the active catalog tab (total apps currently loaded for it).
        if (a && !catalogLoading_) {
            char label[96];
            // Prefer filtered view size when a search/filter is active so the number matches the list.
            const unsigned count = (unsigned)catalogView().size();
            sceClibSnprintf(label, sizeof(label), "%s (%u)", name, count);
            float sc = 0.84f;
            const int maxW = (int)tw - 20;
            while (sc > 0.60f && ::psvitaalive::ui::uiTextWidth(&font_, sc, label) > maxW)
                sc -= 0.04f;
            ::psvitaalive::ui::uiDrawText(&font_, x + 12, HEADER_H + 24, ACCENT, sc, label);
        } else {
            ::psvitaalive::ui::uiDrawText(&font_, x + 12, HEADER_H + 24, a ? ACCENT : TEXT, a ? 0.86f : 0.76f, name);
        }
    }
    if (chromeFocusVisible(FocusZone::Tabs)) {
        const int tab = navigationFocus_.index;
        if (tab >= 0 && tab < static_cast<int>(CatalogType::Count))
            drawChromeFocus(FocusZone::Tabs, tab, static_cast<int>(tab * tw) + 3,
                HEADER_H + 2, static_cast<int>(tw) - 6, TABS_H - 7);
    }
    // Reuse the bottom edge of the tabs as a progress divider: no layout changes.
    if (catalogSyncActive_) {
        constexpr int lineH = 2;
        const int y = HEADER_H + TABS_H - lineH;
        vita2d_draw_rectangle(0, y, w, lineH, withAlpha(ACCENT, 45));
        if (catalogSyncIndeterminate_) {
            // Unknown Content-Length: moving segment, never a fabricated percentage.
            const int segment = std::max(36, w / 5);
            const int x = (int)((sceKernelGetProcessTimeWide() / 1500ULL) %
                                (uint64_t)(w + segment)) - segment;
            const int left = std::max(0, x);
            const int right = std::min(w, x + segment);
            if (right > left) vita2d_draw_rectangle(left, y, right - left, lineH, ACCENT);
        } else {
            const int fill = (int)(w * catalogSyncProgress_);
            if (fill > 0) vita2d_draw_rectangle(0, y, fill, lineH, ACCENT);
        }
    }
}
bool FullCatalogScreen::prepareImageTexture(const std::string&url,const std::string&ns,bool highPriority,bool diskOnly){
    static std::set<std::string> failedTextureLoads;
    if(!imageCache_||url.empty())return false;
    const std::string path=imageCache_->pathFor(url,ns);
    auto it=textures_.find(path);
    if(it!=textures_.end()&&it->second){touchTexture(path);return false;}
    const bool shot=ns=="shot";
    if(queueProtected_ && shot &&
       !queueScreenshotTransferAllowed(queueStatus_.state==::psvitaalive::InstallStatus::State::Downloading,
           queueStatus_.stage=="Downloading",queueStatus_.zipRecoveryAvailable,
           queuePauseTransition_||queueGlobalPaused_,keyboardVisible()))return false;
    if((!queueProtected_ && !queueVisible_) || ns=="app" || (queueProtected_&&shot&&!queueVisible_))
        imageCache_->request(url,ns,highPriority,diskOnly);
    if(imageCache_->isFailed(path))return false;
    if(failedTextureLoads.find(path)!=failedTextureLoads.end())return false;
    // Pace only new screenshot uploads during ordinary transfer, independently
    // of icons so a busy icon list cannot starve the selected screenshot.
    if(queueProtected_ && shot && sceKernelGetProcessTimeWide()<queueScreenshotUploadAfterUs_)return false;
    if(queueProtected_ && queueStatus_.state==::psvitaalive::InstallStatus::State::Installing) {
        const auto now=sceKernelGetProcessTimeWide();
        if(now<queueImageDecodeAfterUs_)return false;
    }
    // All normalized catalog images are decoded on the existing cache worker.
    // Only the bounded RGBA upload touches the GPU on the UI thread.
    {
        ImageCache::DecodedIcon pixels;
        if(!imageCache_->takeDecodedIcon(path,pixels))return false;
        if(queueProtected_){
            const auto nextUpload=sceKernelGetProcessTimeWide()+350000ULL;
            if(shot)queueScreenshotUploadAfterUs_=nextUpload;
            else queueImageDecodeAfterUs_=nextUpload;
        }
        if(!pixels.width || !pixels.height ||
           pixels.rgba.size()!=static_cast<size_t>(pixels.width)*pixels.height*4) {
            diagnostics::log("[UI] texture load failed: invalid decoded pixels ns="+ns+" path="+path);
            failedTextureLoads.insert(path);return true;
        }
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        static uint64_t lastUploadLog=0;
        QueueUiSpan perf(shot?"screenshot_upload":"icon_upload",lastUploadLog);
#endif
        auto* texture=vita2d_create_empty_texture(pixels.width,pixels.height);
        if(!texture){failedTextureLoads.insert(path);return true;}
        auto* dst=static_cast<unsigned char*>(vita2d_texture_get_datap(texture));
        const size_t stride=vita2d_texture_get_stride(texture);
        const size_t rowBytes=static_cast<size_t>(pixels.width)*4;
        if(!dst || stride<rowBytes) {
            vita2d_free_texture(texture);failedTextureLoads.insert(path);return true;
        }
        for(unsigned y=0;y<pixels.height;++y)
            std::memcpy(dst+y*stride,pixels.rgba.data()+y*rowBytes,rowBytes);
        evictTextureIfNeeded(ns);
        textures_[path]=texture;textureOrder_.push_back(path);
        return true;
    }
}
int FullCatalogScreen::detailScreenshotContentOffset(const CatalogItem& item, int panelWidth) {
    // Exactly mirror drawDetailLinks + emitTextSection. Old visibility code
    // estimated links using linkDetails.size(), ignoring grouped sections,
    // permanent Web QR, saved ZIPs and the primary action. It evicted shots
    // while their real rectangles were still visible.
    int offset = linkLayoutTotalHeight((queuedJobFor(item)?std::vector<LinkLayoutRow>{}:buildLinkLayout(item)))
        + WEB_QR_BLOCK_H + savedZipBlockHeight(item);
    if (primaryActionFor(item) != PrimaryAction::None)
        offset += LINK_SECTION_H + 4 + INSTALL_ALL_BLOCK_H + 8;

    const int bodyWidth = std::max(1, panelWidth - 36);
    auto appendTextSection = [&](const std::string& text) {
        const int count = static_cast<int>(wrapDetailLines(text, bodyWidth, false).size());
        if (count > 0)
            offset += DETAIL_SECTION_H + count * detailLineHeight() + DETAIL_SECTION_GAP;
    };
    appendTextSection(item.description);
    appendTextSection(item.longDescription);
    // The first screenshot starts after the CAPTURAS section header.
    return offset + DETAIL_SECTION_H;
}


DetailGalleryRect FullCatalogScreen::galleryPreview(const CatalogItem& item,int scroll){
    const int y=HEADER_H+TABS_H+DETAIL_HEADER_H+10+detailScreenshotContentOffset(item,DETAIL_PANEL_W)-scroll;
    return DetailExpandedLayout::preview(CATALOG_PANEL_W,DETAIL_PANEL_W,y);
}
void FullCatalogScreen::updateGalleryFocus(){
    const int i=selectedIndex();
    if(i<0 || state_.mode!=UiMode::SPLIT_DETAIL || state_.linkNavigation || state_.activePanel!=UiPanel::Detail || catalogView()[i].screenshots.empty()){
        gallery_.focused=false;return;
    }
    const auto rect=galleryPreview(catalogView()[i],state_.detailScroll);
    const int top=HEADER_H+TABS_H+DETAIL_HEADER_H+10,bottom=SCREEN_H-FOOTER_H-10;
    const int center=rect.y+rect.h/2;
    gallery_.focused=center>=top+35&&center<=bottom-35;
}
void FullCatalogScreen::changeGallery(int target){
    const int i=selectedIndex();if(i<0)return;
    gallery_.select(target,std::min(5,static_cast<int>(catalogView()[i].screenshots.size())),sceKernelGetProcessTimeWide());
}
void FullCatalogScreen::openGalleryViewer(){
    const int i=selectedIndex();if(i<0||state_.linkNavigation||catalogView()[i].screenshots.empty())return;
    const auto rect=galleryPreview(catalogView()[i],static_cast<int>(visualDetailScroll_));
    if(!rect.intersects(HEADER_H+TABS_H+DETAIL_HEADER_H+10,SCREEN_H-FOOTER_H-10))return;
    // Keep scroll and index; modal owns input until its closing animation finishes.
    state_.detailScroll=static_cast<int>(visualDetailScroll_);
    gallery_.focused=true;gallery_.open(rect,sceKernelGetProcessTimeWide());
    galleryModalTouch_=false;galleryGestureBlocked_=true;
}
bool FullCatalogScreen::handleGalleryTap(int x,int y){
    const int i=selectedIndex();if(i<0||catalogView()[i].screenshots.empty())return false;
    const auto rect=galleryPreview(catalogView()[i],static_cast<int>(visualDetailScroll_));
    if(!rect.intersects(HEADER_H+TABS_H+DETAIL_HEADER_H+10,SCREEN_H-FOOTER_H-10))return false;
    const int count=std::min(5,static_cast<int>(catalogView()[i].screenshots.size()));
    if(rect.contains(x,y)){exitLinkNavigation();communityHeaderFocus_=false;gallery_.focused=true;openGalleryViewer();return true;}
    if(count>1&&y>=rect.y&&y<rect.y+rect.h){
        if(x>=rect.x-DetailExpandedLayout::gallerySideReach&&x<rect.x){exitLinkNavigation();communityHeaderFocus_=false;gallery_.focused=true;changeGallery(gallery_.index-1);return true;}
        if(x>=rect.x+rect.w&&x<rect.x+rect.w+DetailExpandedLayout::gallerySideReach){exitLinkNavigation();communityHeaderFocus_=false;gallery_.focused=true;changeGallery(gallery_.index+1);return true;}
    }
    if(count>1&&y>=rect.y+rect.h&&y<rect.y+rect.h+30){
        const int first=rect.x+rect.w/2-(count-1)*10;
        for(int j=0;j<count;++j)if(std::abs(x-(first+j*20))<10){exitLinkNavigation();communityHeaderFocus_=false;gallery_.focused=true;changeGallery(j);return true;}
    }
    return false;
}
void FullCatalogScreen::drawGalleryImages(const CatalogItem& item,DetailGalleryRect rect,int clipTop,int clipBottom,bool slide){
    const int count=std::min(5,static_cast<int>(item.screenshots.size()));
    if(count==0||rect.w<=0||rect.h<=0)return;
    const int t=std::max(rect.y,clipTop),b=std::min(rect.y+rect.h,clipBottom);
    if(b<=t)return;
    vita2d_enable_clipping();vita2d_set_clip_rectangle(rect.x,t,rect.x+rect.w,b);
    const int current=std::max(0,std::min(count-1,gallery_.index));
    const uint64_t now=sceKernelGetProcessTimeWide();
    if(slide && gallery_.previous>=0&&gallery_.previous<count&&gallery_.sliding(now)){
        const float p=easeInOut(static_cast<float>(now-gallery_.slideStart)/DetailGalleryState::slideDuration);
        const int offset=static_cast<int>(p*rect.w)*gallery_.direction;
        drawImage(item.screenshots[gallery_.previous],"shot",rect.x-offset,rect.y,rect.w,rect.h);
        drawImage(item.screenshots[current],"shot",rect.x+gallery_.direction*rect.w-offset,rect.y,rect.w,rect.h);
    }else drawImage(item.screenshots[current],"shot",rect.x,rect.y,rect.w,rect.h);
}
void FullCatalogScreen::drawGallery(const CatalogItem& item,DetailGalleryRect r,int top,int bottom){
    const int count=std::min(5,static_cast<int>(item.screenshots.size()));
    if(count<=0||r.w<=0||r.h<=0)return;
    const int current=std::max(0,std::min(count-1,gallery_.index));
    const uint64_t now=sceKernelGetProcessTimeWide();
    DetailGalleryRect focusRect=r;
    // Keep the opening/closing panel and the expanded modal free of side cards.
    // The regular 25/75 panel owns the wider clipped drawing area.
    if(count==1||state_.mode!=UiMode::SPLIT_DETAIL||gallery_.modalActive()){
        drawGalleryImages(item,r,top,bottom,false);
    }else{
        const int left=CATALOG_PANEL_W+2,right=SCREEN_W-18;
        vita2d_enable_clipping();vita2d_set_clip_rectangle(left,top,right,bottom);
        const auto resident=gallery_.resident(count,queueProtected_,now);
        auto allowed=[&](int i){return i>=0&&i<count&&std::find(resident.begin(),resident.end(),i)!=resident.end();};
        auto card=[&](int i,float slot){
            if(!allowed(i))return;
            const auto a=DetailExpandedLayout::galleryCard(r,slot);
            if(!a.intersects(top,bottom))return;
            vita2d_draw_rectangle(a.x-1,a.y-1,a.w+2,a.h+2,BORDER);
            drawImage(item.screenshots[i],"shot",a.x,a.y,a.w,a.h);
            const float distance=slot<0.f?-slot:slot;
            if(distance>0.f)vita2d_draw_rectangle(a.x,a.y,a.w,a.h,RGBA8(0,0,0,static_cast<unsigned>(100.f*distance)));
        };
        if(gallery_.sliding(now)&&gallery_.previous>=0&&gallery_.previous<count){
            const float p=easeInOut(static_cast<float>(now-gallery_.slideStart)/DetailGalleryState::slideDuration);
            const float dir=static_cast<float>(gallery_.direction);
            const float outgoing=-dir*p,incoming=dir*(1.f-p);
            // The third (new forward) card emerges from beneath the stack.
            card(current+gallery_.direction,dir*p);
            if(p<.5f){
                card(current,incoming);card(gallery_.previous,outgoing);
                focusRect=DetailExpandedLayout::galleryCard(r,outgoing);
            }else{
                card(gallery_.previous,outgoing);card(current,incoming);
                focusRect=DetailExpandedLayout::galleryCard(r,incoming);
            }
        }else{
            card(current-1,-1.f);card(current+1,1.f);card(current,0.f);
        }
    }
    vita2d_enable_clipping();vita2d_set_clip_rectangle(CATALOG_PANEL_W+2,top,SCREEN_W-18,bottom);
    if(gallery_.focused&&state_.activePanel==UiPanel::Detail&&chromeFocusVisible(FocusZone::Catalog))
        skin::focus(focusRect.x-2,focusRect.y-2,focusRect.w+4,focusRect.h+4,ACCENT);
    if(count>1){
        // Outer arrows stay outside the exposed parts of the stacked cards.
        skin::hint(&font_,r.x-DetailExpandedLayout::gallerySideReach,r.y+r.h/2+9,40,current>0?WHITE:DIM,1.20f,"‹",true);
        skin::hint(&font_,r.x+r.w+DetailExpandedLayout::gallerySideReach-40,r.y+r.h/2+9,40,current+1<count?WHITE:DIM,1.20f,"›",true);
        for(int j=0;j<count;++j)skin::surface(skin::ui_atlas::ui_badge,r.x+r.w/2-(count-1)*10+j*20-4,r.y+r.h+11,8,8,j==current?ACCENT:DIM);
    }
    const std::string page=std::to_string(current+1)+" / "+std::to_string(count);
    skin::hint(&font_,r.x+r.w-80,r.y+r.h+23,80,TEXT,.80f,page.c_str(),true);
    if(gallery_.focused)skin::hint(&font_,r.x-100,r.y+r.h+23,130,ACCENT,.80f,::psvitaalive::L("GALLERY_EXPAND"),true);
}
void FullCatalogScreen::drawGalleryViewer(){
    const int i=selectedIndex();
    if(!gallery_.modalActive()||i<0||catalogView()[i].screenshots.empty())return;
    const auto& item=catalogView()[i];const int count=std::min(5,static_cast<int>(item.screenshots.size()));
    const auto m=DetailExpandedLayout::modal,target=DetailExpandedLayout::modalImage;
    const uint64_t now=sceKernelGetProcessTimeWide();
    float p=1.f;
    if(gallery_.viewer==DetailGalleryState::Viewer::Opening)p=easeInOut(static_cast<float>(now-gallery_.viewerStart)/DetailGalleryState::openingDuration);
    if(gallery_.viewer==DetailGalleryState::Viewer::Closing)p=1.f-easeInOut(static_cast<float>(now-gallery_.viewerStart)/DetailGalleryState::closingDuration);
    auto lerp=[&](int a,int b){return a+static_cast<int>((b-a)*p);};
    const auto a=gallery_.origin;
    DetailGalleryRect image{lerp(a.x,target.x),lerp(a.y,target.y),lerp(a.w,target.w),lerp(a.h,target.h)};
    vita2d_disable_clipping();vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,static_cast<unsigned>(190*p)));
    if(p>0.f){
        const DetailGalleryRect frame{lerp(a.x-8,m.x),lerp(a.y-8,m.y),lerp(a.w+16,m.w),lerp(a.h+16,m.h)};
        skin::surface(skin::ui_atlas::ui_dialog,frame.x,frame.y,frame.w,frame.h,withAlpha(PANEL,static_cast<unsigned>(255*p)));
    }
    if(p>=.98f){
        const auto page=std::to_string(gallery_.index+1)+" / "+std::to_string(count);
        drawMarqueeText(&font_,m.x+20,m.y+26,m.w-150,WHITE,1.00f,item.name,false,m.x,m.y,m.x+m.w,m.y+m.h);
        skin::hint(&font_,m.x+m.w-110,m.y+26,90,ACCENT,.95f,page.c_str(),true);
    }
    const int clipTop=lerp(HEADER_H+TABS_H+DETAIL_HEADER_H+10,0);
    const int clipBottom=lerp(SCREEN_H-FOOTER_H-10,SCREEN_H);
    drawGalleryImages(item,image,clipTop,clipBottom,false);
    vita2d_disable_clipping();
    if(p>=.98f){
        skin::hint(&font_,m.x+20,m.y+m.h-13,200,WHITE,.9f,::psvitaalive::L("BTN_O_CLOSE"));
        if(count>1){
            skin::hint(&font_,m.x+220,m.y+m.h-13,m.w-240,TEXT,.88f,::psvitaalive::L("GALLERY_VIEW_HINT"),true);
            skin::hint(&font_,m.x+4,target.y+target.h/2+7,32,gallery_.index>0?WHITE:DIM,1.15f,"‹",true);
            skin::hint(&font_,m.x+m.w-36,target.y+target.h/2+7,32,gallery_.index+1<count?WHITE:DIM,1.15f,"›",true);
        }
    }
}

bool FullCatalogScreen::queueStorageContended() const {
    return queueProtected_ && queueStatus_.state==::psvitaalive::InstallStatus::State::Installing;
}
void FullCatalogScreen::refreshQueueHistoryIcons() {
    historyIconUrls_.clear();
    historyFailedIconPaths_.clear();
    if(!queueHistory_)return;
    const auto& entries=queueHistory_->entries();
    historyIconUrls_.resize(entries.size());
    for(size_t i=0;i<entries.size();++i) {
        const auto& entry=entries[i];
        if(entry.titleId.empty())continue;
        const CatalogItem* match=nullptr;
        for(const auto& item:allItems_) {
            if(item.titleId!=entry.titleId)continue;
            if(match){match=nullptr;break;}
            match=&item;
        }
        if(match)historyIconUrls_[i]=match->icon.empty()?match->cover:match->icon;
    }
}
bool FullCatalogScreen::prepareHistoryIcon(size_t index) {
    if(!imageCache_ || !queueHistory_ || index>=queueHistory_->entries().size())return false;
    if(index<historyIconUrls_.size() && !historyIconUrls_[index].empty())
        return prepareImageTexture(historyIconUrls_[index],"app");
    const auto& key=queueHistory_->entries()[index].iconCacheKey;
    const auto path=imageCache_->historyIconPath(key);
    if(path.empty() || historyFailedIconPaths_.count(path))return false;
    const auto it=textures_.find(path);
    if(it!=textures_.end() && it->second){touchTexture(path);return false;}
    imageCache_->requestHistoryIcon(key);
    if(imageCache_->isFailed(path))return false;
    ImageCache::DecodedIcon pixels;
    if(!imageCache_->takeDecodedIcon(path,pixels))return false;
    if(!pixels.width || !pixels.height ||
       pixels.rgba.size()!=static_cast<size_t>(pixels.width)*pixels.height*4) {
        historyFailedIconPaths_.insert(path);return true;
    }
    auto* texture=vita2d_create_empty_texture(pixels.width,pixels.height);
    if(!texture){historyFailedIconPaths_.insert(path);return true;}
    auto* dst=static_cast<unsigned char*>(vita2d_texture_get_datap(texture));
    const size_t stride=vita2d_texture_get_stride(texture),rowBytes=static_cast<size_t>(pixels.width)*4;
    if(!dst || stride<rowBytes) {
        vita2d_free_texture(texture);historyFailedIconPaths_.insert(path);return true;
    }
    for(unsigned y=0;y<pixels.height;++y)
        std::memcpy(dst+y*stride,pixels.rgba.data()+y*rowBytes,rowBytes);
    evictTextureIfNeeded("app");
    textures_[path]=texture;textureOrder_.push_back(path);
    return true;
}
void FullCatalogScreen::drawHistoryIcon(size_t index,int x,int y,int size) {
    if(index<historyIconUrls_.size() && !historyIconUrls_[index].empty()) {
        drawImage(historyIconUrls_[index],"app",x,y,size,size);
        return;
    }
    const auto path=imageCache_ && queueHistory_ && index<queueHistory_->entries().size()?
        imageCache_->historyIconPath(queueHistory_->entries()[index].iconCacheKey):std::string{};
    const auto it=textures_.find(path);
    vita2d_draw_rectangle(x,y,size,size,SURFACE2);
    if(it!=textures_.end() && it->second) {
        const float w=static_cast<float>(vita2d_texture_get_width(it->second));
        const float h=static_cast<float>(vita2d_texture_get_height(it->second));
        if(w>0.f && h>0.f) {
            const float scale=std::min(size/w,size/h);
            touchTexture(path);
            vita2d_draw_texture_scale(it->second,x+(size-w*scale)*.5f,y+(size-h*scale)*.5f,scale,scale);
            return;
        }
    }
    // No trustworthy icon available: display the standard download motif.
    const int cx=x+size/2,cy=y+size/2,unit=std::max(2,size/10);
    vita2d_draw_rectangle(cx-unit/2,cy-2*unit,unit,3*unit,DIM);
    vita2d_draw_rectangle(cx-2*unit,cy,4*unit,unit,DIM);
    vita2d_draw_rectangle(cx-unit,cy+unit,2*unit,unit,DIM);
    vita2d_draw_rectangle(cx-2*unit,cy+2*unit,4*unit,unit/2+1,DIM);
}
void FullCatalogScreen::prepareUpdateIcons() {
    if(!imageCache_ || updateTouchDown_ || !deferredFreeTextures_.empty() ||
       sceKernelGetProcessTimeWide()<imageWorkResumeAfterUs_)return;
    // Identical residency rule to the queue: only three visible app icons,
    // one existing LRU, one decode/upload per frame. No independent cache.
    std::unordered_set<std::string> keep;
    const std::string* icons[kQueueRows]={};
    int count=0;
    for(int r=updateScroll_;r<static_cast<int>(updateRows_.size()) && r<updateScroll_+kQueueRows;++r) {
        const size_t index=updateRows_[r].index;if(index>=allItems_.size())continue;
        const auto& item=allItems_[index];const auto& url=item.icon.empty()?item.cover:item.icon;
        if(!url.empty()){icons[count++]=&url;keep.insert(imageCache_->pathFor(url,"app"));}
    }
    imageCache_->cancelQueuedExcept(keep);
    for(int n=0;n<count;++n)if(prepareImageTexture(*icons[n],"app"))break;
}
bool FullCatalogScreen::canProbeCatalogCoversDuringDebounce() const {
    return catalogSwitchCooldownFrames_>0 &&
        state_.mode==UiMode::FULL_CATALOG && !catalogLoading_ && !queueProtected_ &&
        !queueVisible_ && !updateCenterVisible_ && !communityVisible_ &&
        !storageVisible_ && !installedDataVisible_ && !newsVisible_ &&
        !themeSetupVisible_ && !essentialPluginsModal_ && !filterModalOpen_ &&
        !reportConfirmVisible_ && !dataRequestConfirmVisible_ &&
        !archiveWarningVisible_ && !webQrVisible_ && !admissionSpaceNotice_.visible;
}
void FullCatalogScreen::prepareVisibleTextures(){
    const bool cachedCatalogCoversOnly=canProbeCatalogCoversDuringDebounce();
    if(queueProtected_ && gProtectionActive)return;
    if(!imageCache_||catalogLoading_||installProgressActive_||mediaTexturesSuspended_)return;
    if(updateCenterVisible_ && !queueVisible_) {prepareUpdateIcons();return;}
    if(queueVisible_) {
        // Share the bounded app LRU and single image worker. Only visible
        // queue icons are requested; the worker gates network by install phase.
        if(!queueSession_ || queueConfirmCancel_ || queueTouchDown_ ||
           !deferredFreeTextures_.empty())return;
        if(queueHistoryMode()) {
            if(queueRecoveryMode() || !queueHistory_)return;
            const auto count=queueHistory_->entries().size();
            const size_t first=queueDetail_?(queueSelectedId_?static_cast<size_t>(queueSelectedId_-1):count):
                static_cast<size_t>(std::max(0,queueScroll_));
            const size_t end=std::min(count,first+(queueDetail_?1:kQueueRows));
            std::unordered_set<std::string> keepHistory;
            for(size_t i=first;i<end;++i) {
                const auto path=i<historyIconUrls_.size() && !historyIconUrls_[i].empty()?
                    imageCache_->pathFor(historyIconUrls_[i],"app"):
                    imageCache_->historyIconPath(queueHistory_->entries()[i].iconCacheKey);
                if(!path.empty())keepHistory.insert(path);
            }
            imageCache_->cancelQueuedExcept(keepHistory);
            for(size_t i=first;i<end;++i)if(prepareHistoryIcon(i))break;
            return;
        }
        std::unordered_set<std::string> keep;
        std::vector<const std::string*> icons;
        if(queueDetail_) {
            if(const auto* job=queueSession_->find(queueSelectedId_))icons.push_back(&job->iconUrl);
        } else {
            syncQueueDisplay();
            const int first=std::max(0,queueScroll_);
            for(int n=first;n<(int)queueDisplayIds_.size() && n<first+kQueueRows;++n)
                if(const auto* job=queueSession_->find(queueDisplayIds_[n]))icons.push_back(&job->iconUrl);
        }
        for(const auto* url:icons)if(!url->empty())keep.insert(imageCache_->pathFor(*url,"app"));
        imageCache_->cancelQueuedExcept(keep);
        for(const auto* url:icons)if(prepareImageTexture(*url,"app"))break;
        return;
    }
    // Finish old GPU work first. During L/R debounce only the visible grid
    // can ask the disk worker for cached covers; a miss must not start HTTP.
    if(!deferredFreeTextures_.empty() || (catalogSwitchCooldownFrames_>0&&!cachedCatalogCoversOnly))return;

    std::unordered_set<std::string> keep;
    auto pathOnly=[&](const std::string& url, const char* ns)->std::string{
        if(url.empty())return {};
        return imageCache_->pathFor(url, ns);
    };
    auto markKeep=[&](const std::string& url, const char* ns){
        const std::string path=pathOnly(url, ns);
        if(!path.empty())keep.insert(path);
    };

    // Community is a full-screen surface. Keep the existing app LRU, but
    // admit only its icon; don't start screenshots behind the overlay.
    if(communityVisible_){
        markKeep(communityIcon_,"app");
        imageCache_->cancelQueuedExcept(keep);
        if(!communityIcon_.empty())prepareImageTexture(communityIcon_,"app");
        return;
    }
    // At most one new GPU texture decode per frame (avoids hitch + free/load storms).
    constexpr int kLoadsPerFrame = 1;
    // UI-first scheduling: do not enqueue missing network images while animated scroll is still moving.
    // Do not decode even cached entries while navigation or a panel transition is active.
    const float targetCatalogScroll=catalogScrollTarget();
    const bool catalogScrollMoving=std::fabs(targetCatalogScroll-visualCatalogScroll_)>0.08f;
    const float targetDetailScroll=static_cast<float>(state_.detailScroll);
    const bool detailScrollMoving=std::fabs(targetDetailScroll-visualDetailScroll_)>4.0f;
    const uint64_t imageNowUs=sceKernelGetProcessTimeWide();
    const bool navigationBusy=verticalNavHeld_||imageWorkResumeAfterUs_>imageNowUs||catalogScrollMoving||detailScrollMoving||isTransitioning();
    auto syncImageNetwork=[&](const std::unordered_set<std::string>& keepSet){
        if(navigationBusy){
            // Cancel once on entry. Repeating this every frame would create log/mutex churn.
            if(!imageNavigationCancelIssued_){
                static const std::unordered_set<std::string> emptyKeep;
                imageCache_->cancelQueuedExcept(emptyKeep);
                imageNavigationCancelIssued_=true;
            }
        }else{
            imageNavigationCancelIssued_=false;
            imageCache_->cancelQueuedExcept(keepSet);
        }
    };

    if(installedDataVisible_){
        // Reuse the normal ImageCache/GPU budget for the three visible rows.
        // Do not queue hundreds of icons or decode textures while deleting.
        std::vector<std::string> icons;
        if ((installedDataWorker_>=0 && installedDataAction_>=0) || installedDataResultVisible_) {
            // Never read the worker-owned snapshot while it may be replaced.
            // Retain only the identity captured on the UI thread before deletion.
            if (!installedDataOperationIcon_.empty()) markKeep(installedDataOperationIcon_,"app");
        } else if (installedDataWorker_>=0 && installedDataAction_!=-3) {
            return; // non-destructive scan also owns its snapshot until publication
        } else if(!installedDataDetail_&&!installedDataConfirm_&&!installedDataResultVisible_){
            const int first=std::max(0,installedDataScroll_);
            const int last=std::min((int)installedDataVisibleRows_.size(),first+3);
            for(int i=first;i<last;++i){
                const auto& app=installedDataSnapshot_.apps[installedDataVisibleRows_[i]];
                if(!app.icon.empty()){
                    markKeep(app.icon,"app");
                    icons.push_back(app.icon);
                }
            }
        }else{
            for(const auto& app:installedDataSnapshot_.apps)
                if(app.titleId==installedDataTargetId_&&!app.icon.empty()){
                    markKeep(app.icon,"app");
                    icons.push_back(app.icon);
                    break;
                }
        }
        releaseTexturesNotIn(keep);
        syncImageNetwork(keep);
        if(!navigationBusy&&!(installedDataWorker_>=0&&installedDataAction_>=0)){
            int loads=0;
            for(const auto& url:icons){
                if(loads>=kLoadsPerFrame)break;
                const std::string path=imageCache_->pathFor(url,"app");
                if(path.empty())continue;
                const bool alreadyResident=textures_.find(path)!=textures_.end();
                const bool attempted=prepareImageTexture(url,"app");
                if(attempted)++loads;
                // Check the exact image key, not texture-map size: the LRU
                // can evict one icon while adding another in the same frame.
                if(!alreadyResident&&textures_.find(path)!=textures_.end()){
                    // Bound dialog bookkeeping to resident icons; the global
                    // app LRU may already have evicted earlier dialog images.
                    for(auto it=installedDataIntroducedIconTextures_.begin();
                        it!=installedDataIntroducedIconTextures_.end();){
                        if(textures_.find(*it)==textures_.end())
                            it=installedDataIntroducedIconTextures_.erase(it);
                        else ++it;
                    }
                    installedDataIntroducedIconTextures_.insert(path);
                }
            }
        }
        return;
    }

    if(storageVisible_) {
        // Read snapshot only after worker publication; do not load icons
        // for offscreen ZIPs or create a second namespace/cache.
        if(storageWorker_>=0) return;
        int offset=0;
        std::vector<const std::string*> icons;
        for(const auto& row:storageRows_) {
            const int rh=StorageLayout::rowHeight(row.kind,row.savedZip);
            if(offset>=storageScrollY_+StorageLayout::viewportHeight) break;
            if(row.savedZip && row.itemIndex>=0 &&
               row.itemIndex<(int)storageSnapshot_.items.size() &&
               StorageLayout::fullyVisible(offset,rh,storageScrollY_)) {
                const auto& url=storageSnapshot_.items[row.itemIndex].icon;
                if(!url.empty()) {
                    markKeep(url,"app");
                    icons.push_back(&url);
                }
            }
            offset+=rh;
        }
        syncImageNetwork(keep);
        if(!navigationBusy) {
            int loads=0;
            for(const auto* url:icons) {
                if(loads>=kLoadsPerFrame) break;
                const auto path=pathOnly(*url,"app");
                if(path.empty()) continue;
                if(prepareImageTexture(*url,"app"))++loads;
            }
        }
        return;
    }

    if(state_.mode==UiMode::FULL_CATALOG){
        const int first=std::max(0, state_.catalogScrollRow*3);
        const int last=std::min((int)catalogView().size(), first+9);
        for(int i=first;i<last;++i){
            const CatalogItem& it=catalogView()[i];
            markKeep(!it.icon.empty()?it.icon:it.cover, "app");
        }
        // Drop GPU textures that scrolled away, then drop their download jobs too.
        releaseTexturesNotIn(keep);
        syncImageNetwork(keep);

        int loads=0;
        for(int i=first;i<last&&loads<kLoadsPerFrame;++i){
            const CatalogItem& it=catalogView()[i];
            const std::string& url=!it.icon.empty()?it.icon:it.cover;
            if(url.empty())continue;
            // Navigation gets absolute priority: no network request and no new GPU decode
            // while UP/DOWN is held, during animated motion, or during the post-release grace.
            if(navigationBusy)continue;
            if(prepareImageTexture(url, "app", false, cachedCatalogCoversOnly))++loads;
        }
        return;
    }

    if(state_.mode==UiMode::OPENING_DETAIL||state_.mode==UiMode::SPLIT_DETAIL||state_.mode==UiMode::CLOSING_DETAIL){
        const int first=std::max(0,static_cast<int>(std::floor(visualCatalogScroll_)));
        const int last=std::min(static_cast<int>(catalogView().size()),first+visibleRowsSplit()+2);
        for(int i=first;i<last;++i){const auto& it=catalogView()[i];markKeep(!it.icon.empty()?it.icon:it.cover,"app");}
        const int sel=selectedIndex();
        std::vector<std::string> visibleScreenshots;
        if(sel>=0){
            const auto& it=catalogView()[sel];
            markKeep(!it.icon.empty()?it.icon:it.cover,"app");
            const int count=std::min(5,static_cast<int>(it.screenshots.size()));
            const int top=HEADER_H+TABS_H+DETAIL_HEADER_H+10,bottom=SCREEN_H-FOOTER_H-10;
            if(count>0 && state_.mode==UiMode::SPLIT_DETAIL &&
               (gallery_.modalActive()||galleryPreview(it,static_cast<int>(visualDetailScroll_)).intersects(top,bottom))){
                for(int k:gallery_.resident(count,queueProtected_,imageNowUs)){
                    if(k<0)continue;
                    const auto& url=it.screenshots[k];
                    markKeep(url,"shot");visibleScreenshots.push_back(url);
                }
            }
        }
        releaseTexturesNotIn(keep);
        syncImageNetwork(keep);

        int loads=0;
        auto prepareOne=[&](const std::string& url, const char* ns, bool highPriority=false){
            if(loads>=kLoadsPerFrame||url.empty())return;
            if(navigationBusy)return;
            if(prepareImageTexture(url, ns, highPriority))++loads;
        };
        // Gallery residency puts the screen being viewed first. Promote it
        // even if it was queued before the user moved the gallery selection.
        if(!visibleScreenshots.empty())prepareOne(visibleScreenshots.front(),"shot",true);
        if(sel>=0){
            const auto& it=catalogView()[sel];
            prepareOne(!it.icon.empty()?it.icon:it.cover,"app",visibleScreenshots.empty());
        }
        // Keep and load from the same list; do not prefetch the rest of the gallery.
        for(size_t n=1;n<visibleScreenshots.size();++n)
            prepareOne(visibleScreenshots[n],"shot");
        for(int i=first;i<last;++i){
            if(i==sel)continue;
            const CatalogItem& it=catalogView()[i];
            prepareOne(!it.icon.empty()?it.icon:it.cover, "app");
        }
        return;
    }

    releaseScreenshotTextures();
}

void FullCatalogScreen::drawImageLoadingPlaceholder(const std::string& url, const std::string& ns, int x, int y, int w, int h) {
    vita2d_draw_rectangle(x, y, w, h, SURFACE2);
    if (w < 8 || h < 6 || !imageCache_ || url.empty()) return;

    const std::string path = imageCache_->pathFor(url, ns);
    const auto prog = imageCache_->progress();
    float pct = 0.f;
    bool determinate = false;
    if (prog.active && !prog.localPath.empty() && prog.localPath == path && prog.total > 0) {
        pct = std::min(1.f, static_cast<float>(prog.downloaded) / static_cast<float>(prog.total));
        determinate = true;
    } else if (imageCache_->isPending(path)) {
        pct = focusPulse();
    } else {
        return; // not loading — nothing to show
    }

    const int pad = 3;
    const int barH = std::max(3, std::min(6, h / 8));
    const int barX = x + pad;
    const int barY = y + h - pad - barH;
    const int barW = std::max(1, w - pad * 2);
    vita2d_draw_rectangle(barX, barY, barW, barH, BORDER);
    if (determinate) {
        vita2d_draw_rectangle(barX, barY, std::max(1, (int)(barW * pct)), barH, ACCENT);
    } else {
        const int slideW = std::max(8, barW / 3);
        const int slide = (int)((barW - slideW) * pct);
        vita2d_draw_rectangle(barX + slide, barY, slideW, barH, ACCENT);
    }
}

bool FullCatalogScreen::drawImage(const std::string& url, const std::string& ns, int x, int y, int w, int h) {
    if (!imageCache_ || url.empty()) {
        vita2d_draw_rectangle(x, y, w, h, SURFACE2);
        return false;
    }
    if (ns == "shot") {
        const int clipTop = HEADER_H + TABS_H + DETAIL_HEADER_H;
        const int clipBottom = SCREEN_H - FOOTER_H;
        if (y + h <= clipTop || y >= clipBottom) return false;
    }

    if(mediaTexturesSuspended_){
        vita2d_draw_rectangle(x,y,w,h,SURFACE2);
        return false;
    }

    // Resolve path without enqueueing. Downloads are only started from prepareVisibleTextures.
    const std::string path = imageCache_->pathFor(url, ns);
    if (path.empty()) {
        vita2d_draw_rectangle(x, y, w, h, SURFACE2);
        return false;
    }

    // Fast path: once a GPU texture exists, draw it without locking ImageCache
    // every frame. Cache state is only consulted while a texture is still missing.
    auto it = textures_.find(path);
    if (it == textures_.end() || !it->second) {
        if (imageCache_->isFailed(path)) {
            vita2d_draw_rectangle(x, y, w, h, SURFACE2);
            return false;
        }
        if (!imageCache_->isReady(path)) {
            drawImageLoadingPlaceholder(url, ns, x, y, w, h);
            return false;
        }
        // The file is ready on disk; prepareVisibleTextures will decode at most
        // one new GPU texture per frame. Keep the placeholder until then.
        drawImageLoadingPlaceholder(url, ns, x, y, w, h);
        return false;
    }
    vita2d_draw_rectangle(x, y, w, h, SURFACE2);
    touchTexture(path);
    vita2d_texture* t = it->second;
    float tw = (float)vita2d_texture_get_width(t), th = (float)vita2d_texture_get_height(t);
    if (tw <= 0 || th <= 0) return false;
    float sc = std::min((float)w / tw, (float)h / th), dw = tw * sc, dh = th * sc;
    vita2d_draw_texture_scale(t, x + (w - dw) / 2.0f, y + (h - dh) / 2.0f, sc, sc);
    return true;
}

float FullCatalogScreen::focusPulse() const {
    // 0..1 soft pulse for focused UI chrome (~1.2s period)
    const double t = static_cast<double>(sceKernelGetProcessTimeWide()) / 1000000.0;
    return 0.55f + 0.45f * static_cast<float>(std::sin(t * 5.2));
}


float FullCatalogScreen::easeInOut(float t) const {
    if (t <= 0.f) return 0.f;
    if (t >= 1.f) return 1.f;
    // Smoothstep-ish cubic
    return t * t * (3.f - 2.f * t);
}

bool FullCatalogScreen::guardCatalogAction() {
    if (!catalogActionBlocked_ || !catalogActionBlocked_()) return true;
    showToast(::psvitaalive::L("CATALOG_ACTION_WAIT"), 5600);
    catalogPriorityToastUntilMs_ = toastExpiresMs_;
    return false;
}

void FullCatalogScreen::showCatalogSyncToast(const std::string& message) {
    if (sceKernelGetProcessTimeWide()/1000ULL < catalogPriorityToastUntilMs_) return;
    showToast(message, 2400);
}

bool FullCatalogScreen::catalogWorkExcluded() const {
    return updateCenterVisible_ || updateBatchNext_<updateBatch_.size() || queueProtected_ || queueReport_ || installProgressActive_ || essentialInstallRunning_ ||
        installAllPhase_ != InstallAllPhase::Hidden || pluginChoiceModal_ ||
        pspSetupModal_ || savedZipActionVisible_ || selfUpdateBusy_.load();
}

void FullCatalogScreen::showToast(const std::string& message, uint64_t durationMs) {
    // Floor short toasts so important hints remain readable on real hardware.
    if (durationMs < 2400ULL) durationMs = 2400ULL;
    toastMessage_ = message;
    toastShownMs_ = sceKernelGetProcessTimeWide() / 1000ULL;
    toastExpiresMs_ = toastShownMs_ + durationMs;
}

void FullCatalogScreen::updateAnimations() {
    // Theme palette cross-fade (BG / surfaces / accent)
    tickThemeBlend();
    if(state_.mode==UiMode::SPLIT_DETAIL && selectedIndex()>=0 && !catalogLoading_ && !installProgressActive_ && !queueVisible_ && !updateCenterVisible_ && !storageVisible_ && !installedDataVisible_){
        const auto& item=catalogView()[selectedIndex()];
        if(galleryItemId_!=item.id){gallery_.reset();galleryItemId_=item.id;}
        gallery_.normalize(std::min(5,static_cast<int>(item.screenshots.size())));
        gallery_.tick(sceKernelGetProcessTimeWide());
    }else {gallery_.reset();galleryItemId_.clear();}

    // Catalog list scroll (row units)
    const float targetCat = catalogScrollTarget();
    visualCatalogScroll_ += (targetCat - visualCatalogScroll_) * 0.18f;
    if (std::fabs(targetCat - visualCatalogScroll_) < 0.008f)
        visualCatalogScroll_ = targetCat;

    // Detail body scroll (pixel-ish line units) — same smoothing as catalog
    const float targetDet = static_cast<float>(state_.detailScroll);
    visualDetailScroll_ += (targetDet - visualDetailScroll_) * 0.18f;
    if (std::fabs(targetDet - visualDetailScroll_) < 0.02f)
        visualDetailScroll_ = targetDet;

    // News modal scroll (line units)
    if (newsVisible_) {
        const float targetNews = static_cast<float>(newsScrollLine_);
        visualNewsScroll_ += (targetNews - visualNewsScroll_) * 0.22f;
        if (std::fabs(targetNews - visualNewsScroll_) < 0.02f)
            visualNewsScroll_ = targetNews;
    } else {
        visualNewsScroll_ = static_cast<float>(newsScrollLine_);
    }

    // Theme picker grid scroll (row units) — same smoothing as catalog cards
    if (themeSetupVisible_) {
        const float targetTheme = static_cast<float>(themeSetupScrollRow_);
        visualThemeSetupScroll_ += (targetTheme - visualThemeSetupScroll_) * 0.18f;
        if (std::fabs(targetTheme - visualThemeSetupScroll_) < 0.008f)
            visualThemeSetupScroll_ = targetTheme;
    }

    // Keep visual focus in sync with logical focus (no laggy card handoff).
    visualFocusIndex_ = static_cast<float>(state_.focusIndex);

    // When selection jumps to another app in detail mode, fade content briefly
    if (state_.mode == UiMode::SPLIT_DETAIL || state_.mode == UiMode::OPENING_DETAIL) {
        if (detailCrossfadeFrom_ != state_.focusIndex) {
            if (detailCrossfadeFrom_ >= 0)
                detailCrossfade_ = 0.25f;
            detailCrossfadeFrom_ = state_.focusIndex;
        }
        detailCrossfade_ += (1.f - detailCrossfade_) * 0.14f;
        if (detailCrossfade_ > 0.995f) detailCrossfade_ = 1.f;
    } else {
        detailCrossfade_ = 1.f;
        detailCrossfadeFrom_ = state_.focusIndex;
    }

    // Tab underline slides toward active catalog
    const float tabW = static_cast<float>(SCREEN_W) / static_cast<float>(CatalogType::Count);
    const float targetTabX = tabW * static_cast<float>(static_cast<int>(state_.catalog));
    if (tabIndicatorReady_ < 0.5f) {
        tabIndicatorX_ = targetTabX;
        tabIndicatorReady_ = 1.f;
    } else {
        tabIndicatorX_ += (targetTabX - tabIndicatorX_) * 0.18f;
    }

    // Soft fade-in after catalog data arrives
    if (catalogLoading_) {
        contentFade_ = 0.35f;
    } else {
        contentFade_ += (1.f - contentFade_) * 0.12f;
        if (contentFade_ > 0.995f) contentFade_ = 1.f;
    }


    // Catalog splash fade-out when loading finished
    if (catalogLoading_) {
        if (catalogSplashAlpha_ < 1.f) {
            catalogSplashAlpha_ += (1.f - catalogSplashAlpha_) * 0.25f;
            if (catalogSplashAlpha_ > 0.995f) catalogSplashAlpha_ = 1.f;
        }
    } else if (catalogSplashAlpha_ > 0.f) {
        catalogSplashAlpha_ *= 0.88f;
        catalogSplashAlpha_ -= 0.02f;
        if (catalogSplashAlpha_ < 0.02f) catalogSplashAlpha_ = 0.f;
    }

    // Settings open fade/slide
    if (state_.mode == UiMode::SETTINGS) {
        settingsEnter_ += (1.f - settingsEnter_) * 0.18f;
        if (settingsEnter_ > 0.995f) settingsEnter_ = 1.f;
        // target focus Y roughly matches row layout (updated in draw too)
        const float targetY = static_cast<float>(settingsFocus_);
        settingsFocusY_ += (targetY - settingsFocusY_) * 0.25f;
    } else {
        settingsEnter_ = 0.f;
    }
}

void FullCatalogScreen::drawToast() const {
    if (toastMessage_.empty() || toastExpiresMs_ == 0) return;
    const uint64_t now = sceKernelGetProcessTimeWide() / 1000ULL;
    if (now >= toastExpiresMs_) return;
    const uint64_t age = now - toastShownMs_;
    float a = 1.f;
    if (age < 120) a = static_cast<float>(age) / 120.f;
    else if (toastExpiresMs_ - now < 280)
        a = static_cast<float>(toastExpiresMs_ - now) / 280.f;
    const unsigned alpha = static_cast<unsigned>(std::max(0.f, std::min(1.f, a)) * 235.f);

    // Multi-line layout: large type for 960x544 readability; keep inside screen.
    const float sc = 0.98f;
    const int maxBoxW = SCREEN_W - 32;
    const int padX = 18, padY = 14;
    const int lineH = 30;
    const int innerMaxW = maxBoxW - padX * 2;

    std::vector<std::string> lines;
    if (font_) {
        auto pushWrapped = [&](const std::string& paragraph) {
            if (paragraph.empty()) {
                lines.push_back({});
                return;
            }
            std::string cur;
            size_t i = 0;
            while (i < paragraph.size()) {
                // Prefer explicit newlines already split by caller
                size_t sp = paragraph.find(' ', i);
                if (sp == std::string::npos) sp = paragraph.size();
                std::string word = paragraph.substr(i, sp - i);
                std::string trial = cur.empty() ? word : (cur + " " + word);
                const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, trial.c_str());
                if (tw <= innerMaxW || cur.empty()) {
                    cur = trial;
                } else {
                    lines.push_back(cur);
                    cur = word;
                    // Hard-break extremely long tokens
                    while (::psvitaalive::ui::uiTextWidth(&font_, sc, cur.c_str()) > innerMaxW && cur.size() > 4) {
                        // binary-ish trim
                        size_t lo = 1, hi = cur.size();
                        while (lo + 1 < hi) {
                            size_t mid = (lo + hi) / 2;
                            std::string part = cur.substr(0, mid);
                            if (::psvitaalive::ui::uiTextWidth(&font_, sc, part.c_str()) <= innerMaxW) lo = mid;
                            else hi = mid;
                        }
                        lines.push_back(cur.substr(0, lo));
                        cur = cur.substr(lo);
                    }
                }
                i = (sp < paragraph.size()) ? sp + 1 : sp;
            }
            if (!cur.empty()) lines.push_back(cur);
        };
        size_t start = 0;
        while (start <= toastMessage_.size()) {
            size_t nl = toastMessage_.find('\n', start);
            if (nl == std::string::npos) {
                pushWrapped(toastMessage_.substr(start));
                break;
            }
            pushWrapped(toastMessage_.substr(start, nl - start));
            start = nl + 1;
        }
    } else {
        lines.push_back(toastMessage_);
    }
    if (lines.empty()) lines.push_back(toastMessage_);
    // Cap height so toast never covers the whole screen (taller lines → fewer lines)
    constexpr int kMaxLines = 4;
    if ((int)lines.size() > kMaxLines) {
        lines.resize(kMaxLines);
        if (!lines.back().empty()) lines.back() += "…";
    }

    int contentW = 0;
    if (font_) {
        for (const auto& ln : lines) {
            contentW = std::max(contentW, ::psvitaalive::ui::uiTextWidth(&font_, sc, ln.c_str()));
        }
    } else {
        contentW = std::min(innerMaxW, 40 + (int)toastMessage_.size() * 8);
    }
    const int tw = std::min(maxBoxW, std::max(200, contentW + padX * 2));
    const int th = padY * 2 + (int)lines.size() * lineH;
    const int x = (SCREEN_W - tw) / 2;
    const int y = SCREEN_H - FOOTER_H - th - 12;
    skin::surface(skin::ui_atlas::ui_toast,x,y,tw,th,RGBA8(0x18,0x18,0x18,alpha));
    skin::focus(x,y,tw,th,withAlpha(ACCENT,alpha));
    if (font_) {
        int ty = y + padY + 22;
        for (const auto& ln : lines) {
            ::psvitaalive::ui::uiDrawText(&font_, x + padX, ty, RGBA8(255, 255, 255, alpha), sc, ln.c_str());
            ty += lineH;
        }
    }
}

void FullCatalogScreen::drawScrollFades(int x, int y, int width, int height) const {
    // Soft top/bottom vignette so scrolling content does not hard-clip against the panel edge.
    constexpr int steps = 14;
    for (int i = 0; i < steps; ++i) {
        const unsigned a = static_cast<unsigned>((steps - i) * (steps - i) * 180 / (steps * steps));
        const unsigned col = RGBA8(0, 0, 0, a);
        vita2d_draw_rectangle(x, y + i, width, 1, col);
        vita2d_draw_rectangle(x, y + height - 1 - i, width, 1, col);
    }
}

void FullCatalogScreen::drawActivePanelFrame(int x, int y, int width, int height) const {
    // Keep the active panel's outline without covering icons or content.
    skin::focus(x,y,width,height,ACCENT);
}




namespace {
bool readSfoStringKey(const std::string& path, const char* keyName, std::string& out) {
    out.clear();
    SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (fd < 0) return false;
    SceIoStat st{};
    if (sceIoGetstat(path.c_str(), &st) < 0 || st.st_size < 0x14 || st.st_size > 1024 * 1024) {
        sceIoClose(fd);
        return false;
    }
    std::string data(static_cast<size_t>(st.st_size), '\0');
    size_t done = 0;
    while (done < data.size()) {
        const int r = sceIoRead(fd, &data[done], data.size() - done);
        if (r <= 0) { sceIoClose(fd); return false; }
        done += static_cast<size_t>(r);
    }
    sceIoClose(fd);
    const unsigned char* p = reinterpret_cast<const unsigned char*>(data.data());
    if (std::memcmp(p, "\0PSF", 4) != 0) return false;
    auto u16 = [](const unsigned char* q) -> uint16_t {
        return static_cast<uint16_t>(q[0]) | static_cast<uint16_t>(q[1] << 8);
    };
    auto u32 = [](const unsigned char* q) -> uint32_t {
        return static_cast<uint32_t>(q[0]) | (static_cast<uint32_t>(q[1]) << 8) |
               (static_cast<uint32_t>(q[2]) << 16) | (static_cast<uint32_t>(q[3]) << 24);
    };
    const uint32_t keyTable = u32(p + 8);
    const uint32_t dataTable = u32(p + 12);
    const uint32_t count = u32(p + 16);
    if (keyTable >= data.size() || dataTable >= data.size()) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t entry = 0x14 + static_cast<size_t>(i) * 16;
        if (entry + 16 > data.size()) break;
        const uint16_t keyOff = u16(p + entry);
        const uint32_t dataLen = u32(p + entry + 4);
        const uint32_t dataOff = u32(p + entry + 12);
        const size_t keyPos = static_cast<size_t>(keyTable) + keyOff;
        const size_t valPos = static_cast<size_t>(dataTable) + dataOff;
        if (keyPos >= data.size() || valPos >= data.size()) continue;
        const char* key = reinterpret_cast<const char*>(p + keyPos);
        if (std::strcmp(key, keyName) != 0) continue;
        const size_t n = std::min(static_cast<size_t>(dataLen), data.size() - valPos);
        out.assign(reinterpret_cast<const char*>(p + valPos), n);
        while (!out.empty() && (out.back() == '\0' || out.back() == ' ')) out.pop_back();
        return !out.empty();
    }
    return false;
}

void versionParts(const std::string& s, int* parts, int maxParts) {
    for (int i = 0; i < maxParts; ++i) parts[i] = 0;
    int idx = 0;
    int cur = -1;
    for (char ch : s) {
        if (ch >= '0' && ch <= '9') {
            if (cur < 0) cur = 0;
            cur = cur * 10 + (ch - '0');
        } else if (cur >= 0) {
            if (idx < maxParts) parts[idx++] = cur;
            cur = -1;
        }
    }
    if (cur >= 0 && idx < maxParts) parts[idx] = cur;
}

int compareVersionStrings(const std::string& installed, const std::string& catalog) {
    int a[4], b[4];
    versionParts(installed, a, 4);
    versionParts(catalog, b, 4);
    for (int i = 0; i < 4; ++i) {
        if (a[i] < b[i]) return -1;
        if (a[i] > b[i]) return 1;
    }
    return 0;
}
struct InstallProbeEntry {
    LocalInstallInfo info{};
    uint64_t checkedMs = 0;
    bool valid = false;
};

std::unordered_map<std::string, InstallProbeEntry>& installProbeCache() {
    static std::unordered_map<std::string, InstallProbeEntry> cache;
    return cache;
}

bool consumeInstallProbeBudget(uint64_t nowMs) {
    static uint64_t windowMs = 0;
    static unsigned probes = 0;
    constexpr uint64_t kWindowMs = 250;
    constexpr unsigned kMaxProbesPerWindow = 2;
    if (windowMs == 0 || nowMs < windowMs || (nowMs - windowMs) >= kWindowMs) {
        windowMs = nowMs;
        probes = 0;
    }
    if (probes >= kMaxProbesPerWindow) return false;
    ++probes;
    return true;
}

std::string installProbeKey(const std::string& titleId, const std::string& version,
                            uint32_t dataRevision) {
    // Re-probe when the catalog adds dr without changing the VPK version.
    return titleId + "\n" + version + "\n" + std::to_string(dataRevision);
}

// Shared read-only filesystem probe. No UI, cache, or queue state is accessed here.
LocalInstallInfo readHomebrewInstallStatus(const std::string& tid,
        const std::string& originalTitleId, const std::string& version, uint32_t dataRevision) {
    LocalInstallInfo info;
    info.state = LocalInstallState::NotInstalled;

    const std::string candidates[] = {
        std::string("ux0:app/") + tid,
        (tid == originalTitleId) ? std::string() : (std::string("ux0:app/") + originalTitleId),
    };

    std::string paramPath;
    bool foundAppDir = false;
    bool hasParam = false;

    for (const std::string&dir : candidates) {
        if (dir.empty()) continue;
        SceIoStat dirStat{};
        if (sceIoGetstat(dir.c_str(), &dirStat) < 0) continue;
        foundAppDir = true;
        paramPath = dir + "/sce_sys/param.sfo";
        SceIoStat paramStat{};
        hasParam = sceIoGetstat(paramPath.c_str(), &paramStat) >= 0;
        break;
    }

    if (!foundAppDir) {
        info.state = LocalInstallState::NotInstalled;
    } else {
        std::string ver;
        if (hasParam) {
            if (!readSfoStringKey(paramPath, "APP_VER", ver))
                readSfoStringKey(paramPath, "VERSION", ver);
            info.installedVersion = ver;
        }

        ::psvitaalive::update::UpdateDetectionMeta meta{}; // no catalog signatures yet → fallback policy
        ::psvitaalive::update::ReceiptEvidence receiptEv{};
        ::psvitaalive::update::InstallReceipt diskReceipt{};
        if (::psvitaalive::update::InstalledReleaseTracker::readReceipt(tid, diskReceipt)) {
            receiptEv.present = true;
            receiptEv.catalogVersion = diskReceipt.catalogVersion;
            receiptEv.versionDate = diskReceipt.versionDate;
            receiptEv.releaseRevision = diskReceipt.releaseRevision;
            // Phase 1: version receipts without digest are accepted only to confirm
            // "we installed this catalog version". Older receipts without digest do
            // not alone force UpdateAvailable (decideInstallState + empty digest).
            if (diskReceipt.verifyDigest.empty()) {
                receiptEv.fingerprintMatchesInstalled =
                    (!diskReceipt.catalogVersion.empty() &&
                     !version.empty() &&
                     compareVersionStrings(diskReceipt.catalogVersion, version) == 0);
            } else {
                // Digest present but live re-hash not yet wired → treat as unverified.
                receiptEv.fingerprintMatchesInstalled = false;
            }
        }
        ::psvitaalive::update::FingerprintEvidence fpEv{};
        ::psvitaalive::update::SfoEvidence sfoEv{};
        sfoEv.hasAppVer = !ver.empty();
        sfoEv.appVer = ver;

        const auto decided = ::psvitaalive::update::decideInstallState(
            true, version, meta, receiptEv, fpEv, sfoEv);

        switch (decided.state) {
        case ::psvitaalive::update::InstallDetectState::NotInstalled:
            info.state = LocalInstallState::NotInstalled; break;
        case ::psvitaalive::update::InstallDetectState::Installed:
            info.state = LocalInstallState::Installed; break;
        case ::psvitaalive::update::InstallDetectState::UpdateAvailable:
            info.state = LocalInstallState::UpdateAvailable; break;
        case ::psvitaalive::update::InstallDetectState::InstalledUnknown:
            info.state = LocalInstallState::InstalledUnknown; break;
        default:
            info.state = LocalInstallState::InstalledUnknown; break;
        }
        if (!decided.installedVersion.empty())
            info.installedVersion = decided.installedVersion;
        if (dataRevision > 0) {
            // Old installs without dr count as revision 0 until Install All
            // succeeds. Migrate the previous .txt receipt if it exists.
            info.dataRevision = ::psvitaalive::update::InstalledReleaseTracker::
                readDataRevision(tid, diskReceipt);
            // The catalog validator requires a Game/Data link for nonzero dr.
            info.dataUpdateAvailable = ::psvitaalive::update::hasIndependentDataUpdate(
                info.state == LocalInstallState::Installed, dataRevision, true, info.dataRevision,
                diskReceipt.pendingDataRevision);
        }
    }

    return info;
}

// Single-flight mailbox: the UI owns the request until Pending is published;
// the worker owns it until Ready is published. No shared map or blocking UI lock.
enum class InstallProbeSlot : unsigned { Empty, Pending, Ready };
struct AsyncInstallProbe {
    std::atomic<InstallProbeSlot> slot{InstallProbeSlot::Empty};
    std::atomic<bool> stop{false};
    SceUID thread = -1;
    SceUID wake = -1;
    // Epoch is UI-owned. The worker never reads it; it only reads request data.
    uint64_t epoch = 0;
    uint64_t requestEpoch = 0;
    std::string tid, originalTitleId, version, key;
    uint32_t dataRevision = 0;
    bool globalScan=false, scanDirectory=false, directoryOk=false;
    std::unordered_set<std::string> directoryIds;
    LocalInstallInfo result;
    uint64_t checkedMs = 0;
};
AsyncInstallProbe gAsyncInstallProbe;

// Vita kernel errors are most useful in hexadecimal (SDK error constants).
void logInstallProbeError(const char* operation, int rc) {
    char message[128]{};
    sceClibSnprintf(message, sizeof(message),
        "[InstallStatusWorker] %s failed rc=0x%08X; passive cache only",
        operation, static_cast<unsigned>(rc));
    diagnostics::log(message);
}

int asyncInstallProbeWorker(SceSize, void*) {
    auto& p = gAsyncInstallProbe;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    bool firstProbe = true;
#endif
    while (!p.stop.load(std::memory_order_acquire)) {
        const int waitRc = sceKernelWaitSema(p.wake, 1, nullptr);
        if (waitRc < 0) {
            logInstallProbeError("sceKernelWaitSema", waitRc);
            break;
        }
        if (p.stop.load(std::memory_order_acquire)) break;
        if (p.slot.load(std::memory_order_acquire) != InstallProbeSlot::Pending) continue;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        const uint64_t begin = sceKernelGetProcessTimeWide();
#endif
        if(p.scanDirectory) {
            p.directoryIds.clear();p.directoryOk=false;
            const SceUID fd=sceIoDopen("ux0:app");
            if(fd>=0) {
                SceIoDirent e{};int rc=0;
                while((rc=sceIoDread(fd,&e))>0) {
                    const auto id=InstalledGameIndex::normalize(e.d_name);
                    if(!id.empty())p.directoryIds.insert(id);
                    e=SceIoDirent{};
                }
                sceIoDclose(fd);p.directoryOk=rc==0;
            }
        } else p.result = readHomebrewInstallStatus(p.tid, p.originalTitleId, p.version, p.dataRevision);
        p.checkedMs = sceKernelGetProcessTimeWide() / 1000ULL;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
        const uint64_t elapsedMs = p.checkedMs - begin / 1000ULL;
        // Separate worker telemetry from QueueUiPerf (which measures UI stalls).
        if (!p.scanDirectory && (firstProbe || elapsedMs >= 100))
            diagnostics::log("[InstallStatusWorker] probe_ms=" + std::to_string(elapsedMs) +
                             " title_id=" + p.tid + (firstProbe ? " first=1" : ""));
        firstProbe = false;
#endif
        p.slot.store(InstallProbeSlot::Ready, std::memory_order_release);
    }
    return 0;
}

void startAsyncInstallProbe() {
    auto& p = gAsyncInstallProbe;
    if (p.thread >= 0) return;
    p.stop.store(false, std::memory_order_relaxed);
    p.slot.store(InstallProbeSlot::Empty, std::memory_order_relaxed);
    p.wake = sceKernelCreateSema("PSVAInstallProbeWake", 0, 0, 1, nullptr);
    if (p.wake < 0) {
        logInstallProbeError("sceKernelCreateSema", p.wake);
        return;
    }
    // Match the already hardware-tested UX0 snapshot worker priority.
    // 0x10000120 failed on hardware; the previous combined error hid the cause.
    p.thread = sceKernelCreateThread("PSVAInstallProbe", asyncInstallProbeWorker,
        0x10000110, 32 * 1024, 0, 0, nullptr);
    if (p.thread < 0) {
        logInstallProbeError("sceKernelCreateThread", p.thread);
        sceKernelDeleteSema(p.wake);
        p.wake = -1;
        return;
    }
    const int startRc = sceKernelStartThread(p.thread, 0, nullptr);
    if (startRc < 0) {
        logInstallProbeError("sceKernelStartThread", startRc);
        sceKernelDeleteThread(p.thread);
        sceKernelDeleteSema(p.wake);
        p.thread = p.wake = -1;
        return;
    }
    diagnostics::log("[InstallStatusWorker] started single-flight stack=32768 priority=0x10000110");
}

void stopAsyncInstallProbe() {
    auto& p = gAsyncInstallProbe;
    if (p.thread >= 0) {
        p.stop.store(true, std::memory_order_release);
        sceKernelSignalSema(p.wake, 1);
        sceKernelWaitThreadEnd(p.thread, nullptr, nullptr);
        sceKernelDeleteThread(p.thread);
        sceKernelDeleteSema(p.wake);
        p.thread = p.wake = -1;
    }
    p.slot.store(InstallProbeSlot::Empty, std::memory_order_relaxed);
    ++p.epoch;
}

void invalidateAsyncInstallProbe() { ++gAsyncInstallProbe.epoch; }

bool queueInstallProbePhaseSafe(const ::psvitaalive::InstallStatus& status, bool pausing) {
    using I = ::psvitaalive::InstallStatus::State;
    return !pausing && !status.zipRecoveryAvailable &&
        (status.state == I::Idle || status.state == I::Paused ||
         (status.state == I::Downloading && status.stage == "Downloading"));
}

} // namespace (install-status helpers)

LocalInstallInfo FullCatalogScreen::queryLocalInstall(const CatalogItem& item) {
    LocalInstallInfo unknown;
    unknown.state = LocalInstallState::Unknown;
    if (item.titleId.empty()) return unknown;

    std::string tid = item.titleId;
    for (char& c : tid) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }

    const std::string key = installProbeKey(tid, item.version, item.dataRevision);
    const uint64_t nowMs = sceKernelGetProcessTimeWide() / 1000ULL;
    // Never probe the Vita filesystem while catalogs are loading or immediately after.
    if (catalogLoading_ || nowMs < installStatusWarmupUntilMs_) {
        return unknown;
    }
    // Homebrew status is read from the shared worker snapshot, not SFO/receipts
    // on the draw thread. Negative entries need no per-item allocation or stat.
    if(state_.catalog==CatalogType::Homebrew) {
        if(updateScanDirReady_ && !updateInstalledIds_.count(tid)) {
            LocalInstallInfo absent;
            absent.state=LocalInstallState::NotInstalled;
            return absent;
        }
        const auto cached=installProbeCache().find(key);
        if(cached!=installProbeCache().end() && cached->second.valid)
            return cached->second.info;
        if(gAsyncInstallProbe.thread>=0 || queueProtected_)return unknown;
        // Rare worker-init failure: preserve functionality via the old
        // budgeted synchronous fallback, never during a protected queue.
    }
    if(queuePassiveRead_ && queueProtected_) {
        const auto cached=installStatusCache_.find(item.titleId);
        return cached==installStatusCache_.end()?unknown:cached->second;
    }
    InstalledGameIndex& index = installedGameIndex();
    if (state_.catalog != CatalogType::Homebrew) {
        // Games: presence-only detection. Never evaluate installed SFO versions.
        LocalInstallInfo game;
        const char* mount = index.locationFor(state_.catalog, tid, item.alternateTitleIds);
        game.state = mount ? LocalInstallState::Installed : LocalInstallState::NotInstalled;
        if (state_.catalog == CatalogType::PspGames ||
            state_.catalog == CatalogType::Ps1Games)
            game.installedMount = mount;
        installStatusCache_[item.titleId]=game;
        return game;
    }
    // Fast negative for Homebrew status filters: only actually installed
    // Homebrew need SFO + conservative release decision checks.
    if (isInstallStateFilter() && !queueProtected_) {
        index.refresh();
        if (index.appScanOk && index.liveAreaIds.count(tid) == 0) {
            LocalInstallInfo absent;
            absent.state = LocalInstallState::NotInstalled;
            return absent;
        }
    }
    auto& cache = installProbeCache();
    auto cached = cache.find(key);


    if (!consumeInstallProbeBudget(nowMs)) {
        if (cached != cache.end() && cached->second.valid) return cached->second.info;
        return unknown;
    }
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    static uint64_t lastLog=0;
    QueueUiSpan perf("install_probe",lastLog);
#endif

    if(!gAsyncInstallProbe.globalScan || gAsyncInstallProbe.slot.load(std::memory_order_acquire)==InstallProbeSlot::Empty)
        invalidateAsyncInstallProbe();
    LocalInstallInfo info = readHomebrewInstallStatus(tid, item.titleId, item.version, item.dataRevision);

    InstallProbeEntry& entry = cache[key];
    entry.info = info;
    entry.checkedMs = nowMs;
    entry.valid = true;

    installStatusCache_[item.titleId] = info;
    if (tid != item.titleId) installStatusCache_[tid] = info;
    return info;
}

// Populate the same version-aware cache consumed by passive drawing, but
// asynchronously for currently visible Homebrew. No catalog scan; no new
// passive requests during extraction/promotion/verification.
void FullCatalogScreen::refreshVisibleQueueInstallStatus() {
    auto& p = gAsyncInstallProbe;
    const bool safe = queueProtected_ && queueInstallProbePhaseSafe(queueStatus_, queuePauseTransition_);
    // Harvest even if navigation changed or the queue ended. Only publish a
    // current-generation result obtained in a still-safe queue phase.
    if (p.slot.load(std::memory_order_acquire) == InstallProbeSlot::Ready && !p.globalScan) {
        if (safe && !catalogLoading_ && state_.catalog == CatalogType::Homebrew &&
            p.requestEpoch == p.epoch && p.result.state != LocalInstallState::Unknown) {
            auto& entry = installProbeCache()[p.key];
            entry.info = p.result;
            entry.checkedMs = p.checkedMs;
            entry.valid = true;
            installStatusCache_[p.originalTitleId] = p.result;
            if (p.tid != p.originalTitleId) installStatusCache_[p.tid] = p.result;
        }
        p.slot.store(InstallProbeSlot::Empty, std::memory_order_release);
    }
    if(p.thread < 0 || p.slot.load(std::memory_order_acquire) != InstallProbeSlot::Empty ||
       !queueProtected_ || queueVisible_ || gProtectionActive || catalogLoading_ ||
       installProgressActive_ || storageVisible_ || installedDataVisible_ ||
       keyboard_.active() || state_.mode==UiMode::SETTINGS ||
       state_.catalog!=CatalogType::Homebrew || queuePauseTransition_ ||
       queueStorageContended() || queueStatus_.zipRecoveryAvailable ||
       catalogSwitchCooldownFrames_!=0 || isTransitioning() || verticalNavHeld_)
        return;
    if(!safe || std::fabs(catalogScrollTarget()-visualCatalogScroll_)>0.08f)
        return;
    const uint64_t now=sceKernelGetProcessTimeWide(), nowMs=now/1000ULL;
    if(now<queueInstallProbeAfterUs_ || nowMs<installStatusWarmupUntilMs_)return;
    const auto& view=catalogView();
    if(view.empty())return;
    const int selected=state_.mode==UiMode::FULL_CATALOG?state_.focusIndex:selectedIndex();
    const bool full=state_.mode==UiMode::FULL_CATALOG;
    const int first=std::max(0,state_.catalogScrollRow*(full?3:1));
    const int end=std::min(static_cast<int>(view.size()),first+(full?12:visibleRowsSplit()+1));
    const auto& cache=installProbeCache();
    const auto rank=[&](int i) {
        if(i<0 || i>=static_cast<int>(view.size()) || view[i].titleId.empty() || queuedJobFor(view[i]))return 0;
        const auto& item=view[i];
        std::string tid=item.titleId;
        for(char& ch:tid)if(ch>='a' && ch<='z')ch=static_cast<char>(ch-'a'+'A');
        if(updateScanDirReady_ && !updateInstalledIds_.count(tid))return 0;
        const auto it=cache.find(installProbeKey(tid,item.version,item.dataRevision));
        return it==cache.end() || !it->second.valid?2:0;
    };
    int candidate=-1;
    // A missing selected detail takes precedence over every background card.
    if(rank(selected)==2)candidate=selected;
    if(candidate<0)for(int i=first;i<end;++i)if(rank(i)==2){candidate=i;break;}
    // At most one outstanding request and one submission attempt per 250 ms.
    // Drawing remains cache-only.
    queueInstallProbeAfterUs_=now+250000ULL;
    if(candidate<0)return;
    const auto& item=view[candidate];
    p.globalScan=false;p.scanDirectory=false;
    p.originalTitleId=item.titleId;
    p.tid=item.titleId;
    for(char& ch:p.tid)if(ch>='a' && ch<='z')ch=static_cast<char>(ch-'a'+'A');
    p.version=item.version;
    p.dataRevision=item.dataRevision;
    p.key=installProbeKey(p.tid,p.version,p.dataRevision);
    p.requestEpoch=p.epoch;
    p.slot.store(InstallProbeSlot::Pending,std::memory_order_release);
    const int signalRc = sceKernelSignalSema(p.wake,1);
    if(signalRc<0) {
        logInstallProbeError("sceKernelSignalSema", signalRc);
        p.slot.store(InstallProbeSlot::Empty,std::memory_order_release);
    }
}

void FullCatalogScreen::invalidateInstallStatus(const std::string& titleId) {
    resetUpdateScan(false);
    detailGameFilesCheckMs_ = 0;
    installedGameIndex().invalidate();
    if (titleId.empty()) {
        installStatusCache_.clear();
        installProbeCache().clear();
        return;
    }

    installStatusCache_.erase(titleId);
    for (auto it = installProbeCache().begin(); it != installProbeCache().end();) {
        if (it->first == titleId || it->first.rfind(titleId + "\n", 0) == 0 ||
            (!titleId.empty() && it->first.rfind(titleId, 0) == 0)) {
            it = installProbeCache().erase(it);
        } else {
            ++it;
        }
    }
}

namespace {
bool isInstallBadgeState(const LocalInstallInfo& info) {
    return info.state == LocalInstallState::Installed
        || info.state == LocalInstallState::UpdateAvailable
        || info.state == LocalInstallState::InstalledUnknown;
}

const char* installBadgeLabel(const LocalInstallInfo& info,
                              char* buffer, size_t size) {
    const char* label = (info.state == LocalInstallState::UpdateAvailable || info.dataUpdateAvailable)
        ? ::psvitaalive::L(::psvitaalive::TextId::BadgeUpdate)
        : ::psvitaalive::L(::psvitaalive::TextId::BadgeInstalled);
    if (info.state != LocalInstallState::Installed || !info.installedMount)
        return label;
    sceClibSnprintf(buffer, size, "%s %s", label, info.installedMount);
    return buffer;
}

int installBadgeWidth(const ::psvitaalive::ui::UiFont* font, const LocalInstallInfo& info, bool compact) {
    if (!font || !isInstallBadgeState(info)) return 0;
    const float scale = compact ? 0.48f : 0.50f;
    const int padX = compact ? 6 : 7;
    const int minW = compact ? 70 : 76;
    const int maxW = compact ? 124 : 112;
    char buffer[128];
    const int tw = ::psvitaalive::ui::uiTextWidth(font, scale,
        installBadgeLabel(info, buffer, sizeof(buffer)));
    return std::max(minW, std::min(maxW, tw + padX * 2));
}
} // namespace

void FullCatalogScreen::drawInstallBadge(int x, int y, const LocalInstallInfo& info, bool compact,
                                               int clipLeft, int clipTop, int clipRight, int clipBottom) {
    if (!isInstallBadgeState(info)) return;

    const bool upd = (info.state == LocalInstallState::UpdateAvailable || info.dataUpdateAvailable);
    const bool unk = (info.state == LocalInstallState::InstalledUnknown);
    char labelBuffer[128];
    const char* label = installBadgeLabel(info, labelBuffer, sizeof(labelBuffer));
    const unsigned bg = upd ? RGBA8(0xE0, 0x8A, 0x10, 255)
                            : (unk ? RGBA8(0x70, 0x78, 0x88, 255) : ACCENT);
    const unsigned fg = upd ? WHITE : (unk ? WHITE : BG);
    const float scale = compact ? 0.48f : 0.50f;
    const int padX = compact ? 6 : 7;
    const int bh = compact ? 18 : 20;
    const int bw = installBadgeWidth(&font_, info, compact);
    const int tw = ::psvitaalive::ui::uiTextWidth(&font_, scale, label);
    const int innerW = std::max(8, bw - padX * 2);

    // Badge rendering owns a temporary scissor, but it must never widen the
    // card/panel clip supplied by the caller. This matters while a card is
    // partially entering/leaving the catalog viewport during smooth scroll.
    const int drawClipL = std::max(x - 1, clipLeft);
    const int drawClipT = std::max(y - 1, clipTop);
    const int drawClipR = std::min(x + bw + 1, clipRight);
    const int drawClipB = std::min(y + bh + 1, clipBottom);
    if (drawClipR <= drawClipL || drawClipB <= drawClipT) return;
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(drawClipL, drawClipT, drawClipR, drawClipB);

    // The update badge never disappears: only its outer glow breathes softly.
    if (upd && !skin::ready()) {
        const float pulse = focusPulse();
        const unsigned a = static_cast<unsigned>(80.f + pulse * 150.f);
        const unsigned glow = RGBA8(0xFF, 0xB4, 0x38, std::min(255u, a));
        vita2d_draw_rectangle(x - 1, y - 1, bw + 2, 1, glow);
        vita2d_draw_rectangle(x - 1, y + bh, bw + 2, 1, glow);
        vita2d_draw_rectangle(x - 1, y - 1, 1, bh + 2, glow);
        vita2d_draw_rectangle(x + bw, y - 1, 1, bh + 2, glow);
    }

    skin::surface(skin::ui_atlas::ui_badge,x,y,bw,bh,bg);
    const int baselineY = y + (compact ? 13 : 14);
    if (tw <= innerW) {
        ::psvitaalive::ui::uiDrawText(&font_, x + (bw - tw) / 2, baselineY, fg, scale, label);
    } else {
        // Long translations scroll inside the badge instead of covering card metadata.
        drawMarqueeText(&font_, x + padX, baselineY, innerW, fg, scale, label, true,
                        std::max(x + padX, clipLeft), std::max(y, clipTop),
                        std::min(x + bw - padX, clipRight), std::min(y + bh, clipBottom));
    }

    // drawMarqueeText temporarily tightens the scissor. Always restore the
    // caller-owned card/detail clip before returning.
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(clipLeft, clipTop, clipRight, clipBottom);
}

bool FullCatalogScreen::detailNeedsGameFilesNotice(const CatalogItem& item, bool installed) {
    if (state_.catalog != CatalogType::Homebrew || item.id.empty() ||
        catalogLoading_ || installProgressActive_) return false;
    if(queuePassiveRead_ && queueProtected_)
        return detailGameFilesCheckMs_!=0 && detailGameFilesProbeId_==item.id && detailGameFilesAppInstalled_==installed && detailGameFilesMissing_;
    const uint64_t nowMs = sceKernelGetProcessTimeWide() / 1000ULL;
    // Selected detail only. Install/catalog invalidation resets this snapshot;
    // repeatedly stat'ing identical game files while a detail is open is wasteful.
    if (detailGameFilesProbeId_ != item.id || detailGameFilesCheckMs_ == 0 ||
        detailGameFilesAppInstalled_ != installed) {
        detailGameFilesProbeId_ = item.id;
        detailGameFilesCheckMs_ = nowMs ? nowMs : 1;
        detailGameFilesAppInstalled_ = installed;
        detailGameFilesMissing_ = missingInstalledGameFiles(
            item, installed, isGameFilesTypeLink, [](const std::string& path) {
                SceIoStat st{};
                return sceIoGetstat(path.c_str(), &st) >= 0 &&
                       (st.st_mode & SCE_S_IFDIR) != 0;
            });
    }
    return detailGameFilesMissing_;
}

void FullCatalogScreen::drawCatalogCard(const CatalogItem&it,int idx,int x,int y,int w,int h,bool focus,int clipL,int clipT,int clipR,int clipB){
    const int cardL = std::max(x, clipL), cardT = std::max(y, clipT);
    const int cardR = std::min(x + w, clipR), cardB = std::min(y + h, clipB);
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(cardL, cardT, cardR, cardB);
    const float pulse = focus ? focusPulse() : 0.f;
    // Subtle lift / scale for focused card
    // Keep focus chrome inside the card/panel (no outward expand while scrolling).
    int ox = 0;
    int oy = 0;
    int ww = w;
    int hh = h;
    const unsigned bg = focus ? SURFACE2 : SURFACE;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_card,x+ox,y+oy,ww,hh,bg);
        if (focus) skin::focus(x+ox,y+oy,ww,hh,ACCENT);
    } else {
        vita2d_draw_rectangle(x + ox, y + oy, ww, hh, bg);
        // Brand accent rail on every card (stronger when focused)
        vita2d_draw_rectangle(x + ox, y + oy, focus ? 3 : 2, hh, focus ? ACCENT : ACCENT_SOFT);
        if (focus) {
            const unsigned glow = withAlpha(ACCENT, static_cast<unsigned>(55 + pulse * 100));
            vita2d_draw_rectangle(x + ox - 2, y + oy - 2, ww + 4, 2, glow);
            vita2d_draw_rectangle(x + ox - 2, y + oy + hh, ww + 4, 2, glow);
            vita2d_draw_rectangle(x + ox - 2, y + oy, 2, hh, glow);
            vita2d_draw_rectangle(x + ox + ww, y + oy, 2, hh, glow);
            const int bw = 2 + static_cast<int>(pulse * 2.0f);
            vita2d_draw_rectangle(x + ox, y + oy, ww, bw, ACCENT);
            vita2d_draw_rectangle(x + ox, y + oy + hh - bw, ww, bw, ACCENT);
            vita2d_draw_rectangle(x + ox, y + oy, bw, hh, ACCENT);
            vita2d_draw_rectangle(x + ox + ww - bw, y + oy, bw, hh, ACCENT);
        } else {
            vita2d_draw_rectangle(x, y, w, 1, BORDER);
        }
    }
    const bool compact = h < 125;
    int is = compact ? 64 : 80;
    const int imageX=x+10+ox, imageY=y+(compact?8:10)+oy;
#if PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS
    if(catalogLoadBeganUs_ && cardL<cardR && cardT<cardB)
        catalogLoadGridThisFrame_=true;
    const bool coverDrawn=drawImage(!it.icon.empty()?it.icon:it.cover,"app",imageX,imageY,is,is);
    if(catalogLoadBeganUs_ && !catalogLoadCoverDrawn_ && coverDrawn &&
       imageX < cardR && imageX+is > cardL && imageY < cardB && imageY+is > cardT)
        catalogLoadCoverThisFrame_=true;
#else
    drawImage(!it.icon.empty()?it.icon:it.cover,"app",imageX,imageY,is,is);
#endif

    // Probe once per card and reserve the top-right status badge before drawing the title.
    // This keeps localized status text from ever covering the app name.
    const LocalInstallInfo cardInstall = queryLocalInstall(it);
    const auto* queued=queuedJobFor(it);
    const bool cardHasInstallBadge = queued || isInstallBadgeState(cardInstall);
    const int cardInstallBadgeW = queued?std::min(120, std::max(60, ::psvitaalive::ui::uiTextWidth(&font_,.48f,queueJobLabel(*queued))+14)):cardHasInstallBadge
        ? installBadgeWidth(&font_, cardInstall, compact)
        : 0;

    int tx = x + is + (compact ? 14 : 18) + ox;
    {
        const float nameSc = compact ? (focus ? 0.90f : 0.84f) : (focus ? 0.98f : 0.92f);
        const int rightPad = compact ? 10 : 14;
        const int badgeReserve = cardHasInstallBadge ? (cardInstallBadgeW + 8) : 0;
        const int nameMaxW = std::max(40, (x + ox + ww) - tx - rightPad - badgeReserve);
        drawMarqueeText(&font_, tx, y + (compact ? 24 : 28) + oy, nameMaxW, WHITE, nameSc, it.name, focus,
                         clipL, clipT, clipR, clipB);
    }
    // Keep remaining card chrome inside the card box (marquee temporarily tightens scissor).
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(std::max(x + ox, clipL), std::max(y + oy, clipT),
                              std::min(x + ox + ww, clipR), std::min(y + oy + hh, clipB));
    ::psvitaalive::ui::uiDrawText(&font_, tx, y + (compact ? 44 : 50) + oy, TEXT, compact ? 0.74f : 0.82f,
        ellipsize(it.author.empty() ? ::psvitaalive::L(::psvitaalive::TextId::UnknownAuthor) : it.author, compact ? 16 : 18).c_str());
    ::psvitaalive::ui::uiDrawText(&font_, tx, y + (compact ? 64 : 72) + oy, colorForStatus(it.status), compact ? 0.72f : 0.80f,
        ellipsize(it.status, 14).c_str());
    const std::string rawSize = itemCardSizeLabel(it);
    const std::string sizeDisplay = rawSize.empty()?"":ellipsize(rawSize,22);
    const std::string version = it.version.empty()?"":ellipsize("v"+it.version,compact?16:18);
    const int metaX = x + 10 + ox, metaY = y + h - (compact?10:12) + oy;
    const float versionScale = compact?.66f:.72f;
    if(!version.empty())
        ::psvitaalive::ui::uiDrawText(&font_,metaX,metaY,DIM,versionScale,version.c_str());
    if((state_.catalog==CatalogType::Homebrew||community_.hasCatalogSummary())&&skin::ready()){
        const auto key=communityCatalogKey(state_.catalog,it.id);
        const auto facts=community_.catalogFactsFor(key);
        const auto* stats=community_.hasCatalogSummary()?findCatalogRankRow(community_.catalogRanking(),key):nullptr;
        if(facts.average>0||facts.downloads>0||(stats&&stats->comments>0)){
            int left=metaX;
            if(!version.empty())left+=::psvitaalive::ui::uiTextWidth(&font_,versionScale,version.c_str())+8;
            const int sizeWidth=sizeDisplay.empty()?0:
                ::psvitaalive::ui::uiTextWidth(&font_,.70f,sizeDisplay.c_str())+12;
            const int limit=x+ox+ww-10-sizeWidth;
            // Same visual weight as the status label, not a tiny badge.
            constexpr float statScale=.80f;
            constexpr int iconSize=17, iconGap=4;
            // If a long version/size leaves too little room, the upper row
            // stays in the left gutter below the thumbnail, outside file tags.
            int upperLeft=metaX;
            const int upperLimit=x+ox+is+18;
            const auto mark=[&](const skin::Sprite& sprite,skin::Atlas atlas,unsigned tint,const std::string& value){
                const int textX=iconSize+iconGap;
                const int width=textX+::psvitaalive::ui::uiTextWidth(&font_,statScale,value.c_str());
                int* cursor=&left, baseline=metaY;
                if(left+width>limit){
                    if(upperLeft+width>upperLimit)return;
                    cursor=&upperLeft;baseline=metaY-17;
                }
                skin::icon(sprite,*cursor,baseline-15,iconSize,tint,atlas);
                ::psvitaalive::ui::uiDrawText(&font_,*cursor+textX,baseline,WHITE,statScale,value.c_str());
                *cursor+=width+8;
            };
            if(facts.average>0)
                mark(skin::controls_atlas::icon_community_star,skin::Atlas::Controls,RGBA8(0xFF,0xB0,0x20,255),communityAverage(facts.average));
            if(facts.downloads>0)
                mark(skin::icons_atlas::icon_download,skin::Atlas::Icons,ACCENT,std::to_string(facts.downloads));
            if(stats&&stats->comments>0)
                mark(skin::controls_atlas::icon_community_comment,skin::Atlas::Controls,ACCENT,std::to_string(stats->comments));
        }
    }
    {
        // Bottom-right chips: size + optional Data / Game Files tags (stacked upward)
        {
            int sy = y + h - 10 + oy;
            const int right = x + ox + ww;
            // Neutral size chip
            auto drawSizeChip = [&](const std::string& label) {
                if (label.empty()) return;
                const float sc = 0.70f;
                const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, label.c_str());
                const int padX = 6;
                const int cw = tw + padX * 2;
                const int ch = 19;
                const int sx = right - cw - 6;
                const int cy = sy - ch + 3;
                skin::surface(skin::ui_atlas::ui_badge,sx,cy,cw,ch,SURFACE2);
                ::psvitaalive::ui::uiDrawText(&font_, sx + padX, cy+14, TEXT, sc, label.c_str());
                sy -= 21;
            };
            // Folder-style amber chips so Data / Game Files stand out
            auto drawFolderChip = [&](const std::string& label, const skin::Sprite& symbol, skin::Atlas atlas) {
                if (label.empty()) return;
                const int padX=6, ch=24, iconW=skin::ready()?22:0;
                const int maxW=std::max(40,ww-is-30);
                float sc=.76f;
                int tw=::psvitaalive::ui::uiTextWidth(&font_,sc,label.c_str());
                while (sc>.46f && tw+padX*2+iconW>maxW) {
                    sc-=.04f;
                    tw=::psvitaalive::ui::uiTextWidth(&font_,sc,label.c_str());
                }
                const int cw=std::min(maxW,tw+padX*2+iconW);
                const int sx=right-cw-6, cy=sy-ch+4;
                const unsigned folderBg=RGBA8(0x3A,0x2C,0x10,255);
                const unsigned folderEdge=RGBA8(0xE8,0xB4,0x3A,255);
                const unsigned folderText=RGBA8(0xFF,0xD2,0x6A,255);
                skin::surface(skin::ui_atlas::ui_badge,sx,cy,cw,ch,folderBg);
                skin::focus(sx,cy,cw,ch,folderEdge);
                if (iconW) skin::icon(symbol,sx+padX,cy+3,18,folderText,atlas);
                // Static label: the existing card scissor stays enabled.
                drawMarqueeText(&font_,sx+padX+iconW,cy+17,std::max(1,cw-padX*2-iconW),
                    folderText,sc,label,false,cardL,cardT,cardR,cardB);
                sy-=24;
            };
            if (!sizeDisplay.empty()) drawSizeChip(sizeDisplay);
            // Amber folder-style marks (same visual language as Homebrew G/D Files)
            if (itemHasLinkType(it, "data files")) drawFolderChip(::psvitaalive::L(::psvitaalive::TextId::MetaDataFiles),skin::ui_atlas::icon_data,skin::Atlas::Ui);
            if (itemHasLinkType(it, "game files")) drawFolderChip(::psvitaalive::L(::psvitaalive::TextId::MetaGameFiles),skin::icons_atlas::icon_gamepad,skin::Atlas::Icons);
            if (itemHasDlc(it)) drawFolderChip(::psvitaalive::L(::psvitaalive::TextId::MetaDlc),skin::ui_atlas::icon_dlc,skin::Atlas::Ui);
        }
    }

    // DLC is shown only as the bottom-right folder chip (same as Data/Game Files).
    // Top-right DLC pill removed — it was redundant with the bottom chip.

    // Single localized install/update badge: top-right only.
    // The title width above already reserves this exact badge width.
    if (queued) {
        const int bx=x+ox+ww-cardInstallBadgeW-6;
        skin::surface(skin::ui_atlas::ui_badge,bx,y+oy+6,cardInstallBadgeW,20,ACCENT);
        skin::hint(&font_,bx+4,y+oy+20,cardInstallBadgeW-8,BG,.48f,queueJobLabel(*queued));
    } else if (cardHasInstallBadge) {
        drawInstallBadge(x + ox + ww - cardInstallBadgeW - 6, y + oy + 6, cardInstall, compact,
                         std::max(x + ox, clipL), std::max(y + oy, clipT),
                         std::min(x + ox + ww, clipR), std::min(y + oy + hh, clipB));
        // A marquee inside the badge can tighten the scissor; restore the card clip.
        vita2d_enable_clipping();
        vita2d_set_clip_rectangle(std::max(x + ox, clipL), std::max(y + oy, clipT),
                                  std::min(x + ox + ww, clipR), std::min(y + oy + hh, clipB));
    }
    (void)idx;
}
void FullCatalogScreen::drawCompactCatalogCard(const CatalogItem& it,int idx,int x,int y,int w,int h,bool focus,int clipL,int clipT,int clipR,int clipB){
    const int l=std::max(x,clipL),t=std::max(y,clipT),r=std::min(x+w,clipR),b=std::min(y+h,clipB);
    if(r<=l||b<=t)return;
    vita2d_enable_clipping();vita2d_set_clip_rectangle(l,t,r,b);
    const bool selected=idx==state_.focusIndex;
    skin::surface(skin::ui_atlas::ui_card,x,y,w,h,selected?SURFACE2:SURFACE);
    if(focus)skin::focus(x,y,w,h,ACCENT);
    else if(selected)vita2d_draw_rectangle(x+2,y+7,3,h-14,ACCENT);
    drawImage(!it.icon.empty()?it.icon:it.cover,"app",x+7,y+9,44,44);
    const int tx=x+58,tw=w-66;
    drawMarqueeText(&font_,tx,y+25,tw,WHITE,.91f,it.name,focus,l,t,r,b);
    vita2d_enable_clipping();vita2d_set_clip_rectangle(l,t,r,b);
    const auto local=queryLocalInstall(it);
    const auto* job=queuedJobFor(it);
    char label[128]{};
    std::string secondary;
    unsigned color=TEXT;
    if(job){secondary=queueJobLabel(*job);color=ACCENT;}
    else if(isInstallBadgeState(local)){
        secondary=installBadgeLabel(local,label,sizeof(label));color=local.state==LocalInstallState::UpdateAvailable||local.dataUpdateAvailable?RGBA8(0xFF,0xB0,0x20,255):ACCENT;
    }else if(!it.status.empty())secondary=it.status;
    else secondary=it.category;
    int right=x+w-7;
    const unsigned amber=RGBA8(0xFF,0xD2,0x6A,255);
    if(itemHasDlc(it)){right-=19;skin::icon(skin::ui_atlas::icon_dlc,right,y+37,16,amber,skin::Atlas::Ui);}
    if(itemHasLinkType(it,"data files")||itemHasLinkType(it,"data file")){right-=19;skin::icon(skin::ui_atlas::icon_data,right,y+37,16,amber,skin::Atlas::Ui);}
    if(itemHasLinkType(it,"game files")||itemHasLinkType(it,"game file")){right-=19;skin::icon(skin::icons_atlas::icon_gamepad,right,y+37,16,amber,skin::Atlas::Icons);}
    drawMarqueeText(&font_,tx,y+49,std::max(10,right-tx-3),color,.75f,secondary,false,l,t,r,b);
    vita2d_enable_clipping();vita2d_set_clip_rectangle(clipL,clipT,clipR,clipB);
}

void FullCatalogScreen::drawCatalogPanel(int x,int y,int w,int h,bool split){
    skin::surface(skin::ui_atlas::ui_panel,x,y,w,h,PANEL);
    const unsigned dimPanel = contentFade_ < 0.99f ? RGBA8(0,0,0, static_cast<unsigned>((1.f-contentFade_)*90)) : 0;

    // Clip cards to the panel so smooth scroll never spills outside the frame
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x + 1, y + 1, x + w - 1, y + h - 1);

    // Preserve the app index across zone changes, but highlight only the
    // active navigation target. Touch resets the zone to Catalog.
    const bool catalogCardFocus = navigationFocus_.catalogCardFocused(
        !split || state_.activePanel == UiPanel::Catalog);
    if (!split) {
        const int vis = visibleRowsFull();
        const int rows = totalRows();
        const int cw = (w - GRID_PAD * 2 - CARD_GAP * 2) / 3;
        const float rowH = static_cast<float>(FULL_CARD_H + CARD_GAP);
        const int baseRow = std::max(0, static_cast<int>(std::floor(visualCatalogScroll_)) - 0);
        for (int r = -1; r <= vis + 1; ++r) {
            for (int c = 0; c < 3; ++c) {
                const int i = (baseRow + r) * 3 + c;
                if (i < 0 || i >= (int)catalogView().size()) continue;
                const float fy = static_cast<float>(y + GRID_PAD) + (static_cast<float>(baseRow + r) - visualCatalogScroll_) * rowH;
                if (fy + FULL_CARD_H < y || fy > y + h) continue;
                drawCatalogCard(catalogView()[i], i, x + GRID_PAD + c * (cw + CARD_GAP), static_cast<int>(fy), cw, FULL_CARD_H, catalogCardFocus && i == state_.focusIndex,
                                x + 1, y + 1, x + w - 1, y + h - 1);
                // Re-assert panel clip: focused card marquee disables global scissor.
                vita2d_enable_clipping();
                vita2d_set_clip_rectangle(x + 1, y + 1, x + w - 1, y + h - 1);
            }
        }
        vita2d_disable_clipping();
        const float maxScroll = catalogGridScrollLimit(rows, h, FULL_CARD_H, CARD_GAP, GRID_PAD + 2);
        if (maxScroll > 0.f) {
            int tx = x + w - 8, ty = y + 12, th = h - 24;
            skin::surface(skin::ui_atlas::ui_scroll_track,tx,ty,4,th,BORDER);
            int thumb = std::max(24, static_cast<int>(th * (1.f - maxScroll / rows)));
            float scrollT = std::min(1.f, visualCatalogScroll_ / maxScroll);
            int yy = ty + static_cast<int>((th - thumb) * scrollT);
            skin::surface(skin::ui_atlas::ui_scroll_thumb,tx,yy,4,thumb,ACCENT);
        }
        drawScrollFades(x, y, w, h);
    } else {
        const int vis = visibleRowsSplit();
        const float rowH = static_cast<float>(SPLIT_CARD_H + CARD_GAP);
        const int baseRow = std::max(0, static_cast<int>(std::floor(visualCatalogScroll_)));
        for (int r = -1; r <= vis + 1; ++r) {
            const int i = baseRow + r;
            if (i < 0 || i >= (int)catalogView().size()) continue;
            const float fy = static_cast<float>(y + GRID_PAD) + (static_cast<float>(i) - visualCatalogScroll_) * rowH;
            if (fy + SPLIT_CARD_H < y || fy > y + h) continue;
            drawCompactCatalogCard(catalogView()[i], i, x + GRID_PAD, static_cast<int>(fy), w - GRID_PAD * 2 - 4, SPLIT_CARD_H, catalogCardFocus && i == state_.focusIndex,
                            x + 1, y + 1, x + w - 1, y + h - 1);
            // Re-assert panel clip: focused card marquee disables global scissor.
            vita2d_enable_clipping();
            vita2d_set_clip_rectangle(x + 1, y + 1, x + w - 1, y + h - 1);
        }
        vita2d_disable_clipping();
        const int total = (int)catalogView().size();
        if (total > vis) {
            int tx = x + w - 8, ty = y + 12, th = h - 24;
            skin::surface(skin::ui_atlas::ui_scroll_track,tx,ty,4,th,BORDER);
            int thumb = std::max(24, th * vis / std::max(1, total));
            int mr = std::max(1, total - vis);
            float scrollT = std::min(1.f, visualCatalogScroll_ / static_cast<float>(mr));
            int yy = ty + static_cast<int>((th - thumb) * scrollT);
            skin::surface(skin::ui_atlas::ui_scroll_thumb,tx,yy,4,thumb,ACCENT);
        }
        drawScrollFades(x, y, w, h);
        if (state_.mode == UiMode::SPLIT_DETAIL && state_.activePanel == UiPanel::Catalog && chromeFocusVisible(FocusZone::Catalog))
            drawActivePanelFrame(x + 2, y + 2, w - 4, h - 4);
    }
    if (dimPanel)
        vita2d_draw_rectangle(x, y, w, h, dimPanel);
}


void FullCatalogScreen::wrapText(const std::string&t,int max,std::vector<std::string>&out)const{out.clear();std::string cur;for(char c:t){if(c=='\n'){out.push_back(cur);cur.clear();continue;}if((int)cur.size()>=max&&c==' '){out.push_back(cur);cur.clear();continue;}cur.push_back(c);if((int)cur.size()>=max){out.push_back(cur);cur.clear();}}if(!cur.empty())out.push_back(cur);}void FullCatalogScreen::drawTextLines(const std::vector<std::string>&l,int x,int y,int lh,unsigned col,float sc,int start,int max,int top,int bottom){int first=std::max(0,start),last=std::min((int)l.size(),first+max),dy=y+first*lh;for(int i=first;i<last;++i){if(dy>=top&&dy<=bottom)::psvitaalive::ui::uiDrawText(&font_,x,dy,col,sc,l[i].c_str());dy+=lh;}}

void FullCatalogScreen::handleWebQrNavigation(uint32_t pressed,uint32_t nav) {
    if(pressed&(SCE_CTRL_CIRCLE|SCE_CTRL_CROSS))closeWebQrModal();
    else if(nav&SCE_CTRL_UP)scrollWebQrHelp(-49);
    else if(nav&SCE_CTRL_DOWN)scrollWebQrHelp(49);
    else if((nav&SCE_CTRL_LEFT)&&webQrUrlScrollLine_>0)--webQrUrlScrollLine_;
    else if((nav&SCE_CTRL_RIGHT)&&webQrUrlScrollLine_+WEB_QR_URL_VISIBLE_LINES<(int)webQrUrlLines_.size())++webQrUrlScrollLine_;
}
void FullCatalogScreen::scrollWebQrHelp(int direction) {
    webQrHelpScroll_ = std::max(0, std::min(webQrHelpMaxScroll_, webQrHelpScroll_ + direction));
}
void FullCatalogScreen::openWebQrModal() {
    const int index = selectedIndex();
    if (index < 0 || installProgressActive_ || catalogLoading_) return;
    openWebQrModal(state_.catalog,catalogView()[index]);
}
void FullCatalogScreen::openWebQrModal(CatalogType catalog,const CatalogItem& item) {
    const std::string url = webPageUrl(catalog, item);
    if (url.empty()) {
        showToast(::psvitaalive::L("WEB_QR_INVALID"), 3000);
        return;
    }
    closeWebQrModal();
    webQrUrl_ = url;
    webQrVisible_ = true;
    touchDown_ = touchMoved_ = false;
    webQrHelpScroll_ = webQrHelpMaxScroll_ = webQrUrlScrollLine_ = 0;

    // Prepare both text columns once. No wrapping, link classification or
    // allocation runs in the frame renderer while the modal is open.
    webQrUrlLines_ = wrapTextToWidth(&font_, WEB_QR_URL_FONT_SCALE, webQrUrl_, WEB_QR_URL_TEXT_W);
    const auto steps = makeWebQrGuide(catalog, item);
    auto appendLines = [&](const std::string& text, bool heading) {
        const float scale = heading ? 0.82f : 0.72f;
        const auto wrapped = wrapTextToWidth(&font_, scale, text, WEB_QR_HELP_W - 26);
        for (const auto& line : wrapped)
            webQrHelpLines_.push_back({line, heading, heading ? 26 : 22});
    };
    auto stepKeys = [](WebQrGuideKind kind, const char*& title, const char*& body) {
        switch (kind) {
            case WebQrGuideKind::Start: title="WEB_QR_STEP_START"; body="WEB_QR_BODY_START"; break;
            case WebQrGuideKind::Vpk: title="WEB_QR_STEP_VPK"; body="WEB_QR_BODY_VPK"; break;
            case WebQrGuideKind::GameFiles: title="WEB_QR_STEP_GAME"; body="WEB_QR_BODY_GAME"; break;
            case WebQrGuideKind::DataFiles: title="WEB_QR_STEP_DATA"; body="WEB_QR_BODY_DATA"; break;
            case WebQrGuideKind::Zip: title="WEB_QR_STEP_ZIP"; body="WEB_QR_BODY_ZIP"; break;
            case WebQrGuideKind::PspIso: title="WEB_QR_STEP_ISO"; body="WEB_QR_BODY_ISO"; break;
            case WebQrGuideKind::Ps1Pbp: title="WEB_QR_STEP_PBP"; body="WEB_QR_BODY_PBP"; break;
            case WebQrGuideKind::Pkg: title="WEB_QR_STEP_PKG"; body="WEB_QR_BODY_PKG"; break;
            default: title="WEB_QR_STEP_OTHER"; body="WEB_QR_BODY_OTHER"; break;
        }
    };
    for (const auto& step : steps) {
        const char* title = nullptr;
        const char* body = nullptr;
        stepKeys(step.kind, title, body);
        if (!webQrHelpLines_.empty()) webQrHelpLines_.push_back({"", false, 10});
        appendLines(::psvitaalive::L(title), true);
        appendLines(::psvitaalive::L(body), false);
        if (step.kind == WebQrGuideKind::GameFiles || step.kind == WebQrGuideKind::DataFiles) {
            if (!step.destination.empty()) {
                appendLines(std::string(::psvitaalive::L("WEB_QR_PATH_LABEL")) +
                            " " + step.destination, false);
            } else {
                appendLines(::psvitaalive::L("WEB_QR_NO_PATH"), false);
            }
        }
    }
    int textHeight = 0;
    for (const auto& line : webQrHelpLines_) textHeight += line.advance;
    webQrHelpMaxScroll_ = std::max(0, textHeight + 4 - WEB_QR_HELP_VIEW_H);

    std::string reason;
    if (ensureWebQrPng(url, webQrPath_, reason)) {
        webQrTexture_ = vita2d_load_PNG_file(webQrPath_.c_str());
        if (!webQrTexture_) {
            // Cache file corrupt: remove and regenerate once.
            sceIoRemove(webQrPath_.c_str());
            if (ensureWebQrPng(url, webQrPath_, reason))
                webQrTexture_ = vita2d_load_PNG_file(webQrPath_.c_str());
        }
    }
    if (webQrTexture_) {
        vita2d_texture_set_filters(webQrTexture_, SCE_GXM_TEXTURE_FILTER_POINT,
                                  SCE_GXM_TEXTURE_FILTER_POINT);
        diagnostics::log(std::string("[WebQR] loaded id=") + item.id);
    } else {
        diagnostics::log(std::string("[WebQR] generation/load failed: ") + reason);
    }
}
void FullCatalogScreen::openDiscordQrModal() {
    // Reuse the existing offline QR generator, layout and GPU texture lifecycle.
    if (installProgressActive_ || catalogLoading_ || newsVisible_ ||
        themeSetupVisible_ || reportConfirmVisible_ || dataRequestConfirmVisible_ ||
        storageVisible_ || essentialPluginsModal_ || pluginRebootModal_ ||
        filterModalOpen_ || state_.mode == UiMode::SETTINGS) return;
    closeWebQrModal();
    webQrDiscord_ = true;
    webQrUrl_ = "https://discord.gg/byn8FDuDrw";
    webQrVisible_ = true;
    touchDown_ = touchMoved_ = false;
    webQrHelpScroll_ = webQrHelpMaxScroll_ = webQrUrlScrollLine_ = 0;
    webQrUrlLines_ = wrapTextToWidth(&font_, WEB_QR_URL_FONT_SCALE, webQrUrl_, WEB_QR_URL_TEXT_W);
    const auto appendLines = [&](const char* key, bool heading) {
        const float scale = heading ? 0.82f : 0.72f;
        for (const auto& line : wrapTextToWidth(&font_, scale,
                 ::psvitaalive::L(key), WEB_QR_HELP_W - 26))
            webQrHelpLines_.push_back({line, heading, heading ? 26 : 22});
    };
    appendLines("DISCORD_QR_HEADING", true);
    webQrHelpLines_.push_back({"", false, 12});
    appendLines("DISCORD_QR_BODY", false);
    webQrHelpLines_.push_back({"", false, 12});
    appendLines("DISCORD_QR_EXTRA", false);
    int textHeight = 0;
    for (const auto& line : webQrHelpLines_) textHeight += line.advance;
    webQrHelpMaxScroll_ = std::max(0, textHeight + 4 - WEB_QR_HELP_VIEW_H);
    std::string reason;
    if (ensureWebQrPng(webQrUrl_, webQrPath_, reason)) {
        webQrTexture_ = vita2d_load_PNG_file(webQrPath_.c_str());
        if (!webQrTexture_) {
            sceIoRemove(webQrPath_.c_str());
            if (ensureWebQrPng(webQrUrl_, webQrPath_, reason))
                webQrTexture_ = vita2d_load_PNG_file(webQrPath_.c_str());
        }
    }
    if (webQrTexture_) {
        vita2d_texture_set_filters(webQrTexture_, SCE_GXM_TEXTURE_FILTER_POINT,
                                  SCE_GXM_TEXTURE_FILTER_POINT);
        diagnostics::log("[DiscordQR] invite QR loaded");
    } else {
        diagnostics::log(std::string("[DiscordQR] generation/load failed: ") + reason);
    }
}

void FullCatalogScreen::closeWebQrModal() {
    if(webQrFromSpaceWarning_) {
        spaceWarningTouchAwaitRelease_=true;
        chromeConfirmAwaitRelease_=true;
        touchDown_=touchMoved_=false;
    }
    webQrFromSpaceWarning_=false;
    if (webQrTexture_) {
        scheduleTextureFree(webQrTexture_); // never free while GPU may still render previous frame
        webQrTexture_ = nullptr;
    }
    webQrVisible_ = false;
    webQrDiscord_ = false;
    webQrUrl_.clear();
    webQrPath_.clear();
    webQrHelpLines_.clear();
    webQrUrlLines_.clear();
    webQrHelpScroll_ = webQrHelpMaxScroll_ = webQrUrlScrollLine_ = 0;
}
void FullCatalogScreen::drawWebQrOverlay() {
    if (!webQrVisible_) return;
    const unsigned qrAccent = webQrDiscord_ ? RGBA8(0x58, 0x65, 0xF2, 255) : ACCENT;
    vita2d_disable_clipping();
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0,0,0,222));
    skin::surface(skin::ui_atlas::ui_dialog,WEB_QR_MODAL_X,WEB_QR_MODAL_Y,WEB_QR_MODAL_W,WEB_QR_MODAL_H,PANEL);
    skin::focus(WEB_QR_MODAL_X,WEB_QR_MODAL_Y,WEB_QR_MODAL_W,WEB_QR_MODAL_H,qrAccent);
    const char* title = ::psvitaalive::L(webQrDiscord_ ? "DISCORD_QR_TITLE" : "WEB_QR_TITLE");
    const int titleW = ::psvitaalive::ui::uiTextWidth(&font_, 0.90f, title);
    ::psvitaalive::ui::uiDrawText(&font_, (SCREEN_W-titleW)/2, 40, WHITE, 0.90f, title);

    // Two strict non-overlapping columns: black/white scannable texture on left.
    vita2d_draw_rectangle(457, 59, 1, 424, BORDER);
    if (webQrTexture_) {
        const int side = (int)vita2d_texture_get_width(webQrTexture_);
        const int factor = std::max(1, 296 / std::max(1, side));
        const int drawSize = side * factor;
        vita2d_draw_texture_scale(webQrTexture_,
            WEB_QR_LEFT_X + (WEB_QR_LEFT_W-drawSize)/2,
            64 + (296-drawSize)/2, (float)factor, (float)factor);
    } else {
        const char* msg = ::psvitaalive::L("WEB_QR_ERROR");
        auto wrapped = wrapTextToWidth(&font_, 0.74f, msg, WEB_QR_LEFT_W - 16);
        int ey = 196;
        for (const auto& line : wrapped) {
            ::psvitaalive::ui::uiDrawText(&font_, WEB_QR_LEFT_X+8, ey, TEXT, 0.74f, line.c_str());
            ey += 22;
        }
    }
    // Shared high-contrast URL card: readable on both Discord and every app QR,
    // including when the selected theme uses a light surface color.
    skin::surface(skin::ui_atlas::ui_panel_inset,WEB_QR_LEFT_X,373,WEB_QR_LEFT_W,114,RGBA8(0x12,0x14,0x1B,255));
    skin::focus(WEB_QR_LEFT_X,373,WEB_QR_LEFT_W,114,qrAccent);
    const char* urlLabel = ::psvitaalive::L(
        webQrDiscord_ ? "DISCORD_QR_URL_LABEL" : "WEB_QR_URL_LABEL");
    const bool urlCanScroll = (int)webQrUrlLines_.size() > WEB_QR_URL_VISIBLE_LINES;
    const char* scrollHint = ::psvitaalive::L("WEB_QR_URL_SCROLL");
    const float hintScale = 0.56f;
    const int hintW = urlCanScroll
        ? ::psvitaalive::ui::uiTextWidth(&font_, hintScale, scrollHint) : 0;
    const int labelMaxW = WEB_QR_URL_TEXT_W - (urlCanScroll ? hintW + 10 : 0);
    float labelScale = 0.78f;
    while (labelScale > 0.54f &&
           ::psvitaalive::ui::uiTextWidth(&font_, labelScale, urlLabel) > labelMaxW)
        labelScale -= 0.02f;
    ::psvitaalive::ui::uiDrawText(&font_, WEB_QR_URL_TEXT_X, 396, qrAccent,
                                 labelScale, urlLabel);
    if (urlCanScroll)
        ::psvitaalive::ui::uiDrawText(&font_,
            WEB_QR_LEFT_X + WEB_QR_LEFT_W - 12 - hintW, 396,
            WHITE, hintScale, scrollHint);
    const int urlEnd = std::min((int)webQrUrlLines_.size(),
                                webQrUrlScrollLine_ + WEB_QR_URL_VISIBLE_LINES);
    for (int i = webQrUrlScrollLine_; i < urlEnd; ++i) {
        const int y = WEB_QR_URL_FIRST_Y +
                      (i - webQrUrlScrollLine_) * WEB_QR_URL_LINE_H;
        ::psvitaalive::ui::uiDrawText(&font_, WEB_QR_URL_TEXT_X, y,
            WHITE, WEB_QR_URL_FONT_SCALE, webQrUrlLines_[i].c_str());
    }

    // The instructions alone are clipped and scrolled; QR and URL stay fixed.
    ::psvitaalive::ui::uiDrawText(&font_, WEB_QR_HELP_X, 80, qrAccent, 0.82f,
                                 ::psvitaalive::L(webQrDiscord_ ? "DISCORD_QR_GUIDE_TITLE" : "WEB_QR_GUIDE_TITLE"));
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(WEB_QR_HELP_X, WEB_QR_HELP_TOP,
                              WEB_QR_HELP_X + WEB_QR_HELP_W, WEB_QR_HELP_BOTTOM);
    int lineY = WEB_QR_HELP_TOP - webQrHelpScroll_;
    for (const auto& line : webQrHelpLines_) {
        if (!line.text.empty() && lineY + line.advance >= WEB_QR_HELP_TOP
            && lineY <= WEB_QR_HELP_BOTTOM) {
            ::psvitaalive::ui::uiDrawText(&font_, WEB_QR_HELP_X, lineY + 18,
                line.heading ? WHITE : TEXT, line.heading ? 0.82f : 0.72f, line.text.c_str());
        }
        lineY += line.advance;
    }
    vita2d_disable_clipping();
    if (webQrHelpMaxScroll_ > 0) {
        const int trackX = WEB_QR_HELP_X+WEB_QR_HELP_W+5;
        const int trackH = WEB_QR_HELP_VIEW_H;
        const int knobH = std::max(28, trackH*trackH/(trackH+webQrHelpMaxScroll_));
        const int knobY = WEB_QR_HELP_TOP + webQrHelpScroll_*(trackH-knobH)/webQrHelpMaxScroll_;
        skin::surface(skin::ui_atlas::ui_scroll_track,trackX,WEB_QR_HELP_TOP,4,trackH,SURFACE2);
        skin::surface(skin::ui_atlas::ui_scroll_thumb,trackX,knobY,4,knobH,qrAccent);
        ::psvitaalive::ui::uiDrawText(&font_, WEB_QR_HELP_X, 486, DIM, 0.60f,
                                     ::psvitaalive::L("WEB_QR_SCROLL_HELP"));
    }
    skin::surface(skin::ui_atlas::ui_button_primary,WEB_QR_BTN_X,WEB_QR_BTN_Y,WEB_QR_BTN_W,WEB_QR_BTN_H,qrAccent);
    const char* close = ::psvitaalive::L("WEB_QR_CLOSE");
    skin::hint(&font_,WEB_QR_BTN_X+8,WEB_QR_BTN_Y+25,WEB_QR_BTN_W-16,webQrDiscord_?WHITE:BG,.73f,close,true);
}

void FullCatalogScreen::drawDetailLinks(const CatalogItem& it, int x, int y, int w, int& heightOut) {
    heightOut = 0;
    const auto rows = (queuedJobFor(it)?std::vector<LinkLayoutRow>{}:buildLinkLayout(it));
    const PrimaryAction action=primaryActionFor(it);
    const bool showAll=action!=PrimaryAction::None;
    const auto& savedZipOptions = savedZipsFor(it);
    const int savedCount = static_cast<int>(savedZipOptions.size());
    const int focusOff=(showAll?1:0)+1+savedCount;
    int yOff = 0;
    const int viewportTop=HEADER_H+TABS_H+DETAIL_HEADER_H+10;
    const int viewportBottom=SCREEN_H-FOOTER_H-10;
    auto visible=[&](int top,int height){return top+height>=viewportTop && top<=viewportBottom;};

    if (showAll) {
        yOff = LINK_SECTION_H + 4 + INSTALL_ALL_BLOCK_H + 8;
        if(visible(y,yOff)) {
        const char* actionTitle=action==PrimaryAction::QueueStatus
            ?queueJobLabel(*queuedJobFor(it))
            :action==PrimaryAction::UpdateAll
            ?::psvitaalive::L("DR_UPDATE_ALL_TITLE")
            :action==PrimaryAction::UpdateData
            ?::psvitaalive::L("DR_UPDATE_DATA_TITLE")
            :action==PrimaryAction::Update
                ?::psvitaalive::L(::psvitaalive::TextId::PrimaryUpdate)
            :action==PrimaryAction::Open
                ?::psvitaalive::L(::psvitaalive::TextId::PrimaryOpen)
                : ::psvitaalive::L(::psvitaalive::TextId::InstallAllHeader);
        const char* actionSubtitle=action==PrimaryAction::QueueStatus
            ?::psvitaalive::L("QUEUE_VIEW")
            :action==PrimaryAction::UpdateAll
            ?::psvitaalive::L("DR_UPDATE_ALL_SUBTITLE")
            :action==PrimaryAction::UpdateData
            ?::psvitaalive::L("DR_UPDATE_DATA_SUBTITLE")
            :action==PrimaryAction::Update
                ?::psvitaalive::L(::psvitaalive::TextId::PrimaryUpdateSubtitle)
            :action==PrimaryAction::Open
                ?::psvitaalive::L(::psvitaalive::TextId::PrimaryOpenSubtitle)
                : ::psvitaalive::L(::psvitaalive::TextId::InstallAllSubtitle);
        vita2d_draw_rectangle(x,y+LINK_SECTION_H-1,w,1,BORDER);
        ::psvitaalive::ui::uiDrawText(&font_,x+4,y+24,ACCENT,1.00f,actionTitle);
        const int by = y + LINK_SECTION_H + 4;
        const bool fAll = state_.activePanel==UiPanel::Detail && chromeFocusVisible(FocusZone::Catalog) && state_.linkNavigation && state_.linkFocus == 0;
        // Same look as download rows (SURFACE2 / ACCENT focus) + soft border pulse
        const float pulse = 0.40f + 0.60f * focusPulse();
        const unsigned borderA = (unsigned)(120.f + 135.f * pulse);
        const unsigned borderCol = withAlpha(ACCENT, borderA > 255 ? 255 : borderA);
        const unsigned fill = fAll ? ACCENT : SURFACE2;
        const int bwPulse = fAll ? 2 : (2 + (int)(1.5f * pulse));
        if (skin::ready()) {
            skin::surface(fAll?skin::ui_atlas::ui_button_primary:skin::ui_atlas::ui_button_secondary,x,by,w,INSTALL_ALL_BLOCK_H,fill);
            skin::focus(x,by,w,INSTALL_ALL_BLOCK_H,fAll?BG:borderCol);
        } else {
            vita2d_draw_rectangle(x, by, w, INSTALL_ALL_BLOCK_H, borderCol);
            vita2d_draw_rectangle(x + bwPulse, by + bwPulse, w - bwPulse * 2, INSTALL_ALL_BLOCK_H - bwPulse * 2, fill);
            vita2d_draw_rectangle(x + bwPulse, by + bwPulse, w - bwPulse * 2, 1, fAll ? ACCENT : BORDER);
        }
        const unsigned tc = fAll ? BG : WHITE;
        const unsigned sub = fAll ? BG : TEXT;
        ::psvitaalive::ui::uiDrawText(&font_, x + 12, by + 27, tc, 1.00f, actionTitle);
        skin::hint(&font_,x+12,by+56,w-24,sub,.86f,actionSubtitle);
        }
    }

    // App-specific recovery archives, one focusable button per ZIP.
    // This entire section disappears when no validated archives are found.
    if (savedCount > 0) {
        const int savedHeaderY = y + yOff;
        if(visible(savedHeaderY,LINK_SECTION_H)) {
            vita2d_draw_rectangle(x, savedHeaderY + LINK_SECTION_H - 1, w, 1, BORDER);
            ::psvitaalive::ui::uiDrawText(&font_, x + 4, savedHeaderY + 24, ACCENT, 1.00f,
                                          ::psvitaalive::L("ZIP_SAVED_SECTION"));
        }
        const int baseY = savedHeaderY + LINK_SECTION_H + 4;
        for (int z = 0; z < savedCount; ++z) {
            const int btnY = baseY + z * LINK_ROW_H;
            if(!visible(btnY,LINK_ROW_H)) continue;
            const bool focused = state_.activePanel==UiPanel::Detail && state_.linkNavigation &&
                chromeFocusVisible(FocusZone::Catalog) && state_.linkFocus == (showAll ? 1 : 0) + z;
            skin::surface(focused?skin::ui_atlas::ui_button_primary:skin::ui_atlas::ui_button_secondary,x,btnY,w,LINK_ROW_H,focused?ACCENT:SURFACE2);
            const std::string& name = savedZipOptions[z].fileName;
            drawMarqueeText(&font_,x+10,btnY+23,w-20,focused?BG:WHITE,1.00f,name,false,x,viewportTop,x+w,viewportBottom);
            const std::string meta = savedZipOptions[z].partCount > 1
                ? std::string(::psvitaalive::L("ZIP_SAVED_PARTS_META")) +
                  " (" + std::to_string(savedZipOptions[z].partCount) + ")"
                : std::string(::psvitaalive::L("ZIP_SAVED_COMPLETE_META"));
            ::psvitaalive::ui::uiDrawText(&font_, x + 10, btnY + 47,
                focused ? BG : DIM, 0.86f, meta.c_str());
        }
        yOff += savedZipBlockHeight(it);
    }

    // Permanent section between primary OPEN/UPDATE/INSTALL ALL and Downloads.
    const int webHeaderY = y + yOff;
    if(visible(webHeaderY,WEB_QR_BLOCK_H)) {
    vita2d_draw_rectangle(x, webHeaderY + LINK_SECTION_H - 1, w, 1, BORDER);
    ::psvitaalive::ui::uiDrawText(&font_, x + 4, webHeaderY + 24, ACCENT, 1.00f,
        ::psvitaalive::L("WEB_QR_SECTION"));
    const int webButtonY = webHeaderY + LINK_SECTION_H + 4;
    const bool webFocused = state_.activePanel==UiPanel::Detail && chromeFocusVisible(FocusZone::Catalog) && state_.linkNavigation && state_.linkFocus == ((showAll ? 1 : 0) + savedCount);
    skin::surface(webFocused?skin::ui_atlas::ui_button_primary:skin::ui_atlas::ui_button_secondary,x,webButtonY,w,LINK_ROW_H,webFocused?ACCENT:SURFACE2);
    ::psvitaalive::ui::uiDrawText(&font_, x + 10, webButtonY + 23,
        webFocused ? BG : WHITE, 1.00f, ::psvitaalive::L("WEB_QR_BUTTON"));
    skin::hint(&font_,x+10,webButtonY+47,w-20,webFocused?BG:DIM,.86f,::psvitaalive::L("WEB_QR_SUBTITLE"));
    }
    yOff += WEB_QR_BLOCK_H;

    for (const auto& row : rows) {
        const int ry = y + yOff + row.y;
        if(!visible(ry,row.isSection?LINK_SECTION_H:LINK_ROW_H)) continue;
        if (row.isSection) {
            vita2d_draw_rectangle(x, ry + LINK_SECTION_H - 1, w, 1, BORDER);
            ::psvitaalive::ui::uiDrawText(&font_, x + 4, ry + 24, ACCENT, 1.00f, linkSectionTitle(row.section));
            continue;
        }
        const CatalogLink& l = it.linkDetails[row.detailIndex];
        const bool f = state_.activePanel==UiPanel::Detail && chromeFocusVisible(FocusZone::Catalog) && state_.linkNavigation && state_.linkFocus == (row.focusIndex + focusOff);
        const bool can = actionableLink(l);
        const bool pluginDone = isPluginTypeLink(l) && row.detailIndex >= 0 &&
            static_cast<size_t>(row.detailIndex) < detailPluginInstalled_.size() &&
            detailPluginInstalled_[row.detailIndex];
        skin::surface(f?skin::ui_atlas::ui_button_primary:skin::ui_atlas::ui_button_secondary,x,ry,w,LINK_ROW_H,f?ACCENT:SURFACE2);
        const unsigned mc = f ? BG : (can ? WHITE : TEXT);
        std::string title = l.name.empty() ? l.type : l.name;
        const std::string sizeLabel = formatLinkSizeLabel(l, it);
        // Prefer "Installed" over "Recommended" for plugins already on disk
        const int badgeW = pluginDone ? 136 : (l.recommended ? 170 : 0);
        { const int titleMaxW = std::max(40, w - 20 - badgeW - 8); drawMarqueeText(&font_, x + 10, ry + 23, titleMaxW, mc, 1.00f, title, f,x,viewportTop,x+w,viewportBottom);vita2d_enable_clipping();vita2d_set_clip_rectangle(x,viewportTop,x+w,viewportBottom); }
        std::string meta = linkSectionMetaLabel(row.section);
        if (isPluginTypeLink(l)) {
            using Requirement = CatalogLink::PluginRequirement;
            const char* label = l.pluginRequirement == Requirement::Required
                ? ::psvitaalive::L("PLUGIN_REQUIREMENT_REQUIRED")
                : (l.pluginRequirement == Requirement::Optional
                    ? ::psvitaalive::L("PLUGIN_REQUIREMENT_OPTIONAL")
                    : ::psvitaalive::L("PLUGIN_REQUIREMENT_UNSPECIFIED"));
            // Put requirement first so it remains visible on Vita's narrow link rows.
            meta = std::string(label) + "  •  " + meta;
        }
        if (!sizeLabel.empty()) meta += "  •  " + sizeLabel;
        if (pluginDone)
            meta += std::string("  •  ") + (f ? ::psvitaalive::L("PLUGIN_REINSTALL_META")
                                              : ::psvitaalive::L(::psvitaalive::TextId::MetaInstalled));
        else if (can)
            meta += std::string("  •  ") + (f ? ::psvitaalive::L(::psvitaalive::TextId::MetaXInstall)
                                              : ::psvitaalive::L(::psvitaalive::TextId::MetaX));
        skin::hint(&font_,x+10,ry+47,std::max(1,w-20-badgeW),f?BG:DIM,.86f,
            meta.c_str());
        if (pluginDone) {
            const int bx = x + w - badgeW - 8;
            drawMarqueeText(&font_,bx,ry+23,badgeW-4,f?BG:ACCENT,.86f,::psvitaalive::L(::psvitaalive::TextId::BadgeInstalled),false,x,viewportTop,x+w,viewportBottom);
        } else if (l.recommended) {
            const int bx = x + w - badgeW - 8;
            drawMarqueeText(&font_,bx,ry+23,badgeW-4,f?BG:ACCENT,.86f,::psvitaalive::L(::psvitaalive::TextId::BadgeRecommended),false,x,viewportTop,x+w,viewportBottom);
        }
    }
    heightOut = linkLayoutTotalHeight(rows) + yOff;
}


void FullCatalogScreen::drawDetailContent(const CatalogItem& it, int x, int y, int w, int h) {
    if(w<=36 || h<=DETAIL_HEADER_H+20) { vita2d_disable_clipping(); return; }
    if (detailCrossfade_ < 0.99f) {
        vita2d_draw_rectangle(x, y, w, h, RGBA8(0, 0, 0, static_cast<unsigned>((1.f - detailCrossfade_) * 140)));
    }

    const int cx = x + 18;
    const int cw = w - 36;
    const int top = y + DETAIL_HEADER_H + 10;
    const int bottom = y + h - 10;
    const float scroll = std::max(0.f, visualDetailScroll_);

    auto drawSectionHeader = [&](int sx, int sy, const char* title) {
        if (sy + DETAIL_SECTION_H < top || sy > bottom) return;
        ::psvitaalive::ui::uiDrawText(&font_, sx, sy + 25, ACCENT, 1.00f, title);
        vita2d_draw_rectangle(sx, sy + DETAIL_SECTION_H - 4, std::max(1,cx+cw-sx), 1, BORDER);
        vita2d_draw_rectangle(sx, sy + DETAIL_SECTION_H - 4, 56, 1, ACCENT);
    };

    auto drawBody = [&](int sx, int sy, const std::vector<std::string>& lines) {
        int dy = sy;
        for (const auto& line : lines) {
            if (dy >= top - detailLineHeight() && dy <= bottom + detailLineHeight()) {
                ::psvitaalive::ui::uiDrawText(&font_, sx, dy + detailLineHeight()-7, WHITE, DETAIL_BODY_SCALE, line.c_str());
            }
            dy += detailLineHeight();
        }
        return dy;
    };

    auto drawMetaRow = [&](int sx, int sy, int rowW, const char* label, const std::string& value) {
        if (value.empty()) return sy;
        if (sy >= top - detailMetaHeight() && sy <= bottom + detailMetaHeight()) {
            const int lw = ::psvitaalive::ui::uiTextWidth(&font_, .85f, label);
            const int vx = sx + std::min(rowW/2,std::max(180,lw+20));
            drawMarqueeText(&font_,sx+10,sy+detailMetaHeight()-9,vx-sx-20,TEXT,.85f,label,false,sx,top,sx+rowW,bottom);
            const int pixelWidth = std::max(24, rowW - (vx - sx) - 12);
            drawMarqueeText(&font_, vx, sy + detailMetaHeight()-9, pixelWidth,
                            WHITE, .90f, value, false,
                            sx, top, sx + rowW, bottom);
        }
        return sy + detailMetaHeight();
    };

    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x + 2, top, x + w - 18, bottom);

    int cursor = top - (int)scroll;
    int linksH = 0;
    drawDetailLinks(it, cx, cursor, cw, linksH);
    // Link-row marquee can clear scissor; restore detail body clip.
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x + 2, top, x + w - 18, bottom);
    cursor += linksH;

    auto emitTextSection = [&](const char* title, const std::string& body, bool bullets) {
        if (body.empty()) return;
        const auto& lines = wrapDetailLines(body, cw, bullets);
        if (lines.empty()) return;
        drawSectionHeader(cx, cursor, title);
        cursor += DETAIL_SECTION_H;
        cursor = drawBody(cx + 2, cursor, lines);
        cursor += DETAIL_SECTION_GAP;
    };

    emitTextSection(::psvitaalive::L(::psvitaalive::TextId::SectionDescription), it.description, false);
    emitTextSection(::psvitaalive::L(::psvitaalive::TextId::SectionLongDescription), it.longDescription, false);

    const int sc = std::min(5,static_cast<int>(it.screenshots.size()));
    if(sc>0){
        const int firstRowY=top+detailScreenshotContentOffset(it,w)-static_cast<int>(scroll);
        cursor=firstRowY-DETAIL_SECTION_H;
        drawSectionHeader(cx,cursor,::psvitaalive::L(::psvitaalive::TextId::SectionScreenshots));
        const auto rect=DetailExpandedLayout::preview(x,w,firstRowY);
        if(rect.intersects(top,bottom))drawGallery(it,rect,top,bottom);
        vita2d_enable_clipping();vita2d_set_clip_rectangle(x+2,top,x+w-18,bottom);
        cursor=firstRowY+DetailExpandedLayout::galleryBlock+DETAIL_SECTION_GAP;
    }

    emitTextSection(::psvitaalive::L(::psvitaalive::TextId::SectionRequirements), it.requirements, true);

    std::string installLine;
    {
        const LocalInstallInfo li = queryLocalInstall(it);
        if (li.state == LocalInstallState::Installed || li.state == LocalInstallState::UpdateAvailable || li.state == LocalInstallState::InstalledUnknown) {
            if (li.state == LocalInstallState::UpdateAvailable || li.dataUpdateAvailable)
                installLine = ::psvitaalive::L(::psvitaalive::TextId::InstallStateUpdateAvailable);
            else if (li.state == LocalInstallState::InstalledUnknown)
                installLine = ::psvitaalive::L(::psvitaalive::TextId::InstallStateInstalledUnknown);
            else
                installLine = ::psvitaalive::L(::psvitaalive::TextId::InstallStateInstalled);
            if (!li.installedVersion.empty()) installLine += " (v" + li.installedVersion + ")";
        } else if (!it.titleId.empty()) {
            installLine = ::psvitaalive::L(::psvitaalive::TextId::InstallStateNotInstalled);
        }
    }

    const bool hasInfo = !it.titleId.empty() || !it.version.empty() || !installLine.empty() ||
                         !it.versionDate.empty() || !it.category.empty() || !it.subcategory.empty() ||
                         !it.size.empty() || !it.status.empty();
    if (hasInfo) {
        const int cardTop = cursor;
        int rows = 0;
        if (!it.titleId.empty()) ++rows;
        if (!it.version.empty()) ++rows;
        if (!installLine.empty()) ++rows;
        if (!it.versionDate.empty()) ++rows;
        if (!it.category.empty()) ++rows;
        if (!it.subcategory.empty()) ++rows;
        if (!it.size.empty()) ++rows;
        if (!it.status.empty()) ++rows;
        const int cardH = DETAIL_SECTION_H + 6 + rows * detailMetaHeight() + 10;

        if (cardTop + cardH >= top && cardTop <= bottom) {
skin::surface(skin::ui_atlas::ui_panel,cx,cardTop,cw,cardH,SURFACE2);
        }
        drawSectionHeader(cx + 8, cardTop + 2, ::psvitaalive::L(::psvitaalive::TextId::DetailInformation));
        int my = cardTop + DETAIL_SECTION_H + 4;
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaTitleId), it.titleId);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaVersion), it.version);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaInstall), installLine);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaReleased), it.versionDate);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaCategory), it.category);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaSubcategory), it.subcategory);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaSize), it.size);
        my = drawMetaRow(cx, my, cw, ::psvitaalive::L(::psvitaalive::TextId::MetaStatus), it.status);
        cursor = cardTop + cardH + DETAIL_SECTION_GAP;
    }

    emitTextSection(::psvitaalive::L(::psvitaalive::TextId::SectionChangelog), it.changelog, false);

    vita2d_disable_clipping();

    const int total = detailContentHeight(it, w);
    const int vis = std::max(1, h - DETAIL_HEADER_H - 18);
    const int mx = std::max(0, total - vis);
    if (mx > 0) {
        const int tx = x + w - 8;
        const int ty = y + DETAIL_HEADER_H + 8;
        const int th = h - DETAIL_HEADER_H - 18;
        skin::surface(skin::ui_atlas::ui_scroll_track,tx,ty,3,th,BORDER);
        const int thumb = std::max(20, th * vis / std::max(1, total));
        const int yy = ty + (int)((th - thumb) * (scroll / std::max(1.f, (float)mx)));
        skin::surface(skin::ui_atlas::ui_scroll_thumb,tx,yy,3,thumb,ACCENT);
    }
}



namespace {
std::string communityAverage(double value){
    char fixed[32];
    sceClibSnprintf(fixed,sizeof(fixed),"%.2f",value);
    std::string compact(fixed);
    if(compact.find('.')!=std::string::npos){
        while(!compact.empty()&&compact.back()=='0')compact.pop_back();
        if(!compact.empty()&&compact.back()=='.')compact.pop_back();
    }
    return compact;
}
}
namespace {
constexpr int kDraftCardX=20,kDraftCardY=125,kDraftCardW=920,kDraftCardH=295;
constexpr int kDraftFirstBaseline=192;
int draftLineHeight(){return psvitaalive::ui::community_cards::linePitch(psvitaalive::ui::getUiFontScalePercent());}
int draftVisibleLines(){return 1+(kDraftCardY+kDraftCardH-16-kDraftFirstBaseline)/draftLineHeight();}
constexpr int kDraftButtonsY=440,kDraftButtonsH=48;
namespace stickerGrid=::psvitaalive::ui::sticker_grid;
constexpr int kStickerCommentSize=150;
constexpr int kStickerDraftSize=160;
}

void FullCatalogScreen::clearCommunityDraft(){
    communityCommentDraft_.clear();communityDraftLines_.clear();communityDraftSticker_.clear();
    closeCommunityStickers();
    communityDraftAction_=communityDraftScroll_=0;
    communityDraftPreview_=communityDraftConfirmExit_=communityDraftValid_=false;
}
void FullCatalogScreen::previewCommunityDraft(std::string text){
    if(text.find_first_not_of(" \r\n\t")==std::string::npos)text.clear();
    communityCommentDraft_=std::move(text);
    std::string payload;
    communityDraftValid_=::psvitaalive::accountCommentPayload(
        communityCommentDraft_,!communityDraftSticker_.empty(),payload);
    using namespace ::psvitaalive::ui::community_cards;
    communityDraftLines_=communityCommentDraft_.empty()?std::vector<std::string>{}:
        wrap(communityCommentDraft_,kDraftCardW-64-(communityDraftSticker_.empty()?0:kStickerDraftSize+8),[&](const std::string& line){
        return uiTextWidth(&font_,bodyScale,line.c_str());
    });
    communityDraftAction_=communityDraftScroll_=0;communityDraftConfirmExit_=false;
    communityDraftPreview_=true;
    communityTouch_=communityTouchMoved_=communityTouchOnCards_=false;
}
void FullCatalogScreen::scrollCommunityDraft(int lines){
    const int max=std::max(0,static_cast<int>(communityDraftLines_.size())-draftVisibleLines());
    communityDraftScroll_=std::clamp(communityDraftScroll_+lines,0,max);
}
void FullCatalogScreen::activateCommunityDraftAction(int choice){
    if(communityDraftConfirmExit_){
        if(choice==0){
            communityDraftConfirmExit_=false;communityDraftAction_=0;
            return;
        }
        if(choice==1){clearCommunityDraft();return;}
    }else if(choice==0){editCommunityDraftText();return;}
    else if(choice==1){openCommunityStickers();return;}
    if(choice!=2)return;
    if(!communityDraftSticker_.empty()){
        const auto& manifest=communityStickerCache_.manifest();
        const auto* entry=manifest.get(communityDraftSticker_);
        if(!manifest.enabled||!entry||entry->retired){
            showToast(::psvitaalive::L("COMM_STICKER_UNAVAILABLE"),2400);return;
        }
    }
    if(!communityDraftPreview_||!communityDraftValid_||!community_.betaLinked()||
       queueProtected_||queueVisible_||installProgressActive_||community_.busy()){
        const bool empty=communityCommentDraft_.empty()&&communityDraftSticker_.empty();
        showToast(::psvitaalive::L(communityDraftValid_?"COMM_DRAFT_WAIT":empty?"COMM_DRAFT_ADD_CONTENT":"COMM_DRAFT_INVALID"),2400);
        return;
    }
    // The only write from the draft flow is an explicit Send action.
    if(community_.sendBetaComment(communityCommentDraft_,communityReplyRoot_,communityDraftSticker_)){
        // Also invalidate if the POST result is uncertain or the panel is closed in flight.
        invalidateCommunityRoot();
        communityDraftPreview_=communityDraftConfirmExit_=false;
        communityDraftLines_.clear();
        chromeConfirmAwaitRelease_=true;
    }else{
        showToast(::psvitaalive::L("COMM_BETA_ERROR"),2400);
    }
}
void FullCatalogScreen::handleCommunityDraftInput(uint32_t pressed){
    if(pressed&SCE_CTRL_CIRCLE){
        if(communityCommentDraft_.empty()&&communityDraftSticker_.empty()){clearCommunityDraft();return;}
        communityDraftConfirmExit_=!communityDraftConfirmExit_;
        communityDraftAction_=0;
        return;
    }
    if((pressed&SCE_CTRL_TRIANGLE)&&!communityDraftConfirmExit_&&!communityDraftSticker_.empty()){
        useCommunitySticker(-1);return;
    }
    constexpr int last=2;
    if(pressed&SCE_CTRL_LEFT)communityDraftAction_=std::max(0,communityDraftAction_-1);
    else if(pressed&SCE_CTRL_RIGHT)communityDraftAction_=std::min(last,communityDraftAction_+1);
    else if(pressed&SCE_CTRL_UP)scrollCommunityDraft(-1);
    else if(pressed&SCE_CTRL_DOWN)scrollCommunityDraft(1);
    else if(pressed&SCE_CTRL_CROSS)activateCommunityDraftAction(communityDraftAction_);
}

void FullCatalogScreen::openCommunityStickers(){
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    if(queueProtected_||queueVisible_||installProgressActive_)return;
    const auto lang=LocalizationManager::instance().currentLanguage();
    communityStickerLanguage_=languageCode(lang);
    communityStickerOptions_.clear();
    ::psvitaalive::community_stickers::appendForSelector(communityStickerOptions_,
        communityStickerCache_.manifest(),communityStickerLanguage_);
    communityStickerGeneration_=communityStickerCache_.generation();
    communityStickerCache_.refresh();
    communityStickerPicker_=true;communityStickerFocus_=0;
    communityStickerTarget_=communityStickerOffset_=0;
    if(!communityDraftSticker_.empty()){
        for(std::size_t i=0;i<communityStickerOptions_.size();++i)
            if(communityStickerOptions_[i].id==communityDraftSticker_){
                communityStickerFocus_=static_cast<int>(i);
                communityStickerTarget_=communityStickerOffset_=stickerGrid::reveal(0,communityStickerFocus_,static_cast<int>(communityStickerOptions_.size()));
                break;
            }
    }
    communityTouch_=communityTouchMoved_=communityTouchOnCards_=false;
    chromeConfirmAwaitRelease_=true;
#endif
}
void FullCatalogScreen::closeCommunityStickers(){
    communityStickerPicker_=false;communityStickerFocus_=0;
    communityStickerTarget_=communityStickerOffset_=0;
    communityStickerOptions_.clear();
}
void FullCatalogScreen::releaseCommunityStickerTextures(){
    for(auto& slot:communityStickerTextures_){
        scheduleTextureFree(slot.texture);slot={};
    }
    for(auto& slot:communityStickerAttempts_)slot={};
}
void FullCatalogScreen::useCommunitySticker(int index){
    if(index<0){
        communityDraftSticker_.clear();
    }else{
        const auto& manifest=communityStickerCache_.manifest();
        if(index>=static_cast<int>(communityStickerOptions_.size())||queueProtected_||queueVisible_||installProgressActive_)return;
        const auto* chosen=manifest.get(communityStickerOptions_[index].id);
        if(!manifest.enabled||!chosen||chosen->retired){
            showToast(::psvitaalive::L("COMM_STICKER_UNAVAILABLE"),1800);return;
        }
        communityDraftSticker_=chosen->id;
    }
    closeCommunityStickers();
    previewCommunityDraft(communityCommentDraft_);
    communityDraftAction_=1;
    chromeConfirmAwaitRelease_=true;
}
void FullCatalogScreen::handleCommunityStickerInput(uint32_t pressed){
    if(pressed&SCE_CTRL_CIRCLE){closeCommunityStickers();return;}
    if(pressed&SCE_CTRL_TRIANGLE){if(!communityDraftSticker_.empty())useCommunitySticker(-1);return;}
    if(communityStickerOptions_.empty())return;
    const int count=static_cast<int>(communityStickerOptions_.size());
    const int old=communityStickerFocus_;
    const int horizontal=(pressed&SCE_CTRL_RIGHT)?1:(pressed&SCE_CTRL_LEFT)?-1:0;
    const int vertical=(pressed&SCE_CTRL_DOWN)?1:(pressed&SCE_CTRL_UP)?-1:
        (pressed&SCE_CTRL_RTRIGGER)?stickerGrid::rows:(pressed&SCE_CTRL_LTRIGGER)?-stickerGrid::rows:0;
    if(vertical||horizontal){
        communityStickerFocus_=stickerGrid::move(old,horizontal,vertical,count);
        communityStickerTarget_=stickerGrid::reveal(communityStickerTarget_,communityStickerFocus_,count);
    }else if(pressed&SCE_CTRL_CROSS)useCommunitySticker(old);
}
void FullCatalogScreen::drawCommunityStickerImage(const ::psvitaalive::community_stickers::Entry* item,int x,int y,int size,bool fill){
    if(item)for(auto& slot:communityStickerTextures_)
        if(slot.texture&&slot.url==item->thumbnail){
            slot.lastUse=sceKernelGetProcessTimeWide();
            if(fill&&slot.crop.side){
                const float ratio=static_cast<float>(size)/slot.crop.side;
                vita2d_draw_texture_part_scale(slot.texture,x,y,slot.crop.x,slot.crop.y,
                    slot.crop.side,slot.crop.side,ratio,ratio);
                return;
            }
            const float w=static_cast<float>(vita2d_texture_get_width(slot.texture));
            const float h=static_cast<float>(vita2d_texture_get_height(slot.texture));
            const float ratio=static_cast<float>(size)/std::max(w,h);
            vita2d_draw_texture_scale(slot.texture,x+(size-w*ratio)*.5f,y+(size-h*ratio)*.5f,ratio,ratio);
            return;
        }
    vita2d_draw_rectangle(x,y,size,size,SURFACE2);
    skin::icon(skin::controls_atlas::icon_community_comment,x+size/3,y+size/3,size/3,TEXT,skin::Atlas::Controls);
    if(item&&communityStickerCache_.thumbnailWorkAllowed()){
        const auto now=sceKernelGetProcessTimeWide();
        const bool waiting=std::none_of(communityStickerAttempts_.begin(),communityStickerAttempts_.end(),
            [&](const auto& attempt){return attempt.first==item->thumbnail&&now<attempt.second;});
        if(waiting||communityStickerCache_.thumbnailLoading(item->thumbnail)){
            const int w=size-10, segment=w/3, travel=w-segment;
            const int phase=static_cast<int>((now/9000ULL)%(2*travel));
            const int offset=phase<travel?phase:2*travel-phase;
            skin::surface(skin::ui_atlas::ui_progress_track,x+5,y+size-7,w,5,BORDER);
            skin::surface(skin::ui_atlas::ui_progress_fill,x+5+offset,y+size-7,segment,5,ACCENT);
        }
    }
}
void FullCatalogScreen::tickCommunityStickers(){
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    const bool needed=communityVisible_&&!communityRatings_&&!communityAccountOnly_;
    const bool allowed=needed&&!queueProtected_&&!queueVisible_&&!installProgressActive_&&
        !selfUpdateBusy_.load()&&!catalogLoading_&&!keyboard_.active();
    communityStickerCache_.tick(needed,allowed);
    const auto& manifest=communityStickerCache_.manifest();
    community_.setCommunityStickersEnabled(manifest.enabled);
    if(!needed){
        if(std::any_of(communityStickerTextures_.begin(),communityStickerTextures_.end(),[](const auto& slot){return slot.texture!=nullptr;}))
            releaseCommunityStickerTextures();
        return;
    }
    if(communityStickerPicker_&&communityStickerGeneration_!=communityStickerCache_.generation()){
        ::psvitaalive::community_stickers::appendForSelector(communityStickerOptions_,manifest,communityStickerLanguage_);
        communityStickerGeneration_=communityStickerCache_.generation();
    }
    if(communityStickerPicker_&&!communityTouch_){
        const float delta=communityStickerTarget_-communityStickerOffset_;
        if(std::abs(delta)<.6f)communityStickerOffset_=communityStickerTarget_;
        else communityStickerOffset_+=delta*.23f;
    }
    if(!allowed)return;
    const auto now=sceKernelGetProcessTimeWide();
    ::psvitaalive::community_stickers::Cache::Pixels pixels;
    if(communityStickerCache_.takePixels(pixels)&&pixels.width&&pixels.height&&
       pixels.rgba.size()==static_cast<size_t>(pixels.width)*pixels.height*4){
        auto* tex=vita2d_create_empty_texture(pixels.width,pixels.height);
        if(tex){
            const auto stride=vita2d_texture_get_stride(tex);
            auto* data=static_cast<unsigned char*>(vita2d_texture_get_datap(tex));
            const auto row=static_cast<size_t>(pixels.width)*4;
            if(data&&stride>=row){
                for(unsigned y=0;y<pixels.height;++y)
                    std::memcpy(data+static_cast<size_t>(y)*stride,pixels.rgba.data()+static_cast<size_t>(y)*row,row);
                auto slot=std::min_element(communityStickerTextures_.begin(),communityStickerTextures_.end(),
                    [](const auto& a,const auto& b){return a.lastUse<b.lastUse;});
                scheduleTextureFree(slot->texture);
                *slot={std::move(pixels.url),tex,now,pixels.crop};
                // Successful images can be reloaded immediately from disk after an LRU eviction.
                // Keep the retry delay only for incomplete or failed requests.
                for(auto& attempt:communityStickerAttempts_)if(attempt.first==slot->url)attempt={};
            }else scheduleTextureFree(tex);
        }
    }
    if(now<communityStickerNextUs_)return;
    auto request=[&](const ::psvitaalive::community_stickers::Entry* item){
        if(!item)return false;
        const auto& url=item->thumbnail;
        for(const auto& slot:communityStickerTextures_)if(slot.texture&&slot.url==url)return false;
        for(const auto& slot:communityStickerAttempts_)if(slot.first==url&&now<slot.second)return false;
        if(!communityStickerCache_.requestThumbnail(url))return false;
        communityStickerAttempts_[communityStickerAttemptNext_++%communityStickerAttempts_.size()]={url,now+12000000ULL};
        communityStickerNextUs_=now+80000ULL;
        return true;
    };
    if(communityStickerPicker_){
        const int count=static_cast<int>(communityStickerOptions_.size());
        const auto visible=stickerGrid::visible(communityStickerOffset_,count);
        const int focus=communityStickerFocus_;
        if(focus>=visible.first&&focus<visible.second&&request(&communityStickerOptions_[focus]))return;
        for(int i=visible.first;i<visible.second;++i)
            if(i!=focus&&request(&communityStickerOptions_[i]))break;
    }else if(communityDraftPreview_){
        request(manifest.get(communityDraftSticker_));
    }else{
        const auto& page=communityDisplayPage();
        const int top=static_cast<int>(communityRenderScroll_);
        const int size=community_cards::viewHeight(!communityReplyRoot_.empty());
        if(page.valid)for(unsigned i=0;i<page.size&&i<communityCardsCount_;++i){
            const auto& card=communityCards_[i];
            if(card.stickerId.empty()||card.top+card.height<=top||card.top>=top+size)continue;
            const auto* item=manifest.get(card.stickerId);
            if(!item&&!communityStickerReadRefresh_){
                communityStickerReadRefresh_=true;communityStickerCache_.refresh();break;
            }
            if(request(item))break;
        }
    }
#endif
}

bool FullCatalogScreen::canReuseCommunityRoot()const{
    return communityCachedPage_.valid&&!communityAppId_.empty()&&
        communityCachedAppId_==communityAppId_&&communityCachedBeta_==communityPageAuthenticated_&&
        (!communityCachedBeta_||(community_.betaLinked()&&
            communityCachedSessionRevision_==community_.betaSessionRevision()));
}
void FullCatalogScreen::invalidateCommunityRoot(){
    community_.invalidateCommentCache(communityAppId_);
    if(communityCachedAppId_==communityAppId_){
        communityCachedPage_={};communityCachedAppId_.clear();communityCachedBeta_=false;
        communityCachedSessionRevision_=0;
    }
    communityCachedThisPage_=false;
}
void FullCatalogScreen::resetCommunityComments(){
    clearCommunityDraft();
    community_.clearComments();
    communityCachedThisPage_=false;
    communityPageRequested_=false;communityStageStatsRequested_=false;
    communityReplyRoot_.clear();communityCursor_.clear();communityPageTotal_.reset();
    communityFeed_={};communityRootFeed_={};communityReplaceFeed_=false;
    communityRootAuthor_.clear();communityRootSnippet_.clear();
    communityRow_=communityScroll_=communityRootRow_=communityRootScroll_=0;
    communityRenderScroll_=0;communityFrameUs_=0;communityRenderedRow_=-1;
    communityCards_={};communityCardsCount_=0;communityCardsHeight_=0;communityCardsScale_=0;
}
void FullCatalogScreen::reloadCommunityPage(const std::string& cursor,std::optional<uint32_t> total){
    community_.clearComments();
    communityCachedThisPage_=false;
    communityFeed_={};communityReplaceFeed_=false;
    communityCursor_=cursor;
    communityPageTotal_=total;
    communityPageRequested_=false;
    communityRow_=communityScroll_=0;communityRenderScroll_=0;communityFrameUs_=0;
    communityCardsCount_=0;communityRenderedRow_=-1;
}
void FullCatalogScreen::selectCommunityTab(bool ratings){
    if(communityNoticeView_)return;
    if(communityRatings_==ratings)return;
    communityRatings_=ratings;
    communityFocus_=ratings&&communityBetaMode_?1:0;
    // Keep comment rows, reply context, cursor, scroll and any in-flight read.
}

void FullCatalogScreen::refreshCommunityView(){
    if(queueVisible_||installProgressActive_||community_.busy())return;
    community_.requestManualCatalogRefresh();
    if(!communityRatings_&&(!queueProtected_||canReadCommentsDuringDownload()))
        invalidateCommunityRoot();
    if(queueProtected_){
        if(!communityRatings_&&canReadCommentsDuringDownload()){
            reloadCommunityPage("");
        }
        return;
    }
    if(!communityRatings_){reloadCommunityPage("");return;}
    if(communityBetaMode_&&community_.betaLinked())communityStageStatsRequested_=community_.requestBetaStats(true);
    else community_.refresh();
}
bool FullCatalogScreen::loadMoreCommunityComments(){
    if(queueProtected_||communityRatings_||communityReplaceFeed_||community_.busy()||
       community_.commentRetryPending()||community_.commentStatus()=="COMM_PAGE_ERROR"||
       communityFeed_.next.empty()||communityFeed_.next==communityCursor_||
       (communityBetaMode_&&community_.betaLinked())!=communityPageAuthenticated_)return false;
    communityCursor_=communityFeed_.next;
    communityPageTotal_=communityFeed_.total;
    communityPageRequested_=false;
    return true;
}
void FullCatalogScreen::collectCommunityComments(){
    if(!communityPageRequested_||community_.commentsBusy()||
       community_.commentStatus()!="COMM_PAGE_LIVE")return;
    if(communityReplaceFeed_){
        communityFeed_={};communityCardsCount_=0;communityReplaceFeed_=false;
    }
    communityFeed_.append(community_.comments(),communityCursor_,sceKernelGetProcessTimeWide());
}
void FullCatalogScreen::activateCommunityFooter(int action){
    if(action==0&&communityBetaMode_)composeCommunityComment();
}
const CommunityCommentFeed& FullCatalogScreen::communityDisplayPage()const{
    return communityFeed_;
}
void FullCatalogScreen::measureCommunityCards(const CommunityCommentFeed& page){
    using namespace ::psvitaalive::ui::community_cards;
    if(!page.valid){communityCardsCount_=0;return;}
    const int scale=getUiFontScalePercent();
    if(communityCardsCount_==page.size&&communityCardsScale_==scale)return;
    const unsigned from=communityCardsScale_==scale&&communityCardsCount_<page.size?communityCardsCount_:0;
    communityCards_.resize(page.size);
    const int pitch=linePitch(scale);
    int y=from?communityCards_[from-1].top+communityCards_[from-1].height+gap:0;
    for(unsigned i=from;i<page.size;++i){
        auto& card=communityCards_[i];
        const auto& item=page.items[i];
        card.author=item.author;card.body=item.body;card.stickerId=item.stickerId;
        auto authorWidth=[&](const std::string& v){return ::psvitaalive::ui::uiTextWidth(&font_,authorScale,v.c_str());};
        auto bodyWidth=[&](const std::string& v){return ::psvitaalive::ui::uiTextWidth(&font_,bodyScale,v.c_str());};
        const int dateWidth=::psvitaalive::ui::uiTextWidth(&font_,.92f,"0000-00-00");
        card.authorLines=wrap(card.author,std::max(360,650-dateWidth),authorWidth);
        card.bodyLines=card.body.empty()?std::vector<std::string>{}:wrap(card.body,864,bodyWidth);
        card.top=y;
        card.height=cardHeight(static_cast<int>(card.authorLines.size()),static_cast<int>(card.bodyLines.size()),pitch);
        if(!card.stickerId.empty())card.height+=kStickerCommentSize+12-(card.bodyLines.empty()?pitch:0);
        card.height+=threadRoom(!communityReplyRoot_.empty(),!card.stickerId.empty());
        y+=card.height+gap;
    }
    communityCardsCount_=page.size;communityCardsScale_=scale;
    communityCardsHeight_=std::max(0,y-gap);
    communityRow_=std::clamp(communityRow_,0,std::max(0,static_cast<int>(page.size)-1));
    communityScroll_=limit(communityScroll_,communityCardsHeight_,viewHeight(!communityReplyRoot_.empty()));
}
void FullCatalogScreen::moveCommunityCards(int direction,bool changeSelection){
    using namespace ::psvitaalive::ui::community_cards;
    measureCommunityCards(communityDisplayPage());
    if(!communityCardsCount_)return;
    const auto& current=communityCards_[communityRow_];
    const int visible=viewHeight(!communityReplyRoot_.empty());
    if(!changeSelection){
        communityScroll_=limit(communityScroll_+direction*step,communityCardsHeight_,visible);
        const int mid=communityScroll_+visible/2;
        for(unsigned i=0;i<communityCardsCount_;++i)if(communityCards_[i].top<=mid)
            communityRow_=static_cast<int>(i);
        return;
    }
    if(current.height>visible){
        if(direction>0&&communityScroll_+visible<current.top+current.height){
            communityScroll_=limit(std::min(communityScroll_+step,current.top+current.height-visible),communityCardsHeight_,visible);return;
        }
        if(direction<0&&communityScroll_>current.top){
            communityScroll_=limit(std::max(communityScroll_-step,current.top),communityCardsHeight_,visible);return;
        }
    }
    const int nextRow=std::clamp(communityRow_+direction,0,static_cast<int>(communityCardsCount_)-1);
    if(nextRow==communityRow_)return; // Don't jump back to the start of a tall last card.
    communityRow_=nextRow;
    const auto& next=communityCards_[communityRow_];
    communityScroll_=direction<0&&next.height>visible
        ?limit(next.top+next.height-visible,communityCardsHeight_,visible)
        :reveal(communityScroll_,next.top,next.height,communityCardsHeight_,visible);
}
static bool canOpenCommunityThread(const CommunityCommentFeed& page,int row,bool replies,bool allowEmptyThread){
    return !replies&&page.valid&&row>=0&&static_cast<unsigned>(row)<page.size&&
        (page.items[row].replies||allowEmptyThread);
}

void FullCatalogScreen::activateCommunityComment(){
    const auto& page=communityDisplayPage();
    if(!canOpenCommunityThread(page,communityRow_,!communityReplyRoot_.empty(),
                              !queueProtected_&&communityBetaMode_))return;
    const auto& row=page.items[communityRow_];
    clearCommunityDraft();
    communityReplyRoot_=row.id;
    communityRootAuthor_=row.author;
    const auto firstVisible=row.body.find_first_not_of(" \n\r\t");
    communityRootSnippet_=firstVisible==std::string::npos?std::string{}:row.body.substr(firstVisible,row.body.find('\n',firstVisible)-firstVisible);
    communityRootRow_=communityRow_;communityRootScroll_=communityScroll_;
    communityRootFeed_=std::move(communityFeed_);
    reloadCommunityPage("");
}

std::string FullCatalogScreen::communityNoticeSummary(const ::psvitaalive::reply_notices::Batch& batch){
    const unsigned count=batch.unread();
    auto first=std::find_if(batch.items.begin(),batch.items.end(),[](const auto& row){return !row.opened;});
    if(!count||first==batch.items.end())return {};
    if(count==1&&!batch.more)
        return first->author+" "+::psvitaalive::L("COMM_NOTICE_SINGLE");
    return (batch.more?std::string(::psvitaalive::L("COMM_NOTICE_MORE"))+" ":std::string{})+
        std::to_string(count)+" "+::psvitaalive::L("COMM_NOTICE_MULTIPLE");
}
const ::psvitaalive::reply_notices::Item* FullCatalogScreen::activeCommunityNotice()const{
    const auto& entries=community_.replyHistory();
    if(entries.empty())return nullptr;
    return &entries[std::min<std::size_t>(communityNoticeIndex_,entries.size()-1)].item;
}
void FullCatalogScreen::stepCommunityNotice(int direction){
    const auto& entries=community_.replyHistory();
    if(entries.size()<2)return;
    const int count=static_cast<int>(entries.size());
    const int current=static_cast<int>(std::min<std::size_t>(communityNoticeIndex_,entries.size()-1));
    communityNoticeIndex_=static_cast<unsigned>((current+direction+count)%count);
}
const std::string& FullCatalogScreen::communityNoticeAppLabel(const std::string& id){
    if(communityNoticeLabelKey_!=id||communityNoticeLabelCatalog_!=state_.catalog){
        communityNoticeLabelKey_=id;communityNoticeLabelCatalog_=state_.catalog;
        const auto item=std::find_if(allItems_.begin(),allItems_.end(),[&](const CatalogItem& row){
            return communityCatalogKey(state_.catalog,row.id)==id;
        });
        if(item!=allItems_.end())communityNoticeLabel_=item->name;
        else{
            communityNoticeLabel_=id;
            std::replace(communityNoticeLabel_.begin(),communityNoticeLabel_.end(),'-',' ');
        }
    }
    return communityNoticeLabel_;
}
void FullCatalogScreen::openCommunityNotice(){
    const auto* notice=activeCommunityNotice();
    if(!notice||!community_.betaLinked()||community_.busy()||!communityAccountOnly_||
       queueProtected_||queueVisible_||installProgressActive_||catalogLoading_)return;
    resetCommunityComments();
    communityResumeComments_=communityResumeRatings_=false;
    communityAccountOnly_=communityAccountAutoLink_=communityAccountRefreshProfile_=false;
    communityNoticeView_=communityVisible_=communityBetaMode_=communityPageAuthenticated_=true;
    communityRatings_=false;communityFocus_=0;communityStars_=10;communityRatingEdited_=false;
    communityCommentAction_=-1;
    communityReplyRoot_=notice->comment;
    communityAppId_=notice->app;
    communityName_=notice->app;
    std::replace(communityName_.begin(),communityName_.end(),'-',' ');
    const auto match=std::find_if(allItems_.begin(),allItems_.end(),[&](const CatalogItem& item){
        return communityCatalogKey(state_.catalog,item.id)==communityAppId_;
    });
    if(match!=allItems_.end()){
        communityName_=match->name;
        communityIcon_=match->icon.empty()?match->cover:match->icon;
    }
    communityRootAuthor_=community_.betaActivity().name;
    communityRootSnippet_=::psvitaalive::L("COMM_NOTICE_THREAD");
    communityTouch_=communityTouchMoved_=touchDown_=false;
    chromeConfirmAwaitRelease_=true;
    beginPanelReveal();
}
void FullCatalogScreen::returnFromCommunityNotice(){
    resetCommunityComments();releaseCommunityStickerTextures();
    communityNoticeView_=false;
    communityAccountOnly_=communityVisible_=communityBetaMode_=true;
    communityAccountAutoLink_=communityAccountRefreshProfile_=false;
    communityAccountChoice_=0;communityNoticeFocus_=!community_.replyHistory().empty();
    communityAccountConfirmSignOut_=communityAccountShowingRecovery_=communityAccountConfirmRecovery_=false;
    communityTouch_=communityTouchMoved_=touchDown_=false;
    chromeConfirmAwaitRelease_=true;
    beginPanelReveal();
}
void FullCatalogScreen::openCommunityAccount(bool fromComments){
    if((!fromComments&&!chromeNavigationAvailable())||queueProtected_||queueVisible_||
       installProgressActive_||catalogLoading_||selfUpdateBusy_.load()||isTransitioning()||
       !::psvitaalive::CommunityPreview::accountBetaAvailable())return;
    if(fromComments&&(!communityVisible_||!communityBetaMode_||communityAppId_.empty()))return;
    communityResumeComments_=fromComments;
    communityResumeRatings_=fromComments&&communityRatings_;
    community_.clearBetaRecovery();
    community_.clearComments();
    communityPageRequested_=communityStageStatsRequested_=communityCachedThisPage_=false;
    communityAccountOnly_=communityVisible_=communityBetaMode_=true;
    communityAccountAutoLink_=!community_.betaLinked();
    communityAccountRefreshProfile_=true;
    communityAccountChoice_=0;communityAccountConfirmSignOut_=false;
    communityNoticeFocus_=community_.replyNotices().unread()!=0;communityNoticeIndex_=0;
    if(communityNoticeFocus_){
        const auto& entries=community_.replyHistory();
        const auto first=std::find_if(entries.begin(),entries.end(),[](const auto& e){return !e.item.opened;});
        if(first!=entries.end())communityNoticeIndex_=static_cast<unsigned>(first-entries.begin());
    }
    communityNoticeLabelKey_.clear();
    communityAccountConfirmRecovery_=communityAccountShowingRecovery_=false;
    communityRatings_=false;
    communityTouch_=communityTouchMoved_=touchDown_=false;
    communityScroll_=0;
    chromeConfirmAwaitRelease_=true;
}
void FullCatalogScreen::leaveCommunityAccount(){
    community_.cancelBetaLink();community_.clearBetaRecovery();
    if(communityResumeComments_&&!queueProtected_&&!queueVisible_&&state_.mode==UiMode::SPLIT_DETAIL){
        const int i=selectedIndex();
        if(i>=0&&communityCatalogKey(state_.catalog,catalogView()[i].id)==communityAppId_){
            communityResumeComments_=false;
            communityAccountOnly_=communityAccountAutoLink_=communityAccountRefreshProfile_=false;
            communityAccountConfirmSignOut_=communityAccountConfirmRecovery_=communityAccountShowingRecovery_=false;
            communityRatings_=communityResumeRatings_;communityResumeRatings_=false;
            communityFocus_=communityRatings_?1:0;communityCommentAction_=-1;
            // Cancelling sign-in must not fetch a page that is already visible.
            // A changed session is reconciled separately before reads resume.
            communityPageRequested_=communityFeed_.valid&&communityFeed_.lastCursor==communityCursor_;
            communityStageStatsRequested_=communityCachedThisPage_=false;
            communityTouch_=communityTouchMoved_=touchDown_=false;chromeConfirmAwaitRelease_=true;
            return;
        }
    }
    closeCommunity();
}
void FullCatalogScreen::composeCommunityComment(){
    if(!communityVisible_||!communityBetaMode_||communityRatings_||queueProtected_||
       queueVisible_||installProgressActive_||community_.betaCommentSending())return;
    if(!community_.betaLinked()){openCommunityAccount(true);return;}
    previewCommunityDraft(communityCommentDraft_);
    chromeConfirmAwaitRelease_=true;
}
void FullCatalogScreen::editCommunityDraftText(){
    if(!communityDraftPreview_||!community_.betaLinked()||queueProtected_||
       queueVisible_||installProgressActive_||community_.betaCommentSending())return;
    if(!community_.busy()&&keyboard_.open(communityCommentDraft_,::psvitaalive::L("COMM_DRAFT_COMPOSE"),::psvitaalive::betaCommentMaxCharacters,false,true))
        feedbackKeyboardField_=6;
}
void FullCatalogScreen::selectCommunityAccountAction(int choice){
    if(community_.betaLinked()){
        if(communityAccountShowingRecovery_){
            if(!community_.busy()){
                community_.clearBetaRecovery();communityAccountShowingRecovery_=false;communityAccountChoice_=0;
            }
            return;
        }
        if(communityAccountConfirmRecovery_||communityAccountConfirmSignOut_){
            if(choice==0){
                communityAccountConfirmRecovery_=communityAccountConfirmSignOut_=false;communityAccountChoice_=0;
            }else if(!community_.busy()){
                if(communityAccountConfirmRecovery_){
                    if(!community_.rotateBetaRecovery())return;
                    communityAccountShowingRecovery_=true;
                }else if(!community_.betaLogout())return;
                communityAccountConfirmRecovery_=communityAccountConfirmSignOut_=false;communityAccountChoice_=0;
            }
        }else if(choice==0){
            if(!community_.busy())leaveCommunityAccount();
        }else if(!community_.busy()){
            if(choice==1)communityAccountConfirmRecovery_=true;
            else communityAccountConfirmSignOut_=true;
            communityAccountChoice_=0;
        }
    }else if(community_.betaRestoring()){
        if(!community_.busy())community_.requestBetaActivity();
    }else if(!communityAccountAutoLink_&&!community_.busy()&&!community_.betaPairing()){
        community_.beginBetaLink();
    }
}
void FullCatalogScreen::openCommunity(bool ratings){
    if(queueVisible_||installProgressActive_||catalogLoading_||selfUpdateBusy_.load())return;
    const int i=selectedIndex();if(i<0)return;
    const auto key=communityCatalogKey(state_.catalog,catalogView()[i].id);if(key.empty())return;
    exitLinkNavigation();gallery_.focused=false;state_.detailScroll=0;
    resetCommunityComments();communityBetaMode_=false;
    communityVisible_=true;communityRatings_=ratings;communityFocus_=0;communityStars_=10;communityRatingEdited_=false;
    communityName_=catalogView()[i].name;communityAppId_=key;
    communityBetaMode_=::psvitaalive::CommunityPreview::accountBetaAvailable();
    communityPageAuthenticated_=communityBetaMode_&&community_.betaLinked();
    if(canReuseCommunityRoot()){
        community_.restoreComments(communityCachedPage_);
        communityPageRequested_=communityCachedThisPage_=true;
        collectCommunityComments();
    }
    // The per-account cache restores previously read stats without a GET.
    // Triangle bypasses the cache explicitly in refreshCommunityView().
    communityStageStatsRequested_=communityPageAuthenticated_&&community_.betaStatsFor(key).valid;
    if(communityBetaMode_&&ratings)communityFocus_=1;
    // The first rendered card owns focus; composing stays usable as a
    // temporary default while the initial page is loading or empty.
    communityCommentAction_=-1;
    communityIcon_=catalogView()[i].icon.empty()?catalogView()[i].cover:catalogView()[i].icon;
    communityTouch_=communityTouchMoved_=false;touchDown_=false;communityHeaderFocus_=false;
    chromeConfirmAwaitRelease_=true;
    beginPanelReveal();
}
void FullCatalogScreen::closeCommunity(){
    communityNoticeView_=communityNoticeFocus_=false;
    if(communityBetaMode_)community_.cancelBetaLink();
    community_.clearBetaRecovery();communityResumeComments_=communityResumeRatings_=false;communityCommentAction_=-1;
    communityAccountConfirmRecovery_=communityAccountShowingRecovery_=false;
    communityAccountOnly_=communityAccountAutoLink_=communityAccountRefreshProfile_=false;
    communityAccountChoice_=0;communityAccountConfirmSignOut_=false;
    resetCommunityComments();communityBetaMode_=false;
    releaseCommunityStickerTextures();
    communityVisible_=false;communityTouch_=communityTouchMoved_=false;
    const int item=selectedIndex();
    communityHeaderFocus_=state_.mode==UiMode::SPLIT_DETAIL&&state_.activePanel==UiPanel::Detail&&
        item>=0&&!communityCatalogKey(state_.catalog,catalogView()[item].id).empty();
    communityHeldDirections_=0;communityRepeatAtUs_=0;
    touchDown_=touchMoved_=false;galleryGestureBlocked_=true;
    std::string().swap(communityName_);std::string().swap(communityAppId_);std::string().swap(communityIcon_);
    chromeConfirmAwaitRelease_=true;
}
bool FullCatalogScreen::canReadCommentsDuringDownload() const {
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    using I=::psvitaalive::InstallStatus::State;
    return queueProtected_&&queueSession_&&!queueSession_->cancelRequested()&&
        queueStatus_.state==I::Downloading&&queueStatus_.stage=="Downloading"&&
        !queueStatus_.zipRecoveryAvailable&&!queuePauseTransition_&&!queueGlobalPaused_&&
        !queueWaitingSpace_&&!queueVisible_&&!gProtectionActive&&!installProgressActive_&&
        !catalogLoading_&&!selfUpdateBusy_.load()&&!isTransitioning();
#else
    return false;
#endif
}

void FullCatalogScreen::tickCommunity(){
    tickCommunityStickers();
    bool receiptAllowed=false,queuedReceiptAllowed=false;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
    if(betaDownloadTrialAck_){
        const auto ack=community_.takeBetaDownloadTrialAck();
        if(!ack.empty())betaDownloadTrialAck_(ack);
    }
    if(betaDownloadTrialEnable_)betaDownloadTrialEnable_(community_.betaLinked());
    receiptAllowed=!queueProtected_&&!installProgressActive_&&
        !catalogLoading_&&!selfUpdateBusy_.load()&&!isTransitioning()&&(!queueVisible_||queueReport_);
    if(receiptAllowed&&!queueVisible_){
        community_.loadBetaSession();
        if(community_.betaRestoring()&&community_.betaMessage()!="COMM_ACCOUNT_ACTIVITY_ERROR")
            community_.requestBetaActivity();
    }
    using InstallPhase=::psvitaalive::InstallStatus::State;
    queuedReceiptAllowed=queueProtected_&&queueSession_&&!queueSession_->cancelRequested()&&
        queueStatus_.state==InstallPhase::Downloading&&queueStatus_.stage=="Downloading"&&
        !queueStatus_.zipRecoveryAvailable&&!queuePauseTransition_&&!queueGlobalPaused_&&
        !queueWaitingSpace_&&!gProtectionActive&&!installProgressActive_&&
        !catalogLoading_&&!selfUpdateBusy_.load()&&!isTransitioning();
    if((receiptAllowed||queuedReceiptAllowed)&&community_.betaLinked()&&betaDownloadTrialPeek_){
        const auto event=betaDownloadTrialPeek_();
        if(!event.eventId.empty())community_.sendBetaDownloadTrial(event.eventId,event.appId);
    }
#endif
    if(communityAccountOnly_){
        const bool allowed=!queueProtected_&&!queueVisible_&&!installProgressActive_&&
            !catalogLoading_&&!selfUpdateBusy_.load()&&!isTransitioning();
        if(allowed){
            // Account jobs have no app target and never issue a catalog read.
            const bool wasLinked=community_.betaLinked();
            community_.tick("",true,false,receiptAllowed);
            if(wasLinked&&!community_.betaLinked()){
                communityAccountAutoLink_=communityAccountRefreshProfile_=true;
                communityAccountChoice_=0;communityAccountConfirmSignOut_=false;
                communityAccountConfirmRecovery_=communityAccountShowingRecovery_=false;
                community_.clearBetaRecovery();
            }
            community_.loadBetaSession();
            if(communityAccountRefreshProfile_&&(community_.betaLinked()||community_.betaRestoring())&&
               community_.requestBetaActivity())communityAccountRefreshProfile_=false;
            // Wait for any prior read to exit and arm only one request for
            // this visit. Failure or expiry requires an explicit retry.
            if(communityAccountAutoLink_&&!community_.betaRestoring()&&
               (community_.betaLinked()||community_.betaPairing()||community_.beginBetaLink()))
                communityAccountAutoLink_=false;
            community_.pollBetaLink();
            return;
        }
        closeCommunity();
    }
    if(communityVisible_&&(queueVisible_||installProgressActive_||catalogLoading_||
       (communityNoticeView_?!community_.betaLinked():state_.mode!=UiMode::SPLIT_DETAIL)))closeCommunity();
    const int i=selectedIndex();
    const std::string id=communityNoticeView_?communityAppId_:
        state_.mode==UiMode::SPLIT_DETAIL&&i>=0?
        communityCatalogKey(state_.catalog,catalogView()[i].id):std::string{};
    const bool selected=!id.empty();
    if(communityVisible_&&id!=communityAppId_)closeCommunity();
    if(!selected)communityHeaderFocus_=false;
    const bool allowed=selected&&!queueProtected_&&!queueVisible_&&!installProgressActive_&&!catalogLoading_&&!selfUpdateBusy_.load()&&!isTransitioning();
    const bool submittingComment=communityVisible_&&communityBetaMode_&&!communityRatings_&&
        community_.betaCommentSending();
    const bool rankingWanted=isRankOrder(pendingCatalogOrder_);
    const bool snapshotAllowed=CommunityPreview::accountBetaAvailable()&&receiptAllowed&&!queueVisible_&&
        (state_.mode==UiMode::FULL_CATALOG||state_.mode==UiMode::SPLIT_DETAIL);
    const bool snapshotIdle=snapshotAllowed&&state_.mode==UiMode::FULL_CATALOG&&chromeNavigationAvailable()&&
        !touchDown_&&!verticalNavHeld_&&catalogSwitchCooldownFrames_==0;
    const bool canReadQueue=selected&&communityVisible_&&
        !communityDraftPreview_&&canReadCommentsDuringDownload();
    const bool anonymousRatings=communityVisible_&&communityRatings_&&
        !(communityBetaMode_&&community_.betaLinked());
    // Keep the startup snapshot running across grid/detail navigation, but
    // Community's own reads come first. A requested summary can then complete
    // without making the user close the panel.
    const bool summaryAllowed=snapshotAllowed&&(!communityVisible_||community_.catalogRefreshInCommunity());
    community_.tick(id,allowed,!communityNoticeView_,receiptAllowed||queuedReceiptAllowed,
        summaryAllowed,canReadQueue,anonymousRatings);
    if(communityNoticeSessionRevision_!=community_.betaSessionRevision()){
        communityNoticeSessionRevision_=community_.betaSessionRevision();
        communityNoticeAnnounced_=false;
    }
    if(!communityNoticeAnnounced_&&receiptAllowed&&!communityVisible_&&community_.betaLinked()&&
       community_.replyNotices().unread()){
        communityNoticeAnnounced_=true;
        showToast(communityNoticeSummary(community_.replyNotices()),4200);
    }
    if(communityNoticeView_&&communityPageRequested_&&!community_.busy()&&
       community_.comments().valid&&community_.commentStatus()=="COMM_PAGE_LIVE")
        community_.acknowledgeReplyNotice(communityReplyRoot_);

    if(rankingWanted&&!snapshotAllowed&&state_.mode!=UiMode::FULL_CATALOG){
        pendingCatalogOrder_=CatalogOrder::Default;catalogRankingRequested_=false;
    }
    if(!communityVisible_&&summaryAllowed&&community_.catalogRefreshReady()&&
       (snapshotIdle||allowed))community_.requestCatalogRanking();
    if(snapshotIdle){
        if(rankingWanted&&community_.catalogRankingAvailable()){
            if(catalogRankOrderAvailable(pendingCatalogOrder_,true,community_.hasCatalogSummary(),state_.catalog==CatalogType::Homebrew))
                applyCatalogOrder(pendingCatalogOrder_);
            else showToast(::psvitaalive::L("FILTER_ORDER_UNAVAILABLE"),2600);
            pendingCatalogOrder_=CatalogOrder::Default;catalogRankingRequested_=false;
        }else if(rankingWanted&&catalogRankingRequested_&&community_.catalogRankingFailed()){
            pendingCatalogOrder_=CatalogOrder::Default;catalogRankingRequested_=false;
            showToast(::psvitaalive::L("FILTER_ORDER_UNAVAILABLE"),2600);
        }else if(rankingWanted&&!catalogRankingRequested_&&!community_.busy()){
            catalogRankingRequested_=community_.requestCatalogRanking();
            if(!catalogRankingRequested_){
                pendingCatalogOrder_=CatalogOrder::Default;
                showToast(::psvitaalive::L("FILTER_ORDER_UNAVAILABLE"),2600);
            }
        }else if(!rankingWanted&&community_.automaticCatalogSnapshotReady()){
            community_.requestCatalogRanking();
        }
    }
    if(queueProtected_&&communityVisible_&&!canReadQueue&&!community_.comments().valid){
        // Arm only a suspended initial read, not a page already on screen.
        communityPageRequested_=false;
    }
    if(communityCachedBeta_&&(!community_.betaLinked()||
        communityCachedSessionRevision_!=community_.betaSessionRevision())){
        communityCachedPage_={};communityCachedAppId_.clear();communityCachedBeta_=false;
        communityCachedSessionRevision_=0;
    }
    if(canReadQueue&&!communityRatings_){
        if((communityBetaMode_&&community_.betaLinked())!=communityPageAuthenticated_){
            // Never keep a signed-in feed on screen after losing its session.
            reloadCommunityPage("");
            communityRootFeed_={};
            communityReplyRoot_.clear();communityRootAuthor_.clear();communityRootSnippet_.clear();
            communityPageAuthenticated_=communityBetaMode_&&community_.betaLinked();
        }else collectCommunityComments();
        // A release Accounts GET is anonymous, bounded to four comments and
        // never scheduled when the panel is closed or the queue is finalizing.
        if(communityCursor_.empty()&&!communityPageRequested_&&!community_.busy()){
            const auto now=sceKernelGetProcessTimeWide();
            if(now>=communityQueueReadAfter_){
                communityQueueReadAfter_=now+2000000ULL;
                const bool replies=!communityReplyRoot_.empty();
                communityPageRequested_=true; // No automatic network retries during a transfer.
                community_.requestComments(replies?communityReplyRoot_:communityAppId_,replies,communityCursor_,false,true);
            }
        }
        return;
    }
    if(!allowed||!communityVisible_)return;
    if(communityBetaMode_){
        community_.loadBetaSession();
        if(community_.betaRestoring()&&community_.betaMessage()!="COMM_ACCOUNT_ACTIVITY_ERROR")
            community_.requestBetaActivity();
        if(submittingComment&&community_.betaMessage()=="COMM_COMMENT_PUBLISHED"){
            if(communityReplyRoot_.empty()){communityRow_=communityScroll_=0;communityRenderScroll_=0;}
            // Refresh the detail count once after the confirmed local post.
            if(!community_.commentCountConfirmed())
                communityStageStatsRequested_=community_.requestBetaStats(true);
        }
        if(community_.takeBetaPosted()&&community_.betaMessage()=="COMM_COMMENT_REFRESH"){
            clearCommunityDraft();
            if(community_.takeReplyPosted()&&!communityReplyRoot_.empty()){
                for(auto& root:communityRootFeed_.items){
                    if(root.id==communityReplyRoot_&&root.replies<UINT32_MAX){++root.replies;break;}
                }
            }
            communityReplaceFeed_=true;
            communityCursor_.clear();communityPageTotal_.reset();
            communityPageRequested_=false;
        }
        // Only reconcile with a fresh GET. The draft remains available and the POST is never replayed.
        if(community_.takeBetaCommentCheck(communityAppId_,communityReplyRoot_)){
            if(!communityReplyRoot_.empty())communityRootFeed_={};
            communityReplaceFeed_=true;
            communityCursor_.clear();communityPageTotal_.reset();
            communityPageRequested_=false;
        }
    }
    const bool authenticated=communityBetaMode_&&community_.betaLinked();
    if(communityPageAuthenticated_!=authenticated){
        communityPageAuthenticated_=authenticated;
        communityStageStatsRequested_=false;
        // Public and account readers can use different cursor namespaces.
        // Keep the current view but never pass a cursor across that boundary.
        reloadCommunityPage("");
        communityRootFeed_={};
        communityRootRow_=communityRootScroll_=0;
        // A public reply thread is readable without a session. Only the
        // draft and unpublished state belong to the signed-in account.
        if(!authenticated)clearCommunityDraft();
    }
    collectCommunityComments();
    if(!communityCachedThisPage_&&communityPageRequested_&&!community_.busy()&&
       !communityRatings_&&communityReplyRoot_.empty()&&communityCursor_.empty()&&
       community_.id()==communityAppId_&&community_.comments().valid&&
       community_.commentStatus()=="COMM_PAGE_LIVE"){
        communityCachedPage_=community_.comments();
        communityCachedAppId_=communityAppId_;communityCachedBeta_=authenticated;
        communityCachedSessionRevision_=community_.betaSessionRevision();
        communityCachedThisPage_=true;
    }
    if(community_.busy())return;
    if(!communityRatings_&&!communityDraftPreview_&&!communityStickerPicker_&&
       !keyboard_.active()&&communityPageRequested_&&community_.commentRetryPending()){
        community_.retryCommentRead(sceKernelGetProcessTimeWide(),authenticated);
        return;
    }
    if(authenticated){
        const auto& rating=community_.betaStatsFor(communityAppId_);
        if(communityRatings_&&!communityRatingEdited_&&rating.valid&&rating.myRatingTicks)
            communityStars_=static_cast<int>(rating.myRatingTicks);
        if(!communityRatings_&&!communityPageRequested_){
            const bool replies=!communityReplyRoot_.empty();
            const auto& message=community_.betaMessage();
            const bool keepPage=message=="COMM_COMMENT_REFRESH"||message=="COMM_COMMENT_CHECKING";
            communityPageRequested_=community_.requestBetaComments(replies?communityReplyRoot_:communityAppId_,
                replies,communityCursor_,keepPage,false,communityPageTotal_);
            if(!communityPageRequested_&&(keepPage||community_.commentStatus()=="COMM_PAGE_ERROR"))
                communityPageRequested_=true; // No frame-by-frame worker launch after a hard failure.
        }else if(communityRatings_&&!communityStageStatsRequested_){
            communityStageStatsRequested_=community_.requestBetaStats();
        }
    }else if(!communityRatings_&&!communityPageRequested_){
        const bool replies=!communityReplyRoot_.empty();
        communityPageRequested_=community_.requestComments(replies?communityReplyRoot_:communityAppId_,
            replies,communityCursor_,false,false,false,communityPageTotal_);
        if(!communityPageRequested_&&community_.commentStatus()=="COMM_PAGE_ERROR")communityPageRequested_=true;
    }
    // After the visible page/histogram has had first use of the worker,
    // flush one coalesced summary while this view remains open.
    if(summaryAllowed&&community_.catalogRefreshReady()&&
       !community_.betaCommentSending()&&!community_.betaRatingSending()&&
       !communityDraftPreview_&&!communityStickerPicker_&&!keyboard_.active())
        community_.requestCatalogRanking();
}
void FullCatalogScreen::handleCommunityInput(uint32_t pressed){
    if(communityAccountOnly_){
        const int maxChoice=communityAccountShowingRecovery_?0:
            (communityAccountConfirmRecovery_||communityAccountConfirmSignOut_)?1:2;
        if(pressed&SCE_CTRL_CIRCLE){
            if(communityAccountConfirmSignOut_||communityAccountConfirmRecovery_||communityAccountShowingRecovery_)
                selectCommunityAccountAction(0);
            else leaveCommunityAccount();
        }else if(community_.betaLinked()&&activeCommunityNotice()&&
                 !communityAccountShowingRecovery_&&!communityAccountConfirmRecovery_&&
                 !communityAccountConfirmSignOut_&&(pressed&SCE_CTRL_UP)){
            communityNoticeFocus_=true;
        }else if(pressed&SCE_CTRL_DOWN){
            communityNoticeFocus_=false;
        }else if((pressed&SCE_CTRL_LEFT)&&community_.betaLinked()){
            if(communityNoticeFocus_)stepCommunityNotice(-1);
            else communityAccountChoice_=std::max(0,communityAccountChoice_-1);
        }else if((pressed&SCE_CTRL_RIGHT)&&community_.betaLinked()){
            if(communityNoticeFocus_)stepCommunityNotice(1);
            else communityAccountChoice_=std::min(maxChoice,communityAccountChoice_+1);
        }else if(pressed&SCE_CTRL_CROSS){
            if(communityNoticeFocus_&&activeCommunityNotice())openCommunityNotice();
            else selectCommunityAccountAction(communityAccountChoice_);
        }
        return;
    }
    if(communityStickerPicker_){handleCommunityStickerInput(pressed);return;}
    if(communityDraftPreview_){handleCommunityDraftInput(pressed);return;}
    if(communityBetaMode_&&(community_.betaCommentSending()||community_.betaRatingSending())){
        if(pressed&SCE_CTRL_CIRCLE){closeCommunity();beginPanelReveal();}
        return;
    }
    if(pressed&SCE_CTRL_CIRCLE){
        if(communityNoticeView_){returnFromCommunityNotice();return;}
        if(!communityRatings_&&!communityReplyRoot_.empty()){
            clearCommunityDraft();
            communityReplyRoot_.clear();communityRootAuthor_.clear();communityRootSnippet_.clear();
            reloadCommunityPage(communityRootFeed_.lastCursor,communityRootFeed_.total);
            communityFeed_=std::move(communityRootFeed_);
            communityPageRequested_=communityFeed_.valid;
            communityRow_=communityRootRow_;
            communityScroll_=communityRootScroll_;communityRenderScroll_=static_cast<float>(communityRootScroll_);
        }else{closeCommunity();beginPanelReveal();}
        return;
    }
    if(pressed&SCE_CTRL_TRIANGLE){refreshCommunityView();return;}
    if(queueProtected_){
        if(pressed&SCE_CTRL_LTRIGGER)selectCommunityTab(false);
        else if(pressed&SCE_CTRL_RTRIGGER)selectCommunityTab(true);
        else if(!communityRatings_){
            if(pressed&SCE_CTRL_UP)moveCommunityCards(-1,true);
            else if(pressed&SCE_CTRL_DOWN)moveCommunityCards(1,true);
            else if(pressed&SCE_CTRL_CROSS&&canReadCommentsDuringDownload())activateCommunityComment();
        }
        return; // No account actions, composition, writes or pagination during download.
    }
    // Shoulder shortcuts are local to this modal and consume the frame.
    const auto shoulders=pressed&(SCE_CTRL_LTRIGGER|SCE_CTRL_RTRIGGER);
    if(shoulders){
        if(communityNoticeView_)return;
        if(shoulders==SCE_CTRL_LTRIGGER)selectCommunityTab(false);
        else if(shoulders==SCE_CTRL_RTRIGGER)selectCommunityTab(true);
        return;
    }
    if(!communityRatings_){
        const auto& page=communityDisplayPage();
        const bool haveCards=page.valid&&page.size;
        const int first=communityBetaMode_?0:-1;
        if(!haveCards&&communityCommentAction_<0){
            // Keep compose transient while the first cards are loading.
            if((pressed&SCE_CTRL_CROSS)&&first>=0)activateCommunityFooter(first);
            return;
        }
        if(communityCommentAction_>=0){
            if((pressed&SCE_CTRL_UP)&&haveCards)communityCommentAction_=-1;
            else if(pressed&SCE_CTRL_CROSS)activateCommunityFooter(first);
            return;
        }
        if(pressed&SCE_CTRL_RIGHT){communityCommentAction_=first;return;}
        if(pressed&SCE_CTRL_DOWN){
            const int row=communityRow_,scroll=communityScroll_;
            moveCommunityCards(1,true);
            if(row==communityRow_&&scroll==communityScroll_){
                if(loadMoreCommunityComments()||!page.next.empty())return;
                communityCommentAction_=first;
            }
            return;
        }
        if(pressed&SCE_CTRL_UP)moveCommunityCards(-1,true);
        if(pressed&SCE_CTRL_LEFT)moveCommunityCards(-1,false);
        if(pressed&SCE_CTRL_CROSS)activateCommunityComment();
        return;
    }
    if(communityBetaMode_){
        if(pressed&(SCE_CTRL_UP|SCE_CTRL_DOWN))communityFocus_=1;
        if(community_.betaLinked()&&(pressed&(SCE_CTRL_LEFT|SCE_CTRL_RIGHT))){
            communityFocus_=1;communityRatingEdited_=true;
            communityStars_=std::clamp(communityStars_+((pressed&SCE_CTRL_RIGHT)?1:-1),1,10);
        }
        if(pressed&SCE_CTRL_CROSS){
            if(!community_.betaLinked())openCommunityAccount(true);
            else if(!queueProtected_&&!installProgressActive_&&!community_.busy())
                community_.sendBetaRating(communityStars_);
        }
        return;
    }
}
void FullCatalogScreen::handleCommunityTouch(const SceTouchData& td){
    if(td.reportNum>0){
        const int x=td.report[0].x*SCREEN_W/1920,y=td.report[0].y*SCREEN_H/1088;
        using namespace ::psvitaalive::ui::community_cards;
        if(!communityTouch_){
            communityTouch_=true;communityTouchMoved_=false;communityTouchX_=x;communityTouchY_=communityTouchLastY_=y;
            communityTouchOnCards_=!communityDraftPreview_&&!communityAccountOnly_&&!communityRatings_&&y>=viewTop(!communityReplyRoot_.empty())&&y<bottom;
            if(communityStickerPicker_&&y>=stickerGrid::top&&y<stickerGrid::bottom)
                communityStickerTarget_=communityStickerOffset_;
            if(communityTouchOnCards_)communityScroll_=static_cast<int>(std::lround(communityRenderScroll_));
        }else{
            const bool moved=std::abs(x-communityTouchX_)>14||std::abs(y-communityTouchY_)>14;
            if(communityStickerPicker_&&communityTouchY_>=stickerGrid::top&&communityTouchY_<stickerGrid::bottom&&
               (moved||communityTouchMoved_)){
                const int count=static_cast<int>(communityStickerOptions_.size());
                communityStickerOffset_=communityStickerTarget_=std::clamp(communityStickerOffset_+
                    static_cast<float>(communityTouchLastY_-y),0.f,stickerGrid::maxScroll(count));
                const auto shown=stickerGrid::visible(communityStickerOffset_,count);
                if(count&& (communityStickerFocus_<shown.first||communityStickerFocus_>=shown.second))
                    communityStickerFocus_=std::clamp((shown.first/stickerGrid::columns+(shown.second-shown.first>stickerGrid::columns?1:0))*
                        stickerGrid::columns+communityStickerFocus_%stickerGrid::columns,0,count-1);
                communityTouchLastY_=y;communityTouchMoved_=true;
                return;
            }
            if(communityDraftPreview_&&!communityStickerPicker_&&communityTouchY_>=kDraftCardY&&communityTouchY_<kDraftCardY+kDraftCardH&&
               (moved||communityTouchMoved_)){
                const int drag=communityTouchLastY_-y;
                if(std::abs(drag)>=draftLineHeight()){
                    scrollCommunityDraft(drag/draftLineHeight());
                    communityTouchLastY_=y;
                }
                communityTouchMoved_=true;
                return;
            }
            if(communityTouchOnCards_&&(moved||communityTouchMoved_)){
                measureCommunityCards(communityDisplayPage());
                const int visible=viewHeight(!communityReplyRoot_.empty());
                const int drag=communityTouchLastY_-y;
                communityScroll_=limit(communityScroll_+drag,communityCardsHeight_,visible);
                if(drag>0&&communityScroll_+visible>=communityCardsHeight_)loadMoreCommunityComments();
                communityRenderScroll_=static_cast<float>(communityScroll_);communityCommentAction_=-1;
                const int mid=communityScroll_+visible/2;
                for(unsigned i=0;i<communityCardsCount_;++i)if(communityCards_[i].top<=mid)
                    communityRow_=static_cast<int>(i);
            }
            communityTouchMoved_=communityTouchMoved_||moved;communityTouchLastY_=y;
        }
        return;
    }
    if(!communityTouch_)return;communityTouch_=false;
    if(communityTouchMoved_){communityTouchMoved_=false;return;}
    const int x=communityTouchX_,y=communityTouchY_;
    if(y>=497&&y<537&&x>=796&&x<948){handleCommunityInput(SCE_CTRL_CIRCLE);return;}
    if(communityStickerPicker_){
        const int index=stickerGrid::hit(x,y,communityStickerOffset_,static_cast<int>(communityStickerOptions_.size()));
        if(index>=0)useCommunitySticker(index);
        return;
    }
    if(communityDraftPreview_){
        if(!communityDraftConfirmExit_&&!communityDraftSticker_.empty()&&y>=497&&y<537&&x>=470&&x<770){
            useCommunitySticker(-1);return;
        }
        if(y>=kDraftButtonsY&&y<kDraftButtonsY+kDraftButtonsH){
            constexpr int columns=3;
            const int stride=(SCREEN_W-32)/columns;
            const int local=x-16;
            if(local>=0&&local<columns*stride&&local%stride<stride-8){
                communityDraftAction_=local/stride;
                activateCommunityDraftAction(communityDraftAction_);
            }
        }else if(!communityDraftConfirmExit_&&x>=kDraftCardX&&x<kDraftCardX+kDraftCardW&&
                 y>=kDraftCardY&&y<kDraftCardY+kDraftCardH){
            communityDraftAction_=0;activateCommunityDraftAction(0);
        }
        return;
    }

    if(!communityAccountOnly_&&(!queueProtected_||(!communityRatings_&&canReadCommentsDuringDownload()))&&
       y>=497&&y<537&&x>=622&&x<790){refreshCommunityView();return;}
    if(communityAccountOnly_){
        if(y>=320&&y<397&&x>=30&&x<925&&activeCommunityNotice()&&
           !communityAccountShowingRecovery_&&!communityAccountConfirmRecovery_&&!communityAccountConfirmSignOut_){
            communityNoticeFocus_=true;
            const auto& items=community_.replyNotices().items;
            const bool several=std::count_if(items.begin(),items.end(),[](const auto& item){return !item.opened;})>1;
            if(several&&x>=821&&x<870)stepCommunityNotice(-1);
            else if(several&&x>=870)stepCommunityNotice(1);
            else openCommunityNotice();
            return;
        }
        if(y>=440&&y<488&&x>=12&&x<948){
            communityNoticeFocus_=false;
            const int choice=!community_.betaLinked()||communityAccountShowingRecovery_?0:
                (communityAccountConfirmRecovery_||communityAccountConfirmSignOut_)?(x>=480?1:0):
                (x>=641?2:x>=323?1:0);
            communityAccountChoice_=choice;
            selectCommunityAccountAction(choice);
        }
        return;
    }
    const int communityTab=::psvitaalive::ui::community_cards::hitTab(x,y);
    if(queueProtected_){
        if(communityTab>=0){selectCommunityTab(communityTab==1);return;}
        if(communityRatings_||!canReadCommentsDuringDownload())return;
        if(y>=::psvitaalive::ui::community_cards::bottom)return;
    }
    if(communityBetaMode_&&(community_.betaCommentSending()||community_.betaRatingSending()))return;
    if(communityTab>=0){selectCommunityTab(communityTab==1);return;}
    if(!communityRatings_){
        const auto& page=communityDisplayPage();
        using namespace ::psvitaalive::ui::community_cards;
        const int listTop=viewTop(!communityReplyRoot_.empty());
        if(y>=listTop&&y<bottom){
            measureCommunityCards(page);
            const int at=y-listTop+static_cast<int>(std::lround(communityRenderScroll_));
            for(unsigned row=0;row<communityCardsCount_;++row){
                const auto& card=communityCards_[row];
                if(at>=card.top&&at<card.top+card.height){communityCommentAction_=-1;communityRow_=static_cast<int>(row);activateCommunityComment();break;}
            }
        }else if(y>=440&&y<488){
            const int slot=x>=12&&x<390?0:-1;
            if(slot==0&&communityBetaMode_){communityCommentAction_=0;composeCommunityComment();}
        }
        return;
    }
    if(communityBetaMode_&&community_.betaLinked()&&y>=374&&y<426){
        communityFocus_=1;
        if(x>=24&&x<284){
            communityRatingEdited_=true;
            communityStars_=1+(x-24)/26;
        }
        return;
    }
    if(communityBetaMode_&&y>=440&&y<488&&x>=12&&x<948){
        communityFocus_=1;handleCommunityInput(SCE_CTRL_CROSS);
    }
}
void FullCatalogScreen::drawCommunity(){
    startSkinFrame();vita2d_set_clear_color(BG);vita2d_clear_screen();
    const auto& signedInStats=community_.betaStatsFor(communityAppId_);
    const auto& s=communityBetaMode_&&community_.betaLinked()&&signedInStats.valid?signedInStats:community_.stats();
    const bool ok=s.valid&&community_.id()==communityAppId_;
    const auto summary=community_.detailStatsFor(communityAppId_);
    const unsigned gold=RGBA8(0xFF,0xB0,0x20,255);
    using namespace skin::controls_atlas;
    auto text=[&](int x,int y,int w,unsigned color,float scale,const std::string& value){drawMarqueeText(&font_,x,y,w,color,scale,value,false);};
    auto box=[&](int x,int y,int w,int h,bool focus){skin::surface(skin::ui_atlas::ui_button_secondary,x,y,w,h,SURFACE2);if(focus)skin::focus(x,y,w,h,ACCENT);};
    auto glyph=[&](const skin::Sprite& sprite,int x,int y,int size,unsigned color){skin::icon(sprite,x,y,size,color,skin::Atlas::Controls);};
    auto action=[&](int x,int y,int w,int h,bool focus,const skin::Sprite& control,const char* key,const char* token){
        box(x,y,w,h,focus);
        // Cross activates the selection; it is not a shortcut for other buttons.
        if(!focus&&control.x==ctrl_cross_classic.x&&control.y==ctrl_cross_classic.y){
            text(x+16,y+(h+15)/2,w-32,WHITE,.95f,::psvitaalive::L(key));
            return;
        }
        const std::string fallback=std::string(token)+" "+::psvitaalive::L(key);
        skin::action(&font_,x,y,w,h,WHITE,.95f,control,::psvitaalive::L(key),fallback.c_str());
    };
    auto back=[&](){
        action(796,497,152,40,false,ctrl_circle_classic,"COMM_BACK","O");
    };
    const auto panelHeader=[&](const char* key,int titleWidth=760){
        // Match the Download Manager header and leave content coordinates independent.
        skin::surface(skin::ui_atlas::ui_panel,12,10,936,56,SURFACE);
        text(26,45,titleWidth,ACCENT,1.28f,::psvitaalive::L(key));
        drawBatteryIndicator(&font_,880,27,.82f,true);
    };
    if(communityStickerPicker_&&!communityAccountOnly_){
        const auto& manifest=communityStickerCache_.manifest();
        panelHeader("COMM_STICKER_CHOOSE");
        skin::surface(skin::ui_atlas::ui_panel,16,72,928,412,SURFACE);
        const int count=static_cast<int>(communityStickerOptions_.size());
        if(!manifest.ready||!manifest.enabled||!count){
            text(36,120,870,TEXT,.98f,::psvitaalive::L(!manifest.ready?"COMM_STICKER_LOADING":
                !manifest.enabled?"COMM_STICKER_UNAVAILABLE":"COMM_STICKER_EMPTY"));
        }else{
            const int shift=static_cast<int>(communityStickerOffset_);
            const auto visible=stickerGrid::visible(communityStickerOffset_,count);
            vita2d_enable_clipping();
            vita2d_set_clip_rectangle(20,stickerGrid::top,940,stickerGrid::bottom);
            for(int i=visible.first;i<visible.second;++i){
                const auto& item=communityStickerOptions_[i];
                const int x=stickerGrid::left+(i%stickerGrid::columns)*stickerGrid::strideX;
                const int y=stickerGrid::top+(i/stickerGrid::columns)*stickerGrid::pitch-shift;
                const bool focused=i==communityStickerFocus_;
                box(x,y,stickerGrid::tile,stickerGrid::tile,false);
                drawCommunityStickerImage(&item,x+3,y+3,stickerGrid::tile-6,true);
                if(focused)skin::focus(x,y,stickerGrid::tile,stickerGrid::tile,ACCENT);
                else if(item.id==communityDraftSticker_)
                    vita2d_draw_fill_circle(x+stickerGrid::tile-10,y+10,4,ACCENT);
            }
            vita2d_disable_clipping();
            const float max=stickerGrid::maxScroll(count);
            if(max>0){
                constexpr int h=stickerGrid::bottom-stickerGrid::top;
                const int thumb=std::max(24,static_cast<int>(h*h/(h+max)));
                skin::surface(skin::ui_atlas::ui_scroll_track,stickerGrid::scrollbarX,stickerGrid::top,5,h,BORDER);
                skin::surface(skin::ui_atlas::ui_scroll_thumb,stickerGrid::scrollbarX,stickerGrid::top+
                    static_cast<int>((h-thumb)*communityStickerOffset_/max),5,thumb,ACCENT);
            }
        }
        back();drawToast();finishUiFrame();return;
    }
    if(communityDraftPreview_&&!communityAccountOnly_){
        const bool exit=communityDraftConfirmExit_;
        const bool replying=!communityReplyRoot_.empty();
        panelHeader(exit?(replying?"COMM_DRAFT_EXIT_REPLY":"COMM_DRAFT_EXIT"):"COMM_DRAFT_PREPARE");
        text(20,82,920,ACCENT,1.f,::psvitaalive::L("COMM_DRAFT_UNSENT"));
        text(20,109,920,TEXT,.9f,communityReplyRoot_.empty()?communityName_:
            std::string(::psvitaalive::L("COMM_REPLY_TO"))+" "+communityRootAuthor_);
        skin::surface(skin::ui_atlas::ui_panel,kDraftCardX,kDraftCardY,kDraftCardW,kDraftCardH,SURFACE);
        const auto& profile=community_.betaActivity();
        text(38,156,870,WHITE,1.03f,profile.valid?profile.name:
            ::psvitaalive::L("COMM_DRAFT_YOUR_COMMENT"));
        const int count=static_cast<int>(communityDraftLines_.size());
        const bool empty=communityCommentDraft_.empty()&&communityDraftSticker_.empty();
        if(empty)text(38,kDraftFirstBaseline,870,TEXT,.95f,::psvitaalive::L("COMM_DRAFT_ADD_CONTENT"));
        for(int i=0;i<draftVisibleLines()&&communityDraftScroll_+i<count;++i){
            uiDrawText(&font_,38,kDraftFirstBaseline+i*draftLineHeight(),WHITE,community_cards::bodyScale,
                       communityDraftLines_[communityDraftScroll_+i].c_str());
        }
        if(count>draftVisibleLines()){
            const int max=count-draftVisibleLines(), h=216;
            const int thumb=std::max(18,h*draftVisibleLines()/count);
            skin::surface(skin::ui_atlas::ui_scroll_track,919,174,4,h,BORDER);
            skin::surface(skin::ui_atlas::ui_scroll_thumb,919,174+(h-thumb)*communityDraftScroll_/max,4,thumb,ACCENT);
        }
        if(!communityDraftSticker_.empty())
            drawCommunityStickerImage(communityStickerCache_.manifest().get(communityDraftSticker_),744,170,kStickerDraftSize);
        constexpr int columns=3, stride=(SCREEN_W-32)/columns;
        const char* choices[]={exit?"COMM_DRAFT_KEEP":communityCommentDraft_.empty()?"COMM_DRAFT_WRITE_TEXT":"COMM_DRAFT_EDIT",
                               exit?"COMM_DRAFT_DISCARD":"COMM_STICKER_PICK",
                               replying?"COMM_DRAFT_SEND_REPLY":"COMM_DRAFT_SEND"};
        for(int i=0;i<columns;++i)
            action(16+i*stride,kDraftButtonsY,stride-8,kDraftButtonsH,
                   i==communityDraftAction_,ctrl_cross_classic,choices[i],"X");
        if(!communityDraftValid_&&!empty)
            text(20,524,430,TEXT,.9f,::psvitaalive::L("COMM_DRAFT_INVALID"));
        else if(count>draftVisibleLines())
            text(20,524,430,TEXT,.9f,::psvitaalive::L("COMM_DRAFT_SCROLL"));
        if(!exit&&!communityDraftSticker_.empty())
            action(470,497,300,40,false,ctrl_triangle_classic,"COMM_STICKER_REMOVE","△");
        back();
        drawToast();finishUiFrame();return;
    }
    if(communityAccountOnly_){
        panelHeader("COMM_ACCOUNT_TITLE");

        skin::surface(skin::ui_atlas::ui_panel,12,72,936,342,SURFACE);
        const bool linked=community_.betaLinked();
        const auto& status=community_.betaMessage();
        const auto& code=community_.betaCode();
        const bool waiting=communityAccountAutoLink_||community_.busy()||community_.betaPairing();
        auto label=[&](int y,int w,unsigned color,float size,const char* key){
            text(30,y,w,color,size,::psvitaalive::L(key));
        };
        auto progress=[&](int y){
            constexpr int width=280, segment=48;
            const int phase=static_cast<int>((sceKernelGetProcessTimeWide()/8000ULL)%(2*(width-segment)));
            const int offset=phase<width-segment?phase:2*(width-segment)-phase;
            vita2d_draw_rectangle(30,y,width,5,SURFACE2);
            vita2d_draw_rectangle(30+offset,y,segment,5,ACCENT);
        };
        if(linked){
            if(communityAccountShowingRecovery_){
                const auto& codes=community_.betaRecoveryCodes();
                label(105,900,ACCENT,1.25f,"COMM_RECOVERY_CODES");
                if(!codes[0].empty()){
                    label(146,900,WHITE,1.0f,"COMM_RECOVERY_SAVE");
                    for(unsigned i=0;i<codes.size();++i){
                        const int x=30+static_cast<int>(i%2)*448,y=166+static_cast<int>(i/2)*64;
                        box(x,y,432,52,false);text(x+20,y+34,392,WHITE,1.32f,codes[i]);
                    }
                    label(390,900,TEXT,.92f,"COMM_RECOVERY_ONE_USE");
                }else{
                    label(156,900,WHITE,1.0f,status.empty()?"COMM_RECOVERY_SEND_ERROR":status.c_str());
                    if(community_.busy())progress(177);
                }
            }else if(communityAccountConfirmRecovery_){
                label(114,900,WHITE,1.22f,"COMM_RECOVERY_REPLACE_ASK");
                label(156,900,TEXT,1.0f,"COMM_RECOVERY_REPLACE_INFO");
            }else if(communityAccountConfirmSignOut_){
                label(114,900,WHITE,1.22f,"COMM_ACCOUNT_SIGN_OUT_ASK");
                label(156,900,TEXT,1.0f,"COMM_ACCOUNT_SIGN_OUT_INFO");
            }else{
                label(105,900,ACCENT,1.19f,"COMM_ACCOUNT_LINKED");
                const auto& profile=community_.betaActivity();
                if(profile.valid)text(30,151,900,WHITE,1.45f,profile.name);
                box(30,177,437,134,false);box(488,177,437,134,false);
                text(52,230,392,ACCENT,1.80f,profile.valid?std::to_string(profile.comments):"—");
                text(510,230,390,ACCENT,1.80f,profile.valid?std::to_string(profile.ratings):"—");
                text(52,275,394,WHITE,1.0f,::psvitaalive::L("COMM_ACCOUNT_COMMENTS_PUBLISHED"));
                text(510,275,390,WHITE,1.0f,::psvitaalive::L("COMM_ACCOUNT_APPS_RATED"));
                if(const auto* notice=activeCommunityNotice();notice&&status!="COMM_ACCOUNT_SIGNING_OUT"){
                    box(30,320,895,77,communityNoticeFocus_);
                    glyph(icon_community_reply,43,335,25,ACCENT);
                    text(80,350,710,WHITE,1.04f,std::string(::psvitaalive::L("COMM_NOTICE_HISTORY"))+" · "+
                         ::psvitaalive::L(notice->opened?"COMM_NOTICE_READ":"COMM_NOTICE_UNREAD")+" · "+notice->author);
                    const auto& history=community_.replyHistory();
                    const auto& app=communityNoticeAppLabel(notice->app);
                    skin::control(ctrl_cross_classic,80,363,22);
                    text(109,381,694,TEXT,.88f,std::string(::psvitaalive::L("COMM_NOTICE_OPEN"))+" · "+app);
                    if(history.size()>1){
                        box(826,334,40,45,false);box(876,334,40,45,false);
                        text(837,363,20,ACCENT,1.05f,"‹");
                        text(887,363,20,ACCENT,1.05f,"›");
                    }
                }else if(status=="COMM_ACCOUNT_SIGNING_OUT"||status=="COMM_ACCOUNT_SIGN_OUT_ERROR"||
                   status=="COMM_ACCOUNT_ACTIVITY_ERROR")label(352,900,TEXT,1.0f,status.c_str());
                if(!community_.betaSessionPersisted())label(402,900,WHITE,1.03f,"COMM_ACCOUNT_SAVE_FAILED");
                if(status=="COMM_ACCOUNT_SIGNING_OUT")progress(374);
            }
        }else if(community_.betaRestoring()){
            label(115,900,WHITE,1.2f,community_.busy()?"COMM_ACCOUNT_RESTORING":"COMM_ACCOUNT_ACTIVITY_ERROR");
            if(community_.busy())progress(134);
        }else{
            static const std::string site=::psvitaalive::CommunityPreview::accountPortalUrl();
            label(109,522,WHITE,1.16f,"COMM_ACCOUNT_STEP_SCAN");
            label(151,522,WHITE,1.08f,"COMM_ACCOUNT_STEP_ACCOUNT");
            label(193,522,WHITE,1.08f,"COMM_ACCOUNT_STEP_APPROVE");
            if(!code.empty())label(247,522,ACCENT,1.03f,"COMM_ACCOUNT_WAIT_WEB");
            else label(247,522,TEXT,1.03f,waiting?"COMM_ACCOUNT_PREPARING":
                status=="COMM_BETA_EXPIRED"?"COMM_ACCOUNT_CODE_EXPIRED":"COMM_ACCOUNT_CODE_RETRY");
            if(waiting)progress(267);
            if(!code.empty()){
                text(30,326,522,WHITE,1.20f,code);
                label(354,522,TEXT,.86f,"COMM_ACCOUNT_MANUAL_CODE");
                text(30,383,522,TEXT,.78f,site);
            }
            static std::array<uint8_t,qrcodegen_BUFFER_LEN_FOR_VERSION(8)> qr{};
            static std::string encodedCode;
            static bool ready=false;
            if(encodedCode!=code){
                encodedCode=code;
                ready=false;
                if(!code.empty()){
                    // Use only the display code, never the native exchange secret.
                    const auto target=site+"#vita="+code;
                    std::array<uint8_t,qrcodegen_BUFFER_LEN_FOR_VERSION(8)> temp{};
                    ready=qrcodegen_encodeText(target.c_str(),temp.data(),qr.data(),qrcodegen_Ecc_LOW,1,8,qrcodegen_Mask_AUTO,true);
                }
            }
            if(ready){
                const int n=qrcodegen_getSize(qr.data()),scale=6,side=(n+8)*scale;
                const int x=918-side,y=62+(352-side)/2;
                vita2d_draw_rectangle(x,y,side,side,RGBA8(255,255,255,255));
                for(int row=0;row<n;row++)for(int col=0;col<n;){
                    if(!qrcodegen_getModule(qr.data(),col,row)){++col;continue;}
                    const int first=col++;
                    while(col<n&&qrcodegen_getModule(qr.data(),col,row))++col;
                    vita2d_draw_rectangle(x+(first+4)*scale,y+(row+4)*scale,(col-first)*scale,scale,RGBA8(0,0,0,255));
                }
            }
        }
        if(linked){
            if(communityAccountShowingRecovery_){
                if(!community_.busy())action(12,440,936,48,true,ctrl_cross_classic,"COMM_RECOVERY_DONE","X");
            }else if(communityAccountConfirmRecovery_||communityAccountConfirmSignOut_){
                action(12,440,462,48,communityAccountChoice_==0,ctrl_cross_classic,"COMM_ACCOUNT_CANCEL","X");
                action(486,440,462,48,communityAccountChoice_==1,ctrl_cross_classic,
                    communityAccountConfirmRecovery_?"COMM_RECOVERY_GENERATE":"COMM_ACCOUNT_CONFIRM_SIGN_OUT","X");
            }else{
                action(12,440,302,48,!communityNoticeFocus_&&communityAccountChoice_==0,ctrl_cross_classic,"COMM_ACCOUNT_CONTINUE","X");
                action(328,440,304,48,communityAccountChoice_==1,ctrl_cross_classic,"COMM_RECOVERY_CODES","X");
                action(646,440,302,48,!communityNoticeFocus_&&communityAccountChoice_==2,ctrl_cross_classic,"COMM_ACCOUNT_SIGN_OUT","X");
            }
        }else if(community_.betaRestoring()){
            if(!community_.busy())action(12,440,936,48,true,ctrl_cross_classic,"COMM_ACCOUNT_RETRY","X");
        }else if(!waiting){
            action(12,440,936,48,true,ctrl_cross_classic,"COMM_ACCOUNT_NEW_CODE","X");
        }
        back();
        finishUiFrame();return;
    }
    auto refreshHint=[&]{
        skin::control(ctrl_triangle_classic,626,504,25);
        text(656,523,130,TEXT,.85f,::psvitaalive::L("COMM_REFRESH_HINT"));
    };
    using namespace ::psvitaalive::ui::community_cards;
    panelHeader("COMM_TITLE",236);
    auto headerTab=[&](int x,bool active,const skin::Sprite& mark,const skin::Sprite& shoulder,const char* key){
        skin::surface(skin::ui_atlas::ui_button_secondary,x,tabY,tabWidth,tabHeight,active?SURFACE2:SURFACE);
        if(active)vita2d_draw_rectangle(x+7,tabY+tabHeight-4,tabWidth-14,2,ACCENT);
        glyph(mark,x+12,tabY+9,22,active?ACCENT:TEXT);
        text(x+43,tabY+27,tabWidth-80,active?ACCENT:TEXT,.98f,::psvitaalive::L(key));
        skin::control(shoulder,x+tabWidth-32,tabY+9,22);
    };
    headerTab(commentsX,!communityRatings_,icon_community_comment,ctrl_l,"COMM_COMMENTS");
    if(!communityNoticeView_)headerTab(ratingsX,communityRatings_,icon_community_star,ctrl_r,"COMM_RATINGS");

    skin::surface(skin::ui_atlas::ui_panel,12,70,936,62,SURFACE);
    // Reuse the app texture already used by the detail card, with a real fallback.
    skin::surface(skin::ui_atlas::ui_placeholder,24,75,52,52,SURFACE2);
    bool hasIcon=false;
    if(imageCache_&&!communityIcon_.empty()&&!mediaTexturesSuspended_){
        const auto path=imageCache_->pathFor(communityIcon_,"app");
        const auto it=textures_.find(path);hasIcon=it!=textures_.end()&&it->second;
        if(hasIcon)drawImage(communityIcon_,"app",24,75,52,52);
    }
    if(!hasIcon)skin::icon(skin::icons_atlas::icon_package,34,85,32,TEXT);
    text(96,107,400,WHITE,1.30f,communityName_);
    if(state_.catalog==CatalogType::Homebrew){
        skin::icon(skin::icons_atlas::icon_download,516,77,23,ACCENT);
        const auto completed=community_.betaDownloadCountFor(communityAppId_);
        text(550,95,170,WHITE,1.0f,completed?std::to_string(*completed):summary.valid?std::to_string(summary.downloads):"—");
        text(516,119,225,TEXT,.78f,::psvitaalive::L("COMM_DOWNLOADS"));
    }
    glyph(icon_community_comment,748,77,23,ACCENT);
    text(782,95,150,WHITE,1.0f,summary.valid?std::to_string(summary.comments):"—");
    text(748,119,180,TEXT,.78f,::psvitaalive::L("COMM_COMMENTS"));
    if(communityRatings_){
        // Present the same counts and average as the catalog/detail immediately.
        // The separate, cached stats read is for the histogram and personal vote.
        const auto& ratingSummary=ok?s:summary;
        const std::string avg=ratingSummary.valid&&ratingSummary.votes?communityAverage(ratingSummary.average):"—";
        glyph(icon_community_star,24,157,36,gold);
        text(68,185,205,WHITE,1.24f,avg);
        text(24,214,244,TEXT,.92f,ratingSummary.valid?std::to_string(ratingSummary.votes)+" "+::psvitaalive::L("COMM_VOTES"):"—");
        // The five totals already group each half-star with the whole above
        // it (for example 3.5 and 4); the average and chosen score stay exact.
        for(int i=0;i<5;++i){
            const unsigned value=s.histogram[4-i];
            const int y=159+i*36;
            glyph(icon_community_star,290,y+3,22,gold);
            text(318,y+22,28,TEXT,.9f,std::to_string(5-i));
            skin::surface(skin::ui_atlas::ui_progress_track,350,y+7,500,14,SURFACE2);
            if(ok&&s.votes&&value)
                skin::surface(skin::ui_atlas::ui_progress_fill,350,y+7,std::max(1,static_cast<int>(500.0*value/s.votes)),14,ACCENT);
            text(864,y+22,72,TEXT,.9f,ok?std::to_string(value):"—");
        }
    }else{
        const auto& page=communityDisplayPage();
        using namespace ::psvitaalive::ui::community_cards;
        const bool replies=!communityReplyRoot_.empty();
        const int listTop=viewTop(replies),visible=viewHeight(replies);
        const auto& status=community_.commentStatus();
        const bool readPaused=queueProtected_&&!canReadCommentsDuringDownload();
        const bool canSelectComment=!(communityBetaMode_&&
            (community_.betaCommentSending()||community_.betaRatingSending()));
        const bool selectingCard=queueProtected_||communityCommentAction_<0;
        const bool threadHintAvailable=canSelectComment&&!readPaused&&selectingCard&&
            canOpenCommunityThread(page,communityRow_,replies,
                !queueProtected_&&communityBetaMode_);
        const bool loading=!readPaused&&(community_.commentsBusy()||
            (!queueProtected_&&community_.commentRetryPending())||(!page.valid&&status.empty())||
            (!queueProtected_&&!communityPageRequested_&&!communityCursor_.empty()&&communityCursor_==page.next));
        const auto tray=lerpColorU(BG,SURFACE,.36f);
        skin::surface(skin::ui_atlas::ui_panel,12,listTop-5,936,visible+8,tray);
        vita2d_draw_rectangle(13,listTop-5,934,1,BORDER);
        if(replies){
            skin::surface(skin::ui_atlas::ui_panel,12,top,936,replyContext-6,SURFACE);
            glyph(icon_community_reply,23,top+5,22,ACCENT);
            const std::string source=std::string(::psvitaalive::L("COMM_REPLY_TO"))+" "+communityRootAuthor_;
            text(55,top+21,570,ACCENT,1.05f,source);

            text(55,top+43,870,WHITE,.99f,communityRootSnippet_);
        }
        if(page.valid&&page.size){
            measureCommunityCards(page);
            const int pitch=linePitch(communityCardsScale_);
            const auto now=sceKernelGetProcessTimeWide();
            const uint64_t dt=communityFrameUs_?now-communityFrameUs_:16000;
            communityFrameUs_=now;
            if(communityTouchOnCards_&&communityTouch_)communityRenderScroll_=static_cast<float>(communityScroll_);
            else communityRenderScroll_=animate(communityRenderScroll_,communityScroll_,dt);
            if(communityRenderedRow_!=communityRow_){communityRenderedRow_=communityRow_;communitySelectionGlow_=0;}
            communitySelectionGlow_=std::min(1.0f,communitySelectionGlow_+static_cast<float>(std::min<uint64_t>(dt,50000))/130000.0f);
            const int visualScroll=static_cast<int>(std::lround(communityRenderScroll_));
            vita2d_enable_clipping();
            vita2d_set_clip_rectangle(15,listTop,945,bottom);
            const auto firstVisible=std::lower_bound(communityCards_.begin(),
                communityCards_.begin()+communityCardsCount_,visualScroll,
                [](const CommentCard& card,int top){return card.top+card.height<=top;});
            for(unsigned i=static_cast<unsigned>(firstVisible-communityCards_.begin());i<communityCardsCount_;++i){
                const auto& card=communityCards_[i];const auto& row=page.items[i];
                const int y=listTop+card.top-visualScroll;
                if(y>=bottom)break;
                const int x=replies?34:22, width=927-x;
                const float scale=entranceScale(page.enteredAt[i],now);
                const int anchorX=x+width/2,anchorY=y+std::min(card.height/2,46);
                auto sx=[&](int v){return scale==1.f?v:anchorX+static_cast<int>(std::lround((v-anchorX)*scale));};
                auto sy=[&](int v){return scale==1.f?v:anchorY+static_cast<int>(std::lround((v-anchorY)*scale));};
                auto dim=[&](int v){return scale==1.f?v:static_cast<int>(std::lround(v*scale));};
                const bool selected=selectingCard&&static_cast<int>(i)==communityRow_;
                const float glow=selected?communitySelectionGlow_:0.0f;
                const auto fill=lerpColorU(lerpColorU(SURFACE,SURFACE2,.26f),SURFACE2,.25f*glow);
                const int paintW=sx(x+width)-sx(x),paintH=sy(y+card.height)-sy(y);
                skin::surface(skin::ui_atlas::ui_button_secondary,sx(x),sy(y),paintW,paintH,fill);
                if(selected)skin::focus(sx(x),sy(y),paintW,paintH,withAlpha(ACCENT,128+static_cast<unsigned>(127*glow)));
                int baseline=y+pitch+4;
                const auto date=::psvitaalive::communityCommentDate(row.createdAt);
                if(!date.empty()){
                    const int dateWidth=::psvitaalive::ui::uiTextWidth(&font_,.92f,date.c_str());
                    text(sx(719-dateWidth),sy(baseline),dim(dateWidth+4),TEXT,.92f*scale,date);
                }
                if(row.rating){
                    glyph(icon_community_star,sx(741),sy(y+10),dim(22),gold);
                    text(sx(769),sy(baseline),dim(69),TEXT,.94f*scale,communityAverage(row.rating));
                }
                for(const auto& line:card.authorLines){
                    ::psvitaalive::ui::uiDrawText(&font_,sx(x+16),sy(baseline),ACCENT,authorScale*scale,line.c_str());
                    baseline+=pitch;
                }
                for(const auto& line:card.bodyLines){
                    ::psvitaalive::ui::uiDrawText(&font_,sx(x+16),sy(baseline),WHITE,bodyScale*scale,line.c_str());
                    baseline+=pitch;
                }
                if(!row.stickerId.empty())
                    drawCommunityStickerImage(communityStickerCache_.manifest().get(row.stickerId),sx(x+16),sy(baseline-pitch+7),dim(kStickerCommentSize));
                if(selected&&threadHintAvailable){
                    const char* label=::psvitaalive::L("COMM_VIEW_REPLIES");
                    const int labelW=::psvitaalive::ui::uiTextWidth(&font_,1.0f,label);
                    const int pillW=std::clamp(labelW+55,175,390);
                    const int pillX=x+width-threadPillInset-pillW;
                    const int pillY=y+card.height-threadPillInset-threadPillHeight;
                    skin::surface(skin::ui_atlas::ui_button_secondary,sx(pillX),sy(pillY),dim(pillW),dim(threadPillHeight),SURFACE);
                    skin::control(ctrl_cross_classic,sx(pillX+9),sy(pillY+3),dim(24));
                    text(sx(pillX+40),sy(pillY+23),dim(pillW-48),ACCENT,1.0f*scale,label);
                }
                if(row.replies||(!replies&&communityBetaMode_&&!queueProtected_)){
                    glyph(icon_community_reply,sx(854),sy(y+10),dim(22),TEXT);
                    if(row.replies){
                        const auto count=std::to_string(row.replies);
                        ::psvitaalive::ui::uiDrawText(&font_,sx(881),sy(y+pitch+4),TEXT,scale,count.c_str());
                    }
                }
            }
            vita2d_disable_clipping();
            if(communityCardsHeight_>visible){
                const int thumb=std::max(20,visible*visible/communityCardsHeight_);
                const int scrollY=listTop+(visible-thumb)*visualScroll/(communityCardsHeight_-visible);
                vita2d_draw_rectangle(938,listTop,3,visible,BORDER);
                vita2d_draw_rectangle(938,scrollY,3,thumb,ACCENT);
            }
        }else{
            if(page.valid&&!loading&&!readPaused){
                glyph(replies?icon_community_reply:icon_community_comment,38,listTop+31,30,ACCENT);
                text(83,listTop+53,830,WHITE,1.12f,
                    ::psvitaalive::L(replies?"COMM_REPLIES_EMPTY":"COMM_PAGE_EMPTY"));
                if(!queueProtected_)
                    text(83,listTop+83,830,TEXT,1.0f,
                        ::psvitaalive::L(replies?"COMM_REPLIES_EMPTY_INVITE":"COMM_PAGE_EMPTY_INVITE"));
            }else if(!loading){
                text(25,listTop+47,900,WHITE,1.0f,
                    ::psvitaalive::L(readPaused?"COMM_QUEUE_READ_ONLY":status.c_str()));
            }
        }
        if(loading){
            // No byte percentage is available from this request. Use the
            // same moving segment as thumbnails, below the clipped list.
            constexpr int x=23,y=bottom+2,width=914,height=4;
            constexpr int segment=134,travel=width-segment;
            const int phase=static_cast<int>((sceKernelGetProcessTimeWide()/850ULL)%(2*travel));
            const int offset=phase<travel?phase:2*travel-phase;
            skin::surface(skin::ui_atlas::ui_progress_track,x,y,width,height,BORDER);
            skin::surface(skin::ui_atlas::ui_progress_fill,x+offset,y,segment,height,ACCENT);
        }
        if(queueProtected_){
            vita2d_draw_rectangle(0,490,SCREEN_W,54,SURFACE2);
            const bool reading=!readPaused;
            text(20,523,575,TEXT,.9f,::psvitaalive::L(reading?"COMM_QUEUE_COMMENTS":"COMM_QUEUE_READ_ONLY"));
            if(reading)refreshHint();
            back();finishUiFrame();return;
        }
        if(communityBetaMode_)action(12,440,378,48,communityCommentAction_==0||(!page.size&&communityCommentAction_<0),
            ctrl_cross_classic,!community_.betaLinked()?(replies?"COMM_SIGN_IN_TO_REPLY":"COMM_SIGN_IN_TO_COMMENT"):
            replies?"COMM_COMMENT_WRITE_REPLY":"COMM_COMMENT_WRITE","X");
        if(page.size&&!loading&&status=="COMM_PAGE_ERROR")
            text(418,470,510,TEXT,.85f,::psvitaalive::L("COMM_PAGE_ERROR"));
        vita2d_draw_rectangle(0,490,SCREEN_W,54,SURFACE2);
        if(communityBetaMode_&&community_.betaLinked()){
            const auto& status=community_.betaMessage();
            if(!status.empty())
                text(20,511,764,community_.betaCommentSending()?ACCENT:TEXT,.95f,::psvitaalive::L(status.c_str()));
        }
        skin::control(ctrl_dpad_right,20,515,21);
        text(45,533,147,TEXT,.82f,::psvitaalive::L("COMM_UI_ACTIONS"));
        skin::control(ctrl_dpad_up,204,515,21);
        text(230,533,168,TEXT,.82f,::psvitaalive::L("COMM_COMMENTS"));
        if(canSelectComment&&communityCommentAction_>=0){
            skin::control(ctrl_cross_classic,410,515,21);
            text(436,533,185,TEXT,.82f,::psvitaalive::L("COMM_UI_SELECT"));
        }
        refreshHint();back();
        finishUiFrame();return;
    }
    if(queueProtected_){
        vita2d_draw_rectangle(0,490,SCREEN_W,54,SURFACE2);
        text(20,523,760,TEXT,.9f,::psvitaalive::L("COMM_QUEUE_READ_ONLY"));
        back();finishUiFrame();return;
    }
    if(communityBetaMode_&&community_.betaLinked()){
        box(12,374,936,52,communityFocus_==1);
        for(int i=0;i<5;++i){
            const int x=30+i*52,filled=communityStars_-i*2;
            if(filled>=2)glyph(icon_community_star,x,381,38,gold);
            else{
                glyph(icon_community_star_outline,x,381,38,DIM);
                if(filled==1){
                    vita2d_enable_clipping();
                    vita2d_set_clip_rectangle(x,381,x+19,419);
                    glyph(icon_community_star,x,381,38,gold);
                    vita2d_disable_clipping();
                }
            }
        }
        text(300,407,84,WHITE,1.0f,communityAverage(communityStars_/2.0));
        skin::control(ctrl_dpad_left,387,392,23);skin::control(ctrl_dpad_right,413,392,23);
        text(449,408,472,TEXT,.92f,::psvitaalive::L("COMM_RATING_ADJUST"));
    }
    if(communityBetaMode_){
        const bool voting=community_.betaRatingSending();
        const char* label=!community_.betaLinked()?"COMM_SIGN_IN_TO_RATE":
            voting?"COMM_RATING_SENDING":"COMM_RATING_ACTION";
        // The star row owns controller focus. The lower strip is a direct shortcut, not a second focus stop.
        box(12,440,936,48,false);
        const auto* title=::psvitaalive::L(label);
        if(voting)skin::hint(&font_,24,473,912,TEXT,.95f,title,true);
        else skin::action(&font_,12,440,936,48,WHITE,.95f,ctrl_cross_classic,title,title);
    }
    vita2d_draw_rectangle(0,490,SCREEN_W,54,SURFACE2);
    vita2d_draw_rectangle(0,490,SCREEN_W,2,ACCENT);
    if(communityBetaMode_&&community_.betaLinked()){
        const auto& status=community_.betaMessage();
        if(!status.empty())text(20,511,590,TEXT,.82f,::psvitaalive::L(status.c_str()));
    }
    refreshHint();back();
    finishUiFrame();
}

void FullCatalogScreen::drawDetailPanel(int x,int y,int w,int h){
    if(w<=0 || h<=0) return;
    // During the first/last pixels of the sliding panel, the content's
    // inner width would be negative. Draw only the visible background.
    if(w<=36) {
        skin::surface(skin::ui_atlas::ui_panel,x,y,w,h,PANEL);
        return;
    }
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x, y, x + w, y + h);
skin::surface(skin::ui_atlas::ui_panel,x,y,w,h,PANEL);
    int i = selectedIndex();
    if (i < 0) { vita2d_disable_clipping(); return; }
    const CatalogItem& it = catalogView()[i];
    const bool active = (state_.mode == UiMode::SPLIT_DETAIL && state_.activePanel == UiPanel::Detail);
    skin::surface(skin::ui_atlas::ui_panel,x,y,w,DETAIL_HEADER_H,SURFACE);
    // A narrow opening strip is only chrome; avoid recalculating text for every transition pixel.
    if(w<680){vita2d_disable_clipping();return;}
    const auto li=queryLocalInstall(it);
    const bool installed=isInstallBadgeState(li);
    const auto* job=queuedJobFor(it);
    const bool canUninstall=state_.catalog==CatalogType::Homebrew && it.titleId!="PSVAS1178" && installed;
    const bool request=!canUninstall && itemEligibleForDataRequest(it);
    const auto action=DetailExpandedLayout::action(x,y,w);
    const int titleX=x+112, titleW=276;
    drawImage(!it.icon.empty()?it.icon:it.cover,"app",x+12,y+12,88,88);
    auto line=[&](int baseline,float scale,unsigned color,const std::string& text,bool marquee){
        drawMarqueeText(&font_,titleX,y+baseline,titleW,color,scale,text,marquee,x,y,x+w,y+DETAIL_HEADER_H);
        vita2d_enable_clipping();vita2d_set_clip_rectangle(x,y,x+w,y+h);
    };
    line(34,1.25f,WHITE,it.name,active);
    line(62,.95f,TEXT,it.author.empty()?::psvitaalive::L(::psvitaalive::TextId::UnknownAuthor):it.author,false);
    std::string meta=(it.version.empty()?"":"v"+it.version)+(it.versionDate.empty()?"":"  "+it.versionDate);
    line(87,.90f,WHITE,meta.empty()?it.status:meta,false);
    std::string status;
    char label[128]{};
    unsigned statusColor=TEXT;
    const bool updateAvailable=li.state==LocalInstallState::UpdateAvailable||li.dataUpdateAvailable;
    if(job){status=queueJobLabel(*job);statusColor=ACCENT;}
    else if(installed){
        // Keep the existing queue and update statuses ahead of the warning.
        // The original cached, read-only predicate remains the sole authority.
        if(updateAvailable){
            status=installBadgeLabel(li,label,sizeof(label));
            statusColor=RGBA8(0xFF,0xB0,0x20,255);
        }else if(detailNeedsGameFilesNotice(it,installed)){
            status=::psvitaalive::L("GAME_FILES_MISSING_NOTICE");
            statusColor=RGBA8(0xFF,0xC1,0x55,255);
        }else{
            status=li.state==LocalInstallState::InstalledUnknown
                ?::psvitaalive::L(::psvitaalive::TextId::InstallStateInstalledUnknown)
                :installBadgeLabel(li,label,sizeof(label));
            statusColor=ACCENT;
        }
    }else if(!it.titleId.empty())status=::psvitaalive::L(::psvitaalive::TextId::InstallStateNotInstalled);
    if(!status.empty()){
        skin::surface(skin::ui_atlas::ui_badge,x+12,y+104,158,42,SURFACE2);
        drawMarqueeText(&font_,x+18,y+122,146,statusColor,.78f,status,true,x,y,x+w,y+DETAIL_HEADER_H);
    }
    vita2d_enable_clipping();vita2d_set_clip_rectangle(x,y,x+w,y+h);
    if(!li.installedVersion.empty())
        drawMarqueeText(&font_,x+18,y+142,146,TEXT,.73f,
            std::string("v")+li.installedVersion,false,x,y,x+w,y+DETAIL_HEADER_H);
    if(canUninstall||request){
        const unsigned tint=canUninstall?RGBA8(0xF0,0xA0,0xA0,255):RGBA8(0xFF,0xB0,0x20,255);
        skin::surface(skin::ui_atlas::ui_button_secondary,action.x,action.y,action.w,action.h,SURFACE2);
        skin::focus(action.x,action.y,action.w,action.h,tint);
        // The request translation already contains its square token. Render
        // both shortcuts with the control atlas rather than a font glyph.
        const std::string label=canUninstall?std::string("△ ")+::psvitaalive::L("ID_UNINSTALL_BUTTON"):
            std::string(::psvitaalive::L(::psvitaalive::TextId::RequestData));
        skin::hint(&font_,action.x+8,action.y+28,action.w-16,tint,.95f,label.c_str(),true,27);
    }
    const auto communityKey=communityCatalogKey(state_.catalog,it.id);
    if(!communityKey.empty()){
        const auto d=DetailExpandedLayout::downloads(x,y,w),r=DetailExpandedLayout::ratings(x,y,w),c=DetailExpandedLayout::comments(x,y,w);
        const auto s=community_.detailStatsFor(communityKey);
        const bool ok=community_.id()==communityKey&&s.valid;
        auto card=[&](DetailGalleryRect a,const std::string& value,const char* label,const skin::Sprite& sprite,skin::Atlas atlas,unsigned color){
            skin::surface(skin::ui_atlas::ui_button_secondary,a.x,a.y,a.w,a.h,SURFACE2);
            skin::icon(sprite,a.x+8,a.y+8,24,color,atlas);
            drawMarqueeText(&font_,a.x+40,a.y+25,a.w-48,WHITE,1.0f,value,false,x,y,x+w,y+DETAIL_HEADER_H);
            drawMarqueeText(&font_,a.x+8,a.y+49,a.w-16,TEXT,.78f,label,false,x,y,x+w,y+DETAIL_HEADER_H);
        };
        if(state_.catalog==CatalogType::Homebrew){
            const auto completed=community_.betaDownloadCountFor(it.id);
            card(d,completed?std::to_string(*completed):ok?std::to_string(s.downloads):"—",::psvitaalive::L("COMM_DOWNLOADS"),
                 skin::icons_atlas::icon_download,skin::Atlas::Icons,ACCENT);
        }
        const std::string avg=ok&&s.votes?communityAverage(s.average):"—";
        const std::string votes=ok?std::to_string(s.votes)+" "+::psvitaalive::L("COMM_VOTES"):std::string(::psvitaalive::L("COMM_RATINGS"));
        card(r,avg.c_str(),votes.c_str(),skin::controls_atlas::icon_community_star,skin::Atlas::Controls,RGBA8(0xFF,0xB0,0x20,255));
        skin::surface(skin::ui_atlas::ui_button_secondary,c.x,c.y,c.w,c.h,SURFACE2);
        skin::icon(skin::controls_atlas::icon_community_comment,c.x+10,c.y+12,28,ACCENT,skin::Atlas::Controls);
        drawMarqueeText(&font_,c.x+46,c.y+32,c.w-86,WHITE,.95f,std::string(::psvitaalive::L("COMM_COMMENTS"))+"   "+(ok?std::to_string(s.comments):"—"),false,x,y,x+w,y+DETAIL_HEADER_H);
        skin::icon(skin::controls_atlas::icon_community_chevron,c.x+c.w-30,c.y+13,24,TEXT,skin::Atlas::Controls);
        if(communityHeaderFocus_&&active&&chromeFocusVisible(FocusZone::Catalog)){const auto a=communityRatings_?r:c;skin::focus(a.x,a.y,a.w,a.h,ACCENT);}
    }
    // Restore the enclosing panel after drawing the contextual action.
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x, y, x + w, y + h);
    // Do not rewrap paragraphs for every intermediate animated width.
    if(isTransitioning()){vita2d_disable_clipping();return;}
    drawDetailContent(it, x, y, w, h);
    // Fade over scrollable body (below header)
    drawScrollFades(x, y + DETAIL_HEADER_H, w, std::max(1, h - DETAIL_HEADER_H));
    if (active && chromeFocusVisible(FocusZone::Catalog))
        drawActivePanelFrame(x + 2, y + 2, w - 4, h - 4);
}


FullCatalogScreen::PrimaryAction FullCatalogScreen::primaryActionFor(const CatalogItem& item){
    if(queuedJobFor(item)) return PrimaryAction::QueueStatus;
    // Only Homebrew has this replacement; game catalogs retain Install All.
    if(state_.catalog==CatalogType::Homebrew&&!item.titleId.empty()){
        const LocalInstallInfo installed=queryLocalInstall(item);
        // VPK and known data revisions are independent; unknown dr alone
        // never advertises an update. Keep the existing grouped VPK policy.
        if (installed.state == LocalInstallState::UpdateAvailable) {
            return ::psvitaalive::update::shouldUseInstallAllForUpdate(
                true, item.dataRevision, itemHasDataOrGameFiles(item),
                installed.dataRevision) ? PrimaryAction::UpdateAll
                                        : PrimaryAction::Update;
        }
        if(installed.dataUpdateAvailable && itemHasDataOrGameFiles(item))return PrimaryAction::UpdateData;
        if(installed.state==LocalInstallState::Installed)return PrimaryAction::Open;
        // Never assert that InstalledUnknown is up-to-date.
    }
    return itemHasDataOrGameFiles(item)?PrimaryAction::InstallAll:PrimaryAction::None;
}
int FullCatalogScreen::preferredVpkDownloadIndex(const CatalogItem& item) const{
    int fallback=-1;
    for(size_t i=0;i<item.linkDetails.size();++i){
        const CatalogLink& l=item.linkDetails[i];
        if(!isDownloadTypeLink(l)||l.url.empty()||!actionableLink(l))continue;
        std::string path=l.url.substr(0,l.url.find_first_of("?#"));
        std::string name=l.name;
        for(char& c:path)c=(char)std::tolower((unsigned char)c);
        for(char& c:name)c=(char)std::tolower((unsigned char)c);
        const bool isVpk=(path.size()>=4&&path.compare(path.size()-4,4,".vpk")==0)
                      ||(name.size()>=4&&name.compare(name.size()-4,4,".vpk")==0);
        if(!isVpk)continue;
        if(l.recommended)return (int)i;
        if(fallback<0)fallback=(int)i;
    }
    // A legacy Download VPK without recommended flag is a safe fallback.
    return fallback;
}
void FullCatalogScreen::activatePrimaryAction(const CatalogItem& item){
    if (!guardCatalogAction()) return;
    if(installProgressActive_||catalogLoading_||selfUpdateBusy_.load()){
        showToast(::psvitaalive::L(::psvitaalive::TextId::ToastWaitOperation),1800);
        return;
    }
    switch(primaryActionFor(item)){
    case PrimaryAction::QueueStatus: if(const auto* j=queuedJobFor(item)) openQueue(j->id,true); return;
    case PrimaryAction::InstallAll:
    case PrimaryAction::UpdateAll:
    case PrimaryAction::UpdateData: openInstallAllWizard();return;
    case PrimaryAction::Update:{
        const int idx=preferredVpkDownloadIndex(item);
        if(idx<0){
            diagnostics::log("[UI] update blocked, no Download VPK for "+item.titleId);
            showToast(::psvitaalive::L(::psvitaalive::TextId::PrimaryVpkUnavailable),2800);
            return;
        }
        const CatalogLink& selected=item.linkDetails[idx];
        diagnostics::log("[UI] update VPK "+item.titleId+" recommended="+std::to_string(selected.recommended?1:0));
        if(queueGroup_) {
            const int accepted=queueGroup_(item,{selected},::psvitaalive::queue::UpdateKind::Vpk);
            if(accepted>=0) {if(accepted==1)exitLinkNavigation();return;}
        }
        if(linkAction_&&linkAction_(item,selected))exitLinkNavigation();
        else showToast(::psvitaalive::L(::psvitaalive::TextId::ToastCouldNotStartInstall),2200);
        return;
    }
    case PrimaryAction::Open:{
        if(queueProtected_ || queueReport_) { showToast(::psvitaalive::L("QUEUE_BUSY"),4500); return; }
        std::string tid=item.titleId;
        for(char& c:tid)c=(char)std::toupper((unsigned char)c);
        if(tid.size()!=9){
            showToast(::psvitaalive::L(::psvitaalive::TextId::PrimaryLaunchFailed),2800);
            return;
        }
        for(unsigned char c:tid)if(!(c>='A'&&c<='Z')&&!(c>='0'&&c<='9')){
            showToast(::psvitaalive::L(::psvitaalive::TextId::PrimaryLaunchFailed),2800);
            return;
        }
        SceIoStat st{};
        const std::string sfo="ux0:app/"+tid+"/sce_sys/param.sfo";
        if(sceIoGetstat(sfo.c_str(),&st)<0){
            invalidateInstallStatus(tid);
            showToast(::psvitaalive::L(::psvitaalive::TextId::PrimaryLaunchFailed),2800);
            return;
        }
        // Same main-thread app-manager URI handoff as the proven client updater.
        char uri[64];
        sceClibSnprintf(uri,sizeof(uri),"psgm:play?titleid=%s",tid.c_str());
        diagnostics::log("[UI] launching installed title "+tid);
        const int result=sceAppMgrLaunchAppByUri(0xFFFFF,uri);
        diagnostics::log("[UI] LaunchAppByUri result="+std::to_string(result));
        if(result>=0)sceKernelExitProcess(0);
        showToast(::psvitaalive::L(::psvitaalive::TextId::PrimaryLaunchFailed),2800);
        return;
    }
    default: return;
    }
}
bool FullCatalogScreen::itemSupportsInstallAll(const CatalogItem& item) const {
    return itemHasDataOrGameFiles(item) || itemHasPluginLinks(item);
}

void FullCatalogScreen::collectInstallAllOptions(const CatalogItem& item, const char* kind, std::vector<int>& out) const {
    out.clear();
    for (size_t i = 0; i < item.linkDetails.size(); ++i) {
        const CatalogLink& l = item.linkDetails[i];
        if (std::strcmp(kind, "download") == 0) {
            if (isDownloadTypeLink(l)) out.push_back(static_cast<int>(i));
        } else if (std::strcmp(kind, "game") == 0) {
            if (isGameFilesTypeLink(l)) out.push_back(static_cast<int>(i));
        } else if (std::strcmp(kind, "data") == 0) {
            if (isDataFilesTypeLink(l)) out.push_back(static_cast<int>(i));
        }
    }
}

void FullCatalogScreen::openInstallAllWizard() {
    if (!guardCatalogAction()) return;
    if (installProgressActive_ || catalogLoading_ || pluginChoiceModal_) {
        showToast(::psvitaalive::L(::psvitaalive::TextId::ToastWaitOperation), 1600);
        return;
    }
    // Do not show installation-choice/setup dialogs while the device does
    // not have a network link. ZIP extraction of local saved files is separate.
    if (const char* offline = downloadPreflightStatusKey(queryLinkConnectivity())) {
        showToast(::psvitaalive::L(offline), 5600);
        return;
    }
    const int i = selectedIndex();
    if (i < 0) return;
    const CatalogItem& item = catalogView()[i];
    if ((state_.catalog == CatalogType::PspGames || state_.catalog == CatalogType::Ps1Games)
        && !settingsEdit_.pspSetupDone) {
        openPspSetupWizard(true, i, -1);
        return;
    }
    if (!itemSupportsInstallAll(item)) return;
    const auto action = primaryActionFor(item);
    installAllRevisionUpdate_ = action == PrimaryAction::UpdateAll;
    installAllDataOnly_ = action == PrimaryAction::UpdateData;
    installAllItemIndex_ = i;
    installAllSpaceWeb_=makeSpaceWarningWebTarget(state_.catalog,item);
    installAllChosenDownload_ = -1;
    installAllChosenGameFiles_ = -1;
    installAllChosenDataFiles_ = -1;
    installAllPluginCandidates_.clear();
    installAllPluginCandidateInstalled_.clear();
    installAllChosenPlugins_.clear();
    installAllPluginPickIndex_ = 0;
    installAllQueue_.clear();
    installAllQueueLabels_.clear();
    installAllQueueResultIndices_.clear();
    installAllResults_.clear();
    installAllRevisionHasFiles_ = false;
    installAllRevisionFilesOk_ = false;
    installAllReportAppId_.clear();
    installAllReportTitleId_.clear();
    installAllReportAppName_.clear();
    installAllReportAppVersion_.clear();
    installAllReportSendingIndex_ = -1;
    ++installAllReportGeneration_;
    installAllSummaryDeleteConfirm_ = false;
    installAllSummaryDeleteFocus_ = 1;
    installAllRequiredBytes_ = 0;
    installAllSpaceEstimate_=0; installAllSpaceTemporary_=false;
    installAllFreeBytes_ = 0;
    installAllSpaceProbeFailed_ = false;
    installAllRecoveryStartUs_ = 0;
    installAllRecoveryResolved_ = false;
    installAllRecoveryAutoAttempted_ = false;
    installAllRecoveryAutoFailed_ = false;
    installAllQueueIndex_ = 0;
    installAllLastOutcome_ = -1;
    installAllWaitingRecovery_ = false;
    installAllSummarySelected_ = 0;
    installAllFinishedToast_ = false;
    installAllPluginInstalled_ = false;
    installAllRebootPending_ = false;
    installAllFocus_ = 0;
    installAllPhase_ = InstallAllPhase::Confirm;
    exitLinkNavigation();
    diagnostics::log("[UI] Install All wizard opened for " + item.name);
}

void FullCatalogScreen::closeInstallAllWizard(bool cancel) {
    if (installAllPhase_ == InstallAllPhase::Hidden) return;
    // A running job is never discarded via this close method. Explicit
    // cancellation is processed by installAllTryAdvanceFromProgress().
    if (installAllPhase_ == InstallAllPhase::Running) return;
    installAllPhase_ = InstallAllPhase::Hidden;
    installAllSpaceWeb_={};
    installAllOptions_.clear();
    installAllPluginCandidates_.clear();
    installAllPluginCandidateInstalled_.clear();
    installAllChosenPlugins_.clear();
    installAllQueue_.clear();
    installAllQueueLabels_.clear();
    installAllQueueResultIndices_.clear();
    installAllResults_.clear();
    installAllJobItem_ = CatalogItem{};
    installAllReportAppId_.clear();
    installAllReportTitleId_.clear();
    installAllReportAppName_.clear();
    installAllReportAppVersion_.clear();
    installAllSummaryDeleteConfirm_ = false;
    installAllRequiredBytes_ = 0;
    installAllSpaceEstimate_=0; installAllSpaceTemporary_=false;
    installAllFreeBytes_ = 0;
    installAllSpaceProbeFailed_ = false;
    installAllRecoveryStartUs_ = 0;
    installAllRecoveryResolved_ = false;
    installAllRecoveryAutoAttempted_ = false;
    installAllRecoveryAutoFailed_ = false;
    installAllPluginPickIndex_ = 0;
    installAllWaitingRecovery_ = false;
    installAllPluginInstalled_ = false;
    installAllItemIndex_ = -1;
    installAllRevisionUpdate_ = false;
    installAllDataOnly_ = false;
    installAllRevisionHasFiles_ = false;
    installAllRevisionFilesOk_ = false;
    if (cancel) diagnostics::log("[UI] Install All wizard cancelled");
}

void FullCatalogScreen::installAllAdvancePick() {
    if (!guardCatalogAction()) return;
    if (installAllItemIndex_ < 0 || installAllItemIndex_ >= (int)catalogView().size()) {
        closeInstallAllWizard(true);
        return;
    }
    const CatalogItem& item = catalogView()[installAllItemIndex_];

    // After Confirm → resolve Download, then Game Files, then Data Files.
    // After a Pick* selection, continue from the next category.
    bool needDownload = !installAllDataOnly_ && (installAllChosenDownload_ < 0);
    bool needGame = (installAllChosenGameFiles_ < 0);
    bool needData = (installAllChosenDataFiles_ < 0);

    // Mark resolved-empty categories so we don't re-prompt
    // Use -2 as "none available / skipped"
    auto autoOrPrompt = [&](bool& need, int& chosen, InstallAllPhase phase, const char* kind) -> bool {
        if (!need) return false;
        collectInstallAllOptions(item, kind, installAllOptions_);
        if (installAllOptions_.empty()) {
            chosen = -2; // skipped
            need = false;
            return false;
        }
        if (installAllOptions_.size() == 1) {
            chosen = installAllOptions_[0];
            need = false;
            return false;
        }
        // Multiple: show picker (unless we already showed this phase and user selected)
        if (installAllPhase_ == phase && chosen >= 0) {
            need = false;
            return false;
        }
        if (installAllPhase_ != phase) {
            installAllPhase_ = phase;
            installAllFocus_ = 0;
            // Prefer recommended
            for (size_t i = 0; i < installAllOptions_.size(); ++i) {
                if (item.linkDetails[installAllOptions_[i]].recommended) {
                    installAllFocus_ = (int)i;
                    break;
                }
            }
            return true; // wait for UI
        }
        return false;
    };

    // If coming from a pick phase with a selection already stored by input, clear need
    if (installAllPhase_ == InstallAllPhase::PickDownload && installAllChosenDownload_ >= 0) needDownload = false;
    if (installAllPhase_ == InstallAllPhase::PickGameFiles && installAllChosenGameFiles_ >= 0) needGame = false;
    if (installAllPhase_ == InstallAllPhase::PickDataFiles && installAllChosenDataFiles_ >= 0) needData = false;

    if (autoOrPrompt(needDownload, installAllChosenDownload_, InstallAllPhase::PickDownload, "download")) return;
    if (autoOrPrompt(needGame, installAllChosenGameFiles_, InstallAllPhase::PickGameFiles, "game")) return;
    if (autoOrPrompt(needData, installAllChosenDataFiles_, InstallAllPhase::PickDataFiles, "data")) return;

    // All source choices are resolved. Every plugin gets an install/skip
    // decision, even if installed. Existing versions cannot be verified.
    // Ask BEFORE starting downloads; requirements remains informative only.
    installAllPluginCandidates_.clear();
    installAllPluginCandidateInstalled_.clear();
    installAllChosenPlugins_.clear();
    installAllPluginPickIndex_ = 0;
    for (size_t i = 0; i < item.linkDetails.size(); ++i) {
        const CatalogLink& link = item.linkDetails[i];
        if (installAllDataOnly_ || !isPluginTypeLink(link) || link.url.empty()) continue;
        const bool installed = isPluginAlreadyInstalled(link);
        installAllPluginCandidates_.push_back(static_cast<int>(i));
        installAllPluginCandidateInstalled_.push_back(installed);
        diagnostics::log(std::string("[UI] Install All plugin candidate: ") +
                         link.name + (installed ? " (installed; offer reinstall)" : " (not installed)"));
    }
    if (!installAllPluginCandidates_.empty()) {
        installAllPhase_ = InstallAllPhase::PickPlugin;
        const CatalogLink& first = item.linkDetails[installAllPluginCandidates_[0]];
        installAllFocus_ = installAllPluginCandidateInstalled_[0] ? 1
            : (first.pluginRequirement == CatalogLink::PluginRequirement::Required ? 0 : 1);
        refreshPluginChoiceConflicts(first);
        diagnostics::log("[UI] Install All plugin selection: " + std::to_string(installAllPluginCandidates_.size()) + " candidate(s)");
        return;
    }
    installAllStartQueue();
}

void FullCatalogScreen::installAllAdvancePluginPick(bool install) {
    if (installAllPhase_ != InstallAllPhase::PickPlugin) return;
    if (install && !guardCatalogAction()) return;
    if (installAllItemIndex_ < 0 || installAllItemIndex_ >= (int)catalogView().size() ||
        installAllPluginPickIndex_ >= installAllPluginCandidates_.size()) {
        closeInstallAllWizard(true);
        return;
    }
    const CatalogItem& item = catalogView()[installAllItemIndex_];
    const int selected = installAllPluginCandidates_[installAllPluginPickIndex_];
    if (selected < 0 || selected >= (int)item.linkDetails.size()) {
        closeInstallAllWizard(true);
        return;
    }
    const CatalogLink& link = item.linkDetails[selected];
    const bool previouslyInstalled =
        installAllPluginPickIndex_ < installAllPluginCandidateInstalled_.size() &&
        installAllPluginCandidateInstalled_[installAllPluginPickIndex_];
    if (install) installAllChosenPlugins_.push_back(selected);
    else installAllResults_.push_back({link.name.empty() ? link.type : link.name,
        previouslyInstalled ? pluginInstallFilePath(link) :
            ::psvitaalive::L("ALL_REPORT_USER_SKIPPED"),
        previouslyInstalled ? InstallAllResultState::AlreadyInstalled : InstallAllResultState::Skipped});
    diagnostics::log(std::string("[UI] Install All plugin choice: ") +
                     (install ? "install " : "skip ") + link.name);
    ++installAllPluginPickIndex_;
    if (installAllPluginPickIndex_ < installAllPluginCandidates_.size()) {
        const CatalogLink& next = item.linkDetails[installAllPluginCandidates_[installAllPluginPickIndex_]];
        refreshPluginChoiceConflicts(next);
        installAllFocus_ = (installAllPluginPickIndex_ < installAllPluginCandidateInstalled_.size() &&
                            installAllPluginCandidateInstalled_[installAllPluginPickIndex_]) ? 1
            : (next.pluginRequirement == CatalogLink::PluginRequirement::Required ? 0 : 1);
        return;
    }
    installAllStartQueue();
}

void FullCatalogScreen::resolveIndividualPluginChoice(bool install) {
    if (!pluginChoiceModal_) return;
    if (install && !guardCatalogAction()) return;
    const int itemIndex = pluginChoiceItemIndex_;
    const int linkIndex = pluginChoiceLinkIndex_;
    pluginChoiceModal_ = false;
    pluginChoiceWasInstalled_ = false;
    pluginChoiceAwaitRelease_ = true;
    pluginChoiceItemIndex_ = -1;
    pluginChoiceLinkIndex_ = -1;
    if (!install) {
        diagnostics::log("[UI] Single plugin install skipped by user");
        return;
    }
    if (installProgressActive_ || itemIndex < 0 || itemIndex >= (int)catalogView().size()) return;
    const CatalogItem& item = catalogView()[itemIndex];
    if (linkIndex < 0 || linkIndex >= (int)item.linkDetails.size()) return;
    const CatalogLink& link = item.linkDetails[linkIndex];
    if (!isPluginTypeLink(link) || !actionableLink(link) || !linkAction_) return;
    // Explicit consent to reinstall overrides the existing-file shortcut.
    diagnostics::log("[UI] Single plugin install/reinstall confirmed: " + link.name);
    if (linkAction_(item, link)) exitLinkNavigation();
    else showToast(::psvitaalive::L(::psvitaalive::TextId::ToastCouldNotStartInstall), 2200);
}


// Keep this infrequent queue-building path size-optimized; frame/render paths
// keep the project's existing performance-oriented compiler flags.
__attribute__((optimize("Os")))
void FullCatalogScreen::installAllStartQueue() {
    if (!guardCatalogAction()) { closeInstallAllWizard(true); return; }
    if (installAllItemIndex_ < 0 || installAllItemIndex_ >= (int)catalogView().size()) {
        closeInstallAllWizard(true);
        return;
    }
    const CatalogItem& item = catalogView()[installAllItemIndex_];
    installAllJobItem_ = item;
    installAllReportAppId_ = item.id;
    installAllReportTitleId_ = item.titleId;
    installAllReportAppName_ = item.name;
    installAllReportAppVersion_ = item.version;
    installAllQueue_.clear();
    installAllQueueLabels_.clear();
    installAllQueueResultIndices_.clear();
    installAllRevisionHasFiles_ = installAllChosenGameFiles_ >= 0 || installAllChosenDataFiles_ >= 0;
    installAllRevisionFilesOk_ = installAllRevisionHasFiles_;

    // Budget each actual queue entry when it is enqueued, never unselected
    // catalog alternatives. The same path handles manual and automatic picks.
    ::psvitaalive::InstallAllSpaceBudget spaceBudget;
    using LinkKind = ::psvitaalive::InstallAllSpaceLinkKind;
    auto pushIdx = [&](int di, const char* label, LinkKind kind) {
        if (di < 0 || di >= (int)item.linkDetails.size()) return;
        const CatalogLink& link = item.linkDetails[di];
        installAllQueue_.push_back(link);
        installAllQueueLabels_.push_back(label);
        const std::string name = link.name.empty() ? label : link.name;
        installAllQueueResultIndices_.push_back(installAllResults_.size());
        installAllResults_.push_back({name, "", InstallAllResultState::Pending});

        uint64_t bytes = parseUiSizeBytes(link.size);
        if (kind == LinkKind::App) {
            // item.size is a hint only for the matching primary download URL.
            // Never assign it to a different mirror or to Game/Data Files.
            bytes = ::psvitaalive::chooseSelectedLinkSizeBytes(
                bytes, parseUiSizeBytes(item.size), link.url, item.downloadUrl);
        }
        ::psvitaalive::addInstallAllSpaceEntry(spaceBudget, kind, bytes);
    };
    pushIdx(installAllChosenDownload_, ::psvitaalive::L(::psvitaalive::TextId::LabelAppVpk), LinkKind::App);
    pushIdx(installAllChosenGameFiles_, ::psvitaalive::L(::psvitaalive::TextId::MetaGameFiles), LinkKind::Extra);
    pushIdx(installAllChosenDataFiles_, ::psvitaalive::L(::psvitaalive::TextId::MetaDataFiles), LinkKind::Extra);
    installAllPluginInstalled_ = false;
    for (int di : installAllChosenPlugins_) {
        if (di < 0 || di >= (int)item.linkDetails.size()) continue;
        const CatalogLink& link = item.linkDetails[di];
        if (!isPluginTypeLink(link) || link.url.empty()) continue;
        // The user explicitly selected Install/Reinstall. Existing status
        // must not silently remove an approved plugin from the job queue.
        pushIdx(di, ::psvitaalive::L(::psvitaalive::TextId::MetaPlugin), LinkKind::Plugin);
    }
    if(queueGroup_ && !installAllQueue_.empty()) {
        const int accepted=queueGroup_(installAllJobItem_,installAllQueue_,installAllDataOnly_ ? ::psvitaalive::queue::UpdateKind::Data : installAllRevisionUpdate_ ? ::psvitaalive::queue::UpdateKind::All : ::psvitaalive::queue::UpdateKind::None);
        if(accepted>=0) { closeInstallAllWizard(accepted==0); return; }
    }
    installAllPluginCandidates_.clear();
    installAllPluginCandidateInstalled_.clear();
    installAllChosenPlugins_.clear();
    installAllPluginPickIndex_ = 0;
    installAllQueueIndex_ = 0;
    installAllLastOutcome_ = -1;
    installAllWaitingRecovery_ = false;
    installAllRecoveryStartUs_ = 0;
    installAllRecoveryResolved_ = false;
    installAllRecoveryAutoAttempted_ = false;
    installAllRecoveryAutoFailed_ = false;

    // One combined check BEFORE the first download, for exactly the links
    // selected by the user. Never disable the whole check because a single
    // selected link has no declared size: count all known ZIPs AND a reserve
    // for unknown links. HTTP headers still check an unknown real size before
    // the downloader writes the first payload byte.
    installAllRequiredBytes_ =
        ::psvitaalive::installAllQueueRequiredSpaceBytes(spaceBudget);
    installAllSpaceTemporary_=spaceBudget.appBytes || spaceBudget.extraBytes ||
        spaceBudget.unknownAppCount || spaceBudget.unknownExtraCount;
    installAllSpaceEstimate_=!spaceBudget.unknownSizeCount && !spaceBudget.pluginBytes ?
        ::psvitaalive::saturatingSpaceAdd(spaceBudget.appBytes,spaceBudget.extraBytes):0;
    if(installAllSpaceEstimate_==UINT64_MAX)installAllSpaceEstimate_=0;
    if (spaceBudget.unknownSizeCount)
        diagnostics::log("[UI] Install All preflight includes minimum reserve for " +
            std::to_string(spaceBudget.unknownSizeCount) +
            " link(s) with missing size; real HTTP size checked before payload");
    installAllFreeBytes_ = 0;
    installAllSpaceProbeFailed_ = false;
    if (installAllRequiredBytes_) {
        uint64_t total = 0;
        if (!::psvitaalive::StorageManager::queryUx0Space(installAllFreeBytes_, total)) {
            installAllSpaceProbeFailed_ = true;
            installAllPhase_ = InstallAllPhase::SpaceWarning;
            diagnostics::log("[UI] Install All blocked: cannot read actual ux0 free space");
            return;
        }
        if (installAllFreeBytes_ < installAllRequiredBytes_) {
            installAllPhase_ = InstallAllPhase::SpaceWarning;
            diagnostics::log("[UI] Install All insufficient space required=" +
                std::to_string(installAllRequiredBytes_) + " free=" +
                std::to_string(installAllFreeBytes_));
            return;
        }
    }
    diagnostics::log("[UI] Install All budget OK required=" +
        std::to_string(installAllRequiredBytes_) + " free=" +
        std::to_string(installAllFreeBytes_));
    diagnostics::log("[UI] Install All queued " + std::to_string(installAllQueue_.size()) +
                     " jobs, including selected plugins");
    installAllPhase_ = InstallAllPhase::Running;
    installAllStartNextStep();
}

bool FullCatalogScreen::installAllSpaceApproved() const {
    return installAllPhase_ == InstallAllPhase::Running &&
           !installAllSpaceProbeFailed_ &&
           installAllRequiredBytes_ > 0 &&
           installAllFreeBytes_ >= installAllRequiredBytes_;
}

void FullCatalogScreen::installAllStartNextStep() {
    if (installAllPhase_ != InstallAllPhase::Running || installAllWaitingRecovery_) return;
    // The active catalog/filter can rebuild after a successful VPK. Never use
    // its old selection index to launch later steps for a different app.
    const CatalogItem& item = installAllJobItem_;
    // A synchronous start refusal is a failure of this step, not the batch.
    while (installAllQueueIndex_ < installAllQueue_.size()) {
        const size_t index = installAllQueueIndex_;
        if (index >= installAllQueueResultIndices_.size() ||
            installAllQueueResultIndices_[index] >= installAllResults_.size()) {
            installAllFinishReport(true);
            return;
        }
        const CatalogLink& link = installAllQueue_[index];
        diagnostics::log("[UI] Install All step " + std::to_string(index + 1) + "/" +
                         std::to_string(installAllQueue_.size()) + " " +
                         installAllQueueLabels_[index] + " url=" + link.url);
        installAllLastOutcome_ = -1;
        if (linkAction_ && linkAction_(item, link)) return;
        if (isGameFilesTypeLink(link) || isDataFilesTypeLink(link))
            installAllRevisionFilesOk_ = false;
        InstallAllResult& result = installAllResults_[installAllQueueResultIndices_[index]];
        result.state = InstallAllResultState::Failed;
        result.detail = ::psvitaalive::L("ALL_REPORT_START_FAILED");
        result.failureReason = result.detail;
        result.fileName = link.name.empty() ? link.type : link.name;
        diagnostics::log("[UI] Install All failed to start step, continuing: " + result.name);
        if (installAcknowledge_) installAcknowledge_();
        ++installAllQueueIndex_;
    }
    installAllFinishReport();
}

void FullCatalogScreen::installAllFinishReport(bool aborted) {
    if (installAllPhase_ != InstallAllPhase::Running) return;
    if (aborted) {
        installAllRevisionFilesOk_ = false;
        for (auto& result : installAllResults_) {
            if (result.state == InstallAllResultState::Pending) {
                result.state = InstallAllResultState::NotAttempted;
                result.detail = ::psvitaalive::L("ALL_REPORT_NOT_ATTEMPTED");
            }
        }
    }
    // A successful Game/Data extraction may change files even if dr did
    // not change. Invalidate ONLY the installed-directory index for it.
    if (!aborted && installAllRevisionHasFiles_ && installAllRevisionFilesOk_)
        ::psvitaalive::storage::InstalledDataManager::invalidateCachedTitle(
            installAllJobItem_.titleId);
    // Record only if all selected Game/Data ZIP steps completed successfully.
    // The VPK receipt is independent, and no failed/cancelled data batch is marked current.
    if (!aborted && installAllRevisionHasFiles_ && installAllRevisionFilesOk_ &&
        installAllJobItem_.dataRevision > 0) {
        if (!::psvitaalive::update::InstalledReleaseTracker::writeDataRevision(
                installAllJobItem_.titleId, installAllJobItem_.id,
                installAllJobItem_.dataRevision)) {
            diagnostics::log("[UI] data revision receipt could not be written: " +
                             installAllJobItem_.titleId);
        } else {
            diagnostics::log("[UI] data revision " +
                             std::to_string(installAllJobItem_.dataRevision) +
                             " installed for " + installAllJobItem_.titleId);
            invalidateInstallStatus(installAllJobItem_.titleId);
            if (isInstallStateFilter()) rebuildFilteredItems();
        }
    }
    installAllRevisionHasFiles_ = false;
    installAllRevisionFilesOk_ = false;
    if (installAcknowledge_) installAcknowledge_();
    installAllPhase_ = InstallAllPhase::Summary;
    installAllSummarySelected_ = 0;
    installAllWaitingRecovery_ = false;
    installAllRecoveryStartUs_ = 0;
    installAllRecoveryResolved_ = false;
    installAllLastOutcome_ = -1;
    installAllQueue_.clear();
    installAllQueueLabels_.clear();
    installAllQueueResultIndices_.clear();
    installAllJobItem_ = CatalogItem{};
    installAllItemIndex_ = -1;
    diagnostics::log("[UI] Install All summary ready: " +
                     std::to_string(installAllResults_.size()) +
                     " results, reboot=" + std::to_string(installAllPluginInstalled_ ? 1 : 0));
}

void FullCatalogScreen::installAllResolveRecovery(bool keep) {
    if (installAllPhase_ != InstallAllPhase::Running ||
        !installAllWaitingRecovery_ || installAllRecoveryResolved_ ||
        installAllQueueIndex_ >= installAllQueueResultIndices_.size()) return;
    std::string savedPath;
    const bool ok = installZipRecovery_ && installZipRecovery_(keep, savedPath);
    if (!ok) {
        showToast(::psvitaalive::L(keep ? "ZIP_RECOVERY_KEEP_FAILED" : "ZIP_RECOVERY_DELETE_FAILED"), 3400);
        return;
    }
    InstallAllResult& result = installAllResults_[installAllQueueResultIndices_[installAllQueueIndex_]];
    result.state = keep ? InstallAllResultState::Kept : InstallAllResultState::Deleted;
    result.savedZipPath = keep ? savedPath : std::string();
    result.autoKept = keep && installAllRecoveryAutoAttempted_ &&
                      !installAllRecoveryAutoFailed_;
    result.keepConfirmed = keep && !result.autoKept;
    result.detail = keep ? savedPath : ::psvitaalive::L("ALL_REPORT_FILE_REMOVED");
    installAllRecoveryResolved_ = true;
    installAllRecoveryStartUs_ = 0;
    diagnostics::log(std::string("[UI] Install All ZIP extraction failed; archive ") +
                     (keep ? "kept at " + savedPath : "deleted"));
    showToast(::psvitaalive::L(keep ? "ZIP_RECOVERY_KEPT" : "ZIP_RECOVERY_DELETED"), 2700);
    // Installer acknowledges recovery on success. Advance only when its
    // status becomes Idle on the following UI cycle.
}



bool FullCatalogScreen::canReportInstallAllResult(int index) const {
    if(installAllPhase_ != InstallAllPhase::Summary || index<0 ||
       index >= static_cast<int>(installAllResults_.size())) return false;
    const InstallAllResult& entry = installAllResults_[index];
    // "Kept" and "Deleted" are extraction failures whose recovery decision
    // must never obscure the original reason for a later bug report.
    const bool failed = entry.state == InstallAllResultState::Failed ||
        entry.state == InstallAllResultState::Kept ||
        entry.state == InstallAllResultState::Deleted;
    const std::string& why = entry.failureReason.empty() ? entry.detail : entry.failureReason;
    return failed && !entry.reported && !why.empty() &&
        !isNonReportableInstallError(why) && !isInsufficientSpaceError(why);
}
void FullCatalogScreen::sendInstallAllResultReport(int index) {
    if(!canReportInstallAllResult(index)) return;
    if(reportBusy_.load() || reportThread_>=0 || reportUiState_==1) {
        showToast(::psvitaalive::L("ALL_REPORT_SENDING"),1800);
        return;
    }
    const InstallAllResult& entry = installAllResults_[index];
    const std::string why = entry.failureReason.empty() ? entry.detail : entry.failureReason;
    // Do not send download URLs, other batch steps or local ZIP saved paths.
    // The reporter's normal diagnostics/policies continue to apply.
    const std::string context = "Install All step " + std::to_string(index+1) +
        "/" + std::to_string(installAllResults_.size()) +
        " | step=" + entry.name + " | error=" + why;
    ReportTargetOverrides target;
    target.appName = installAllReportAppName_;
    target.titleId = installAllReportTitleId_;
    target.version = installAllReportAppVersion_;
    target.fileName = entry.fileName.empty() ? entry.name : entry.fileName;
    // Reset the previous step's completed chip state. Otherwise an early
    // rejection from the existing policy could be misread as this step sent.
    reportUiState_=0;
    trySendErrorReport("Install All step failed",context,&target);
    if(reportUiState_==1) {
        installAllReportSendingIndex_=index;
        installAllReportSendingGeneration_=installAllReportGeneration_;
    } else if(reportUiState_==2) {
        // Synchronous fallback when the worker could not be created.
        installAllResults_[index].reported=true;
    }
}

void FullCatalogScreen::installAllSummaryZipChoice(bool keep) {
    if (installAllPhase_ != InstallAllPhase::Summary ||
        installAllSummarySelected_ < 0 ||
        installAllSummarySelected_ >= static_cast<int>(installAllResults_.size())) return;
    InstallAllResult& result = installAllResults_[installAllSummarySelected_];
    if (result.state != InstallAllResultState::Kept ||
        result.savedZipPath.empty()) return;

    if (keep) {
        // Reconfirm keeping the retained manual archive without moving it.
        installAllSummaryDeleteConfirm_ = false;
        result.keepConfirmed = true;
        result.autoKept = false;
        showToast(::psvitaalive::L("ALL_REPORT_KEEP_CONFIRMED"), 2600);
        return;
    }
    if (!installAllSummaryDeleteConfirm_) {
        installAllSummaryDeleteConfirm_ = true;
        installAllSummaryDeleteFocus_ = 1; // cancel by default
        return;
    }
    // Second explicit confirmation. The installer revalidates app identity and
    // metadata before deleting: never delete arbitrary paths from UI strings.
    const bool removed = deleteSavedZip_ && deleteSavedZip_(
        installAllReportAppId_, installAllReportTitleId_, result.savedZipPath);
    installAllSummaryDeleteConfirm_ = false;
    if (!removed) {
        showToast(::psvitaalive::L("ALL_REPORT_DELETE_FAILED"), 3800);
        diagnostics::log("[UI] Install All summary: saved ZIP delete failed");
        return;
    }
    result.state = InstallAllResultState::Deleted;
    result.savedZipPath.clear();
    result.detail = ::psvitaalive::L("ALL_REPORT_FILE_REMOVED");
    result.autoKept = false;
    result.keepConfirmed = false;
    diagnostics::log("[UI] Install All summary: saved ZIP deleted after confirmation");
    showToast(::psvitaalive::L("ALL_REPORT_ZIP_DELETED"), 3000);
}

void FullCatalogScreen::installAllTryAdvanceFromProgress(int outcome, bool needsReboot) {
    if (installAllPhase_ != InstallAllPhase::Running) return;
    if (installAllWaitingRecovery_) {
        if (installAllRecoveryResolved_ && outcome == 0 && !installProgressActive_ &&
            installAllQueueIndex_ < installAllQueueResultIndices_.size()) {
            // The user has kept/deleted the archive; the installer is now idle.
            installAllWaitingRecovery_ = false;
            installAllRecoveryResolved_ = false;
            installAllRecoveryAutoAttempted_ = false;
            installAllRecoveryAutoFailed_ = false;
            ++installAllQueueIndex_;
            installAllStartNextStep();
        }
        return;
    }
    if (outcome == 0 || outcome == installAllLastOutcome_) return;
    installAllLastOutcome_ = outcome;
    if (installAllQueueIndex_ >= installAllQueueResultIndices_.size()) {
        installAllFinishReport(true);
        return;
    }
    const size_t index = installAllQueueIndex_;
    InstallAllResult& result = installAllResults_[installAllQueueResultIndices_[index]];
    const CatalogLink& link = installAllQueue_[index];

    if (outcome != 1 && (isGameFilesTypeLink(link) || isDataFilesTypeLink(link)))
        installAllRevisionFilesOk_ = false;
    if (outcome == 1) {
        // An install-success callback is authoritative for this job only.
        // LiveArea verification is separate: never infer it from downloaded bytes.
        result.state = isDownloadTypeLink(link) && installLiveAreaOk_
            ? InstallAllResultState::Verified : InstallAllResultState::Completed;
        if (isPluginTypeLink(link)) {
            result.detail = link.line.empty() ? pluginInstallFilePath(link) : link.line;
            if (needsReboot) installAllPluginInstalled_ = true;
        } else if (isGameFilesTypeLink(link) || isDataFilesTypeLink(link)) {
            result.detail = link.extractPath.empty() ? installResultPath_ : link.extractPath;
        } else {
            result.detail = installResultTitleId_.empty() ? installResultPath_ : installResultTitleId_;
        }
        diagnostics::log("[UI] Install All completed step: " + result.name);
    } else if (outcome == 2) {
        // ZIP recovery must remain interactive until the user decides Keep/Delete.
        if (installZipRecoveryAvailable_) {
            installAllWaitingRecovery_ = true;
            installAllRecoveryStartUs_ = sceKernelGetProcessTimeWide();
            if (installAllRecoveryStartUs_ == 0) installAllRecoveryStartUs_ = 1;
            installAllRecoveryResolved_ = false;
            installAllRecoveryAutoAttempted_ = false;
            installAllRecoveryAutoFailed_ = false;
            result.detail = installProgressMessage_;
            result.failureReason = installProgressMessage_;
            result.fileName = installProgressFile_;
            diagnostics::log("[UI] Install All paused for ZIP Keep/Delete: " + result.name);
            return;
        }
        result.state = InstallAllResultState::Failed;
        result.detail = installProgressStage_ + ": " + installProgressMessage_;
        result.failureReason = result.detail;
        result.fileName = installProgressFile_;
        diagnostics::log("[UI] Install All failed step, continuing: " + result.name +
                         " reason=" + result.detail);
    } else if (outcome == 3) {
        // Deliberate user cancellation ends the batch; ordinary errors do not.
        result.state = InstallAllResultState::Cancelled;
        result.detail = installProgressMessage_;
        diagnostics::log("[UI] Install All explicitly cancelled at: " + result.name);
        installAllFinishReport(true);
        return;
    } else return;

    if (installAcknowledge_) installAcknowledge_();
    ++installAllQueueIndex_;
    installAllStartNextStep();
}


void FullCatalogScreen::refreshPluginChoiceConflicts(const CatalogLink& link) {
    pluginChoiceConflicts_.clear();
    pluginChoiceScrollLine_ = 0;
    pluginChoiceMaxScrollLine_ = 0;
    // Catalog Plugin links only: the essential-plugin flow is untouched.
    if (!isPluginTypeLink(link)) return;
    std::string plugin = pluginInstallFilePath(link);
    const size_t slash = plugin.find_last_of("/\\");
    if (slash != std::string::npos) plugin = plugin.substr(slash + 1);
    for (char& c : plugin)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (plugin != "ioplus.skprx" && plugin != "capunlocker.skprx") return;
    const std::vector<std::string> active =
        ::psvitaalive::PluginDetector::activeKernelPluginBasenames();
    auto has = [&](const char* name) {
        for (const std::string& found : active)
            if (found == name) return true;
        return false;
    };
    if (plugin == "ioplus.skprx") {
        // Reported issue with kuio in some configurations.
        if (has("kuio.skprx")) pluginChoiceConflicts_.push_back("kuio.skprx");
        // v-kaio provides overlapping ioPlus functionality.
        if (has("kaio.skprx") || has("v-kaio.skprx"))
            pluginChoiceConflicts_.push_back("v-kaio");
    } else {
        // Legacy predecessor of CapUnlocker: avoid duplicate functionality.
        if (has("coreunlocker80000h.skprx"))
            pluginChoiceConflicts_.push_back("CoreUnlocker80000H");
    }
}

void FullCatalogScreen::drawPluginChoiceOverlay() {
    const CatalogItem* item = nullptr;
    const CatalogLink* link = nullptr;
    int focus = 0;
    size_t step = 0, total = 0;
    bool installed = false;
    if (pluginChoiceModal_) {
        if (pluginChoiceItemIndex_ < 0 || pluginChoiceItemIndex_ >= (int)catalogView().size()) return;
        item = &catalogView()[pluginChoiceItemIndex_];
        if (pluginChoiceLinkIndex_ < 0 || pluginChoiceLinkIndex_ >= (int)item->linkDetails.size()) return;
        link = &item->linkDetails[pluginChoiceLinkIndex_];
        focus = pluginChoiceFocus_;
        installed = pluginChoiceWasInstalled_;
    } else if (installAllPhase_ == InstallAllPhase::PickPlugin) {
        if (installAllItemIndex_ < 0 || installAllItemIndex_ >= (int)catalogView().size() ||
            installAllPluginPickIndex_ >= installAllPluginCandidates_.size()) return;
        item = &catalogView()[installAllItemIndex_];
        const int di = installAllPluginCandidates_[installAllPluginPickIndex_];
        if (di < 0 || di >= (int)item->linkDetails.size()) return;
        link = &item->linkDetails[di];
        focus = installAllFocus_;
        installed = installAllPluginPickIndex_ < installAllPluginCandidateInstalled_.size() &&
            installAllPluginCandidateInstalled_[installAllPluginPickIndex_];
        step = installAllPluginPickIndex_ + 1;
        total = installAllPluginCandidates_.size();
    } else return;

    const int w = 820, h = 460;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 185));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE2);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, SURFACE2);
        vita2d_draw_rectangle(x, y, w, 3, ACCENT);
        vita2d_draw_rectangle(x, y + h - 1, w, 1, BORDER);
        vita2d_draw_rectangle(x, y, 1, h, BORDER);
        vita2d_draw_rectangle(x + w - 1, y, 1, h, BORDER);
    }

    ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 42, ACCENT, 1.16f,
        ::psvitaalive::L(installed ? "PLUGIN_REINSTALL_TITLE" : "PLUGIN_CONFIRM_TITLE"));
    if (total > 0) {
        const std::string position = std::string(::psvitaalive::L(::psvitaalive::TextId::MetaPlugin)) +
            " " + std::to_string(step) + " / " + std::to_string(total);
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, 0.73f, position.c_str());
        ::psvitaalive::ui::uiDrawText(&font_, x + w - tw - 28, y + 40, DIM, 0.73f, position.c_str());
    }
    const std::string name = link->name.empty() ? link->type : link->name;
    ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 91, WHITE, 0.99f,
        ellipsize(name, 47).c_str());

    // The warning is FIRST, then the existing required/optional/reinstall text.
    // Only this content viewport scrolls; button hitboxes stay fixed.
    struct ChoiceLine { std::string text; unsigned color; float scale; };
    std::vector<ChoiceLine> rows;
    auto appendWrapped = [&](const std::string& value, unsigned color, float scale) {
        const auto parts = wrapTextToWidth(&font_, scale, value, w - 76);
        for (const std::string& part : parts) rows.push_back({part, color, scale});
    };
    if (!pluginChoiceConflicts_.empty()) {
        appendWrapped(::psvitaalive::L("PLUGIN_CONFLICT_HEADING"), ACCENT, 0.83f);
        appendWrapped(::psvitaalive::L("PLUGIN_CONFLICT_DETECTED"), WHITE, 0.76f);
        for (const std::string& other : pluginChoiceConflicts_)
            appendWrapped(std::string("- ") + other, WHITE, 0.78f);
        appendWrapped(::psvitaalive::L("PLUGIN_CONFLICT_WARNING"), TEXT, 0.74f);
        rows.push_back({"", TEXT, 0.73f});
    }

    using Requirement = CatalogLink::PluginRequirement;
    const bool required = link->pluginRequirement == Requirement::Required;
    const bool optional = link->pluginRequirement == Requirement::Optional;
    const char* status = ::psvitaalive::L(required ? "PLUGIN_REQUIREMENT_REQUIRED" :
        optional ? "PLUGIN_REQUIREMENT_OPTIONAL" : "PLUGIN_REQUIREMENT_UNSPECIFIED");
    appendWrapped(status, required ? ACCENT : DIM, 0.82f);
    const char* line1 = ::psvitaalive::L(installed ? "PLUGIN_REINSTALL_MESSAGE_1" :
        (required ? "PLUGIN_CONFIRM_REQUIRED_1" :
         optional ? "PLUGIN_CONFIRM_OPTIONAL_1" : "PLUGIN_CONFIRM_UNKNOWN_1"));
    const char* line2 = ::psvitaalive::L(installed ? "PLUGIN_REINSTALL_MESSAGE_2" :
        (required ? "PLUGIN_CONFIRM_REQUIRED_2" :
         optional ? "PLUGIN_CONFIRM_OPTIONAL_2" : "PLUGIN_CONFIRM_UNKNOWN_2"));
    appendWrapped(line1, TEXT, 0.76f);
    appendWrapped(line2, TEXT, 0.76f);
    if (installed)
        appendWrapped(::psvitaalive::L("PLUGIN_REINSTALL_MESSAGE_3"), TEXT, 0.76f);

    constexpr int visibleRows = 7;
    constexpr int rowHeight = 26;
    pluginChoiceMaxScrollLine_ = std::max(0, static_cast<int>(rows.size()) - visibleRows);
    pluginChoiceScrollLine_ = std::max(0, std::min(pluginChoiceScrollLine_, pluginChoiceMaxScrollLine_));
    for (int row = 0; row < visibleRows; ++row) {
        const int idx = pluginChoiceScrollLine_ + row;
        if (idx >= static_cast<int>(rows.size())) break;
        if (!rows[idx].text.empty())
            ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 145 + row * rowHeight,
                rows[idx].color, rows[idx].scale, rows[idx].text.c_str());
    }
    if (pluginChoiceMaxScrollLine_ > 0) {
        const std::string hint = ::psvitaalive::L("PLUGIN_CONFLICT_SCROLL");
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, 0.69f, hint.c_str());
        ::psvitaalive::ui::uiDrawText(&font_, x + (w - tw) / 2, y + 336, DIM, 0.69f, hint.c_str());
    }

    const int bw = 300, bh = 55, by = y + h - 96;
    const int bxInstall = x + 28, bxSkip = x + w - 28 - bw;
    const char* buttons[] = {
        ::psvitaalive::L(installed ? "PLUGIN_REINSTALL_BUTTON" : "PLUGIN_CONFIRM_INSTALL"),
        ::psvitaalive::L("PLUGIN_CONFIRM_SKIP")
    };
    const int buttonXs[] = {bxInstall, bxSkip};
    for (int i = 0; i < 2; ++i) {
        const bool selected = focus == i;
        skin::surface(skin::ui_atlas::ui_button_secondary,buttonXs[i], by, bw, bh, selected ? ACCENT : SURFACE);
        
        const float sc = 0.85f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, buttons[i]);
        ::psvitaalive::ui::uiDrawText(&font_, buttonXs[i] + (bw - tw) / 2, by + 37,
            selected ? BG : WHITE, sc, buttons[i]);
    }
    ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + h - 18, DIM, 0.68f,
        ::psvitaalive::L("PLUGIN_CONFIRM_NAV"));
}



void FullCatalogScreen::drawInstallAllSummary() {
    if (installAllPhase_ != InstallAllPhase::Summary) return;
    constexpr int w=900,h=508,visible=3,rowH=75;
    const int x=(SCREEN_W-w)/2,y=(SCREEN_H-h)/2;
    constexpr int buttonW=136,buttonH=32;
    vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,205));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE2);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x,y,w,h,SURFACE2);
        vita2d_draw_rectangle(x,y,w,3,ACCENT);
    }
    ::psvitaalive::ui::uiDrawText(&font_,x+24,y+43,ACCENT,1.18f,
        ::psvitaalive::L("ALL_REPORT_TITLE"));

    int successes=0,issues=0;
    bool anyKept=false;
    for(const auto& e:installAllResults_) {
        if(e.state==InstallAllResultState::Verified ||
           e.state==InstallAllResultState::Completed) ++successes;
        if(e.state==InstallAllResultState::Failed ||
           e.state==InstallAllResultState::Kept ||
           e.state==InstallAllResultState::Deleted ||
           e.state==InstallAllResultState::Cancelled ||
           e.state==InstallAllResultState::NotAttempted) ++issues;
        if(e.state==InstallAllResultState::Kept && !e.savedZipPath.empty())
            anyKept=true;
    }
    // Separate counters: avoid the old single line of tiny crowded text.
    char countText[90];
    sceClibSnprintf(countText,sizeof(countText),"%s: %d",
        ::psvitaalive::L("ALL_REPORT_OK_COUNT"),successes);
    ::psvitaalive::ui::uiDrawText(&font_,x+25,y+83,WHITE,.82f,countText);
    sceClibSnprintf(countText,sizeof(countText),"%s: %d",
        ::psvitaalive::L("ALL_REPORT_ISSUES_COUNT"),issues);
    ::psvitaalive::ui::uiDrawText(&font_,x+300,y+83,
        issues?RGBA8(0xF5,0x96,0x59,255):TEXT,.82f,countText);
    const int start=std::max(0,installAllSummarySelected_-visible+1);
    if(installAllResults_.size()>static_cast<size_t>(visible)) {
        const std::string page=std::to_string(installAllSummarySelected_+1)+
            " / "+std::to_string(installAllResults_.size());
        const int pw=::psvitaalive::ui::uiTextWidth(&font_,.73f,page.c_str());
        ::psvitaalive::ui::uiDrawText(&font_,x+w-pw-27,y+83,DIM,.73f,page.c_str());
    }
    const int rowTop=y+103;
    for(int n=0;n<visible;++n) {
        const int index=start+n;
        if(index>=static_cast<int>(installAllResults_.size())) break;
        const InstallAllResult& entry=installAllResults_[index];
        const bool focused=index==installAllSummarySelected_;
        const int rx=x+22,ry=rowTop+n*rowH,rw=w-44;
        skin::surface(skin::ui_atlas::ui_card,rx,ry,rw,rowH-5,SURFACE);
        if(focused) skin::focus(rx,ry,rw,rowH-5,ACCENT);
        const char* state=::psvitaalive::L("ALL_REPORT_PENDING");
        switch(entry.state) {
            case InstallAllResultState::Completed: state=::psvitaalive::L("ALL_REPORT_COMPLETED");break;
            case InstallAllResultState::Verified: state=::psvitaalive::L("ALL_REPORT_VERIFIED");break;
            case InstallAllResultState::Failed: state=::psvitaalive::L("ALL_REPORT_FAILED");break;
            case InstallAllResultState::Kept:
                state=::psvitaalive::L(entry.autoKept?"ALL_REPORT_AUTO_KEPT":"ALL_REPORT_KEPT");break;
            case InstallAllResultState::Deleted: state=::psvitaalive::L("ALL_REPORT_DELETED");break;
            case InstallAllResultState::Skipped: state=::psvitaalive::L("ALL_REPORT_SKIPPED");break;
            case InstallAllResultState::AlreadyInstalled: state=::psvitaalive::L("ALL_REPORT_ALREADY");break;
            case InstallAllResultState::Cancelled: state=::psvitaalive::L("ALL_REPORT_CANCELLED");break;
            case InstallAllResultState::NotAttempted: state=::psvitaalive::L("ALL_REPORT_NOT_ATTEMPTED");break;
            default:break;
        }
        // The title and its status are separate, sizeable text columns.
        const int statusW=::psvitaalive::ui::uiTextWidth(&font_,.76f,state);
        vita2d_set_clip_rectangle(rx+14,ry+2,
                                  rx+rw-std::min(275,statusW+30),ry+32);
        ::psvitaalive::ui::uiDrawText(&font_,rx+16,ry+27,
            focused?WHITE:TEXT,.89f,entry.name.c_str());
        vita2d_disable_clipping();
        ::psvitaalive::ui::uiDrawText(&font_,rx+rw-statusW-15,ry+26,
            (entry.state==InstallAllResultState::Failed)?RGBA8(0xF5,0x96,0x59,255):
            (focused?ACCENT:DIM),.76f,state);

        const std::string detail=entry.detail.empty()?
            std::string(::psvitaalive::L("ALL_REPORT_NO_DETAIL")):entry.detail;
        const bool sending=index==installAllReportSendingIndex_ &&
            reportBusy_.load();
        const bool reported=entry.reported;
        const bool reportable=canReportInstallAllResult(index);
        const bool showReport=sending || reported || reportable;
        const int bx=rx+rw-buttonW-12,by=ry+36;
        const int detailRight=showReport?bx-9:rx+rw-12;
        vita2d_set_clip_rectangle(rx+14,ry+33,detailRight,ry+rowH-6);
        // Long extraction errors remain readable on focus instead of being
        // silently truncated. The marquee is clipped to THIS step's detail.
        drawMarqueeText(&font_,rx+16,ry+57,
            std::max(20,detailRight-(rx+18)),DIM,.76f,detail,focused,
            rx+14,ry+33,detailRight,ry+rowH-6);
        vita2d_disable_clipping();
        if(showReport) {
            const unsigned fill=reported?SURFACE2:
                sending?BORDER:RGBA8(0xAD,0x36,0x41,255);
            skin::surface(skin::ui_atlas::ui_button_secondary,bx,by,buttonW,buttonH,fill);
            const char* lab=::psvitaalive::L(reported?"ALL_REPORT_SENT":
                sending?"ALL_REPORT_SENDING":"ALL_REPORT_ACTION_REPORT");
            float scale=.79f;
            while(scale>.59f &&
                  ::psvitaalive::ui::uiTextWidth(&font_,scale,lab)>buttonW-10)
                scale-=.02f;
            if (focused && reportable && !sending && !reported)
                skin::action(&font_,bx,by,buttonW,buttonH,WHITE,.79f,skin::controls_atlas::ctrl_select,lab,lab);
            else {
                const int tw=::psvitaalive::ui::uiTextWidth(&font_,scale,lab);
                ::psvitaalive::ui::uiDrawText(&font_,bx+(buttonW-tw)/2,by+22,reported?ACCENT:WHITE,scale,lab);
            }
        }
    }
    // Keep ZIP-recovery actions from the existing flow; reporting does not
    // confirm, delete, or otherwise modify a saved manual ZIP.
    const bool chosenKept=installAllSummarySelected_>=0 &&
        installAllSummarySelected_<static_cast<int>(installAllResults_.size()) &&
        installAllResults_[installAllSummarySelected_].state==InstallAllResultState::Kept &&
        !installAllResults_[installAllSummarySelected_].savedZipPath.empty();
    if(anyKept) {
        ::psvitaalive::ui::uiDrawText(&font_,x+28,y+343,DIM,.72f,
            ::psvitaalive::L(chosenKept?"ALL_REPORT_ZIP_CHOOSE":"ALL_REPORT_ZIP_SELECT"));
        const int bx0=x+25,bx1=x+475,by=y+352,bw=400,bh=40;
        skin::surface(skin::ui_atlas::ui_button_secondary,bx0,by,bw,bh,chosenKept?ACCENT:SURFACE);
        skin::surface(skin::ui_atlas::ui_button_secondary,bx1,by,bw,bh,
            chosenKept?RGBA8(0xAA,0x37,0x42,255):SURFACE);
        const char* keepLab=::psvitaalive::L("ALL_REPORT_KEEP_ZIP");
        const char* deleteLab=::psvitaalive::L("ALL_REPORT_DELETE_ZIP");
        if (chosenKept) {
            skin::action(&font_,bx0,by,bw,bh,BG,.80f,skin::controls_atlas::ctrl_triangle_classic,keepLab,keepLab);
            skin::action(&font_,bx1,by,bw,bh,WHITE,.80f,skin::controls_atlas::ctrl_square_classic,deleteLab,deleteLab);
        } else {
            skin::hint(&font_,bx0+8,by+27,bw-16,DIM,.80f,keepLab,true);
            skin::hint(&font_,bx1+8,by+27,bw-16,DIM,.80f,deleteLab,true);
        }
    }
    if(installAllPluginInstalled_) {
        // With limited space below three result rows and optional ZIP actions,
        // reuse the existing two-line summary area for reboot AND L recovery.
        // The Restart button and its gamepad/touch hitboxes stay fixed.
        skin::surface(skin::ui_atlas::ui_panel_inset,x+22,y+397,w-44,45,SURFACE);
        auto drawSummaryLine = [&](int baseline, unsigned color, float scale,
                                   const char* value) {
            const int maxWidth = w - 70;
            while (scale > 0.60f &&
                   ::psvitaalive::ui::uiTextWidth(&font_, scale, value) > maxWidth)
                scale -= 0.02f;
            ::psvitaalive::ui::uiDrawText(&font_,x+35,baseline,color,scale,value);
        };
        drawSummaryLine(y+415,WHITE,.74f,::psvitaalive::L("ALL_REPORT_REBOOT_1"));
        drawSummaryLine(y+438,ACCENT,.74f,::psvitaalive::L("ALL_REPORT_REBOOT_2"));
    } else {
        skin::hint(&font_,x+27,y+417,w-54,TEXT,.78f,::psvitaalive::L("ALL_REPORT_SELECT_REPORT_HINT"),false,26);
    }
    const int bw=370,bh=42,bx=x+(w-bw)/2,by=y+448;
    skin::surface(skin::ui_atlas::ui_button_secondary,bx,by,bw,bh,ACCENT);
    const char* action=::psvitaalive::L(
        installAllPluginInstalled_?"ALL_REPORT_RESTART":"ALL_REPORT_CONTINUE");
    skin::action(&font_,bx,by,bw,bh,BG,.90f,skin::controls_atlas::ctrl_cross_classic,action,action);

    if (installAllSummaryDeleteConfirm_) {
        const int dw = 700, dh = 245, dx = (SCREEN_W - dw) / 2;
        const int dy = y + 122;
        vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 160));
        skin::surface(skin::ui_atlas::ui_dialog,dx,dy,dw,dh,SURFACE2);
        skin::focus(dx,dy,dw,dh,ACCENT);
        ::psvitaalive::ui::uiDrawText(&font_, dx + 25, dy + 42, ACCENT, 1.04f,
            ::psvitaalive::L("ALL_REPORT_DELETE_CONFIRM_TITLE"));
        ::psvitaalive::ui::uiDrawText(&font_, dx + 25, dy + 90, TEXT, 0.76f,
            ::psvitaalive::L("ALL_REPORT_DELETE_CONFIRM_WARNING"));
        const int btnW = 260, btnH = 46, btnY = y + 282;
        const int xs[] = {dx + 36, dx + dw - 36 - btnW};
        for (int i = 0; i < 2; ++i) {
            const bool focused = installAllSummaryDeleteFocus_ == i;
            skin::surface(skin::ui_atlas::ui_button_secondary,xs[i], btnY, btnW, btnH, focused ? ACCENT : SURFACE);
            const char* lab = ::psvitaalive::L(
                i == 0 ? "ALL_REPORT_DELETE_CONFIRM_YES" : "ALL_REPORT_DELETE_CONFIRM_NO");
            if(focused) skin::action(&font_,xs[i],btnY,btnW,btnH,BG,.78f,skin::controls_atlas::ctrl_cross_classic,lab,lab);
            else skin::hint(&font_,xs[i]+8,btnY+31,btnW-16,WHITE,.78f,lab,true);
        }
    }

}

void FullCatalogScreen::drawSpaceWarningBody(int x,int y,int w,int h,int start,
    uint64_t required,uint64_t free,uint64_t estimate,bool temporary,bool unreadable,
    const std::string& mount,unsigned emphasis) {
    const bool storage=spaceWarningStorageAvailable();
    const bool web=spaceWarningWebTarget()!=nullptr;
    const SpaceWarningButtons b(x,y,w,h,storage,web);
    const int inner=w-56;
    std::vector<std::pair<std::string,unsigned>> rows;
    rows.emplace_back(::psvitaalive::L(unreadable?"ALL_SPACE_READ_FAILED":
        temporary?"SPACE_WARN_EXPLAIN":"INSTALL_ERR_SPACE_WHY"),TEXT);
    if(temporary && !unreadable)rows.emplace_back(::psvitaalive::L("SPACE_WARN_TEMPORARY"),WHITE);
    if(required>free && !unreadable) {
        rows.emplace_back(std::string(::psvitaalive::L("SPACE_WARN_REQUIRED"))+": "+formatBytesShort(required),WHITE);
        rows.emplace_back(std::string(::psvitaalive::L("SPACE_WARN_AVAILABLE"))+
            (mount.empty()?"":" ("+mount+")")+": "+formatBytesShort(free),WHITE);
        rows.emplace_back(std::string(::psvitaalive::L("SPACE_WARN_MISSING"))+": "+formatBytesShort(required-free),emphasis);
        if(estimate)rows.emplace_back(std::string(::psvitaalive::L("SPACE_WARN_FINAL"))+": ~"+formatBytesShort(estimate),WHITE);
    } else if(!unreadable) rows.emplace_back(::psvitaalive::L("INSTALL_ERR_SPACE_ACTION"),WHITE);
    // Fit the existing dialog using the active typeface and user font scale.
    float scale=1.05f;
    int lineH=29;
    std::vector<std::vector<std::string>> lines;
    for(int attempt=0;attempt<30;++attempt) {
        lines.clear();
        lineH=std::max(22,static_cast<int>(29.f*scale*getUiFontScalePercent()/100.f));
        int count=0;
        for(const auto& row:rows) {
            lines.push_back(wrapTextToWidth(&font_,scale,row.first,inner));
            count+=static_cast<int>(lines.back().size());
        }
        if(count*lineH+8<=b.y-start-8 || scale<=.72f)break;
        scale-=.025f;
    }
    int baseline=start+lineH-5;
    for(size_t i=0;i<rows.size();++i)
        for(const auto& line:lines[i]) {
            ::psvitaalive::ui::uiDrawText(&font_,x+28,baseline,rows[i].second,scale,line.c_str());
            baseline+=lineH;
        }
    if(storage) {
        skin::surface(skin::ui_atlas::ui_button_primary,b.storageX,b.y,b.storageW,b.h,ACCENT);
        skin::action(&font_,b.storageX,b.y,b.storageW,b.h,BG,1.02f,skin::controls_atlas::ctrl_cross_classic,
            ::psvitaalive::L("STORAGE_OPEN_HINT"),::psvitaalive::L("STORAGE_OPEN_HINT"));
    }
    if(web) {
        skin::surface(skin::ui_atlas::ui_button_secondary,b.webX,b.y,b.webW,b.h,SURFACE2);
        skin::focus(b.webX,b.y,b.webW,b.h,BORDER);
        const char* label=::psvitaalive::L("SPACE_WARN_WEB");
        skin::action(&font_,b.webX,b.y,b.webW,b.h,WHITE,1.02f,
            skin::controls_atlas::ctrl_triangle_classic,label,label);
    }
    skin::surface(skin::ui_atlas::ui_button_secondary,b.closeX,b.y,b.closeW,b.h,SURFACE2);
    skin::focus(b.closeX,b.y,b.closeW,b.h,BORDER);
    skin::action(&font_,b.closeX,b.y,b.closeW,b.h,WHITE,1.02f,skin::controls_atlas::ctrl_circle_classic,
        ::psvitaalive::L("ALL_SPACE_CLOSE"),::psvitaalive::L(::psvitaalive::TextId::BtnOClose));
}
void FullCatalogScreen::drawAdmissionSpaceWarning() {
    const int w=900,h=508,x=(SCREEN_W-w)/2,y=(SCREEN_H-h)/2;
    const unsigned red=RGBA8(0xE0,0x32,0x32,255);
    vita2d_disable_clipping();
    vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,180));
    skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,PANEL);
    skin::focus(x,y,w,h,withAlpha(red,180));
    drawMarqueeText(&font_,x+28,y+42,w-56,red,.98f,admissionSpaceNotice_.name,false);
    drawMarqueeText(&font_,x+28,y+83,w-56,red,1.28f,::psvitaalive::L("SPACE_WARN_TITLE"),false);
    if(!admissionSpaceNotice_.file.empty())
        drawMarqueeText(&font_,x+28,y+120,w-56,WHITE,.98f,
            std::string(::psvitaalive::L(::psvitaalive::TextId::LabelFile))+": "+admissionSpaceNotice_.file,false);
    drawSpaceWarningBody(x,y,w,h,y+143,admissionSpaceNotice_.required,admissionSpaceNotice_.free,
        admissionSpaceNotice_.estimate,admissionSpaceNotice_.temporary,false,admissionSpaceNotice_.mount,red);
}
void FullCatalogScreen::drawInstallAllOverlay() {
    if (installAllPhase_ == InstallAllPhase::Summary) {
        drawInstallAllSummary();
        return;
    }
    if (installAllPhase_ == InstallAllPhase::Hidden ||
        installAllPhase_ == InstallAllPhase::Running ||
        installAllPhase_ == InstallAllPhase::PickPlugin) return;
    if (installAllItemIndex_ < 0 || installAllItemIndex_ >= (int)catalogView().size()) return;
    const CatalogItem& item = catalogView()[installAllItemIndex_];

    // Dim full screen
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 180));

    const bool confirm=installAllPhase_==InstallAllPhase::Confirm;
    const int ow = confirm?DetailConfirmationLayout::install.w:820, oh = confirm?DetailConfirmationLayout::install.h:460;
    const int ox = (SCREEN_W - ow) / 2, oy = (SCREEN_H - oh) / 2;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,ox,oy,ow,oh,SURFACE2);
        skin::focus(ox,oy,ow,oh,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(ox, oy, ow, oh, SURFACE2);
        vita2d_draw_rectangle(ox, oy, ow, 3, ACCENT);
        vita2d_draw_rectangle(ox, oy + oh - 1, ow, 1, BORDER);
        vita2d_draw_rectangle(ox, oy, 1, oh, BORDER);
        vita2d_draw_rectangle(ox + ow - 1, oy, 1, oh, BORDER);
    }

    if (installAllPhase_ == InstallAllPhase::SpaceWarning) {
        drawMarqueeText(&font_,ox+28,oy+44,ow-56,ACCENT,1.20f,::psvitaalive::L("ALL_SPACE_TITLE"),false);
        drawMarqueeText(&font_,ox+28,oy+90,ow-56,WHITE,.98f,item.name,false);
        drawSpaceWarningBody(ox,oy,ow,oh,oy+113,installAllRequiredBytes_,installAllFreeBytes_,
            installAllSpaceEstimate_,installAllSpaceTemporary_,installAllSpaceProbeFailed_,"ux0:",ACCENT);
        return;
    }

    if (installAllPhase_ == InstallAllPhase::Confirm) {
        const bool dataUpdate = installAllRevisionUpdate_ || installAllDataOnly_;
        const char* heading = installAllDataOnly_ ? ::psvitaalive::L("DR_UPDATE_DATA_TITLE")
                            : dataUpdate ? ::psvitaalive::L("DR_UPDATE_ALL_TITLE")
                                         : ::psvitaalive::L(::psvitaalive::TextId::InstallAll);
        skin::hint(&font_,ox+28,oy+44,ow-56,ACCENT,1.30f,heading);
        drawMarqueeText(&font_,ox+28,oy+92,ow-56,WHITE,1.15f,item.name,true,ox+12,oy+50,ox+ow-12,oy+104);
        vita2d_disable_clipping();
        vita2d_draw_rectangle(ox+28,oy+110,ow-56,1,BORDER);
        const char* lines[] = {
            dataUpdate ? ::psvitaalive::L("DR_UPDATE_CONFIRM1") : ::psvitaalive::L(::psvitaalive::TextId::InstallAllConfirm1),
            installAllDataOnly_ ? ::psvitaalive::L("DR_UPDATE_DATA_CONFIRM") :
            dataUpdate ? ::psvitaalive::L("DR_UPDATE_CONFIRM2") : ::psvitaalive::L(::psvitaalive::TextId::InstallAllConfirm2),
            dataUpdate ? ::psvitaalive::L("DR_UPDATE_CONFIRM3") : ::psvitaalive::L(::psvitaalive::TextId::InstallAllConfirm3),
            dataUpdate ? ::psvitaalive::L("DR_UPDATE_CONFIRM4") : ::psvitaalive::L(::psvitaalive::TextId::InstallAllConfirm4),
        };
        std::string body;
        for(const char* ln:lines){if(!body.empty())body+="\n";body+=ln;}
        if(item.dataRevision>0&&!dataUpdate){body+="\n";body+=::psvitaalive::L("DR_FIRST_INSTALL_HINT");}
        const auto& wrapped=wrapDetailLines(body,ow-64,false);
        const auto ok=DetailConfirmationLayout::installContinue,cancel=DetailConfirmationLayout::installCancel;
        const int first=oy+148;
        const int lineH=std::min(detailLineHeight(),(ok.y-50-first)/std::max(1,static_cast<int>(wrapped.size())-1));
        int ty=first;
        for(const auto& line:wrapped){
            ::psvitaalive::ui::uiDrawText(&font_,ox+32,ty,WHITE,DETAIL_BODY_SCALE,line.c_str());
            ty+=lineH;
        }
        const bool fOk=installAllFocus_==0,fCancel=installAllFocus_==1;
        skin::surface(skin::ui_atlas::ui_button_secondary,ok.x,ok.y,ok.w,ok.h,SURFACE2);
        skin::focus(ok.x,ok.y,ok.w,ok.h,fOk?ACCENT:BORDER);
        skin::action(&font_,ok.x,ok.y,ok.w,ok.h,fOk?ACCENT:WHITE,1.04f,skin::controls_atlas::ctrl_cross_classic,
            ::psvitaalive::L(::psvitaalive::TextId::BtnContinue),::psvitaalive::L(::psvitaalive::TextId::BtnContinue));
        skin::surface(skin::ui_atlas::ui_button_secondary,cancel.x,cancel.y,cancel.w,cancel.h,SURFACE2);
        skin::focus(cancel.x,cancel.y,cancel.w,cancel.h,fCancel?ACCENT:BORDER);
        skin::action(&font_,cancel.x,cancel.y,cancel.w,cancel.h,fCancel?ACCENT:WHITE,1.04f,skin::controls_atlas::ctrl_circle_classic,
            ::psvitaalive::L(::psvitaalive::TextId::BtnCancel),::psvitaalive::L(::psvitaalive::TextId::BtnOCancel));
        skin::hint(&font_,ox+28,ok.y-20,ow-56,WHITE,.92f,::psvitaalive::L(::psvitaalive::TextId::InstallAllNavHint),true,26);
        return;
    }

    const char* title = ::psvitaalive::L(::psvitaalive::TextId::ChooseDownload);
    if (installAllPhase_ == InstallAllPhase::PickGameFiles) title = ::psvitaalive::L(::psvitaalive::TextId::ChooseGameFiles);
    else if (installAllPhase_ == InstallAllPhase::PickDataFiles) title = ::psvitaalive::L(::psvitaalive::TextId::ChooseDataFiles);
    ::psvitaalive::ui::uiDrawText(&font_, ox + 28, oy + 42, ACCENT, 1.18f, title);
    ::psvitaalive::ui::uiDrawText(&font_, ox + 28, oy + 78, DIM, 0.82f, ::psvitaalive::L(::psvitaalive::TextId::ChooseMirrorHint));

    const int listTop = oy + 98;
    const int rowH = 46 + 6; // Unchanged Install All picker.
    const int maxVis = 5;
    int start = 0;
    if (installAllFocus_ >= maxVis) start = installAllFocus_ - maxVis + 1;
    for (int n = 0; n < maxVis; ++n) {
        const int idx = start + n;
        if (idx >= (int)installAllOptions_.size()) break;
        const int di = installAllOptions_[idx];
        const CatalogLink& l = item.linkDetails[di];
        const int ry = listTop + n * (rowH + 6);
        const bool f = (idx == installAllFocus_);
        const int rx = ox + 20, rw = ow - 40;
        // Match detail download rows: dark SURFACE2 body (not full green fill)
        skin::surface(skin::ui_atlas::ui_card,rx,ry,rw,rowH,SURFACE2);
        if (f) skin::focus(rx,ry,rw,rowH,ACCENT);
        std::string name = l.name.empty() ? l.type : l.name;
        const std::string sizeLabel = l.size.empty() ? "" : l.size;
        const int badgeW = l.recommended ? 96 : 0;
        const unsigned mc = WHITE;
        { const int titleMaxW = std::max(40, rw - 24 - badgeW - 8); drawMarqueeText(&font_, rx + 12, ry + 20, titleMaxW, mc, 0.88f, name, f); }
        std::string meta = l.type.empty()
            ? ::psvitaalive::L(::psvitaalive::TextId::MetaDownload)
            : l.type;
        if (!sizeLabel.empty()) meta += "  •  " + sizeLabel;
        if (f) meta += std::string("  •  ") + ::psvitaalive::L(::psvitaalive::TextId::MetaXSelect);
        else meta += std::string("  •  ") + ::psvitaalive::L(::psvitaalive::TextId::MetaX);
        ::psvitaalive::ui::uiDrawText(&font_, rx + 12, ry + 38, DIM, 0.78f, ellipsize(meta, badgeW ? 24 : 40).c_str());
        if (l.recommended) {
            const int bx = rx + rw - badgeW - 8;
            ::psvitaalive::ui::uiDrawText(&font_, bx, ry + 18, f ? BG : ACCENT, 0.70f,
                                 ::psvitaalive::L(::psvitaalive::TextId::BadgeRecommended));
        }
    }
    skin::hint(&font_,ox+28,oy+oh-28,ow-56,DIM,.74f,::psvitaalive::L(::psvitaalive::TextId::InstallAllNavHint));
}

void FullCatalogScreen::drawLoadingOverlay(){
// Catalog load/download at startup: full-screen brand image + progress (not used for installs).
if (catalogSplashAlpha_ > 0.01f && !installProgressActive_) {
    const unsigned a = (unsigned)(catalogSplashAlpha_ * 255.f);
    if (a > 255) { /* clamp */ }
    {
        const bool brand = isBrandColorTheme(settingsEdit_.colorTheme);
        vita2d_texture* splash = (brand || !catalogLoadingMonoTex_) ? catalogLoadingTex_ : catalogLoadingMonoTex_;
        const unsigned aa = a > 255 ? 255u : a;
        const unsigned tint = (brand || !catalogLoadingMonoTex_)
            ? RGBA8(255, 255, 255, aa)
            : withAlpha(ACCENT, aa);
        if (splash) {
            const float tw = (float)vita2d_texture_get_width(splash);
            const float th = (float)vita2d_texture_get_height(splash);
            const float sx = (tw > 1.f) ? (SCREEN_W / tw) : 1.f;
            const float sy = (th > 1.f) ? (SCREEN_H / th) : 1.f;
            vita2d_draw_texture_tint_scale(splash, 0.f, 0.f, sx, sy, tint);
        } else {
            vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0x0A, 0x0A, 0x0A, aa));
        }
    }
    // Bottom progress panel — clear hierarchy for startup / self-update / catalogs
    const int stripH = 148;
    const int stripY = SCREEN_H - stripH;
    const int barX = 48, barW = SCREEN_W - 96, barH = 16;
    const int barY = SCREEN_H - 40;
    const unsigned panelA = (unsigned)(catalogSplashAlpha_ * 230.f);
    const unsigned ta = (unsigned)(catalogSplashAlpha_ * 255.f);
    skin::surface(skin::ui_atlas::ui_dialog,18,stripY,SCREEN_W-36,stripH-8,
        RGBA8(0x08,0x08,0x0A,std::min(255u,panelA)));
    skin::focus(18,stripY,SCREEN_W-36,stripH-8,withAlpha(ACCENT,std::min(255u,ta)));

    std::string phase = catalogLoadingLabel_.empty() ? ::psvitaalive::L(::psvitaalive::TextId::StartupPhaseLabel) : catalogLoadingLabel_;
    ::psvitaalive::ui::uiDrawText(&font_, barX, stripY + 28, ACCENT, 0.90f, ellipsize(phase, 40).c_str());

    std::string detail = catalogLoadingMessage_.empty() ? ::psvitaalive::L(::psvitaalive::TextId::PleaseWaitFallback) : catalogLoadingMessage_;
    ::psvitaalive::ui::uiDrawText(&font_, barX, stripY + 52, WHITE, 0.74f, ellipsize(detail, 78).c_str());

    if (catalogLoadingTotal_ > 0) {
        char sizeLine[96];
        if (catalogLoadingTotal_ >= 8192ULL) {
            const double curMb = (double)catalogLoadingCurrent_ / (1024.0 * 1024.0);
            const double totMb = (double)catalogLoadingTotal_ / (1024.0 * 1024.0);
            sceClibSnprintf(sizeLine, sizeof(sizeLine), "%.2f MB  /  %.2f MB", curMb, totMb);
        } else {
            sceClibSnprintf(sizeLine, sizeof(sizeLine), "%llu  /  %llu",
                (unsigned long long)catalogLoadingCurrent_,
                (unsigned long long)catalogLoadingTotal_);
        }
        ::psvitaalive::ui::uiDrawText(&font_, barX, stripY + 74, TEXT, 0.52f, sizeLine);
    }

skin::surface(skin::ui_atlas::ui_progress_track,barX,barY,barW,barH,withAlpha(SURFACE,std::min(255u,ta)));
    float pct = 0.f;
    if (catalogLoadingTotal_ > 0) {
        pct = (float)catalogLoadingCurrent_ / (float)catalogLoadingTotal_;
        if (pct < 0.f) pct = 0.f;
        if (pct > 1.f) pct = 1.f;
    } else {
        const float t = (float)(sceKernelGetProcessTimeWide() / 1000ULL % 1200) / 1200.f;
        pct = 0.15f + 0.35f * (t < 0.5f ? (t * 2.f) : (2.f - t * 2.f));
    }
    const int fill = (int)(barW * pct);
    if (fill > 0) skin::surface(skin::ui_atlas::ui_progress_fill,barX,barY,fill,barH,withAlpha(ACCENT,std::min(255u,ta)));
    char pctBuf[32];
    if (catalogLoadingTotal_ > 0)
        sceClibSnprintf(pctBuf, sizeof(pctBuf), "%d%%", (int)(pct * 100.f + 0.5f));
    else
        sceClibSnprintf(pctBuf, sizeof(pctBuf), "...");
    const int pctW = ::psvitaalive::ui::uiTextWidth(&font_, 0.58f, pctBuf);
    ::psvitaalive::ui::uiDrawText(&font_, barX + barW - pctW, barY - 18, WHITE, 0.58f, pctBuf);
    return;
}

// Burn-in protection is intentionally restricted to active transfer/extract/install
// phases. The normal progress/result UI returns immediately on phase changes/end.
if (installProgressActive_ && installOutcome_ == 0 && gProtectionActive) {
    const unsigned protectionBlack = RGBA8(0, 0, 0, 255);
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, protectionBlack);
    // Mascot is below progress text so the transfer state always stays readable.
    gProtectionMascotManager.render();

    using TID = ::psvitaalive::TextId;
    const char* phaseText = ::psvitaalive::L(TID::StageDownloading);
    if (gProtectionPhase == ProtectionPhase::Extracting)
        phaseText = ::psvitaalive::L(TID::StageExtracting);
    else if (gProtectionPhase == ProtectionPhase::Installing)
        phaseText = ::psvitaalive::L(TID::StageInstalling);

    const uint64_t total = installProgressTotal_;
    const uint64_t current = std::min<uint64_t>(installProgressCurrent_, total ? total : installProgressCurrent_);
    const bool determinate = total > 0;
    const uint64_t pct = determinate ? std::min<uint64_t>(100, (current * 100) / total) : 0;
    const bool verifying = installProgressStage_ == "Verifying";
    const bool promoting = installProgressStage_ == "Promoting";
    const bool etaKnown = !verifying && !promoting && installProgressSpeed_ > 0 && total > current;
    const uint64_t eta = etaKnown ? (total - current) / installProgressSpeed_ : 0;
    const uint64_t elapsedPhaseSec = installPhaseStartedUs_ ?
        (sceKernelGetProcessTimeWide() - installPhaseStartedUs_) / 1000000ULL : 0;

    char progressLine[128];
    if (verifying) {
        sceClibSnprintf(progressLine, sizeof(progressLine), "%s",
            installProgressMessage_.empty()
                ? ::psvitaalive::L("DOWNLOAD_VERIFYING_SEGMENTS")
                : installProgressMessage_.c_str());
    } else if (promoting) {
        sceClibSnprintf(progressLine, sizeof(progressLine), "%s: %s",
            ::psvitaalive::L("LABEL_ELAPSED"),
            formatEta(elapsedPhaseSec ? elapsedPhaseSec : 1).c_str());
    } else if (determinate && etaKnown) {
        sceClibSnprintf(progressLine, sizeof(progressLine), "%llu%%   %s: %s",
            (unsigned long long)pct,
            ::psvitaalive::L(TID::LabelEta),
            formatEta(eta).c_str());
    } else if (determinate) {
        sceClibSnprintf(progressLine, sizeof(progressLine), "%llu%%   %s: --",
            (unsigned long long)pct,
            ::psvitaalive::L(TID::LabelEta));
    } else {
        sceClibSnprintf(progressLine, sizeof(progressLine), "--%%   %s: --",
            ::psvitaalive::L(TID::LabelEta));
    }

    auto drawCentered = [&](const char* text, int baselineY, unsigned color, float preferredScale, float minScale) {
        if (!text || !text[0] || !font_) return;
        const int maxWidth = kProtectionBlockW - 24;
        float sc = preferredScale;
        while (sc > minScale && ::psvitaalive::ui::uiTextWidth(&font_, sc, text) > maxWidth)
            sc -= 0.04f;
        if (sc < minScale) sc = minScale;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, text);
        ::psvitaalive::ui::uiDrawText(&font_,
            gProtectionX + (kProtectionBlockW - tw) / 2,
            gProtectionY + baselineY,
            color, sc, text);
    };

    // Logical 430x150 block; no panel/border is drawn so the rest remains pure black.
    drawCentered("PSVitaAlive", 24, ACCENT, 0.82f, 0.62f);
    drawCentered(phaseText, 54, TEXT, 0.86f, 0.62f);
    drawCentered(progressLine, 86, ACCENT, 0.82f, 0.58f);
    // This status stays visible while OLED protection hides the regular header.
    drawBatteryIndicator(&font_, gProtectionX + kProtectionBlockW / 2,
                         gProtectionY + 98, 0.72f, true);
    drawCentered(::psvitaalive::L("PROTECTION_PRESS_ANY_BUTTON"), 138, DIM, 0.64f, 0.46f);
    return;
}

const unsigned RED=RGBA8(0xE0,0x32,0x32,255), GREEN=RGBA8(0x3B,0xD9,0x60,255), BLACK=RGBA8(0,0,0,255);
const int w=900,h=508,x=(SCREEN_W-w)/2,y=(SCREEN_H-h)/2;
vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,120));
const unsigned edge=(installOutcome_==2)?RED:((installOutcome_==1)?GREEN:ACCENT);
if (skin::ready()) {
    skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,PANEL);
    skin::focus(x,y,w,h,withAlpha(edge,180));
} else {
    vita2d_draw_rectangle(x,y,w,h,PANEL);
    vita2d_draw_rectangle(x,y,w,3,edge);
    vita2d_draw_rectangle(x,y+3,3,h-6,edge);
    vita2d_draw_rectangle(x+w-3,y+3,3,h-6,BORDER);
    vita2d_draw_rectangle(x,y+h-3,w,3,BORDER);
}
const bool showItem = installProgressActive_ && !installDisplayName_.empty();
const int headerTextX = showItem ? x+94 : x+28;
if (showItem) {
    const int ix=x+28, iy=y+12, size=54;
    skin::surface(skin::ui_atlas::ui_panel_inset,ix,iy,size,size,SURFACE2);
    if (installDisplayTexture_) {
        const float tw=vita2d_texture_get_width(installDisplayTexture_);
        const float th=vita2d_texture_get_height(installDisplayTexture_);
        if (tw>0 && th>0) {
            const float sc=std::min(size/tw,size/th);
            vita2d_draw_texture_scale(installDisplayTexture_,ix+(size-tw*sc)*.5f,
                iy+(size-th*sc)*.5f,sc,sc);
        }
    } else skin::icon(skin::icons_atlas::icon_package,ix+7,iy+7,size-14,DIM);
    drawMarqueeText(&font_,headerTextX,y+34,w-122,edge,.98f,installDisplayName_,false);
} else ::psvitaalive::ui::uiDrawText(&font_,x+28,y+34,edge,0.92f,"PSVitaAlive");

if(installOutcome_==1){
  using TID = ::psvitaalive::TextId;
  // PSP/PS1 media copied to pspemu is an installation, not a ZIP extraction.
  const bool pspMedia = installResultPath_.find(":pspemu") != std::string::npos;
  const bool zipExtract =
      !pspMedia && !installLiveAreaOk_ &&
      installResultTitleId_.empty() &&
      !installResultPath_.empty() &&
      (installResultPath_.find("ux0:app/") != 0);
  if (zipExtract) {
    ::psvitaalive::ui::uiDrawText(&font_,headerTextX,y+72,GREEN,1.28f,::psvitaalive::L(TID::ZipExtractComplete));
    std::string file=installProgressFile_.empty()?"(archive)":ellipsize(installProgressFile_,48);
    {
      char fl[160];
      sceClibSnprintf(fl,sizeof(fl),"%s: %s",::psvitaalive::L(TID::LabelFile),file.c_str());
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+116,WHITE,0.92f,fl);
    }
    {
      char pathLine[200];
      sceClibSnprintf(pathLine,sizeof(pathLine),"%s: %s",
          ::psvitaalive::L(TID::ExtractedTo), ellipsize(installResultPath_,48).c_str());
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+154,TEXT,0.88f,pathLine);
    }
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+192,DIM,0.84f,::psvitaalive::L(TID::NoLiveAreaFilesOnly));
    // Avoid showing raw English progress message under localized status.
  } else {
    ::psvitaalive::ui::uiDrawText(&font_,headerTextX,y+72,GREEN,1.28f,::psvitaalive::L(TID::InstallComplete));
    std::string file=installProgressFile_.empty()?"(file)":ellipsize(installProgressFile_,48);
    {
      char fl[160];
      sceClibSnprintf(fl,sizeof(fl),"%s: %s",::psvitaalive::L(TID::LabelFile),file.c_str());
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+116,WHITE,0.92f,fl);
    }
    int ly = 154;
    if(!installResultTitleId_.empty()) {
      char tid[96];
      sceClibSnprintf(tid,sizeof(tid),"%s: %s",::psvitaalive::L(TID::MetaTitleId),installResultTitleId_.c_str());
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+ly,TEXT,0.88f,tid);
      ly += 34;
    }
    if(!installResultPath_.empty()) {
      char pathLine[200];
      sceClibSnprintf(pathLine,sizeof(pathLine),"%s: %s",
          ::psvitaalive::L(TID::LabelPath), ellipsize(installResultPath_,48).c_str());
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+ly,TEXT,0.86f,pathLine);
      ly += 34;
    }
    if(installLiveAreaOk_)
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+ly,GREEN,0.90f,::psvitaalive::L(TID::LiveAreaOk));
    else if(!installResultPath_.empty() && installResultPath_.find("ux0:app/")==0)
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+ly,RGBA8(0xFF,0xC0,0x40,255),0.88f,::psvitaalive::L(TID::LiveAreaNotConfirmed));
    else
      ::psvitaalive::ui::uiDrawText(&font_,x+28,y+ly,TEXT,0.86f,::psvitaalive::L(TID::LiveAreaNa));
  }

  const int by2=y+370,bw2=320,bh2=50;
  skin::surface(skin::ui_atlas::ui_button_primary,x+28,by2,bw2,bh2,GREEN);
  {
    const char* clab = ::psvitaalive::L(TID::OContinue);
    const float sc = 0.90f;
    skin::hint(&font_,x+40,by2+34,bw2-24,BLACK,sc,clab,true);
  }
  // Auto-close countdown bar only (no text)
  {
    const int barX = x + 28;
    const int barW = w - 56;
    const int barY = y + h - 22;
    const int barH = 6;
    skin::surface(skin::ui_atlas::ui_progress_track,barX, barY, barW, barH, BORDER);
    const uint64_t totalMs = 8000;
    uint64_t rem = installResultAutoCloseMs_;
    if (rem > totalMs) rem = totalMs;
    const int fill = (rem > 0 && totalMs > 0)
        ? (int)((barW * rem) / totalMs)
        : 0;
    if (fill > 0) skin::surface(skin::ui_atlas::ui_progress_fill,barX, barY, fill, barH, GREEN);
  }
  return;
}

if(installOutcome_==3){
  using TID = ::psvitaalive::TextId;
  const unsigned amber = RGBA8(0xE0,0xA0,0x30,255);
  ::psvitaalive::ui::uiDrawText(&font_,headerTextX,y+72,amber,1.28f,::psvitaalive::L(TID::DownloadCancelled));
  std::string file=installProgressFile_.empty()?"(file)":ellipsize(installProgressFile_,48);
  {
    char fl[160];
    sceClibSnprintf(fl,sizeof(fl),"%s: %s",::psvitaalive::L(TID::LabelFile),file.c_str());
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+116,WHITE,0.92f,fl);
  }
  std::string msg=installProgressMessage_.empty()?::psvitaalive::L(::psvitaalive::TextId::DownloadCancelled):installProgressMessage_;
  if(msg=="Download cancelled"||msg=="Installation cancelled"||msg=="Cancelling download...")
    msg=::psvitaalive::L(TID::CancelledFriendlyMsg);
  ::psvitaalive::ui::uiDrawText(&font_,x+28,y+160,TEXT,0.86f,ellipsize(msg,52).c_str());
  ::psvitaalive::ui::uiDrawText(&font_,x+28,y+200,DIM,0.80f,::psvitaalive::L(TID::CancelledNoError));
  const int by2=y+370,bh2=50;
  const int bwClose=280;
  const int bxClose=x+(w-bwClose)/2;
  skin::surface(skin::ui_atlas::ui_button_secondary,bxClose,by2,bwClose,bh2,SURFACE2);
  
  {
    const char* clab = ::psvitaalive::L(::psvitaalive::TextId::BtnOClose);
    const float sc = 0.64f;
    skin::hint(&font_,bxClose+12,by2+30,bwClose-24,WHITE,sc,clab,true);
  }
  skin::hint(&font_,x+28,y+h-18,w-56,DIM,.70f,::psvitaalive::L(::psvitaalive::TextId::CircleCloseHint));
  return;
}

if(installOutcome_==2){
  using TID = ::psvitaalive::TextId;
  if (installZipRecoveryAvailable_) {
    const unsigned amber = RGBA8(0xE0,0xA0,0x30,255);
    ::psvitaalive::ui::uiDrawText(&font_,headerTextX,y+72,amber,1.18f,::psvitaalive::L("ZIP_RECOVERY_TITLE"));
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+106,TEXT,0.72f,::psvitaalive::L("ZIP_RECOVERY_DOWNLOADED_OK"));

    std::string file=installProgressFile_.empty()?"archive.zip":ellipsize(installProgressFile_,52);
    char line[260];
    sceClibSnprintf(line,sizeof(line),"%s: %s",::psvitaalive::L(TID::LabelFile),file.c_str());
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+142,WHITE,0.78f,line);

    std::string recoveryDir=installZipRecoveryPath_;
    const size_t slash=recoveryDir.find_last_of('/');
    if(slash!=std::string::npos) recoveryDir.resize(slash+1);
    sceClibSnprintf(line,sizeof(line),"%s: %s",::psvitaalive::L("ZIP_RECOVERY_SAVED_AT"),ellipsize(recoveryDir,58).c_str());
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+176,ACCENT,0.72f,line);
    sceClibSnprintf(line,sizeof(line),"%s: %s",::psvitaalive::L("ZIP_RECOVERY_EXTRACT_TO"),
        installZipRecoveryExtractPath_.empty()?"-":ellipsize(installZipRecoveryExtractPath_,50).c_str());
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+208,TEXT,0.72f,line);

    const char* warning = installZipRecoveryMayBeCorrupt_
        ? ::psvitaalive::L("ZIP_RECOVERY_WARNING_CORRUPT")
        : ::psvitaalive::L("ZIP_RECOVERY_WARNING");
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+242,installZipRecoveryMayBeCorrupt_?amber:DIM,0.68f,
        ellipsize(warning,76).c_str());
    // The raw zip_fread / libzip / deflate diagnostic is in session.log.
    // Wrap the friendly reason; never draw a long technical path offscreen.
    {
        const auto whyLines = wrapTextToWidth(&font_, 0.70f,
            ::psvitaalive::L("INSTALL_ERR_ARCHIVE_WHY"), w - 56);
        int wy = y + 278;
        for (const auto& why : whyLines) {
            if (wy > y + 315) break;
            ::psvitaalive::ui::uiDrawText(&font_, x + 28, wy, DIM, 0.70f, why.c_str());
            wy += 24;
        }
    }

    const int by2=y+360,bh2=50,bw=250,gap=15,totalW=bw*3+gap*2;
    const int bx0=x+(w-totalW)/2,bx1=bx0+bw+gap,bx2=bx1+bw+gap;
    skin::surface(skin::ui_atlas::ui_button_secondary,bx0,by2,bw,bh2,ACCENT);
    skin::surface(skin::ui_atlas::ui_button_secondary,bx1,by2,bw,bh2,RED);
    const unsigned reportCol=(reportUiState_==2)?GREEN:RED;
    skin::surface(skin::ui_atlas::ui_button_secondary,bx2,by2,bw,bh2,reportCol);
    auto centered=[&](int bx,const char* text,unsigned color){
      float sc=0.58f;
      while(sc>0.46f && ::psvitaalive::ui::uiTextWidth(&font_,sc,text)>bw-14) sc-=0.02f;
      const int tw=::psvitaalive::ui::uiTextWidth(&font_,sc,text);
      ::psvitaalive::ui::uiDrawText(&font_,bx+(bw-tw)/2,by2+32,color,sc,text);
    };
    centered(bx0,::psvitaalive::L("ZIP_RECOVERY_KEEP"),BLACK);
    centered(bx1,::psvitaalive::L("ZIP_RECOVERY_DELETE"),WHITE);
    const char* rlab=::psvitaalive::L("ZIP_RECOVERY_REPORT");
    if(reportUiState_==2) rlab=::psvitaalive::L(::psvitaalive::TextId::ChipSent);
    centered(bx2,rlab,(reportUiState_==2)?BLACK:WHITE);
    ::psvitaalive::ui::uiDrawText(&font_,x+28,y+h-24,DIM,0.60f,
        ::psvitaalive::L("ZIP_RECOVERY_FOOTER"));

    // Install All only: non-blocking 10s Keep countdown, same style as
    // existing successful-job auto-dismiss bar. Never auto-delete a ZIP.
    if (installAllPhase_ == InstallAllPhase::Running &&
        installAllWaitingRecovery_ && !installAllRecoveryResolved_) {
        const int barX = x + 28, barY = y + h - 10, barW = w - 56, barH = 5;
        skin::surface(skin::ui_atlas::ui_progress_track,barX, barY, barW, barH, BORDER);
        uint64_t rem = 0;
        if (!installAllRecoveryAutoAttempted_ && installAllRecoveryStartUs_ != 0) {
            const uint64_t nowUs = sceKernelGetProcessTimeWide();
            const uint64_t elapsed = (nowUs > installAllRecoveryStartUs_)
                ? nowUs - installAllRecoveryStartUs_ : 0;
            rem = elapsed >= INSTALL_ALL_ZIP_KEEP_TIMEOUT_US
                ? 0 : INSTALL_ALL_ZIP_KEEP_TIMEOUT_US - elapsed;
        }
        const int fill = static_cast<int>((barW * rem) / INSTALL_ALL_ZIP_KEEP_TIMEOUT_US);
        if (fill > 0) skin::surface(skin::ui_atlas::ui_progress_fill,barX, barY, fill, barH, ACCENT);
        if (installAllRecoveryAutoFailed_) {
            ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + h - 46,
                RGBA8(0xE0,0xA0,0x30,255), 0.67f, ::psvitaalive::L("ZIP_RECOVERY_AUTO_KEEP_FAILED"));
        } else if (!installAllRecoveryAutoAttempted_) {
            const unsigned seconds = static_cast<unsigned>((rem + 999999ULL) / 1000000ULL);
            const std::string note = std::string(::psvitaalive::L("ZIP_RECOVERY_AUTO_KEEP")) +
                " " + std::to_string(seconds) + "s";
            ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + h - 46, ACCENT,
                0.68f, note.c_str());
        }
    }
    return;
  }
  if (installArchiveSourceUnavailable_) {
    // No raw libcurl codes, generic "check disk/format" advice or Report button
    // for a known external connection failure. Detailed transport reason stays
    // in session.log for maintainers and diagnostics.
    ::psvitaalive::ui::uiDrawText(&font_,headerTextX,y+72, RED, 1.26f,
                                 ::psvitaalive::L("ARCHIVE_DOWNLOAD_FRIENDLY_TITLE"));
    const std::string file = installProgressFile_.empty()
        ? std::string("-") : ellipsize(installProgressFile_, 48);
    const std::string fileLine = std::string(::psvitaalive::L(TID::LabelFile)) +
        ": " + file;
    ::psvitaalive::ui::uiDrawText(&font_, x+28, y+116, WHITE, 0.92f,
                                 fileLine.c_str());

    int lineY = y + 172;
    const char* paragraphs[] = {
        ::psvitaalive::L("ARCHIVE_DOWNLOAD_FRIENDLY_REASON"),
        ::psvitaalive::L("ARCHIVE_DOWNLOAD_FRIENDLY_EXPLAIN"),
        ::psvitaalive::L("ARCHIVE_DOWNLOAD_FRIENDLY_ACTION")
    };
    for (const char* paragraph : paragraphs) {
        const auto lines = wrapTextToWidth(&font_, 0.88f,
                                            paragraph ? paragraph : "", w - 66);
        for (const auto& line : lines) {
            if (lineY > y + 330) break;
            ::psvitaalive::ui::uiDrawText(&font_, x+28, lineY, TEXT, 0.88f,
                                         line.c_str());
            lineY += 27;
        }
        lineY += 12;
    }

    const int bwClose = 280, bhClose = 50;
    const int bxClose = x + (w - bwClose) / 2, byClose = y + 370;
    skin::surface(skin::ui_atlas::ui_button_secondary,bxClose, byClose, bwClose, bhClose, SURFACE2);
    
    const char* clab = ::psvitaalive::L(TID::BtnOClose);
    const float sc = 0.86f;
    const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, clab);
    ::psvitaalive::ui::uiDrawText(&font_, bxClose + (bwClose - tw) / 2,
                                 byClose + 34, WHITE, sc, clab);
    skin::hint(&font_,x+28,y+h-18,w-56,DIM,.70f,::psvitaalive::L(TID::CircleCloseHint));
    return;
  }

  // All known download, storage, extraction and install failures receive
  // plain-language text. Unknown errors get a safe generic explanation,
  // while the original technical message remains available to Report/logs.
  using FK = InstallFailureKind;
  const FK kind = installFailureKind_;
  if(spaceWarningMode()==3) {
      drawMarqueeText(&font_,headerTextX,y+72,w-(headerTextX-x)-28,RED,1.28f,
          ::psvitaalive::L("SPACE_WARN_TITLE"),false);
      drawMarqueeText(&font_,x+28,y+116,w-56,WHITE,.98f,
          std::string(::psvitaalive::L(TID::LabelFile))+": "+installProgressFile_,false);
      drawSpaceWarningBody(x,y,w,h,y+143,installSpaceRequired_,installSpaceFree_,
          installSpaceEstimate_,installSpaceTemporary_,false,"ux0:",RED);
      return;
  }
  const char* titleKey = isDownloadFacingFailure(kind)
      ? "INSTALL_ERR_TITLE_DOWNLOAD"
      : ((kind == FK::ArchiveCorrupt || kind == FK::ArchiveUnsafe)
         ? "INSTALL_ERR_TITLE_ARCHIVE" : "INSTALL_ERR_TITLE_GENERAL");
  ::psvitaalive::ui::uiDrawText(&font_,headerTextX,y+72, RED, 1.18f,
                               ::psvitaalive::L(titleKey));
  const std::string file = installProgressFile_.empty()
      ? std::string("-") : ellipsize(installProgressFile_, 48);
  const std::string fileLabel = std::string(::psvitaalive::L(TID::LabelFile)) +
      ": " + file;
  ::psvitaalive::ui::uiDrawText(&font_, x+28, y+116, WHITE, 0.92f,
                               fileLabel.c_str());
  const std::string prefix = std::string("INSTALL_ERR_") +
      installFailureLocalizationSuffix(kind);
  const std::string reasonKey = prefix + "_WHY";
  const std::string actionKey = prefix + "_ACTION";
  int textY = y + 172;
  auto drawFriendlyParagraph = [&](const char* text, unsigned color, float scale,
                                   int maxY) {
      const auto lines = wrapTextToWidth(&font_, scale, text ? text : "", w - 62);
      for (const std::string& line : lines) {
          if (textY > maxY) break;
          ::psvitaalive::ui::uiDrawText(&font_, x+28, textY, color, scale,
                                       line.c_str());
          textY += 28;
      }
  };
  // When NetCtl says the device has a network link, distinguish this
  // failure from Wi-Fi being switched off or unassociated. Internet reachability
  // cannot be inferred from NetCtl alone, so avoid asserting a provider outage.
  const char* friendlyWhy = (kind == FK::Network && installFailureNetworkLinked_)
      ? ::psvitaalive::L("NET_CONNECTED_SOURCE_UNREACHABLE")
      : ::psvitaalive::L(reasonKey.c_str());
  drawFriendlyParagraph(friendlyWhy, TEXT, 0.89f, y+240);
  textY = std::max(textY + 15, y+254);
  drawFriendlyParagraph(::psvitaalive::L(actionKey.c_str()), DIM, 0.84f, y+318);
  const bool spaceErr = !shouldReportInstallFailure(kind) ||
      isNonReportableInstallError(installProgressMessage_) ||
      installProgressStage_ == "Space";
  const int by2=y+370,bh2=50;
  if (spaceErr) {
    // Only Close — space issues are expected user-side, not bug reports
    const int bwClose=280;
    const int bxClose=x+(w-bwClose)/2;
    skin::surface(skin::ui_atlas::ui_button_secondary,bxClose,by2,bwClose,bh2,SURFACE2);
    
    {
      const char* clab = ::psvitaalive::L(::psvitaalive::TextId::BtnOClose);
      const float sc = 0.86f;
      const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, clab);
      ::psvitaalive::ui::uiDrawText(&font_, bxClose + (bwClose - tw) / 2, by2 + 34, WHITE, sc, clab);
    }
    skin::hint(&font_,x+28,y+h-18,w-56,DIM,.70f,::psvitaalive::L(::psvitaalive::TextId::CircleCloseHint));
  } else {
    const int bwReport=240, bwClose=240;
    const int bxReport=x+28, bxClose=x+w-28-bwClose;
    // Idle/sending/fail = red; success only = green (matches footer Report chip)
    const unsigned reportCol = (reportUiState_==2) ? GREEN : RED;
    const unsigned reportText = (reportUiState_==2) ? RGBA8(0,0,0,255) : WHITE;
    skin::surface(skin::ui_atlas::ui_button_secondary,bxReport,by2,bwReport,bh2,reportCol);
    if (reportUiState_==1) {
      const int barX = bxReport + 16, barW = bwReport - 32, barH = 10;
      const int barY = by2 + (bh2 - barH) / 2;
      skin::surface(skin::ui_atlas::ui_progress_track,barX, barY, barW, barH, BORDER);
      const float tt = (float)(sceKernelGetProcessTimeWide() / 1000ULL % 1000) / 1000.f;
      const float phase = tt < 0.5f ? (tt * 2.f) : (2.f - tt * 2.f);
      const int fillW = (int)(barW * (0.25f + 0.55f * phase));
      if (fillW > 0) skin::surface(skin::ui_atlas::ui_progress_fill,barX, barY, fillW, barH, RGBA8(0,0,0,255));
    } else {
      const char* lab = ::psvitaalive::L(::psvitaalive::TextId::ChipReport);
      if (reportUiState_==2) lab = ::psvitaalive::L(::psvitaalive::TextId::ChipSent);
      else if (reportUiState_==3) lab = reportUiMsg_[0] ? reportUiMsg_ : ::psvitaalive::L(::psvitaalive::TextId::ChipFail);
      const float sc = 0.86f;
      const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, lab);
      ::psvitaalive::ui::uiDrawText(&font_, bxReport + (bwReport - tw) / 2, by2 + 34, reportText, sc, lab);
    }
    skin::surface(skin::ui_atlas::ui_button_secondary,bxClose,by2,bwClose,bh2,RED);
    {
      const char* clab = ::psvitaalive::L(::psvitaalive::TextId::BtnOClose);
      const float sc = 0.86f;
      const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, clab);
      ::psvitaalive::ui::uiDrawText(&font_, bxClose + (bwClose - tw) / 2, by2 + 34, WHITE, sc, clab);
    }
    skin::hint(&font_,x+28,y+h-18,w-56,DIM,.70f,::psvitaalive::L(::psvitaalive::TextId::SquareReportHint));
  }
  return;
}

if(catalogLoading_){
  ::psvitaalive::ui::uiDrawText(&font_,x+28,y+76,WHITE,1.00f,catalogLoadingLabel_.empty()?::psvitaalive::L(::psvitaalive::TextId::LoadingCatalogFallback):catalogLoadingLabel_.c_str());
  ::psvitaalive::ui::uiDrawText(&font_,x+28,y+108,TEXT,.60f,catalogLoadingMessage_.empty()?::psvitaalive::L(::psvitaalive::TextId::PreparingFallback):catalogLoadingMessage_.c_str());
  uint64_t pct=catalogLoadingTotal_?std::min<uint64_t>(100,(catalogLoadingCurrent_*100)/catalogLoadingTotal_):0;
  int bx=x+28,by=y+140,bw=w-56,bh=12;
  skin::surface(skin::ui_atlas::ui_progress_track,bx,by,bw,bh,BORDER);
  skin::surface(skin::ui_atlas::ui_progress_fill,bx,by,bw*(int)pct/100,bh,ACCENT);
  char st[160];
  sceClibSnprintf(st,sizeof(st),"%llu%%  %llu / %llu",(unsigned long long)pct,(unsigned long long)catalogLoadingCurrent_,(unsigned long long)catalogLoadingTotal_);
  ::psvitaalive::ui::uiDrawText(&font_,x+28,y+168,TEXT,.58f,st);
  return;
}

{
  using TID = ::psvitaalive::TextId;
  const char* title = ::psvitaalive::L(TID::StageInstalling);
  if (installProgressStage_ == "BGDL") title = ::psvitaalive::L(TID::StagePreparingDownload);
  else if (installProgressStage_ == "Downloading" || installProgressStage_ == "Cancelling" || installProgressStage_.empty())
    title = ::psvitaalive::L(TID::StageDownloading);
  else if (installProgressStage_ == "Installing" || installProgressStage_ == "Promoting" || installProgressStage_ == "Cleaning") title = ::psvitaalive::L(TID::StageInstalling);
  else if (installProgressStage_ == "Verifying") title = ::psvitaalive::L("DOWNLOAD_VERIFYING_TITLE");
  else if (installProgressStage_ == "Paused") title = ::psvitaalive::L("DOWNLOAD_PAUSED_TITLE");
  else if (installProgressStage_ == "Retrying") title = ::psvitaalive::L(TID::StageRetrying);
  else if (installProgressStage_ == "Network") title = ::psvitaalive::L(TID::StageNetwork);
  else if (installProgressStage_ == "Space") title = ::psvitaalive::L(TID::StageSpace);
  else if (installProgressStage_ == "Plugin") title = ::psvitaalive::L(TID::StagePlugin);
  else if (installProgressStage_ == "Completed" || installProgressStage_ == "Done") title = ::psvitaalive::L(TID::StageCompleted);
  else if (installProgressStage_ == "Cancelled") title = ::psvitaalive::L(TID::StageCancelled);
  else if (installProgressStage_ == "Error") title = ::psvitaalive::L(TID::StageError);
  else if (installProgressStage_.find("Extract") != std::string::npos || installProgressStage_.find("Unzip") != std::string::npos)
    title = ::psvitaalive::L(TID::StageExtracting);
  else if (installProgressStage_.find("Unpack") != std::string::npos ||
           installProgressStage_.find("Converting") != std::string::npos ||
           installProgressStage_.find("Convert") != std::string::npos ||
           installProgressStage_.find("Finishing") != std::string::npos ||
           installProgressStage_.find("ISO") != std::string::npos)
    title = ::psvitaalive::L(TID::StageInstalling);
  else if (!installProgressStage_.empty()) title = installProgressStage_.c_str();
  // Large type for Vita readability (similar hierarchy to essential-plugins modal).
  drawMarqueeText(&font_,headerTextX,y+68,w-(headerTextX-x)-28,WHITE,1.28f,title,false);
}
std::string file = installProgressFile_.empty()
    ? ::psvitaalive::L(::psvitaalive::TextId::StagePreparing)
    : ellipsize(installProgressFile_, 52);
::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 106, TEXT, 0.90f, file.c_str());
const uint64_t total = installProgressTotal_,
               current = std::min<uint64_t>(installProgressCurrent_, total ? total : installProgressCurrent_);
const uint64_t pct = total ? std::min<uint64_t>(100, (current * 100) / total) : 0;
int bx = x + 28, by = y + 138, bw = w - 56, bh = 22;
skin::surface(skin::ui_atlas::ui_progress_track,bx,by,bw,bh,BORDER);
const bool msgRetry =
    installProgressStage_ == "Retrying" ||
    installProgressMessage_.find("retrying") != std::string::npos ||
    installProgressMessage_.find("Retry") != std::string::npos ||
    installProgressMessage_.find("retry") != std::string::npos ||
    installProgressMessage_.find("reintent") != std::string::npos;
const bool stageFinalizing = installProgressStage_ == "Verifying";
const bool stageExtract =
    installProgressStage_.find("Extract") != std::string::npos ||
    installProgressStage_.find("extract") != std::string::npos ||
    installProgressStage_.find("ZIP") != std::string::npos ||
    installProgressStage_.find("Unzip") != std::string::npos ||
    installProgressStage_.find("Unpack") != std::string::npos;
const bool stageInstall =
    installProgressStage_ == "Installing" ||
    installProgressStage_ == "Promoting" ||
    installProgressStage_ == "Cleaning" ||
    installProgressStage_.find("Install") != std::string::npos ||
    installProgressStage_.find("Promote") != std::string::npos ||
    installProgressStage_.find("promote") != std::string::npos ||
    installProgressStage_.find("Converting") != std::string::npos ||
    installProgressStage_.find("Convert") != std::string::npos ||
    installProgressStage_.find("ISO") != std::string::npos ||
    installProgressStage_.find("Finishing") != std::string::npos;
const bool stageDownload =
    !stageExtract && !stageInstall && (
    installProgressStage_ == "Downloading" ||
    installProgressStage_ == "Verifying" ||
    installProgressStage_ == "BGDL" ||
    installProgressStage_ == "Cancelling" ||
    installProgressStage_ == "Paused" ||
    installProgressStage_.empty());
const bool indeterminate =
    (installProgressStage_ != "Paused") && (msgRetry || stageFinalizing ||
    total == 0 ||
    (current == 0 && installProgressSpeed_ == 0 && (stageDownload || stageInstall || stageExtract)));
if (indeterminate) {
  const float t = (float)(sceKernelGetProcessTimeWide() / 1000ULL % 1400) / 1400.f;
  const float uu = (t < 0.5f) ? (t * 2.f) : (2.f - t * 2.f);
  const int pulse = std::max(36, (int)(bw * 0.28f));
  const int off = (int)((bw - pulse) * uu);
  if (pulse > 0) skin::surface(skin::ui_atlas::ui_progress_fill,bx+off,by,pulse,bh,ACCENT);
} else {
  skin::surface(skin::ui_atlas::ui_progress_fill,bx,by,bw*(int)pct/100,bh,ACCENT);
}
char stats[220];
if (indeterminate) {
  sceClibSnprintf(stats, sizeof(stats), "…  %s / %s  •  %s/s",
      formatBytes(current).c_str(),
      total ? formatBytes(total).c_str() : "?",
      formatBytes(installProgressSpeed_).c_str());
} else {
  sceClibSnprintf(stats, sizeof(stats), "%llu%%  %s / %s  •  %s/s",
      (unsigned long long)pct, formatBytes(current).c_str(),
      total ? formatBytes(total).c_str() : "?",
      formatBytes(installProgressSpeed_).c_str());
}
::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 180, TEXT, 0.88f, stats);
uint64_t eta = 0;
if (installProgressSpeed_ > 0 && total > current) eta = (total - current) / installProgressSpeed_;
char info[180];
if (stageFinalizing)
  sceClibSnprintf(info, sizeof(info), "%s",
      installProgressMessage_.empty()
          ? ::psvitaalive::L("DOWNLOAD_VERIFYING_SEGMENTS")
          : installProgressMessage_.c_str());
else if (installProgressStage_ == "Promoting") {
  const uint64_t elapsed = installPhaseStartedUs_ ?
      (sceKernelGetProcessTimeWide() - installPhaseStartedUs_) / 1000000ULL : 0;
  sceClibSnprintf(info, sizeof(info), "%s: %s",
      ::psvitaalive::L("LABEL_ELAPSED"),
      formatEta(elapsed ? elapsed : 1).c_str());
} else if (indeterminate)
  sceClibSnprintf(info, sizeof(info), "%s: 1 / 1   %s: —",
      ::psvitaalive::L(::psvitaalive::TextId::LabelFile),
      ::psvitaalive::L(::psvitaalive::TextId::LabelEta));
else
  sceClibSnprintf(info, sizeof(info), "%s: 1 / 1   %s: %s",
      ::psvitaalive::L(::psvitaalive::TextId::LabelFile),
      ::psvitaalive::L(::psvitaalive::TextId::LabelEta),
      formatEta(eta).c_str());
::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 212, ACCENT, 0.86f, info);
if (!stageFinalizing && !installProgressMessage_.empty()) {
  const bool preparingNetwork =
      installProgressMessage_ == ::psvitaalive::L("HTTP_STAGE_CONNECTING") ||
      installProgressMessage_ == ::psvitaalive::L("HTTP_STAGE_FINDING_SERVER") ||
      installProgressMessage_ == ::psvitaalive::L("HTTP_STAGE_VERIFYING_FILE") ||
      installProgressMessage_ == ::psvitaalive::L("HTTP_STAGE_VERIFYING_SAVED") ||
      installProgressMessage_ == ::psvitaalive::L("HTTP_STAGE_RECOVERING_PARTS");
  // The elapsed connection/verification phase is intentionally prominent:
  // users must never mistake a 206 safety probe for a stalled download.
  if (installProgressStage_ == "Paused") {
    drawMarqueeText(&font_, x + 28, y + 244, w - 56, ACCENT, 0.86f,
        installProgressMessage_, false);
  } else {
    ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 244,
        preparingNetwork ? ACCENT : DIM, preparingNetwork ? 0.87f : 0.78f,
        ellipsize(installProgressMessage_, preparingNetwork ? 66 : 58).c_str());
  }
}
const bool automaticRecovery = installProgressStage_ == "Paused" &&
    (installProgressMessage_ == ::psvitaalive::L("NET_PAUSED_AUTO_LINK") ||
     installProgressMessage_ == ::psvitaalive::L("NET_PAUSED_AUTO_SOURCE"));
const char* waitHint = nullptr;
if (installProgressStage_ == "Paused")
  waitHint = ::psvitaalive::L(automaticRecovery ? "NET_PAUSED_AUTO_HINT" : "DOWNLOAD_PAUSED_HINT");
else if (stageFinalizing)
  waitHint = ::psvitaalive::L("DOWNLOAD_VERIFYING_HINT");
else if (msgRetry && stageDownload)
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintRetryConnection);
else if (msgRetry && (stageInstall || stageExtract))
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintRetryStep);
else if (stageExtract)
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintExtracting);
else if (stageInstall)
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintInstalling);
else if (indeterminate && stageDownload)
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintConnecting);
else if (stageDownload)
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintDownloadSpeed);
else
  waitHint = ::psvitaalive::L(::psvitaalive::TextId::HintPleaseWait);
drawMarqueeText(&font_, x + 28, y + 276, w - 56,
    (stageDownload && !indeterminate && !msgRetry) ? DIM : ACCENT,
    0.80f, waitHint, false);
// Show the destination while PSP/PS1 media is actually being installed.
if ((stageInstall || stageExtract) &&
    installResultPath_.find(":pspemu/") != std::string::npos) {
    const std::string targetLine = std::string(::psvitaalive::L(::psvitaalive::TextId::LabelPath))
        + ": " + installResultPath_;
    drawFilterMarqueeText(&font_, x + 28, y + 299, w - 56,
        y + 282, y + 304, TEXT, 0.70f, targetLine.c_str(), true);
}
// LOCKED banner — tall + large type, no overlap with button below.
{
  const int lbX = x + 20, lbY = y + 308, lbW = w - 40, lbH = 78;
  const bool isPaused = installProgressStage_ == "Paused";
  if (isPaused) {
    skin::surface(skin::ui_atlas::ui_panel_inset,lbX,lbY,lbW,lbH,SURFACE2);
    drawMarqueeText(&font_, lbX + 16, lbY + 38, lbW - 32, TEXT, 0.88f,
        ::psvitaalive::L(automaticRecovery ? "NET_PAUSED_AUTO_HINT" : "DOWNLOAD_PAUSED_NOTE"), false);
  } else {
  skin::surface(skin::ui_atlas::ui_panel_inset,lbX,lbY,lbW,lbH,RGBA8(0x40,0x10,0x10,255));
  skin::focus(lbX,lbY,lbW,lbH,RED);
  ::psvitaalive::ui::uiDrawText(&font_, lbX + 16, lbY + 28, RED, 0.92f,
      ::psvitaalive::L(::psvitaalive::TextId::LockedBanner1));
  ::psvitaalive::ui::uiDrawText(&font_, lbX + 16, lbY + 56, WHITE, 0.84f,
      ::psvitaalive::L(::psvitaalive::TextId::LockedBanner2));
  }
}
const int cancelH = DOWNLOAD_TOUCH_BUTTON_H;
const bool pausing = installProgressStage_ == "Pausing";
const bool showPause = installPauseSupported_ ||
    (installOutcome_ == 0 && pausing);
const int pauseX = x + (w - DOWNLOAD_TOUCH_GROUP_W) / 2;
const int pauseW = DOWNLOAD_TOUCH_PAUSE_W;
const int cancelW = showPause ? DOWNLOAD_TOUCH_PAUSE_W : DOWNLOAD_TOUCH_GROUP_W;
const int cancelX = showPause
    ? pauseX + DOWNLOAD_TOUCH_PAUSE_W + DOWNLOAD_TOUCH_GAP : pauseX;
const int cancelY = y + DOWNLOAD_TOUCH_Y;
if (showPause) {
  // SQUARE is the actual controller shortcut for pause/resume. Keep one
  // centered row and the same font size as the adjacent cancel button.
  skin::surface(pausing?skin::ui_atlas::ui_button_disabled:skin::ui_atlas::ui_button_primary,pauseX,cancelY,pauseW,cancelH,pausing?SURFACE2:ACCENT);
  const bool paused=installProgressStage_=="Paused";
  const char* plab=::psvitaalive::L(paused?"DOWNLOAD_RESUME_BUTTON":"DOWNLOAD_PAUSE_BUTTON");
  const char* label=plab;
  if (const auto* token=skin::tokenAt(label,label)) {
      label+=std::strlen(token->word);
      while(*label==' ' || *label==':') ++label;
  }
  if(pausing) skin::hint(&font_,pauseX+8,cancelY+34,pauseW-16,DIM,.88f,"...",true);
  else skin::action(&font_,pauseX,cancelY,pauseW,cancelH,BG,.88f,skin::controls_atlas::ctrl_square_classic,label,plab);
}
skin::surface(skin::ui_atlas::ui_button_secondary,cancelX,cancelY,cancelW,cancelH,SURFACE2);
if (!skin::ready()) vita2d_draw_rectangle(cancelX,cancelY,cancelW,2,BORDER);
if (!skin::ready()) vita2d_draw_rectangle(cancelX,cancelY + cancelH - 2,cancelW,2,BORDER);
{
  const char* clab = showPause
      ? ::psvitaalive::L("DOWNLOAD_CANCEL_BUTTON")
      : ::psvitaalive::L(::psvitaalive::TextId::CircleCancelDownload);
  float csc = 0.88f;
  while (csc > 0.58f &&
         ::psvitaalive::ui::uiTextWidth(&font_, csc, clab) > cancelW - 16)
      csc -= 0.05f;
  skin::hint(&font_,cancelX+8,cancelY+34,cancelW-16,WHITE,csc,clab,true,30);
}
skin::hint(&font_,x+28,y+h-18,w-56,DIM,.70f,
    ::psvitaalive::L(showPause ? "DOWNLOAD_PAUSE_FOOTER" : "PROGRESS_FOOTER_HINT"));
}

void drawFooterBar(const ::psvitaalive::ui::UiFont* font, const char* leftHints,bool updates) {
    vita2d_draw_rectangle(0, SCREEN_H - FOOTER_H, SCREEN_W, FOOTER_H, SURFACE2);
    vita2d_draw_rectangle(0, SCREEN_H - FOOTER_H, SCREEN_W, 2, ACCENT);
    vita2d_draw_rectangle(0, SCREEN_H - FOOTER_H + 2, SCREEN_W, 1, ACCENT_SOFT);
    if (!font) return;

    const Ux0SpaceInfo sp = queryUx0Space();
    // Wider panel + larger type for readability on real Vita screens.
    const int panelW = UX0_FOOTER_PANEL_W;
    const int panelH = FOOTER_H - 4;
    const int panelX = SCREEN_W - panelW - 6;
    const int panelY = SCREEN_H - FOOTER_H + 2;
    // Reserve space for News + Report chips so hints never sit under them
    const int chipW = 100;
    const int hintsRight = panelX - QUEUE_CHIP_RESERVE - (updates?QUEUE_CHIP_RESERVE:0) - chipW - 8 - chipW - 8 - 8;
    const int hintsMaxW = std::max(48, hintsRight - 12);
    if (leftHints) skin::footer(font,12,SCREEN_H-FOOTER_H,hintsMaxW,FOOTER_H,TEXT,leftHints);
    // UX0 is one large touch target, not a tiny chip. Keep the free-space
    // summary prominent on line 1 and dedicate nearly all line 2 to the
    // action label; a bright filled button is easier to recognize on Vita.
    // Keep only the large themed call-to-action. An extra accent outline
    // around the entire UX0 card felt visually crowded on real PS Vita.
    skin::surface(skin::ui_atlas::ui_card,panelX,panelY,panelW,panelH,SURFACE);

    ::psvitaalive::ui::uiDrawText(font, panelX + 11, panelY + 19,
        ACCENT, 0.79f, "UX0");

    if (sp.ok) {
        char summary[72];
        sceClibSnprintf(summary, sizeof(summary), "%s free / %s",
            formatBytesShort(sp.freeBytes).c_str(),
            formatBytesShort(sp.totalBytes).c_str());
        // The accessible capacity line stays in one row across all card sizes.
        float summaryScale = 0.78f;
        while (summaryScale > 0.64f &&
               ::psvitaalive::ui::uiTextWidth(font, summaryScale, summary) > panelW - 70)
            summaryScale -= 0.02f;
        ::psvitaalive::ui::uiDrawText(font, panelX + 62, panelY + 19,
            WHITE, summaryScale, summary);
    } else {
        ::psvitaalive::ui::uiDrawText(font, panelX + 62, panelY + 19,
            DIM, 0.75f, "--");
    }

    // High-contrast call to action: 262x23 on the Vita's 960px screen.
    // Use the whole UX0 card as touch target; no separate narrow hitbox.
    const int ctaX = panelX + 9, ctaY = panelY + 23;
    const int ctaW = panelW - 18, ctaH = 23;
    skin::surface(skin::ui_atlas::ui_button_primary,ctaX,ctaY,ctaW,ctaH,ACCENT);
    const char* ctaLabel = ::psvitaalive::L("STORAGE_OPEN_HINT");
    float ctaScale = 0.86f;
    const int textMaxW = ctaW - 43;
    while (ctaScale > 0.64f &&
           ::psvitaalive::ui::uiTextWidth(font, ctaScale, ctaLabel) > textMaxW)
        ctaScale -= 0.02f;
    const int textW = ::psvitaalive::ui::uiTextWidth(font, ctaScale, ctaLabel);
    ::psvitaalive::ui::uiDrawText(font,
        ctaX + 11 + (textMaxW - textW) / 2, ctaY + 17,
        BG, ctaScale, ctaLabel);
    if (!skin::icon(skin::icons_atlas::icon_forward,ctaX+ctaW-28,ctaY+2,20,BG))
        ::psvitaalive::ui::uiDrawText(font,ctaX+ctaW-25,ctaY+17,BG,.90f,">");

    // Preserve the original UX0 usage bar, but make it a compact bottom
    // accent to avoid reducing the label's readable height.
    const int barX = panelX + 9, barY = panelY + panelH - 3;
    const int barW = panelW - 18, barH = 2;
    vita2d_draw_rectangle(barX, barY, barW, barH, BORDER);
    if (sp.ok && sp.totalBytes > 0) {
        float used = 1.f - (float)((double)sp.freeBytes / (double)sp.totalBytes);
        used = std::max(0.f, std::min(1.f, used));
        const unsigned fill = used > 0.90f ? RGBA8(0xE0, 0x32, 0x32, 255)
                            : (used > 0.75f ? RGBA8(0xFF, 0xB0, 0x20, 255) : ACCENT);
        vita2d_draw_rectangle(barX, barY, (int)(barW * used), barH, fill);
    }
}


void FullCatalogScreen::tryShowEssentialPluginsPrompt() {
    if (essentialPluginsPromptDone_) return;
    if (themeSetupVisible_ || newsVisible_) return;
    if (catalogLoading_ || installProgressActive_ || pluginRebootModal_) return;
    if (essentialInstallRunning_) return;

    essentialMissing_.clear();
    struct Def {
        const char* name;
        const char* desc;
        const char* url;
        const char* extractPath;
        const char* section;
        const char* line;
        const char* pathA;
        const char* pathB;
    };
    static const Def kDefs[] = {
        {
            "kubridge.skprx",
            "Kernel bridge (bythos14 v0.3.1 Hotfix) required by many Android ports.",
            "https://archive.org/download/plugins-ps-vita/kubridge%20v0.3.1%20hotfix.skprx",
            "ur0:tai/",
            "*KERNEL",
            "ur0:tai/kubridge.skprx",
            "ur0:tai/kubridge.skprx",
            nullptr
        },
        {
            "fd_fix.skprx",
            "File-descriptor fix that improves stability of some homebrew.",
            "https://archive.org/download/plugins-ps-vita/fd_fix.skprx",
            "ur0:tai/",
            "*KERNEL",
            "ur0:tai/fd_fix.skprx",
            "ur0:tai/fd_fix.skprx",
            nullptr
        },
        {
            "libshacccg.suprx",
            "Offline shader compiler required by some OpenGL ES ports (not listed in config.txt).",
            "https://archive.org/download/plugins-ps-vita/libshacccg.suprx",
            "ur0:data/",
            "none",
            "ur0:data/libshacccg.suprx",
            "ur0:data/libshacccg.suprx",
            "ur0:/data/libshacccg.suprx"
        },
    };
    // Refresh detector so RePatch / FdFix flags match current taiHEN state.
    pluginsStatus_ = ::psvitaalive::PluginDetector::scan();

    for (const Def& d : kDefs) {
        std::vector<std::string> paths;
        if (d.pathA) paths.emplace_back(d.pathA);
        if (d.pathB) paths.emplace_back(d.pathB);

        // FdFix is not needed when RePatch is active (same IO redirect role).
        // Prefer never proposing both; RePatch satisfies the FdFix requirement.
        const bool isFdFix = (d.name && std::strstr(d.name, "fd_fix") != nullptr);
        if (isFdFix && (pluginsStatus_.repatch || pluginsStatus_.fdFix)) {
            diagnostics::log(pluginsStatus_.repatch
                ? "[UI] essential plugins: skip fd_fix (RePatch active)"
                : "[UI] essential plugins: skip fd_fix (FdFix already installed)");
            continue;
        }

        if (essentialPluginFullyInstalled(d.section, d.line, paths)) continue;
        EssentialPluginSpec s;
        s.name = d.name;
        // Localized description (names stay as filenames)
        if (std::strstr(d.name, "kubridge"))
            s.desc = ::psvitaalive::L(::psvitaalive::TextId::EssentialPluginKubridgeDesc);
        else if (std::strstr(d.name, "fd_fix"))
            s.desc = ::psvitaalive::L(::psvitaalive::TextId::EssentialPluginFdFixDesc);
        else if (std::strstr(d.name, "libshacccg") || std::strstr(d.name, "shacccg"))
            s.desc = ::psvitaalive::L(::psvitaalive::TextId::EssentialPluginShacccgDesc);
        else
            s.desc = d.desc ? d.desc : "";
        s.url = d.url;
        s.extractPath = d.extractPath;
        s.section = d.section;
        s.line = d.line;
        s.checkPaths = std::move(paths);
        essentialMissing_.push_back(std::move(s));
    }

    essentialPluginsPromptDone_ = true;
    if (essentialMissing_.empty()) {
        diagnostics::log("[UI] essential plugins: all present");
        return;
    }
    essentialPluginsModal_ = true;
    essentialPluginsFocus_ = 0;
    diagnostics::log(std::string("[UI] essential plugins missing count=") + std::to_string(essentialMissing_.size()));
}

void FullCatalogScreen::closeEssentialPluginsPrompt(bool install) {
    if (!essentialPluginsModal_) return;
    if (install && !guardCatalogAction()) return;
    essentialPluginsModal_ = false;
    if (!install) {
        diagnostics::log("[UI] essential plugins: remind later");
        showToast(::psvitaalive::L(::psvitaalive::TextId::EssentialRemindToast), 2200);
        return;
    }
    if (!linkAction_) {
        showToast(::psvitaalive::L(::psvitaalive::TextId::InstallerNotReady), 1800);
        return;
    }
    essentialInstallQueue_ = essentialMissing_;
    essentialInstallIndex_ = 0;
    essentialInstallRunning_ = true;
    essentialInstallLastOutcome_ = -1;
    diagnostics::log(std::string("[UI] essential plugins: installing ") + std::to_string(essentialInstallQueue_.size()));
    kickNextEssentialPluginInstall();
}

void FullCatalogScreen::kickNextEssentialPluginInstall() {
    if (!essentialInstallRunning_) return;
    if (essentialInstallIndex_ >= essentialInstallQueue_.size()) {
        essentialInstallRunning_ = false;
        essentialInstallQueue_.clear();
        pluginRebootModal_ = true;
        diagnostics::log("[UI] essential plugins: all done — reboot modal");
        return;
    }
    if (!linkAction_) {
        essentialInstallRunning_ = false;
        showToast(::psvitaalive::L(::psvitaalive::TextId::InstallerNotReady), 1800);
        return;
    }
    const EssentialPluginSpec& s = essentialInstallQueue_[essentialInstallIndex_];
    // Re-scan: skip fd_fix if RePatch appeared, or any plugin now fully present.
    pluginsStatus_ = ::psvitaalive::PluginDetector::scan();
    const bool isFdFix = (s.name.find("fd_fix") != std::string::npos);
    if (isFdFix && pluginsStatus_.repatch) {
        diagnostics::log("[UI] essential plugins skip fd_fix (RePatch active)");
        ++essentialInstallIndex_;
        kickNextEssentialPluginInstall();
        return;
    }
    if (isFdFix && pluginsStatus_.fdFix) {
        diagnostics::log("[UI] essential plugins skip fd_fix (already installed)");
        ++essentialInstallIndex_;
        kickNextEssentialPluginInstall();
        return;
    }
    // Skip if it appeared on disk since the prompt (e.g. user installed elsewhere)
    if (essentialPluginFullyInstalled(s.section, s.line, s.checkPaths)) {
        diagnostics::log(std::string("[UI] essential plugins skip already present: ") + s.name);
        ++essentialInstallIndex_;
        kickNextEssentialPluginInstall();
        return;
    }
    CatalogItem dummy;
    dummy.name = s.name;
    CatalogLink link;
    link.type = "Plugin";
    link.name = s.name;
    link.url = s.url;
    link.extractPath = s.extractPath;
    link.section = s.section;
    link.line = s.line;
    link.recommended = true;
    diagnostics::log(std::string("[UI] essential plugins install ")
                     + std::to_string(essentialInstallIndex_ + 1) + "/"
                     + std::to_string(essentialInstallQueue_.size()) + " " + s.name);
    essentialInstallLastOutcome_ = 0;
    if (!linkAction_(dummy, link)) {
        showToast(std::string(::psvitaalive::L(::psvitaalive::TextId::CouldNotStartPrefix)) + " " + s.name, 2000);
        essentialInstallRunning_ = false;
        essentialInstallQueue_.clear();
    }
}

void FullCatalogScreen::essentialPluginsTryAdvanceFromProgress(int outcome) {
    if (!essentialInstallRunning_) return;
    if (outcome == essentialInstallLastOutcome_) return;
    essentialInstallLastOutcome_ = outcome;

    if (outcome == 2 || outcome == 3) {
        diagnostics::log(std::string("[UI] essential plugins stopped at ")
                         + std::to_string(essentialInstallIndex_ + 1)
                         + (outcome == 3 ? " (cancelled)" : " (failed)"));
        essentialInstallRunning_ = false;
        essentialInstallQueue_.clear();
        // If at least one plugin may have been installed earlier in the queue, still offer reboot.
        if (essentialInstallIndex_ > 0) {
            pluginRebootModal_ = true;
        }
        return;
    }
    if (outcome != 1) return;

    // Acknowledge completed result so the controller returns to Idle before next job.
    if (installAcknowledge_) installAcknowledge_();
    ++essentialInstallIndex_;
    // Small deferral: kick next on next progress tick path — call immediately.
    kickNextEssentialPluginInstall();
}

void FullCatalogScreen::drawEssentialPluginsOverlay() {
    if (!essentialPluginsModal_ || !font_) return;
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 200));
    // Large type for real Vita (960x544) — avoid the tiny scales that look fine on desktop.
    const int w = 820, h = 460;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, SURFACE);
        vita2d_draw_rectangle(x, y, w, 4, ACCENT);
        vita2d_draw_rectangle(x, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x + w - 4, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x, y + h - 4, w, 4, ACCENT);
    }

    const int textMaxW = w - 56; // left/right padding 28 each
    const int contentBottom = y + h - 100; // leave room for buttons

    ::psvitaalive::ui::uiDrawText(&font_, x + 28, y + 44, WHITE, 1.18f, ::psvitaalive::L(::psvitaalive::TextId::EssentialPluginsTitle));

    // Subtitle: wrap so it never escapes the modal.
    const float subSc = 0.88f;
    const int subLh = 26;
    int ty = y + 72;
    {
        const char* sub = ::psvitaalive::L(::psvitaalive::TextId::EssentialPluginsSubtitle);
        auto subLines = wrapTextToWidth(&font_, subSc, sub ? sub : "", textMaxW);
        for (const auto& ln : subLines) {
            if (ty > contentBottom) break;
            ::psvitaalive::ui::uiDrawText(&font_, x + 28, ty, TEXT, subSc, ln.c_str());
            ty += subLh;
        }
        ty += 10;
    }

    // Plugin name + multi-line description (word-wrap to modal width).
    const float nameSc = 1.02f;
    const float descSc = 0.84f;
    const int nameLh = 28;
    const int descLh = 24;
    for (const auto& s : essentialMissing_) {
        if (ty + nameLh > contentBottom) break;
        ::psvitaalive::ui::uiDrawText(&font_, x + 28, ty, ACCENT, nameSc, s.name.c_str());
        ty += nameLh;
        auto descLines = wrapTextToWidth(&font_, descSc, s.desc, textMaxW - 8);
        for (const auto& ln : descLines) {
            if (ty > contentBottom) break;
            ::psvitaalive::ui::uiDrawText(&font_, x + 36, ty, DIM, descSc, ln.c_str());
            ty += descLh;
        }
        ty += 12; // gap between plugins
    }

    const int btnH = 58, gap = 14;
    const int btnY = y + h - 82;
    const int btnW = (w - 56 - gap) / 2;
    const int x0 = x + 28;
    const int x1 = x0 + btnW + gap;

    // Install button — same pulse border as Install All
    {
        const float pulse = 0.40f + 0.60f * focusPulse();
        const unsigned borderA = (unsigned)(120.f + 135.f * pulse);
        const unsigned borderCol = (essentialPluginsFocus_ == 0)
            ? withAlpha(ACCENT, borderA)
            : BORDER;
        skin::surface(skin::ui_atlas::ui_button_secondary,x0,btnY,btnW,btnH,essentialPluginsFocus_==0?ACCENT:SURFACE2);
        skin::focus(x0,btnY,btnW,btnH,borderCol);
        const char* lab = ::psvitaalive::L(::psvitaalive::TextId::EssentialInstallPlugins);
        const float sc = 0.98f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, lab);
        ::psvitaalive::ui::uiDrawText(&font_, x0 + (btnW - tw) / 2, btnY + 38,
                             essentialPluginsFocus_ == 0 ? BG : WHITE, sc, lab);
    }
    // Remind later
    {
        skin::surface(skin::ui_atlas::ui_button_secondary,x1, btnY, btnW, btnH, essentialPluginsFocus_ == 1 ? ACCENT : SURFACE2);
        
        const char* lab = ::psvitaalive::L(::psvitaalive::TextId::EssentialRemindLater);
        const float sc = 0.98f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, lab);
        ::psvitaalive::ui::uiDrawText(&font_, x1 + (btnW - tw) / 2, btnY + 38,
                             essentialPluginsFocus_ == 1 ? BG : WHITE, sc, lab);
    }
    skin::hint(&font_,x+28,y+h-16,w-56,DIM,.72f,::psvitaalive::L(::psvitaalive::TextId::EssentialNavHint));
}

void FullCatalogScreen::drawPluginRebootOverlay() {
    if (!pluginRebootModal_) return;
    // Shared by the individual plugin path and the essential-plugin queue.
    // Keep the touch hitbox in handleTouch() in sync with this panel.
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 200));
    const int w = 820, h = 408;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, SURFACE);
        vita2d_draw_rectangle(x, y, w, 4, ACCENT);
        vita2d_draw_rectangle(x, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x + w - 4, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x, y + h - 4, w, 4, ACCENT);
    }

    // Fit each translated line within the console's 960px display;
    // the dialog is infrequent, so no per-frame global caches are needed.
    auto drawFitted = [&](int tx, int ty, unsigned color, float scale,
                          const char* value, int maxWidth) {
        if (!value) return;
        while (scale > 0.60f &&
               ::psvitaalive::ui::uiTextWidth(&font_, scale, value) > maxWidth)
            scale -= 0.02f;
        ::psvitaalive::ui::uiDrawText(&font_, tx, ty, color, scale, value);
    };
    drawFitted(x + 28, y + 45, WHITE, 1.00f,
        ::psvitaalive::L(::psvitaalive::TextId::PluginRebootTitle), w - 56);
    drawFitted(x + 28, y + 91, TEXT, 0.81f,
        ::psvitaalive::L(::psvitaalive::TextId::PluginRebootLine1), w - 56);
    drawFitted(x + 28, y + 123, TEXT, 0.81f,
        ::psvitaalive::L(::psvitaalive::TextId::PluginRebootLine2), w - 56);

    // Recovery instructions must remain obvious before the user presses Restart.
    skin::surface(skin::ui_atlas::ui_panel_inset,x+24,y+148,w-48,128,SURFACE2);
    drawFitted(x + 42, y + 179, ACCENT, 0.85f,
        ::psvitaalive::L("PLUGIN_REBOOT_SAFETY_TITLE"), w - 84);
    drawFitted(x + 42, y + 213, WHITE, 0.76f,
        ::psvitaalive::L(::psvitaalive::TextId::PluginRebootLine3), w - 84);
    drawFitted(x + 42, y + 245, TEXT, 0.76f,
        ::psvitaalive::L(::psvitaalive::TextId::PluginRebootLine4), w - 84);

    const int bw = w - 56, bh = 54;
    const int bx = x + 28, by = y + h - 84;
    skin::surface(skin::ui_atlas::ui_button_secondary,bx, by, bw, bh, ACCENT);
    const char* lab = ::psvitaalive::L(::psvitaalive::TextId::PluginRebootButton);
    const float sc = 0.88f;
    const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, lab);
    ::psvitaalive::ui::uiDrawText(&font_, bx + (bw - tw) / 2, by + 36, BG, sc, lab);
    drawFitted(x + 28, y + h - 15, DIM, 0.55f,
        ::psvitaalive::L(::psvitaalive::TextId::PluginRebootFooter), w - 56);
}

void FullCatalogScreen::drawFullCatalog(){startSkinFrame();vita2d_set_clear_color(BG);vita2d_clear_screen();drawHeader(SCREEN_W);drawTabs(SCREEN_W);drawCatalogPanel(0,HEADER_H+TABS_H,SCREEN_W,SCREEN_H-HEADER_H-TABS_H-FOOTER_H,false);drawFooterBar(&font_, navigationFocus_.visible && navigationFocus_.zone != FocusZone::Catalog && chromeNavigationAvailable() ? ::psvitaalive::L("NAV_CHROME_HINT") : ::psvitaalive::L(::psvitaalive::TextId::FooterCatalog),updateChipVisible());drawReportChip();drawDiscordChip();drawUpdateChip();drawQueueChip();drawChromeFocus(FocusZone::Footer,3,SCREEN_W-UX0_FOOTER_PANEL_W-6,SCREEN_H-FOOTER_H+2,UX0_FOOTER_PANEL_W,FOOTER_H-4);if(catalogLoading_||installProgressActive_||catalogSplashAlpha_>0.01f)drawLoadingOverlay();if(newsVisible_)drawNewsOverlay();if(themeSetupVisible_)drawThemeSetupOverlay();if(reportConfirmVisible_)drawReportConfirmOverlay();if(dataRequestConfirmVisible_)drawDataRequestConfirmOverlay();if(installAllPhase_!=InstallAllPhase::Hidden&&installAllPhase_!=InstallAllPhase::Running)drawInstallAllOverlay();if(essentialPluginsModal_)drawEssentialPluginsOverlay();if(pspSetupModal_)drawPspSetupOverlay();if(pluginRebootModal_)drawPluginRebootOverlay();if(pluginChoiceModal_||installAllPhase_==InstallAllPhase::PickPlugin)drawPluginChoiceOverlay();if(filterModalOpen_)drawFilterOverlay();if(!catalogError_.empty())::psvitaalive::ui::uiDrawText(&font_,18,HEADER_H+TABS_H+26,ACCENT,.66f,catalogError_.c_str());drawToast();if(!webQrFromSpaceWarning_)drawWebQrOverlay();if(archiveWarningVisible_)drawArchiveServiceOverlay();finishUiFrame();}void FullCatalogScreen::drawSplitDetail(){startSkinFrame();vita2d_set_clear_color(BG);vita2d_clear_screen();drawHeader(SCREEN_W);drawTabs(SCREEN_W);int top=HEADER_H+TABS_H,hh=SCREEN_H-HEADER_H-TABS_H-FOOTER_H,lw=CATALOG_PANEL_W;drawCatalogPanel(0,top,lw,hh,true);drawDetailPanel(lw,top,SCREEN_W-lw,hh);vita2d_draw_rectangle(lw-1,top,2,hh,BORDER);drawFooterBar(&font_, navigationFocus_.visible && navigationFocus_.zone != FocusZone::Catalog && chromeNavigationAvailable() ? ::psvitaalive::L("NAV_CHROME_HINT") : (state_.activePanel==UiPanel::Catalog ? ::psvitaalive::L(::psvitaalive::TextId::FooterDetailList) : (gallery_.focused?::psvitaalive::L("GALLERY_FOCUS_HINT") : ::psvitaalive::L("COMM_DETAIL_HINT"))),updateChipVisible());drawReportChip();drawDiscordChip();drawUpdateChip();drawQueueChip();drawChromeFocus(FocusZone::Footer,3,SCREEN_W-UX0_FOOTER_PANEL_W-6,SCREEN_H-FOOTER_H+2,UX0_FOOTER_PANEL_W,FOOTER_H-4);if(catalogLoading_||installProgressActive_||catalogSplashAlpha_>0.01f)drawLoadingOverlay();if(newsVisible_)drawNewsOverlay();if(themeSetupVisible_)drawThemeSetupOverlay();if(reportConfirmVisible_)drawReportConfirmOverlay();if(dataRequestConfirmVisible_)drawDataRequestConfirmOverlay();if(installAllPhase_!=InstallAllPhase::Hidden&&installAllPhase_!=InstallAllPhase::Running)drawInstallAllOverlay();if(essentialPluginsModal_)drawEssentialPluginsOverlay();if(pspSetupModal_)drawPspSetupOverlay();if(pluginRebootModal_)drawPluginRebootOverlay();if(pluginChoiceModal_||installAllPhase_==InstallAllPhase::PickPlugin)drawPluginChoiceOverlay();if(!webQrFromSpaceWarning_)drawWebQrOverlay();if(savedZipActionVisible_)drawSavedZipActionOverlay();if(gallery_.modalActive())drawGalleryViewer();if(archiveWarningVisible_)drawArchiveServiceOverlay();drawToast();finishUiFrame();}void FullCatalogScreen::drawOpeningDetail(){float p=transitionProgress();int lw=SCREEN_W-(int)(DETAIL_PANEL_W*p),rw=SCREEN_W-lw;startSkinFrame();vita2d_set_clear_color(BG);vita2d_clear_screen();drawHeader(SCREEN_W);drawTabs(SCREEN_W);int top=HEADER_H+TABS_H,hh=SCREEN_H-HEADER_H-TABS_H-FOOTER_H;drawCatalogPanel(0,top,lw,hh,true);if(rw>0)drawDetailPanel(lw,top,rw,hh);finishUiFrame();}void FullCatalogScreen::drawClosingDetail(){float p=1.0f-transitionProgress();int lw=SCREEN_W-(int)(DETAIL_PANEL_W*p),rw=SCREEN_W-lw;startSkinFrame();vita2d_set_clear_color(BG);vita2d_clear_screen();drawHeader(SCREEN_W);drawTabs(SCREEN_W);int top=HEADER_H+TABS_H,hh=SCREEN_H-HEADER_H-TABS_H-FOOTER_H;drawCatalogPanel(0,top,lw,hh,true);if(rw>0)drawDetailPanel(lw,top,SCREEN_W-lw,hh);finishUiFrame();}void FullCatalogScreen::finishUiFrame(){
    // The catalog/background, existing modals and keyboard share one frame.
    // Keyboard input owns the controls, so the catalog is drawn without
    // updating input, animations or new image textures underneath.
    drawQueueArrival();
    if(admissionSpaceNotice_.visible)drawAdmissionSpaceWarning();
    if(webQrFromSpaceWarning_)drawWebQrOverlay();
    if(keyboard_.active())
        keyboard_.drawOverlay(&font_, {BG,SURFACE,SURFACE2,BORDER,TEXT,DIM,ACCENT});
    finishPanelFrame();
}

void FullCatalogScreen::beginPanelReveal(){
    panelRevealUs_=sceKernelGetProcessTimeWide();
    panelRevealTouchAwaitRelease_=true;
}

bool FullCatalogScreen::panelRevealActive() const {
    return panelRevealUs_ &&
        panelReveal::active(sceKernelGetProcessTimeWide()-panelRevealUs_);
}

void FullCatalogScreen::finishPanelFrame(){
    // Use one screen-sized rectangle rather than buffering two live scenes.
    // All visible branches reach here after their content and toast drawing.
    if(panelRevealUs_){
        const auto opacity=panelReveal::opacity(sceKernelGetProcessTimeWide()-panelRevealUs_);
        if(opacity){
            vita2d_disable_clipping();
            vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,withAlpha(BG,opacity));
        }else panelRevealUs_=0;
    }
    finishFrame();
}

void FullCatalogScreen::setQueueCallbacks(const ::psvitaalive::queue::Session* session,
                                          QueueGroupFn group,QueueActionFn action) {
    queueSession_=session; queueGroup_=std::move(group); queueAction_=std::move(action);
}
bool FullCatalogScreen::queueRecoveryItem(const ::psvitaalive::queue::RecoveryEntry& r,CatalogItem& out) const {
    if(static_cast<uint8_t>(state_.catalog)!=r.catalogType) return false;
    const CatalogItem* match=nullptr;
    for(const auto& item:allItems_) {
        if(item.id!=r.appId || item.titleId!=r.titleId || item.version!=r.version ||
           item.versionDate!=r.versionDate || item.dataRevision!=r.dataRevision) continue;
        if(match)return false;
        match=&item;
    }
    if(!match)return false;
    out=*match; return true;
}
bool FullCatalogScreen::queueExternalReady() const {
    return !installProgressActive_ && !admissionSpaceNotice_.visible && !selfUpdateBusy_.load() && !essentialInstallRunning_ &&
           !pluginRebootModal_ && !storageVisible_ && !installedDataVisible_ &&
           storageWorker_<0 && installedDataWorker_<0;
}
const ::psvitaalive::queue::Job* FullCatalogScreen::queuedJobFor(const CatalogItem& item) const {
    using S=::psvitaalive::queue::State;
    if(!queueSession_ || !queueProtected_) return nullptr;
    for(const auto& j:queueSession_->jobs())
        if((j.state==S::Waiting || j.state==S::Running) &&
           ((!item.titleId.empty() && j.titleId==item.titleId) ||
            (!item.id.empty() && j.appId==item.id))) return &j;
    return nullptr;
}
const char* FullCatalogScreen::queueJobLabel(const ::psvitaalive::queue::Job& j) const {
    using S=::psvitaalive::queue::State;
    using I=::psvitaalive::InstallStatus::State;
    const char* key="QUEUE_WAITING";
    switch(j.state) {
    case S::Waiting:
        switch(j.hold) {
        case ::psvitaalive::queue::Hold::Manual:key="QUEUE_HOLD_MANUAL";break;
        case ::psvitaalive::queue::Hold::Retry:key="QUEUE_RETRY_PENDING";break;
        case ::psvitaalive::queue::Hold::Space:key="QUEUE_WAIT_SPACE";break;
        case ::psvitaalive::queue::Hold::Network:key="QUEUE_WAIT_NETWORK";break;
        case ::psvitaalive::queue::Hold::Exhausted:key="QUEUE_HOLD_RETRY";break;
        case ::psvitaalive::queue::Hold::None:
            if(queueWaitingSpace_)key="QUEUE_WAIT_SPACE";
            else if(queueWaitingNetwork_)key="QUEUE_WAIT_NETWORK";
            break;
        }
        break;
    case S::Running:
        key="QUEUE_PREPARING";
        if(queueSession_->activeToken().job==j.id) {
            if(queueSession_->cancelRequested()) key="QUEUE_CANCELLING";
            else if(queueStatus_.zipRecoveryAvailable) key="QUEUE_RECOVERY";
            else if(queueStatus_.state==I::Paused) key="QUEUE_PAUSED";
            else if(queueStatus_.stage=="Verifying")return ::psvitaalive::L("DOWNLOAD_VERIFYING_TITLE");
            else if(queueStatus_.stage=="Retrying")return ::psvitaalive::L(::psvitaalive::TextId::StageRetrying);
            else if(queueStatus_.stage=="BGDL")return ::psvitaalive::L(::psvitaalive::TextId::StagePreparingDownload);
            else if(queueStatus_.stage.find("Extract")!=std::string::npos || queueStatus_.stage.find("Unzip")!=std::string::npos)
                return ::psvitaalive::L(::psvitaalive::TextId::StageExtracting);
            else if(queueStatus_.state==I::Downloading) key="QUEUE_DOWNLOADING";
            else if(queueStatus_.state==I::Installing) key="QUEUE_INSTALLING";
        }
        break;
    case S::Completed:key="QUEUE_DONE";break;
    case S::HandedOff:key="QUEUE_HANDOFF";break;
    case S::Partial:key="QUEUE_PARTIAL";break;
    case S::Failed:key="QUEUE_FAILED";break;
    case S::Cancelled:key="QUEUE_CANCELLED";break;
    case S::Skipped:key="QUEUE_SKIPPED";break;
    }
    return ::psvitaalive::L(key);
}
void FullCatalogScreen::setQueueFrame(bool protectedSession,bool report,
        const ::psvitaalive::InstallStatus& status,bool waitingSpace,bool invariantBlocked,
        bool waitingNetwork,bool globalPaused,bool pauseTransition) {
    const bool changed=queueProtected_!=protectedSession;
    // A probe crossing an installer mutation or session boundary is discarded,
    // even if the worker finishes after the next download starts.
    if (changed || (queueInstallProbePhaseSafe(queueStatus_, queuePauseTransition_) &&
                    !queueInstallProbePhaseSafe(status, pauseTransition)))
        invalidateAsyncInstallProbe();
    const bool newReport=report && !queueReport_;
    queueProtected_=protectedSession; queueReport_=report;
    if(protectedSession)communityStickerCache_.tick(false,false);
    using TimingState=::psvitaalive::InstallStatus::State;
    queueStatus_=status; queueWaitingSpace_=waitingSpace; queueInvariantBlocked_=invariantBlocked;
    queueWaitingNetwork_=waitingNetwork;queueGlobalPaused_=globalPaused;queuePauseTransition_=pauseTransition;
    if(pauseTransition && status.state==TimingState::Downloading) {
        queueStatus_.stage="Pausing";queueStatus_.message=::psvitaalive::L("QUEUE_PAUSING");
    }
    syncQueueDisplay(!newReport);
    if(newReport) { queueDetail_=false; queueConfirmCancel_=false; queueMove(0); }
    if(queueStorageReturn_ && !storageVisible_ && storageWorker_<0 && !installedDataVisible_) {
        queueStorageReturn_=false;
        if(protectedSession || report)openQueue(queueSelectedId_,false);
    }
    if(changed) {
        gQueueSessionProtection=protectedSession;
        if(gProtectionPhase!=ProtectionPhase::Deleting)
            protectionUpdateForJob(protectedSession,0,"Downloading");
        if(protectedSession) {
            queueReportedSteps_.clear();
            queueReportSendingJob_=0;
            // Preserve only the just-admitted icon through the first-session
            // texture reset, if it is already resident. Ownership stays in the
            // normal LRU; no duplicate decode or extra GPU allocation.
            std::string keepPath;
            vita2d_texture* keepIcon=nullptr;
            if(imageCache_ && queueSession_ && !queueSession_->jobs().empty()) {
                const auto& url=queueSession_->jobs().back().iconUrl;
                if(!url.empty())keepPath=imageCache_->pathFor(url,"app");
                const auto it=textures_.find(keepPath);
                if(it!=textures_.end() && it->second) {
                    keepIcon=it->second;
                    textures_.erase(it);
                }
            }
            releaseTextures();
            if(keepIcon) {
                textures_[keepPath]=keepIcon;
                touchTexture(keepPath);
            }
            if(imageCache_) imageCache_->cancelAll();
            mediaTexturesSuspended_=false;
        }
        if(!protectedSession) { savedZipProbeAtUs_=0; requestUx0SpaceRefresh(); }
    }
    if(report && !queueVisible_ && !keyboard_.active() &&
       !reportConfirmVisible_ && !dataRequestConfirmVisible_ && !webQrVisible_ &&
       !filterModalOpen_ && !pspSetupModal_ && !pluginChoiceModal_ &&
       installAllPhase_==InstallAllPhase::Hidden && !isTransitioning()) openQueue();
    if(!protectedSession && !report && queueVisible_ && queueSession_ && queueSession_->jobs().empty() &&
       (!queueHistory_ || queueHistory_->entries().empty()) &&
       (!queueRecovery_ || queueRecovery_->entries().empty())) {
        // Idle manager may remain open until user explicitly goes back.
        queueDetail_=false; queueSelectedId_=0;
    }
}
void FullCatalogScreen::queueAccepted(uint64_t id,bool /*first*/) {
    // Admission and persistent checkpoint already succeeded. Never animate
    // duplicate/rejected requests, and never change navigation or worker state.
    queueArrivalUs_=0;
    queueArrivalIconPath_.clear();
    queueArrivalFromDetail_=false;
    const auto* job=queueSession_?queueSession_->find(id):nullptr;
    if(job && !queueVisible_ && !queueReport_ &&
       (state_.mode==UiMode::SPLIT_DETAIL || state_.mode==UiMode::FULL_CATALOG)) {
        const int selected=selectedIndex();
        if(state_.mode==UiMode::SPLIT_DETAIL && selected>=0 &&
           selected<static_cast<int>(catalogView().size())) {
            const auto& item=catalogView()[selected];
            queueArrivalFromDetail_=(!job->titleId.empty() && item.titleId==job->titleId) ||
                (!job->appId.empty() && item.id==job->appId);
        }
        if(imageCache_ && !job->iconUrl.empty()) {
            queueArrivalIconPath_=imageCache_->pathFor(job->iconUrl,"app");
            if(textures_.find(queueArrivalIconPath_)!=textures_.end())
                touchTexture(queueArrivalIconPath_);
        }
        queueArrivalUs_=sceKernelGetProcessTimeWide();
    }
    showToast(::psvitaalive::L("QUEUE_ADDED"),3800);
}
void FullCatalogScreen::queueJobSettled(const ::psvitaalive::queue::Job& job,bool dataReceiptOk) {
    invalidateInstallStatus(job.titleId);
    using Q=::psvitaalive::queue::State;
    using K=::psvitaalive::queue::UpdateKind;
    if(job.state!=Q::Waiting && job.state!=Q::Running && job.updateKind!=K::None) {
        for(auto it=updateRows_.begin();it!=updateRows_.end();++it) {
            if(it->index>=allItems_.size() || allItems_[it->index].titleId!=job.titleId)continue;
            const bool appOk=std::any_of(job.steps.begin(),job.steps.end(),[](const auto& st){
                return st.component==::psvitaalive::queue::Component::App && st.state==Q::Completed;});
            const bool filesOk=dataReceiptOk && ::psvitaalive::queue::shouldWriteDataRevision(job);
            if((it->kind==K::Vpk && appOk)||(it->kind==K::Data && filesOk)||
               (it->kind==K::All && appOk && filesOk)) {
                updateSelected_.erase(it->index);updateRows_.erase(it);
            } else if(it->kind==K::All && appOk) {
                it->kind=K::Data;it->localVersion=job.version;
            } else if(it->kind==K::All && filesOk) {
                it->kind=K::Vpk;it->localDr=job.dataRevision;
            }
            break;
        }
        if(updateTouchDown_){updateTouchDown_=false;updateTouchAwaitRelease_=true;}
        moveUpdateFocus(0);
    }
    savedZipProbeAtUs_=0; detailGameFilesCheckMs_=0;
    if(state_.catalog==CatalogType::PspGames || state_.catalog==CatalogType::Ps1Games)
        installedGameIndex().invalidate();
    // Wizard indices must remain valid until it closes; postpone rebuild.
    if(isInstallStateFilter() && installAllPhase_==InstallAllPhase::Hidden &&
       !pspSetupModal_ && !pluginChoiceModal_) rebuildFilteredItems();
    if(!queueVisible_) showToast(::psvitaalive::L("QUEUE_STEP_FINISHED"),2800);
}
void FullCatalogScreen::openQueue(uint64_t id,bool detail) {
    if(!queueSession_ || installProgressActive_ || selfUpdateBusy_.load() ||
       essentialInstallRunning_ || storageVisible_ || installedDataVisible_ || pluginRebootModal_) return;
    queueArrivalUs_=0; queueArrivalIconPath_.clear();
    syncQueueDisplay(false);queueReorderUs_=0;
    queueVisible_=true; queueDetail_=detail; queueSelectedId_=id;
    queueScroll_=0; queueStepScroll_=0; queueStepFocus_=0; queueConfirmCancel_=false;
    queueAwaitRelease_=true; queueTouchAwaitRelease_=true; queueTouchDown_=false; touchDown_=false;
    queueVerticalNavigation_.reset();
    beginPanelReveal();
    const auto& jobs=queueSession_->jobs();
    if(queueHistoryMode()) {
        refreshQueueHistoryIcons();
        queueRecoveryVisible_=queueRecovery_ && !queueRecovery_->entries().empty();
        queueSelectedId_=queueRecoveryMode()?1:(queueHistory_->entries().empty()?0:1);
        queueDetail_=false;
    } else if(!queueSession_->find(id) && !jobs.empty())
        queueSelectedId_=queueDisplayIds_.empty()?jobs.front().id:queueDisplayIds_.front();
    queueMove(0);
}
void FullCatalogScreen::closeQueue() {
    if(queueReport_) {
        if(queueReportSendingJob_) {showToast(::psvitaalive::L("ALL_REPORT_SENDING"),1800);return;}
        const bool reboot=queueSession_ && queueSession_->restartRequired();
        if(!queueAction_ || !queueAction_(QueueAction::CloseReport,0)) return;
        queueReport_=false;
        if(reboot) pluginRebootModal_=true;
    }
    queueVisible_=queueDetail_=queueConfirmCancel_=false;
    if(updateCenterVisible_) {
        if(pluginRebootModal_)closeUpdateCenter();
        else {updateTouchAwaitRelease_=true;updateTouchDown_=false;updateNavigation_.reset();}
    }
    queueVerticalNavigation_.reset();
    verticalNavHeld_=false;
    queueReorderUs_=0;
    queueTouchDown_=touchDown_=false;
    chromeConfirmAwaitRelease_=true;
    beginPanelReveal();
}
bool FullCatalogScreen::queueReorderActive() const {
    return queueReorderUs_ && sceKernelGetProcessTimeWide()-queueReorderUs_<320000ULL;
}
void FullCatalogScreen::syncQueueDisplay(bool allowAnimation) {
    if(!queueSession_)return;
    const auto generation=queueSession_->generation();
    if(generation==queueDisplayGeneration_)return;
    queueDisplayGeneration_=generation;
    auto next=queueDisplayOrder(queueSession_->jobs());
    if(next==queueDisplayIds_)return;
    const bool sameSize=next.size()==queueDisplayIds_.size();
    const auto* selectedJob=queueSession_->find(queueSelectedId_);
    // Do not silently move focus away from a job the user just paused;
    // the next Square/Play must still refer to the same selected identity.
    const bool heldSelection=selectedJob && selectedJob->state==::psvitaalive::queue::State::Waiting &&
        (selectedJob->hold==::psvitaalive::queue::Hold::Manual || selectedJob->hold==::psvitaalive::queue::Hold::Exhausted);
    const bool followHead=!heldSelection && queueScroll_==0 && !queueDisplayIds_.empty() &&
        queueSelectedId_==queueDisplayIds_.front() && !queueDetail_ && !queueConfirmCancel_;
    const bool animate=allowAnimation && sameSize && !next.empty() &&
        queueVisible_ && !queueHistoryMode() && !queueDetail_ && !queueConfirmCancel_ && !gProtectionActive;
    queuePreviousDisplayIds_=std::move(queueDisplayIds_);
    queuePreviousScroll_=queueScroll_;
    queueDisplayIds_=std::move(next);
    if(!queueHistoryMode()) {
        if(followHead && !queueDisplayIds_.empty())queueSelectedId_=queueDisplayIds_.front();
        if(!queueDetail_) {
            const auto selected=std::find(queueDisplayIds_.begin(),queueDisplayIds_.end(),queueSelectedId_);
            if(selected==queueDisplayIds_.end())queueSelectedId_=queueDisplayIds_.empty()?0:queueDisplayIds_.front();
            const int index=selected==queueDisplayIds_.end()?0:static_cast<int>(selected-queueDisplayIds_.begin());
            queueScroll_=std::max(0,std::min(queueScroll_,std::max(0,(int)queueDisplayIds_.size()-kQueueRows)));
            if(index<queueScroll_)queueScroll_=index;
            if(index>=queueScroll_+kQueueRows)queueScroll_=index-kQueueRows+1;
        }
    }
    queueReorderUs_=animate?sceKernelGetProcessTimeWide():0;
    if(animate && queueTouchDown_) {
        // Never turn a tap that began on the old card into a tap on a new one.
        queueTouchDown_=false;queueTouchAwaitRelease_=true;
    }
}
int FullCatalogScreen::queueDisplayRowY(int index) const {
    const int target=index-queueScroll_;
    if(!queueReorderActive())return kQueueRowTop+target*kQueueRowPitch;
    const auto old=std::find(queuePreviousDisplayIds_.begin(),queuePreviousDisplayIds_.end(),queueDisplayIds_[index]);
    if(old==queuePreviousDisplayIds_.end())return kQueueRowTop+target*kQueueRowPitch;
    const int from=std::max(-1,std::min(kQueueRows,static_cast<int>(old-queuePreviousDisplayIds_.begin())-queuePreviousScroll_));
    const int to=std::max(-1,std::min(kQueueRows,target));
    const float p=std::min(1.f,static_cast<float>(sceKernelGetProcessTimeWide()-queueReorderUs_)/320000.f);
    const float ease=p*p*(3.f-2.f*p);
    return kQueueRowTop+static_cast<int>((from+(to-from)*ease)*kQueueRowPitch);
}
void FullCatalogScreen::queueMove(int delta) {
    if(!queueSession_)return;
    if(queueHistoryMode()) {
        const int count=static_cast<int>(queueRecoveryMode()?queueRecovery_->entries().size():queueHistory_->entries().size());
        if(!count) { queueSelectedId_=0; queueScroll_=0; return; }
        const int i=std::max(0,std::min(count-1,static_cast<int>(queueSelectedId_?queueSelectedId_-1:0)+delta));
        queueSelectedId_=static_cast<uint64_t>(i+1);
        if(i<queueScroll_)queueScroll_=i;
        if(i>=queueScroll_+kQueueRows)queueScroll_=i-kQueueRows+1;
        return;
    }
    syncQueueDisplay();
    if(delta)queueReorderUs_=0;
    if(queueDisplayIds_.empty()){queueSelectedId_=0;queueScroll_=0;return;}
    int i=0;
    for(size_t n=0;n<queueDisplayIds_.size();++n) if(queueDisplayIds_[n]==queueSelectedId_) {i=(int)n;break;}
    i=std::max(0,std::min((int)queueDisplayIds_.size()-1,i+delta));
    queueSelectedId_=queueDisplayIds_[i];
    if(i<queueScroll_)queueScroll_=i;
    if(i>=queueScroll_+kQueueRows)queueScroll_=i-kQueueRows+1;
}
void FullCatalogScreen::toggleQueueRecovery() {
    if(!queueHistoryMode() || !queueRecovery_ || queueRecovery_->entries().empty())return;
    queueRecoveryVisible_=!queueRecoveryVisible_; queueDetail_=queueConfirmCancel_=false;
    queueScroll_=queueStepScroll_=0; queueSelectedId_=1; queueMove(0);
}
void FullCatalogScreen::queueCommand(QueueAction a) {
    if(!queueAction_)return;
    if(!queueAction_(a,queueSelectedId_)) {
        if(a!=QueueAction::RestoreRecovery)showToast(::psvitaalive::L("QUEUE_BUSY"),3500);
    } else if(a==QueueAction::Pause || a==QueueAction::Resume || a==QueueAction::ToggleGlobalPause) {
        queuePauseInputAfterUs_=sceKernelGetProcessTimeWide()+500000ULL;
        queueAwaitRelease_=true;
    } else if(queueHistoryMode()) {
        if(!queueRecoveryMode())queueRecoveryVisible_=false;
        queueMove(0);
    }
}
bool FullCatalogScreen::queueStepReported(uint64_t job,size_t step) const {
    return std::find(queueReportedSteps_.begin(),queueReportedSteps_.end(),
        std::make_pair(job,step))!=queueReportedSteps_.end();
}
bool FullCatalogScreen::canReportQueueStep(const ::psvitaalive::queue::Job& job,size_t index) const {
    if(index>=job.steps.size() || queueStepReported(job.id,index))return false;
    const auto& step=job.steps[index];
    return queueFailureReportEligible(step.state==::psvitaalive::queue::State::Failed,
        step.details.archiveSourceUnavailable,step.result,step.details.stage) &&
        !isNonReportableInstallError(step.result);
}
void FullCatalogScreen::openQueueJobDetail() {
    // Start with the full component list, including successful steps.
    queueDetail_=true;queueStepScroll_=0;queueStepFocus_=0;
}
void FullCatalogScreen::moveQueueStepFocus(int delta) {
    const auto* job=queueSession_?queueSession_->find(queueSelectedId_):nullptr;
    if(!job || job->steps.empty())return;
    queueStepFocus_=std::max(0,std::min(static_cast<int>(job->steps.size())-1,queueStepFocus_+delta));
    if(queueStepFocus_<queueStepScroll_)queueStepScroll_=queueStepFocus_;
    if(queueStepFocus_>=queueStepScroll_+kQueueStepRows)queueStepScroll_=queueStepFocus_-kQueueStepRows+1;
}
void FullCatalogScreen::sendQueueStepReport(uint64_t id,size_t index) {
    const auto* job=queueSession_?queueSession_->find(id):nullptr;
    if(!queueDetail_ || queueHistoryMode() || !job || !canReportQueueStep(*job,index))return;
    if(reportBusy_.load() || reportThread_>=0 || reportUiState_==1 || queueReportSendingJob_) {
        showToast(::psvitaalive::L("ALL_REPORT_SENDING"),1800);return;
    }
    const auto& step=job->steps[index];
    ReportTargetOverrides target;
    target.appName=job->name;target.titleId=job->titleId;target.version=job->version;
    target.fileName=step.details.fileName.empty()?step.fileName:step.details.fileName;
    // Preserve the failed step's metadata; never append URLs, zRIFs or saved paths.
    const std::string context="Queue step "+std::to_string(index+1)+"/"+
        std::to_string(job->steps.size())+" | stage="+step.details.stage+" | error="+step.result;
    const bool download=step.details.stage=="Downloading" || step.details.stage=="Download" ||
        step.details.stage=="Retrying" || isDownloadFacingFailure(classifyInstallFailure(step.result,step.details.stage));
    reportUiState_=0;
    trySendErrorReport(download?"Queue download failed":"Queue installation failed",context,&target,true);
    if(reportUiState_==1) {queueReportSendingJob_=id;queueReportSendingStep_=index;}
}
bool FullCatalogScreen::queueGlobalPauseAvailable() const {
    return queueProtected_ && !queueReport_ && !queueConfirmCancel_ && !queuePauseTransition_ &&
        sceKernelGetProcessTimeWide()>=queuePauseInputAfterUs_;
}
bool FullCatalogScreen::queueResumeSelected() const {
    using S=::psvitaalive::queue::State;
    using H=::psvitaalive::queue::Hold;
    if(!queueSession_)return false;
    const auto* job=queueSession_->find(queueSelectedId_);
    if(!job)return false;
    if(job->state==S::Waiting)return job->hold!=H::None || queueWaitingSpace_;
    return queueSession_->activeToken().job==job->id &&
        queueStatus_.state==::psvitaalive::InstallStatus::State::Paused;
}
bool FullCatalogScreen::queuePauseAvailable() const {
    using I=::psvitaalive::InstallStatus::State;
    using C=::psvitaalive::queue::Component;
    using S=::psvitaalive::queue::State;
    if(!queueGlobalPauseAvailable() || !queueSession_ || queueSession_->cancelRequested())return false;
    const auto token=queueSession_->activeToken();
    const auto* job=queueSession_->find(queueSelectedId_);
    if(!job)return false;
    if(job->state==S::Waiting)return true;
    if(token.job!=job->id || token.step>=job->steps.size() || queueStatus_.zipRecoveryAvailable)return false;
    const auto comp=job->steps[token.step].component;
    if(comp==C::SystemPackage || comp==C::SavedZip)return false;
    return (!queueGlobalPaused_ && queueStatus_.state==I::Paused) ||
        (queueStatus_.state==I::Downloading && queueStatus_.stage=="Downloading");
}
bool FullCatalogScreen::queueCancelAvailable() const {
    using S=::psvitaalive::queue::State;
    using I=::psvitaalive::InstallStatus::State;
    using C=::psvitaalive::queue::Component;
    if(!queueProtected_ || !queueSession_)return false;
    const auto* job=queueSession_->find(queueSelectedId_);
    if(!job)return false;
    if(job->state==S::Waiting)return true;
    if(job->state!=S::Running)return false;
    const auto token=queueSession_->activeToken();
    if(!token.job)return queueSession_->ownerId()==job->id;
    if(token.job!=job->id || token.step>=job->steps.size())return false;
    if(queueStatus_.zipRecoveryAvailable)return true;
    if(queueSession_->cancelRequested())return false;
    if(queueStatus_.state==I::Downloading || queueStatus_.state==I::Paused)return true;
    return queueStatus_.state==I::Installing && job->steps[token.step].component!=C::Plugin;
}
void FullCatalogScreen::openQueueStorage() {
    if(!queueProtected_ || !queueWaitingSpace_ || queueReport_ || queueConfirmCancel_)return;
    openStorageMenu();
    if(storageVisible_) {
        queueStorageReturn_=true;queueVisible_=false;queueTouchDown_=false;touchDown_=false;
    }
}
void FullCatalogScreen::drawQueueArrival() {
    if(!queueArrivalUs_)return;
    constexpr uint64_t flightUs=560000ULL, pulseUs=480000ULL;
    const uint64_t now=sceKernelGetProcessTimeWide();
    const uint64_t elapsed=now>=queueArrivalUs_?now-queueArrivalUs_:0;
    const bool catalogViewVisible=state_.mode==UiMode::FULL_CATALOG || state_.mode==UiMode::SPLIT_DETAIL;
    if(elapsed>=flightUs+pulseUs || !catalogViewVisible || queueVisible_ || queueReport_ ||
       !queueProtected_ || gProtectionActive || keyboard_.active() || catalogLoading_ ||
       installProgressActive_ || newsVisible_ || themeSetupVisible_ ||
       reportConfirmVisible_ || dataRequestConfirmVisible_ || webQrVisible_ ||
       filterModalOpen_ || archiveWarningVisible_ || savedZipActionVisible_ ||
       pspSetupModal_ || pluginChoiceModal_ || essentialPluginsModal_ || pluginRebootModal_ ||
       (installAllPhase_!=InstallAllPhase::Hidden && installAllPhase_!=InstallAllPhase::Running)) {
        queueArrivalUs_=0;queueArrivalIconPath_.clear();return;
    }
    const int chipX=SCREEN_W-UX0_FOOTER_PANEL_W-6-QUEUE_CHIP_RESERVE;
    const int chipY=SCREEN_H-FOOTER_H+4, chipH=FOOTER_H-8;
    const float tx=chipX+QUEUE_CHIP_W*.5f, ty=chipY+chipH*.5f;
    // Overlay is drawn after catalog panels, outside their clip rectangles.
    vita2d_disable_clipping();
    if(queueArrivalFromDetail_ && elapsed<flightUs) {
        const float p=static_cast<float>(elapsed)/static_cast<float>(flightUs);
        const float eased=p*p*(3.f-2.f*p);
        const float sx=SCREEN_W*.5f+12.f+36.f, sy=HEADER_H+TABS_H+14.f+36.f;
        const float cx=sx+(tx-sx)*eased+64.f*4.f*p*(1.f-p);
        const float cy=sy+(ty-sy)*eased;
        const int size=static_cast<int>(72.f+(20.f-72.f)*eased);
        const int x=static_cast<int>(cx-size*.5f),y=static_cast<int>(cy-size*.5f);
        skin::surface(skin::ui_atlas::ui_card,x-3,y-3,size+6,size+6,SURFACE2);
        skin::focus(x-3,y-3,size+6,size+6,ACCENT);
        const auto it=textures_.find(queueArrivalIconPath_);
        if(it!=textures_.end() && it->second) {
            const float w=static_cast<float>(vita2d_texture_get_width(it->second));
            const float h=static_cast<float>(vita2d_texture_get_height(it->second));
            if(w>0.f && h>0.f) {
                const float sc=std::min(size/w,size/h);
                vita2d_draw_texture_scale(it->second,cx-w*sc*.5f,cy-h*sc*.5f,sc,sc);
                return;
            }
        }
        // No cached icon yet: draw the same download motif as the footer.
        const int unit=std::max(2,size/8), ax=static_cast<int>(cx), ay=static_cast<int>(cy);
        vita2d_draw_rectangle(ax-unit/2,ay-2*unit,unit,3*unit,ACCENT);
        vita2d_draw_rectangle(ax-unit*2,ay,unit*4,unit,ACCENT);
        vita2d_draw_rectangle(ax-unit,ay+unit,unit*2,unit,ACCENT);
        vita2d_draw_rectangle(ax-unit*2,ay+unit*2,unit*4,unit/2+1,ACCENT);
        return;
    }
    // A non-detail admission has no trustworthy icon origin, so pulse the
    // destination directly. After flight, pulse the same destination.
    const uint64_t age=queueArrivalFromDetail_?elapsed-flightUs:elapsed;
    if(age>=pulseUs) {queueArrivalUs_=0;queueArrivalIconPath_.clear();return;}
    const float p=static_cast<float>(age)/static_cast<float>(pulseUs);
    const int pad=2+static_cast<int>(4.f*p);
    const unsigned glow=withAlpha(ACCENT,static_cast<unsigned>(230.f*(1.f-p)));
    skin::focus(chipX-pad,chipY-pad,QUEUE_CHIP_W+2*pad,chipH+2*pad,glow);
    skin::focus(chipX,chipY,QUEUE_CHIP_W,chipH,glow);
}

namespace {
using UK=::psvitaalive::queue::UpdateKind;
const char* updateKindLabel(UK k) {
    return k==UK::Data?::psvitaalive::L("DR_UPDATE_DATA_TITLE"):
        k==UK::All?::psvitaalive::L("DR_UPDATE_ALL_TITLE"):
        ::psvitaalive::L(::psvitaalive::TextId::PrimaryUpdate);
}
}
int FullCatalogScreen::updateCount() const {
    return state_.catalog==CatalogType::Homebrew?static_cast<int>(updateRows_.size()):0;
}
bool FullCatalogScreen::updateScanning() const {
    return updateScanActive_ && updateScanDirty_ && state_.catalog==CatalogType::Homebrew &&
           !catalogLoading_ && !queueProtected_ && !queueReport_;
}
bool FullCatalogScreen::updateChipVisible() const {
    return updateCount()>0 || updateScanning();
}
bool FullCatalogScreen::updateBatchAllowed(bool all) const {
    if(updateScanning() || updateBatchNext_<updateBatch_.size() || queueReport_ || !queueGroup_)return false;
    for(const auto& row:updateRows_)
        if(row.index<allItems_.size() && (all || updateSelected_.count(row.index)) &&
           !queuedJobFor(allItems_[row.index]))return true;
    return false;
}
UK FullCatalogScreen::classifyUpdate(const CatalogItem& item,const LocalInstallInfo& local) const {
    if(local.state==LocalInstallState::UpdateAvailable)
        return ::psvitaalive::update::shouldUseInstallAllForUpdate(true,item.dataRevision,
            itemHasDataOrGameFiles(item),local.dataRevision)?UK::All:UK::Vpk;
    return local.dataUpdateAvailable && itemHasDataOrGameFiles(item)?UK::Data:UK::None;
}
void FullCatalogScreen::resetUpdateScan(bool clearRows) {
    invalidateAsyncInstallProbe();
    updateScanDirty_=true;updateScanDirReady_=false;updateScanActive_=false;updateScanNext_=0;
    updateScanRows_.clear();updateInstalledIds_.clear();updateScanAfterUs_=0;
    if(clearRows) {
        updateRows_.clear();updateSelected_.clear();updateBatch_.clear();updateBatchNext_=0;
        updateCenterVisible_=false;updateFocus_=updateScroll_=0;
        if(navigationFocus_.zone==FocusZone::Footer && navigationFocus_.index==4)navigationFocus_.index=2;
    }
}
void FullCatalogScreen::advanceUpdateScan() {
    auto& p=gAsyncInstallProbe;
    const bool safe=state_.catalog==CatalogType::Homebrew && !queueProtected_ && !queueReport_ &&
        !catalogLoading_ && !installProgressActive_ && !storageVisible_ && !installedDataVisible_ &&
        !essentialInstallRunning_ && !selfUpdateBusy_.load() && !keyboard_.active() &&
        !gProtectionActive && !queueVisible_ && installAllPhase_==InstallAllPhase::Hidden &&
        !pluginChoiceModal_ && !pspSetupModal_ && !isTransitioning() && state_.mode!=UiMode::SETTINGS;
    const uint64_t now=sceKernelGetProcessTimeWide();
    if(p.globalScan && p.slot.load(std::memory_order_acquire)==InstallProbeSlot::Ready) {
        if(state_.catalog==CatalogType::Homebrew && !catalogLoading_ &&
           p.requestEpoch==p.epoch && updateScanDirty_) {
            if(p.scanDirectory) {
                if(p.directoryOk) {
                    updateInstalledIds_=std::move(p.directoryIds);updateScanDirReady_=true;
                } else {
                    updateScanActive_=false;updateScanAfterUs_=now+30000000ULL;
                    diagnostics::log("[Updates] ux0:app scan failed; retaining count");
                }
            } else if(updateScanNext_<allItems_.size()) {
                const auto& item=allItems_[updateScanNext_];
                if(item.titleId==p.originalTitleId && item.version==p.version && item.dataRevision==p.dataRevision) {
                    auto& entry=installProbeCache()[p.key];
                    entry.info=p.result;entry.checkedMs=p.checkedMs;entry.valid=true;
                    const auto kind=classifyUpdate(item,p.result);
                    if(kind!=UK::None)updateScanRows_.push_back({updateScanNext_,kind,p.result.installedVersion,p.result.dataRevision});
                    ++updateScanNext_;
                }
            }
        }
        p.directoryIds.clear();p.globalScan=false;p.scanDirectory=false;
        p.slot.store(InstallProbeSlot::Empty,std::memory_order_release);
    }
    if(!safe || p.thread<0 || now<updateScanAfterUs_ || now/1000ULL<installStatusWarmupUntilMs_ ||
       catalogSwitchCooldownFrames_ || verticalNavHeld_ ||
       (!updateCenterVisible_ && (imageWorkResumeAfterUs_>now ||
          std::fabs(catalogScrollTarget()-visualCatalogScroll_)>0.08f ||
          std::fabs(static_cast<float>(state_.detailScroll)-visualDetailScroll_)>4.0f)) ||
       updateBatchNext_<updateBatch_.size() ||
       p.slot.load(std::memory_order_acquire)!=InstallProbeSlot::Empty)return;
    // A completed scan remains authoritative until catalog/install invalidation.
    // Merely waiting, navigating or closing the center must not restart it.
    if(!updateScanDirty_)return;
    if(updateScanDirReady_) {
        unsigned examined=0;
        while(updateScanNext_<allItems_.size() && examined++<64) {
            const auto tid=InstalledGameIndex::normalize(allItems_[updateScanNext_].titleId);
            if(!tid.empty() && updateInstalledIds_.count(tid))break;
            ++updateScanNext_;
        }
        if(updateScanNext_>=allItems_.size()) {
            const size_t focusedIndex=updateFocus_>=0 && updateFocus_<static_cast<int>(updateRows_.size())?
                updateRows_[updateFocus_].index:static_cast<size_t>(-1);
            updateRows_.swap(updateScanRows_);updateScanRows_.clear();
            // Keep the directory snapshot for cache-only negative badge/filter checks.
            for(size_t r=0;r<updateRows_.size();++r)if(updateRows_[r].index==focusedIndex){updateFocus_=static_cast<int>(r);break;}
            if(updateTouchDown_){updateTouchDown_=false;updateTouchAwaitRelease_=true;}
            for(auto it=updateSelected_.begin();it!=updateSelected_.end();) {
                if(std::none_of(updateRows_.begin(),updateRows_.end(),[&](const auto& row){return row.index==*it;}))it=updateSelected_.erase(it);
                else ++it;
            }
            updateScanDirty_=false;updateScanActive_=false;updateScanAfterUs_=0;moveUpdateFocus(0);
            if(!updateChipVisible() && navigationFocus_.zone==FocusZone::Footer && navigationFocus_.index==4)navigationFocus_.index=2;
            diagnostics::log("[Updates] confirmed="+std::to_string(updateRows_.size()));
            return;
        }
        const auto& item=allItems_[updateScanNext_];
        const auto tid=InstalledGameIndex::normalize(item.titleId);
        if(tid.empty() || !updateInstalledIds_.count(tid))return;
        p.originalTitleId=item.titleId;p.tid=tid;p.version=item.version;p.dataRevision=item.dataRevision;
        p.key=installProbeKey(tid,item.version,item.dataRevision);
    }
    p.globalScan=true;p.scanDirectory=!updateScanDirReady_;p.requestEpoch=p.epoch;
    p.slot.store(InstallProbeSlot::Pending,std::memory_order_release);updateScanAfterUs_=now+250000ULL;
    const int rc=sceKernelSignalSema(p.wake,1);
    if(rc<0) {
        logInstallProbeError("sceKernelSignalSema",rc);
        updateScanActive_=false;updateScanAfterUs_=now+30000000ULL;
        p.globalScan=false;p.scanDirectory=false;p.slot.store(InstallProbeSlot::Empty,std::memory_order_release);
    } else updateScanActive_=true;
}
void FullCatalogScreen::drawUpdateChip() {
    if(!updateChipVisible() || !font_)return;
    const int x=SCREEN_W-UX0_FOOTER_PANEL_W-6-2*QUEUE_CHIP_RESERVE,y=SCREEN_H-FOOTER_H+4,h=FOOTER_H-8;
    skin::surface(skin::ui_atlas::ui_button_secondary,x,y,QUEUE_CHIP_W,h,SURFACE);
    const bool scanning=updateScanning();
    const auto& glyph=skin::icons_atlas::icon_update;
    const int iconSize=30, ix=x+5, iy=y+(h-iconSize)/2;
    if(scanning) {
        const float angle=6.2831853f*static_cast<float>(sceKernelGetProcessTimeWide()%1200000ULL)/1200000.f;
        if(!skin::rotatedIcon(glyph,ix,iy,iconSize,angle,ACCENT))skin::icon(glyph,ix,iy,iconSize,ACCENT);
    } else skin::icon(glyph,ix,iy,iconSize,ACCENT);
    const auto n=scanning?std::string("..."):updateCount()>99?std::string("99+"):std::to_string(updateCount());
    skin::hint(&font_,x+34,y+28,30,ACCENT,.77f,n.c_str(),true);
    drawChromeFocus(FocusZone::Footer,4,x,y,QUEUE_CHIP_W,h);
}
void FullCatalogScreen::openUpdateCenter() {
    if(!updateChipVisible() || !chromeNavigationAvailable())return;
    updateCenterVisible_=true;updateFocus_=updateScroll_=0;
    verticalNavHeld_=false;
    updateTouchAwaitRelease_=true;updateTouchDown_=false;touchDown_=false;
    chromeConfirmAwaitRelease_=true;updateNavigation_.reset();
    beginPanelReveal();
}
void FullCatalogScreen::closeUpdateCenter() {
    if(!updateCenterVisible_)return;
    updateCenterVisible_=false;
    // Accepted batch intent survives closing the center; catalog switching is
    // excluded until all remaining admissions have been attempted.
    updateSelected_.clear();updateTouchDown_=false;touchDown_=false;
    chromeConfirmAwaitRelease_=true;updateNavigation_.reset();
    if(!updateChipVisible() && navigationFocus_.zone==FocusZone::Footer && navigationFocus_.index==4)navigationFocus_.index=2;
    beginPanelReveal();
}
void FullCatalogScreen::moveUpdateFocus(int delta) {
    const int count=static_cast<int>(updateRows_.size());
    updateFocus_=std::max(0,std::min(updateFocus_+delta,std::max(0,count-1)));
    updateScroll_=std::max(0,std::min(updateScroll_,std::max(0,count-kQueueRows)));
    if(updateFocus_<updateScroll_)updateScroll_=updateFocus_;
    if(updateFocus_>=updateScroll_+kQueueRows)updateScroll_=updateFocus_-kQueueRows+1;
}
void FullCatalogScreen::activateUpdateRow() {
    if(updateFocus_<0 || updateFocus_>=static_cast<int>(updateRows_.size()))return;
    const size_t idx=updateRows_[updateFocus_].index;
    if(idx>=allItems_.size())return;
    if(const auto* job=queuedJobFor(allItems_[idx])) {openQueue(job->id,true);return;}
    if(updateSelected_.count(idx))updateSelected_.erase(idx);
    else updateSelected_.insert(idx);
}
void FullCatalogScreen::openUpdateApp() {
    if(updateFocus_<0 || updateFocus_>=static_cast<int>(updateRows_.size()))return;
    const size_t idx=updateRows_[updateFocus_].index;
    if(idx>=allItems_.size())return;
    if(const auto* job=queuedJobFor(allItems_[idx])) {openQueue(job->id,true);return;}
    closeUpdateCenter();
    filterMode_=ContentFilter::All;filterCategory_="";applySearch("");
    state_.mode=UiMode::FULL_CATALOG;state_.activePanel=UiPanel::Catalog;
    state_.focusIndex=static_cast<int>(idx);
    state_.catalogScrollRow=std::max(0,std::min(state_.focusIndex/3,totalRows()-visibleRowsFull()));
    navigationFocus_.catalog();startOpeningDetail();
}
bool FullCatalogScreen::buildUpdateLinks(const CatalogItem& item,UK kind,std::vector<CatalogLink>& out) const {
    out.clear();
    if(kind==UK::All && itemHasPluginLinks(item))return false;
    auto pick=[&](const char* group,bool required)->bool {
        std::vector<int> opts;collectInstallAllOptions(item,group,opts);
        int choice=-1,recommended=-1;unsigned valid=0,recs=0;
        const bool app=std::strcmp(group,"download")==0;
        for(int n:opts) {
            const auto& link=item.linkDetails[n];
            if(link.url.empty() || !actionableLink(link))continue;
            if(app) {
                auto path=link.url.substr(0,link.url.find_first_of("?#")),name=link.name;
                for(char& ch:path)ch=static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                for(char& ch:name)ch=static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if(!(path.size()>=4 && path.compare(path.size()-4,4,".vpk")==0) &&
                   !(name.size()>=4 && name.compare(name.size()-4,4,".vpk")==0))continue;
            }
            ++valid;choice=n;if(link.recommended){++recs;recommended=n;}
        }
        if(!valid)return !required && opts.empty();
        if(valid>1 && recs!=1)return false;
        if(recs==1)choice=recommended;
        const auto& link=item.linkDetails[choice];
        if(!app && link.extractPath.empty())return false;
        out.push_back(link);return true;
    };
    if(kind==UK::Vpk || kind==UK::All)if(!pick("download",true))return false;
    if(kind==UK::Data || kind==UK::All) {
        const size_t before=out.size();
        if(!pick("game",false)||!pick("data",false)||out.size()==before)return false;
    }
    return !out.empty();
}
void FullCatalogScreen::startUpdateBatch(bool all) {
    if(!updateBatchAllowed(all) || !guardCatalogAction())return;
    updateBatch_.clear();updateBatchNext_=0;updateBatchAccepted_=updateBatchSkipped_=0;
    for(const auto& row:updateRows_)
        if(row.index<allItems_.size() && (all || updateSelected_.count(row.index)) && !queuedJobFor(allItems_[row.index]))
            updateBatch_.push_back(row.index);
    updateBatchAfterUs_=0;
    diagnostics::log("[Updates] batch requested count="+std::to_string(updateBatch_.size()));
}
void FullCatalogScreen::advanceUpdateBatch() {
    if(queueReport_ || updateBatchNext_>=updateBatch_.size() || catalogLoading_ ||
       keyboard_.active() || gProtectionActive || storageVisible_ || installedDataVisible_ ||
       installAllPhase_!=InstallAllPhase::Hidden || pluginChoiceModal_ || pspSetupModal_ ||
       isTransitioning() || archiveWarningVisible_)return;
    const auto now=sceKernelGetProcessTimeWide();
    // Queue admission is independent of execution. The shared submit path
    // already reserves space, checks duplicates and saves recovery; an active
    // install must not delay admission of a new waiting update.
    if(now<updateBatchAfterUs_ || !queueExternalReady())return;
    updateBatchAfterUs_=now+250000ULL;
    const auto index=updateBatch_[updateBatchNext_++];
    const auto it=std::find_if(updateRows_.begin(),updateRows_.end(),[&](const auto& row){return row.index==index;});
    if(it!=updateRows_.end() && index<allItems_.size() && !queuedJobFor(allItems_[index])) {
        std::vector<CatalogLink> links;
        if(buildUpdateLinks(allItems_[index],it->kind,links) &&
           queueGroup_(allItems_[index],links,it->kind)==1) {
            ++updateBatchAccepted_;updateSelected_.erase(index);
        } else ++updateBatchSkipped_;
    }
    if(updateBatchNext_>=updateBatch_.size()) {
        updateBatch_.clear();updateBatchNext_=0;
        showToast(std::string(::psvitaalive::L("UC_ADDED"))+": "+std::to_string(updateBatchAccepted_)+
            (updateBatchSkipped_?" | "+std::to_string(updateBatchSkipped_)+" "+::psvitaalive::L("UC_SKIPPED"):""),5600);
    }
}
void FullCatalogScreen::handleUpdateInput(uint32_t pressed,uint32_t held) {
    if(pressed&SCE_CTRL_CIRCLE){closeUpdateCenter();return;}
    const int step=updateNavigation_.sample(held&SCE_CTRL_UP,held&SCE_CTRL_DOWN,sceKernelGetProcessTimeWide());
    if(step) {
        moveUpdateFocus(step);imageWorkResumeAfterUs_=sceKernelGetProcessTimeWide()+IMAGE_NAV_RELEASE_GRACE_US;
    }
    if(pressed&SCE_CTRL_CROSS)activateUpdateRow();
    else if((pressed&SCE_CTRL_RIGHT) && updateFocus_>=0 && updateFocus_<static_cast<int>(updateRows_.size()) &&
        updateRows_[updateFocus_].index<allItems_.size() && !queuedJobFor(allItems_[updateRows_[updateFocus_].index]))openUpdateApp();
    else if(pressed&SCE_CTRL_SQUARE)startUpdateBatch(false);
    else if(pressed&SCE_CTRL_TRIANGLE)startUpdateBatch(true);
}
// Shared manager list geometry and tested update footer hitboxes; each
// view retains its own selection and action dispatch.
void FullCatalogScreen::handleUpdateTouch(const SceTouchData& touch) {
    if(updateTouchAwaitRelease_) {if(!touch.reportNum)updateTouchAwaitRelease_=false;return;}
    if(touch.reportNum) {
        const int x=touch.report[0].x*SCREEN_W/1920,y=touch.report[0].y*SCREEN_H/1088;
        if(!updateTouchDown_){updateTouchDown_=true;updateTouchMoved_=false;updateTouchX_=x;updateTouchY_=y;}
        else if(std::abs(y-updateTouchY_)>=45 && updateTouchY_>=kQueueRowTop && updateTouchY_<kQueueRowTop+kQueueRows*kQueueRowPitch) {
            moveUpdateFocus(y<updateTouchY_?1:-1);updateTouchY_=y;updateTouchMoved_=true;
            imageWorkResumeAfterUs_=sceKernelGetProcessTimeWide()+IMAGE_NAV_RELEASE_GRACE_US;
        }
        return;
    }
    if(!updateTouchDown_)return;
    updateTouchDown_=false;if(updateTouchMoved_)return;
    const int x=updateTouchX_,y=updateTouchY_;
    if(x>=20 && x<940 && y>=kQueueRowTop && y<kQueueRowTop+kQueueRows*kQueueRowPitch) {
        if((y-kQueueRowTop)%kQueueRowPitch>=kQueueRowHeight)return;
        const int row=updateScroll_+(y-kQueueRowTop)/kQueueRowPitch;
        if(row>=0 && row<static_cast<int>(updateRows_.size())) {
            updateFocus_=row;moveUpdateFocus(0);activateUpdateRow();
        }
        return;
    }
    const bool canOpen=updateFocus_>=0 && updateFocus_<static_cast<int>(updateRows_.size()) &&
        updateRows_[updateFocus_].index<allItems_.size() && !queuedJobFor(allItems_[updateRows_[updateFocus_].index]);
    switch(updateFooterActionAt(x,y,canOpen,updateBatchAllowed(false),updateBatchAllowed(true))) {
    case UpdateFooterAction::Back:closeUpdateCenter();break;
    case UpdateFooterAction::Select:activateUpdateRow();break;
    case UpdateFooterAction::OpenApp:openUpdateApp();break;
    case UpdateFooterAction::Selection:startUpdateBatch(false);break;
    case UpdateFooterAction::All:startUpdateBatch(true);break;
    case UpdateFooterAction::None:break;
    }
}
void FullCatalogScreen::drawQueueChip() {
    if(!font_)return;
    const int x=SCREEN_W-UX0_FOOTER_PANEL_W-6-QUEUE_CHIP_RESERVE,y=SCREEN_H-FOOTER_H+4;
    const int h=FOOTER_H-8;
    skin::surface(skin::ui_atlas::ui_button_secondary,x,y,QUEUE_CHIP_W,h,SURFACE);
    int count=0;
    if(queueSession_) for(const auto& j:queueSession_->jobs())
        if(j.state==::psvitaalive::queue::State::Waiting || j.state==::psvitaalive::queue::State::Running) ++count;
    // Atlas package icon + a down arrow, no extra image texture.
    const bool unresolved=queueRecovery_ && !queueRecovery_->entries().empty();
    const unsigned col=(queueProtected_ || unresolved)?ACCENT:TEXT;
    const int dy=queueStatus_.state==::psvitaalive::InstallStatus::State::Downloading
        ?(int)(focusPulse()*4):0;
    vita2d_draw_rectangle(x+19,y+7+dy,3,14,col);
    vita2d_draw_rectangle(x+14,y+17+dy,13,3,col);
    vita2d_draw_rectangle(x+16,y+20+dy,9,3,col);
    vita2d_draw_rectangle(x+18,y+23+dy,5,3,col);
    vita2d_draw_rectangle(x+10,y+32,22,3,col);
    const std::string n=unresolved && !count?"!":std::to_string(count);
    ::psvitaalive::ui::uiDrawText(&font_,x+36,y+28,col,.82f,n.c_str());
    if(queueProtected_ && queueStatus_.total) {
        const float f=std::min(1.f,(float)queueStatus_.current/(float)queueStatus_.total);
        vita2d_draw_rectangle(x+4,y+h-4,(QUEUE_CHIP_W-8)*f,2,ACCENT);
    }
    drawChromeFocus(FocusZone::Footer,2,x,y,QUEUE_CHIP_W,h);
}
void FullCatalogScreen::drawQueueScreen(bool updateView) {
    using namespace ::psvitaalive::queue;
    using I=::psvitaalive::InstallStatus::State;
    startSkinFrame(); vita2d_set_clear_color(BG); vita2d_clear_screen();
    if(!updateView && queueProtected_ && gProtectionActive) {
        vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,255));
        gProtectionMascotManager.render();
        const auto token=queueSession_->activeToken();
        const auto* active=queueSession_->find(queueSession_->ownerId());
        unsigned waiting=0,completed=0;
        for(const auto& job:queueSession_->jobs()) {
            waiting+=job.state==State::Waiting;
            completed+=job.state==State::Completed;
        }
        const auto line=[&](int y,unsigned color,float scale,const std::string& text) {
            if(text.empty())return;
            skin::hint(&font_,gProtectionX,gProtectionY+y,kQueueProtectionBlockW,color,scale,text.c_str(),true);
        };
        line(24,ACCENT,.92f,"PSVitaAlive");
        line(55,WHITE,1.04f,active?active->name: ::psvitaalive::L("QUEUE_TITLE"));
        const char* phase=queueWaitingSpace_?::psvitaalive::L("QUEUE_WAIT_SPACE"):
            queueWaitingNetwork_?::psvitaalive::L("QUEUE_WAIT_NETWORK"):
            queueGlobalPaused_ && !token.job?::psvitaalive::L("QUEUE_GLOBAL_PAUSED"):
            queueInvariantBlocked_?::psvitaalive::L("QUEUE_BUSY"):
            active?queueJobLabel(*active): ::psvitaalive::L("QUEUE_WAITING");
        std::string phaseLine=phase;
        if(active && active->nextStep<active->steps.size()) {
            const auto comp=active->steps[active->nextStep].component;
            const char* component=comp==Component::App?::psvitaalive::L(::psvitaalive::TextId::LabelAppVpk):
                comp==Component::GameFiles?::psvitaalive::L(::psvitaalive::TextId::MetaGameFiles):
                comp==Component::DataFiles?::psvitaalive::L(::psvitaalive::TextId::MetaDataFiles):
                comp==Component::Plugin?::psvitaalive::L(::psvitaalive::TextId::MetaPlugin):
                comp==Component::SystemPackage?"PKG / LiveArea":comp==Component::PspMedia?"PSP / PS1":"ZIP";
            phaseLine+="  |  "+std::string(component)+" "+std::to_string(active->nextStep+1)+"/"+std::to_string(active->steps.size());
        }
        line(86,ACCENT,.91f,phaseLine);
        const bool transfer=queueStatus_.state==I::Downloading || queueStatus_.state==I::Paused;
        const bool paused=queueStatus_.state==I::Paused;
        const bool unknown=!token.job || queueWaitingSpace_ || queueInvariantBlocked_ ||
            queueStatus_.stage=="Verifying" || queueStatus_.stage=="Preparing" ||
            queueStatus_.stage=="Retrying" || queueStatus_.stage=="BGDL" ||
            queueStatus_.stage=="Pausing" || queueStatus_.zipRecoveryAvailable || queueSession_->cancelRequested() ||
            queueStatus_.state==I::Idle;
        const auto model=makeQueueProgress(queueStatus_.current,queueStatus_.total,queueStatus_.bytesPerSecond,
            transfer,paused,unknown);
        std::string progress=model.known?std::to_string(model.percent)+"%":"--%";
        if(transfer && !unknown) {
            progress+="  |  "+formatBytesShort(queueStatus_.current)+" / "+(queueStatus_.total?formatBytesShort(queueStatus_.total):"--");
            if(!paused && queueStatus_.bytesPerSecond)progress+="  |  "+formatBytesShort(queueStatus_.bytesPerSecond)+"/s";
        }
        line(117,WHITE,.88f,progress);
        if(token.job) {
            const auto elapsed=queueTimingSeconds(token.job);
            const bool extracting=queueStatus_.state==I::Installing &&
                (queueStatus_.stage.find("Extract")!=std::string::npos || queueStatus_.stage.find("Unzip")!=std::string::npos);
            const auto eta=makeQueueProgress(queueStatus_.current,queueStatus_.total,queueStatus_.bytesPerSecond,
                transfer || extracting,paused,unknown).etaSeconds;
            line(145,DIM,.80f,std::string(::psvitaalive::L("LABEL_ELAPSED"))+": "+(elapsed?formatEta(elapsed):"00:00")+
                "  |  "+::psvitaalive::L(::psvitaalive::TextId::LabelEta)+": "+(eta?"~"+formatEta(eta):"--:--"));
        }
        line(174,ACCENT,.88f,std::string(::psvitaalive::L("QUEUE_WAITING"))+": "+std::to_string(waiting)+
            "  |  "+::psvitaalive::L("QUEUE_DONE")+": "+std::to_string(completed));
        drawBatteryIndicator(&font_,gProtectionX+kQueueProtectionBlockW/2,gProtectionY+188,.82f,true);
        line(236,DIM,.68f,::psvitaalive::L("PROTECTION_PRESS_ANY_BUTTON"));
        finishFrame(); return;
    }
    // Raw catalog text must never pass through the controller-token renderer.
    const auto label=[&](int x,int y,int w,unsigned color,float size,const std::string& s) {
        if(s.empty() || w<=0)return;
        while(size>.56f && ::psvitaalive::ui::uiTextWidth(&font_,size,s.c_str())>w)size-=.04f;
        const bool clipped=vita2d_get_clipping_enabled()!=0;
        int l=0,t=0,r=SCREEN_W,b=SCREEN_H;
        if(clipped)vita2d_get_clip_rectangle(&l,&t,&r,&b);
        const int left=std::max(l,x),right=std::min(r,x+w),top=std::max(t,y-42),bottom=std::min(b,y+7);
        if(left>=right || top>=bottom)return;
        vita2d_enable_clipping();vita2d_set_clip_rectangle(left,top,right,bottom);
        ::psvitaalive::ui::uiDrawText(&font_,x,y,color,size,s.c_str());
        if(clipped)vita2d_set_clip_rectangle(l,t,r,b);else vita2d_disable_clipping();
    };
    const auto btn=[&](int x,int y,int w,const char* key,bool focus=false,const skin::Sprite* glyph=nullptr,bool enabled=true) {
        skin::surface(!enabled?skin::ui_atlas::ui_button_disabled:focus?skin::ui_atlas::ui_button_primary:skin::ui_atlas::ui_button_secondary,x,y,w,44,focus&&enabled?ACCENT:SURFACE2);
        const char* text=::psvitaalive::L(key);
        const unsigned color=!enabled?DIM:focus?BG:WHITE;
        if(glyph)skin::action(&font_,x,y,w,44,color,.90f,*glyph,text,text);
        else skin::hint(&font_,x+5,y+28,w-10,color,.88f,text,true);
    };
    const auto rowCard=[&](int y,bool focus) {
        skin::surface(skin::ui_atlas::ui_card,20,y,920,kQueueRowHeight,focus?SURFACE2:SURFACE);
        if(focus)skin::focus(20,y,920,kQueueRowHeight,ACCENT);
    };
    const auto scrollBar=[&](int count,int visible,int first,int y,int height) {
        if(count<=visible || height<=0)return;
        const int thumb=std::max(20,height*visible/count);
        const int offset=(height-thumb)*std::max(0,std::min(count-visible,first))/(count-visible);
        skin::surface(skin::ui_atlas::ui_progress_track,946,y,4,height,SURFACE2);
        skin::surface(skin::ui_atlas::ui_progress_fill,946,y+offset,4,thumb,ACCENT);
    };
    using namespace skin::controls_atlas;
    const auto component=[](Component comp)->const char* {
        switch(comp){case Component::App:return ::psvitaalive::L(::psvitaalive::TextId::LabelAppVpk);case Component::GameFiles:return ::psvitaalive::L(::psvitaalive::TextId::MetaGameFiles);
        case Component::DataFiles:return ::psvitaalive::L(::psvitaalive::TextId::MetaDataFiles);case Component::Plugin:return ::psvitaalive::L(::psvitaalive::TextId::MetaPlugin);
        case Component::SavedZip:return ::psvitaalive::L("ZIP_SAVED_SECTION");
        case Component::SystemPackage:return "PKG / LiveArea";
        case Component::PspMedia:return "PSP / PS1";default:return "ZIP";}
    };
    const auto timingText=[&](uint64_t id,uint64_t eta) {
        const uint64_t elapsed=queueTimingSeconds(id);
        return std::string(::psvitaalive::L("LABEL_ELAPSED"))+": "+(elapsed?formatEta(elapsed):"00:00")+
            "  |  "+::psvitaalive::L(::psvitaalive::TextId::LabelEta)+": "+(eta?"~"+formatEta(eta):"--:--");
    };
    const auto drawQueueBattery=[&]() {
        vita2d_disable_clipping();
        drawBatteryIndicator(&font_,!updateView && queueProtected_ && !queueReport_ && !queueHistoryMode() && !queueRecoveryMode()?624:880,27,.82f,true);
    };
    skin::surface(skin::ui_atlas::ui_panel,12,10,936,56,SURFACE);
    // Updates are another presentation of the manager, not another queue.
    // Reuse its header, row geometry, card renderer, labels, scrollbar,
    // controller sprites, palette and frame lifecycle.
    if(updateView) {
        label(26,45,760,ACCENT,1.28f,std::string(::psvitaalive::L("UC_TITLE"))+" ("+
              (updateScanning()?std::string("..."):std::to_string(updateCount()))+")");
        const CatalogItem* selectedItem=nullptr;
        const ::psvitaalive::queue::Job* selectedJob=nullptr;
        if(updateFocus_>=0 && updateFocus_<static_cast<int>(updateRows_.size())) {
            const auto index=updateRows_[updateFocus_].index;
            if(index<allItems_.size()) {selectedItem=&allItems_[index];selectedJob=queuedJobFor(*selectedItem);}
        }
        if(updateRows_.empty())label(35,146,890,DIM,.92f,::psvitaalive::L(updateScanning()?"UC_SCANNING":"UC_EMPTY"));
        const int last=std::min(static_cast<int>(updateRows_.size()),updateScroll_+kQueueRows);
        for(int r=updateScroll_;r<last;++r) {
            const auto& row=updateRows_[r];if(row.index>=allItems_.size())continue;
            const auto& item=allItems_[row.index];const auto* job=queuedJobFor(item);
            const int y=kQueueRowTop+(r-updateScroll_)*kQueueRowPitch;
            rowCard(y,r==updateFocus_);
            drawImage(item.icon.empty()?item.cover:item.icon,"app",36,y+12,84,84);
            label(134,y+32,520,WHITE,1.22f,item.name);
            label(665,y+32,210,ACCENT,1.0f,updateKindLabel(row.kind));
            const bool marked=!job && updateSelected_.count(row.index)!=0;
            if(!job) {
                // Use the existing filter's true circular radio sprite.
                if(!skin::icon(marked?skin::ui_atlas::ui_radio_on:skin::ui_atlas::ui_radio_off,892,y+10,32,
                        marked?ACCENT:DIM,skin::Atlas::Ui))
                    label(893,y+32,30,marked?ACCENT:DIM,.9f,marked?"●":"○");
            } else skin::icon(skin::icons_atlas::icon_download,892,y+10,32,ACCENT);
            std::string versions=item.titleId;
            if(!versions.empty())versions+="  |  ";
            if(row.kind!=UK::Data)versions+=(row.localVersion.empty()?"?":row.localVersion)+" > "+item.version;
            else versions+=item.version;
            if(row.kind!=UK::Vpk)versions+="  |  dr "+(row.localDr?std::to_string(row.localDr):"?")+" > "+std::to_string(item.dataRevision);
            label(134,y+61,780,DIM,.98f,versions);
            std::string status=job ? queueJobLabel(*job) : ::psvitaalive::L("UC_AVAILABLE");
            if(job && queueSession_ && queueSession_->activeToken().job==job->id) {
                const bool transfer=queueStatus_.state==I::Downloading || queueStatus_.state==I::Paused;
                const bool extracting=queueStatus_.state==I::Installing &&
                    (queueStatus_.stage.find("Extract")!=std::string::npos || queueStatus_.stage.find("Unzip")!=std::string::npos);
                const auto model=makeQueueProgress(queueStatus_.current,queueStatus_.total,queueStatus_.bytesPerSecond,
                    transfer || extracting,queueStatus_.state==I::Paused,!queueStatus_.total || queueStatus_.zipRecoveryAvailable);
                label(134,y+91,360,ACCENT,.92f,status);
                label(810,y+91,110,WHITE,.94f,model.known?std::to_string(model.percent)+"%":"--%");
                skin::surface(skin::ui_atlas::ui_progress_track,510,y+78,276,14,BORDER);
                if(model.known && model.percent)skin::surface(skin::ui_atlas::ui_progress_fill,510,y+78,276*model.percent/100,14,ACCENT);
            } else label(134,y+91,780,job?ACCENT:TEXT,.92f,status);
        }
        scrollBar(static_cast<int>(updateRows_.size()),kQueueRows,updateScroll_,kQueueRowTop,kQueueRows*kQueueRowPitch);
        // Same physical-control atlas as download history, never Unicode
        // lookalikes. All actions have a matching touch target.
        const bool selectedMarked=selectedItem && !selectedJob && updateSelected_.count(updateRows_[updateFocus_].index);
        const bool canSelect=selectedItem!=nullptr;
        const bool canOpen=selectedItem && !selectedJob;
        const bool canBatch=updateBatchAllowed(false),canAll=updateBatchAllowed(true);
        const auto updateBtn=[&](int slot,const char* key,bool focused,const skin::Sprite& glyph,bool enabled=true) {
            btn(kUpdateFooter[slot].x,kUpdateFooterY,kUpdateFooter[slot].w,key,focused,&glyph,enabled);
        };
        updateBtn(0,"QUEUE_BACK",false,ctrl_circle_classic);
        updateBtn(1,selectedJob?"QUEUE_VIEW_DETAILS":selectedMarked?"UC_DESELECT":"UC_SELECT",canSelect,ctrl_cross_classic,canSelect);
        updateBtn(2,"UC_OPEN_APP",false,ctrl_dpad_right,canOpen);
        updateBtn(3,"UC_SELECTION",false,ctrl_square_classic,canBatch);
        updateBtn(4,"UC_ALL",false,ctrl_triangle_classic,canAll);
        if(!updateRows_.empty()) {
            skin::control(ctrl_dpad_all,25,440,25);
            label(58,459,240,DIM,.82f,::psvitaalive::L("UC_MOVE"));
        }
        if(updateScanning() || updateBatchNext_<updateBatch_.size())
            label(320,459,610,ACCENT,.82f,::psvitaalive::L(updateScanning()?"UC_SCANNING":"UC_PREPARING"));
        drawQueueBattery();drawToast();finishPanelFrame();return;
    }
    if(queueRecoveryMode()) {
        const auto& entries=queueRecovery_->entries();
        label(26,45,760,ACCENT,1.28f,::psvitaalive::L("QUEUE_RECOVERY_TITLE"));
        const auto* selected=queueSelectedId_>0 && queueSelectedId_<=entries.size()?
            &entries[static_cast<size_t>(queueSelectedId_-1)]:nullptr;
        for(int i=queueScroll_;i<static_cast<int>(entries.size()) && i<queueScroll_+kQueueRows;++i) {
            const auto& e=entries[static_cast<size_t>(i)]; const int y=kQueueRowTop+(i-queueScroll_)*kQueueRowPitch;
            const bool focus=static_cast<uint64_t>(i+1)==queueSelectedId_;
            rowCard(y,focus);
            label(36,y+35,610,WHITE,1.20f,e.name);
            label(36,y+74,600,DIM,.96f,e.titleId+"  |  "+e.version+"  |  "+std::to_string(e.steps.size()));
            label(650,y+55,270,ACCENT,1.02f,::psvitaalive::L(e.systemDeferred?"QUEUE_SYSTEM_DEFERRED":e.interrupted?"QUEUE_RECOVERY_INTERRUPTED":"QUEUE_WAITING"));
        }
        scrollBar(static_cast<int>(entries.size()),kQueueRows,queueScroll_,kQueueRowTop,kQueueRows*kQueueRowPitch);
        if(selected) label(24,447,910,ACCENT,.73f,::psvitaalive::L(selected->systemDeferred?(selected->restorable?"QUEUE_SYSTEM_RECHECK":"QUEUE_RECOVERY_MANUAL"):(selected->restorable?"QUEUE_RECOVERY_RECHECK":"QUEUE_RECOVERY_MANUAL")));
        btn(20,478,212,"QUEUE_BACK",false,&ctrl_circle_classic);
        if(selected && selected->restorable)btn(244,478,212,"QUEUE_RECOVERY_RESTORE",true,&ctrl_cross_classic);
        if(selected)btn(468,478,212,"QUEUE_RECOVERY_DISCARD",false,&ctrl_triangle_classic);
        btn(692,478,248,"QUEUE_HISTORY",false,&ctrl_r);
        if(queueConfirmCancel_) {
            vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,180));
            skin::surface(skin::ui_atlas::ui_dialog,60,150,840,220,PANEL);
            label(82,220,796,WHITE,1.12f,::psvitaalive::L(queueConfirmAction_==QueueAction::RestoreRecovery?(selected && selected->systemDeferred?"QUEUE_SYSTEM_CONFIRM":"QUEUE_RECOVERY_CONFIRM_RESTORE"):"QUEUE_RECOVERY_CONFIRM_DISCARD"));
            btn(150,300,310,"QUEUE_BACK",false,&ctrl_circle_classic); btn(500,300,310,"QUEUE_CONFIRM",true,&ctrl_cross_classic);
        }
        drawQueueBattery(); drawToast();finishPanelFrame();return;
    }
    if(queueHistoryMode()) {
        const auto& entries=queueHistory_->entries();
        const auto stateKey=[](State state)->const char* {
            switch(state) {
            case State::Completed:return "QUEUE_DONE"; case State::HandedOff:return "QUEUE_HANDOFF";
            case State::Partial:return "QUEUE_PARTIAL"; case State::Failed:return "QUEUE_FAILED";
            case State::Cancelled:return "QUEUE_CANCELLED"; case State::Skipped:return "QUEUE_SKIPPED";
            default:return "QUEUE_WAITING";
            }
        };
        const auto metadata=[](const HistoryEntry& e) {
            std::string line=e.titleId;
            if(!e.version.empty()) { if(!line.empty())line+="  |  "; line+=e.version; }
            const std::time_t t=static_cast<std::time_t>(e.epoch);
            if(t>0 && static_cast<uint64_t>(t)==e.epoch) {
                if(const auto* tm=std::localtime(&t)) {
                    char date[32]{};
                    if(std::strftime(date,sizeof(date),"%Y-%m-%d %H:%M",tm)) {
                        if(!line.empty())line+="  |  ";
                        line+=date;
                    }
                }
            }
            if(e.durationSeconds!=UINT64_MAX) {
                if(!line.empty())line+="  |  ";
                line+=std::string(::psvitaalive::L("LABEL_ELAPSED"))+": "+
                    (e.durationSeconds?formatEta(e.durationSeconds):"00:00");
            }
            return line;
        };
        label(26,45,760,ACCENT,1.28f,::psvitaalive::L("QUEUE_HISTORY"));
        const HistoryEntry* selected=queueSelectedId_>0 && queueSelectedId_<=entries.size()?
            &entries[static_cast<size_t>(queueSelectedId_-1)]:nullptr;
        if(queueDetail_ && selected) {
            skin::surface(skin::ui_atlas::ui_card,20,79,920,198,SURFACE);
            drawHistoryIcon(static_cast<size_t>(queueSelectedId_-1),36,91,92);
            label(144,119,780,WHITE,1.30f,selected->name);
            label(144,153,780,ACCENT,1.08f,::psvitaalive::L(stateKey(selected->state)));
            label(144,185,780,DIM,1.00f,metadata(*selected));
            label(36,242,888,TEXT,1.00f,selected->installAll?"Install All":component(selected->steps.front().component));
            queueStepScroll_=std::max(0,std::min(std::max(0,static_cast<int>(selected->steps.size())-kQueueStepRows),queueStepScroll_));
            for(int i=queueStepScroll_;i<static_cast<int>(selected->steps.size()) && i<queueStepScroll_+kQueueStepRows;++i) {
                const auto& step=selected->steps[static_cast<size_t>(i)];
                const int y=kQueueStepTop+(i-queueStepScroll_)*kQueueStepPitch;
                skin::surface(skin::ui_atlas::ui_card,20,y,920,kQueueStepHeight,SURFACE2);
                label(36,y+45,560,WHITE,1.02f,std::to_string(i+1)+"/"+std::to_string(selected->steps.size())+"  "+component(step.component));
                label(635,y+45,275,ACCENT,.99f,::psvitaalive::L(stateKey(step.state)));
            }
        } else {
            if(entries.empty()) label(35,146,890,DIM,.92f,::psvitaalive::L("QUEUE_HISTORY_EMPTY"));
            for(int i=queueScroll_;i<static_cast<int>(entries.size()) && i<queueScroll_+kQueueRows;++i) {
                const auto& e=entries[static_cast<size_t>(i)];
                const int y=kQueueRowTop+(i-queueScroll_)*kQueueRowPitch;
                const bool focus=static_cast<uint64_t>(i+1)==queueSelectedId_;
                rowCard(y,focus);
                drawHistoryIcon(static_cast<size_t>(i),36,y+12,84);
                label(134,y+32,520,WHITE,1.22f,e.name);
                label(134,y+72,780,DIM,.96f,metadata(e));
                const unsigned stateColor=e.state==State::Failed?RGBA8(0xE0,0x32,0x32,255):e.state==State::Cancelled?DIM:ACCENT;
                label(665,y+32,255,stateColor,1.00f,::psvitaalive::L(stateKey(e.state)));
            }
        }
        scrollBar(queueDetail_&&selected?static_cast<int>(selected->steps.size()):static_cast<int>(entries.size()),queueDetail_?kQueueStepRows:kQueueRows,queueDetail_?queueStepScroll_:queueScroll_,queueDetail_?kQueueStepTop:kQueueRowTop,queueDetail_?kQueueStepRows*kQueueStepPitch:kQueueRows*kQueueRowPitch);
        btn(20,478,212,"QUEUE_BACK",false,&ctrl_circle_classic);
        if(!queueDetail_ && selected)btn(244,478,212,"QUEUE_VIEW_DETAILS",true,&ctrl_cross_classic);
        if(queueRecovery_ && !queueRecovery_->entries().empty())btn(692,478,248,"QUEUE_RECOVERY_TITLE",false,&ctrl_r);
        drawQueueBattery(); drawToast(); finishPanelFrame(); return;
    }
    const auto& jobs=queueSession_->jobs();
    label(26,45,queueReport_?266:queueProtected_?(queueWaitingSpace_?370:545):760,ACCENT,1.28f,::psvitaalive::L(queueReport_?"QUEUE_REPORT":"QUEUE_TITLE"));
    if(queueProtected_ && !queueReport_) {
        const char* globalKey=queueGlobalPaused_?"QUEUE_RESUME_ALL":"QUEUE_PAUSE_ALL";
        if(queueWaitingSpace_) {
            btn(692,16,248,"STORAGE_TITLE",false,&ctrl_l);
            btn(404,16,208,globalKey,queueGlobalPauseAvailable(),&ctrl_start);
        } else btn(692,16,248,globalKey,queueGlobalPauseAvailable(),&ctrl_l);
    }
    if(queueReport_) {
        const auto counts=countQueueReport(jobs);
        // Five read-only counters inside the existing 56px header. The
        // battery keeps its original position; list/detail hitboxes do not move.
        struct ResultMetric { unsigned value; const char* name; unsigned color; };
        const ResultMetric metrics[]={
            {counts.completed,::psvitaalive::L("QUEUE_DONE"),ACCENT},
            {counts.partial,::psvitaalive::L("QUEUE_PARTIAL"),static_cast<unsigned>(RGBA8(0xF5,0x96,0x59,255))},
            {counts.failed,::psvitaalive::L("QUEUE_FAILED"),static_cast<unsigned>(RGBA8(0xE0,0x55,0x48,255))},
            {counts.cancelled,::psvitaalive::L("QUEUE_CANCELLED"),SILVER},
            {counts.handedOff,"LiveArea",static_cast<unsigned>(RGBA8(0x78,0xB6,0xFF,255))}
        };
        constexpr int metricX=300, metricW=100, metricGap=6, metricY=15, metricH=46;
        const auto centered=[&](int x,int y,int width,unsigned color,float scale,const std::string& value) {
            while(scale>.56f && ::psvitaalive::ui::uiTextWidth(&font_,scale,value.c_str())>width)
                scale-=.04f;
            const int textW=::psvitaalive::ui::uiTextWidth(&font_,scale,value.c_str());
            const int offset=std::max(0,(width-textW)/2);
            label(x+offset,y,width-offset,color,scale,value);
        };
        for(size_t i=0;i<sizeof(metrics)/sizeof(metrics[0]);++i) {
            const int x=metricX+static_cast<int>(i)*(metricW+metricGap);
            const auto& metric=metrics[i];
            const unsigned tint=metric.value?metric.color:DIM;
            skin::surface(skin::ui_atlas::ui_badge,x,metricY,metricW,metricH,SURFACE2);
            // Small color rail + large number; labels remain legible even
            // when the current count is zero or the theme uses other colors.
            vita2d_draw_rectangle(x+5,metricY+8,3,metricH-16,tint);
            centered(x+11,metricY+22,metricW-16,tint,1.24f,std::to_string(metric.value));
            centered(x+11,metricY+39,metricW-16,TEXT,.78f,metric.name);
        }
    }
    const auto* selected=queueSession_->find(queueSelectedId_);
    const bool active=selected && queueSession_->activeToken().job==selected->id;
    if(queueDetail_ && selected) {
        skin::surface(skin::ui_atlas::ui_card,20,79,920,198,SURFACE);
        if(active)skin::focus(20,79,920,198,withAlpha(ACCENT,125));
        drawImage(selected->iconUrl,"app",36,91,92,92);
        label(144,118,620,WHITE,1.30f,selected->name);
        const auto successful=std::count_if(selected->steps.begin(),selected->steps.end(),[](const auto& step){return step.state==State::Completed;});
        const auto count=active?std::min(selected->nextStep+1,selected->steps.size()):static_cast<size_t>(successful);
        label(780,118,144,DIM,1.02f,std::to_string(count)+" / "+std::to_string(selected->steps.size()));
        const char* phase=queueJobLabel(*selected);
        if(active && !queueStatus_.zipRecoveryAvailable && !queueSession_->cancelRequested()) {
            if(queueStatus_.stage=="Verifying")phase=::psvitaalive::L("DOWNLOAD_VERIFYING_TITLE");
            else if(queueStatus_.stage=="Retrying")phase=::psvitaalive::L(::psvitaalive::TextId::StageRetrying);
            else if(queueStatus_.stage=="BGDL")phase=::psvitaalive::L(::psvitaalive::TextId::StagePreparingDownload);
            else if(queueStatus_.stage.find("Extract")!=std::string::npos || queueStatus_.stage.find("Unzip")!=std::string::npos)
                phase=::psvitaalive::L(::psvitaalive::TextId::StageExtracting);
        }
        const unsigned phaseColor=selected->state==State::Failed?RGBA8(0xE0,0x32,0x32,255):
            selected->state==State::Partial?RGBA8(0xF5,0x96,0x59,255):ACCENT;
        label(144,151,780,phaseColor,1.10f,std::string(phase)+(selected->updateKind!=::psvitaalive::queue::UpdateKind::None?std::string("  |  ")+updateKindLabel(selected->updateKind):std::string()));
        if(active) {
            label(144,180,780,TEXT,.99f,queueStatus_.fileName);
            const bool transfer=queueStatus_.state==I::Downloading || queueStatus_.state==I::Paused;
            const bool paused=queueStatus_.state==I::Paused;
            const bool unknownPhase=queueStatus_.stage=="Verifying" || queueStatus_.stage=="BGDL" ||
                queueStatus_.stage=="Preparing" || queueStatus_.stage=="Retrying" ||
                queueStatus_.stage=="Pausing" || queueStatus_.zipRecoveryAvailable;
            const bool extracting=queueStatus_.state==I::Installing &&
                (queueStatus_.stage.find("Extract")!=std::string::npos || queueStatus_.stage.find("Unzip")!=std::string::npos);
            const auto model=makeQueueProgress(queueStatus_.current,queueStatus_.total,
                queueStatus_.bytesPerSecond,transfer || extracting,paused,unknownPhase);
            skin::surface(skin::ui_atlas::ui_progress_track,36,192,888,20,BORDER);
            if(model.indeterminate && !queueStatus_.zipRecoveryAvailable) {
                const int pulse=200, travel=888-pulse;
                const uint64_t t=(sceKernelGetProcessTimeWide()/1000ULL)%1400ULL;
                const int off=static_cast<int>(travel*(t<700?t:1400-t)/700ULL);
                skin::surface(skin::ui_atlas::ui_progress_fill,36+off,192,pulse,20,ACCENT);
            } else if(model.known && model.percent) {
                skin::surface(skin::ui_atlas::ui_progress_fill,36,192,888*model.percent/100,20,ACCENT);
            }
            std::string s=model.known?std::to_string(model.percent)+"%":"--%";
            if(transfer && queueStatus_.stage!="BGDL") {
                s+="  |  "+formatBytesShort(queueStatus_.current)+" / "+(queueStatus_.total?formatBytesShort(queueStatus_.total):"--");
                if(!paused && queueStatus_.bytesPerSecond)s+="  |  "+formatBytesShort(queueStatus_.bytesPerSecond)+"/s";
            }
            label(36,239,888,WHITE,1.04f,s);
            label(36,265,480,DIM,.92f,timingText(selected->id,model.etaSeconds));
            label(530,265,394,DIM,.82f,queueStatus_.message);
        } else if(selected->state==State::Waiting && selected->suspended) {
            const auto model=makeQueueProgress(selected->savedBytes,selected->savedTotal,0,true,true,false);
            label(144,180,780,TEXT,.99f,selected->steps[selected->nextStep].fileName);
            skin::surface(skin::ui_atlas::ui_progress_track,36,192,888,20,BORDER);
            if(model.known && model.percent)
                skin::surface(skin::ui_atlas::ui_progress_fill,36,192,888*model.percent/100,20,ACCENT);
            label(36,239,888,WHITE,1.04f,(model.known?std::to_string(model.percent)+"%":"--%")+
                "  |  "+formatBytesShort(selected->savedBytes)+" / "+(selected->savedTotal?formatBytesShort(selected->savedTotal):"--"));
            label(36,265,888,DIM,.92f,timingText(selected->id,0));
        } else {
            label(144,181,780,DIM,1.00f,selected->installAll?"Install All":component(selected->steps.front().component));
            if(!selected->version.empty())label(36,239,888,TEXT,1.00f,selected->version);
            if(selected->activeTimeUs)label(36,265,888,DIM,.92f,timingText(selected->id,0));
        }
        const int maxScroll=std::max(0,(int)selected->steps.size()-kQueueStepRows);
        queueStepScroll_=std::max(0,std::min(maxScroll,queueStepScroll_));
        for(int i=queueStepScroll_;i<(int)selected->steps.size() && i<queueStepScroll_+kQueueStepRows;++i){
            const auto& step=selected->steps[i]; const int y=kQueueStepTop+(i-queueStepScroll_)*kQueueStepPitch;
            skin::surface(skin::ui_atlas::ui_card,20,y,920,kQueueStepHeight,SURFACE2);
            const bool stepFocused=i==queueStepFocus_;
            if(stepFocused)skin::focus(20,y,920,kQueueStepHeight,ACCENT);
            std::string s=std::to_string(i+1)+"/"+std::to_string(selected->steps.size())+"  "+component(step.component);
            label(36,y+29,550,WHITE,1.02f,s);
            const char* key=step.state==State::Completed?"QUEUE_DONE":step.state==State::Failed?"QUEUE_FAILED":
                step.state==State::Cancelled?"QUEUE_CANCELLED":step.state==State::Skipped?(selected->handoffDeferred?"QUEUE_SYSTEM_DEFERRED":"QUEUE_SKIPPED"):
                step.state==State::HandedOff?"QUEUE_HANDOFF":step.state==State::Running?"QUEUE_PREPARING":"QUEUE_WAITING";
            const unsigned resultColor=step.state==State::Failed?RGBA8(0xE0,0x32,0x32,255):step.state==State::Completed?RGBA8(0x3B,0xD9,0x60,255):step.state==State::Skipped||step.state==State::Cancelled?DIM:ACCENT;
            label(635,y+29,275,resultColor,.98f,(step.state==State::Running || (selected->state==State::Waiting &&
                selected->nextStep==static_cast<size_t>(i) && selected->hold!=::psvitaalive::queue::Hold::None))
                ?queueJobLabel(*selected) : ::psvitaalive::L(key));
            const bool sent=queueStepReported(selected->id,static_cast<size_t>(i));
            const bool sending=queueReportSendingJob_==selected->id && queueReportSendingStep_==static_cast<size_t>(i);
            const bool reportable=canReportQueueStep(*selected,static_cast<size_t>(i));
            const bool showReport=sent || sending || reportable;
            drawMarqueeText(&font_,36,y+58,showReport?610:875,DIM,.92f,
                step.result.empty()?step.fileName:step.result,stepFocused,36,y+32,showReport?646:911,y+73);
            if(showReport) {
                constexpr int bx=660,bw=264,bh=34;
                const int by=y+36;
                const char* lab=::psvitaalive::L(sent?"ALL_REPORT_SENT":sending?"ALL_REPORT_SENDING":"ALL_REPORT_ACTION_REPORT");
                skin::surface(skin::ui_atlas::ui_button_secondary,bx,by,bw,bh,
                    sent?SURFACE2:sending?BORDER:RGBA8(0xAD,0x36,0x41,255));
                if(stepFocused && reportable && !sending)
                    skin::action(&font_,bx,by,bw,bh,WHITE,.82f,ctrl_select,lab,lab);
                else label(bx+9,by+24,bw-18,sent?ACCENT:WHITE,.84f,lab);
            }
        }
    } else {
        if(jobs.empty()) label(35,146,890,DIM,.92f,::psvitaalive::L("QUEUE_EMPTY"));
        syncQueueDisplay();
        const bool moving=queueReorderActive();
        const int start=moving?0:queueScroll_;
        const int end=moving?static_cast<int>(queueDisplayIds_.size()):std::min(static_cast<int>(queueDisplayIds_.size()),queueScroll_+kQueueRows);
        vita2d_enable_clipping();
        vita2d_set_clip_rectangle(12,kQueueRowTop,944,kQueueRowTop+kQueueRows*kQueueRowPitch);
        for(int i=start;i<end;++i) {
            const int y=queueDisplayRowY(i);
            if(y+kQueueRowHeight<=kQueueRowTop || y>=kQueueRowTop+kQueueRows*kQueueRowPitch)continue;
            const auto* entry=queueSession_->find(queueDisplayIds_[i]);
            if(!entry)continue;
            const auto& j=*entry;
            const bool focus=j.id==queueSelectedId_;
            rowCard(y,focus);
            drawImage(j.iconUrl,"app",36,y+12,84,84);
            label(134,y+32,520,WHITE,1.22f,j.name);
            const bool running=queueSession_->activeToken().job==j.id;
            const std::string type=std::string(j.updateKind!=::psvitaalive::queue::UpdateKind::None?updateKindLabel(j.updateKind):j.installAll?"Install All":component(j.steps.front().component))+(j.provisionalSpace?"  (?)":"");
            const auto successful=std::count_if(j.steps.begin(),j.steps.end(),[](const auto& step){return step.state==State::Completed;});
            const auto stepNumber=running?std::min(j.nextStep+1,j.steps.size()):static_cast<size_t>(successful);
            const bool saved=j.state==State::Waiting && j.suspended;
            if(!running && !saved && j.state!=State::Completed)
                label(134,y+61,610,DIM,.98f,type+"  |  "+std::to_string(stepNumber)+"/"+std::to_string(j.steps.size()));
            const unsigned stateColor=j.state==State::Failed?RGBA8(0xE0,0x32,0x32,255):
                j.state==State::Partial?RGBA8(0xF5,0x96,0x59,255):
                j.state==State::Cancelled || j.state==State::Skipped?DIM:ACCENT;
            label(665,y+32,255,stateColor,1.00f,queueJobLabel(j));
            if(running || saved || j.state==State::Completed) {
                const bool transfer=queueStatus_.state==I::Downloading || queueStatus_.state==I::Paused;
                const bool unknown=queueStatus_.stage=="Verifying" || queueStatus_.stage=="BGDL" ||
                    queueStatus_.stage=="Preparing" || queueStatus_.stage=="Retrying" ||
                    queueStatus_.stage=="Pausing" || queueStatus_.zipRecoveryAvailable ||
                    queueStatus_.state==I::Idle;
                const bool extracting=queueStatus_.state==I::Installing &&
                    (queueStatus_.stage.find("Extract")!=std::string::npos || queueStatus_.stage.find("Unzip")!=std::string::npos);
                const auto model=j.state==State::Completed?makeQueueProgress(1,1,0,false,false,false):
                    saved?makeQueueProgress(j.savedBytes,j.savedTotal,0,true,true,false):makeQueueProgress(queueStatus_.current,queueStatus_.total,queueStatus_.bytesPerSecond,
                        transfer || extracting,queueStatus_.state==I::Paused,unknown);
                if(running || saved || j.activeTimeUs)
                    label(134,y+61,660,DIM,.92f,timingText(j.id,model.etaSeconds)+"  |  "+type);
                else label(134,y+61,610,DIM,.98f,type+"  |  "+std::to_string(stepNumber)+"/"+std::to_string(j.steps.size()));
                label(810,y+61,110,WHITE,1.00f,model.known?std::to_string(model.percent)+"%":"--%");
                skin::surface(skin::ui_atlas::ui_progress_track,134,y+76,786,16,BORDER);
                if(model.known && model.percent)
                    skin::surface(skin::ui_atlas::ui_progress_fill,134,y+76,786*model.percent/100,16,ACCENT);
                else if(model.indeterminate && !queueStatus_.zipRecoveryAvailable) {
                    const uint64_t t=(sceKernelGetProcessTimeWide()/1000ULL)%1400ULL;
                    const int off=static_cast<int>(606*(t<700?t:1400-t)/700ULL);
                    skin::surface(skin::ui_atlas::ui_progress_fill,134+off,y+76,180,16,ACCENT);
                }
            }
        }
        vita2d_disable_clipping();
    }
    scrollBar(queueDetail_&&selected?static_cast<int>(selected->steps.size()):static_cast<int>(jobs.size()),queueDetail_?kQueueStepRows:kQueueRows,queueDetail_?queueStepScroll_:queueScroll_,queueDetail_?kQueueStepTop:kQueueRowTop,queueDetail_?kQueueStepRows*kQueueStepPitch:kQueueRows*kQueueRowPitch);
    if(queueReport_ && selected && selected->handoffDeferred)label(24,447,910,ACCENT,.73f,::psvitaalive::L("QUEUE_SYSTEM_RECHECK"));
    if(queueWaitingSpace_)label(24,447,910,ACCENT,.73f,::psvitaalive::L("QUEUE_NO_SPACE"));
    else if(queueWaitingNetwork_)label(24,447,910,ACCENT,.85f,::psvitaalive::L("QUEUE_NETWORK_NOTE"));
    else if(queueGlobalPaused_)label(24,447,910,ACCENT,.85f,
        ::psvitaalive::L(queueSession_->activeToken().job?"QUEUE_PAUSE_AFTER_STEP":"QUEUE_GLOBAL_PAUSED"));
    if(!queueWaitingSpace_ && !queueWaitingNetwork_ && !queueGlobalPaused_ && !queueInvariantBlocked_ &&
       !queueSession_->activeToken().job && selected && selected->state==State::Waiting &&
       (selected->hold==Hold::Manual || selected->hold==Hold::Exhausted))
        label(24,447,910,ACCENT,.85f,::psvitaalive::L("QUEUE_HOLD_RETRY"));
    if(queueInvariantBlocked_)label(24,447,910,ACCENT,.73f,::psvitaalive::L("QUEUE_BUSY"));
    const bool recovery=active && queueStatus_.zipRecoveryAvailable;
    btn(20,478,212,queueReport_ && !queueDetail_?"QUEUE_CLOSE_REPORT":"QUEUE_BACK",false,&ctrl_circle_classic);
    if(!queueDetail_ && selected) btn(244,478,212,"QUEUE_VIEW_DETAILS",true,&ctrl_cross_classic);
    else if(recovery)btn(244,478,212,"QUEUE_KEEP",true,&ctrl_square_classic);
    else if(queuePauseAvailable())btn(244,478,212,queueResumeSelected()?"QUEUE_RESUME":"QUEUE_PAUSE",true,&ctrl_square_classic);
    if(queueCancelAvailable())btn(468,478,212,recovery?"QUEUE_DELETE":"QUEUE_CANCEL",false,&ctrl_triangle_classic);
    if(!queueDetail_ && !queueReorderActive() && queuePauseAvailable())
        btn(692,478,248,queueResumeSelected()?"QUEUE_RESUME":"QUEUE_PAUSE",true,&ctrl_square_classic);
    else if(queueWaitingSpace_)btn(692,478,248,"QUEUE_RETRY",true,&ctrl_r);
    if(queueConfirmCancel_) {
        vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,RGBA8(0,0,0,180));
        skin::surface(skin::ui_atlas::ui_dialog,60,150,840,220,PANEL);
        label(82,220,796,WHITE,1.12f,::psvitaalive::L(queueConfirmAction_==QueueAction::DeleteZip?"QUEUE_CONFIRM_DELETE":"QUEUE_CONFIRM_CANCEL"));
        btn(150,300,310,"QUEUE_BACK",false,&ctrl_circle_classic); btn(500,300,310,"QUEUE_CONFIRM",true,&ctrl_cross_classic);
    }
    drawQueueBattery();
    drawToast(); finishPanelFrame();
}
void FullCatalogScreen::handleQueueInput(uint32_t pressed, uint32_t heldButtons) {
    if(!queueSession_)return;
    syncQueueDisplay();
    // Combine the physical D-pad with the same left-stick dead zone used
    // by the catalog. Buttons remain edge-triggered and never auto-repeat.
    const uint32_t held=heldButtons & (SCE_CTRL_UP|SCE_CTRL_DOWN);
    const uint64_t now=sceKernelGetProcessTimeWide();
    const bool reorderBlocked=!queueDetail_ && queueReorderActive();
    const int move=queueVerticalNavigation_.sample(
        (held&SCE_CTRL_UP)!=0,(held&SCE_CTRL_DOWN)!=0,now,
        queueAwaitRelease_ || queueConfirmCancel_ || reorderBlocked);
    verticalNavHeld_=held!=0;
    if(verticalNavHeld_)imageWorkResumeAfterUs_=now+IMAGE_NAV_RELEASE_GRACE_US;
    if(queueAwaitRelease_) {
        if(!held && !(heldButtons&(SCE_CTRL_CROSS|SCE_CTRL_CIRCLE|SCE_CTRL_TRIANGLE|SCE_CTRL_SQUARE|SCE_CTRL_START|SCE_CTRL_LTRIGGER|SCE_CTRL_RTRIGGER)))
            queueAwaitRelease_=false;
        return;
    }
    const bool active=queueSession_->activeToken().job==queueSelectedId_ && queueSelectedId_;
    const bool recovery=active && queueStatus_.zipRecoveryAvailable;
    if(queueConfirmCancel_) {
        if(pressed&SCE_CTRL_CIRCLE)queueConfirmCancel_=false;
        else if(pressed&SCE_CTRL_CROSS){queueConfirmCancel_=false;if(queueConfirmId_==queueSelectedId_)queueCommand(queueConfirmAction_);}
        return;
    }
    if(pressed&SCE_CTRL_CIRCLE){if(queueDetail_)queueDetail_=false;else closeQueue();return;}
    if(reorderBlocked)return;
    // Never move selection and activate a destructive control in one frame.
    if(move) {
        if(queueDetail_ && !queueHistoryMode())moveQueueStepFocus(move);
        else if(queueDetail_)queueStepScroll_=std::max(0,queueStepScroll_+move);
        else queueMove(move);
        return;
    }
    if(queueHistoryMode() && (pressed&SCE_CTRL_RTRIGGER)) {toggleQueueRecovery();return;}
    if(queueRecoveryMode()) {
        const auto& entries=queueRecovery_->entries();
        if(queueSelectedId_ && queueSelectedId_<=entries.size()) {
            if((pressed&SCE_CTRL_CROSS) && entries[static_cast<size_t>(queueSelectedId_-1)].restorable) {
                queueConfirmAction_=QueueAction::RestoreRecovery;queueConfirmId_=queueSelectedId_;queueConfirmCancel_=true;
            } else if(pressed&SCE_CTRL_TRIANGLE) {
                queueConfirmAction_=QueueAction::DiscardRecovery;queueConfirmId_=queueSelectedId_;queueConfirmCancel_=true;
            }
        }
        return;
    }
    if(pressed&SCE_CTRL_CROSS && !queueDetail_ && queueSelectedId_){openQueueJobDetail();return;}
    if(queueHistoryMode())return;
    if(queueDetail_ && (pressed&SCE_CTRL_SELECT)) {
        const auto* job=queueSession_->find(queueSelectedId_);
        if(job)sendQueueStepReport(job->id,static_cast<size_t>(queueStepFocus_));
        return;
    }
    if(pressed&SCE_CTRL_LTRIGGER && queueWaitingSpace_){openQueueStorage();return;}
    if(((pressed&SCE_CTRL_LTRIGGER) && !queueWaitingSpace_) ||
       ((pressed&SCE_CTRL_START) && queueWaitingSpace_)) {
        if(queueGlobalPauseAvailable())queueCommand(QueueAction::ToggleGlobalPause);
        return;
    }
    if(pressed&SCE_CTRL_TRIANGLE && queueCancelAvailable()) {
        queueConfirmAction_=recovery?QueueAction::DeleteZip:QueueAction::Cancel;
        queueConfirmId_=queueSelectedId_; queueConfirmCancel_=true;
        return;
    }
    if(pressed&SCE_CTRL_SQUARE && (recovery || queuePauseAvailable())) {
        queueCommand(recovery?QueueAction::KeepZip:queueResumeSelected()?QueueAction::Resume:QueueAction::Pause);
        return;
    }
    if(pressed&SCE_CTRL_RTRIGGER && queueWaitingSpace_)queueCommand(QueueAction::RetrySpace);
}
void FullCatalogScreen::handleQueueTouch(const SceTouchData& td) {
    syncQueueDisplay();
    if(queueTouchAwaitRelease_) {if(!td.reportNum)queueTouchAwaitRelease_=false;return;}
    if(!queueDetail_ && queueReorderActive()) {queueTouchDown_=false;queueTouchAwaitRelease_=td.reportNum>0;return;}
    if(td.reportNum>0) {
        const int y=td.report[0].y*SCREEN_H/1088;
        if(!queueTouchDown_) {queueTouchDown_=true;queueTouchMoved_=false;queueTouchX_=td.report[0].x*SCREEN_W/1920;queueTouchY_=queueTouchLastY_=y;queuePauseTouchJob_=queueSelectedId_;}
        else if(!queueConfirmCancel_ && queueTouchY_>=kQueueRowTop && queueTouchY_<(queueDetail_?kQueueStepTop+kQueueStepRows*kQueueStepPitch:kQueueRowTop+kQueueRows*kQueueRowPitch) && std::abs(y-queueTouchLastY_)>=45) {
            const int delta=y<queueTouchLastY_?1:-1;
            if(queueDetail_ && !queueHistoryMode())moveQueueStepFocus(delta);
            else if(queueDetail_)queueStepScroll_=std::max(0,queueStepScroll_+delta);else queueMove(delta);
            queueTouchMoved_=true;queueTouchLastY_=y;
        }
        return;
    }
    if(!queueTouchDown_)return;
    queueTouchDown_=false;
    if(queueTouchMoved_)return;
    if(!queueSession_)return;
    const int x=queueTouchX_,y=queueTouchY_;
    const bool active=queueSelectedId_ && queueSession_->activeToken().job==queueSelectedId_;
    const bool recovery=active && queueStatus_.zipRecoveryAvailable;
    if(queueConfirmCancel_) {
        if(y>=300 && y<344 && ((x>=150 && x<460)||(x>=500 && x<810))) {
            queueConfirmCancel_=false;
            if(x>=500 && queueConfirmId_==queueSelectedId_)queueCommand(queueConfirmAction_);
        }
        return;
    }
    if(queueProtected_ && !queueReport_ && y>=16 && y<60) {
        if(queueWaitingSpace_ && x>=692 && x<940) {openQueueStorage();return;}
        if((queueWaitingSpace_ && x>=404 && x<612) || (!queueWaitingSpace_ && x>=692 && x<940)) {
            if(queueGlobalPauseAvailable())queueCommand(QueueAction::ToggleGlobalPause);
            return;
        }
    }
    if(y>=478 && y<522) {
        if(queueHistoryMode() && x>=692 && x<940 && queueRecovery_ && !queueRecovery_->entries().empty()) {toggleQueueRecovery();return;}
        if(queueRecoveryMode()) {
            if(x>=20 && x<232){closeQueue();return;}
            const auto& entries=queueRecovery_->entries();
            if(queueSelectedId_ && queueSelectedId_<=entries.size()) {
                if(x>=244 && x<456 && entries[static_cast<size_t>(queueSelectedId_-1)].restorable) {
                    queueConfirmAction_=QueueAction::RestoreRecovery;queueConfirmId_=queueSelectedId_;queueConfirmCancel_=true;
                } else if(x>=468 && x<680) {
                    queueConfirmAction_=QueueAction::DiscardRecovery;queueConfirmId_=queueSelectedId_;queueConfirmCancel_=true;
                }
            }
            return;
        }
        if(x>=20 && x<232){if(queueDetail_)queueDetail_=false;else closeQueue();}
        else if(x>=244 && x<456){if(!queueDetail_ && queueSelectedId_){openQueueJobDetail();}
            else if(queuePauseTouchJob_==queueSelectedId_ && (recovery || queuePauseAvailable()))queueCommand(recovery?QueueAction::KeepZip:queueResumeSelected()?QueueAction::Resume:QueueAction::Pause);}
        else if(x>=468 && x<680 && queueCancelAvailable()) {
            queueConfirmAction_=recovery?QueueAction::DeleteZip:QueueAction::Cancel;
            queueConfirmId_=queueSelectedId_;queueConfirmCancel_=true;
        }
        else if(x>=692 && x<940 && !queueDetail_ && queuePauseTouchJob_==queueSelectedId_ && queuePauseAvailable())
            queueCommand(queueResumeSelected()?QueueAction::Resume:QueueAction::Pause);
        else if(x>=692 && x<940 && queueWaitingSpace_)queueCommand(QueueAction::RetrySpace);
        return;
    }
    if(queueDetail_ && !queueHistoryMode() && x>=20 && x<940 && y>=kQueueStepTop && y<kQueueStepTop+kQueueStepRows*kQueueStepPitch) {
        const int row=(y-kQueueStepTop)/kQueueStepPitch;
        const int within=(y-kQueueStepTop)%kQueueStepPitch;
        const auto* job=queueSession_->find(queueSelectedId_);
        const int index=queueStepScroll_+row;
        if(job && within<kQueueStepHeight && index>=0 && static_cast<size_t>(index)<job->steps.size()) {
            queueStepFocus_=index;
            if(x>=660 && x<924 && within>=36 && within<70)sendQueueStepReport(job->id,static_cast<size_t>(index));
        }
        return;
    }
    if(!queueDetail_ && x>=20 && x<940 && y>=kQueueRowTop && y<kQueueRowTop+kQueueRows*kQueueRowPitch) {
        if((y-kQueueRowTop)%kQueueRowPitch>=kQueueRowHeight)return;
        const int i=queueScroll_+(y-kQueueRowTop)/kQueueRowPitch;
        const auto count=queueRecoveryMode()?queueRecovery_->entries().size():queueHistoryMode()?queueHistory_->entries().size():queueDisplayIds_.size();
        if(i>=0 && static_cast<size_t>(i)<count) {
            const auto id=queueHistoryMode()?static_cast<uint64_t>(i+1):queueDisplayIds_[i];
            if(id==queueSelectedId_ && !queueRecoveryMode()) {openQueueJobDetail();}
            else queueSelectedId_=id;
        }
    }
}

void FullCatalogScreen::draw(){
    // Passive drawing may use stale/unknown badges, but never performs
    // periodic filesystem probes while the installer is writing to ux0.
    struct RestorePassive {bool& flag;bool old;~RestorePassive(){flag=old;}} passive{queuePassiveRead_,queuePassiveRead_};
    queuePassiveRead_=true;
    if(gProtectionActive && gProtectionPhase==ProtectionPhase::Deleting) {
        startSkinFrame(); vita2d_set_clear_color(RGBA8(0,0,0,255)); vita2d_clear_screen();
        gProtectionMascotManager.render();
        const auto line=[&](int y,unsigned color,float scale,const std::string& value) {
            if(!value.empty()) drawMarqueeText(&font_,gProtectionX+12,gProtectionY+y,
                kQueueProtectionBlockW-24,color,scale,value,false);
        };
        line(25,ACCENT,.95f,"PSVitaAlive");
        if(installedDataVisible_ && installedDataWorker_>=0 && installedDataAction_>=0) {
            const auto& prog=installedDataOpProgress_;
            const auto phase=prog.phase.load(std::memory_order_acquire);
            const bool media=installedDataGameMode_>=2;
            line(56,WHITE,1.04f,installedDataOperationName_.empty()?installedDataOperationTitleId_:installedDataOperationName_);
            const char* key=phase==2?(media?"ID_MEDIA_DELETING":"ID_OP_DATA_STAGE"):
                phase==5 || (phase==0 && installedDataAction_!=0)?(media?"ID_MEDIA_PREPARE":"ID_OP_PREPARE_STAGE"):
                phase==3 || phase==4?"ID_OP_VERIFY_STAGE":"ID_OP_APP_STAGE";
            line(86,ACCENT,.91f,::psvitaalive::L(key));
            const auto root=prog.currentRootIndex.load(std::memory_order_acquire);
            if(root<installedDataOperationPaths_.size())
                line(115,WHITE,.82f,installedDataOperationPaths_[root]);
            else if(phase==1) line(115,WHITE,.82f,"ux0:app/"+installedDataOperationTitleId_);
            if(phase==2) {
                const uint64_t total=prog.entriesTotal.load(std::memory_order_acquire);
                const auto files=prog.filesRemoved.load(std::memory_order_relaxed);
                const auto dirs=prog.foldersRemoved.load(std::memory_order_relaxed);
                const uint64_t done=static_cast<uint64_t>(files)+dirs;
                const auto pct=::psvitaalive::storage::installedDataDeletionPercent(done,total);
                line(145,WHITE,.88f,(total?std::to_string(pct)+"%   ":"")+
                    std::string(::psvitaalive::L("ID_OP_FILES_REMOVED"))+" "+std::to_string(files));
                line(172,DIM,.82f,std::string(::psvitaalive::L("ID_OP_DIRS_REMOVED"))+" "+std::to_string(dirs));
                line(199,WHITE,.82f,deletionTimingText(true,done,total));
            } else {
                line(145,DIM,.82f,::psvitaalive::L("ID_OP_INDETERMINATE"));
                line(199,WHITE,.82f,deletionTimingText(false,0,0));
            }
        } else {
            line(56,WHITE,1.04f,::psvitaalive::L("STORAGE_TITLE"));
            line(86,ACCENT,.91f,::psvitaalive::L("STORAGE_WORKING"));
            line(115,WHITE,.88f,storageOperationLabel_);
            line(145,DIM,.82f,::psvitaalive::L("STORAGE_WAIT"));
            line(199,WHITE,.82f,deletionTimingText(storageWorkPhase_.load(std::memory_order_relaxed)==StorageWorkPhase::Cleaning,
                storageDeleteDone_.load(std::memory_order_relaxed),storageDeleteTotal_));
        }
        drawBatteryIndicator(&font_,gProtectionX+kQueueProtectionBlockW/2,gProtectionY+216,.82f,true);
        skin::hint(&font_,gProtectionX,gProtectionY+266,kQueueProtectionBlockW,DIM,.68f,
            ::psvitaalive::L("PROTECTION_PRESS_ANY_BUTTON"),true);
        finishFrame(); return;
    }
    if(queueVisible_ || (queueProtected_ && gProtectionActive)) { drawQueueScreen(); return; }
    if(updateCenterVisible_) {drawQueueScreen(true);return;}
    if(communityVisible_){drawCommunity();return;}
    // Storage dialogs own all input. Draw just the topmost dialog over a
    // theme-colored backdrop, not a live catalog or another hidden dialog.
    // Do not change update/poll/input logic or GPU pool lifetime.
    if (installedDataVisible_ || storageVisible_) {
        startSkinFrame();
        vita2d_set_clear_color(BG);
        vita2d_clear_screen();
        if (installedDataVisible_) drawInstalledDataOverlay();
        else drawStorageOverlay();
        vita2d_disable_clipping();
        drawBatteryIndicator(&font_,880,23,.82f,true);
        if(storageTransitionUs_) {
            const auto elapsed=sceKernelGetProcessTimeWide()-storageTransitionUs_;
            if(elapsed<200000ULL) vita2d_draw_rectangle(0,0,SCREEN_W,SCREEN_H,withAlpha(BG,static_cast<unsigned>(255*(200000ULL-elapsed)/200000ULL)));
            else storageTransitionUs_=0;
        }
        drawToast();
        finishFrame();
        return;
    }
    switch(state_.mode){case UiMode::FULL_CATALOG:
#if PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS
        catalogLoadGridThisFrame_=catalogLoadCoverThisFrame_=false;
#endif
        drawFullCatalog();
#if PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS
        reportCatalogLoadPresentation();
#endif
        break;
    case UiMode::OPENING_DETAIL:drawOpeningDetail();break;case UiMode::SPLIT_DETAIL:drawSplitDetail();break;case UiMode::CLOSING_DETAIL:drawClosingDetail();break;case UiMode::SETTINGS:drawSettings();break;}}bool FullCatalogScreen::updateAndDraw(){
    if(!ready_)return false;
    const uint64_t frameStartUs = psvitaalive::catalog_trace::nowUs();
#if PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS
    if(catalogLoadBeganUs_){
        if(catalogLoadPreviousFrameUs_)
            catalogLoadWorstFrameUs_=std::max(catalogLoadWorstFrameUs_,frameStartUs-catalogLoadPreviousFrameUs_);
        catalogLoadPreviousFrameUs_=frameStartUs;
    }
#endif
    if (!retiredCatalogItems_.empty() || !retiredFilteredItems_.empty()) {
        const auto withinBudget = [&] {
            return psvitaalive::catalog_trace::nowUs() - frameStartUs < 1000ULL;
        };
        const auto removed = catalog_memory::drainRetiredItems(retiredFilteredItems_, 96,
                                                              withinBudget);
        catalog_memory::drainRetiredItems(retiredCatalogItems_, 96 - removed, withinBudget);
    }
    if(queueProtected_||queueVisible_||installProgressActive_||installedDataProtected_)communityStickerCache_.tick(false,false);
    // Poll destructive workers even while OLED protection owns the screen.
    // Completion releases shell protection and restores the result UI immediately.
    if(installedDataWorker_>=0 && installedDataAction_>=0) pollInstalledDataOperation();
    if(storageWorker_>=0 && storageAction_!=-1) pollStorageOperation();
    const bool deletionActive=(installedDataWorker_>=0 && installedDataAction_>=0) ||
        (storageWorker_>=0 && storageAction_!=-1);
    if(deletionActive) protectionUpdateForJob(true,0,"Deleting");
    else if(gProtectionPhase==ProtectionPhase::Deleting)
        protectionUpdateForJob(queueProtected_,0,"Downloading");
    if(queueProtected_ || deletionActive || gProtectionTouchConsumeUntilRelease) {
        SceCtrlData pad{}; const int controllerRead=::psvitaalive::ui::peekClientController(pad);
        SceTouchData td{}; sceTouchPeek(SCE_TOUCH_PORT_FRONT,&td,1);
        const bool interacting=pad.buttons!=0 || leftStickNavMask(pad)!=0 || td.reportNum>0;
        if(gProtectionActive) {
            ::psvitaalive::ui::sampleClientControllerActions(pad, controllerRead > 0);
            if(interacting) { protectionDismiss(); queueAwaitRelease_=true; chromeConfirmAwaitRelease_=true; gProtectionTouchConsumeUntilRelease=true; touchDown_=false; queueTouchDown_=false; }
            protectionServiceMascot(); draw(); return true;
        }
        if(interacting) gProtectionPhaseStartMs=protectionNowMs();
        protectionTick(); protectionServiceMascot();
        if(gProtectionActive) { ::psvitaalive::ui::sampleClientControllerActions(pad, controllerRead > 0); draw(); return true; }
        if(gProtectionTouchConsumeUntilRelease) {
            ::psvitaalive::ui::sampleClientControllerActions(pad, controllerRead > 0);
            if(!interacting) gProtectionTouchConsumeUntilRelease=false;
            draw(); return true;
        }
    }
    // Input belongs to the visible screen, not to the catalog behind a
    // loading splash. First-run theme/news/plugins and other interactive
    // overlays remain usable even if the catalog is still settling.
    const auto refreshLoadingInputGate = [&]() {
        const bool interactiveOverlay = themeSetupVisible_ || newsVisible_ ||
        essentialPluginsModal_ || pluginRebootModal_ || pluginChoiceModal_ ||
        pspSetupModal_ || installProgressActive_ || admissionSpaceNotice_.visible || keyboard_.active() ||
        queueVisible_ || updateCenterVisible_ || storageVisible_ || installedDataVisible_ || reportConfirmVisible_ ||
        dataRequestConfirmVisible_ || filterModalOpen_ || webQrVisible_ ||
        savedZipActionVisible_ || archiveWarningVisible_ ||
        installAllPhase_ != InstallAllPhase::Hidden ||
        state_.mode == UiMode::SETTINGS;
        loadingInputGate_.update(loadingInputBlocked(startupCatalogInputPending_,
            catalogLoading_, catalogSplashAlpha_ > 0.01f, interactiveOverlay));
    };
    refreshLoadingInputGate();
    if(keyboard_.active())communityStickerCache_.tick(false,false);
    if(keyboard_.active()){
        keyboard_.update();
        std::string result; bool accepted=false;
        if(keyboard_.takeResult(result,accepted)) {
            chromeConfirmAwaitRelease_ = true;
            if (keyboard_.lastInputSource() == SearchKeyboard::InputSource::Touch)
                navigationFocus_.touch();
            else if (keyboard_.lastInputSource() == SearchKeyboard::InputSource::Controller)
                navigationFocus_.controller();
            const int target=feedbackKeyboardField_;
            feedbackKeyboardField_=0;
            if(accepted && target==1 && reportConfirmVisible_) {
                feedbackTitle_=result;
            } else if(accepted && target==2 && reportConfirmVisible_) {
                feedbackBody_=result;
                refreshFeedbackWrap();
                feedbackScrollY_=0;
            } else if(accepted && target==6 && communityVisible_ && communityBetaMode_
                      && !communityAccountOnly_ && !communityRatings_) {
                previewCommunityDraft(std::move(result));
            } else if(accepted && target==0) {
                completeSearch(result);
            }
        }
        if(keyboard_.active()){
            draw();
            return queueProtected_ || installedDataProtected_ || !state_.requestExit;
        }
    }
    {
        static bool once = false;
        if (!once) {
            once = true;
            diagnostics::log("[UI] first updateAndDraw frame");
        }
    }
    pollReportWorker();
    pollDataRequestWorker();
    pollStorageOperation();
    pollInstalledDataOperation();
    flushDeferredTextureFrees();
    if(catalogSwitchCooldownFrames_>0)--catalogSwitchCooldownFrames_;
    // Expire toast
    if(toastExpiresMs_!=0){
        const uint64_t now=sceKernelGetProcessTimeWide()/1000ULL;
        if(now>=toastExpiresMs_){toastMessage_.clear();toastExpiresMs_=0;}
    }
    if (filterModalOpen_ && !canShowFilterButton()) closeFilterMenu();
    refreshLoadingInputGate();
    if (loadingInputGate_.blocked()) {
        ::psvitaalive::ui::discardClientControllerActions();
        // Discard gestures and do not dispatch any shortcuts or loading toasts.
        touchDown_ = touchMoved_ = false;
        touchAccumY_ = 0.f;
        verticalNavHeld_ = false;
    } else {
        bool controllerReady = true;
        if (loadingInputGate_.controllerPending()) {
            SceCtrlData pad{};
            const int ret = sceCtrlPeekBufferPositive(0, &pad, 1);
            const bool neutral = pad.buttons == 0 && leftStickNavMask(pad) == 0;
            controllerReady = loadingInputGate_.controllerReady(ret > 0, neutral);
        }
        if (controllerReady) {
            const bool chromeBefore = chromeNavigationAvailable();
            handleInput();
            if (!chromeBefore && chromeNavigationAvailable() &&
                navigationFocus_.zone != FocusZone::Catalog)
                chromeConfirmAwaitRelease_ = true;
        } else { verticalNavHeld_ = false; ::psvitaalive::ui::discardClientControllerActions(); }

        // L/R may have started another catalog load in this same frame.
        // Do not let a simultaneous touch leak through the new splash.
        refreshLoadingInputGate();
        if (loadingInputGate_.blocked()) {
            touchDown_ = touchMoved_ = false;
            touchAccumY_ = 0.f;
            verticalNavHeld_ = false;
        } else if (!keyboard_.active()) {
            bool touchReady = true;
            if (loadingInputGate_.touchPending()) {
                SceTouchData touch{};
                const int ret = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);
                touchReady = loadingInputGate_.touchReady(ret > 0, touch.reportNum == 0);
                touchDown_ = touchMoved_ = false;
                touchAccumY_ = 0.f;
            }
            if (touchReady) handleTouch();
        }
    }
    // Install All ZIP recovery must not stall forever when the Vita is left
    // unattended. One automatic Keep attempt after 10s; if disk/metadata
    // preservation fails, stop retrying and let the user decide manually.
    if (installAllPhase_ == InstallAllPhase::Running &&
        installAllWaitingRecovery_ && !installAllRecoveryResolved_ &&
        !installAllRecoveryAutoAttempted_ && installZipRecoveryAvailable_ &&
        installAllRecoveryStartUs_ != 0) {
        const uint64_t nowUs = sceKernelGetProcessTimeWide();
        if (nowUs >= installAllRecoveryStartUs_ &&
            nowUs - installAllRecoveryStartUs_ >= INSTALL_ALL_ZIP_KEEP_TIMEOUT_US) {
            installAllRecoveryAutoAttempted_ = true;
            diagnostics::log("[UI] Install All ZIP recovery: 10s timeout, keep archive");
            installAllResolveRecovery(true);
            if (!installAllRecoveryResolved_) {
                installAllRecoveryAutoFailed_ = true;
                diagnostics::log("[UI] Install All ZIP auto-keep failed; manual choice required");
            }
        }
    }
    // Controller or touch opened the keyboard this frame.
    if(keyboard_.active()){
        keyboard_.update();
        draw();
        return queueProtected_ || installedDataProtected_ || !state_.requestExit;
    }
    updateTransition();
    pollSelfUpdateProgress();
    protectionTick();
    protectionServiceMascot();
    updateAnimations();
    tickCommunity();
    if(!updateCenterVisible_)advanceInstallFilterScan();
    advanceUpdateScan();
    refreshVisibleQueueInstallStatus();
    advanceUpdateBatch();
    // Settings is image-worker quiet except for its installed-data overlay,
    // which has its own bounded icon residency and no decodes during deletion.
    const uint64_t beforeMedia = psvitaalive::catalog_trace::nowUs();
    const bool afterHandoff = catalogHandoffAtUs_ != 0 &&
        beforeMedia - catalogHandoffAtUs_ < 1800000ULL;
    // Existing textures still draw. Give the replacement grid a few frames
    // before starting optional thumbnail work, without touching the cache.
    const bool handoffSettle = afterHandoff &&
        beforeMedia - catalogHandoffAtUs_ < 160000ULL;

    if (!handoffSettle && (state_.mode!=UiMode::SETTINGS || installedDataVisible_) &&
        (catalogSwitchCooldownFrames_==0 || canProbeCatalogCoversDuringDebounce())) {
        queuePassiveRead_=true;
        prepareVisibleTextures();
        queuePassiveRead_=false;
    }
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    const uint64_t beforeDraw = psvitaalive::catalog_trace::nowUs();
#endif
    draw();
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
    if (afterHandoff || catalogSyncActive_) {
        const uint64_t end = psvitaalive::catalog_trace::nowUs();
        if (end - frameStartUs >= 100000ULL &&
            end - catalogSlowFrameLogAtUs_ >= 1000000ULL) {
            catalogSlowFrameLogAtUs_ = end;
            diagnostics::log(std::string("[CatalogPerf] slow_frame after_swap=") +
                (afterHandoff ? "1" : "0") +
                " update_ms=" + std::to_string((beforeMedia-frameStartUs)/1000ULL) +
                " images_ms=" + std::to_string((beforeDraw-beforeMedia)/1000ULL) +
                " draw_ms=" + std::to_string((end-beforeDraw)/1000ULL));
        }
    }
#endif
    if (installedDataProtected_) state_.requestExit = false;
    return queueProtected_ || installedDataProtected_ || !state_.requestExit;
}


void FullCatalogScreen::queueArchiveServiceWarning(bool fromDownload) {
    if (archiveWarningVisible_) return; // The warning is already on screen.
    archiveWarningPending_ = true;
    if (fromDownload) archiveWarningDownload_ = true;
}

void FullCatalogScreen::openArchiveServiceWarningIfReady() {
    if (!archiveWarningPending_ || archiveWarningVisible_ || updateCenterVisible_) return;
    // Never interrupt the theme -> news -> essential plugin sequence, an
    // installation/error result, ZIP recovery, or an existing modal.
    if (catalogLoading_ || catalogSplashAlpha_ > 0.01f || installProgressActive_ ||
        themeSetupVisible_ || newsVisible_ || essentialPluginsModal_ ||
        essentialInstallRunning_ || pluginRebootModal_ || pspSetupModal_ ||
        filterModalOpen_ || webQrVisible_ || admissionSpaceNotice_.visible || reportConfirmVisible_ ||
        dataRequestConfirmVisible_ || communityVisible_ || keyboard_.active() ||
        (installAllPhase_ != InstallAllPhase::Hidden &&
         installAllPhase_ != InstallAllPhase::Running) ||
        state_.mode == UiMode::SETTINGS || isTransitioning())
        return;
    archiveWarningPending_ = false;
    archiveWarningVisible_ = true;
    touchDown_ = false;
    diagnostics::log(archiveWarningDownload_
        ? "[UI] Archive.org download-unavailable notice opened"
        : "[UI] Archive.org startup-unavailable notice opened");
}

void FullCatalogScreen::drawArchiveServiceOverlay() {
    if (!archiveWarningVisible_ || !font_) return;
    using ::psvitaalive::L;
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 210));
    const int w = 820, h = 390;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, SURFACE);
        vita2d_draw_rectangle(x, y, w, 4, ACCENT);
        vita2d_draw_rectangle(x, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x + w - 4, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x, y + h - 4, w, 4, ACCENT);
    }
    ::psvitaalive::ui::uiDrawText(&font_, x + 30, y + 48, WHITE, 1.13f,
                                 L("ARCHIVE_WARNING_TITLE"));
    int ty = y + 96;
    const char* paragraphs[] = {
        L(archiveWarningDownload_ ? "ARCHIVE_WARNING_DOWNLOAD_1"
                                  : "ARCHIVE_WARNING_STARTUP_1"),
        L(archiveWarningDownload_ ? "ARCHIVE_WARNING_DOWNLOAD_2"
                                  : "ARCHIVE_WARNING_STARTUP_2")
    };
    for (const char* paragraph : paragraphs) {
        auto lines = wrapTextToWidth(&font_, 0.89f, paragraph, w - 60);
        for (const auto& line : lines) {
            if (ty > y + h - 116) break;
            ::psvitaalive::ui::uiDrawText(&font_, x + 30, ty, TEXT, 0.89f, line.c_str());
            ty += 30;
        }
        ty += 18;
    }
    const int bw = 290, bh = 52;
    const int bx = x + (w - bw) / 2, by = y + h - 78;
    skin::surface(skin::ui_atlas::ui_button_secondary,bx, by, bw, bh, ACCENT);
    const char* label = L("ARCHIVE_WARNING_OK");
    const int tw = ::psvitaalive::ui::uiTextWidth(&font_, 0.90f, label);
    ::psvitaalive::ui::uiDrawText(&font_, bx + (bw - tw) / 2, by + 36,
                                 BG, 0.90f, label);
}

void FullCatalogScreen::drawPspSetupOverlay() {
    if (!pspSetupModal_ || !font_) return;
    using TID = ::psvitaalive::TextId;
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 210));
    // Near full-screen so larger type still fits without overlap.
    const int w = 936, h = 532;
    const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,x,y,w,h,SURFACE);
        skin::focus(x,y,w,h,withAlpha(ACCENT,125));
    } else {
        vita2d_draw_rectangle(x, y, w, h, SURFACE);
        vita2d_draw_rectangle(x, y, w, 4, ACCENT);
        vita2d_draw_rectangle(x, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x + w - 4, y, 4, h, ACCENT);
        vita2d_draw_rectangle(x, y + h - 4, w, 4, ACCENT);
    }

    const int pad = 20;
    const int textMaxW = w - pad * 2;
    const int btnH = 58, btnGap = 14;
    const int btnY = y + h - 74;
    const int footerBandTop = btnY - 78;
    const int contentMaxY = btnY - 58;

    ::psvitaalive::ui::uiDrawText(&font_, x + pad, y + 32, WHITE, 1.22f, ::psvitaalive::L(TID::PspSetupTitle));

    int ty = y + 56;
    {
        auto lines = wrapTextToWidth(&font_, 0.90f, ::psvitaalive::L(TID::PspSetupIntro), textMaxW);
        for (size_t i = 0; i < lines.size() && i < 2; ++i) {
            ::psvitaalive::ui::uiDrawText(&font_, x + pad, ty, TEXT, 0.90f, lines[i].c_str());
            ty += 24;
        }
        ty += 10;
    }

    auto drawChoice = [&](int fx, int fy, int fw, int fh, bool selected, bool focused,
                          const char* title, const char* desc, int maxDescLines) {
        const unsigned border = focused ? ACCENT : (selected ? withAlpha(ACCENT, 180) : BORDER);
        skin::surface(skin::ui_atlas::ui_card,fx,fy,fw,fh,selected?SURFACE2:SURFACE);
        skin::focus(fx,fy,fw,fh,border);
        const float titleSc = 1.00f;
        const float descSc = 0.82f;
        ::psvitaalive::ui::uiDrawText(&font_, fx + 12, fy + 24, selected ? ACCENT : WHITE, titleSc, title);
        auto dl = wrapTextToWidth(&font_, descSc, desc ? desc : "", fw - 24);
        int dy = fy + 46;
        const int lineH = 20;
        for (size_t i = 0; i < dl.size() && (int)i < maxDescLines; ++i) {
            if (dy + lineH > fy + fh - 6) break;
            ::psvitaalive::ui::uiDrawText(&font_, fx + 12, dy, DIM, descSc, dl[i].c_str());
            dy += lineH;
        }
    };

    const int gap = 12;
    const int boxW = (w - pad * 2 - gap) / 2;
    const bool liveOn = (pspSetupTarget_ == ::psvitaalive::PspTarget::LiveArea);
    const bool adrOn = !liveOn;
    const int targetH = 108;
    const int rowY = ty;
    if (rowY + targetH <= contentMaxY) {
        drawChoice(x + pad, rowY, boxW, targetH, liveOn, pspSetupFocus_ == 0,
                   ::psvitaalive::L(TID::PspSetupLiveAreaTitle), ::psvitaalive::L(TID::PspSetupLiveAreaDesc), 3);
        drawChoice(x + pad + boxW + gap, rowY, boxW, targetH, adrOn, pspSetupFocus_ == 1,
                   ::psvitaalive::L(TID::PspSetupAdrenalineTitle), ::psvitaalive::L(TID::PspSetupAdrenalineDesc), 3);
    }
    ty = rowY + targetH + 12;

    if (adrOn) {
        const int mediaH = 88;
        if (ty + mediaH <= contentMaxY) {
            const bool foldOn = (pspSetupMedia_ == ::psvitaalive::PspMediaFormat::Folder);
            const bool isoOn = !foldOn;
            drawChoice(x + pad, ty, boxW, mediaH, foldOn, pspSetupFocus_ == 2,
                       ::psvitaalive::L(TID::PspSetupFolderTitle), ::psvitaalive::L(TID::PspSetupFolderDesc), 2);
            drawChoice(x + pad + boxW + gap, ty, boxW, mediaH, isoOn, pspSetupFocus_ == 3,
                       ::psvitaalive::L(TID::PspSetupIsoTitle), ::psvitaalive::L(TID::PspSetupIsoDesc), 2);
        }
        ty += mediaH + 12;
        const int storageH = 54;
        if (ty + storageH <= contentMaxY) {
            auto drawStorage = [&](int sx, bool selected, bool focused, const char* mount, const char* description) {
                const unsigned border = focused ? ACCENT : (selected ? withAlpha(ACCENT, 180) : BORDER);
                skin::surface(skin::ui_atlas::ui_card,sx,ty,boxW,storageH,selected?SURFACE2:SURFACE);
                skin::focus(sx,ty,boxW,storageH,border);
                ::psvitaalive::ui::uiDrawText(&font_, sx + 14, ty + 24, selected ? ACCENT : WHITE, 1.00f, mount);
                ::psvitaalive::ui::uiDrawText(&font_, sx + 14, ty + 44, DIM, 0.72f, description);
            };
            drawStorage(x + pad, pspSetupStorage_ == ::psvitaalive::PspStorage::Ux0,
                        pspSetupFocus_ == 4, "ux0:", ::psvitaalive::L("PSP_STORAGE_UX0_DESC"));
            drawStorage(x + pad + boxW + gap, pspSetupStorage_ == ::psvitaalive::PspStorage::Uma0,
                        pspSetupFocus_ == 5, "uma0:", ::psvitaalive::L("PSP_STORAGE_UMA0_DESC"));
        }
    }

    // Footer texts bottom-anchored above buttons (no overlap with cards).
    {
        std::vector<std::pair<unsigned, std::string>> footerLines;
        if (liveOn) {
            const bool ready = pluginsStatus_.nopspemudrmKern && pluginsStatus_.nopspemudrmUser;
            if (!ready) {
                auto wl = wrapTextToWidth(&font_, 0.86f, ::psvitaalive::L(TID::PspSetupLiveAreaBlocked), textMaxW);
                for (size_t i = 0; i < wl.size() && i < 2; ++i)
                    footerLines.push_back({RGBA8(0xFF, 0xB0, 0x40, 255), wl[i]});
            }
        }
        {
            auto hl = wrapTextToWidth(&font_, 0.84f, ::psvitaalive::L(TID::PspSetupSettingsHint), textMaxW);
            for (size_t i = 0; i < hl.size() && i < 2; ++i)
                footerLines.push_back({TEXT, hl[i]});
        }
        const int lineH = 22;
        const int totalH = (int)footerLines.size() * lineH;
        int fy = btnY - 12 - totalH;
        if (fy < footerBandTop) fy = footerBandTop;
        for (const auto& fl : footerLines) {
            ::psvitaalive::ui::uiDrawText(&font_, x + pad, fy + 16, fl.first, 0.84f, fl.second.c_str());
            fy += lineH;
        }
    }

    const int btnW = (w - pad * 2 - btnGap) / 2;
    const int x0 = x + pad, x1 = x0 + btnW + btnGap;
    const bool confOn = (pspSetupFocus_ == 6);
    const bool canOn = (pspSetupFocus_ == 7);
    skin::surface(skin::ui_atlas::ui_button_secondary,x0,btnY,btnW,btnH,confOn?ACCENT:SURFACE2);
    {
        const char* lab = ::psvitaalive::L(TID::PspSetupConfirm);
        const float sc = 1.00f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, lab);
        ::psvitaalive::ui::uiDrawText(&font_, x0 + (btnW - tw) / 2, btnY + 36, confOn ? BG : WHITE, sc, lab);
    }
    skin::surface(skin::ui_atlas::ui_button_secondary,x1,btnY,btnW,btnH,canOn?ACCENT:SURFACE2);
    {
        const char* lab = ::psvitaalive::L(TID::PspSetupCancel);
        const float sc = 1.00f;
        const int tw = ::psvitaalive::ui::uiTextWidth(&font_, sc, lab);
        ::psvitaalive::ui::uiDrawText(&font_, x1 + (btnW - tw) / 2, btnY + 36, canOn ? BG : WHITE, sc, lab);
    }
    skin::hint(&font_,x+pad,y+h-12,w-2*pad,DIM,.72f,::psvitaalive::L(TID::PspSetupNavHint));
}


#include "installed_data_screen.inc"

} // namespace psvitaalive::ui
