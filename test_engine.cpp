// Headless engine verification: playback, boundary-pause resume rate,
// gapless prepared swap, EQ correctness, seek, stop. Console harness.
#include "src/engine.h"
#include "src/eq.h"
#include <cstdio>
#include <cmath>
#include <vector>

static const wchar_t* MP3 = L"C:\\Users\\shrap\\mequavamp\\testtone.mp3";
static const wchar_t* WAV = L"C:\\Users\\shrap\\mequavamp\\testtone.wav";

static int fails = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", what);
    if (!ok) fails++;
}

// ---------------------------------------------------------------------
static void testEq() {
    printf("\n=== EQ ===\n");
    // 1 kHz sine, 1 kHz band at +12 dB -> ~4x amplitude
    EqBank eq;
    eq.setRate(44100);
    const int N = 44100; // 1 s
    std::vector<float> buf(N * 2);
    for (int i = 0; i < N; i++) {
        float x = 0.25f * sinf(2.0f * 3.14159265f * 1000.0f * i / 44100.0f);
        buf[i * 2] = buf[i * 2 + 1] = x;
    }
    // disabled: passthrough
    std::vector<float> ref = buf;
    eq.process(buf.data(), N);
    double maxDiff = 0;
    for (int i = 0; i < N * 2; i++) maxDiff = fmax(maxDiff, fabs((double)buf[i] - ref[i]));
    check(maxDiff < 1e-6, "EQ disabled = passthrough");

    // +12 dB at 1 kHz: steady-state amplitude ~4x input
    eq.setEnabled(true);
    eq.setGain(4, 12.0f); // band index 4 = 1000 Hz
    std::vector<float> buf2 = buf; // re-run from clean input
    for (int i = 0; i < N; i++) {
        float x = 0.25f * sinf(2.0f * 3.14159265f * 1000.0f * i / 44100.0f);
        buf2[i * 2] = buf2[i * 2 + 1] = x;
    }
    eq.process(buf2.data(), N);
    // measure RMS of the last 200 ms (settled)
    double se = 0, sr = 0;
    for (int i = N - 8820; i < N; i++) {
        se += (double)buf2[i * 2] * buf2[i * 2];
        sr += (double)ref[i * 2] * ref[i * 2];
    }
    double ratio = sqrt(se / (sr > 0 ? sr : 1e-12));
    printf("  1kHz +12dB gain ratio: %.2f (expect ~3.98)\n", ratio);
    check(ratio > 3.4 && ratio < 4.6, "EQ +12dB @1kHz ~4x");

    // -12 dB: ratio ~0.25
    eq.setGain(4, -12.0f);
    std::vector<float> buf3 = buf;
    eq.process(buf3.data(), N);
    se = 0; sr = 0;
    for (int i = N - 8820; i < N; i++) {
        se += (double)buf3[i * 2] * buf3[i * 2];
        sr += (double)ref[i * 2] * ref[i * 2];
    }
    ratio = sqrt(se / (sr > 0 ? sr : 1e-12));
    printf("  1kHz -12dB gain ratio: %.3f (expect ~0.25)\n", ratio);
    check(ratio > 0.18 && ratio < 0.33, "EQ -12dB @1kHz ~0.25x");

    // flat + enabled = passthrough
    eq.setFlat();
    std::vector<float> buf4 = buf;
    eq.process(buf4.data(), N);
    maxDiff = 0;
    for (int i = 0; i < N * 2; i++) maxDiff = fmax(maxDiff, fabs((double)buf4[i] - ref[i]));
    check(maxDiff < 1e-6, "EQ flat = passthrough");
    printf("EQ done\n");
}

// ---------------------------------------------------------------------
static void testPauseRate(AudioEngine& eng) {
    printf("\n=== pause/resume rate (boundary stop) ===\n");
    eng.setVolume(0.0f);
    if (!eng.loadAndPlay(MP3, 0.0)) { check(false, "load for pause test"); return; }
    Sleep(1500);
    eng.setPaused(true);
    Sleep(600); // let the boundary stop + fade settle
    double p1 = eng.position();
    Sleep(500);
    double p2 = eng.position();
    check(fabs(p2 - p1) < 0.05, "position frozen while paused");
    eng.setPaused(false);
    double t0 = GetTickCount();
    Sleep(1500);
    double p3 = eng.position();
    double secs = (GetTickCount() - t0) / 1000.0;
    double rate = (p3 - p2) / secs;
    printf("  resume rate: %.3f x real-time (was ~0.75 with mid-buffer stop)\n", rate);
    check(rate > 0.92, "resume renders at ~1.0x real-time");
    eng.stopPlayback();
}

