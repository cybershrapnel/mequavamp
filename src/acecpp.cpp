// MEQUAVAMP - internal C++ AceStep engine: the native ONNX kernel.
// Runs the verified DiT chain (src/kernel/chain — parity corr 1.000000 vs the
// Python reference) IN-PROCESS. Speaks the exact same file protocol as the
// Python worker (status.json heartbeat, done/failed job results under
// %APPDATA%\Mequavamp\ace) so Studio, takes and the agent need no changes.
//
// Queue: jobs are processed sequentially by one worker thread; queueGenerate
// enqueues and returns immediately. Model-memory policy (ini [Main]):
//   AceRamCache=1  keep/warm the sessions (~10 GB host RAM) for fast reloads
//   AceFreeIdle=1  release the sessions when the queue drains (FREE-on-idle)
// v1 scope: fast tier (turbo 2B DiT, fp32 export), fixed 10 s (T=250 — the
// exported graphs are statically shaped; longer durations stay on the PY
// worker), DiT-only chain (LM glue = phase B).
#include "acecpp.h"
#include "ace.h"
#include "common.h"
#include "kernel/chain.h"
#include "kernel/ort_session.h"
#include <windows.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>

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
    // Full ini FILE path (GetPrivateProfileStringW needs a file, not a dir —
    // passing the directory made every policy read silently return the
    // default, which broke FREE-on-idle).
    std::wstring j = ace::jobsDir();  // %APPDATA%\Mequavamp\ace
    size_t p = j.find_last_of(L"\\");
    std::wstring dir = (p == std::wstring::npos) ? j : j.substr(0, p);
    return dir + L"\\mequavamp.ini";
}

int iniInt(const wchar_t* key, int def) {
    wchar_t b[16] = L"";
    GetPrivateProfileStringW(L"Main", key, L"", b, 16, iniDir().c_str());
    return b[0] ? _wtoi(b) : def;
}
bool policyFreeIdle() { return iniInt(L"AceFreeIdle", 0) != 0; }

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
std::atomic<bool> g_cancel{false};
std::atomic<int> g_pct{0};
std::atomic<bool> g_hold{false};        // orchestrator: pause queue processing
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

// ---- cross-app GPU lock (C++ port of ace/worker.py's gpu_* protocol;
// docs/GPU_ORCHESTRATOR.md). The engine used to be CPU-only and never
// contended; with the CUDA EP it acquires/refreshes/releases the shared
// lock exactly like the Python worker so ltx-strata & co. never OOM it.
std::wstring orchDir() {
    wchar_t p[MAX_PATH] = L"";
    DWORD n = GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH - 1);
    std::wstring d = (n > 0 && n < (DWORD)(MAX_PATH - 1)) ? std::wstring(p) : std::wstring(L".");
    return d + L"\\gpu-orch";
}
double epochNow() { return (double)time(nullptr); }

