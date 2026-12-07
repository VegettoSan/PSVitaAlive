"""Community sprite, localization and input wiring regression guards."""
from pathlib import Path
import re
root = Path("Client PSVitaAlive")
coords = (root / "include/ui/skin_atlas_coords.hpp").read_text(encoding="utf-8")
gen = (root / "tools/build_skin_assets.py").read_text(encoding="utf-8")
src = (root / "source/ui/full_catalog_screen.cpp").read_text(encoding="utf-8")
net = (root / "source/network/community_preview.cpp").read_text(encoding="utf-8")
controls = coords.split("namespace controls_atlas {",1)[1]
assert "width = 256, height = 256" in controls
for name in ("star","star_outline","comment","reply","send","edit","chevron"):
    symbol = "icon_community_" + name
    assert re.search(r"constexpr Sprite "+symbol+r" = \{", controls)
    assert "I('"+symbol+"'," in gen
    if name not in {"send", "edit"}:
        assert symbol in src
screen = src.split("void FullCatalogScreen::drawCommunity(){",1)[1].split("void FullCatalogScreen::drawDetailPanel(",1)[0]
for value in ("ctrl_circle_classic","ctrl_triangle_classic","skin::action","drawImage(communityIcon_", "icon_package","Atlas::Controls","COMM_VOTES"):
    assert value in screen, value
assert '"O Back"' not in screen
assert "communityTouchMoved_" in src
assert 'markKeep(communityIcon_,"app")' in src
assert 'expected405=' in net
assert "COMM_STATUS_TLS" in net
keys=set(re.findall(r'\bCOMM_[A-Z_]+\b', screen+net))
keys.update(("COMM_DETAIL_HINT","COMM_HEADER_HINT","COMM_DRAFT"))
keys.update(re.findall(r"\bCOMM_(?:DRAFT|STICKER)_[A-Z_]+\b", src))
for language in ("en","es","fr","de","it","pt-BR","pt-PT","ru"):
    data = (root / "assets/lang" / (language+".lang")).read_text(encoding="utf-8")
    for key in keys:
        assert len(re.findall(r"^"+key+r"=.+$", data, re.M))==1,(language,key)
print("Community UI sprites, shared image and localized controls validated")

# Community navigation must stay isolated from global catalog shoulder shortcuts.
modal = src.split("void FullCatalogScreen::handleCommunityInput(",1)[1].split("void FullCatalogScreen::handleCommunityTouch(",1)[0]
assert "shoulders==SCE_CTRL_LTRIGGER)selectCommunityTab(false)" in modal
assert "shoulders==SCE_CTRL_RTRIGGER)selectCommunityTab(true)" in modal
tabs = src.split("void FullCatalogScreen::selectCommunityTab(",1)[1].split("void FullCatalogScreen::refreshCommunityView(",1)[0]
assert "resetCommunityComments" not in tabs and "reloadCommunityPage" not in tabs
assert "communityPageRequested_" not in tabs and "communityScroll_" not in tabs
assert "resetCommunityComments()" not in modal
assert src.count("if(communityTab>=0){selectCommunityTab(communityTab==1);return;}")==2
assert "skin::control(shoulder" in screen and ",ctrl_l,\"COMM_COMMENTS\")" in screen and ",ctrl_r,\"COMM_RATINGS\")" in screen
header = src.split("void FullCatalogScreen::moveDetailFocus(",1)[1].split("void FullCatalogScreen::activateFocusedLink",1)[0]
assert "if(direction<0)communityRatings_=true;" in header
assert "else if(communityRatings_)communityRatings_=false;" in header
assert "else focusDetailLink(0);" in header and "focusDetailLink(count-1);" in header
assert "if(next<0){if(communityAvailable)focusComments();return;}" in header
assert "if(next<count){focusDetailLink(next);return;}" in header
assert "moveDetailScroll(1);" in header and "moveDetailScroll(direction);" in header
assert "enterLinkNavigation" not in src
assert "moveDetailFocus(-1);return;" in src and "moveDetailFocus(1);return;" in src
assert "else if(state_.linkNavigation)activateFocusedLink();" in src
assert "else if(gallery_.focused)openGalleryViewer();" in src
assert "communityRatings_=!communityRatings_" not in header
for language in ("en","es","fr","de","it","pt-BR","pt-PT","ru"):
    data = (root / "assets/lang" / (language+".lang")).read_text(encoding="utf-8")
    assert "COMM_HINT_NAV=L/R:" in data and "COMM_HEADER_HINT=↑ ↓" in data
print("Community vertical card and shoulder navigation wiring validated")

