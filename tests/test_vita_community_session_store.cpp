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
}
