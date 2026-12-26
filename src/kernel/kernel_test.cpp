// MEQUAVAMP - kernel parity harness.
// usage: kernel_test.exe <onnxDir> <silenceBin> <x0Bin> <outWav> <refWav>
// 1) Injected-noise run: reproduces verify_chain.py exactly (same x0 from
//    numpy default_rng(0)) — output must match verify/my_chain.wav at corr
//    ~1.0 / rel_err ~1e-3 or less (float nondeterminism only).
// 2) Native-RNG run (seed 7): sanity — real audio, sane rms/length.
#include "kernel/chain.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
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

// Minimal RIFF WAV reader: fmt tag 1 (int16 PCM) or 3 (float32), stereo.
static bool readWavStereo(const std::wstring& path, int* sr,
                          std::vector<float>* L, std::vector<float>* R) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    char hdr[12];
    if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
        fclose(f); return false;
    }
    int fmtTag = 0, channels = 0, bits = 0, rate = 0;
    bool haveData = false;
    long dataStart = 0, dataSize = 0;
    for (;;) {
        char ck[4];
        unsigned sz = 0;
        if (fread(ck, 1, 4, f) != 4) break;
        if (fread(&sz, 4, 1, f) != 1) break;
        if (!memcmp(ck, "fmt ", 4)) {
            std::vector<char> fmt(sz);
            if (fread(fmt.data(), 1, sz, f) != sz) { fclose(f); return false; }
            if (sz >= 16) {
                auto u8 = [&](int i) { return (unsigned)(unsigned char)fmt[i]; };
                fmtTag = (int)(u8(0) | (u8(1) << 8));
                channels = (int)(u8(2) | (u8(3) << 8));
                rate = (int)(u8(4) | (u8(5) << 8) | (u8(6) << 16) | ((unsigned long)u8(7) << 24));
                bits = (int)(u8(14) | (u8(15) << 8));
            }
        } else if (!memcmp(ck, "data", 4)) {
            haveData = true;
            dataStart = ftell(f);
            dataSize = sz;
            fseek(f, sz, SEEK_CUR);
        } else {
            fseek(f, sz, SEEK_CUR);
        }
    }
    if (!haveData || channels < 1 || sr == nullptr) { fclose(f); return false; }
    *sr = rate;
    if (fmtTag == 3 && bits == 32) {
        size_t n = dataSize / 4;
        L->resize(n / channels); R->resize(n / channels);
        std::vector<float> raw(n);
        fseek(f, dataStart, SEEK_SET);
        if (fread(raw.data(), 4, n, f) != n) { fclose(f); return false; }
        for (size_t i = 0; i < raw.size() / channels; i++) {
            (*L)[i] = raw[i * channels];
            if (channels > 1) (*R)[i] = raw[i * channels + 1];
            else (*R)[i] = raw[i * channels];
        }
    } else if (fmtTag == 1 && (bits == 16 || bits == 24 || bits == 8)) {
        size_t bytesPer = (size_t)channels * (bits / 8);
        size_t n = dataSize / bytesPer;
        L->resize(n); R->resize(n);
        std::vector<char> raw(dataSize);
        fseek(f, dataStart, SEEK_SET);
        if (fread(raw.data(), 1, (size_t)dataSize, f) != (size_t)dataSize) { fclose(f); return false; }
        auto samp = [&](size_t i, int c) -> float {
            const char* p = raw.data() + i * bytesPer + c * (bits / 8);
            if (bits == 16) { short v = (short)((unsigned char)p[0] | ((unsigned char)p[1] << 8)); return v / 32768.0f; }
            if (bits == 24) { int v = (int)((unsigned char)p[0] | ((unsigned char)p[1] << 8) | ((unsigned char)p[2] << 16)); if (v & 0x800000) v |= ~0xFFFFFF; return v / 8388608.0f; }
            { signed char v = (signed char)p[0]; return v / 128.0f; }
        };
        for (size_t i = 0; i < n; i++) {
            (*L)[i] = samp(i, 0);
            (*R)[i] = channels > 1 ? samp(i, 1) : samp(i, 0);
        }
    } else {
        fclose(f);
        fprintf(stderr, "unsupported wav fmt tag %d bits %d\n", fmtTag, bits);
        return false;
    }
    fclose(f);
    return true;
}

