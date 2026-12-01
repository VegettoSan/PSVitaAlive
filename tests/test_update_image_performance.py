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
worker = section(image, "int ImageCache::workerMain()", "\\n} // namespace")
assert worker.index("markReady(job.path,&normalized)") < worker.index("pruneSupersededVersions(job.path);",worker.index("markReady(job.path,&normalized)"))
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
assert "if(!queuePathAllowed(path))" in request
assert "queuePathAllowed(path)" in take
assert "queuePathAllowed(p)" in publish
assert "queuePathAllowed(p)" in section(image, "bool ImageCache::serviceDecodedIcon()", "bool ImageCache::isReady(")
policy = section(image, "void ImageCache::setQueueImagePolicy(", "int ImageCache::workerMain()")
assert "allowScreenshots=allowScreenshots&&!pauseNetwork" in policy
assert "allowQueueScreenshots_&&!allowScreenshots" in policy
assert "decodedPath_.clear();decodedIcon_={};" in policy
assert "cancelRequested_=true" in policy
assert "queuePathAllowed(candidate.path)" in worker and "!queuePathAllowed(job.path)" in worker
assert "queueScreenshotTransferAllowed" in main and "queueScreenshotTransferAllowed" in prepare
assert "queueScreenshotUploadAfterUs_" in prepare and "350000ULL" in prepare
assert "queue_.push_back({full,path,0})" in request
assert "gallery_.resident(count,queueProtected_,imageNowUs)" in ui
print("Queue transfer screenshot admission and heavy-phase protection checks passed.")
