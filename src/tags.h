// MEQUAVAMP - ID3 tag reading (v1 + v2.2/2.3/2.4), incl. embedded cover art
#pragma once
#include "common.h"
#include <vector>
#include <cstdint>

struct MediaTags {
    std::wstring title, artist, album;
    int track = 0;              // 0 = unset
    int year = 0;               // 0 = unset
    std::vector<uint8_t> art;   // embedded album art bytes (APIC/PIC), empty if none
    std::wstring artMime;       // e.g. L"image/png" (informational; GDI+ sniffs anyway)
    bool has = false;
};

bool readMediaTags(const std::wstring& path, MediaTags& out);
std::wstring displayNameFor(const std::wstring& path);

// Writes ID3v2.3 text frames to an MP3, replacing any existing v2 tag and
// stripping a trailing v1 tag; the audio bytes are preserved exactly. Fields
// that are empty / <= 0 are omitted. Atomic (temp file + replace). MP3 only.
bool writeId3v23(const std::wstring& path, const std::wstring& title,
                 const std::wstring& artist, const std::wstring& album,
                 int track, int year,
                 const std::vector<uint8_t>* art = nullptr,
                 const std::wstring* artMime = nullptr);
