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
print("Event-driven update scan and FIFO/worker image regression checks passed.")