// ---------------------------------------------------------------------
static void testGapless(AudioEngine& eng) {
    printf("\n=== gapless prepared swap ===\n");
    eng.setVolume(0.0f);
    if (!eng.loadAndPlay(MP3, 0.0)) { check(false, "load A"); return; }
    eng.prepareNext(WAV);
    // wait for track A (6 s) to finish rendering
    double durA = eng.duration();
    DWORD tEnd = 0;
    for (int i = 0; i < 120; i++) {
        Sleep(100);
        if (eng.position() >= durA - 0.05) { tEnd = GetTickCount(); break; }
    }
    check(tEnd != 0, "track A reached end");
    if (!tEnd) { eng.stopPlayback(); return; }
    Sleep(300); // let the EOS buffer fully render + producer exit
    bool swapped = eng.tryStartPrepared(WAV);
    check(swapped, "tryStartPrepared accepted");
    if (!swapped) { eng.stopPlayback(); return; }
    // time until B has clearly started rendering
    DWORD tStart = 0;
    for (int i = 0; i < 50; i++) {
        Sleep(20);
        if (eng.position() > 0.4) { tStart = GetTickCount(); break; }
    }
    if (tStart) {
        double gap = (tStart - tEnd) / 1000.0 - 0.3 - 0.4; // subtract settle sleep + B's render time
        printf("  swap gap beyond B's render: %.3f s (gapless target < 0.15)\n", gap);
        check(gap < 0.15, "track swap is gapless (<150ms extra)");
    } else {
        check(false, "track B never started after swap");
    }
    // B should keep advancing at ~1x
    double pb1 = eng.position();
    Sleep(1000);
    double pb2 = eng.position();
    printf("  B rate: %.2f x/s\n", pb2 - pb1);
    check(pb2 - pb1 > 0.85, "track B advances at ~1x");
    eng.stopPlayback();
}

// ---------------------------------------------------------------------
int main() {
    setbuf(stdout, nullptr);
    setbuf(stderr, nullptr);
    printf("harness start\n");
    testEq();

    AudioEngine eng;
    if (!eng.init(nullptr, 0)) {
        printf("FAIL: engine init failed\n");
        return 1;
    }
    printf("engine ready\n");

    // basic playback
    eng.setVolume(0.0f);
    if (!eng.loadAndPlay(MP3, 0.0)) { check(false, "loadAndPlay(mp3)"); return 1; }
    double first = eng.position();
    bool advanced = false;
    for (int i = 0; i < 3; i++) {
        Sleep(1000);
        double p = eng.position();
        printf("  t=%ds pos=%.2f\n", i + 1, p);
        if (p > first + 0.5) advanced = true;
    }
    check(advanced, "position advancing (audio rendering)");
    eng.stopPlayback();

    testPauseRate(eng);
    testGapless(eng);

    // seek (absolute position)
    if (!eng.loadAndPlay(MP3, 3.0)) { check(false, "seek load"); return 1; }
    Sleep(400);
    double ps = eng.position();
    printf("  seek(3.0) pos=%.2f\n", ps);
    check(ps >= 2.8 && ps <= 3.8, "seek reports absolute position");
    eng.stopPlayback();

    // wav
    if (!eng.loadAndPlay(WAV, 0.0)) { check(false, "loadAndPlay(wav)"); return 1; }
    Sleep(1200);
    double pw = eng.position();
    check(pw > 0.7, "wav playback advances");
    eng.stopPlayback();
    check(!eng.hasTrack(), "stop clears track");

    eng.shutdown();
    printf("\n=== %s (%d failure%s) ===\n", fails ? "FAILURES" : "ALL ENGINE TESTS PASSED",
           fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
