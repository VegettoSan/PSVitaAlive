#include "psp_pbp_policy.h"
#include <cassert>
#include <cstring>

static void checkPath(const char* input, const char* expected)
{
    const char* actual = psp_pbp_content_path(input, std::strlen(input));
    if (!expected) assert(!actual);
    else assert(actual && std::strcmp(actual, expected) == 0);
}
int main()
{
    checkPath("USRDIR/CONTENT/EBOOT.PBP", "EBOOT.PBP");
    checkPath("USRDIR/CONTENT/ADDON/INSTALL.DAT", "ADDON/INSTALL.DAT");
    checkPath("USRDIR/CONTENT/PSP-KEY.EDAT", "PSP-KEY.EDAT");
    checkPath("USRDIR/CONTENT", nullptr);
    checkPath("OTHER/CONTENT/EBOOT.PBP", nullptr);
    checkPath("USRDIR/CONTENT/../FILE", nullptr);
    checkPath("USRDIR/CONTENT/DIR. /FILE", nullptr);
    checkPath("USRDIR/CONTENT/A//B", nullptr);
    checkPath("USRDIR/CONTENT/ux0:DATA", nullptr);
    checkPath("USRDIR/CONTENT/A\\B", nullptr);
    const char embedded[] = "USRDIR/CONTENT/A\0B";
    assert(!psp_pbp_content_path(embedded, sizeof(embedded) - 1));
    assert(psp_pbp_content_is("eboot.pbp", "EBOOT.PBP"));
    assert(!psp_pbp_content_is("other/eboot.pbp", "EBOOT.PBP"));
    assert(psp_pbp_valid_title_id("NPUZ00104"));
    assert(!psp_pbp_valid_title_id("NPUZ/0104"));
    uint8_t pbp[0x28] = {0, 'P', 'B', 'P'};
    for (int i = 8; i < 0x28; i += 4) pbp[i] = 40 + i;
    assert(psp_pbp_valid_header(pbp, 4096));
    assert(!psp_pbp_valid_header(pbp, 40));
    assert(!psp_pbp_valid_header(pbp, 74));
    pbp[36] = 41;
    assert(!psp_pbp_valid_header(pbp, 4096));
    pbp[36] = 80;
    pbp[0] = 1;
    assert(!psp_pbp_valid_header(pbp, 4096));
}