struct OwnerLock { bool present = false; std::string owner; double ts = 0, ttl = 240; };
OwnerLock readOwner() {
    OwnerLock o;
    std::wstring f = orchDir() + L"\\gpu-owner.json";
    FILE* fh = _wfopen(f.c_str(), L"rb");
    if (!fh) return o;
    std::string text;
    char buf[4096];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), fh)) > 0) text.append(buf, r);
    fclose(fh);
    mj::Ptr v; std::string e;
    if (!mj::parse(text, v, e) || !v || !v->isObj()) return o;
    o.present = true;
    o.owner = v->getS("owner");
    o.ts = v->getN("ts", 0);
    o.ttl = v->getN("ttl", 240);
    return o;
}
void writeOwner(const char* owner) {  // owner=null writes {"owner":null}
    std::wstring d = orchDir();
    CreateDirectoryW(d.c_str(), nullptr);
    std::string j = std::string("{\"owner\":") + (owner ? ("\"" + std::string(owner) + "\"") : "null") +
                    ",\"ts\":" + std::to_string(epochNow()) + ",\"ttl\":240}";
    writeFileAtom(d + L"\\gpu-owner.json", j);
}
bool gpuPeerFresh(std::string* peer) {
    OwnerLock o = readOwner();
    if (!o.present || o.owner.empty() || o.owner == "mequavamp") return false;
    if (epochNow() - o.ts <= o.ttl) { if (peer) *peer = o.owner; return true; }
    return false;
}
bool gpuAcquire() {
    OwnerLock o = readOwner();
    if (o.present && !o.owner.empty() && o.owner != "mequavamp" &&
        epochNow() - o.ts <= o.ttl)
        return false;                       // a live peer holds it
    writeOwner("mequavamp");
    return true;
}
void gpuRefresh() {
    OwnerLock o = readOwner();
    if (o.present && o.owner == "mequavamp") writeOwner("mequavamp");
}
void gpuRelease() {
    OwnerLock o = readOwner();
    if (o.present && o.owner == "mequavamp") writeOwner(nullptr);
}
// Wait until we hold the GPU (peer released / lock stale), heartbeating via
// onWait(peer) each poll so status.json stays <12 s fresh. Honors cancel +
// hold; force-takes after 1800 s so a hung peer can't deadlock us.
bool gpuWaitForTurn(const std::function<void(const std::string&)>& onWait) {
    double t0 = epochNow();
    while (true) {
        if (g_cancel.load()) return false;
        if (g_hold.load()) { Sleep(250); continue; }
        if (gpuAcquire()) return true;
        std::string peer;
        gpuPeerFresh(&peer);
        if (onWait) onWait(peer);
        if (epochNow() - t0 >= 1800.0) { writeOwner("mequavamp"); return true; }
        Sleep(2000);
    }
}

// ---- the queue -------------------------------------------------------------
struct QJob {
    std::string id;
    std::string caption;   // display text
    std::string lyrics;
    std::string language = "unknown";  // vocal_language for the lyrics template
    int durationSec = 10;
    long long seed = 0;
    std::wstring outPath;
    std::string title;          // user-chosen name (recorded in the done json)
    bool instrumental = false;
};
std::vector<QJob> g_q;
std::mutex g_qmtx;
bool g_threadRunning = false;   // guarded by g_qmtx
// The RUNNING job is tracked separately: runQueue pops it from g_q at start,
// so queueSnapshot() (which reads g_q) would otherwise hide the runner and
// mislabel the first QUEUED job as "generating".
struct CurJob { bool has = false; QJob job; };
CurJob g_cur;                   // guarded by g_qmtx

void setStatusWide(int pct, const std::wstring& desc) {
    setStatus("generating", pct, desc);
}

