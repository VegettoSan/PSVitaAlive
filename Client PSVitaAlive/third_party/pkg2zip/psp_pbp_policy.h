#pragma once

#include "pkg2zip_utils.h"
#include <string.h>

/* Confine PSP package paths to the title directory, including on FAT. */
static inline const char* psp_pbp_content_path(const char* name, size_t size)
{
    static const char prefix[] = "USRDIR/CONTENT/";
    const size_t prefix_size = sizeof(prefix) - 1;
    if (size <= prefix_size || memcmp(name, prefix, prefix_size) != 0 ||
        memchr(name, 0, size) != NULL)
        return NULL;
    const char* relative = name + prefix_size;
    const char* component = relative;
    for (const char* p = relative; p <= name + size; ++p) {
        if (p == name + size || *p == '/') {
            if (p == component || p[-1] == '.' || p[-1] == ' ' || *component == ' ')
                return NULL;
            if (p == name + size) break;
            component = p + 1;
        } else {
            const unsigned char c = (unsigned char)*p;
            if (c < 32 || c == 127 || strchr("\\:*?\"<>|", c))
                return NULL;
        }
    }
    return relative;
}

static inline int psp_pbp_content_is(const char* path, const char* canonical)
{
    while (*canonical) {
        unsigned char c = (unsigned char)*path++;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c != (unsigned char)*canonical++) return 0;
    }
    return !*path;
}

static inline int psp_pbp_valid_title_id(const char* id)
{
    for (size_t i = 0; i < 9; ++i)
        if (!((id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9')))
            return 0;
    return 1;
}

static inline int psp_pbp_valid_header(const uint8_t header[0x28], uint64_t size)
{
    if (size <= 0x28 || memcmp(header, "\x00PBP", 4) != 0)
        return 0;
    uint32_t previous = 0x28;
    for (unsigned i = 8; i < 0x28; i += 4) {
        const uint32_t current = get32le(header + i);
        if (current < previous || (uint64_t)current > size)
            return 0;
        previous = current;
    }
    /* At least one of DATA.PSP or DATA.PSAR must contain a payload. */
    return (uint64_t)get32le(header + 0x20) < size;
}
