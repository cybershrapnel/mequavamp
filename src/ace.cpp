// MEQUAVAMP - ACE-Step generation bridge implementation
#include "ace.h"
#include "acecpp.h"
#include "common.h"
#include <cstdlib>
#include <cctype>
#include <cwchar>
#include <cstdio>
#include <cstring>
#include <thread>
#include <atomic>

namespace ace {
namespace {

std::wstring g_repo   = L"J:\\AceStep\\ACE-Step-1.5";
std::wstring g_models = L"J:\\AceStep\\models";
std::wstring g_out    = L"J:\\AceStep\\outputs";

HANDLE g_hProc = nullptr;
DWORD  g_procId = 0;
double g_spawnTime = 0;
int    g_jobSeq = 0;

double nowEpoch() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (double)u.QuadPart / 1e7 - 11644473600.0;
}

std::wstring exedir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    std::wstring p = (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(buf[0]))) ? std::wstring(buf, n) : std::wstring(L".");
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring(L".") : p.substr(0, s);
}

// Is `pid` a live python process? (pid-reuse guard for the worker lock file)
bool pidAliveIsPython(DWORD pid) {
    if (!pid || pid == GetCurrentProcessId()) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    bool py = false;
    wchar_t img[MAX_PATH * 2];
    DWORD n = (DWORD)(sizeof(img) / sizeof(img[0]));
    if (QueryFullProcessImageNameW(h, 0, img, &n)) {
        std::wstring w(img, n);
        py = lowerWide(w).find(L"python") != std::wstring::npos;
    }
    CloseHandle(h);
    return py;
}

void takeFromJson(const mj::Ptr& v, const std::wstring& fallbackId, std::vector<Take>* out) {
    std::string id = v->getS("id");
    if (id.empty()) id = wtou8(fallbackId);
    const mj::Ptr* filesP = v->find("files");
    if (!filesP || !(*filesP)->isArr()) return;
    const mj::Ptr* seedsP = v->find("seeds");
    int bpm = (int)v->getN("bpm");
    double dur = v->getN("duration"), secs = v->getN("secs");
    std::string ks = v->getS("keyscale"), tier = v->getS("tier");
    std::string dit = v->getS("dit"), lm = v->getS("lm");
    std::string cap = v->getS("caption"), lyr = v->getS("lyrics"), ttl = v->getS("title");
    bool instr = v->getB("instrumental", false);
    auto& files = (*filesP)->arr;
    for (size_t i = 0; i < files.size(); i++) {
        if (!files[i] || !files[i]->isStr()) continue;
        Take t;
        t.id = (files.size() > 1) ? (id + "#" + std::to_string(i)) : id;
        t.file = files[i]->str;
        if (seedsP && (*seedsP)->isArr() && i < (*seedsP)->arr.size() && (*seedsP)->arr[i]->isNum())
            t.seed = (long long)(*seedsP)->arr[i]->num;
        t.bpm = bpm; t.duration = dur; t.secs = secs;
        t.keyscale = ks; t.tier = tier; t.dit = dit; t.lm = lm;
        t.prompt = cap; t.lyrics = lyr; t.instrumental = instr; t.title = ttl;
        out->push_back(t);
    }
}

}  // namespace

// --------------------------------------------------------------- directories
void setDirs(const std::wstring& repo, const std::wstring& models, const std::wstring& out) {
    if (!repo.empty()) g_repo = repo;
    if (!models.empty()) g_models = models;
    if (!out.empty()) g_out = out;
}
std::wstring dirRepo()   { return g_repo; }
std::wstring dirModels() { return g_models; }
std::wstring dirOut()    { return g_out; }
std::wstring jobsDir()   { return appDataDir() + L"\\ace"; }
std::wstring workerPy()  { return exedir() + L"\\ace\\worker.py"; }
std::wstring pythonExe() { return g_repo + L"\\.venv\\Scripts\\python.exe"; }

void ensureDirs() {
    std::wstring d = jobsDir();
    CreateDirectoryW(d.c_str(), nullptr);
    CreateDirectoryW((d + L"\\incoming").c_str(), nullptr);
    CreateDirectoryW((d + L"\\done").c_str(), nullptr);
    CreateDirectoryW((d + L"\\failed").c_str(), nullptr);
    CreateDirectoryW(g_out.c_str(), nullptr);
}

// ------------------------------------------------------------- worker process
bool workerAlive() {
    if (!g_hProc) {
        // No child process: the internal C++ engine may be generating —
        // it heartbeats through the same status.json.
        Status st = readStatus();
        if (st.fileOk && (nowEpoch() - st.ts) < 12.0 &&
            (st.state == "generating" || st.state == "loading" || st.state == "boot"))
            return true;
        return false;
    }
    if (WaitForSingleObject(g_hProc, 0) == WAIT_OBJECT_0) {
        CloseHandle(g_hProc);
        g_hProc = nullptr;
        g_procId = 0;
        return false;
    }
    Status st = readStatus();
    if (st.fileOk) return (nowEpoch() - st.ts) < 12.0;
    return (nowEpoch() - g_spawnTime) < 25.0;  // just spawned, file not up yet
}