void runQueue() {
    std::wstring err;
    while (true) {
        if (g_hold.load()) { Sleep(250); continue; }  // orchestrator hold
        QJob job;
        {
            std::lock_guard<std::mutex> lk(g_qmtx);
            if (g_q.empty()) break;
            job = g_q.front();
            g_q.erase(g_q.begin());
            g_cur = { true, job };
        }
        g_cancel = false;
        ULONGLONG wall0 = GetTickCount64();
        setStatusWide(5, L"job " + a2wL(job.id.c_str()) + L": " + a2wL(job.caption.c_str()));
        // GPU jobs coordinate through the shared lock (CPU jobs never contend).
        // Held across the whole run, refreshed from the progress callback.
        bool heldLock = false;
        if (kernel::useGpu()) {
            heldLock = gpuWaitForTurn([&](const std::string& peer) {
                std::wstring w = peer.empty() ? std::wstring(L"GPU busy - waiting")
                                              : L"waiting for GPU (peer: " + a2wL(peer.c_str()) + L")";
                setStatus("waiting_gpu", 0, w);
            });
            if (g_cancel.load()) {  // cancelled while waiting for the GPU
                std::string failed = "{\"id\":\"" + jsonEsc(job.id) + "\",\"ok\":false,\"error\":\"cancelled\"}";
                writeFileAtom(ace::jobsDir() + L"\\failed\\" + a2wL(job.id.c_str()) + L".json", failed);
                setStatus("error", 0, L"cancelled");
                std::lock_guard<std::mutex> lk(g_qmtx);
                g_cur = { false, QJob() };
                continue;
            }
        }

        kernel::ChainParams p;
        p.onnxDir = onnxDir();
        p.silenceBin = silenceBin();
        p.prompt = job.caption;
        p.lyrics = job.lyrics;
        p.language = job.language;
        p.durationSec = job.durationSec;
        p.seed = job.seed;
        // 25 latent frames per second (1920 audio samples per frame @48k);
        // the dynamic-T graph handles the full 5..600 s range. T=375 (15 s)
        // is skipped — it hits a RoPE mask-shape quirk in the export; the
        // kernel falls back to the static 10 s graph for that one value.
        p.T = (int)(job.durationSec * 25.0 + 0.5);
        if (p.T < 250) p.T = 250;   // spec minimum 10 s = T 250 (graphs verified >= 250)
        if (p.T > 15000) p.T = 15000;
        if (p.T % 2) p.T -= 1;      // odd T breaks RoPE/halving (old 375->374 quirk, generalized)
        p.preferDynDiT = true;
        p.cancel = &g_cancel;
        p.progress = [&](int pct, const std::wstring& stage) {
            if (heldLock) gpuRefresh();   // keep the shared GPU lock fresh
            setStatusWide(pct, stage);
        };
        std::wstring rerr;
        bool ok = kernel::runChain(p, job.outPath, &rerr);
        if (g_cancel.load()) rerr = L"cancelled";
        char secsB[32];
        snprintf(secsB, sizeof(secsB), "%.1f", (double)(GetTickCount64() - wall0) / 1000.0);
        if (ok) {
            std::string done = "{\"id\":\"" + jsonEsc(job.id) + "\",\"ok\":true,\"files\":[\"" +
                jsonEsc(w2aL(job.outPath)) + "\"],\"seeds\":[" + std::to_string(job.seed) + "],\"bpm\":null,"
                "\"duration\":" + std::to_string(job.durationSec) + ",\"keyscale\":null,\"tier\":\"fast-cpp\","
                "\"dit\":\"onnx-dit-fp32\",\"lm\":null,\"secs\":" + secsB +
                ",\"title\":\"" + jsonEsc(job.title) + "\""
                ",\"caption\":\"" + jsonEsc(job.caption) + "\""
                ",\"lyrics\":\"" + jsonEsc(job.lyrics) + "\""
                ",\"instrumental\":" + (job.instrumental ? "true" : "false") + "}";
            writeFileAtom(ace::jobsDir() + L"\\done\\" + a2wL(job.id.c_str()) + L".json", done);
        } else {
            std::string failed = "{\"id\":\"" + jsonEsc(job.id) + "\",\"ok\":false,\"error\":\"" +
                jsonEsc(w2aL(rerr)) + "\"}";
            writeFileAtom(ace::jobsDir() + L"\\failed\\" + a2wL(job.id.c_str()) + L".json", failed);
            setStatus("error", 0, rerr);
        }
        if (heldLock) gpuRelease();
        static std::string s_loggedWhy;
        std::string whyNow = kernel::gpuWhy();
        if (whyNow != s_loggedWhy) {
            s_loggedWhy = whyNow;
            if (!whyNow.empty()) logLine(L"ace: GPU compute fell back to CPU - " + a2wL(whyNow.c_str()));
        }
        {
            std::lock_guard<std::mutex> lk(g_qmtx);
            g_cur = { false, QJob() };
        }
    }
    // queue drained — apply the idle memory policy
    if (policyFreeIdle()) {
        if (kernel::sessionsLoaded()) {
            kernel::releaseSessions();
            setStatus("idle", 0, L"sessions freed (free-on-idle)");
        } else {
            setStatus("idle", 0, L"ready");
        }
    } else {
        setStatus("idle", 0, kernel::sessionsLoaded() ? L"ready (models cached in RAM)" : L"ready");
    }
    std::lock_guard<std::mutex> lk(g_qmtx);
    g_threadRunning = false;
    if (!g_q.empty() && !g_hold.load()) {
        g_threadRunning = true;
        std::thread(runQueue).detach();  // handoff: something arrived mid-drain
    }
}

