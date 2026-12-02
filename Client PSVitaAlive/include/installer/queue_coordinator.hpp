#pragma once
#include "installer/download_queue.hpp"
#include <utility>
#include <functional>

namespace psvitaalive { namespace queue {

// Main-thread coordinator. Backend and Catalog expose the native adapter
// methods; the same code can be exercised on a host with deterministic fakes.
// No worker/thread is introduced here. The UI never owns the queue cursor.
enum class SubmitCode { Accepted, Rejected, ExternalBusy, CatalogBusy, ProtectionUnavailable, ReportPending };
struct SubmitResult {
    SubmitCode code=SubmitCode::Rejected;
    Admission admission=Admission::Invalid;
    // Presentation-only snapshot of the first rejected admission.
    Bytes required{}, free{};
};
enum class TickState { Idle, WaitingBarrier, WaitingSpace, Running, ZipDecision,
                       Settled, StartFailed, Finished, InvariantBlocked, Suspended, WaitingPause, WaitingNetwork };
struct TickEvent {
    TickState state=TickState::Idle;
    uint64_t job=0;
    size_t step=0;
    Dispatch dispatch=Dispatch::Nothing;
};

template<class Backend,class Catalog>
class Coordinator {
public:
    using Observation=decltype(std::declval<Backend&>().pollQueuedStep());
    Coordinator(Backend& backend,Catalog& catalog):backend_(backend),catalog_(catalog) {}
    Coordinator(const Coordinator&)=delete;
    Coordinator& operator=(const Coordinator&)=delete;
    const Session& session() const { return session_; }
    bool protectedSession() const { return engaged_ || gateHeld_; }
    bool reportReady() const { return reportReady_; }
    // Only explicit capacity-blocked sessions without native ownership may
    // enter restricted maintenance. Keep the catalog and shell gates held.
    bool maintenanceAllowed() const {
        return engaged_ && gateHeld_ && !reportReady_ && session_.protectedSession() &&
            (blocked_==Dispatch::NoSpace || blocked_==Dispatch::UnknownSpace) &&
            !session_.activeToken().job && !backend_.ownsQueuedStep() && backend_.canStartQueuedStep();
    }
    const Observation& observation() const { return observed_; }
    // A failed explicit retry is a one-shot UI event, never repeated by
    // background capacity probes.
    bool takeManualCapacityFailure() {
        const bool failed=manualCapacityFailure_;
        manualCapacityFailure_=false;
        return failed;
    }
    static constexpr uint64_t capacityRetryIntervalUs=15000000ULL;
    bool globalPaused() const { return globalPaused_; }
    bool pauseTransition() const { return manualPauseToken_.job || globalPauseToken_.job; }
    bool setGlobalPaused(bool paused) {
        if(!engaged_ || reportReady_ || !session_.protectedSession())return false;
        globalPaused_=paused;return true;
    }
    bool pauseWaiting(uint64_t id) {
        if(!session_.setManualHold(id,true))return false;
        clearCapacityBlock();return true;
    }
    bool resumeWaiting(uint64_t id,uint64_t nowUs) {
        if(!session_.setManualHold(id,false))return false;
        const auto snap=backend_.captureQueueSnapshot(session_);
        const auto result=session_.pendingCapacity(id,snap);
        if(result==Dispatch::NoSpace || result==Dispatch::UnknownSpace) {
            session_.holdForSpace(id,nowUs);
            manualCapacityFailure_=true;
        } else {
            clearCapacityBlock();
            if(!session_.activeToken().job)manualCapacityRetry_=true;
        }
        return true;
    }
    // Optional durable checkpoint barrier: invoked after claim and before
    // the native worker can mutate disk. A failed save aborts this group.
    void setBeforeStart(std::function<bool(const Session&)> callback) { beforeStart_=std::move(callback); }

