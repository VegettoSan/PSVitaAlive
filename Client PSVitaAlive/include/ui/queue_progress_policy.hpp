#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "installer/download_queue.hpp"

namespace psvitaalive { namespace ui {
// UI projection only: never reorder the session's FIFO or persistent state.
inline std::vector<uint64_t> queueDisplayOrder(const std::vector<queue::Job>& jobs) {
    std::vector<uint64_t> ids;
    ids.reserve(jobs.size());
    for(const auto& job:jobs)if(job.state==queue::State::Running)ids.push_back(job.id);
    // A held entry is not the next download. Keep it visible after the
    // runnable entries, but before the terminal history of this session.
    const auto manual=[](const queue::Job& job) {
        return job.hold==queue::Hold::Manual || job.hold==queue::Hold::Exhausted;
    };
    for(const auto& job:jobs)if(job.state==queue::State::Waiting && !manual(job))ids.push_back(job.id);
    for(const auto& job:jobs)if(job.state==queue::State::Waiting && manual(job))ids.push_back(job.id);
    for(const auto& job:jobs)
        if(job.state!=queue::State::Running && job.state!=queue::State::Waiting)ids.push_back(job.id);
    return ids;
}
// Group outcomes, not component totals. A partial Install All belongs only
// to Partial; a system handoff is not a verified successful installation.
struct QueueReportCounts {
    unsigned completed=0, partial=0, failed=0, cancelled=0, handedOff=0;
};
inline QueueReportCounts countQueueReport(const std::vector<queue::Job>& jobs) {
    QueueReportCounts counts;
    for(const auto& j:jobs) {
        switch(j.state) {
        case queue::State::Completed: ++counts.completed; break;
        case queue::State::Partial: ++counts.partial; break;
        case queue::State::Failed: ++counts.failed; break;
        case queue::State::Cancelled: ++counts.cancelled; break;
        case queue::State::HandedOff: ++counts.handedOff; break;
        default: break;
        }
    }
    return counts;
}
struct QueueProgressPresentation {
    bool known=false,indeterminate=false;
    unsigned percent=0;
    uint64_t etaSeconds=0;
};
inline QueueProgressPresentation makeQueueProgress(uint64_t current,uint64_t total,uint64_t speed,
    bool transfer,bool paused,bool unknownPhase) {
    QueueProgressPresentation p;
    p.known=total!=0 && !unknownPhase;
    p.indeterminate=!p.known && !paused;
    if(!p.known)return p;
    const auto bounded=std::min(current,total);
    p.percent=static_cast<unsigned>(100.0*static_cast<double>(bounded)/static_cast<double>(total));
    if(p.percent>100)p.percent=100;
    if(transfer && !paused && speed && total>bounded) {
        const uint64_t left=total-bounded;
        p.etaSeconds=left/speed+(left%speed!=0);
    }
    return p;
}
}} // namespace psvitaalive::ui