void ensureThreadLocked() {  // caller holds g_qmtx
    if (!g_threadRunning && !g_q.empty() && !g_hold.load()) {
        g_threadRunning = true;
        std::thread(runQueue).detach();
    }
}

// availability cache: chainReady is ~6 file stats (J:) — never per-frame.
std::atomic<ULONGLONG> g_availCheck{0};
std::atomic<bool> g_availCached{false};

}  // namespace

// ---------------------------------------------------------------- model folders
std::wstring onnxDirPath() { return onnxDir(); }

void setOnnxDir(const std::wstring& dir) {
    WritePrivateProfileStringW(L"Main", L"AceOnnx", dir.c_str(), iniDir().c_str());
}

bool onnxReady(std::wstring* why) {
    std::wstring d = onnxDir();
    return kernel::chainReady(d, d + L"\\verify\\silence_ref.bin", why);
}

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

std::string backend() { return kKernelBuilt ? (kernel::gpuActive() ? "onnxruntime-gpu" : "onnxruntime-cpu") : "none"; }

bool queueGenerate(const mj::Ptr& params, const std::wstring& outPath, std::string* err) {
    std::wstring why;
    if (!kernel::chainReady(onnxDir(), silenceBin(), &why)) {
        if (err) *err = "onnx engine files missing (" + w2aL(why) +
                        ") — SETUP > download onnx-internal-engine";
        return false;
    }
    std::string caption = params ? params->getS("caption") : std::string();
    std::string lyrics = params ? params->getS("lyrics") : std::string();
    bool instr = params ? params->getB("instrumental", false) : false;
    if (instr) lyrics = "[Instrumental]";
    // v1 guard: the DiT-only kernel CONDITION *** lyric text — empty lyrics
    // (or the "[Instrumental]" marker, which this chain has no LM to interpret)
    // condition the encoder degenerately and the VAE decodes muddy junk
    // (verified: same degraded profile in the Python community chain too).
    // Refuse loudly instead of shipping garbage; point at the PY engine,
    // which runs the full pipeline (LM handles instrumental + lyrics-free).
    if (instr || lyrics.empty()) {
        if (err) *err = instr
            ? "internal engine v1 (DiT-only) can't do INSTRUMENTAL yet — "
              "the kernel conditions on lyric text and has no LM glue. "
              "Switch ENGINE to PY for instrumental, or type lyrics for C++."
            : "internal engine v1 (DiT-only) needs LYRIC TEXT — the LYRICS box "
              "is empty and this chain conditions on lyrics (no LM glue yet). "
              "Type lyrics, or switch ENGINE to PY for lyrics-free generation.";
        return false;
    }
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
    std::string language = params ? params->getS("vocal_language", "unknown") : "unknown";
    if (language.empty()) language = "unknown";
    // duration: -1/absent = auto (10 s default, matching the PY worker's
    // fallback); clamp to ACE-Step's supported 5..600 s range (Studio's DUR
    // control offers up to 300). Longer = proportionally slower on CPU.
    int durSec = 10;
    if (params && params->find("duration")) {
        double d = params->getN("duration", -1);
        if (d > 0) durSec = (int)(d + 0.5);
    }
    if (durSec < 10) durSec = 10;   // ACE-Step spec: 10..600 s (graphs verified from T=250)
    if (durSec > 600) durSec = 600;
    QJob j;
    j.id = w2aL(idW.c_str());
    j.caption = caption.empty() ? j.id : caption;
    if (j.caption.size() > 60) j.caption = j.caption.substr(0, 57) + "...";
    j.lyrics = lyrics;
    j.language = language;
    j.durationSec = durSec;
    j.seed = seed;
    j.outPath = outPath;
    j.title = params ? params->getS("title") : std::string();
    j.instrumental = params && params->getB("instrumental", false);
    {
        std::lock_guard<std::mutex> lk(g_qmtx);
        g_q.push_back(j);
        ensureThreadLocked();
    }
    return true;
}