int main(int argc, char** argv) {
    if (argc < 6) {
        printf("usage: kernel_test.exe <onnxDir> <silenceBin> <x0Bin> <outWav> <refWav>\n");
        return 2;
    }
    kernel::ChainParams base;
    base.onnxDir = a2w(argv[1]);
    base.silenceBin = a2w(argv[2]);
    base.noiseBin = a2w(argv[3]);
    base.prompt = "Christmas pop ballad, female lead vocal singing in English, warm bells and piano, steady drums, 110 BPM";
    base.lyrics = "Jingle bells, jungle ropes all over the world. Santa is coming, we are welcoming and happy to hold.";
    base.T = 250;
    if (argc > 6) base.T = atoi(argv[6]);   // optional: dynamic-T probe

    // ---- run 1: injected noise (parity) ------------------------------------
    base.useInjectedNoise = (argc <= 6);  // T probe: native noise, no ref compare
    std::wstring out1 = a2w(argv[4]);
    std::wstring err;
    ULONGLONG t0 = GetTickCount64();
    bool ok = kernel::runChain(base, out1, &err);
    ULONGLONG ms = GetTickCount64() - t0;
    if (!ok) {
        printf("CHAIN FAILED: %s\n", w2a(err).c_str());
        return 1;
    }
    printf("parity run: %llums -> %s\n", ms, argv[4]);

    std::vector<float> L1, R1, L2, R2;
    int sr1 = 0, sr2 = 0;
    if (!readWavStereo(out1, &sr1, &L1, &R1)) { printf("cannot read own output\n"); return 1; }
    if (argc > 6) {  // T probe: just report length sanity
        printf("T=%d probe: sr=%d n=%zu (expect n=%d)\n", base.T, sr1, L1.size(), base.T * 1920);
        bool okLen = (L1.size() == (size_t)base.T * 1920);
        printf("=== dynamic T %s ===\n", okLen ? "SUPPORTED" : "UNSUPPORTED");
        return okLen ? 0 : 1;
    }
    if (!readWavStereo(a2w(argv[5]), &sr2, &L2, &R2)) { printf("cannot read ref\n"); return 1; }
    printf("mine: sr=%d n=%zu | ref: sr=%d n=%zu\n", sr1, L1.size(), sr2, L2.size());

    size_t n = std::min(L1.size(), L2.size());
    double num = 0, dn = 0;
    double sa = 0, sb = 0;
    for (size_t i = 0; i < n; i++) {
        double a = L1[i], b = L2[i];       // channel 0
        double a2 = R1[i], b2 = R2[i];     // channel 1
        num += (a - b) * (a - b) + (a2 - b2) * (a2 - b2);
        dn += b * b + b2 * b2;
        sa += a + a2; sb += b + b2;
    }
    double rel = sqrt(num / (dn ? dn : 1));
    // correlation over flattened channels (means removed per-channel-sum approx)
    double cnt = 2.0 * n;
    double ma = sa / cnt, mb = sb / cnt;
    double cov = 0, va = 0, vb = 0;
    for (size_t i = 0; i < n; i++) {
        double da0 = L1[i] - ma, db0 = L2[i] - mb;
        double da1 = R1[i] - ma, db1 = R2[i] - mb;
        cov += da0 * db0 + da1 * db1;
        va += da0 * da0 + da1 * da1;
        vb += db0 * db0 + db1 * db1;
    }
    double corr = cov / (sqrt(va) * sqrt(vb) + 1e-12);
    printf("PARITY: rel_err=%.6f corr=%.6f\n", rel, corr);

    // ---- run 2: native RNG sanity ------------------------------------------
    kernel::ChainParams p2 = base;
    p2.useInjectedNoise = false;
    p2.seed = 7;
    std::wstring out2 = out1;
    out2 += L".native";
    t0 = GetTickCount64();
    ok = kernel::runChain(p2, out2, &err);
    ms = GetTickCount64() - t0;
    if (!ok) { printf("NATIVE RUN FAILED: %s\n", w2a(err).c_str()); return 1; }
    std::vector<float> NL, NR;
    int srs = 0;
    readWavStereo(out2, &srs, &NL, &NR);
    double rms = 0;
    for (size_t i = 0; i < NL.size(); i++) rms += (double)NL[i] * NL[i] + (double)NR[i] * NR[i];
    rms = sqrt(rms / (2.0 * NL.size()));
    printf("native run: %llums sr=%d n=%zu rms=%.4f\n", ms, srs, NL.size(), rms);
    bool sane = rms > 0.01 && rms < 1.0 && NL.size() > 100000;
    printf("native sanity: %s\n", sane ? "OK" : "SUSPECT");

    bool pass = (corr > 0.999 && rel < 0.02) && sane;
    printf("=== kernel parity %s ===\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
