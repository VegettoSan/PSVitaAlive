"""Regression checks for event-driven scanning and bounded FIFO image work."""
from pathlib import Path

root = Path("Client PSVitaAlive/source")
ui = (root / "ui/full_catalog_screen.cpp").read_text(encoding="utf-8")
image = (root / "ui/image_cache.cpp").read_text(encoding="utf-8")
main = (root / "main.cpp").read_text(encoding="utf-8")

def section(source, start, end):
    return source.split(start, 1)[1].split(end, 1)[0]

scan = section(ui, "void FullCatalogScreen::advanceUpdateScan()", "void FullCatalogScreen::drawUpdateChip()")
assert "if(!updateScanDirty_)return;" in scan
assert "resetUpdateScan(false)" not in scan
assert "now+60000000ULL" not in scan
assert "updateScanDirty_=false;updateScanActive_=false;updateScanAfterUs_=0" in scan
assert "updateInstalledIds_.clear()" not in scan
invalidate = section(ui, "void FullCatalogScreen::invalidateInstallStatus(", "namespace {")
assert "resetUpdateScan(false)" in invalidate
assert "installProbeCache().erase" in invalidate
probe = section(ui, "LocalInstallInfo FullCatalogScreen::queryLocalInstall(", "void FullCatalogScreen::refreshVisibleQueueInstallStatus()")
assert "if(gAsyncInstallProbe.thread>=0 || queueProtected_)return unknown;" in probe
assert "updateScanDirReady_ && !updateInstalledIds_.count(tid)" in probe
assert "kPositiveTtlMs" not in probe and "kNegativeTtlMs" not in probe
request = section(image, "std::string ImageCache::request(", "std::string ImageCache::historyIconPath(")
assert "queue_.push_back({full,path,0})" in request
assert "queue_.insert(queue_.begin()" not in request and "queue_.pop_back()" not in request
history = section(image, "std::string ImageCache::requestHistoryIcon(", "void ImageCache::preload(")
assert 'queue_.push_back({"",path,0,false})' in history
prepare = section(ui, "bool FullCatalogScreen::prepareImageTexture(", "int FullCatalogScreen::detailScreenshotContentOffset(")
assert "takeDecodedIcon" in prepare
assert "vita2d_load_PNG_file" not in prepare and "vita2d_load_JPEG_file" not in prepare
assert "SCREENSHOT_IMAGE_MAX_DIM" in section(image, "bool ImageCache::serviceDecodedIcon()", "bool ImageCache::isReady(")
assert "r!=HttpResult::Ok&&!http.lastSourceUnavailable()" in image
assert '[UiPerf] phase=' in main
# Keep icons at 128; version only the screenshot cache hash so existing 256px
# captures are refreshed on demand, without changing app/history icon keys.
assert "APP_IMAGE_MAX_DIM=128u,SCREENSHOT_IMAGE_MAX_DIM=384u" in image
cache_path = section(image, "std::string ImageCache::makePath(", "std::string ImageCache::pathFor(")
assert 'fnv1a(imageNs=="shot"?' in cache_path
assert 'clean+"#psva_normalized_max="+std::to_string(SCREENSHOT_IMAGE_MAX_DIM):clean' in cache_path
assert cache_path.count("+contentHash+extensionOf(clean)") == 2
assert 'tagged.resourceKey+"_"+contentHash' in cache_path
assert "pruneSupersededVersions(job.path)" in image
# Register visible demand before Ready and hand off the already-normalized
# pixels atomically. The GPU upload remains entirely on the UI thread.
take = section(image, "bool ImageCache::takeDecodedIcon(", "bool ImageCache::serviceDecodedIcon()")
assert "(!ready && !contains(pending_,path))" in take
assert "decodeWanted_.push_back(path)" in take
assert "||!imageCache_->isReady(path)" not in prepare
publish = section(image, "void ImageCache::markReady(", "void ImageCache::markFailed(")
assert "decodedPath_.empty()" in publish and "contains(decodeWanted_,p)" in publish
assert "decodedIcon_=std::move(*pixels)" in publish
assert publish.index("sceKernelLockMutex") < publish.index("decodedIcon_=std::move(*pixels)") < publish.index("sceKernelUnlockMutex")
worker = section(image, "int ImageCache::workerMain(unsigned index)", "\\n} // namespace")
assert worker.index("markReady(job.path,cancelledAfterNormalize?nullptr:&normalized)") < worker.index("pruneSupersededVersions(job.path);",worker.index("markReady(job.path,cancelledAfterNormalize?nullptr:&normalized)"))
assert "decoded.rgba=std::move(outPixels)" in image and "decoded.rgba[n*4+3]=255" in image
batch = section(ui, "void FullCatalogScreen::advanceUpdateBatch()", "void FullCatalogScreen::handleUpdateInput(")
assert "queueStorageContended()" not in batch
assert "!queueExternalReady()" in batch and "queueReport_" in batch
assert "queueGroup_(allItems_[index],links,it->kind)==1" in batch
assert "queue.submit(std::move(job),screen.queueExternalReady())" in main
assert "syncRecovery(queue.session())" in main
print("Event-driven update scan, FIFO image handoff, immediate update admission and 384px cache checks passed.")

