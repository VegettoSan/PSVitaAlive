#pragma once
#include <atomic>
#include <array>
#include <string>
#include <optional>
#include <cstdint>
#include <psp2/kernel/threadmgr.h>
#include "network/community_stats.hpp"
#include "network/community_catalog_rankings.hpp"
#include "network/community_comments.hpp"
#include "network/comment_read_retry.hpp"
#include "network/community_beta_profile.hpp"
#include "native_transport.hpp"
namespace psvitaalive {
class CommunityPreview {
public:
 CommunityPreview();
 ~CommunityPreview(){shutdown();}
 void tick(const std::string& id,bool allowed,bool loadPublicStats=true,bool allowTrial=false,bool allowCatalogRanking=false,bool allowPassiveComments=false,bool anonymousRatings=false);
 void refresh();
 bool sendTest();
 bool requestComments(const std::string& target,bool replies,const std::string& cursor,bool stage=false,bool keepPage=false,bool retry=false,std::optional<uint32_t> retainedTotal={});
 static bool stageAvailable();
 bool stageReady()const{return stageReady_;}
 bool submitStage(std::string code,const std::string& draft);
 bool requestStageStats();
 const CommunityStats& stageStats()const{return stageStats_;}
 bool takeStageSent(){const bool sent=stageSent_;stageSent_=false;return sent;}
 const std::string& stageStatus()const{return stageStatus_;}
 static bool accountBetaAvailable();
 static const char* accountBetaSite();
 static std::string accountPortalUrl();
 bool betaLinked()const{return !betaSession_.empty()&&!betaRestoring_;}
 bool betaRestoring()const{return betaRestoring_;}
 uint64_t betaSessionRevision()const{return betaSessionRevision_;}
 bool betaSessionPersisted()const{return betaSessionPersisted_;}
 const beta_profile::Activity& betaActivity()const{return betaActivity_;}
 const reply_notices::Batch& replyNotices()const{return replyNotices_;}
 const reply_notices::History& replyHistory()const{return replyHistory_;}
 void acknowledgeReplyNotice(std::string_view comment);

 void loadBetaSession();
 bool requestBetaActivity();
 bool rotateBetaRecovery();
 void clearBetaRecovery();
 const beta_profile::RecoveryPack& betaRecoveryCodes()const{return betaRecoveryCodes_;}
 bool betaPairing()const{return !betaLink_.secret.empty();}
 const std::string& betaCode()const{return betaLink_.code;}
 const std::string& betaMessage()const{return betaMessage_;}
 const CommunityStats& betaStats()const{return betaStatsFor(wanted_);}
 const CommunityStats& betaStatsFor(const std::string& id)const{
  return betaStatsId_==id&&betaLinked()?betaStats_:emptyBetaStats_;
 }
 bool beginBetaLink();
 void pollBetaLink();
 void cancelBetaLink();
 bool betaLogout();
 bool requestBetaComments(const std::string&,bool,const std::string&,bool keepPage=false,bool retry=false,std::optional<uint32_t> retainedTotal={});
 bool requestBetaStats(bool force=false);
 void invalidateCommentCache(std::string_view app){commentCache_.forget(app);}
 bool sendBetaDownloadTrial(const std::string& id,const std::string& appId="dragon-ball-tap-battle");
 std::optional<unsigned> betaDownloadCountFor(const std::string& appId)const{
  if(!betaLinked())return std::nullopt;
  const auto& s=betaStatsFor(appId);
  if(betaDownloadConfirmed_&&betaDownloadConfirmedApp_==appId&&(!s.valid||*betaDownloadConfirmed_>s.downloads))
   return betaDownloadConfirmed_;
  return s.valid?std::optional<unsigned>{s.downloads}:std::nullopt;
 }
 std::optional<unsigned> betaDownloadCount()const{return betaDownloadCountFor(wanted_);}
 std::string takeBetaDownloadTrialAck(){std::string id;id.swap(betaDownloadAck_);return id;}
 bool sendBetaComment(const std::string&,const std::string&,const std::string& stickerId={});
 void setCommunityStickersEnabled(bool enabled){stickersEnabled_=enabled;}
 bool sendBetaRating(int halfTicks);
 bool betaRatingSending()const{return betaJob_==BetaJob::vote||betaRatingRefresh_;}
 bool betaCommentSending()const{return betaJob_==BetaJob::post||betaCommentRefresh_||
  betaMessage_=="COMM_COMMENT_REFRESH"||betaMessage_=="COMM_COMMENT_CHECKING";}
 bool takeBetaCommentCheck(std::string_view app,std::string_view parent);
 bool takeBetaPosted(){bool result=betaPosted_;betaPosted_=false;return result;}
 void clearComments();
 void restoreComments(CommunityPage page){
  clearComments();commentPage_=std::move(page);
  if(commentPage_.valid)commentStatus_="COMM_PAGE_LIVE";
 }
 bool takeReplyPosted(){const bool posted=betaReplyPosted_;betaReplyPosted_=false;return posted;}
 bool commentCountConfirmed()const{return betaCommentCountConfirmed_;}
 bool hasCatalogSummary()const{return rankingSummary_;}
 CommunityStats detailStatsFor(const std::string&)const;
 bool commentRetryPending()const{return commentReadRetry_.pending();}
 void retryCommentRead(uint64_t now,bool authenticated);
 const CommunityPage& comments()const{return commentPage_;}
 const std::string& commentStatus()const{return commentStatus_;}
 bool commentsBusy()const{return thread_>=0&&fetchingComments_;}
 void shutdown();
 bool requestCatalogRanking();
 void requestManualCatalogRefresh(){
  rankingRefresh_.change(catalogFactsNow_);
 }
 bool catalogRefreshInCommunity()const{return rankingRefresh_.pending||rankingRefreshJob_;}
 bool catalogRefreshReady()const{return thread_<0&&rankingRefresh_.ready(catalogFactsNow_);}
 bool catalogRankingAvailable()const{return rankingReady_;}
 bool automaticCatalogSnapshotReady()const{
  return !rankingStartupSatisfied_&&thread_<0&&rankingAttempts_<2&&catalogFactsNow_>=rankingRetryAt_;
 }
 bool catalogRankingFailed()const{return rankingFailed_;}
 const CatalogRankings& catalogRanking()const{return rankingVisible_;}
 CommunityCatalogFacts catalogFactsFor(std::string_view id)const;
 const CommunityStats& stats()const{return visible_;}
 const std::string& status()const{return status_;}
 const std::string& id()const{return wanted_;}
 bool busy()const{return thread_>=0;}
private:
 static int entry(SceSize,void*);
 void run();
 enum class BetaJob { none, start, exchange, comments, replies, stats, post, vote, signout, activity, recovery, downloadTrial, replyNoticeSeen };
 bool launchBeta(BetaJob);
 void runBeta();
 void finishBeta(uint64_t,bool);
 void resetBetaLink();
 ::psva::beta::Transport betaTransport_;
 BetaJob betaJob_=BetaJob::none;
 beta_profile::Link betaLink_{},betaLinkReceived_{};
 uint64_t betaUntil_=0,betaPollAt_=0,betaSessionUntil_=0,betaSessionRevision_=0;
 bool betaRestoreRead_=false,betaRestoring_=false,betaSessionPersisted_=false;
 bool betaRecoveryVisible_=false,betaRecoveryReceivedValid_=false;
 beta_profile::RecoveryPack betaRecoveryCodes_{},betaRecoveryReceived_{};
 beta_profile::Activity betaActivity_{},betaActivityReceived_{};
 reply_notices::Batch replyNotices_{},replyNoticesReceived_{};
 reply_notices::History replyHistory_;
 reply_notices::Cursor replyNoticeJobCursor_{},replySeenToSend_{},replySeenSending_{};
 void queueReplySeen();
 bool replyNoticeOptInIssued_=false,betaActivityDirty_=false;