# The comment and response views use one measured card per post, and neither
# clips the list into the reply breadcrumb or repeats a selected-body preview.
assert "card.authorLines" in screen and "card.bodyLines" in screen
assert "communityBodyOffset_" not in src and "communityWrappedBody_" not in src
assert "COMM_REPLY_TO" in screen and "back();" in screen and "communityRootSnippet_" in screen
assert "vita2d_set_clip_rectangle(15,listTop,945,bottom)" in screen
assert "communityRootScroll_" in src and "moveCommunityCards" in src
assert "CURLOPT_CAINFO_BLOB" in net and "CURLOPT_SSL_VERIFYHOST,2L" in net
assert "CURLE_NOT_BUILT_IN" in net and "stageReady_" in net
print("Comment card scroll, direct reply context and protected staging path validated")


# The detail counter is the ordinary public aggregate. Finishing a stage POST,
# including leaving the modal while it ran, schedules a GET per selection.
tick = net.split("void CommunityPreview::tick(", 1)[1].split("void CommunityPreview::refresh(", 1)[0]
reconcile = tick.index("if(stagePost_&&active_==wanted_)")
assert tick.index("else if(active_==wanted_&&!sending_&&!fetchingComments_&&!stage_)") < reconcile
assert "attempted_=false;due_=now;" in tick[reconcile:tick.index("stagePost_=false;", reconcile)]
scheduler = tick[tick.index("if((legacyDetail||anonymousRatings)&&allowed&&!wanted_.empty()", reconcile):]
assert "!attempted_&&thread_<0" in scheduler
assert "publicStatsCache_.get(wanted_)" in scheduler
assert re.search(r"if\(saved\.valid\)\{[^}]*visible_=saved;[^}]*attempted_=true;\}\s*(?://[^\n]*\n\s*)?"
                 r"else if\(anonymousRatings\|\|now>=due_\)\{attempted_=true;start\(false\);\}", scheduler)
assert "publicStatsCache_.forget(wanted_);attempted_=false;due_=0;" in net
assert "summaryAllowed,canReadQueue,anonymousRatings" in src
assert "start(true)" not in scheduler and "submitStage" not in scheduler
assert "const auto s=community_.detailStatsFor(communityKey);" in src
assert "CommunityStats CommunityPreview::detailStatsFor" in net
assert "loadPublicStats&&!rankingSummary_" in tick
print("Stage POST refreshes the matching public detail counter without retrying writes")


# The independent account panel must not issue catalog stats requests or allow
# pairing to continue when the protected queue takes the screen.
account_tick = src.split("void FullCatalogScreen::tickCommunity(){", 1)[1]
account_tick = account_tick.split("const int i=selectedIndex();", 1)[0]
assert "if(communityAccountOnly_)" in account_tick
assert "community_.tick(\"\",true,false,receiptAllowed);" in account_tick
assert "!queueProtected_" in account_tick and "closeCommunity();" in account_tick
assert "currentTimeLabel()" not in src and "app0:ui/account-avatar.png" in src
print("Central account opens independently and yields to protected downloads")


# Opening arms one request only for a signed-out console. Start it after
# transport context is prepared and stop auto-arming after close or handoff.
account_open = src.split("void FullCatalogScreen::openCommunityAccount(bool fromComments){", 1)[1].split("void FullCatalogScreen::openCommunity(", 1)[0]
account_close = src.split("void FullCatalogScreen::closeCommunity(){", 1)[1].split("void FullCatalogScreen::tickCommunity(){", 1)[0]
assert "communityAccountAutoLink_=!community_.betaLinked();" in account_open
assert "communityAccountOnly_=communityAccountAutoLink_=communityAccountRefreshProfile_=false;" in account_close
assert account_tick.index("community_.tick(") < account_tick.index("community_.beginBetaLink()") < account_tick.index("community_.pollBetaLink()")
assert "communityAccountAutoLink_=false;" in account_tick
assert "if(wasLinked&&!community_.betaLinked())" in account_tick
assert "betaLogout()" not in src.split("void FullCatalogScreen::handleCommunityInput",1)[1]
account_action = src.split("void FullCatalogScreen::selectCommunityAccountAction(int choice){",1)[1].split("void FullCatalogScreen::openCommunity(",1)[0]
assert src.count("community_.betaLogout()") == 1
assert account_action.index("if(communityAccountConfirmRecovery_||communityAccountConfirmSignOut_)") < account_action.index("else if(!community_.betaLogout())")
assert account_action.count("communityAccountChoice_=0") >= 2
assert "if(!community_.busy())leaveCommunityAccount();" in account_action
logout = net.split("bool CommunityPreview::betaLogout(){",1)[1].split("bool CommunityPreview::requestBetaComments",1)[0]
assert "clear(betaSession_)" not in logout
assert 'betaJob_==BetaJob::signout' in net and 'code_==CURLE_OK&&http_==200' in net
begin_link = net.split("bool CommunityPreview::beginBetaLink(){", 1)[1].split("void CommunityPreview::pollBetaLink()", 1)[0]
assert "||betaBeginPending_||thread_>=0" in begin_link
print("Account QR code request starts once per visit with explicit retry")

