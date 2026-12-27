// MEQUAVAMP - kernel diagnostic matrix: isolates WHICH input dimension
// produces junk (lyrics? native RNG? both?). One process = sessions cached,
// so the whole matrix runs in ~1 min. Outputs are forensically compared
// afterwards (audio_forensics.py) and the injected runs are cross-checked
// against the Python chain's empty-lyrics reference.
// usage: kernel_diag.exe <onnxDir> <silenceBin> <x0Bin> <outDir>
#include "kernel/chain.h"
#include <windows.h>
#include <cstdio>
#include <string>

static std::string w2a(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring a2w(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

struct Res { bool ok; std::wstring err; ULONGLONG ms; };

static Res runOne(const std::wstring& onnx, const std::wstring& sil, const std::wstring& x0,
                  const std::wstring& out, const char* prompt, const char* lyrics,
                  bool inject, long long seed) {
    kernel::ChainParams p;
    p.onnxDir = onnx;
    p.silenceBin = sil;
    p.noiseBin = x0;
    p.prompt = prompt;
    p.lyrics = lyrics;
    p.seed = seed;
    p.T = 250;
    p.useInjectedNoise = inject;
    ULONGLONG t0 = GetTickCount64();
    std::wstring err;
    bool ok = kernel::runChain(p, out, &err);
    return { ok, err, GetTickCount64() - t0 };
}

int main(int argc, char** argv) {
    if (argc < 5) {
        printf("usage: kernel_diag.exe <onnxDir> <silenceBin> <x0Bin> <outDir>\n");
        return 2;
    }
    std::wstring onnx = a2w(argv[1]), sil = a2w(argv[2]), x0 = a2w(argv[3]), outd = a2w(argv[4]);

    const char* XMAS_P = "Christmas pop ballad, female lead vocal singing in English, warm bells and piano, steady drums, 110 BPM";
    const char* XMAS_L = "Jingle bells, jungle ropes all over the world. Santa is coming, we are welcoming and happy to hold.";
    const char* VAMQ_P = "vampire waltz, organ and strings, gothic ballad, 90 BPM";
    const char* VAMQ_L = "In the candlelight we dance tonight, shadows falling slow, your fangs a silver blade of light, only here I know";

    struct Exp { const char* name; const char* prompt; const char* lyrics; bool inject; long long seed; };
    Exp exps[] = {
        // 1. sanity: the parity configuration must still be parity-perfect
        {"1_parity_xmas_inject",  XMAS_P, XMAS_L, true,  0},
        // 2. native RNG sanity: good lyrics, own noise -> must still be music
        {"2_xmas_native7",        XMAS_P, XMAS_L, false, 7},
        // 3. EXACTLY the user's junk path: native noise + EMPTY lyrics
        {"3_vamp_empty_native42", VAMQ_P, "",      false, 42},
        // 4. empty lyrics, injected noise -> isolates lyrics from RNG
        {"4_vamp_empty_inject",   VAMQ_P, "",      true,  0},
        // 5. same prompt, REAL lyrics, injected noise -> if good: lyrics were it
        {"5_vamp_lyrics_inject",  VAMQ_P, VAMQ_L,  true,  0},
        // 6. instrumental marker, injected noise
        {"6_vamp_instr_inject",   VAMQ_P, "[Instrumental]", true, 0},
    };
    for (const auto& e : exps) {
        std::wstring out = outd + L"\\" + a2w(e.name) + L".wav";
        Res r = runOne(onnx, sil, x0, out, e.prompt, e.lyrics, e.inject, e.seed);
        printf("%-24s %s %6llums %s\n", e.name, r.ok ? "OK  " : "FAIL", r.ms,
               r.ok ? "" : w2a(r.err).c_str());
        fflush(stdout);
    }
    printf("=== diag matrix done ===\n");
    return 0;
}
