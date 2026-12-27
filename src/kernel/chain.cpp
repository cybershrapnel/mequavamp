// MEQUAVAMP - ACE-Step native DiT chain implementation.
// Every stage mirrors verify_chain.py 1:1 (the run that hit corr 0.9967 vs
// the author's chain_fp32.wav on this box): same inputs, same SCHEDULE, same
// Euler update, same VAE transpose, same 48 kHz stereo output.
#include "kernel/chain.h"
#include "kernel/ort_session.h"
#include "kernel/tokenizer.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <mutex>

namespace kernel {
namespace {

// ---------------------------------------------------------------- utilities

bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool readWholeFile(const std::wstring& path, std::vector<char>* out, std::wstring* err) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) { if (err) *err = L"cannot open " + path; return false; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    out->resize(sz > 0 ? (size_t)sz : 0);
    if (sz > 0 && fread(out->data(), 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        if (err) *err = L"read failed " + path;
        return false;
    }
    fclose(f);
    return true;
}

// ------------------------------------------------------------- silence kit
// MQSIL001 | u32 frames | u32 dim(64) | float32[frames*64]  (frame-major)
struct SilenceKit {
    std::vector<float> data;
    int frames = 0;
};

bool loadSilence(const std::wstring& path, SilenceKit* sk, std::wstring* err) {
    std::vector<char> raw;
    if (!readWholeFile(path, &raw, err)) return false;
    if (raw.size() < 16 || memcmp(raw.data(), "MQSIL001", 8) != 0) {
        if (err) *err = L"silence bin: bad magic " + path;
        return false;
    }
    unsigned frames, dim;
    memcpy(&frames, raw.data() + 8, 4);
    memcpy(&dim, raw.data() + 12, 4);
    if (dim != 64 || raw.size() < 16 + (size_t)frames * dim * 4) {
        if (err) *err = L"silence bin: truncated/invalid header";
        return false;
    }
    sk->frames = (int)frames;
    sk->data.resize((size_t)frames * dim);
    memcpy(sk->data.data(), raw.data() + 16, sk->data.size() * 4);
    return true;
}

// ------------------------------------------------------------------- RNG
// xoshiro256** + splitmix64 seeding + Box-Muller normals. Production noise
// only — parity tests inject the exact numpy x0 via ChainParams::noiseBin.
struct Rng {
    uint64_t s[4];
    static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
    void seed(uint64_t v) {
        auto sm = [&v]() -> uint64_t {
            uint64_t z = (v += 0x9E3779B97F4A7C15ULL);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            return z ^ (z >> 31);
        };
        for (int i = 0; i < 4; i++) s[i] = sm();
    }
    uint64_t next() {
        const uint64_t result = rotl(s[1] * 5, 7) * 9;
        const uint64_t t = s[1] << 17;
        s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3];
        s[2] ^= t; s[3] = rotl(s[3], 45);
        return result;
    }
    double uniform() { return (double)(next() >> 11) / (double)(1ULL << 53); }
    double normal() {
        double u1 = uniform();
        if (u1 < 1e-12) u1 = 1e-12;
        double u2 = uniform();
        return sqrt(-2.0 * log(u1)) * cos(2.0 * 3.14159265358979323846 * u2);
    }
};

// ---------------------------------------------------------------- WAV out
// Canonical 44-byte header, WAVE_FORMAT_IEEE_FLOAT (0x0003), 32-bit, stereo,
// 48 kHz — exactly what decoders.cpp's fmtTag==3 path consumes.
bool writeWavF32(const std::wstring& path, const float* L, const float* R,
                 size_t n, std::wstring* err) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) { if (err) *err = L"cannot create " + path; return false; }
    auto u16 = [&](unsigned v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); };
    auto u32 = [&](unsigned long v) {
        fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f);
        fputc((v >> 16) & 0xFF, f); fputc((v >> 24) & 0xFF, f);
    };
    unsigned long dataBytes = (unsigned long)n * 2 * 4;  // stereo float32
    fwrite("RIFF", 1, 4, f);
    u32(36 + dataBytes);
    fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f);
    u32(16);            // fmt chunk size
    u16(0x0003);        // WAVE_FORMAT_IEEE_FLOAT
    u16(2);             // channels
    u32(48000);         // sample rate
    u32(48000 * 2 * 4); // byte rate
    u16(2 * 4);         // block align
    u16(32);            // bits
    fwrite("data", 1, 4, f);
    u32(dataBytes);
    // Hard-clip to [-1,1] exactly like the reference chain's save_wav
    // (np.clip): unclipped >1.0 peaks DAC-clip into distortion on playback.
    auto clip = [](float v) { return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v); };
    std::vector<float> buf(n * 2);
    for (size_t i = 0; i < n; i++) { buf[2 * i] = clip(L[i]); buf[2 * i + 1] = clip(R[i]); }
    size_t written = fwrite(buf.data(), 4, buf.size(), f);
    fclose(f);
    if (written != buf.size()) {
        if (err) *err = L"short write " + path;
        return false;
    }
    return true;
}

