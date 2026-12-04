#include "network/community_session_store.hpp"
#include <algorithm>
#include <cassert>
#include <string>
using namespace psvitaalive::beta_session_store;
int main(){
    ConsoleId first{},other{};
    first.fill(7);other.fill(8);
    const std::string token(64,'a');
    std::string read;
    Record file{},repeat{};
    assert(seal(token,first,file));
    assert(seal(token,first,repeat)&&file!=repeat);
    assert(std::search(file.begin(),file.end(),token.begin(),token.end())==file.end());
    assert(unseal(file,first,read)&&read==token);
    assert(!unseal(file,other,read)&&read.empty());
    for(std::size_t offset: {std::size_t{0},magicSize+1,magicSize+nonceSize+4,file.size()-1}){
        auto changed=file;
        changed[offset]^=1;
        assert(!unseal(changed,first,read)&&read.empty());
    }
    assert(!seal("expired?",first,repeat));
}
