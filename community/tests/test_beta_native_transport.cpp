#include "../beta/native_transport.hpp"
#include <cassert>
#include <iostream>

int main(){
 using namespace psva::beta;
 assert(trustedBuildOrigin("https://beta-dev.example.org"));
 assert(!trustedBuildOrigin("http://beta-dev.example.org"));
 assert(!trustedBuildOrigin("https://beta-dev.example.org:8888"));
 assert(!trustedBuildOrigin("https://other@example.org"));
 assert(!trustedBuildOrigin("https://beta-dev.example.org/redirect"));
 assert(!trustedBuildOrigin("https://api-psvitaalive.vegettosandev.com"));
 assert(!trustedBuildOrigin("https://psvitaalive-dbtb-preview.juanpinzon500.workers.dev"));
 assert(!target(Route::health).bearer);
 assert(!target(Route::deviceStart).bearer&&!target(Route::deviceStart).body);
 assert(!target(Route::deviceExchange).bearer&&target(Route::deviceExchange).body);
 assert(target(Route::comments,"test-port","valid_cursor").path=="/v1/beta/apps/test-port/comments?limit=10&cursor=valid_cursor");
 assert(target(Route::postComment,"a test?").path=="/v1/beta/apps/a%20test%3F/comments");
 assert(target(Route::postComment,"a test?").bearer);
 assert(target(Route::editComment,"../escape").path.empty());
 assert(target(Route::comments,"test-port","foo?next=bar").path.empty());
 assert(!validSession("some-reusable-secret")&&validSession(std::string(64,'a')));
 Transport unopened({"https://beta-dev.example.org","-----BEGIN CERTIFICATE-----"});
 Reply reply; std::atomic<bool> allowed{false};
 // Strict local gate: these calls must return without connecting at all.
 assert(!unopened.request(Route::postComment,"test-port","",std::string(64,'a'),"{}",allowed,reply));
 assert(!unopened.request(Route::deviceExchange,"","","","{}",allowed,reply));
 assert(!unopened.verified());
 allowed.store(true);
 assert(!unopened.request(Route::health,"","","","",allowed,reply));
 std::cout<<"Beta request paths, private session gates and preflight cancellation verified\n";
}
