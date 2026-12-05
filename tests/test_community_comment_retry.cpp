#include "network/comment_read_retry.hpp"
#include <cassert>

using namespace psvitaalive::comment_read;

int main(){
    Retry read;
    assert(!read.pending());
    assert(read.failed(100,503,false,true));
    assert(!read.ready(700099)&&read.ready(700100));
    read.start();
    assert(!read.pending());
    assert(read.failed(800000,200,false,true)); // malformed response
    assert(!read.ready(2599999)&&read.ready(2600000));
    read.start();
    assert(read.failed(3000000,0,true,true)); // timeout
    assert(read.ready(7200000));
    read.start();
    assert(!read.failed(8000000,503,false,true));
    assert(!read.failed(20,404,false,true));
    assert(!read.failed(20,401,false,true));
    assert(!read.failed(20,503,false,false)); // passive queue or cancelled
    assert(read.failed(20,429,false,true));
    assert(!read.ready(30000019)&&read.ready(30000020));
    read.reset(); // page change, close or successful request
    assert(!read.ready(99000000));
}
