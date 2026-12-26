// MEQUAVAMP - internal C++ AceStep engine: the native ONNX kernel.
// Runs the verified DiT chain (src/kernel/chain — parity corr 1.000000 vs the
// Python reference) IN-PROCESS. Speaks the exact same file protocol as the
// Python worker (status.json heartbeat, done/failed job results under
// %APPDATA%\Mequavamp\ace) so Studio, takes and the agent need no changes.
// v1 scope: fast tier (turbo 2B DiT, fp32 export), fixed 10 s (T=250 — the
// exported graphs are statically shaped; longer durations stay on the PY
// worker), DiT-only chain (LM glue = phase B).
#include "acecpp.h"
#include "ace.h"
#include "common.h"
#include "kernel/chain.h"
#include <windows.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace acecpp {
namespace {

constexpr bool kKernelBuilt = true;

// ------------------------------------------------------------------ helpers
std::string w2aL(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::wstring a2wL(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

std::wstring iniDir() {
    std::wstring j = ace::jobsDir();  // %APPDATA%\Mequavamp\ace
    size_t p = j.find_last_of(L"\\");
    return (p == std::wstring::npos) ? j : j.substr(0, p);
}

// ONNX export root: ini [Main] AceOnnx, else J:\AceStep\onnx-community,
// else <models parent>\onnx-community (J:\AceStep\models -> J:\AceStep\...).
std::wstring onnxDir() {
    wchar_t b[512] = L"";
    GetPrivateProfileStringW(L"Main", L"AceOnnx", L"", b, 512, iniDir().c_str());
    std::wstring d = b;
    if (d.empty()) d = L"J:\\AceStep\\onnx-community";
    if (GetFileAttributesW(d.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring m = ace::dirModels();
        size_t p = m.find_last_of(L"\\");
        if (p != std::wstring::npos) {
            std::wstring alt = m.substr(0, p) + L"\\onnx-community";
            if (GetFileAttributesW(alt.c_str()) != INVALID_FILE_ATTRIBUTES) return alt;
        }
    }
    return d;
}

std::wstring silenceBin() { return onnxDir() + L"\\verify\\silence_ref.bin"; }

std::string jsonEsc(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) {
            char b[8];
            snprintf(b, sizeof(b), "\\u%04x", (unsigned)(unsigned char)c);
            o += b;
        } else o += c;
    }
    return o;
}

void writeFileAtom(const std::wstring& path, const std::string& text) {
    std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    _wremove(path.c_str());
    _wrename(tmp.c_str(), path.c_str());
}

// ---------------------------------------------------------------- job state
std::atomic<bool> g_busy{false};
std::atomic<bool> g_cancel{false};
std::atomic<int> g_pct{0};
std::mutex g_mtx;
std::string g_state = "idle";
std::string g_desc;

void setStatus(const std::string& state, int pct, const std::wstring& desc,
               const std::string& dit = "onnx-dit-fp32") {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_state = state;
        g_desc = w2aL(desc);
    }
    g_pct = pct;
    double now = (double)time(nullptr);
    std::string j = "{\"state\":\"" + state + "\",\"desc\":\"" + jsonEsc(g_desc) + "\",\"msg\":\"\","
                    "\"dit\":\"" + dit + "\",\"lm\":null,\"pct\":" + std::to_string(pct) +
                    ",\"vram_mb\":0,\"ts\":" + std::to_string(now) + "}";
    writeFileAtom(ace::jobsDir() + L"\\status.json", j);
}

// ------------------------------------------------------------- job thread
void jobThread(std::string caption, std::string lyrics, long long seed,
               std::wstring outPath, std::string id) {
    ULONGLONG wall0 = GetTickCount64();
    setStatus("loading", 0, L"loading models (first run ~13 s)");
    kernel::ChainParams p;
    p.onnxDir = onnxDir();
    p.silenceBin = silenceBin();
    p.prompt = caption;
    p.lyrics = lyrics;
    p.seed = seed;
    p.T = 250;  // 10 s @ 25 Hz — graphs are statically shaped (v1)
    p.cancel = &g_cancel;
    p.progress = [&](int pct, const std::wstring& stage) {
        setStatus("generating", pct, stage);
    };
    std::wstring err;
    bool ok = kernel::runChain(p, outPath, &err);
    double secs = (double)(GetTickCount64() - wall0) / 1000.0;
    char secsB[32];
    snprintf(secsB, sizeof(secsB), "%.1f", secs);
    if (ok) {
        std::string done = "{\"id\":\"" + jsonEsc(id) + "\",\"ok\":true,\"files\":[\"" +
            jsonEsc(w2aL(outPath)) + "\"],\"seeds\":[" + std::to_string(seed) + "],\"bpm\":null,"
            "\"duration\":10.0,\"keyscale\":null,\"tier\":\"fast-cpp\",\"dit\":\"onnx-dit-fp32\","
            "\"lm\":null,\"secs\":" + secsB + "}";
        writeFileAtom(ace::jobsDir() + L"\\done\\" + a2wL(id.c_str()) + L".json", done);
        setStatus("idle", 0, L"ready");
    } else {
        std::string failed = "{\"id\":\"" + jsonEsc(id) + "\",\"ok\":false,\"error\":\"" +
            jsonEsc(w2aL(err)) + "\"}";
        writeFileAtom(ace::jobsDir() + L"\\failed\\" + a2wL(id.c_str()) + L".json", failed);
        setStatus("error", 0, err);
    }
    g_busy = false;
}

// availability cache: chainReady is ~6 file stats (J:) — never per-frame.
std::atomic<ULONGLONG> g_availCheck{0};
std::atomic<bool> g_availCached{false};

}  // namespace

