// MEQUAVAMP - ID3 tag reading (v1 + v2.2/2.3/2.4), incl. embedded cover art
#pragma once
#include "common.h"
#include <vector>
#include <cstdint>

struct MediaTags {
    std::wstring title, artist, album;
    std::vector<uint8_t> art;   // embedded album art bytes (APIC/PIC), empty if none
    std::wstring artMime;       // e.g. L"image/png" (informational; GDI+ sniffs anyway)
    bool has = false;
};

bool readMediaTags(const std::wstring& path, MediaTags& out);
std::wstring displayNameFor(const std::wstring& path);