// Turbo schedule — identical to verify_chain.py / the author's chain_test.py.
static const float kSched[8] = {1.0f, 0.9545454545454546f, 0.9f, 0.8333333333333334f,
                                0.75f, 0.6428571428571429f, 0.5f, 0.3f};

// Sessions are expensive to load (~13 s for the 9.7 GB of graphs). Cache them
// for the process lifetime: the first generation pays the load, later ones
// run in ~7 s. Reloads if the onnxDir changes.
struct SessionCache {
    OrtSession qwen, cond, dit, vae;
    bool ok = false;
    std::wstring dir;
};
SessionCache& sessCache() { static SessionCache c; return c; }

// Serializes load/release/preload. Inference itself is single-job (one queue
// thread), so it runs unlocked; this mutex only prevents a startup RAM-CACHE
// preload from racing a job's first-session load (double load = UB) or a
// release from yanking sessions under a runner.
std::mutex g_sessMtx;

std::wstring a2wL2(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

// Load (or reload) all four graphs. Caller holds g_sessMtx.
// Returns false + narrow err on failure.
bool loadSessionsLocked(const std::wstring& onnxDir, std::string* oerr) {
    SessionCache& sc = sessCache();
    auto loadOne = [&](OrtSession* s, const std::wstring& rel, const char* tag) -> bool {
        if (!s->load(onnxDir + rel, 0, oerr)) {
            *oerr = std::string(tag) + ": " + *oerr;
            return false;
        }
        return true;
    };
    if (!loadOne(&sc.qwen, L"\\encoders\\qwen3_embedding.onnx", "qwen3")) return false;
    if (!loadOne(&sc.cond, L"\\encoders\\condition_encoder_int8.onnx", "condition")) return false;
    if (!loadOne(&sc.dit, L"\\dit\\fp32\\dit_step.onnx", "dit")) return false;
    if (!loadOne(&sc.vae, L"\\vae\\vae_decoder.onnx", "vae")) return false;
    sc.dir = onnxDir;
    sc.ok = true;
    return true;
}

}  // namespace

bool sessionsLoaded() { return sessCache().ok; }

namespace {
// Caller holds g_sessMtx.
void releaseSessionsLocked() {
    SessionCache& sc = sessCache();
    if (!sc.ok) return;
    // destroy in reverse load order; each dtor frees its weights
    sc.vae.~OrtSession(); new (&sc.vae) OrtSession();
    sc.dit.~OrtSession(); new (&sc.dit) OrtSession();
    sc.cond.~OrtSession(); new (&sc.cond) OrtSession();
    sc.qwen.~OrtSession(); new (&sc.qwen) OrtSession();
    sc.ok = false;
    sc.dir.clear();
}
}  // namespace

void releaseSessions() {
    std::lock_guard<std::mutex> lk(g_sessMtx);
    releaseSessionsLocked();
}

