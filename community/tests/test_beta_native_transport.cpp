#include "../beta/native_transport.hpp"
#include <cassert>
#include <iostream>

int main(){
 using namespace psva::beta;
#ifdef PSVA_COMMUNITY_RELEASE_CANDIDATE
 const std::string prefix="/v1/accounts/";
 assert(trustedBuildOrigin("https://accounts.vegettosandev.com"));
 assert(!trustedBuildOrigin("https://beta-dev.example.org"));
 assert(target(Route::comments,"test-port","valid_cursor",true,true).path==
        prefix+"apps/test-port/comments?limit=10&cursor=valid_cursor&stickers=1&total=omit");
 assert(target(Route::replies,"test-port","",false,true).path==prefix+"comments/test-port/replies?limit=10");
 assert(target(Route::postComment,"test-port","valid_cursor",true,true).path==prefix+"apps/test-port/comments");
#else
 const std::string prefix="/v1/beta/";
 assert(trustedBuildOrigin("https://beta-dev.example.org"));
 assert(target(Route::comments,"test-port","valid_cursor",true,true).path==
        prefix+"apps/test-port/comments?limit=10&cursor=valid_cursor&stickers=1");
#endif
 assert(!trustedBuildOrigin("http://beta-dev.example.org"));
 assert(!trustedBuildOrigin("https://beta-dev.example.org:8888"));
 assert(!trustedBuildOrigin("https://other@example.org"));
 assert(!trustedBuildOrigin("https://beta-dev.example.org/redirect"));
 assert(!trustedBuildOrigin("https://api-psvitaalive.vegettosandev.com"));
 assert(!trustedBuildOrigin("https://psvitaalive-dbtb-preview.juanpinzon500.workers.dev"));
 assert(!target(Route::health).bearer);
 assert(!target(Route::deviceStart).bearer&&!target(Route::deviceStart).body);
 assert(!target(Route::deviceExchange).bearer&&target(Route::deviceExchange).body);
 assert(target(Route::comments,"test-port","valid_cursor").path==prefix+"apps/test-port/comments?limit=10&cursor=valid_cursor");
 assert(target(Route::postComment,"a test?").path==prefix+"apps/a%20test%3F/comments");
 assert(target(Route::postComment,"a test?").bearer);
 assert(target(Route::editComment,"../escape").path.empty());
 assert(target(Route::comments,"test-port","foo?next=bar").path.empty());
 assert(!validSession("some-reusable-secret")&&validSession(std::string(64,'a')));
 Transport unopened({"https://beta-dev.example.org","-----BEGIN CERTIFICATE-----"});
 Reply reply; std::atomic<bool> allowed{false};
 // Strict local gate: these calls must return without connecting at all.
 assert(!unopened.request(Route::postComment,"test-port","",std::string(64,'a'),"{}",allowed,reply));
 assert(!unopened.request(Route::deviceExchange,"","","","{}",allowed,reply));
 assert(!unopened.verified()&&!reply.attempted);
 allowed.store(true);
 assert(!unopened.request(Route::health,"","","","",allowed,reply)&&!reply.attempted);
 std::cout<<"Beta request paths, private session gates and preflight cancellation verified\n";
}
