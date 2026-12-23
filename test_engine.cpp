// Headless engine verification: XAudio2 + producer thread + callbacks +
// pause/resume + seek + stop. Console harness (not shipped).
#include "src/engine.h"
#include <cstdio>

int main() {
    setbuf(stdout, nullptr);
    setbuf(stderr, nullptr);
    printf("harness start\n");
    AudioEngine eng;
    if (!eng.init(nullptr, 0)) {
        printf("FAIL: engine init failed (no audio device / XAudio2 unavailable)\n");
        return 1;
    }
    printf("engine ready (XAudio2 + mastering voice ok)\n");
    fflush(stdout);
    eng.setVolume(0.12f); // be polite

    const wchar_t* mp3 = L"C:\\Users\\shrap\\mequavamp\\testtone.mp3";
    const wchar_t* wav = L"C:\\Users\\shrap\\mequavamp\\testtone.wav";

    if (!eng.loadAndPlay(mp3, 0.0)) { printf("FAIL: loadAndPlay(mp3)\n"); return 1; }
    printf("mp3 loaded: rate=%d dur=%.2f codec=%ls\n", eng.rate(), eng.duration(), eng.codec());

    double first = eng.position();
    bool advanced = false;
    for (int i = 0; i < 4; i++) {
        Sleep(1000);
        double p = eng.position();
        printf("  t=%ds pos=%.2f\n", i + 1, p);
        if (p > first + 0.5) advanced = true;
    }
    printf(advanced ? "PASS: position advancing (audio rendering)\n"
                    : "FAIL: position NOT advancing\n");

    // pause/resume (exercises the vtable SetPause call)
    eng.setPaused(true);
    Sleep(200);
    double p1 = eng.position();
    Sleep(1000);
    double p2 = eng.position();
    printf("pause test: p1=%.2f p2=%.2f -> %s\n", p1, p2,
           (p2 >= p1 && p2 - p1 < 0.15) ? "PASS (frozen)" : "FAIL");

    eng.setPaused(false);
    Sleep(700);
    double p3 = eng.position();
    printf("resume test: pos=%.2f -> %s\n", p3, (p3 > p2 + 0.2) ? "PASS (advanced)" : "FAIL");

    // seek
    if (!eng.loadAndPlay(mp3, 3.0)) { printf("FAIL: seek load\n"); return 1; }
    Sleep(400);
    double ps = eng.position();
    printf("seek(3.0) test: pos=%.2f -> %s\n", ps, (ps >= 2.8 && ps <= 3.6) ? "PASS" : "FAIL");

    // wav playback
    if (!eng.loadAndPlay(wav, 0.0)) { printf("FAIL: loadAndPlay(wav)\n"); return 1; }
    Sleep(1200);
    double pw = eng.position();
    printf("wav test: pos=%.2f codec=%ls -> %s\n", pw, eng.codec(), (pw > 0.7) ? "PASS" : "FAIL");

    // stop + shutdown
    eng.stopPlayback();
    printf("stop test: track=%d -> %s\n", (int)eng.hasTrack(), eng.hasTrack() ? "FAIL" : "PASS");
    eng.shutdown();
    printf("ENGINE TEST COMPLETE\n");
    return advanced ? 0 : 1;
}
