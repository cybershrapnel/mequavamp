// Headless robustness: malformed/truncated/empty audio files must be handled
// gracefully (no crash, clean failure or partial decode). The user will drop
// arbitrary files; the player must never die on one. No SEH (MinGW/C++): if a
// probe crashes, this process dies visibly - which is exactly the signal we want.
#include "src/decoders.h"
#include <cstdio>
#include <vector>
#include <random>
#include <fstream>

static int fails = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", what);
    if (!ok) fails++;
}

static void writeBytes(const wchar_t* path, const std::vector<unsigned char>& d) {
    std::ofstream f(path, std::ios::binary);
    if (!d.empty()) f.write((const char*)d.data(), (std::streamsize)d.size());
}

static std::wstring extOfL(const std::wstring& p) {
    size_t d = p.find_last_of(L'.');
    return (d == std::wstring::npos) ? L"" : p.substr(d);
}

// Open + decode one chunk. Reaching the printf below == no crash.
static void probe(const std::wstring& path, const char* label, bool expectOpen) {
    IDecoder* dec = createDecoderForExt(extOfL(path));
    if (!dec) { printf("  %s: no decoder for ext\n", label); return; }
    bool opened = dec->open(path, 0.0);
    int frames = 0;
    if (opened) {
        std::vector<float> buf(1152 * 2, 0.0f);
        frames = dec->decode(buf.data(), 1152);
    }
    printf("  %-32s opened=%d frames=%d\n", label, opened, frames);
    check(opened == expectOpen, label);
    dec->close();
    delete dec;
}

int main() {
    setbuf(stdout, nullptr);
    const std::wstring dir = L"C:\\Users\\shrap\\mequavamp\\";

    // 1. empty file
    writeBytes((dir + L"corrupt_empty.mp3").c_str(), {});
    probe(dir + L"corrupt_empty.mp3", "empty .mp3", false);

    // 2. random garbage
    {
        std::mt19937 rng(1234);
        std::vector<unsigned char> g(50000);
        for (auto& b : g) b = (unsigned char)(rng() & 0xFF);
        writeBytes((dir + L"corrupt_garbage.mp3").c_str(), g);
    }
    probe(dir + L"corrupt_garbage.mp3", "random garbage .mp3", false);

    // 3. fake ID3v2 header + garbage payload
    {
        std::vector<unsigned char> g;
        g.push_back('I'); g.push_back('D'); g.push_back('3');
        g.push_back(3); g.push_back(0); g.push_back(0);
        g.push_back(0x00); g.push_back(0x00); g.push_back(0x61); g.push_back(0xb6); // ~49990
        std::mt19937 rng(99);
        for (int i = 0; i < 49990; i++) g.push_back((unsigned char)(rng() & 0xFF));
        writeBytes((dir + L"corrupt_fakeid3.mp3").c_str(), g);
    }
    probe(dir + L"corrupt_fakeid3.mp3", "fake ID3v2 + garbage .mp3", false);

    // 4. truncated valid MP3 (first 40% of testtone.mp3) - header present
    {
        std::ifstream src("C:\\Users\\shrap\\mequavamp\\testtone.mp3", std::ios::binary);
        std::vector<unsigned char> full((std::istreambuf_iterator<char>(src)),
                                         std::istreambuf_iterator<char>());
        src.close();
        full.resize(full.size() * 4 / 10);
        writeBytes((dir + L"corrupt_trunc.mp3").c_str(), full);
    }
    probe(dir + L"corrupt_trunc.mp3", "truncated MP3 (40%)", true);

    // 5. truncated WAV (cut mid-data)
    {
        std::ifstream src("C:\\Users\\shrap\\mequavamp\\testtone.wav", std::ios::binary);
        std::vector<unsigned char> full((std::istreambuf_iterator<char>(src)),
                                         std::istreambuf_iterator<char>());
        src.close();
        full.resize(full.size() / 2);
        writeBytes((dir + L"corrupt_trunc.wav").c_str(), full);
    }
    probe(dir + L"corrupt_trunc.wav", "truncated WAV (50%)", true);

    // 6. valid WAV + trailing garbage
    {
        std::ifstream src("C:\\Users\\shrap\\mequavamp\\testtone.wav", std::ios::binary);
        std::vector<unsigned char> full((std::istreambuf_iterator<char>(src)),
                                         std::istreambuf_iterator<char>());
        src.close();
        std::mt19937 rng(7);
        for (int i = 0; i < 10000; i++) full.push_back((unsigned char)(rng() & 0xFF));
        writeBytes((dir + L"corrupt_wavgarbage.wav").c_str(), full);
    }
    probe(dir + L"corrupt_wavgarbage.wav", "valid WAV + trailing garbage", true);

    const std::wstring junk[] = {
        dir + L"corrupt_empty.mp3", dir + L"corrupt_garbage.mp3",
        dir + L"corrupt_fakeid3.mp3", dir + L"corrupt_trunc.mp3",
        dir + L"corrupt_trunc.wav", dir + L"corrupt_wavgarbage.wav",
    };
    for (auto& j : junk) DeleteFileW(j.c_str());

    printf("\n=== %s (%d failure%s) ===\n", fails ? "FAILURES" : "ALL CORRUPTION TESTS PASSED",
           fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