account_draw = src.split("void FullCatalogScreen::drawCommunity(){", 1)[1].split('text(20,34,760,WHITE,1.28f', 1)[0]
assert 'site+"#vita="+code' in account_draw and "if(!code.empty())" in account_draw
assert "encodedCode!=code" in account_draw and "device_code" not in account_draw
assert "scale=6" in account_draw and "(n+8)*scale" in account_draw
assert 62+(352-(49+8)*6)//2+(49+8)*6 <= 414  # QR v8 fits including the quiet zone.
assert "COMM_ACCOUNT_WAIT_WEB" in account_draw and "if(waiting)progress(" in account_draw
print("Account QR changes only with the public display code")

# Publishing reuses the existing page until a successful replacement arrives.
beta_read = net.split("bool CommunityPreview::requestBetaComments(",1)[1].split("bool CommunityPreview::requestBetaStats",1)[0]
assert "if(!keepPage&&!retry)commentPage_={};" in beta_read
assert 'if(!keepPage)commentStatus_="COMM_STATUS_LOADING";' in beta_read
assert 'if(betaCommentRefresh_)betaMessage_=loaded?"COMM_COMMENT_PUBLISHED":"COMM_COMMENT_REFRESH_FAILED";' in net
assert "requestBetaComments(replies?communityReplyRoot_:communityAppId_," in src and "replies,communityCursor_,keepPage,false,communityPageTotal_)" in src
assert 'if(submittingComment&&community_.betaMessage()=="COMM_COMMENT_PUBLISHED")' in src
draft_action = src.split("void FullCatalogScreen::activateCommunityDraftAction(",1)[1].split(
    "void FullCatalogScreen::handleCommunityDraftInput(",1)[0]
draft_input = src.split("void FullCatalogScreen::handleCommunityDraftInput(",1)[1].split(
    "void FullCatalogScreen::resetCommunityComments(",1)[0]
keyboard_result = src.split("if(keyboard_.takeResult(result,accepted))",1)[1].split(
    "if(keyboard_.active())",1)[0]
assert src.count("community_.sendBetaComment(") == 1
assert "community_.sendBetaComment(communityCommentDraft_,communityReplyRoot_,communityDraftSticker_)" in draft_action
assert "queueProtected_||queueVisible_||installProgressActive_||community_.busy()" in draft_action
assert "previewCommunityDraft(std::move(result))" in keyboard_result and "sendBetaComment" not in keyboard_result
assert "if(choice==1){clearCommunityDraft();return;}" in draft_action
assert "else if(choice==0){editCommunityDraftText();return;}" in draft_action
assert "communityDraftConfirmExit_=!communityDraftConfirmExit_" in draft_input
assert "SCE_CTRL_START" not in draft_input
assert "COMM_DRAFT_UNSENT" in screen and "COMM_DRAFT_DISCARD" in screen
assert "const bool replying=!communityReplyRoot_.empty();" in screen
assert 'exit?(replying?"COMM_DRAFT_EXIT_REPLY":"COMM_DRAFT_EXIT"):"COMM_DRAFT_PREPARE"' in screen
assert 'replying?"COMM_DRAFT_SEND_REPLY":"COMM_DRAFT_SEND"' in screen
for lang in (root/"assets/lang").glob("*.lang"):
    translations = lang.read_text(encoding="utf-8")
    assert translations.count("COMM_DRAFT_SEND_REPLY=")==translations.count("COMM_DRAFT_EXIT_REPLY=")==1
es = (root/"assets/lang/es.lang").read_text(encoding="utf-8")
assert "COMM_DRAFT_SEND=Enviar comentario" in es and "COMM_DRAFT_SEND_REPLY=Enviar respuesta" in es
compose = src.split("void FullCatalogScreen::composeCommunityComment(){",1)[1].split(
    "void FullCatalogScreen::editCommunityDraftText(){",1)[0]
edit_draft = src.split("void FullCatalogScreen::editCommunityDraftText(){",1)[1].split(
    "void FullCatalogScreen::selectCommunityAccountAction",1)[0]
