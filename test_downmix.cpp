// Headless check: multichannel WAV opens + downmixes to stereo correctly.
#include "src/decoders.h"
#include <cstdio>
#include <cmath>
#include <vector>

static int fails = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", what);
    if (!ok) fails++;
}

int main() {
    setbuf(stdout, nullptr);
    IDecoder* d = createDecoderForExt(L".wav");
    if (!d) { printf("FAIL: no wav decoder\n"); return 1; }
    // 6ch file: previously rejected (ch>2); must now open
    bool opened = d->open(L"C:\\Users\\shrap\\mequavamp\\test6ch.wav", 0.0);
    check(opened, "6-channel WAV opens (was rejected before)");
    if (!opened) { delete d; return 1; }
    check(d->srcChannels() == 6, "reports 6 source channels");
    check(d->rate() == 44100, "rate 44100");

    std::vector<float> buf(4410 * 2); // 0.1 s
    int n = d->decode(buf.data(), 4410);
    check(n > 0, "decodes frames");
    // stereo output: L == R (mono-compatible downmix), amplitude ~0.35
    double peakL = 0, peakR = 0, maxDiffLR = 0;
    for (int i = 0; i < n; i++) {
        double l = buf[i * 2], r = buf[i * 2 + 1];
        peakL = fmax(peakL, fabs(l));
        peakR = fmax(peakR, fabs(r));
        maxDiffLR = fmax(maxDiffLR, fabs(l - r));
    }
    printf("  peakL=%.3f peakR=%.3f (expect ~0.35)  |L-R|max=%.4f\n", peakL, peakR, maxDiffLR);
    check(peakL > 0.30 && peakL < 0.40, "downmix amplitude ~0.35 (mean of 0.1..0.6)");
    check(maxDiffLR < 1e-6, "L == R (mono-compatible)");
    d->close();
    delete d;

    // stereo file still works (regression)
    IDecoder* s = createDecoderForExt(L".wav");
    if (s->open(L"C:\\Users\\shrap\\mequavamp\\testtone.wav", 0.0)) {
        check(s->srcChannels() == 2, "stereo WAV still 2ch");
        std::vector<float> b(4410 * 2);
        int sn = s->decode(b.data(), 4410);
        double pl = 0;
        for (int i = 0; i < sn; i++) pl = fmax(pl, fabs((double)b[i * 2]));
        check(pl > 0.05, "stereo WAV decodes with content");
    } else { check(false, "stereo WAV opens"); }
    s->close();
    delete s;

    printf("\n=== %s (%d failure%s) ===\n", fails ? "FAILURES" : "ALL DOWNMIX TESTS PASSED",
           fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