    // externalReady excludes storage mutations, self-update and startup
    // plugin operations. Catalog activity is drained asynchronously in tick.
    SubmitResult submit(Job job,bool externalReady) {
        if(reportReady_ || (hadJobs_ && !engaged_)) return {SubmitCode::ReportPending,Admission::Invalid};
        if(!externalReady) return {SubmitCode::ExternalBusy,Admission::Invalid};
        if(catalog_.actionBlockedByCatalog()) return {SubmitCode::CatalogBusy,Admission::Invalid};
        const bool first=!engaged_;
        if(first) {
            if(gateHeld_ || !backend_.canStartQueuedStep())
                return {SubmitCode::ExternalBusy,Admission::Invalid};
            if(!catalog_.setInstallSessionGate(true))
                return {SubmitCode::ProtectionUnavailable,Admission::Invalid};
            gateHeld_=true;
            if(!backend_.beginQueueProtection()) {
                releaseEmpty();
                return {SubmitCode::ProtectionUnavailable,Admission::Invalid};
            }
            engaged_=true;
        }
        const auto snapshot=backend_.captureQueueSnapshot(session_);
        const auto required=job.admissionSpace.peak;
        const auto result=session_.admit(std::move(job),snapshot);
        if(result!=Admission::Accepted) {
            if(first) releaseEmpty();
            if(first && result==Admission::NoSpace)
                return {SubmitCode::Rejected,result,required,snapshot.free};
            return {SubmitCode::Rejected,result};
        }
        hadJobs_=true; clearCapacityBlock();
        return {SubmitCode::Accepted,result};
    }

