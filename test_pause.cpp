// Does IXAudio2SourceVoice::Stop retain the queue and Start resume it?
#include "src/engine.h"
#include <xaudio2.h>
#include <cstdio>
#include <cstdlib>

// raw access to the engine's voice for the experiment
struct VoiceAccessor {
    static IXAudio2SourceVoice* voice(AudioEngine& e) { return e.debugVoice(); }
};

int main() {
    setbuf(stdout, nullptr);
    AudioEngine eng;
    if (!eng.init(nullptr, 0)) { printf("init fail\n"); return 1; }
    eng.setVolume(0.0f);
    if (!eng.loadAndPlay(L"C:\\Users\\shrap\\mequavamp\\test30.mp3", 0.0)) { printf("load fail\n"); return 1; }

    // 10s continuous tracking test
    double prev = 0;
    int dips = 0;
    for (int i = 1; i <= 10; i++) {
        Sleep(1000);
        double p = eng.position();
        double delta = p - prev;
        if (delta < 0.9) dips++;
        printf("t=%2ds pos=%5.2f delta=%4.2f%s\n", i, p, delta, delta < 0.9 ? "  <-- dip" : "");
        prev = p;
    }
    printf("dips: %d\n", dips);
    return 0;
    /*
    Sleep(1300);
    double p0 = eng.position();
    printf("after 1.3s play: pos=%.2f\n", p0);

    IXAudio2SourceVoice* v = VoiceAccessor::voice(eng);
    if (!v) { printf("no voice!\n"); return 1; }

    HRESULT hr = v->Stop(0);
    printf("Stop hr=0x%08X\n", (unsigned)hr);
    Sleep(1000);
    double p1 = eng.position();
    printf("after Stop+1s:  pos=%.2f (frozen expected)\n", p1);

    hr = v->Start(0);
    printf("Start hr=0x%08X\n", (unsigned)hr);
    Sleep(1000);
    double p2 = eng.position();
    printf("after Start+1s: pos=%.2f\n", p2);
    if (p2 > p1 + 0.5)
        printf("VERDICT: Stop retains queue, Start resumes -> perfect pause possible\n");
    else if (p2 > 0.1 && p2 < p1 + 0.2)
        printf("VERDICT: Start after Stop does NOT resume (pos stuck near stop point)\n");
    else
        printf("VERDICT: unexpected (pos jumped elsewhere)\n");

    eng.stopPlayback();
    eng.shutdown();
    return 0;
    */
}