assert "previewCommunityDraft(communityCommentDraft_);" in compose and "keyboard_.open" not in compose
assert "keyboard_.open(communityCommentDraft_" in edit_draft
assert 'communityCommentDraft_.empty()&&communityDraftSticker_.empty()' in draft_input
assert '"COMM_DRAFT_ADD_CONTENT"' in screen and '"COMM_DRAFT_WRITE_TEXT"' in screen

print("Vita draft preview isolates Send from keyboard acceptance and confirms discard")
print("Vita comment posting keeps rendered cards until the new page is ready")

assert '"ux0:data/psvitaalive/psva-accounts-beta-v3.session"' in net
assert "betaRestoring_=true;" in net and "decode(record,stored)" in net and "sceKernelGetOpenPsId" not in net
assert "const bool wasLinked=community_.betaLinked()" in account_tick
assert "community_.loadBetaSession()" in account_tick
assert "betaActivityReceived_.valid" in net and "betaRestoring_=false" in net
assert "COMM_ACCOUNT_COMMENTS_PUBLISHED" in account_draw and "COMM_ACCOUNT_APPS_RATED" in account_draw
print("Vita keeps the beta-session candidate in the store data directory and checks it over authenticated HTTPS")

account_leave = src.split("void FullCatalogScreen::leaveCommunityAccount(){",1)[1].split("void FullCatalogScreen::composeCommunityComment",1)[0]
assert "communityResumeComments_" in account_leave and "communityCatalogKey(state_.catalog,catalogView()[i].id)==communityAppId_" in account_leave
assert "communityCommentAction_=-1;" in account_leave
assert "communityFeed_.valid&&communityFeed_.lastCursor==communityCursor_" in account_leave
assert "communityRatings_=communityResumeRatings_;" in account_leave
assert "if(action==0&&communityBetaMode_)composeCommunityComment();" in src
assert 'if(slot==0&&communityBetaMode_){communityCommentAction_=0;composeCommunityComment();}' in src
assert '"COMM_COMMENT_WRITE_REPLY":"COMM_COMMENT_WRITE"' in src
assert account_action.index("if(communityAccountConfirmRecovery_||communityAccountConfirmSignOut_)") < account_action.index("community_.rotateBetaRecovery()")
assert "community_.clearBetaRecovery()" in account_leave and "COMM_RECOVERY_REPLACE_INFO" in account_draw
print("Visible Vita compose and explicit one-time recovery-code confirmation are wired")

assert 'if(!encode(token,record))' in net and 'readBetaSession(betaSessionFile,check)' in net
assert 'recordEquals(check,record)' in net or 'check!=record' in net
assert 'sceIoSync("ux0:",0)' in net
assert 'if(pressed&SCE_CTRL_RIGHT){communityCommentAction_=first;return;}' in src
assert 'if((pressed&SCE_CTRL_UP)&&haveCards)' in src
assert 'if(row==communityRow_&&scroll==communityScroll_)' in src
assert 'if(loadMoreCommunityComments()||!page.next.empty())return;' in modal
assert 'if(!focus&&control.x==ctrl_cross_classic.x&&control.y==ctrl_cross_classic.y)' in src
assert 'communityCommentDate(row.createdAt)' in src and '650-dateWidth' in src

keyboard = Path("Client PSVitaAlive/source/ui/search_keyboard.cpp").read_text()
assert "kPreviewRows = 3" in keyboard and "touchPreview_" in keyboard
assert "A::Newline" in keyboard and "multiline&&!confidential" in keyboard
assert "previewOffset_=std::min(previewLimit_,previewOffset_+1)" in keyboard
assert "community_cards::wrap" in keyboard and "vita2d_enable_clipping()" in keyboard
assert "if(nextRow==communityRow_)return;" in src

assert "COMM_UI_PAGE" not in screen and "COMM_PAGE_NEXT" not in screen
assert "if(drag>0&&communityScroll_+visible>=communityCardsHeight_)loadMoreCommunityComments();" in src
assert "std::lower_bound(communityCards_.begin()" in screen
assert "communityRenderScroll_=animate" in screen and "if(communityTouchOnCards_&&communityTouch_)" in screen
assert "const auto tray=lerpColorU(BG,SURFACE" in screen
assert 'action(796,497,152,40,false,ctrl_circle_classic,"COMM_BACK","O")' in screen