    // Once per rendered frame, in place of legacy status() polling whenever
    // protectedSession() is true. A step launch and its first poll never
    // happen in the same tick, preserving BGDL's presentation contract.
    TickEvent tick(bool externalReady,uint64_t nowUs,bool linkReady=true) {
        if(timingActive_ && nowUs>=timingAtUs_)
            session_.recordActiveTime(timingToken_,nowUs-timingAtUs_);
        timingActive_=false;timingAtUs_=nowUs;timingToken_=session_.activeToken();
        if(linkReady && !lastLinkReady_) {
            networkRetryAtUs_=0;networkBackoffUs_=10000000ULL;session_.networkRestored();
        }
        lastLinkReady_=linkReady;
        if(!engaged_) {
            if(gateHeld_ && !releaseEmpty()) return {TickState::InvariantBlocked};
            if(hadJobs_) {
                hadJobs_=false; reportReady_=true;
                return {TickState::Finished};
            }
            return {};
        }
        if(!session_.protectedSession()) {
            if(!releaseEmpty()) return {TickState::InvariantBlocked};
            if(hadJobs_) {
                hadJobs_=false; reportReady_=true;
                return {TickState::Finished};
            }
            return {};
        }
        const auto token=session_.activeToken();
        if(token.job) {
            if(!backend_.ownsQueuedStep()) return {TickState::InvariantBlocked,token.job,token.step};
            backend_.pollDownloadRecovery();
            if(globalPaused_ && !pauseTransition() && !session_.cancelRequested() &&
                backend_.pauseQueuedStep(token))globalPauseToken_=token;
            observed_=backend_.pollQueuedStep();
            if(!(observed_.token==token))
                return {TickState::InvariantBlocked,token.job,token.step};
            timingActive_=backend_.queueTimingActive(observed_) && !pauseTransition();
            if(observed_.status.zipRecoveryAvailable) {
                if(!(recoveryToken_==token)) {
                    recoveryToken_=token; recoverySince_=nowUs; autoKeepAttempted_=false;
                }
                const auto* job=session_.find(token.job);
                if(job && job->installAll && !autoKeepAttempted_ &&
                    nowUs>=recoverySince_ && nowUs-recoverySince_>=10000000ULL) {
                    autoKeepAttempted_=true;
                    // Never auto-delete. Even a successful resolution needs
                    // a fresh tagged observation on the next rendered frame.
                    backend_.resolveQueuedZip(token,true,nullptr);
                }
                return {TickState::ZipDecision,token.job,token.step};
            }
            Hold reason=Hold::None;
            if(backend_.suspendQueuedStep(session_,observed_,nowUs,manualPauseToken_==token,
                    globalPauseToken_==token,linkReady,reason)) {
                timingActive_=false;
                observed_={}; recoveryToken_={}; manualPauseToken_={};globalPauseToken_={};
                clearCapacityBlock();
                if(reason==Hold::Network) {
                    networkRetryAtUs_=saturatingSpaceAdd(nowUs,networkBackoffUs_);
                    networkBackoffUs_=networkBackoffUs_>=30000000ULL?60000000ULL:networkBackoffUs_*2;
                } else if(reason!=Hold::Manual && reason!=Hold::Space) {
                    networkRetryAtUs_=0;networkBackoffUs_=10000000ULL;
                }
                return {TickState::Suspended,token.job,token.step};
            }
            if(backend_.settleQueuedStep(session_,observed_)) {
                timingActive_=false;
                observed_={}; recoveryToken_={};manualPauseToken_={};globalPauseToken_={};
                networkRetryAtUs_=0;networkBackoffUs_=10000000ULL;
                session_.wakeCapacity();clearCapacityBlock();
                // The caller consumes terminal result/receipt events before
                // the next tick claims another worker.
                return {TickState::Settled,token.job,token.step};
            }
            return {TickState::Running,token.job,token.step};
        }
        if(backend_.ownsQueuedStep()) return {TickState::InvariantBlocked};
        if(!externalReady || !catalog_.installSessionQuiescent() ||
           !backend_.canStartQueuedStep()) return {TickState::WaitingBarrier};
        if(globalPaused_)return {TickState::WaitingPause};
        if(manualCapacityRetry_)session_.wakeCapacity();
        const bool networkAllowed=linkReady && (!networkRetryAtUs_ || nowUs>=networkRetryAtUs_);
        const auto readiness=session_.dispatchReadiness(nowUs,networkAllowed);
        if(readiness==Dispatch::Network)return {TickState::WaitingNetwork};
        if(readiness==Dispatch::Paused)return {TickState::WaitingPause};
        if(readiness==Dispatch::NoSpace) {
            if(blocked_==Dispatch::Nothing){blocked_=Dispatch::NoSpace;capacityCheckedUs_=nowUs;}
            return {TickState::WaitingSpace,0,0,blocked_};
        }
        // Keep the blocked jobs intact. Probe at a bounded cadence, or on
        // explicit retry/queue mutation. The external barrier above protects
        // storage maintenance and native ownership even at the retry deadline.
        if(blocked_!=Dispatch::Nothing && !manualCapacityRetry_ &&
           nowUs>=capacityCheckedUs_ && nowUs-capacityCheckedUs_<capacityRetryIntervalUs)
            return {TickState::WaitingSpace,0,0,blocked_};
        const auto snapshot=backend_.captureQueueSnapshot(session_);
        const auto start=session_.claim(snapshot,true,nowUs,networkAllowed);
        if(start.status==Dispatch::NoSpace || start.status==Dispatch::UnknownSpace) {
            blocked_=start.status;
            capacityCheckedUs_=nowUs;
            manualCapacityFailure_=manualCapacityRetry_;
            manualCapacityRetry_=false;
            return {TickState::WaitingSpace,0,0,blocked_};
        }
        clearCapacityBlock();
        if(start.status!=Dispatch::Started) return {TickState::WaitingBarrier,0,0,start.status};
        if(beforeStart_ && !beforeStart_(session_)) {
            const auto* job=session_.find(start.token.job);
            if(job && job->suspended && session_.deferUnstarted(start.token,Hold::Exhausted,nowUs))
                return {TickState::Suspended,start.token.job,start.token.step};
            session_.cancel(start.token.job);
            if(!session_.settle(start.token,Outcome::Failed,true,false,"Queue checkpoint write failed"))
                return {TickState::InvariantBlocked,start.token.job,start.token.step};
            return {TickState::StartFailed,start.token.job,start.token.step};
        }
        if(!backend_.startQueuedStep(session_,start.token)) {
            // The native contract returns false only before taking ownership.
            if(backend_.ownsQueuedStep()) return {TickState::InvariantBlocked,start.token.job,start.token.step};
            const auto* job=session_.find(start.token.job);
            if(job && job->suspended && session_.deferUnstarted(start.token,Hold::Exhausted,nowUs))
                return {TickState::Suspended,start.token.job,start.token.step};
            if(!session_.settle(start.token,Outcome::Failed,true,false,"Could not start queued step"))
                return {TickState::InvariantBlocked,start.token.job,start.token.step};
            return {TickState::StartFailed,start.token.job,start.token.step};
        }
        timingToken_=start.token;timingActive_=true;
        return {TickState::Running,start.token.job,start.token.step};
    }
    bool cancel(uint64_t id) {
        const auto token=session_.activeToken();
        if(token.job==id && id!=0) {
            if(session_.cancelRequested() || !backend_.cancelQueuedStep(token)) return false;
        }
        const auto* job=session_.find(id);
        const bool suspended=job && job->suspended && token.job!=id;
        if(!session_.cancel(id)) return false;
        if(suspended)backend_.discardSuspended(id);
        session_.wakeCapacity();clearCapacityBlock();
        return true;
    }
    bool pause(Token token) {
        if(!token.job || !(token==session_.activeToken()) || pauseTransition() ||
            session_.cancelRequested() || !backend_.pauseQueuedStep(token))return false;
        manualPauseToken_=token;return true;
    }
    bool resume(Token token) {
        return token.job && token==session_.activeToken() && !pauseTransition() && !globalPaused_ &&
            !session_.cancelRequested() && backend_.resumeQueuedStep(token);
    }
    bool resolveZip(Token token,bool keep,std::string* savedPath=nullptr) {
        if(!token.job || !(token==session_.activeToken()) || !(observed_.token==token) ||
           !observed_.status.zipRecoveryAvailable) return false;
        autoKeepAttempted_=true;
        return backend_.resolveQueuedZip(token,keep,savedPath);
    }
    void retryCapacity() {
        if(blocked_!=Dispatch::Nothing) {
            manualCapacityRetry_=true;
            // Retain the barrier until a fresh snapshot actually succeeds.
            // This also keeps restricted storage maintenance available.
        }
    }
    bool acknowledgeReport() {
        if(!reportReady_ || protectedSession() || !session_.clearFinished()) return false;
        reportReady_=false;globalPaused_=false;networkRetryAtUs_=0;networkBackoffUs_=10000000ULL;
        manualPauseToken_={};globalPauseToken_={};clearCapacityBlock();return true;
    }
private:
    void clearCapacityBlock() {
        blocked_=Dispatch::Nothing;
        manualCapacityRetry_=manualCapacityFailure_=false;
        capacityCheckedUs_=0;
    }
    bool releaseEmpty() {
        if(session_.protectedSession() || backend_.ownsQueuedStep()) return false;
        if(engaged_) {
            if(!backend_.endQueueProtection(session_)) return false;
            engaged_=false;
        }
        if(gateHeld_) {
            if(!catalog_.setInstallSessionGate(false)) return false;
            gateHeld_=false;
        }
        return true;
    }
    Backend& backend_;
    Catalog& catalog_;
    Session session_;
    Observation observed_{};
    std::function<bool(const Session&)> beforeStart_;
    bool engaged_=false,gateHeld_=false,hadJobs_=false,reportReady_=false;
    Dispatch blocked_=Dispatch::Nothing;
    uint64_t capacityCheckedUs_=0;
    bool manualCapacityRetry_=false,manualCapacityFailure_=false;
    bool globalPaused_=false,lastLinkReady_=true;
    Token manualPauseToken_{},globalPauseToken_{};
    Token timingToken_{};
    uint64_t timingAtUs_=0;
    bool timingActive_=false;
    uint64_t networkRetryAtUs_=0,networkBackoffUs_=10000000ULL;
    Token recoveryToken_{};
    uint64_t recoverySince_=0;
    bool autoKeepAttempted_=false;
};
}} // namespace psvitaalive::queue
