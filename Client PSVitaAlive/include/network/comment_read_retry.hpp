#pragma once
#include <cstdint>

namespace psvitaalive::comment_read {
constexpr bool transientResponse(int http, bool transientTransport){
    return transientTransport || http==200 || http==408 || http==425 ||
           http==429 || (http>=500&&http<=599);
}

class Retry {
    uint64_t due_=0;
    unsigned attempts_=0;
public:
    void reset(){due_=0;attempts_=0;}
    bool pending()const{return due_!=0;}
    bool ready(uint64_t now)const{return pending()&&now>=due_;}
    void start(){due_=0;}
    bool failed(uint64_t now,int http,bool transientTransport,bool allowed){
        constexpr uint64_t delays[]={700000,1800000,4200000};
        if(!allowed||!transientResponse(http,transientTransport)||attempts_>=3){
            reset();return false;
        }
        const uint64_t delay=delays[attempts_++];
        due_=now+(http==429?30000000ULL:delay);
        return true;
    }
};
}
