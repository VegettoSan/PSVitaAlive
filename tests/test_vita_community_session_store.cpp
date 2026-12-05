#include "network/community_session_store.hpp"
#include <cassert>
#include <string>
using namespace psvitaalive::beta_session_store;
int main(){
    const std::string token="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    std::string read;
    Record file{};
    assert(encode(token,file));
    assert(file.size()==65);
    assert(std::string(reinterpret_cast<const char*>(file.data()),file.size())==token+"\n");
    assert(decode(file,read)&&read==token);
    file[0]='A';
    assert(!decode(file,read)&&read.empty());
    file[0]='0';
    file[64]='\r';
    assert(!decode(file,read)&&read.empty());
    Record empty{};
    assert(!decode(empty,read)&&read.empty());
    assert(!encode("expired?",empty));
    assert(!encode(token+token,empty));
    const auto count=psvitaalive::beta_profile::downloadTrialCount;
    unsigned confirmed=0;
    assert(count(R"({"downloads_completed":7})",confirmed,true)&&confirmed==7);
    assert(!count(R"({"synthetic_test":true,"downloads_completed":11})",confirmed,true));
    assert(count(R"({"synthetic_test":true,"downloads_completed":7})",confirmed,false)&&confirmed==7);
    assert(count(R"({"downloads_completed":9,"synthetic_test":true})",confirmed,false)&&confirmed==9);
    assert(!count(R"({"synthetic_test":false,"downloads_completed":11})",confirmed,false)&&confirmed==9);
    assert(!count(R"({"synthetic_test":true,"downloads_completed":4294967296})",confirmed,false)&&confirmed==9);
    assert(!count(R"({"synthetic_test":true,"downloads_completed":1,"app":"unexpected"})",confirmed,false)&&confirmed==9);
    assert(!count(R"({"downloads_completed":1,"downloads_completed":2})",confirmed,false)&&confirmed==9);
}