thread_entry = src.split("void FullCatalogScreen::activateCommunityComment(){", 1)[1].split("void FullCatalogScreen::openCommunityAccount", 1)[0]
assert "canOpenCommunityThread(page,communityRow_,!communityReplyRoot_.empty()," in thread_entry
assert "!queueProtected_&&communityBetaMode_))return;" in thread_entry
thread_gate = src.split("static bool canOpenCommunityThread(",1)[1].split("void FullCatalogScreen::activateCommunityComment",1)[0]
assert "!replies&&page.valid&&row>=0&&static_cast<unsigned>(row)<page.size" in thread_gate
assert "page.items[row].replies||allowEmptyThread" in thread_gate
assert "betaLinked" not in thread_gate
assert "communityGuestPageSize(candidate,passiveCommentJob_)" in net
assert "if(row.replies||(!replies&&communityBetaMode_&&!queueProtected_))" in src
assert "if(pressed&SCE_CTRL_CROSS)activateCommunityComment();" in modal
assert "const bool selectingCard=queueProtected_||communityCommentAction_<0;" in screen
assert "const bool threadHintAvailable=canSelectComment&&!readPaused&&selectingCard" in screen
assert "canOpenCommunityThread(page,communityRow_,replies," in screen
assert "if(selected&&threadHintAvailable)" in screen
assert 'L("COMM_VIEW_REPLIES")' in screen
assert "const int pillY=y+card.height-threadPillInset-threadPillHeight;" in screen
assert "const int pillX=x+width-threadPillInset-pillW;" in screen
assert "card.height+=threadRoom(" in src
assert "const auto threadHint=" not in screen
for lang in (root/"assets/lang").glob("*.lang"):
    assert lang.read_text(encoding="utf-8").count("COMM_VIEW_REPLIES=")==1
    assert lang.read_text(encoding="utf-8").count("COMM_SIGN_IN_TO_REPLY=")==1
assert "COMM_VIEW_REPLIES=Ver respuestas" in (root/"assets/lang/es.lang").read_text(encoding="utf-8")
print("The selected Vita card exposes X at its lower right only when the thread can open")

save_session = net.split("bool saveBetaSession(", 1)[1].split("struct Buffer", 1)[0]
assert "sceIoOpen(betaSessionTemp,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0777)" in save_session
assert save_session.index("sceIoSyncByFd(fd,0)") < save_session.index("sceIoClose(fd)")
assert "if(fileSync<0)" in save_session and "if(volumeSync<0)" in save_session
assert save_session.index("sceIoRename(betaSessionTemp,betaSessionFile)") < save_session.index("readBetaSession(betaSessionFile,check)")
print("Vita session flushes the temporary file directly and verifies the final path")


# Only the explicit beta action writes ratings. The public modal remains read-only.
beta_vote = modal.split("if(communityBetaMode_){\n        if(pressed&(SCE_CTRL_UP|SCE_CTRL_DOWN))", 1)[1]
assert "pressed&SCE_CTRL_CROSS" in beta_vote and "sendBetaRating(communityStars_)" in beta_vote
assert "SCE_CTRL_SQUARE" not in beta_vote and "std::clamp(communityStars_" in beta_vote
assert 'voting?"COMM_RATING_SENDING":"COMM_RATING_ACTION"' in screen
assert 'if(!community_.betaLinked())openCommunityAccount(true);' in beta_vote
assert 'communityAverage(row.rating)' in screen and 'communityAverage(communityStars_/2.0)' in screen
assert 'communityAverage(s.average)+" / 5"' not in screen
assert "const unsigned value=s.histogram[4-i];" in screen and "std::to_string(5-i)" in screen
assert "s.halfHistogram[" not in screen and "if(filled==1)" in screen
assert 'COMM_RATING_ADJUST=Elige tu valoración' in (root / 'assets/lang/es.lang').read_text(encoding='utf-8')
assert 'betaRatingRefresh_||(loadPublicStats&&!rankingSummary_&&((betaStatsId_!=wanted_||!betaStats_.valid)&&!betaDetailStatsAttempted_)' in tick
assert 'if(requestBetaStats(betaRatingRefresh_))return;' in tick
assert ' betaRatingRefresh_=http_==200&&code_==CURLE_OK&&!received_.valid;' in net
assert 'betaMessage_="COMM_RATING_SENDING";' in net
print("Private Vita ratings submit with Cross, use half-stars and refresh the matching detail")


# Listening to the download queue and viewing a cached page are independent.
queue_open = src.split("void FullCatalogScreen::openCommunity(bool ratings){",1)[1].split("void FullCatalogScreen::closeCommunity()",1)[0]
assert "queueProtected_" not in queue_open and "if(queueVisible_||installProgressActive_" in queue_open
queue_poll = src.split("void FullCatalogScreen::tickCommunity(){",1)[1].split("void FullCatalogScreen::handleCommunityInput",1)[0]
assert "if(communityVisible_&&(queueVisible_||installProgressActive_" in queue_poll
assert "const bool allowed=selected&&!queueProtected_&&!queueVisible_" in queue_poll
assert ("community_.tick(id,allowed,!communityNoticeView_,receiptAllowed||queuedReceiptAllowed,"
        "summaryAllowed,canReadQueue,anonymousRatings);") in re.sub(r"\s+", "", queue_poll)
