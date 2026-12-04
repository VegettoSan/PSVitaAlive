#include "network/community_http_client.hpp"
#include <cassert>
using psvitaalive::validCommunityHealth;
int main(){
 const std::string ok=R"({"service":"PSVitaAlive Community API","version":"0.0.6","environment":"development","status":"online","database":"connected"})";
 assert(validCommunityHealth(ok));assert(validCommunityHealth(" \n"+ok+"\t"));
 assert(!validCommunityHealth(ok+" garbage"));
 assert(!validCommunityHealth("{}"));
 assert(!validCommunityHealth(R"({"status":"online","status":"online"})"));
 auto bad=ok;bad.replace(bad.find("connected"),9,"degraded");assert(!validCommunityHealth(bad));
 assert(!validCommunityHealth(std::string(4097,'x')));
}