bool preloadSessions(const std::wstring& onnxDir, std::wstring* err) {
    std::lock_guard<std::mutex> lk(g_sessMtx);
    SessionCache& sc = sessCache();
    std::string oerr;
    if (sc.ok && sc.dir == onnxDir) return true;
    if (sc.ok) releaseSessionsLocked();
    if (!loadSessionsLocked(onnxDir, &oerr)) {
        if (err) *err = a2wL2(oerr);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
bool chainReady(const std::wstring& onnxDir, const std::wstring& silenceBin,
                std::wstring* why) {
    const wchar_t* need[] = {
        (onnxDir + L"\\tokenizer\\tokenizer.json").c_str(),
        (onnxDir + L"\\encoders\\qwen3_embedding.onnx").c_str(),
        (onnxDir + L"\\encoders\\condition_encoder_int8.onnx").c_str(),
        (onnxDir + L"\\dit\\fp32\\dit_step.onnx").c_str(),
        (onnxDir + L"\\vae\\vae_decoder.onnx").c_str(),
        silenceBin.c_str(),
    };
    for (const wchar_t* p : need)
        if (!fileExists(p)) {
            if (why) *why = L"missing " + std::wstring(p);
            return false;
        }
    return true;
}

bool runChain(const ChainParams& p, const std::wstring& outWav, std::wstring* err) {
    auto prog = [&](int pct, const wchar_t* stage) {
        if (p.progress) p.progress(pct, stage);
    };
    auto cancelled = [&]() { return p.cancel && p.cancel->load(); };
    const int T = p.T;

    // ---- 1. tokenizer + text encode --------------------------------------
    prog(1, L"tokenize");
    Tokenizer tok;
    std::string terr;
    if (!tok.load(p.onnxDir + L"\\tokenizer\\tokenizer.json", &terr)) {
        if (err) *err = L"tokenizer: " + std::wstring(terr.begin(), terr.end());
        return false;
    }
    std::vector<long long> pid = tok.encode(p.prompt);
    std::vector<long long> lid = tok.encode(p.lyrics);
    if (pid.empty() || lid.empty()) {
        if (err) *err = L"tokenizer produced no ids";
        return false;
    }
    std::vector<int64_t> pids(pid.size()), lids(lid.size());
    for (size_t i = 0; i < pid.size(); i++) pids[i] = pid[i];
    for (size_t i = 0; i < lid.size(); i++) lids[i] = lid[i];
    std::vector<int64_t> pmask(pid.size(), 1), lmask(lid.size(), 1);

    // ---- 2. sessions (cached across runs; RAM-CACHE / FREE-IDLE policy) -----
    SessionCache& sc = sessCache();
    std::string oerr;
    if (!sc.ok || sc.dir != p.onnxDir) {
        std::lock_guard<std::mutex> lm(g_sessMtx);
        if (!sc.ok || sc.dir != p.onnxDir) {  // re-check: a preload may have landed
            prog(3, L"load models");
            if (!loadSessionsLocked(p.onnxDir, &oerr)) {
                if (err) *err = a2wL2(oerr);
                return false;
            }
        }
    }
    OrtSession& qwen = sc.qwen;
    OrtSession& cond = sc.cond;
    OrtSession& dit = sc.dit;
    OrtSession& vae = sc.vae;

    // ---- 3. text embeddings -------------------------------------------------
    prog(6, L"embed text");
    std::vector<OTensor> emb;
    std::vector<std::string> qOut = qwen.outputNames();
    if (qOut.empty()) { if (err) *err = L"qwen3: no outputs"; return false; }
    if (!qwen.run({{"input_ids", true, pids.data(), {1, (int64_t)pids.size()}},
                   {"attention_mask", true, pmask.data(), {1, (int64_t)pmask.size()}}},
                  {qOut[0]}, &emb, &oerr)) {
        if (err) *err = L"qwen3 run: " + std::wstring(oerr.begin(), oerr.end());
        return false;
    }
    std::vector<float> textH = emb[0].f32;
    int64_t nTok = (int64_t)pids.size();
    std::vector<float> textM(nTok, 1.0f);

    prog(8, L"embed lyrics");
    std::vector<OTensor> emb2;
    if (!qwen.run({{"input_ids", true, lids.data(), {1, (int64_t)lids.size()}},
                   {"attention_mask", true, lmask.data(), {1, (int64_t)lmask.size()}}},
                  {qOut[0]}, &emb2, &oerr)) {
        if (err) *err = L"qwen3 lyrics: " + std::wstring(oerr.begin(), oerr.end());
        return false;
    }
    std::vector<float> lyricH = emb2[0].f32;
    int64_t lTok = (int64_t)lids.size();
    std::vector<float> lyricM(lTok, 1.0f);

    // ---- 4. condition encoder ------------------------------------------------
    prog(10, L"condition");
    SilenceKit sk;
    if (!loadSilence(p.silenceBin, &sk, err)) return false;
    int referFrames = sk.frames < 750 ? sk.frames : 750;
    std::vector<float> refer((size_t)referFrames * 64);
    memcpy(refer.data(), sk.data.data(), refer.size() * 4);

    // feed only the inputs the graph actually declares (verify_chain.py does
    // the same name-filtering — some exports add refer_order, some don't)
    std::vector<std::string> condIn = cond.inputNames();
    std::vector<ITensor> feed;
    auto has = [&](const char* nm) {
        for (const auto& s : condIn) if (s == nm) return true;
        return false;
    };
    if (has("text_hidden_states"))
        feed.push_back({"text_hidden_states", false, textH.data(), {1, nTok, 1024}});
    if (has("text_attention_mask"))
        feed.push_back({"text_attention_mask", false, textM.data(), {1, nTok}});
    if (has("lyric_hidden_states"))
        feed.push_back({"lyric_hidden_states", false, lyricH.data(), {1, lTok, 1024}});
    if (has("lyric_attention_mask"))
        feed.push_back({"lyric_attention_mask", false, lyricM.data(), {1, lTok}});
    if (has("refer_audio"))
        feed.push_back({"refer_audio", false, refer.data(), {1, referFrames, 64}});
    std::vector<std::string> cOut = cond.outputNames();
    if (cOut.empty()) { if (err) *err = L"condition: no outputs"; return false; }
    std::vector<OTensor> condRes;
    if (!cond.run(feed, {cOut[0]}, &condRes, &oerr)) {
        if (err) *err = L"condition run: " + std::wstring(oerr.begin(), oerr.end());
        return false;
    }
    std::vector<float> encH = condRes[0].f32;
    // encH shape: [1, L, D] — D is 2048 for the community export (verify: (1,51,2048))
    std::vector<int64_t> encShape = condRes[0].shape;
    if (encShape.size() != 3) { if (err) *err = L"condition: unexpected rank"; return false; }
    int64_t encL = encShape[1];

    // ---- 5. context latents [T,128] = [silence prefix | ones] ------------------
    if (T > sk.frames) { if (err) *err = L"T exceeds silence kit frames"; return false; }
    std::vector<float> ctx((size_t)T * 128);
    for (int f = 0; f < T; f++) {
        memcpy(&ctx[(size_t)f * 128], &sk.data[(size_t)f * 64], 64 * 4);
        for (int c = 0; c < 64; c++) ctx[(size_t)f * 128 + 64 + c] = 1.0f;
    }

    // ---- 6. init noise x0 [T,64] ----------------------------------------------
    prog(12, L"init noise");
    std::vector<float> x((size_t)T * 64);
    if (p.useInjectedNoise) {
        std::vector<char> raw;
        if (!readWholeFile(p.noiseBin, &raw, err)) return false;
        if (raw.size() < (size_t)T * 64 * 4) {
            if (err) *err = L"noise bin too small";
            return false;
        }
        memcpy(x.data(), raw.data(), (size_t)T * 64 * 4);
    } else {
        Rng rng;
        rng.seed((uint64_t)p.seed * 0x9E3779B97F4A7C15ULL + 0x1234567ULL);
        for (auto& v : x) v = (float)rng.normal();
    }

    // ---- 7. DiT: 8-step Euler --------------------------------------------------
    std::vector<float> timestep(1);
    for (int i = 0; i < 8; i++) {
        if (cancelled()) { if (err) *err = L"cancelled"; return false; }
        prog(14 + i * 9, L"diffusion step");
        timestep[0] = kSched[i];
        std::vector<OTensor> vOut;
        std::vector<std::string> dOut = dit.outputNames();
        if (dOut.empty()) { if (err) *err = L"dit: no outputs"; return false; }
        if (!dit.run({{"hidden_states", false, x.data(), {1, T, 64}},
                      {"timestep", false, timestep.data(), {1}},
                      {"encoder_hidden_states", false, encH.data(), {1, encL, 2048}},
                      {"context_latents", false, ctx.data(), {1, T, 128}}},
                     {dOut[0]}, &vOut, &oerr)) {
            if (err) *err = L"dit step: " + std::wstring(oerr.begin(), oerr.end());
            return false;
        }
        const std::vector<float>& v = vOut[0].f32;
        if (v.size() != x.size()) { if (err) *err = L"dit: output size mismatch"; return false; }
        float tNext = (i < 7) ? kSched[i + 1] : 0.0f;
        float dt = kSched[i] - tNext;
        for (size_t k = 0; k < x.size(); k++) x[k] -= v[k] * dt;
    }

    // ---- 8. VAE decode -------------------------------------------------------------
    prog(88, L"vae decode");
    // latents = transpose(x, (0,2,1)): [1,64,T] — lat[c*T + f] = x[f*64 + c]
    std::vector<float> lat((size_t)64 * T);
    for (int f = 0; f < T; f++)
        for (int c = 0; c < 64; c++)
            lat[(size_t)c * T + f] = x[(size_t)f * 64 + c];
    std::vector<OTensor> aud;
    std::vector<std::string> vOut = vae.outputNames();
    if (vOut.empty()) { if (err) *err = L"vae: no outputs"; return false; }
    if (!vae.run({{"latents", false, lat.data(), {1, 64, T}}}, {vOut[0]}, &aud, &oerr)) {
        if (err) *err = L"vae run: " + std::wstring(oerr.begin(), oerr.end());
        return false;
    }
    // audio [1,2,N]
    const std::vector<float>& a = aud[0].f32;
    if (aud[0].shape.size() != 3 || aud[0].shape[1] != 2) {
        if (err) *err = L"vae: unexpected output rank/channels";
        return false;
    }
    size_t N = aud[0].shape[2];
    if (a.size() != 2 * N) { if (err) *err = L"vae: output size mismatch"; return false; }

    // ---- 9. WAV ----------------------------------------------------------------------
    prog(97, L"write wav");
    if (!writeWavF32(outWav, a.data(), a.data() + N, N, err)) return false;
    prog(100, L"done");
    return true;
}

}  // namespace kernel