assert "snapshotAllowed=CommunityPreview::accountBetaAvailable()&&receiptAllowed&&!queueVisible_" in queue_poll
assert "automaticCatalogSnapshotReady()" in queue_poll
assert "catalogRanking_?!allowCatalogRanking" in net
assert "prefetchCatalogStats" not in queue_poll and "catalogPrefetch_" not in net
assert "rankingRetryAt_=catalogFactsNow_+60000000ULL" in net
assert "if(candidate){catalogFacts_.remember(active_,visible_,now)" in net
assert "row->second.downloads=std::max(row->second.downloads,*betaDownloadReply_)" in net
assert "(betaRatingRefresh_||vote)&&received_.votes" in net
assert "row->second={score,received_.votes,std::max(row->second.downloads,received_.downloads)," in net
assert "if(queueProtected_&&communityVisible_&&!canReadQueue&&!community_.comments().valid)" in queue_poll
assert "else if(communityRatings_&&!communityStageStatsRequested_)" in queue_poll
assert 'submittingComment&&community_.betaMessage()=="COMM_COMMENT_PUBLISHED"' in queue_poll
root_reuse = src.split("bool FullCatalogScreen::canReuseCommunityRoot()const{",1)[1].split("void FullCatalogScreen::invalidateCommunityRoot()",1)[0]
assert "communityCachedPage_.valid" in root_reuse and "communityCachedAppId_==communityAppId_" in root_reuse
assert "communityCachedBeta_==communityPageAuthenticated_" in root_reuse
assert "community_.betaLinked()" in root_reuse and "communityCachedSessionRevision_==community_.betaSessionRevision()" in root_reuse
assert "community_.restoreComments(communityCachedPage_);" in queue_open
assert "communityPageRequested_=communityCachedThisPage_=true;" in queue_open
assert "communityStageStatsRequested_=communityPageAuthenticated_&&community_.betaStatsFor(key).valid;" in queue_open
refresh = src.split("void FullCatalogScreen::refreshCommunityView(){",1)[1].split("bool FullCatalogScreen::loadMoreCommunityComments",1)[0]
assert "invalidateCommunityRoot();" in refresh and "requestBetaStats(true)" in refresh
write = src.split("if(community_.sendBetaComment(communityCommentDraft_",1)[1].split("communityDraftPreview_",1)[0]
assert "invalidateCommunityRoot();" in write
assert "communityCachedSessionRevision_!=community_.betaSessionRevision()" in queue_poll
assert 'community_.commentStatus()=="COMM_PAGE_LIVE"' in queue_poll
assert "if(betaStatsId_==active_&&betaStats_.valid)" in net
assert "betaStats_.downloads=std::max(betaStats_.downloads,*betaDownloadReply_)" in net
assert "return; // No account actions, composition, writes or pagination during download." in src
assert 'queueStatus_.state==I::Downloading&&queueStatus_.stage=="Downloading"' in src
assert "queuePauseTransition_&&!queueGlobalPaused_" in src
assert "!queueVisible_&&!gProtectionActive&&!installProgressActive_" in src
assert "allowPassiveComments&&fetchingComments_&&!stage_&&!sending_&&betaJob_==BetaJob::none" in net
queue_read = queue_poll.split("if(canReadQueue&&!communityRatings_){",1)[1].split("if(!allowed||!communityVisible_)return;",1)[0]
assert "community_.requestComments(" in queue_read and "community_.requestBeta" not in queue_read
assert "communityQueueReadAfter_=now+2000000ULL" in queue_read
assert "if(!keepPage)commentPage_={};" in net and "replies,communityCursor_,false,true);" in queue_read
print("Background game transfers allow only bounded anonymous comment reads")

assert "betaDownloadTrialEnable_(community_.betaLinked())" in queue_poll
assert "receiptAllowed=!queueProtected_" in queue_poll
assert "sendBetaDownloadTrial(event.eventId,event.appId)" in queue_poll
assert "betaDownloadCountFor(communityAppId_)" in screen
assert "(receiptAllowed||queuedReceiptAllowed)&&community_.betaLinked()&&betaDownloadTrialPeek_" in queue_poll
installer=(root / "source/installer/install_controller.cpp").read_text(encoding="utf-8")
assert "queue::completedCommunityDownloadGeneration(*job)" in installer
assert "queuedCommunityTransferGeneration_.store(job->betaDownloadGeneration" in installer
assert 'queueStatus_.state==InstallPhase::Downloading&&queueStatus_.stage=="Downloading"' in queue_poll
print("Release capture emits once per successful app group and yields to installation")

