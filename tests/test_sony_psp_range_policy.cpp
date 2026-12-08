#include "network/sony_psp_range_policy.hpp"

using namespace psvitaalive::sony_psp_ranges;

static constexpr auto zeus = "http://zeus.dl.playstation.net/cdn/UP0000/sample.pkg";
static constexpr auto ares = "http://ares.dl.playstation.net/cdn/JP0000/sample.pkg?source=psp";

static_assert(eligibleUrl(zeus) && eligibleUrl(ares));
static_assert(!eligibleUrl("https://zeus.dl.playstation.net/cdn/test.pkg"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net.example.com/cdn/test.pkg"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net@fake.test/cdn/test.pkg"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net:81/cdn/test.pkg"));
static_assert(!eligibleUrl("http://host.test/cdn/zeus.dl.playstation.net/test.pkg"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net/other/test.pkg"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net/cdn/test.zip"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net/cdn/test.pkg#fake"));
static_assert(!eligibleUrl("http://zeus.dl.playstation.net/cdn/test.pkg?evil=\r\n"));
static_assert(retroContentId("UP0000-ULUS12345_00-SAMPLE0123456789"));
static_assert(retroContentId("EP0000-NPEE12345_00-SAMPLE0123456789"));
static_assert(retroContentId("JP0000-UCAS12345_00-SAMPLE0123456789"));
static_assert(!retroContentId("UP0000-PCSE12345_00-SAMPLE0123456789"));
static_assert(!retroContentId("UP0000-ULUS12345X00-SAMPLE0123456789"));
static_assert(!retroContentId(""));
static_assert(acceptsProbe(zeus, zeus, "\"stable-id\""));
static_assert(!acceptsProbe(zeus, ares, "\"stable-id\""));
static_assert(!acceptsProbe(zeus, zeus, "W/\"weak\""));
static_assert(!acceptsProbe(zeus, zeus, ""));
static_assert(!acceptsProbe(zeus, zeus, "\"a\r\nb\""));

int main() {}