# Protected transfer screenshots: every admission/decoding/publication boundary
# uses the shared namespace gate, and policy tightening clears pending results.
assert "if(!queuePathAllowed(path)" in request
assert "queuePathAllowed(path)" in take
assert "queuePathAllowed(p)" in publish
assert "queuePathAllowed(p)" in section(image, "bool ImageCache::serviceDecodedIcon()", "bool ImageCache::isReady(")
policy = section(image, "void ImageCache::setQueueImagePolicy(", "int ImageCache::workerMain(unsigned index)")
assert "allowScreenshots=allowScreenshots&&!pauseNetwork" in policy
assert "allowQueueScreenshots_&&!allowScreenshots" in policy
assert "decodedPath_.clear();decodedIcon_={};" in policy
assert "lane.cancelled=true" in policy
assert "queuePathAllowed(candidate.path)" in worker and "!queuePathAllowed(job.path)" in worker
assert "queueScreenshotTransferAllowed" in main and "queueScreenshotTransferAllowed" in prepare
assert "queueScreenshotUploadAfterUs_" in prepare and "350000ULL" in prepare
assert "queue_.push_back({full,path,0})" in request
assert "gallery_.resident(count,queueProtected_,imageNowUs)" in ui
print("Queue transfer screenshot admission and heavy-phase protection checks passed.")


