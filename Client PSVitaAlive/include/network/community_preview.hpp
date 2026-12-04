#pragma once
#include <atomic>
#include <array>
#include <string>
#include <cstdint>
#include <psp2/kernel/threadmgr.h>
#include "network/community_stats.hpp"
namespace psvitaalive {
class CommunityPreview {
public:
 ~CommunityPreview(){shutdown();}
 void tick(const std::string& id,bool allowed);
 void refresh();
 bool sendTest();
 void shutdown();
 const CommunityStats& stats()const{return visible_;}
 const std::string& status()const{return status_;}
 const std::string& id()const{return wanted_;}
 bool busy()const{return thread_>=0;}
private:
 static int entry(SceSize,void*);
 void run();
 bool start(bool sending);
 SceUID thread_=-1;
 std::atomic<bool> cancel_{false},done_{false};
 std::string wanted_,active_,status_;
 CommunityStats visible_,received_;
 bool sending_=false,attempted_=false;
 int http_=0,code_=0;
 uint64_t due_=0;
};
}