// ------------------------------------------------------------------- API
Status status() {
    Status s;
    s.available = kKernelBuilt;
    std::lock_guard<std::mutex> lk(g_mtx);
    s.state = g_state;
    s.desc = g_desc;
    s.pct = g_pct;
    return s;
}

bool available() {
    if (!kKernelBuilt) return false;
    ULONGLONG now = GetTickCount64();
    if (now - g_availCheck > 10000 || !g_availCached) {
        std::wstring why;
        bool ok = kernel::chainReady(onnxDir(), silenceBin(), &why);
        g_availCached = ok;
        g_availCheck = now;
    }
    return g_availCached;
}

std::string backend() { return kKernelBuilt ? "onnxruntime-cpu" : "none"; }

bool queueGenerate(const mj::Ptr& params, const std::wstring& outPath, std::string* err) {
    std::wstring why;
    if (!kernel::chainReady(onnxDir(), silenceBin(), &why)) {
        if (err) *err = "onnx engine files missing (" + w2aL(why) +
                        ") — SETUP > download onnx-internal-engine";
        return false;
    }
    bool expected = false;
    if (!g_busy.compare_exchange_strong(expected, true)) {
        if (err) *err = "internal engine busy";
        return false;
    }
    std::string caption = params ? params->getS("caption") : std::string();
    std::string lyrics = params ? params->getS("lyrics") : std::string();
    bool instr = params ? params->getB("instrumental", false) : false;
    if (instr) lyrics = "[Instrumental]";
    long long seed;
    if (params && params->find("seed")) seed = (long long)params->getN("seed");
    else seed = (long long)(GetTickCount64() & 0xFFFFFFFFull);  // ACE seeds are uint32
    // job id = outPath stem (main.cpp builds "cppHHMMSS-tick")
    std::wstring idW;
    {
        size_t s = outPath.find_last_of(L"\\/");
        idW = (s == std::wstring::npos) ? outPath : outPath.substr(s + 1);
        size_t d = idW.find_last_of(L'.');
        if (d != std::wstring::npos) idW = idW.substr(0, d);
    }
    g_cancel = false;
    std::string id = w2aL(idW);
    std::thread(jobThread, caption, lyrics, seed, outPath, id).detach();
    return true;
}

void cancel() { g_cancel = true; }

}  // namespace acecpp