assert "dragon-ball-tap-battle" not in queue_poll + queue_open + screen
assert 'text(96,107,400,WHITE,1.30f,communityName_);' in screen
assert 'SCE_CTRL_SELECT' not in modal and 'SCE_CTRL_START' not in modal and 'sendTest()' not in modal
assert 'COMM_STAGE_LABEL' not in screen and 'COMM_BETA_PRIVATE' not in screen and 'COMM_PREVIEW' not in screen
assert 'COMM_SIGN_IN_TO_COMMENT' in screen and 'COMM_SIGN_IN_TO_RATE' in screen
assert 'else if(!communityRatings_&&!communityPageRequested_)' in queue_poll
assert 'community_.requestComments(replies?communityReplyRoot_:communityAppId_,' in queue_poll
assert 'if(communityPageAuthenticated_!=authenticated)' in queue_poll
assert 'CommunityPreview::accountPortalUrl()' in account_draw
print("Any Homebrew can browse signed out and use the account only for participation")

community_input=src.split("if(communityVisible_){\n        const uint32_t held=",1)[1].split("if(spaceWarningMode()",1)[0]
assert "leftStickNavMask(controllerPad)" in community_input
assert "controllerPad.buttons&NAV_DIRECTION_MASK" in community_input
assert "DIRECTION_REPEAT_DELAY_US" in community_input and "DIRECTION_REPEAT_INTERVAL_US" in community_input
assert "handleCommunityInput((framePressed&~NAV_DIRECTION_MASK)|direct|repeat);" in community_input
print("The left stick and D-pad share Community navigation without repeating confirmation buttons")

assert modal.count("pressed&SCE_CTRL_TRIANGLE")==1
assert "if(pressed&SCE_CTRL_TRIANGLE){refreshCommunityView();return;}" in modal
assert "stepCommunityPage(1);return;" not in modal
assert screen.count("refreshHint();back();")==2 and "if(reading)refreshHint();" in screen and "COMM_REFRESH_HINT" in screen
assert ',"COMM_REFRESH","' not in screen
assert "arrow(644" not in screen
print("Both tabs refresh with Triangle; comments continue without page arrows")

# Updates use the same fade and input suppression as the Download Manager.
update_panel = src.split('void FullCatalogScreen::openUpdateCenter()', 1)[1].split('void FullCatalogScreen::moveUpdateFocus', 1)[0]
assert update_panel.count('beginPanelReveal();') == 2
assert 'if(updateCenterVisible_) {drawQueueScreen(true);return;}' in src
print('Pending Updates entrance and exit use shared panel transition')

assert "takeBetaCommentCheck(communityAppId_,communityReplyRoot_)" in src
assert 'message=="COMM_COMMENT_REFRESH"||message=="COMM_COMMENT_CHECKING"' in src
assert 'betaCommentCheckPending_=!betaPosted_;' in net
assert 'loaded?"COMM_COMMENT_CHECKED":"COMM_COMMENT_NOT_CONFIRMED"' in net
print("Unconfirmed comment refreshes the correct list without replaying the POST")

assert "box(12,374,936,52,communityFocus_==1);" in screen
assert "box(12,440,936,48,false);" in screen
assert "ctrl_cross_classic,title,title" in screen
print("Rating stars are the only focused control; X remains a direct shortcut")

assert 'panelHeader("COMM_TITLE",236)' in screen
assert 'headerTab(commentsX,!communityRatings_' in screen
assert 'headerTab(ratingsX,communityRatings_' in screen
assert 'community_cards::hitTab(x,y)' in src
assert 'kStickerCommentSize=150' in src
print("Community tabs share header rendering and touch bounds; comment stickers are enlarged")

comment_retry = net.split("void CommunityPreview::retryCommentRead",1)[1].split("void CommunityPreview::clearComments",1)[0]
assert "commentReadRetry_.ready(now)" in comment_retry
assert "requestBetaComments(commentTarget_,commentReplies_,commentCursor_,false,true,commentJobTotal_)" in comment_retry
assert "requestComments(commentTarget_,commentReplies_,commentCursor_,false,false,true,commentJobTotal_)" in comment_retry
assert "launchBeta" not in comment_retry and "sendBetaComment" not in comment_retry
assert "finishCommentRead(now,loaded,!passiveCommentJob_&&!stage_&&allowed)" in net
assert "!communityRatings_&&!communityDraftPreview_&&!communityStickerPicker_" in src
assert "(!queueProtected_&&community_.commentRetryPending())" in src
print("Transient recovery reads the same page and does not replay writes or protected queue reads")

