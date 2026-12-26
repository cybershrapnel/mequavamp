// MEQUAVAMP - ACE-Step generation bridge implementation
#include "ace.h"
#include "common.h"
#include <cstdlib>
#include <cctype>
#include <cwchar>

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

bool startWorker(std::string* err) {
    if (err) err->clear();
    ensureDirs();
    if (workerAlive()) return true;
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

}  // namespace ace