void stopWorker() {
    if (g_hProc) {
        TerminateProcess(g_hProc, 0);
        WaitForSingleObject(g_hProc, 2000);
        CloseHandle(g_hProc);
        g_hProc = nullptr;
        g_procId = 0;
    }
    // orphan from a previous run (player restarted while the worker lived)
    std::string t;
    if (readTextFileW(jobsDir() + L"\\worker.pid", t)) {
        DWORD pid = (DWORD)atol(t.c_str());
        if (pidAliveIsPython(pid)) {
            HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
            if (h) {
                TerminateProcess(h, 0);
                CloseHandle(h);
                logLine(L"ace: killed orphan worker pid " + std::to_wstring(pid));
            }
        }
    }
    DeleteFileW((jobsDir() + L"\\worker.pid").c_str());
}

// PY-worker-specific liveness for startWorker. workerAlive() ALSO counts the
// in-process C++ engine's status.json heartbeat (a shared file) - correct for
// the UI LED, but wrong here: it suppresses the worker that instrumental /
// no-lyrics / remix jobs need whenever a C++ job happens to be generating,
// leaving those jobs stuck in incoming/ forever. Here we only check whether the
// PYTHON worker is our live child; an orphan is reaped by stopWorker() below and
// replaced with a fresh spawn (so updated worker.py code always runs).
static bool pyWorkerAlive() {
    if (!g_hProc) return false;
    if (WaitForSingleObject(g_hProc, 0) == WAIT_OBJECT_0) {
        CloseHandle(g_hProc); g_hProc = nullptr; g_procId = 0; return false;
    }
    return true;
}