# Visible normalized disk hits may progress while HTTP is blocked. The
# auxiliary worker never downloads, mutates files, or uploads GPU textures.
disk = section(image, "bool ImageCache::probeVisibleDiskCache()", "bool ImageCache::serviceDecodedIcon()")
assert 'contains(decodeWanted_,job.path)' in disk
assert 'queuePathAllowed(job.path)' in disk and 'queuePathAllowed(path)' in disk
assert disk.index("diskProbePath_=next->path") < disk.index("sceIoGetstat") < disk.index("diskProbePath_.clear()")
assert "candidate.path==diskProbePath_" in worker
assert "diskProbeTried=true" in disk and "diskChecked=!exists" in disk
assert "queue_.erase(job)" in disk and "ready_.push_back(path)" in disk
assert "serviceDecodedIcon() || probeVisibleDiskCache()" in disk
assert "downloadToFile" not in disk and "sceIoRemove" not in disk and "vita2d_" not in disk
assert "if(index==0 && diskWorkerThread_<0 && serviceDecodedIcon())continue;" in worker
shutdown = section(image, "void ImageCache::shutdown()", "bool ImageCache::contains(")
assert shutdown.index("sceKernelWaitThreadEnd(diskWorkerThread_") < shutdown.index("sceKernelDeleteMutex(mutex_")
decoded = section(image, "bool ImageCache::serviceDecodedIcon()", "bool ImageCache::isReady(")
assert decoded.rindex("decodedPath_.empty()") < decoded.index("decodeWanted_.erase")
assert "contains(ready_,path)" in decoded
# Archive spacing happens before the next transfer, not before publishing pixels.
assert "if(archiveImage)nextArchiveStartUs_=start+150000ULL" in worker
assert "sceKernelGetSystemTimeWide()+150000ULL" in worker
assert worker.index("unlock();",worker.index("const auto delay=nextArchiveStartUs_")) < worker.index("sceKernelDelayThread(static_cast<unsigned>",worker.index("const auto delay=nextArchiveStartUs_"))
# The second HTTP client never admits invisible work or retains a lane when a
# protected download, installer or keyboard changes the shared policy.
assert "!queueMode_&&!networkPaused_&&!bulkPreload_" in worker
assert "if(index!=0 && (!connected || candidate.url.empty() || !visible))return false;" in worker
assert "candidate.path==other.path" in worker and "candidate.path==pruningPath_" in worker
assert "candidate.highPriority&&eligible(candidate)" in worker
assert "if(highPriority)job.highPriority=true;" in request
assert "if(!diskOnly)job.diskOnly=false;" in request
assert "candidate.diskOnly || !queuePathAllowed(candidate.path)" in worker
assert "contains(decodeWanted_,other.path)" in worker and "activeArchive>=2" in worker
assert "(index!=0&&(queueMode_||bulkPreload_))" in worker
assert "i!=0 || pauseStarted" in policy
assert "lane.cancelled=true" in policy
assert worker.index("sceKernelLockMutex(normalizeMutex_") < worker.index("normalizeImageForVita(job.path") < worker.index("sceKernelUnlockMutex(normalizeMutex_", worker.index("normalizeImageForVita(job.path"))
assert shutdown.index("sceKernelWaitThreadEnd(handle") < shutdown.index("sceKernelDeleteMutex(normalizeMutex_")
print("Independent visible cache reads, single upload buffer and Archive spacing checks passed.")
# Valid, already-sized PNG icons keep their original bytes; fallback still
# downsizes larger PNGs and converts JPEGs for the existing disk reader.
png = section(image, "bool normalizePngForVita(", "struct JpegError")
fast = section(png, "if(maxDim==APP_IMAGE_MAX_DIM", "if(maxDim>0&&")
assert "srcW<=maxDim && srcH<=maxDim" in fast
assert "sourceBytes>0 && sourceBytes<=MAX_READY_ICON_PNG_BYTES" in fast
assert png.index("png_image_finish_read") < png.index(fast)
assert "decoded.rgba=std::move(pixels)" in fast and "return true;" in fast
assert "png_image_write_to_file" not in fast and "sceIoRename" not in fast
assert png.index("return true;") < png.index("png_image_write_to_file")
assert "normalizePngForVita(path,maxDim,sourceBytes,decoded)" in image
assert "normalizeJpegForVita(path,maxDim,decoded)" in image
print("Ready PNG icon passthrough, size guards and normalization fallback checked.")

# Recheck the current phase after waiting for the single decode budget.
before_normalize = section(worker, "if(normalizeMutex_>=0)sceKernelLockMutex", "uint64_t sourceBytes=0;")
assert "if(shouldCancel())" in before_normalize and "sceIoRemove(job.path.c_str())" in before_normalize
assert 'prepareOne(visibleScreenshots.front(),"shot",true)' in ui
assert "imageCache_->request(url,ns,highPriority,diskOnly)" in prepare
assert "beginCatalogLoadMeasurement" in ui and "screen.beginCatalogLoadMeasurement();" in main
assert "[CatalogOpen]" in ui
