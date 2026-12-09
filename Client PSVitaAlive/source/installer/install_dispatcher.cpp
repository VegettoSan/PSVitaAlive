#include "installer/install_dispatcher.hpp"
#include "localization/localization.hpp"
#include "archive/format_detector.hpp"
#include "archive/zip_extractor.hpp"
#include "installer/homebrew_installer.hpp"
#include "installer/vita_installer.hpp"
#include "installer/psp_installer.hpp"
#include "installer/app_settings.hpp"
#include "installer/install_archive_policy.hpp"
#include "installer/install_space_policy.hpp"
#include "psp_pkg_unpack.h"
#include "storage/storage_manager.hpp"
#include "diagnostic_logger.hpp"
#include "performance_diagnostics.hpp"

#include <psp2/kernel/clib.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <algorithm>
#include <vector>
#include <cstring>
#include <cctype>

namespace psvitaalive {
namespace {

// pkg2zip runs on the installer worker thread; forward % to InstallController via onProgress.
InstallDispatchProgressFn g_pkg2zipProgressFn;
std::string g_pkg2zipInstallPath;

extern "C" void psvitaalive_pkg2zip_progress(int percent, const char* phase) {
    if (!g_pkg2zipProgressFn) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    InstallDispatchProgress p;
    p.stage = InstallDispatchProgress::Installing;
    p.current = static_cast<uint64_t>(percent);
    p.total = 100;
    p.message = (phase && phase[0]) ? phase : "Unpacking PKG";
    p.installPath = g_pkg2zipInstallPath;
    g_pkg2zipProgressFn(p);
}

std::string lowerExtension(const std::string& path) {
    std::string out = FormatDetector::extensionOf(path);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

} // namespace

const char* toString(InstallDispatchResult result) {
    switch (result) {
        case InstallDispatchResult::Ok: return "Ok";
        case InstallDispatchResult::InvalidArgument: return "InvalidArgument";
        case InstallDispatchResult::UnsupportedFormat: return "UnsupportedFormat";
        case InstallDispatchResult::DetectFailed: return "DetectFailed";
        case InstallDispatchResult::DownloadRequired: return "DownloadRequired";
        case InstallDispatchResult::InstallFailed: return "InstallFailed";
        case InstallDispatchResult::Cancelled: return "Cancelled";
        case InstallDispatchResult::IoError: return "IoError";
        case InstallDispatchResult::UnknownError: return "UnknownError";
        case InstallDispatchResult::InvalidArchive: return "InvalidArchive";
        default: return "Unknown";
    }
}

void InstallDispatcher::setError(const std::string& message) {
    lastError_ = message;
    sceClibPrintf("[InstallDispatcher] %s\n", lastError_.c_str());
    diagnostics::log(std::string("[InstallDispatcher] ") + lastError_);
}

void InstallDispatcher::clearResultMeta() {
    lastTitleId_.clear();
    lastInstallPath_.clear();
    lastLiveAreaOk_ = false;
    lastZipUsedStagedMoves_ = false;
}

InstallDispatchResult InstallDispatcher::installFile(
    const std::string& path,
    InstallDispatchProgressFn onProgress,
    InstallDispatchCancelFn shouldCancel,
    const std::string& zipDestination,
    const std::string& rifPath,
    bool forceZipExtract,
    bool segmentedZip,
    bool pspDlc
) {
    lastError_.clear();
    clearResultMeta();
    if (path.empty()) { setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgEmptyPath)); return InstallDispatchResult::InvalidArgument; }
    StorageManager st;
    // The selected Adrenaline mount never affects LiveArea routing.
    const PspStorage directStorage = pspTarget_ == PspTarget::Adrenaline ? pspStorage_ : PspStorage::Ux0;
    auto ensurePspStorage = [&]() -> bool {
        if (directStorage == PspStorage::Uma0 && !st.isDirectory("uma0:")) {
            setError("Adrenaline destination uma0: is not mounted. Mount the storage or select ux0: in Settings.");
            return false;
        }
        return true;
    };
    if (!st.exists(path)) { setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgFileNotFound)); return InstallDispatchResult::IoError; }
    if (shouldCancel && shouldCancel()) { setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgCancelled)); return InstallDispatchResult::Cancelled; }

    if (onProgress) {
        InstallDispatchProgress p;
        p.stage = InstallDispatchProgress::Detecting;
        p.message = "Detecting format";
        onProgress(p);
    }

    FormatDetector detector;
    const DetectResult detected = detector.detectFile(path);
    const std::string ext = lowerExtension(path);
    const bool extractZip = shouldExtractZipArchive(
        ext, !zipDestination.empty(), forceZipExtract,
        detected.format == FileFormat::Zip || detected.format == FileFormat::Vpk);
    diagnostics::log(std::string("[InstallDispatcher] detect format=") + toString(detected.format) + " ext=" + ext +
        " pspTarget=" + AppSettings::toString(pspTarget_) +
        " forceZip=" + (forceZipExtract ? "yes" : "no") +
        " extractZip=" + (extractZip ? "yes" : "no") +
        " destination=" + (zipDestination.empty() ? "-" : zipDestination));

    if (forceZipExtract && zipDestination.empty()) {
        setError("Game Files / Data Files ZIP requires an extract destination");
        return InstallDispatchResult::InvalidArgument;
    }
    if (forceZipExtract && !extractZip) {
        setError("Game Files / Data Files must be ZIP archives, not VPK/PKG");
        return InstallDispatchResult::UnsupportedFormat;
    }

    if (!extractZip && (detected.format == FileFormat::Vpk || ext == "vpk")) {
        HomebrewInstaller installer;
        const InstallResult result = installer.installVpk(
            path,
            [&](const InstallProgress& ip) {
                if (!onProgress) return;
                InstallDispatchProgress p;
                p.current = ip.bytesWritten;
                p.total = ip.bytesTotal;
                switch (ip.stage) {
                    case InstallProgress::Preparing: p.stage = InstallDispatchProgress::Detecting; break;
                    case InstallProgress::Extracting: p.stage = InstallDispatchProgress::Extracting; break;
                    case InstallProgress::Promoting: p.stage = InstallDispatchProgress::Promoting; break;
                    case InstallProgress::Cleaning: p.stage = InstallDispatchProgress::Cleaning; break;
                    case InstallProgress::Done: p.stage = InstallDispatchProgress::Completed; break;
                    default: p.stage = InstallDispatchProgress::Error; break;
                }
                p.message = ip.message;
                onProgress(p);
            },
            shouldCancel,
            true,
            segmentedZip
        );
        lastTitleId_ = installer.lastTitleId();
        lastInstallPath_ = installer.lastInstallPath();
        lastLiveAreaOk_ = installer.lastLiveAreaOk();
        if (result == InstallResult::Ok) {
            diagnostics::log(std::string("[InstallDispatcher] VPK OK path=") + lastInstallPath_ +
                " liveArea=" + (lastLiveAreaOk_ ? "yes" : "no"));
            if (onProgress) {
                InstallDispatchProgress p;
                p.stage = InstallDispatchProgress::Completed;
                p.current = 1;
                p.total = 1;
                p.message = "VPK installed";
                onProgress(p);
            }
            return InstallDispatchResult::Ok;
        }
        if (result == InstallResult::Cancelled) {
            setError(installer.lastError());
            return InstallDispatchResult::Cancelled;
        }
        setError(installer.lastError());
        return result == InstallResult::NotVpk
            ? InstallDispatchResult::InvalidArchive
            : InstallDispatchResult::InstallFailed;
    }

    if (detected.format == FileFormat::Pkg || ext == "pkg") {
        // Adrenaline unpack ONLY for PSP/PS1 PKG content types.
        // Vita Games PKG must keep LiveArea / BGDL / promoter path regardless of pspTarget.
        if (pspTarget_ == PspTarget::Adrenaline) {
            diagnostics::log(std::string("[InstallDispatcher] probing PKG type path=") + path);
            const int isPspPsx = psp_pkg_probe_is_psp_psx(path.c_str());
            diagnostics::log(std::string("[InstallDispatcher] PKG probe is_psp_psx=") +
                std::to_string(isPspPsx) + " path=" + path);
            if (isPspPsx == 1) {
                if (!ensurePspStorage()) return InstallDispatchResult::IoError;
                // Recheck the actual destination after the download. The PKG
                // now occupies ux0 already; only reserve the conversion output.
                const int64_t payloadBytes=st.fileSize(path);
                uint64_t freeBytes=0,totalBytes=0;
                const char* destinationMount=AppSettings::toString(directStorage);
                if (payloadBytes<=0 || !StorageManager::queryMountSpace(destinationMount,freeBytes,totalBytes)) {
                    diagnostics::log(std::string("[InstallDispatcher] cannot measure PSP/PS1 conversion space on ")+destinationMount);
                    setError(::psvitaalive::L("ALL_SPACE_READ_FAILED"));
                    return InstallDispatchResult::IoError;
                }
                const uint64_t required=initialInstallSpaceBytes(static_cast<uint64_t>(payloadBytes),InstallSpaceMode::DirectPackage);
                if (required==UINT64_MAX || freeBytes<required) {
                    diagnostics::log(std::string("[InstallDispatcher] not enough free space for PSP/PS1 conversion on ")+destinationMount+
                        " need="+std::to_string(required)+" free="+std::to_string(freeBytes));
                    setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgNotEnoughSpace));
                    return InstallDispatchResult::IoError;
                }
                if (onProgress) {
                    InstallDispatchProgress p;
                    p.stage = InstallDispatchProgress::Installing;
                    p.message = "Unpacking PSP/PS1 PKG to Adrenaline (pspemu)...";
                    onProgress(p);
                }
                char installed[512];
                installed[0] = 0;
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
                diagnostics::log(std::string("[InstallDispatcher] Adrenaline PKG unpack begin path=") + path);
#endif
                const int asIso = (pspMediaFormat_ == PspMediaFormat::Iso) ? 1 : 0;
                // PKG unpacker chooses the final file name; expose its real target folder.
                g_pkg2zipInstallPath = std::string(AppSettings::toString(directStorage))
                    + "pspemu/" + (asIso ? "ISO/" : "PSP/GAME/");
                diagnostics::log(std::string("[InstallDispatcher] Adrenaline media format=") +
                    AppSettings::toString(pspMediaFormat_));
                g_pkg2zipProgressFn = onProgress;
                pkg2zip_set_progress_callback(psvitaalive_pkg2zip_progress);
                if (onProgress) {
                    InstallDispatchProgress p;
                    p.stage = InstallDispatchProgress::Installing;
                    p.current = 0;
                    p.total = 100;
                    p.message = asIso ? "Unpacking PKG (ISO mode)" : "Unpacking PKG (folder mode)";
                    p.installPath = g_pkg2zipInstallPath;
                    onProgress(p);
                }
                const char* partition = AppSettings::toString(directStorage);
                diagnostics::log(std::string("[InstallDispatcher] Adrenaline destination=") + partition);
                const int ur = psp_pkg_unpack_to_pspemu(path.c_str(), partition, asIso, pspDlc, installed, sizeof(installed));
                pkg2zip_set_progress_callback(nullptr);
                g_pkg2zipProgressFn = InstallDispatchProgressFn();
                g_pkg2zipInstallPath.clear();
#if PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
                diagnostics::log(std::string("[InstallDispatcher] unpack returned ") + std::to_string(ur));
#endif
                if (ur != 0) {
                    const char* err = pkg2zip_last_error();
                    setError(err && err[0] ? err : ::psvitaalive::L(::psvitaalive::TextId::InstMsgInstallationFailed));
                    diagnostics::log(std::string("[InstallDispatcher] Adrenaline PKG unpack failed: ") + lastError_);
                    return InstallDispatchResult::InstallFailed;
                }
                lastLiveAreaOk_ = false;
                lastTitleId_.clear();
                lastInstallPath_ = installed[0] ? installed : std::string(AppSettings::toString(directStorage)) + "pspemu";
                if (onProgress) {
                    InstallDispatchProgress p;
                    p.stage = InstallDispatchProgress::Completed;
                    p.current = 1;
                    p.total = 1;
                    p.message = "Installed to Adrenaline (pspemu)";
                    onProgress(p);
                }
                diagnostics::log(std::string("[InstallDispatcher] Adrenaline PKG unpack OK path=") + lastInstallPath_);
                return InstallDispatchResult::Ok;
            }
            if (isPspPsx == 0) {
                diagnostics::log("[InstallDispatcher] Vita (or non-PSP) PKG — ignoring Adrenaline target, using LiveArea/promoter");
            } else {
                diagnostics::log("[InstallDispatcher] PKG probe failed — falling back to LiveArea/promoter path");
            }
        }
        VitaInstaller installer;
        auto progressBridge = [&](const VitaInstallProgress& ip) {
            if (!onProgress) return;
            InstallDispatchProgress p;
            p.current = ip.current;
            p.total = ip.total;
            switch (ip.stage) {
                case VitaInstallProgress::Preparing: p.stage = InstallDispatchProgress::Detecting; break;
                case VitaInstallProgress::Promoting: p.stage = InstallDispatchProgress::Promoting; break;
                case VitaInstallProgress::Done: p.stage = InstallDispatchProgress::Completed; break;
                case VitaInstallProgress::Error: p.stage = InstallDispatchProgress::Error; break;
                default: p.stage = InstallDispatchProgress::Installing; break;
            }
            p.message = ip.message;
            onProgress(p);
        };
        const VitaInstallResult result = rifPath.empty()
            ? installer.installPkg(path, progressBridge, shouldCancel, true)
            : installer.installPkgWithRif(path, rifPath, progressBridge, shouldCancel, true);
        // PKG path: Promoter may create LiveArea entry; we do not always know TITLE_ID.
        lastInstallPath_ = "LiveArea (PKG via Promoter)";
        lastLiveAreaOk_ = (result == VitaInstallResult::Ok);
        if (result == VitaInstallResult::Ok) {
            diagnostics::log("[InstallDispatcher] PKG OK (promoter)");
            if (onProgress) {
                InstallDispatchProgress p;
                p.stage = InstallDispatchProgress::Completed;
                p.current = 1;
                p.total = 1;
                p.message = "PKG installed";
                onProgress(p);
            }
            return InstallDispatchResult::Ok;
        }
        if (result == VitaInstallResult::Cancelled) {
            setError(installer.lastError());
            return InstallDispatchResult::Cancelled;
        }
        setError(installer.lastError());
        return InstallDispatchResult::InstallFailed;
    }

    if (extractZip || detected.format == FileFormat::Zip || ext == "zip") {
        // Typed Game Files/Data Files with a ZIP destination never enter the
        // VPK promoter path, even when ZIP magic looks like VPK. For all other
        // link types, keep the original detection and dispatch precedence.
        // VPKs are ZIP containers. If the download lost the .vpk extension (or
        // magic detection only saw ZIP), try HomebrewInstaller when the user did
        // not supply an explicit extract path. This fallback is preserved
        // only for non-Game/Data links, whose missing destination was rejected above.
        if (zipDestination.empty()) {
            diagnostics::log("[InstallDispatcher] ZIP without destination — trying as VPK (ZIP-backed homebrew)");
            HomebrewInstaller installer;
            const InstallResult result = installer.installVpk(
                path,
                [&](const InstallProgress& ip) {
                    if (!onProgress) return;
                    InstallDispatchProgress p;
                    p.current = ip.bytesWritten;
                    p.total = ip.bytesTotal;
                    switch (ip.stage) {
                        case InstallProgress::Preparing: p.stage = InstallDispatchProgress::Detecting; break;
                        case InstallProgress::Extracting: p.stage = InstallDispatchProgress::Extracting; break;
                        case InstallProgress::Promoting: p.stage = InstallDispatchProgress::Promoting; break;
                        case InstallProgress::Cleaning: p.stage = InstallDispatchProgress::Cleaning; break;
                        case InstallProgress::Done: p.stage = InstallDispatchProgress::Completed; break;
                        default: p.stage = InstallDispatchProgress::Error; break;
                    }
                    p.message = ip.message;
                    onProgress(p);
                },
                shouldCancel,
                true,
                segmentedZip
            );
            lastTitleId_ = installer.lastTitleId();
            lastInstallPath_ = installer.lastInstallPath();
            lastLiveAreaOk_ = installer.lastLiveAreaOk();
            if (result == InstallResult::Ok) {
                diagnostics::log(std::string("[InstallDispatcher] ZIP-as-VPK OK titleId=") + lastTitleId_);
                if (onProgress) {
                    InstallDispatchProgress p;
                    p.stage = InstallDispatchProgress::Completed;
                    p.current = 1;
                    p.total = 1;
                    p.message = "VPK installed";
                    onProgress(p);
                }
                return InstallDispatchResult::Ok;
            }
            if (result == InstallResult::Cancelled) {
                setError(installer.lastError());
                return InstallDispatchResult::Cancelled;
            }
            // Not a valid VPK layout — report clearly instead of the old
            // "ZIP destination is required" message that hid the real problem.
            setError(installer.lastError().empty()
                ? "ZIP file is not a VPK and no extract path was provided"
                : (std::string("Not a VPK / install failed: ") + installer.lastError()));
            return result == InstallResult::NotVpk
                ? InstallDispatchResult::InvalidArchive
                : InstallDispatchResult::InstallFailed;
        }
        ZipExtractor extractor;
        const ZipResult result = extractor.extract(
            path, zipDestination,
            [&](const ZipProgress& zp) {
                if (!onProgress) return;
                InstallDispatchProgress p;
                p.stage = InstallDispatchProgress::Extracting;
                p.current = zp.bytesWritten;
                p.total = zp.bytesTotal;
                // PR #75: progress by completed entries even when thousands
                // of tiny files barely move the byte-based progress bar.
                p.message = "ZIP files: " + std::to_string(zp.entriesDone) +
                    "/" + std::to_string(zp.entriesTotal);
                onProgress(p);
            },
            shouldCancel,
            segmentedZip
        );
        lastInstallPath_ = zipDestination;
        lastLiveAreaOk_ = false; // ZIP extract is not a LiveArea promote
        if (result == ZipResult::Cancelled) { setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgExtractCancelled)); return InstallDispatchResult::Cancelled; }
        if (result != ZipResult::Ok) {
            setError(extractor.lastError());
            return (result == ZipResult::InvalidEntry || result == ZipResult::UnsafePath)
                ? InstallDispatchResult::InvalidArchive
                : InstallDispatchResult::InstallFailed;
        }
        lastZipUsedStagedMoves_ = extractor.usedStagedMoves();
        diagnostics::log(std::string("[InstallDispatcher] ZIP extracted to ") + zipDestination +
                         (lastZipUsedStagedMoves_ ? " [moved deep folders; runtime readability unverified]" : ""));
        if (onProgress) {
            InstallDispatchProgress p;
            p.stage = InstallDispatchProgress::Completed;
            p.current = 1;
            p.total = 1;
            p.message = lastZipUsedStagedMoves_
                ? "ZIP directory branches moved; deep files may not be readable" : "ZIP extracted";
            onProgress(p);
        }
        return InstallDispatchResult::Ok;
    }

    if (detected.format == FileFormat::Pbp) {
        if (!ensurePspStorage()) return InstallDispatchResult::IoError;
        PspInstaller psp;
        psp.setStorage(directStorage);
        const PspInstallResult pr = psp.installPbp(path,
            [&](const PspInstallProgress& pp) {
                if (!onProgress) return;
                InstallDispatchProgress p;
                p.stage = InstallDispatchProgress::Installing;
                p.current = pp.current; p.total = pp.total;
                p.message = pp.message.empty() ? "Installing PBP" : pp.message;
                p.installPath = pp.installPath;
                onProgress(p);
            }, shouldCancel);
        lastInstallPath_ = psp.lastInstallPath(); lastLiveAreaOk_ = false;
        if (pr == PspInstallResult::Cancelled) { setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgExtractCancelled)); return InstallDispatchResult::Cancelled; }
        if (pr != PspInstallResult::Ok) { setError(psp.lastError()); return InstallDispatchResult::InstallFailed; }
        if (onProgress) {
            InstallDispatchProgress p; p.stage = InstallDispatchProgress::Completed; p.current=1; p.total=1;
            p.message = "PBP copied to pspemu"; onProgress(p);
        }
        return InstallDispatchResult::Ok;
    }
    if (detected.format == FileFormat::Iso || detected.format == FileFormat::Cso) {
        if (!ensurePspStorage()) return InstallDispatchResult::IoError;
        PspInstaller psp;
        psp.setStorage(directStorage);
        const PspInstallResult pr = psp.installIsoCso(path,
            [&](const PspInstallProgress& pp) {
                if (!onProgress) return;
                InstallDispatchProgress p;
                p.stage = InstallDispatchProgress::Installing;
                p.current = pp.current; p.total = pp.total;
                p.message = pp.message.empty() ? "Installing ISO/CSO" : pp.message;
                p.installPath = pp.installPath;
                onProgress(p);
            }, shouldCancel);
        lastInstallPath_ = psp.lastInstallPath(); lastLiveAreaOk_ = false;
        if (pr == PspInstallResult::Cancelled) { setError(::psvitaalive::L(::psvitaalive::TextId::InstMsgExtractCancelled)); return InstallDispatchResult::Cancelled; }
        if (pr != PspInstallResult::Ok) { setError(psp.lastError()); return InstallDispatchResult::InstallFailed; }
        if (onProgress) {
            InstallDispatchProgress p; p.stage = InstallDispatchProgress::Completed; p.current=1; p.total=1;
            p.message = "ISO/CSO ready for Adrenaline"; onProgress(p);
        }
        return InstallDispatchResult::Ok;
    }
    setError(std::string(::psvitaalive::L(::psvitaalive::TextId::InstMsgUnsupportedFormat)) + ": " + toString(detected.format));
    return InstallDispatchResult::UnsupportedFormat;
}

} // namespace psvitaalive
