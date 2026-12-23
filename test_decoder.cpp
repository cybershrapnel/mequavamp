// Headless decoder verification harness (not shipped)
#include "src/decoders.h"
#include <cstdio>
#include <cmath>

static int testFile(const wchar_t* path, double expectDur, double seekSec) {
    std::wstring ext = path;
    size_t d = ext.find_last_of(L'.');
    ext = ext.substr(d);
    // lowercase
    for (auto& c : ext) c = (wchar_t)towlower(c);
    IDecoder* dec = createDecoderForExt(ext);
    if (!dec) { printf("FAIL: no decoder for %ls\n", path); return 1; }
    if (!dec->open(path, 0.0)) { printf("FAIL: open %ls\n", path); delete dec; return 1; }
    printf("open ok: codec=%ls rate=%d ch=%d dur=%.3f (expect ~%.3f) bitrate=%d\n",
           dec->codec(), dec->rate(), dec->srcChannels(), dec->duration(), expectDur, dec->bitrateKbps());
    if (fabs(dec->duration() - expectDur) > 0.35) { printf("FAIL: duration mismatch\n"); delete dec; return 1; }

    std::vector<float> buf(4096 * 2);
    long long frames = 0;
    double peak = 0;
    for (;;) {
        int n = dec->decode(buf.data(), 4096);
        if (n <= 0) break;
        for (int i = 0; i < n * 2; i++) peak = fmax(peak, (double)fabs(buf[i]));
        frames += n;
        if (frames > 10l * 1000000) break; // runaway guard
    }
    double secs = (double)frames / dec->rate();
    printf("decoded %lld frames = %.3f s, peak=%.3f\n", frames, secs, peak);
    if (secs < expectDur - 0.5 || secs > expectDur + 0.5) { printf("FAIL: decoded length wrong\n"); delete dec; return 1; }
    if (peak < 0.05) { printf("FAIL: silence!\n"); delete dec; return 1; }

    if (seekSec > 0) {
        if (!dec->open(path, seekSec)) { printf("FAIL: seek open\n"); delete dec; return 1; }
        long long f2 = 0;
        for (;;) {
            int n = dec->decode(buf.data(), 4096);
            if (n <= 0) break;
            f2 += n;
        }
        double s2 = (double)f2 / dec->rate();
        printf("seek(%.1fs): remaining %.3f s (expect ~%.3f)\n", seekSec, s2, expectDur - seekSec);
        if (fabs(s2 - (expectDur - seekSec)) > 0.6) { printf("FAIL: seek remainder wrong\n"); delete dec; return 1; }
    }
    dec->close();
    delete dec;
    printf("PASS: %ls\n\n", path);
    return 0;
}

int main() {
    int fails = 0;
    fails += testFile(L"testtone.wav", 6.0, 3.0);
    fails += testFile(L"testtone.mp3", 6.0, 3.0);
    printf(fails ? "=== %d FAILURE(S) ===\n" : "=== ALL DECODER TESTS PASSED ===\n", fails);
    return fails ? 1 : 0;
}
