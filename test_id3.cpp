// test_id3.cpp — headless round-trip tests for the ID3v2.3 writer.
// Verifies: tags read back exactly, audio bytes preserved byte-for-byte,
// overwrite replaces (not merges), unicode survives, empty write strips tags.
// Build: g++ -std=gnu++17 -O2 -Isrc test_id3.cpp src/tags.cpp src/decoders.cpp
//        src/eq.cpp -lgdi32 -o test_id3.exe   (tags needs common; decoders for ext)
#include "tags.h"
#include "common.h"
#include <cstdio>
#include <vector>

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* n) { if (c) g_pass++; else { g_fail++; printf("  FAIL: %s\n", n); } }

static std::vector<uint8_t> readFileBytes(const std::wstring& path) {
    std::vector<uint8_t> out;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    uint64_t sz = handleFileSize(h);
    out.resize((size_t)sz);
    DWORD got = 0;
    if (sz) { if (!ReadFile(h, out.data(), (DWORD)sz, &got, nullptr)) got = 0; }
    CloseHandle(h);
    out.resize(got);
    return out;
}

// independent re-implementation of "skip leading ID3v2, strip trailing ID3v1"
static std::vector<uint8_t> extractAudio(const std::vector<uint8_t>& d) {
    size_t start = 0;
    if (d.size() >= 10 && d[0] == 'I' && d[1] == 'D' && d[2] == '3') {
        uint8_t flags = d[5];
        uint32_t size = ((uint32_t)(d[6] & 0x7F) << 21) | ((uint32_t)(d[7] & 0x7F) << 14) |
                        ((uint32_t)(d[8] & 0x7F) << 7) | (d[9] & 0x7F);
        uint64_t fp = 10 + size + ((flags & 0x10) ? 10 : 0);
        start = (fp <= d.size()) ? (size_t)fp : d.size();
    }
    size_t end = d.size();
    if (end >= start + 128 && d[end - 128] == 'T' && d[end - 127] == 'A' && d[end - 126] == 'G')
        end -= 128;
    return std::vector<uint8_t>(d.begin() + start, d.begin() + end);
}

int main() {
    std::wstring src = L"testtone.mp3", dst = L"test_id3.mp3";
    { // copy testtone.mp3 -> test_id3.mp3 so the original is never touched
        std::vector<uint8_t> d = readFileBytes(src);
        check(!d.empty(), "testtone.mp3 read");
        HANDLE h = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD w = 0;
        if (!d.empty()) WriteFile(h, d.data(), (DWORD)d.size(), &w, nullptr);
        CloseHandle(h);
        check(w == d.size(), "copy to test_id3.mp3");
    }
    std::vector<uint8_t> origAudio = extractAudio(readFileBytes(dst));
    check(!origAudio.empty(), "original audio extracted");

    // 1. write a full set of tags
    check(writeId3v23(dst, L"Test Title", L"Test Artist", L"Test Album", 5, 1999),
          "writeId3v23 returns true");
    MediaTags t; bool has = readMediaTags(dst, t);
    check(has, "tags present after write");
    check(t.title == L"Test Title", "title round-trip");
    check(t.artist == L"Test Artist", "artist round-trip");
    check(t.album == L"Test Album", "album round-trip");
    check(t.track == 5, "track round-trip");
    check(t.year == 1999, "year round-trip");

    // 2. audio preserved exactly
    check(extractAudio(readFileBytes(dst)) == origAudio, "audio bytes preserved");

    // 3. overwrite REPLACES the tag (old album/track/year must be gone)
    check(writeId3v23(dst, L"Second", L"Second Artist", L"", 0, 0), "overwrite write");
    MediaTags t2; readMediaTags(dst, t2);
    check(t2.title == L"Second", "overwrite title");
    check(t2.artist == L"Second Artist", "overwrite artist");
    check(t2.album.empty(), "old album replaced (not merged)");
    check(t2.track == 0 && t2.year == 0, "old track/year replaced");
    check(extractAudio(readFileBytes(dst)) == origAudio, "audio preserved after overwrite");

    // 4. unicode (Latin extended + CJK + em-dash) round-trips through UTF-16
    check(writeId3v23(dst, L"Björk — Jóga 示例", L"Österreich", L"Ægir", 0, 0), "unicode write");
    MediaTags t3; readMediaTags(dst, t3);
    check(t3.title == L"Björk — Jóga 示例", "unicode title");
    check(t3.artist == L"Österreich", "unicode artist");
    check(t3.album == L"Ægir", "unicode album");
    check(extractAudio(readFileBytes(dst)) == origAudio, "audio preserved after unicode write");

    // 5. empty write strips all tags -> file is audio-only, reads as untagged
    check(writeId3v23(dst, L"", L"", L"", 0, 0), "empty write");
    MediaTags t4; bool has4 = readMediaTags(dst, t4);
    check(!has4, "empty write leaves no tags");
    check(extractAudio(readFileBytes(dst)) == origAudio, "audio preserved after empty write");

    // 6. album art survives a tag fix (APIC re-embed) — >16 bytes so the
    //    reader's "real picture" threshold passes
    {
        std::wstring artDst = L"test_id3_art.mp3";
        std::vector<uint8_t> d = readFileBytes(src);
        HANDLE ha = CreateFileW(artDst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wa = 0; WriteFile(ha, d.data(), (DWORD)d.size(), &wa, nullptr); CloseHandle(ha);
        std::vector<uint8_t> fakeArt(24);
        for (int i = 0; i < 24; i++) fakeArt[i] = (uint8_t)(0x40 + i);
        std::wstring mime = L"image/png";
        check(writeId3v23(artDst, L"With Art", L"Artist", L"", 0, 0, &fakeArt, &mime),
              "write with art returns true");
        MediaTags at; readMediaTags(artDst, at);
        check(at.title == L"With Art", "art-file title");
        check(at.artist == L"Artist", "art-file artist");
        check(at.art == fakeArt, "art bytes preserved through fixtag");
        check(at.artMime == L"image/png", "art mime preserved");
        DeleteFileW(artDst.c_str());
    }

    DeleteFileW(dst.c_str());
    printf("\nID3 tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
