#pragma once
#include <array>
#include <string>
#include <cstdint>
namespace psvitaalive {
struct CommunityStats {
 bool valid=false;
 unsigned downloads=0,comments=0,votes=0;
 double average=0;
 std::array<unsigned,5> histogram{};
 std::array<unsigned,10> halfHistogram{};
 bool halfHistogramKnown=false;
 unsigned myRatingTicks=0;
};
bool parseCommunityStats(const std::string&,const std::string&,CommunityStats&);
}