 bool betaReplyPosted_=false,betaCommentCountConfirmed_=false;
 std::optional<unsigned> betaCommentCountReply_;
 bool betaBeginPending_=false,betaPosted_=false,betaCommentRefresh_=false;
 bool betaCommentCheckPending_=false,betaCommentChecking_=false;
 std::string betaPostedApp_,betaPostedParent_;
 bool betaRatingRefresh_=false,betaDetailStatsAttempted_=false;
 std::string betaSession_,betaSessionReceived_,betaJobToken_,betaJobSecret_,betaPayload_,betaMessage_;
 std::string betaDownloadId_,betaDownloadAck_;
 uint64_t betaDownloadRetryAt_=0;
 std::optional<unsigned> betaDownloadConfirmed_,betaDownloadReply_;
 unsigned betaSecondsReceived_=0;
 CommunityStats betaStats_,emptyBetaStats_;
 std::string betaStatsId_,betaDownloadActiveApp_,betaDownloadConfirmedApp_;
 bool start(bool sending,bool comments=false,bool stage=false,bool stagePost=false,bool ranking=false,bool passiveComment=false);
 SceUID thread_=-1;
 std::atomic<bool> cancel_{false},done_{false};
 std::string wanted_,active_,status_;
 CommunityStats visible_,received_,stageStats_;
 CommunityCatalogFactsCache catalogFacts_;
 CommunityPublicStatsCache publicStatsCache_;
 CommunityStatsCache<true> accountStatsCache_;
 CommunityCommentCache commentCache_;
 uint64_t catalogFactsNow_=0;
 bool catalogRanking_=false;
 bool rankingSummary_=false,rankingReceivedSummary_=false;
 bool rankingCacheChecked_=false,rankingStartupSatisfied_=false;
 bool rankingReady_=false,rankingFailed_=false,rankingReceivedValid_=false;
 uint64_t rankingRetryAt_=0;
 unsigned rankingAttempts_=0;
 CatalogRankings rankingVisible_,rankingReceived_;
 CatalogSummaryRefresh rankingRefresh_;
 bool rankingRefreshJob_=false;
 struct LocalRank {CatalogRankRow row;uint64_t at=0;};
 std::map<std::string,LocalRank,std::less<>> rankingLocal_;
 void confirmedRankChange(const std::string& id,CatalogRankRow row,uint64_t now);
 CommunityPage commentPage_,receivedPage_;
 std::string commentTarget_,commentCursor_,commentStatus_;
 comment_read::Retry commentReadRetry_;
 std::optional<uint32_t> commentJobTotal_;
 bool commentOmitTotalJob_=false,commentOmitSucceeded_=false;
 std::atomic<bool> commentOmitLegacy_{false};
 void finishCommentRead(uint64_t now,bool loaded,bool retryAllowed);
 bool fetchingComments_=false,commentReplies_=false,passiveCommentJob_=false;
 bool stickersEnabled_=false,stickersJob_=false;
 std::atomic<bool> stickersLegacy_{false};
 bool stage_=false,stagePost_=false,stageReady_=false,stageSent_=false;
 std::string stageCode_,stagePayload_,stageStatus_;
 bool sending_=false,attempted_=false;
 int http_=0,code_=0;
 uint64_t due_=0;
};
}