assert "communityRootFeed_=std::move(communityFeed_);" in src
assert "communityFeed_=std::move(communityRootFeed_);" in src
assert "if(!community_.commentCountConfirmed())" in queue_poll
assert "catalog-rankings?v=2" in net
# Only page navigation passes a total; opening a thread, explicit reload, and
# account changes keep the original scoped counts/cursor checks.
pagination = src.split("bool FullCatalogScreen::loadMoreCommunityComments(",1)[1].split("void FullCatalogScreen::activateCommunityFooter",1)[0]
assert "communityPageTotal_=communityFeed_.total;" in pagination
assert "communityFeed_.append(community_.comments(),communityCursor_," in pagination
assert 'reloadCommunityPage("");return;' in refresh
assert queue_poll.count("communityCursor_.clear();communityPageTotal_.reset();") == 2
assert "false,true,commentJobTotal_" in comment_retry
assert 'standardUrl+"&total=omit"' in net and "commentOmitLegacy_.store(true)" in net
assert "restoreCommunityTotal(receivedPage_,commentJobTotal_)" in net

# Initial load must not latch the Compose footer. The first populated card
# receives Down; the empty initial page still offers the existing compose action.
assert "communityCommentAction_=-1;" in queue_open
assert "communityBetaMode_&&!ratings?0:-1" not in queue_open
provisional=modal.split("if(!haveCards&&communityCommentAction_<0){",1)[1].split("if(communityCommentAction_>=0){",1)[0]
assert "activateCommunityFooter(first)" in provisional and "return;" in provisional
assert "communityCommentAction_=" not in provisional
assert "moveCommunityCards(1,true);" in modal
assert "communityCommentAction_==0||(!page.size&&communityCommentAction_<0)" in screen
print("Initial comment focus starts on the first row without disabling compose for empty pages")

# Revisits reuse existing data; writes, explicit refresh, and account changes
# cannot replay stale private pages or suppress a necessary reconciliation GET.
assert beta_read.index("commentCache_.get(") < beta_read.index("launchBeta(")
assert "if(candidate&&!keepPage&&!retry)" in beta_read
assert "community_.invalidateCommentCache(communityAppId_);" in src
assert "accountStatsCache_.clear();commentCache_.clearAccount();" in net
assert "accountStatsCache_.get(wanted_)" in net and "if(candidate&&!force)" in net
assert "if(candidate&&!stage_&&!passiveCommentJob_)" in net
assert "if(refresh)rankingRefresh_.consume();" in net
assert "summaryAllowed&&community_.catalogRefreshReady()" in queue_poll
assert "return rankingRefresh_.pending||rankingRefreshJob_;" in (root / "include/network/community_preview.hpp").read_text(encoding="utf-8")
assert queue_poll.rfind("catalogRefreshReady()")>queue_poll.rfind("requestBetaStats()")
assert "community_.requestManualCatalogRefresh();" in refresh
assert "(!communityVisible_||community_.catalogRefreshInCommunity())" in queue_poll
assert "mergeConfirmedRankRow(row->second,local.row)" in net
assert "if(betaPosted_&&candidate){betaActivityDirty_=true;rankingRefresh_.change(now);}" in net
assert "confirmedRankChange(active_,CatalogRankRow{0,0,*betaDownloadReply_},now);" in net
assert "const auto& ratingSummary=ok?s:summary;" in screen


# Startup-only activity opt-in and focus/pending affordances reuse existing UI.
assert "candidate&&!replyNoticeOptInIssued_&&(betaRestoring_||!betaActivity_.valid)" in net
assert "if(communityNoticeView_){returnFromCommunityNotice();return;}" in modal
assert "communityReplyRoot_=notice->comment;" in src and "communityAppId_=notice->app;" in src
assert "community_.acknowledgeReplyNotice(communityReplyRoot_);" in queue_poll
assert "else if(linked&&community_.replyNotices().unread())" in src
for lang in (root / "assets/lang").glob("*.lang"):
    translations=lang.read_text(encoding="utf-8")
    for key in ("SINGLE", "MULTIPLE", "MORE", "OPEN", "THREAD"):
        assert f"COMM_NOTICE_{key}=" in translations, lang
print("Startup reply notices use the account read, grouped inbox and direct thread view")

assert 'community_.replyHistory()' in src and 'COMM_NOTICE_HISTORY' in src
assert 'loadReplyHistory(replyNotices_.account)' in net
assert 'replyHistory_.clear()' in net
assert 'mergeHistory(replyHistory_,replyNotices_,after)' in net
print("Reply history stays local, is account-bound, and preserves exact thread views")
