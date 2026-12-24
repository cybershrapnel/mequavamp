// Definitive test: does the engine grabSamples path preserve low-frequency
// energy? Loads the demo, waits ~3s (F chord: kick/bass 43-130Hz + pad),
// grabs samples and DFTs the low bins.
#include "src/engine.h"
#include <cstdio>
#include <cmath>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

int main() {
    setbuf(stdout, nullptr);
    AudioEngine eng;
    if (!eng.init(nullptr, 0)) { printf("init fail\n"); return 1; }
    eng.setVolume(0.0f);
    if (!eng.loadAndPlay(L"C:\\Users\\shrap\\mequavamp\\testdemo.wav", 0.0)) {
        printf("load fail\n"); return 1;
    }
    Sleep(3000);
    std::vector<float> out;
    eng.grabSamples(out);
    printf("grabbed %zu samples (rate=%d)\n", out.size(), eng.rate());

    int N = 1024;
    std::vector<double> x(N, 0.0);
    size_t off = out.size() > (size_t)N ? out.size() - N : 0;
    for (int i = 0; i < N; i++)
        x[i] = (off + (size_t)i < out.size() ? out[off + (size_t)i] : 0.0)
               * (0.5 - 0.5 * cos(2 * M_PI * i / N));

    double binHz = (eng.rate() > 0 ? eng.rate() : 44100) / (double)N;
    printf("bin=%.1fHz\n", binHz);
    for (int k = 0; k <= 10; k++) {
        double sr = 0, sc = 0;
        for (int n = 0; n < N; n++) {
            double a = -2 * M_PI * k * n / N;
            sr += x[n] * cos(a); sc += x[n] * sin(a);
        }
        printf("  k=%2d f=%6.1fHz mag=%.4f\n", k, k * binHz, hypot(sr, sc) / N);
    }
    eng.stopPlayback();
    eng.shutdown();
    printf("done\n");
    return 0;
}