bool startWorker(std::string* err) {
    if (err) err->clear();
    ensureDirs();
    if (pyWorkerAlive()) return true;
    stopWorker();  // dead handle and/or orphan lock holder

    std::wstring py = pythonExe(), wk = workerPy();
    if (GetFileAttributesW(py.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (err) *err = "venv python not found: " + wtou8(py);
        return false;
    }
    if (GetFileAttributesW(wk.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (err) *err = "worker.py not found: " + wtou8(wk) + " (keep ace/ next to mequavamp.exe)";
        return false;
    }
    std::wstring cmd = L"\"" + py + L"\" \"" + wk +
        L"\" --repo \"" + g_repo + L"\" --checkpoints \"" + g_models +
        L"\" --outputs \"" + g_out + L"\" --jobs \"" + jobsDir() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cb(cmd.begin(), cmd.end());
    cb.push_back(L'\0');
    if (!CreateProcessW(nullptr, cb.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, g_repo.c_str(), &si, &pi)) {
        if (err) *err = "CreateProcess failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    g_hProc = pi.hProcess;
    g_procId = pi.dwProcessId;
    g_spawnTime = nowEpoch();
    // pid lock: lets a future player instance reap an orphaned worker
    writeTextFileW(jobsDir() + L"\\worker.pid", std::to_string((long)g_procId));
    logLine(L"ace: worker spawned pid " + std::to_wstring(g_procId));
    return true;
}

Status readStatus() {
    Status s;
    std::string text;
    if (!readTextFileW(jobsDir() + L"\\status.json", text)) return s;
    mj::Ptr v;
    std::string perr;
    if (!mj::parse(text, v, perr) || !v || !v->isObj()) return s;
    s.fileOk = true;
    s.state = v->getS("state", "idle");
    s.desc = v->getS("desc");
    s.msg = v->getS("msg");
    s.dit = v->getS("dit");
    s.lm = v->getS("lm");
    s.pct = (int)v->getN("pct");
    s.vramMb = (int)v->getN("vram_mb");
    s.ts = v->getN("ts");
    return s;
}

// --------------------------------------------------------------------- jobs
std::string queueJob(const mj::Ptr& job) {
    ensureDirs();
    SYSTEMTIME st;
    GetLocalTime(&st);
    int seq = ++g_jobSeq;  // queueJob runs on the UI thread only
    wchar_t b[80];
    swprintf(b, 80, L"job%04d%02d%02d-%02d%02d%02d-%d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, seq);
    std::wstring id = b;
    job->set("id", mj::string(wtou8(id)));
    std::wstring path = jobsDir() + L"\\incoming\\" + id + L".json";
    if (!writeTextFileW(path, mj::dump(*job))) return std::string();
    logLine(L"ace: queued " + id);
    return wtou8(id);
}

bool takeById(const std::string& id, std::vector<std::string>* files, Take* meta) {
    // sanitize: ids come from agents/HTTP — no traversal, no funny characters
    for (char c : id)
        if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.' || c == '#'))
            return false;
    if (id.find("..") != std::string::npos) return false;
    std::wstring wid = u8tow((id + ".json").c_str());
    std::string text;
    if (!readTextFileW(jobsDir() + L"\\done\\" + wid, text)) return false;
    mj::Ptr v;
    std::string perr;
    if (!mj::parse(text, v, perr) || !v || !v->isObj()) return false;
    std::vector<Take> tmp;
    takeFromJson(v, baseNameNoExt(wid), &tmp);
    if (tmp.empty()) return false;
    if (files) for (auto& t : tmp) files->push_back(t.file);
    if (meta) *meta = tmp[0];
    return true;
}

std::vector<Take> scanTakes(int max) {
    std::vector<Take> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((jobsDir() + L"\\done\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    struct Item { std::wstring name; FILETIME ft; };
    std::vector<Item> files;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            files.push_back({ fd.cFileName, fd.ftLastWriteTime });
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end(), [](const Item& a, const Item& b) {
        return CompareFileTime(&a.ft, &b.ft) > 0;  // newest first
    });
    for (auto& it : files) {
        if ((int)out.size() >= max) break;
        std::string text;
        if (!readTextFileW(jobsDir() + L"\\done\\" + it.name, text)) continue;
        mj::Ptr v;
        std::string perr;
        if (!mj::parse(text, v, perr) || !v || !v->isObj()) continue;
        takeFromJson(v, baseNameNoExt(it.name), &out);
    }
    return out;
}

std::vector<std::wstring> listModelDirs() {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_models + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) out.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

bool modelPresent(const std::wstring& name) {
    return GetFileAttributesW((g_models + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// ------------------------------------------------- idle policy / orchestrator
namespace {

std::atomic<bool> g_hold{false};

std::wstring iniFile() {
    std::wstring j = jobsDir();
    size_t p = j.find_last_of(L"\\");
    std::wstring dir = (p == std::wstring::npos) ? j : j.substr(0, p);
    return dir + L"\\mequavamp.ini";
}

int iniInt2(const wchar_t* key, int def) {
    wchar_t b[16] = L"";
    GetPrivateProfileStringW(L"Main", key, L"", b, 16, iniFile().c_str());
    return b[0] ? _wtoi(b) : def;
}

}  // namespace

void writeIdlePolicy() {
    bool ram = iniInt2(L"AceRamCache", 0) != 0;
    bool freeIdle = iniInt2(L"AceFreeIdle", 0) != 0;
    bool orch = iniInt2(L"AceOrch", 0) != 0;
    char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"ram_cache\":%s,\"free_idle\":%s,\"orch\":%s,\"hold\":%s,\"ts\":%.0f}",
             ram ? "true" : "false", freeIdle ? "true" : "false",
             orch ? "true" : "false", g_hold.load() ? "true" : "false", nowEpoch());
    std::wstring path = jobsDir() + L"\\idle_policy.json";
    std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return;
    fwrite(buf, 1, strlen(buf), f);
    fclose(f);
    _wremove(path.c_str());
    _wrename(tmp.c_str(), path.c_str());
}

void setHold(bool h) {
    g_hold = h;
    acecpp::setHold(h);   // internal engine
    writeIdlePolicy();    // python worker reads this between jobs
}

bool hold() { return g_hold.load(); }

bool freeVramNow(std::string* why) {
    if (acecpp::queueBusy()) { if (why) *why = "internal queue busy"; return false; }
    Status st = readStatus();
    if (workerAlive() && (st.state == "generating" || st.state == "loading" ||
                          st.state == "boot")) {
        if (why) *why = "python worker is generating";
        return false;
    }
    acecpp::releaseNow();  // internal-engine sessions (no-op when not resident)
    stopWorker();          // python worker (no-op when not running) — frees its VRAM
    return true;
}

// RAM CACHE (python engine): warm the OS page cache for the model files so
// the next worker init reads from RAM instead of disk. Background, once.
void preloadModelsAsync() {
    static std::atomic<bool> running{false};
    bool expected = false;
    if (!running.compare_exchange_strong(expected, true)) return;
    std::wstring models = g_models;
    std::thread([models]() {
        static const wchar_t* comps[] = {
            L"acestep-v15-turbo", L"acestep-5Hz-lm-1.7B", L"vae", L"Qwen3-Embedding-0.6B"
        };
        std::vector<char> buf(1 << 20);
        for (const wchar_t* c : comps) {
            std::wstring dir = models + L"\\" + c;
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring f = dir + L"\\" + fd.cFileName;
                FILE* fp = _wfopen(f.c_str(), L"rb");
                if (!fp) continue;
                while (fread(buf.data(), 1, buf.size(), fp) > 0) { /* page cache */ }
                fclose(fp);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        running = false;
    }).detach();
}

}  // namespace ace
