// MEQUAVAMP - ID3 tag reading (v1 + v2.2/2.3/2.4)
#pragma once
#include "common.h"

struct MediaTags {
    std::wstring title, artist, album;
    bool has = false;
};

bool readMediaTags(const std::wstring& path, MediaTags& out);
std::wstring displayNameFor(const std::wstring& path);