void cancel() { g_cancel = true; }

std::vector<JobInfo> queueSnapshot() {
    std::vector<JobInfo> out;
    if (!kKernelBuilt) return out;
    std::lock_guard<std::mutex> lk(g_qmtx);
    if (g_cur.has) {  // the running job first, with its live progress
        JobInfo ji;
        ji.id = g_cur.job.id;
        ji.caption = g_cur.job.caption;
        ji.seed = g_cur.job.seed;
        ji.state = "generating";
        ji.pct = g_pct.load();
        out.push_back(std::move(ji));
    }
    for (size_t i = 0; i < g_q.size(); i++) {
        JobInfo ji;
        ji.id = g_q[i].id;
        ji.caption = g_q[i].caption;
        ji.seed = g_q[i].seed;
        ji.state = "queued";
        ji.pct = 0;
        out.push_back(std::move(ji));
    }
    return out;
}

bool queueBusy() {
    std::lock_guard<std::mutex> lk(g_qmtx);
    return g_threadRunning || !g_q.empty() || g_cur.has;
}

int queueDepth() {
    std::lock_guard<std::mutex> lk(g_qmtx);
    return (int)g_q.size() + (g_cur.has ? 1 : 0);
}

bool sessionsResident() { return kKernelBuilt && kernel::sessionsLoaded(); }

void preloadAsync() {
    if (!kKernelBuilt || kernel::sessionsLoaded()) return;
    if (queueBusy()) return;  // never race a running job for the session cache
    std::wstring dir = onnxDir();
    std::thread([dir]() {
        std::wstring err;
        // Status writes are suppressed while a job owns the engine — a
        // preload that outlives its idle guard must not clobber live state.
        if (!queueBusy()) setStatus("loading", 0, L"preloading models (RAM cache)");
        bool ok = kernel::preloadSessions(dir, &err);
        if (!queueBusy()) {
            if (ok) setStatus("idle", 0, L"ready (models cached in RAM)");
            else setStatus("error", 0, err);
        }
    }).detach();
}

bool releaseNow() {
    if (!kKernelBuilt) return false;
    if (queueBusy()) return false;  // never yank sessions under a running job
    if (!kernel::sessionsLoaded()) return true;
    kernel::releaseSessions();
    setStatus("idle", 0, L"sessions freed");
    return true;
}

void setHold(bool hold) {
    g_hold = hold;
    if (!hold) {
        // Resume: jobs queued while held never got a runner thread
        // (ensureThreadLocked refuses to spawn under hold) — waking the
        // queue on release is what actually starts them.
        std::lock_guard<std::mutex> lk(g_qmtx);
        ensureThreadLocked();
    }
}
bool held() { return g_hold.load(); }

// ---- compute device (GPU default; CPU fallback) ----
void initCompute() {
    // cublas/cudart/cudnn live in torch's lib dir (the ACE-Step venv); the
    // kernel prepends it to PATH before the first CUDA probe.
    wchar_t b[512] = L"";
    GetPrivateProfileStringW(L"Main", L"AceTorchLib", L"", b, 512, iniDir().c_str());
    std::wstring tl = b;
    if (tl.empty()) tl = L"J:\\AceStep\\ACE-Step-1.5\\.venv\\Lib\\site-packages\\torch\\lib";
    kernel::setTorchLibDir(tl);
    kernel::setUseGpu(iniInt(L"AceCppGpu", 1) != 0);  // GPU is the default
}

void setGpu(bool on) {
    WritePrivateProfileStringW(L"Main", L"AceCppGpu", on ? L"1" : L"0", iniDir().c_str());
    kernel::setUseGpu(on);
    if (kernel::sessionsLoaded()) kernel::releaseSessions();  // re-resolve device
}

bool gpuWanted() { return kernel::useGpu(); }
bool gpuActive() { return kernel::gpuActive(); }
std::string gpuWhy() { return kernel::gpuWhy(); }

}  // namespace acecpp
