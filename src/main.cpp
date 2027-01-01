// MEQUAVAMP - a vampire's jukebox. Winamp-shaped, blood-dark, zero mercy
// for silence. Win32 + GDI + XAudio2 + minimp3.
#include "common.h"
#include "engine.h"
#include "decoders.h"
#include "tags.h"
#include "fft.h"
#include "art.h"
#include "json.h"
#include "ace.h"
#include "web.h"
#include "dl.h"
#include "acecpp.h"
#include "dropviz.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commdlg.h>
#include <random>
#include <gdiplus.h>
#include <map>
#include <cctype>
#include <cmath>
#include <sstream>
#include <algorithm>
#include <climits>
#include <ctime>
#include <cstring>
#include <wchar.h>
#include <winhttp.h>

#define WM_MQ_STREAMEND (WM_APP + 1)
#define WM_MQ_VOICEERROR (WM_APP + 2)
#define WM_TRAYICON (WM_APP + 3)

#define IDI_APPICON 101

constexpr int PW = 275, PH = 110;
constexpr int VIZ_CW = 275, VIZ_CH = 64;
constexpr int WAVE_CW = 275, WAVE_CH = 88;   // waveform visualizer window
constexpr int DROPW = 640, DROPH = 360;        // MEGADROP shader visualizer window
constexpr int ROW_H = 16, LIST_BTN_H = 22, LIST_HDR_H = 16;
constexpr int EQW = 216, EQH = 180;
constexpr int ARTW = 170, ATH = 188;
constexpr int EQ_SLIDERS = 10;
constexpr int EQ_X0 = 8, EQ_PITCH = 20, EQ_SW = 14;
constexpr int EQ_SY0 = 40, EQ_SH = 120;
constexpr int ACEW = 470, ACEH_EXP = 506, ACEH_COL = 418;  // studio: expanded / queue-collapsed
enum { IDC_ACE_CAP = 301, IDC_ACE_LRC = 302, IDC_ACE_TITLE = 303 };  // studio EDIT controls

enum Widget { W_NONE = 0, W_PREV, W_PLAY, W_PAUSE, W_STOP, W_NEXT, W_SHUF, W_REP, W_EQ, W_PL, W_VZ, W_AA, W_SKIN, W_MAG, W_GEN, W_SIZE, W_WV, W_DRP };

enum {
    ID_PLAYPAUSE = 1001, ID_STOP, ID_PREV, ID_NEXT, ID_ADDF, ID_ADDD,
    ID_SHUFC, ID_REPC, ID_VIZM, ID_LSTM, ID_EQM, ID_ARTM, ID_GHK, ID_EXIT,
    ID_LADD, ID_LDIR, ID_LDEL, ID_LCLR, ID_LSAVE, ID_LLOAD, ID_LLATENT, ID_SKNM, ID_MAGM, ID_ACEM, ID_UISCM,
    ID_WEBM, ID_WEBLIBM, ID_WEBGENM, ID_WVIZM, ID_DRPM
};

enum { HK_NEXT = 2001, HK_PREV, HK_PLAY, HK_STOP, HK_WAVE, HK_DROP };
enum { ID_TRAY_PLAY = 1201, ID_TRAY_STOP, ID_TRAY_PREV, ID_TRAY_NEXT, ID_TRAY_SHOW, ID_TRAY_EXIT };

struct PlEntry { std::wstring path, display; double dur = 0; };

struct AppState {
    AudioEngine engine;
    std::vector<PlEntry> pl;
    int sel = -1, cur = -1, listTop = 0;
    bool shuffle = false;
    int repeat = 0; // 0 off, 1 all, 2 one
    std::vector<int> order;
    int orderPos = -1;
    int volume = 70;
    bool vizVisible = false, waveVisible = false, dropVisible = false, listVisible = false, eqVisible = false, artVisible = false, skinsVisible = false, aceVisible = false;
    bool globalKeys = true;
    bool noAudio = false;
    std::wstring errMsg;
    DWORD errUntil = 0;
    HWND hPlayer = nullptr, hList = nullptr, hViz = nullptr, hVizWave = nullptr, hDrop = nullptr, hEq = nullptr, hArt = nullptr, hSkins = nullptr, hAce = nullptr;
    HFONT fLed = nullptr, fUi = nullptr, fSmall = nullptr, fWord = nullptr, fTiny = nullptr;
    HFONT fUi3 = nullptr, fSmall3 = nullptr, fTiny3 = nullptr;  // V3 studio fonts (decimal-scaled, independent of g_uiScale)
    HFONT pfUi = nullptr, pfSmall = nullptr, pfTiny = nullptr;  // player-only 1x set
    std::wstring iniPath, plPath;
    bool exiting = false;
    // startup geometry
    int startX = 0, startY = 0, listX = 0, listY = 0, listW = 300, listH = 300;
    int vizX = 0, vizY = 0, waveX = 0, waveY = 0, dropX = 0, dropY = 0, dropW = DROPW, dropH = DROPH, eqX = 0, eqY = 0, artX = 0, artY = 0, skinX = 0, skinY = 0, aceX = 0, aceY = 0;
};
static AppState g;

static int g_hover = W_NONE, g_press = W_NONE;
static bool g_dragSeek = false, g_dragVol = false;
static double g_dragFrac = 0;
static int g_marq = 0;
static int g_seekHoverX = -1; // seek-bar hover preview (-1 = none)
static ArtImage g_art;        // current track's embedded cover art
static UINT g_msgTaskbarCreated = 0;
static int g_consecFails = 0;  // auto-skip guard for unplayable tracks
static HANDLE g_instanceMutex = nullptr;
// playlist drag-reorder state
static int g_dragRow = -1;
static bool g_dragging = false;
// custom double-click tracking (the system's ~4px double-click distance is
// smaller than hand jitter; the reorder capture used to swallow dblclicks)
static DWORD g_lastClickT = 0;
static POINT g_lastClickPt = { 0, 0 };
static int g_lastClickIdx = -1;
static int g_dragStartY = 0;
static int g_dragInsert = -1;

// ---------------------------------------------------------------------
// forward decls
// ---------------------------------------------------------------------
static void playIndex(int i);
static void advance(int dir, bool fromEnd = false);
static void togglePlay();
static void stopAll();
static void seekCurrent(double t);
static void setVol(int pct);
static void rebuildOrder();
static int  plAddFiles(const std::vector<std::wstring>& paths);
static void removeSelected();
static void clearPlaylist();
static void plSave();
static void plLoadFrom(const std::wstring& path);
static void updateListCaption();
static void addFilesDialog();
static void aceTakePlay(int row);
static void aceUseAsLatentBase();
static void addFolderDialog();
static void loadPlaylistDialog();
static void toggleShuffle();
static void cycleRepeat();
static void toggleList();
static void toggleViz();
static void toggleWaveViz();
static void toggleDropViz();
static void toggleEq();
static void toggleArt();
static void toggleSkins();
static void toggleMagnets();
static void toggleStudio();
static void cycleUiScale();
static void recreateScaledFonts();
static void loadArtForCurrent();
static void saveSettings();
static void setErrMsg(const std::wstring& m);
static void applyGlobalKeys();
static void syncGaplessUi(int newIndex);
static int  nextIndexAfter(int i);
static double probeDuration(const std::wstring& path);
static void ensureDur(int idx);
static void agentPoll();

// ---------------------------------------------------------------------
// docking: satellite windows snap to the player's edges and follow it
// ---------------------------------------------------------------------
// dock side: 0 = free, 1 = left, 2 = right, 3 = top, 4 = bottom (vs player)
static int g_dockList = 0, g_dockViz = 0, g_dockWave = 0, g_dockDrop = 0, g_dockEq = 0, g_dockArt = 0, g_dockSkins = 0, g_dockAce = 0;
static bool g_magnets = true;  // magnetic sticky docking on/off
static int g_uiScale = 1;      // satellite UI scale: 1 / 2 / 3
static inline int S(int v) { return v * g_uiScale; }
static float g_aceV3Scale = 1.0f;  // V3 studio scale - decimal, fully independent of the global 1x/2x/3x
static inline int S3(int v) { return (int)(v * g_aceV3Scale + 0.5f); }  // V3-only layout scaler
static void recreateV3Fonts();
static void aceApplyEditFonts();
// playlist geometry scales with g_uiScale (the constants above stay 1x bases)
static int rowH()    { return ROW_H * g_uiScale; }
static int hdrH()    { return LIST_HDR_H * g_uiScale; }
static int btnBarH() { return LIST_BTN_H * g_uiScale; }

// ---------------------------------------------------------------------
// ACE studio state (the worker bridge itself lives in ace.h / ace.cpp)
// ---------------------------------------------------------------------
enum { AH_NONE = 0, AH_TF, AH_TQ, AH_THINK, AH_INSTR, AH_DUR, AH_OFF, AH_GEN,
       AH_FOLDER, AH_ROW0, AH_ADD0 = AH_ROW0 + 6, AH_PLAY0 = AH_ROW0 + 12,
       AH_ENGPY = AH_PLAY0 + 6, AH_ENGCPP, AH_SETUP, AH_WFOLDER, AH_WFAST, AH_WQUAL, AH_WCANCEL,
       AH_WLOC_ONNX, AH_WDL_ONNX,
       AH_XCLOSE, AH_RAMCACHE, AH_FREEIDLE, AH_ORCH, AH_QUEUE_TOGGLE,
       AH_REMIX, AH_REMIX_CLR, AH_MAX,
       AH_LYR0 = AH_MAX + 1, AH_PRM0 = AH_LYR0 + 6, AH_SNG0 = AH_PRM0 + 6,
       AH_UITOGL = AH_SNG0 + 6, AH_V3ZIN, AH_V3ZOUT, AH_LTX0 = AH_V3ZOUT + 1,
       AH_WCOMPUTE = AH_LTX0 + 6 };  // placed after the six LTX row slots
static int g_aceTier = 0;          // 0 = fast (2B turbo), 1 = quality (4B XL turbo)
static bool g_aceThink = true;     // use the 5Hz LM (richer results, slower)
static bool g_aceInstr = false;    // instrumental (no vocals)
static int g_aceDurIdx = 0;        // index into ACE_DURS (0 = auto)
static int g_aceOffIdx = 0;        // 0 auto / 1 on / 2 off
static int g_aceSel = -1;          // selected take row
static int g_aceHov = AH_NONE;     // hovered studio widget
static DWORD g_aceTipT = 0;        // hover-start tick (tooltip delay)
static bool g_aceTipOn = false;
static POINT g_aceTipPt = { 0, 0 };  // cursor, client coords
static ace::Status g_aceSt;        // cached worker status (500ms timer)
static bool g_aceAlive = false;
static std::vector<ace::Take> g_aceTakes;
static volatile LONG g_ltxOk = 0;                 // ltx-strata reachable (probe thread)
static std::wstring g_ltxHost = L"127.0.0.1";     // ltx-strata host (ini LtxHost)
static int g_ltxPort = 8791;
static int g_cppGpu = 1;                 // C++ engine compute: 1 = GPU (CUDA, default), 0 = CPU                       // ltx-strata port (ini LtxPort)
static void aceTakeSendToLtx(int row);
static std::wstring g_aceNote;     // transient one-line note (errors, queued id)
static DWORD g_aceNoteUntil = 0;
static const wchar_t* ACE_DURS[] = { L"AUTO", L"15", L"30", L"60", L"120", L"300" };
static const wchar_t* ACE_OFFS[] = { L"AUTO", L"ON", L"OFF" };
static std::vector<std::wstring> g_aceMissingNames;  // cached by the poller — paint never touches disk
static std::wstring g_aceOnnxReport;                 // cached by the poller (C++ engine readiness)
static std::wstring g_aceOnnxDir;                    // cached by the poller (C++ ONNX folder)
static std::wstring g_aceModelsDir;                  // cached by the poller
static int g_aceEngine = 0;         // 0 = python worker, 1 = internal C++ engine
static bool g_aceWizForced = false; // user opened the setup overlay manually
static int g_aceRamCache = 0;       // keep/warm engine models in system RAM
static int g_aceFreeIdle = 0;       // release model memory when the queue drains
static int g_aceOrch = 1;           // orchestrator: publish queue + memory state
static bool g_aceQueueOpen = true;  // JOBS detail rows expanded (NOW-bar dropdown)
static bool g_aceMaximized = false; // studio maximized (normal size OR maximized - never resized)
static RECT g_aceNormalRect = { 0, 0, 0, 0 };   // saved normal-mode rect (session)
static std::wstring g_aceRemixSrc;              // remix source audio = base latent (empty = off)
static int  g_aceUiMode = 0;    // studio UI: 0=V1 classic deck, 1=V2 fancy reskin, 2=V3 full ltx-strata interface
static inline int aceH() { return g_aceQueueOpen ? ACEH_EXP : ACEH_COL; }

// One row of the merged JOBS view: engine queue + running + done takes.
struct AceJobRow {
    std::string id;
    std::string text;      // display line (caption / desc / take name+meta / error)
    std::string state;     // queued | generating | done | failed
    int pct = 0;
    std::wstring file;     // done rows only
    double duration = 0;
    bool playable = false;
    std::string prompt;    // caption used (REUSE PROMPT) - done rows
    std::string lyrics;    // lyrics used (REUSE LYRICS) - done rows
};
static std::vector<AceJobRow> g_aceJobs;
static bool g_aceMissing = false;   // fast set incomplete (refreshed by the timer)

// --- model download state (wizard thread -> UI via snapshot) ---
struct DlSnap {
    bool active = false, ok = false;
    int pct = 0;
    long long bytesDone = 0, bytesTotal = 0;
    std::wstring currentFile, target, err;
};
namespace {
struct DlState {
    CRITICAL_SECTION cs = {};
    bool csInit = false;
    bool active = false, ok = false;
    int pct = 0;
    long long bytesDone = 0, bytesTotal = 0;
    std::wstring currentFile, target, err;
    HANDLE cancel = nullptr;
};
DlState g_dl;
HANDLE g_dlThread = nullptr;
}

static void dlLock() {
    if (!g_dl.csInit) { InitializeCriticalSection(&g_dl.cs); g_dl.csInit = true; }
    EnterCriticalSection(&g_dl.cs);
}
static void dlUnlock() { LeaveCriticalSection(&g_dl.cs); }

static DlSnap dlSnapshot() {
    DlSnap snap;
    dlLock();
    snap.active = g_dl.active; snap.ok = g_dl.ok; snap.pct = g_dl.pct;
    snap.bytesDone = g_dl.bytesDone; snap.bytesTotal = g_dl.bytesTotal;
    snap.currentFile = g_dl.currentFile; snap.target = g_dl.target; snap.err = g_dl.err;
    dlUnlock();
    return snap;
}

static bool aceFastSetMissing() {
    for (auto& c : dl::fastSet())
        if (!dl::componentPresent(ace::dirModels(), c.name)) return true;
    return false;
}
static bool aceQualitySetMissing() {
    if (aceFastSetMissing()) return true;
    for (auto& c : dl::qualityExtra())
        if (!dl::componentPresent(ace::dirModels(), c.name)) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Studio state poller — keeps ALL disk I/O (the models live on J:) OFF the
// UI thread. The old WM_TIMER did ~25 file stats + a directory enumeration
// on J: every 500 ms; any hiccup on that drive froze the window (WER
// AppHang) and starved repaints (blank/glitching frames).
// ---------------------------------------------------------------------------
static CRITICAL_SECTION g_acePollCs;
static bool g_acePollCsInit = false;
static volatile LONG g_acePollGen = 0;   // generation: only the newest poller lives
static HANDLE g_hAcePoll = nullptr;
// ---- cross-app GPU orchestration helpers (shared %APPDATA%\gpu-orch) ----
static std::wstring gpuOrchDir() {
    wchar_t ad[1024];
    if (GetEnvironmentVariableW(L"APPDATA", ad, 1024) == 0) return L"";
    return std::wstring(ad) + L"\\gpu-orch";
}
static bool readUtf8File(const std::wstring& p, std::string& out) {
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return false;
    out.clear();
    char b[4096];
    size_t r;
    while ((r = fread(b, 1, sizeof(b), f)) > 0) out.append(b, r);
    fclose(f);
    return true;
}
static std::string jsonStrValue(const std::string& j, const std::string& key) {
    size_t k = j.find("\"" + key + "\"");
    if (k == std::string::npos) return "";
    k = j.find(':', k);
    if (k == std::string::npos) return "";
    k = j.find('"', k);
    if (k == std::string::npos) return "";
    size_t e = j.find('"', k + 1);
    if (e == std::string::npos) return "";
    return j.substr(k + 1, e - k - 1);
}
static bool isJsonObj(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (unsigned char)s[i] <= 32) ++i;
    return i < s.size() && s[i] == '{';
}

struct AcePollState {
    ace::Status st;
    bool alive = false;
    std::vector<ace::Take> takes;
    bool missing = false;
    std::vector<std::wstring> missingNames;
    std::wstring modelsDir;
    std::wstring onnxDir;          // cached C++ ONNX folder (path has a disk stat)
    std::wstring onnxReport;       // C++ engine readiness ("ready"/"not installed")
    std::vector<AceJobRow> jobs;   // merged queue + running + done view
};
static AcePollState g_aps;
static void acePollLock() {
    if (!g_acePollCsInit) { InitializeCriticalSection(&g_acePollCs); g_acePollCsInit = true; }
    EnterCriticalSection(&g_acePollCs);
}
static void acePollUnlock() { LeaveCriticalSection(&g_acePollCs); }
static DWORD WINAPI acePollFn(LPVOID pv) {
    LONG myGen = (LONG)(LONG_PTR)pv;
    int n = 0;
    while (true) {
        Sleep(400);
        if (g_acePollGen != myGen) break;  // superseded or studio closed
        AcePollState ns;
        acePollLock(); ns = g_aps; acePollUnlock();  // carry takes/missing forward
        ns.st = ace::readStatus();          // C: — cheap
        ns.alive = ace::workerAlive();      // C:
        ns.modelsDir = ace::dirModels();    // C: ini
        if ((n & 3) == 0) ns.takes = ace::scanTakes(6);        // J: — every ~1.6 s
        if ((n & 7) == 0) {                                    // J: — every ~3.2 s
            ns.missing = false;
            ns.missingNames.clear();
            for (auto& c : dl::fastSet())
                if (!dl::componentPresent(ace::dirModels(), c.name)) {
                    ns.missing = true;
                    ns.missingNames.push_back(c.name);
                }
            // C++ engine ONNX folder + readiness — disk stats stay OFF the UI thread.
            ns.onnxDir = acecpp::onnxDirPath();
            std::wstring why;
            ns.onnxReport = acecpp::onnxReady(&why) ? std::wstring(L"ready")
                                                    : std::wstring(L"not installed");
        }
        // ---- merged job view: engine queue + running + done ----
        {
            ns.jobs.clear();
            if (g_aceEngine == 1) {
                for (const auto& j : acecpp::queueSnapshot()) {
                    AceJobRow r;
                    r.id = j.id;
                    r.text = j.caption;
                    r.state = j.state;
                    r.pct = j.pct;
                    ns.jobs.push_back(r);
                }
            } else {
                // PY queue: the incoming job files ARE the queue
                WIN32_FIND_DATAW fd;
                HANDLE hf = FindFirstFileW((ace::jobsDir() + L"\\incoming\\*.json").c_str(), &fd);
                if (hf != INVALID_HANDLE_VALUE) {
                    do {
                        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                        std::string txt;
                        if (!readTextFileW(ace::jobsDir() + L"\\incoming\\" + fd.cFileName, txt))
                            continue;
                        mj::Ptr v;
                        std::string perr;
                        if (!mj::parse(txt, v, perr) || !v || !v->isObj()) continue;
                        AceJobRow r;
                        std::wstring nm = fd.cFileName;
                        size_t dot = nm.find(L'.');
                        if (dot != std::wstring::npos) nm = nm.substr(0, dot);
                        r.id = wtou8(nm.c_str());
                        std::string cap = v->getS("caption");
                        if (cap.size() > 60) cap = cap.substr(0, 57) + "...";
                        r.text = cap.empty() ? r.id : cap;
                        r.state = "queued";
                        ns.jobs.push_back(r);
                    } while (FindNextFileW(hf, &fd));
                    FindClose(hf);
                }
                // PY running: the status heartbeat — FRESH ONLY. A stale
                // status.json (worker died hours ago) must not phantom into
                // the JOBS view / orchestrator.json as a running job forever
                // (same 12 s rule workerAlive uses).
                if (ns.st.fileOk && ((double)time(nullptr) - ns.st.ts) < 12.0 &&
                    (ns.st.state == "generating" || ns.st.state == "loading" ||
                     ns.st.state == "boot")) {
                    AceJobRow r;
                    r.text = ns.st.desc.empty() ? ns.st.state : ns.st.desc;
                    r.state = "generating";
                    r.pct = ns.st.pct;
                    ns.jobs.insert(ns.jobs.begin(), r);
                }
            }
            for (const auto& t : ns.takes) {
                AceJobRow r;
                r.id = t.id;
                std::wstring line = baseNameNoExt(u8tow(t.file.c_str()));
                if (t.duration > 0) line += L"  \u00b7  " + fmtTime(t.duration);
                if (t.bpm > 0) { wchar_t b[16]; swprintf(b, 16, L" \u00b7 %dbpm", t.bpm); line += b; }
                r.text = wtou8(line.c_str());
                r.state = "done";
                r.file = u8tow(t.file.c_str());
                r.duration = t.duration;
                r.playable = true;
                r.prompt = t.prompt;
                r.lyrics = t.lyrics;
                ns.jobs.push_back(r);
            }
            // failed jobs - visible with the reason (last 30 min, newest first, max 2)
            {
                struct FI { std::wstring name; FILETIME ft; };
                std::vector<FI> fis;
                WIN32_FIND_DATAW ff;
                HANDLE hf = FindFirstFileW((ace::jobsDir() + L"\\failed\\*.json").c_str(), &ff);
                if (hf != INVALID_HANDLE_VALUE) {
                    do {
                        if (!(ff.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                            fis.push_back({ ff.cFileName, ff.ftLastWriteTime });
                    } while (FindNextFileW(hf, &ff));
                    FindClose(hf);
                }
                std::sort(fis.begin(), fis.end(), [](const FI& a, const FI& b) {
                    return CompareFileTime(&a.ft, &b.ft) > 0;
                });
                FILETIME ftNow; GetSystemTimeAsFileTime(&ftNow);
                auto ft2ull = [](const FILETIME& ft) -> unsigned long long {
                    return ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
                };
                unsigned long long nowU = ft2ull(ftNow);
                const unsigned long long HALF_HOUR = 30ull * 60ull * 10000000ull;
                int nf = 0;
                for (auto& fi : fis) {
                    if (nf >= 2) break;
                    if (nowU - ft2ull(fi.ft) > HALF_HOUR) break;   // older failures scroll off
                    std::string txt;
                    if (!readTextFileW(ace::jobsDir() + L"\\failed\\" + fi.name, txt)) continue;
                    mj::Ptr v; std::string perr;
                    if (!mj::parse(txt, v, perr) || !v || !v->isObj()) continue;
                    AceJobRow r;
                    r.id = v->getS("id");
                    std::string e = v->getS("error");
                    if (e.empty()) e = "failed";
                    size_t nl2 = e.find('\n');
                    if (nl2 != std::string::npos) e = e.substr(0, nl2);
                    if (e.size() > 90) e = e.substr(0, 87) + "...";
                    r.text = e;
                    r.state = "failed";
                    ns.jobs.push_back(r);
                    nf++;
                }
            }
            // cap: queue/running first (max 4), then done takes to fill 6 rows
            std::vector<AceJobRow> q, d;
            for (const auto& r : ns.jobs) (r.state == "done" ? d : q).push_back(r);
            if (q.size() > 4) q.resize(4);
            ns.jobs.clear();
            for (const auto& r : q) ns.jobs.push_back(r);
            for (size_t i = 0; i < d.size() && ns.jobs.size() < 6; i++) ns.jobs.push_back(d[i]);
        }
        // ---- orchestrator state file (other apps coordinate GPU here) ----
        if (g_aceOrch && (n & 3) == 0) {
            auto orchEsc = [](const std::string& in) {
                std::string o;
                for (char c : in) {
                    if (c == '"' || c == '\\') { o += '\\'; o += c; }
                    else if ((unsigned char)c < 0x20) o += ' ';
                    else o += c;
                }
                return o;
            };
            std::string q;
            int depth = 0;
            for (const auto& r : ns.jobs) {
                if (r.state == "done") continue;
                depth++;
                if (!q.empty()) q += ",";
                q += "{\"id\":\"" + orchEsc(r.id) + "\",\"state\":\"" + r.state +
                     "\",\"pct\":" + std::to_string(r.pct) + ",\"caption\":\"" +
                     orchEsc(r.text) + "\"}";
            }
            std::string doneIds;
            int dc = 0;
            for (const auto& t : ns.takes) {
                if (dc++ >= 8) break;
                if (!doneIds.empty()) doneIds += ",";
                doneIds += "\"" + orchEsc(t.id) + "\"";
            }
            // ---- cross-app GPU orchestration view ----
            // gpu_owner = who holds the GPU right now; peer = that app's published
            // state (queue / vram). Both live in the shared %APPDATA%\gpu-orch dir
            // so MEQUAVAMP and peer apps (e.g. ltx-strata) can coordinate one GPU.
            std::wstring god = gpuOrchDir();
            std::string gpuOwnerObj = "null", peerObj = "null";
            if (!god.empty()) {
                std::string oj;
                if (readUtf8File(god + L"\\gpu-owner.json", oj) && isJsonObj(oj))
                    gpuOwnerObj = oj;
                std::string owner = jsonStrValue(oj, "owner");
                if (!owner.empty() && owner != "mequavamp") {
                    std::wstring ppath = god + L"\\" +
                        std::wstring(owner.begin(), owner.end()) + L".json";
                    std::string pj;
                    if (readUtf8File(ppath, pj) && isJsonObj(pj))
                        peerObj = pj;
                }
            }
            std::string j = "{\"ts\":" + std::to_string((long long)time(nullptr)) +
                ",\"engine\":\"" + (g_aceEngine == 1 ? "internal" : "python") + "\"" +
                ",\"hold\":" + (ace::hold() ? "true" : "false") +
                ",\"depth\":" + std::to_string(depth) +
                ",\"queue\":[" + q + "]" +
                ",\"resident\":" + (acecpp::sessionsResident() ? "true" : "false") +
                ",\"vram_mb\":" + std::to_string(ns.st.vramMb) +
                ",\"ram_cache\":" + (g_aceRamCache ? "true" : "false") +
                ",\"free_idle\":" + (g_aceFreeIdle ? "true" : "false") +
                ",\"done\":[" + doneIds + "]" +
                ",\"gpu_owner\":" + gpuOwnerObj +
                ",\"peer\":" + peerObj + "}";
            auto orchWriteAtomic = [](const std::wstring& path, const std::string& payload) {
                std::wstring tmp = path + L".tmp";
                FILE* of = _wfopen(tmp.c_str(), L"wb");
                if (of) {
                    fwrite(payload.data(), 1, payload.size(), of);
                    fclose(of);
                    _wremove(path.c_str());
                    _wrename(tmp.c_str(), path.c_str());
                }
            };
            orchWriteAtomic(ace::jobsDir() + L"\\orchestrator.json", j);
            if (!god.empty()) {
                CreateDirectoryW(god.c_str(), nullptr);
                orchWriteAtomic(god + L"\\mequavamp.json", j);
            }
        }
        acePollLock(); g_aps = ns; acePollUnlock();
        HWND ha = g.hAce;
        if (ha && IsWindow(ha)) InvalidateRect(ha, nullptr, FALSE);
        n++;
    }
    return 0;
}
static void acePollStart() {
    InterlockedIncrement(&g_acePollGen);
    LONG myGen = g_acePollGen;
    if (g_hAcePoll) { CloseHandle(g_hAcePoll); g_hAcePoll = nullptr; }
    g_hAcePoll = CreateThread(nullptr, 0, acePollFn, (LPVOID)(LONG_PTR)myGen, 0, nullptr);
}

static DWORD WINAPI dlThreadFn(LPVOID pv) {
    std::vector<dl::Component>* comps = (std::vector<dl::Component>*)pv;
    std::wstring modelsDir = ace::dirModels();
    bool allOk = true;
    std::wstring lastErr;
    for (auto& c : *comps) {
        if (WaitForSingleObject(g_dl.cancel, 0) == WAIT_OBJECT_0) { allOk = false; lastErr = L"cancelled"; break; }
        std::wstring err;
        // The ONNX internal-engine set lands at the onnx-community ROOT
        // (flat); everything else goes in a component subfolder of the PY
        // models dir. (Previously everything went to dirModels(), so an
        // in-app ONNX download landed where the C++ engine never looks.)
        std::wstring base = modelsDir;
        std::wstring compName = c.name;
        if (c.name == L"onnx-internal-engine") {
            base = acecpp::onnxDirPath();
            compName = L"";
        }
        bool ok = dl::downloadComponent(base, compName, c.repo, c.subdir, c.files,
            [&](const dl::CompProgress& cp) {
                dlLock();
                g_dl.pct = cp.bytesTotal > 0 ? (int)(cp.bytesDone * 100 / cp.bytesTotal) : 0;
                g_dl.bytesDone = cp.bytesDone;
                g_dl.bytesTotal = cp.bytesTotal;
                g_dl.currentFile = cp.currentFile;
                dlUnlock();
            },
            g_dl.cancel, &err);
        if (!ok) { allOk = false; lastErr = err; break; }
    }
    delete comps;
    dlLock();
    g_dl.active = false;
    g_dl.ok = allOk;
    g_dl.err = lastErr;
    if (allOk) g_dl.pct = 100;
    dlUnlock();
    if (g.hAce && IsWindow(g.hAce)) InvalidateRect(g.hAce, nullptr, FALSE);
    return 0;
}

static bool aceStartDownload(const std::vector<dl::Component>& set, const std::wstring& label) {
    dlLock();
    if (g_dl.active) { dlUnlock(); return false; }
    g_dl.active = true; g_dl.ok = false; g_dl.pct = 0;
    g_dl.bytesDone = g_dl.bytesTotal = 0;
    g_dl.currentFile.clear(); g_dl.err.clear(); g_dl.target = label;
    if (g_dl.cancel) CloseHandle(g_dl.cancel);
    g_dl.cancel = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    dlUnlock();
    auto* comps = new std::vector<dl::Component>(set);
    g_dlThread = CreateThread(nullptr, 0, dlThreadFn, comps, 0, nullptr);
    if (!g_dlThread) {
        delete comps;
        dlLock(); g_dl.active = false; g_dl.err = L"thread create failed"; dlUnlock();
        return false;
    }
    return true;  // handle kept for the shutdown wait
}

static void aceWizCancelClick() {
    dlLock();
    HANDLE ev = g_dl.cancel;
    dlUnlock();
    if (ev) SetEvent(ev);
}

static int* dockSlotFor(HWND hwnd) {
    if (hwnd == g.hList) return &g_dockList;
    if (hwnd == g.hViz)  return &g_dockViz;
    if (hwnd == g.hVizWave) return &g_dockWave;
    if (hwnd == g.hDrop) return &g_dockDrop;
    if (hwnd == g.hEq)   return &g_dockEq;
    if (hwnd == g.hArt)  return &g_dockArt;
    if (hwnd == g.hSkins) return &g_dockSkins;
    if (hwnd == g.hAce)  return &g_dockAce;
    return nullptr;
}

// Which player edge should rect r dock to (0 = none)? It must sit within SNAP
// of an edge and overlap the player along the perpendicular axis.
static int computeDockSide(const RECT& r, const RECT& m) {
    const int SNAP = 30;
    int vOv = std::min(r.bottom, m.bottom) - std::max(r.top, m.top);
    int hOv = std::min(r.right, m.right) - std::max(r.left, m.left);
    if (vOv > 24) {
        if (abs(r.left - m.right) < SNAP) return 2;  // just right of the player
        if (abs(r.right - m.left) < SNAP) return 1;  // just left of the player
    }
    if (hOv > 24) {
        if (abs(r.top - m.bottom) < SNAP) return 4;  // just below
        if (abs(r.bottom - m.top) < SNAP) return 3;  // just above
    }
    return 0;
}

// Place sat flush against edge `side` of rect m, centered on the cross axis.
static void dockReposition(HWND sat, int side, const RECT& m) {
    if (!sat || !IsWindow(sat)) return;
    RECT r; GetWindowRect(sat, &r);
    int sw = r.right - r.left, sh = r.bottom - r.top;
    int mh = m.bottom - m.top, mw = m.right - m.left;
    int nl, nt;
    switch (side) {
    case 1:  nl = m.left - sw;            nt = m.top + (mh - sh) / 2;  break;
    case 2:  nl = m.right;                nt = m.top + (mh - sh) / 2;  break;
    case 3:  nl = m.left + (mw - sw) / 2; nt = m.top - sh;             break;
    case 4:  nl = m.left + (mw - sw) / 2; nt = m.bottom;               break;
    default: return;
    }
    SetWindowPos(sat, nullptr, nl, nt, sw, sh, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void dockFollowRect(const RECT& m) {
    if (!g_magnets) return;  // magnets off: satellites stay put
    if (g.hList && g_dockList && g.listVisible) dockReposition(g.hList, g_dockList, m);
    if (g.hViz  && g_dockViz  && g.vizVisible)  dockReposition(g.hViz,  g_dockViz,  m);
    if (g.hVizWave && g_dockWave && g.waveVisible) dockReposition(g.hVizWave, g_dockWave, m);
    if (g.hDrop && g_dockDrop && g.dropVisible && !dropviz::isFullscreen()) dockReposition(g.hDrop, g_dockDrop, m);
    if (g.hEq   && g_dockEq   && g.eqVisible)   dockReposition(g.hEq,   g_dockEq,   m);
    if (g.hArt  && g_dockArt  && g.artVisible)  dockReposition(g.hArt,  g_dockArt,  m);
    if (g.hSkins && g_dockSkins && g.skinsVisible) dockReposition(g.hSkins, g_dockSkins, m);
    if (g.hAce && g_dockAce && g.aceVisible) dockReposition(g.hAce, g_dockAce, m);
}

static void dockFollowAll() {
    if (!g.hPlayer || !IsWindow(g.hPlayer)) return;
    RECT m; GetWindowRect(g.hPlayer, &m);
    dockFollowRect(m);
}

// A satellite finished a user drag: snap it to the player if it landed near an
// edge, else let it go free. Then persist. (Safe for the player too - it has no
// dock slot, so this just saves for it.)
static void onSatelliteMoved(HWND hwnd) {
    int* slot = dockSlotFor(hwnd);
    if (slot && g.hPlayer && IsWindow(g.hPlayer)) {
        RECT m; GetWindowRect(g.hPlayer, &m);
        RECT r; GetWindowRect(hwnd, &r);
        int side = computeDockSide(r, m);
        *slot = side;
        if (side) dockReposition(hwnd, side, m);
    }
    saveSettings();
}

// Magnetic docking toggle. Off: windows move freely (no snap, no follow).
static void toggleMagnets() {
    g_magnets = !g_magnets;
    if (!g_magnets) { g_dockList = g_dockViz = g_dockWave = g_dockDrop = g_dockEq = g_dockArt = g_dockSkins = 0; }
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

// ---------------------------------------------------------------------
// skins: color themes (presets + user-customizable) applied to theme::
// ---------------------------------------------------------------------
enum SkinColor {
    SC_BG, SC_PANEL, SC_PANEL2, SC_RED, SC_RED_HI, SC_RED_DIM, SC_EMBER,
    SC_TEXT, SC_TEXT_DIM, SC_LED_BG, SC_LED_TXT, SC_SEL_BG, SC_FANG, SC_GUM,
    SC_COUNT
};
static const wchar_t* skinColorLabel[SC_COUNT] = {
    L"Background", L"Panel", L"Panel light", L"Accent", L"Accent bright",
    L"Accent dim", L"Ember", L"Text", L"Text dim", L"LED bg", L"LED text",
    L"Selection", L"Fang", L"Gum"
};

struct Skin {
    std::wstring name;
    COLORREF c[SC_COUNT];
    std::wstring artPath;  // optional background art (empty = plain gradient)
};

static std::vector<Skin> g_presets;
static std::vector<Skin> g_customSkins;
static Skin g_skin;                 // skin currently applied
static std::wstring g_pendingSkin;  // name from the ini, applied at startup

static void buildPresetSkins() {
    if (!g_presets.empty()) return;
    struct Def { const wchar_t* name; COLORREF c[SC_COUNT]; };
    const Def defs[] = {
        { L"Blood Moon",    { RGB(10,5,7),RGB(22,9,12),RGB(32,13,16),RGB(158,18,26),RGB(232,58,52),RGB(84,14,18),RGB(255,122,60),RGB(238,224,218),RGB(150,128,124),RGB(16,3,5),RGB(255,64,48),RGB(74,10,14),RGB(240,235,230),RGB(122,4,10) } },
        { L"Crimson Night", { RGB(8,4,12),RGB(20,8,24),RGB(30,12,36),RGB(150,20,60),RGB(240,70,90),RGB(80,12,40),RGB(255,110,120),RGB(235,220,230),RGB(145,120,140),RGB(14,2,16),RGB(255,80,100),RGB(70,12,45),RGB(240,235,240),RGB(120,6,40) } },
        { L"Moonlight",     { RGB(6,8,14),RGB(14,18,28),RGB(22,28,42),RGB(70,110,180),RGB(140,180,240),RGB(40,60,100),RGB(180,210,255),RGB(220,228,240),RGB(120,135,160),RGB(4,6,12),RGB(150,190,255),RGB(35,55,95),RGB(235,240,248),RGB(60,90,150) } },
        { L"Toxic",         { RGB(4,10,4),RGB(10,22,10),RGB(16,34,16),RGB(60,160,40),RGB(120,240,80),RGB(30,80,25),RGB(180,255,60),RGB(215,235,210),RGB(120,150,115),RGB(3,12,3),RGB(140,255,70),RGB(25,70,20),RGB(235,245,235),RGB(50,140,35) } },
        { L"Amber",         { RGB(12,8,2),RGB(26,18,6),RGB(38,26,10),RGB(200,130,20),RGB(255,190,60),RGB(110,70,10),RGB(255,220,120),RGB(240,230,205),RGB(160,140,105),RGB(14,8,2),RGB(255,200,80),RGB(90,60,15),RGB(245,240,225),RGB(170,110,20) } },
        { L"Minimal",       { RGB(12,12,14),RGB(24,24,28),RGB(36,36,42),RGB(120,120,130),RGB(200,200,210),RGB(70,70,78),RGB(230,230,235),RGB(225,225,230),RGB(140,140,148),RGB(8,8,10),RGB(210,210,220),RGB(55,55,62),RGB(240,240,242),RGB(100,100,110) } },
        { L"Void",          { RGB(0,0,0),RGB(10,10,10),RGB(20,20,20),RGB(150,150,150),RGB(255,255,255),RGB(60,60,60),RGB(255,255,255),RGB(255,255,255),RGB(130,130,130),RGB(0,0,0),RGB(255,255,255),RGB(45,45,45),RGB(255,255,255),RGB(120,120,120) } },
    };
    for (auto& d : defs) {
        Skin sk; sk.name = d.name;
        for (int i = 0; i < SC_COUNT; i++) sk.c[i] = d.c[i];
        g_presets.push_back(sk);
    }
}

static void invalidateAllWindows() {
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hViz) InvalidateRect(g.hViz, nullptr, FALSE);
    if (g.hVizWave) InvalidateRect(g.hVizWave, nullptr, FALSE);
    if (g.hDrop) InvalidateRect(g.hDrop, nullptr, FALSE);
    if (g.hEq) InvalidateRect(g.hEq, nullptr, FALSE);
    if (g.hArt) InvalidateRect(g.hArt, nullptr, FALSE);
    if (g.hSkins) InvalidateRect(g.hSkins, nullptr, FALSE);
}

static void applySkin(const Skin& sk) {
    g_skin = sk;
    theme::BG = sk.c[SC_BG];       theme::PANEL = sk.c[SC_PANEL];   theme::PANEL2 = sk.c[SC_PANEL2];
    theme::RED = sk.c[SC_RED];     theme::RED_HI = sk.c[SC_RED_HI]; theme::RED_DIM = sk.c[SC_RED_DIM];
    theme::EMBER = sk.c[SC_EMBER]; theme::TEXT = sk.c[SC_TEXT];     theme::TEXT_DIM = sk.c[SC_TEXT_DIM];
    theme::LED_BG = sk.c[SC_LED_BG]; theme::LED_TXT = sk.c[SC_LED_TXT];
    theme::SEL_BG = sk.c[SC_SEL_BG]; theme::FANG = sk.c[SC_FANG];   theme::GUM = sk.c[SC_GUM];
    invalidateAllWindows();
}

// ---------------------------------------------------------------------
// playlist logic
// ---------------------------------------------------------------------
static void setErrMsg(const std::wstring& m) {
    g.errMsg = m;
    g.errUntil = GetTickCount() + 4000;
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static double probeDuration(const std::wstring& path) {
    IDecoder* d = createDecoderForExt(extOf(path));
    if (!d) return 0;
    double dur = 0;
    if (d->open(path, 0.0)) dur = d->duration();
    d->close();
    delete d;
    return dur;
}

static void ensureDur(int idx) {
    if (idx < 0 || idx >= (int)g.pl.size()) return;
    if (g.pl[idx].dur > 0) return;
    g.pl[idx].dur = probeDuration(g.pl[idx].path);
    if (g.pl[idx].dur <= 0) g.pl[idx].dur = -1; // probed, unusable
}

static void rebuildOrder() {
    int n = (int)g.pl.size();
    g.order.assign(n, 0);
    for (int i = 0; i < n; i++) g.order[i] = i;
    if (g.shuffle && n > 1) {
        std::mt19937 rng((unsigned)(GetTickCount() ^ GetCurrentProcessId()));
        std::shuffle(g.order.begin(), g.order.end(), rng);
    }
    g.orderPos = -1;
    if (g.cur >= 0)
        for (int k = 0; k < n; k++)
            if (g.order[k] == g.cur) { g.orderPos = k; break; }
}

static int nextIndexAfter(int i) {
    if (g.pl.empty() || i < 0 || i >= (int)g.pl.size()) return -1;
    if (g.repeat == 2) return i;
    if (g.order.empty()) rebuildOrder();
    int pos = -1;
    for (int k = 0; k < (int)g.order.size(); k++)
        if (g.order[k] == i) { pos = k; break; }
    if (pos < 0) return -1;
    pos++;
    if (pos >= (int)g.order.size()) {
        if (g.repeat == 1) pos = 0;
        else return -1;
    }
    return g.order[pos];
}

static void setCaptionForTrack() {
    if (!g.hPlayer) return;
    std::wstring t = L"MEQUAVAMP";
    if (g.cur >= 0 && g.cur < (int)g.pl.size()) {
        const std::wstring& d = g.pl[g.cur].display;
        // a track title that already carries the brand must not double-prefix
        t = (d.rfind(L"MEQUAVAMP", 0) == 0) ? d : (L"MEQUAVAMP - " + d);
    }
    SetWindowTextW(g.hPlayer, t.c_str());
}

static void prepFollowing(int i) {
    int ni = nextIndexAfter(i);
    if (ni >= 0) g.engine.prepareNext(g.pl[ni].path);
    else g.engine.cancelPrep();
}

static void syncGaplessUi(int newIndex) {
    g.cur = newIndex;
    g.sel = newIndex;
    g_marq = 0;
    for (int k = 0; k < (int)g.order.size(); k++)
        if (g.order[k] == newIndex) { g.orderPos = k; break; }
    setCaptionForTrack();
    if (g.listVisible && g.hList) {
        RECT cr; GetClientRect(g.hList, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        int vis = listH / rowH();
        if (vis < 1) vis = 1;
        if (newIndex < g.listTop) g.listTop = newIndex;
        else if (newIndex >= g.listTop + vis) g.listTop = newIndex - vis + 1;
        InvalidateRect(g.hList, nullptr, FALSE);
    }
    prepFollowing(newIndex);
    loadArtForCurrent();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void playIndex(int i) {
    if (i < 0 || i >= (int)g.pl.size()) return;
    if (!g.engine.ready()) { setErrMsg(L"no audio device"); return; }
    // Keep orderPos in sync so a failure-skip advances from the right place
    // (playIndex is also called directly: double-click, toggle-play, DnD).
    for (int k = 0; k < (int)g.order.size(); k++)
        if (g.order[k] == i) { g.orderPos = k; break; }
    if (!g.engine.loadAndPlay(g.pl[i].path, 0.0)) {
        // Winamp-style: skip unplayable files, but never loop forever
        if (g.pl.size() > 1 && g_consecFails < (int)g.pl.size()) {
            g_consecFails++;
            setErrMsg(L"skipping unplayable: " + g.pl[i].display);
            advance(1, false);
            return;
        }
        g_consecFails = 0;
        setErrMsg(L"cannot play: " + g.pl[i].display);
        return;
    }
    g_consecFails = 0;
    syncGaplessUi(i);
}

static void stopAll() {
    g_consecFails = 0;
    g.engine.stopPlayback();
    g.engine.cancelPrep();
    g_art.clear();
    if (g.hArt) InvalidateRect(g.hArt, nullptr, FALSE);
    setCaptionForTrack();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
    if (g.listVisible && g.hList) InvalidateRect(g.hList, nullptr, FALSE);
}

static void advance(int dir, bool fromEnd) {
    if (g.pl.empty()) return;
    if (g.order.empty()) rebuildOrder();
    if (g.orderPos < 0) {
        g.orderPos = 0;
    } else {
        g.orderPos += dir;
        if (g.orderPos >= (int)g.order.size()) {
            if (g.repeat == 1) g.orderPos = 0;
            else {
                // Clear the current track BEFORE stopAll() so the taskbar
                // caption resets to "MEQUAVAMP" instead of the stale track.
                g.cur = -1;
                g.orderPos = -1;
                stopAll();
                return;
            }
        }
        if (g.orderPos < 0) g.orderPos = (int)g.order.size() - 1;
    }
    int ni = g.order[g.orderPos];
    // gapless: the engine may already hold the next track's head, pre-decoded
    if (fromEnd) {
        std::wstring np = g.pl[ni].path;
        if (g.engine.tryStartPrepared(np)) {
            syncGaplessUi(ni);
            return;
        }
    }
    playIndex(ni);
}

static void trackEnded() {
    if (!g.engine.hasTrack()) return; // raced with a stop
    if (g.repeat == 2) {
        if (g.cur >= 0) {
            std::wstring self = g.pl[g.cur].path;
            if (!g.engine.tryStartPrepared(self)) playIndex(g.cur);
            else syncGaplessUi(g.cur);
        }
        return;
    }
    advance(1, true);
}

static void togglePlay() {
    if (g.engine.hasTrack()) {
        g.engine.setPaused(!g.engine.isPaused());
        InvalidateRect(g.hPlayer, nullptr, FALSE);
        return;
    }
    if (!g.engine.ready()) { setErrMsg(L"no audio device"); return; }
    if (g.pl.empty()) { addFilesDialog(); return; }
    playIndex(g.cur >= 0 && g.cur < (int)g.pl.size() ? g.cur : 0);
}

static void seekCurrent(double t) {
    if (!g.engine.hasTrack() || g.cur < 0) return;
    bool p = g.engine.isPaused();
    double d = g.engine.duration();
    if (t < 0) t = 0;
    if (d > 0 && t > d - 0.5) t = d - 0.5;
    if (g.engine.loadAndPlay(g.pl[g.cur].path, t))
        g.engine.setPaused(p);
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void setVol(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    g.volume = pct;
    g.engine.setVolume(pct / 100.0f);
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleShuffle() {
    g.shuffle = !g.shuffle;
    rebuildOrder();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
    if (g.listVisible && g.hList) InvalidateRect(g.hList, nullptr, FALSE);
}

static void cycleRepeat() {
    g.repeat = (g.repeat + 1) % 3;
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleList() {
    g.listVisible = !g.listVisible;
    if (g.hList) ShowWindow(g.hList, g.listVisible ? SW_SHOW : SW_HIDE);
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleViz() {
    g.vizVisible = !g.vizVisible;
    if (g.hViz) ShowWindow(g.hViz, g.vizVisible ? SW_SHOW : SW_HIDE);
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleWaveViz() {
    g.waveVisible = !g.waveVisible;
    if (g.hVizWave) ShowWindow(g.hVizWave, g.waveVisible ? SW_SHOW : SW_HIDE);
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleDropViz() {
    g.dropVisible = !g.dropVisible;
    if (g.hDrop) ShowWindow(g.hDrop, g.dropVisible ? SW_SHOW : SW_HIDE);
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleEq() {
    g.eqVisible = !g.eqVisible;
    if (g.hEq) ShowWindow(g.hEq, g.eqVisible ? SW_SHOW : SW_HIDE);
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleArt() {
    g.artVisible = !g.artVisible;
    if (g.hArt) ShowWindow(g.hArt, g.artVisible ? SW_SHOW : SW_HIDE);
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void loadArtForCurrent() {
    g_art.clear();
    if (g.cur >= 0 && g.cur < (int)g.pl.size()) {
        MediaTags t;
        if (readMediaTags(g.pl[g.cur].path, t) && !t.art.empty()) {
            bool ok = g_art.loadFromMemory(t.art);
            logLine(std::wstring(L"album art: ") + (ok ? L"loaded " : L"decode FAILED ")
                    + std::to_wstring(t.art.size()) + L" bytes (" + t.artMime + L")");
        }
    }
    if (g.hArt) InvalidateRect(g.hArt, nullptr, FALSE);
}

static void plSave() {
    std::string out;
    for (auto& e : g.pl) { out += wtou8(e.path); out += "\n"; }
    writeTextFileW(g.plPath, out);
}

static void plLoadFrom(const std::wstring& path) {
    std::string data;
    if (!readTextFileW(path, data)) return; // no playlist yet: fine
    g.engine.stopPlayback();
    g.engine.cancelPrep();
    g_consecFails = 0;
    g.cur = -1;
    g.sel = -1;
    g.listTop = 0;
    g.pl.clear();
    size_t i = 0;
    while (i <= data.size()) {
        size_t nl = data.find('\n', i);
        std::string line = (nl == std::string::npos) ? data.substr(i) : data.substr(i, nl - i);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            std::wstring p = u8tow(line.c_str());
            DWORD fa = GetFileAttributesW(p.c_str());
            if (fa != INVALID_FILE_ATTRIBUTES && !(fa & FILE_ATTRIBUTE_DIRECTORY)) {
                PlEntry en;
                en.path = p;
                en.display = displayNameFor(p);
                g.pl.push_back(en); // durations probed lazily per visible row
            }
        }
        if (nl == std::string::npos) break;
        i = nl + 1;
    }
    rebuildOrder();
    setCaptionForTrack();
    updateListCaption();
    loadArtForCurrent();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void updateListCaption() {
    if (!g.hList) return;
    std::wstring t = L"MEQUAVAMP Playlist";
    if (!g.pl.empty()) t += L"  (" + std::to_wstring(g.pl.size()) + L" tracks)";
    SetWindowTextW(g.hList, t.c_str());
}

static int plAddFiles(const std::vector<std::wstring>& paths) {
    int firstAdded = -1;
    for (const auto& p : paths) {
        if (!isAudioExt(extOf(p))) continue;
        bool dup = false;
        for (const auto& q : g.pl)
            if (_wcsicmp(q.path.c_str(), p.c_str()) == 0) { dup = true; break; }
        if (dup) continue;
        PlEntry en;
        en.path = p;
        en.display = displayNameFor(p);
        if (firstAdded < 0) firstAdded = (int)g.pl.size();
        g.pl.push_back(en);
    }
    if (firstAdded >= 0) {
        rebuildOrder();
        plSave();
        updateListCaption();
        if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    }
    return firstAdded;
}

static void removeSelected() {
    if (g.sel < 0 || g.sel >= (int)g.pl.size()) return;
    int idx = g.sel;
    if (idx == g.cur) { g.engine.stopPlayback(); g.cur = -1; }
    else if (idx < g.cur) g.cur--;
    g.pl.erase(g.pl.begin() + idx);
    if (g.sel >= (int)g.pl.size()) g.sel = (int)g.pl.size() - 1;
    rebuildOrder();
    plSave();
    setCaptionForTrack();
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void clearPlaylistForce() {
    if (g.pl.empty()) return;
    g.engine.stopPlayback();
    g.engine.cancelPrep();
    g.pl.clear();
    g.cur = -1;
    g.sel = -1;
    g.listTop = 0;
    rebuildOrder();
    plSave();
    setCaptionForTrack();
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}
static void clearPlaylist() {
    if (g.pl.empty()) return;
    // Bulk-destructive: one stray click would wipe the whole list forever.
    // Confirm first, with "No" as the safe default and the count shown.
    int n = (int)g.pl.size();
    std::wstring msg = L"Clear the playlist? This deletes all " + std::to_wstring(n) +
                       (n == 1 ? L" track." : L" tracks.");
    if (MessageBoxW(g.hPlayer ? g.hPlayer : nullptr, msg.c_str(), L"MEQUAVAMP",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return;
    clearPlaylistForce();
}

// ---------------------------------------------------------------------
// dialogs
// ---------------------------------------------------------------------
static void addFilesDialog() {
    wchar_t buf[64000] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hPlayer;
    ofn.lpstrFilter = L"Audio Files\0*.mp3;*.wav;*.wave\0MP3\0*.mp3\0WAV\0*.wav\0All Files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    std::vector<std::wstring> files;
    wchar_t* p = buf;
    if (p[0] && p[wcslen(p)] == 0) {
        files.push_back(p); // single file
    } else {
        std::wstring dir = p;
        p += wcslen(p) + 1;
        std::vector<std::wstring> rest;
        while (*p) { rest.push_back(p); p += wcslen(p) + 1; }
        bool anyFull = false;
        for (auto& s : rest)
            if (s.size() >= 3 && s[1] == L':' && s[2] == L'\\') anyFull = true;
        files.push_back(dir);
        for (auto& s : rest)
            files.push_back(anyFull ? s : dir + L"\\" + s);
    }
    int first = plAddFiles(files);
    if (first >= 0 && !g.engine.hasTrack()) playIndex(first);
}

static void addFolderDialog() {
    BROWSEINFOW bi = {};
    bi.hwndOwner = g.hPlayer;
    bi.lpszTitle = L"Select a folder (adds the .mp3/.wav files inside)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t path[MAX_PATH];
    if (SHGetPathFromIDListW(pidl, path)) {
        std::vector<std::wstring> files;
        const wchar_t* pats[] = { L"*.mp3", L"*.wav" };
        for (auto pat : pats) {
            std::wstring full = std::wstring(path) + L"\\" + pat;
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(full.c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                        files.push_back(std::wstring(path) + L"\\" + fd.cFileName);
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
        }
        std::sort(files.begin(), files.end());
        int first = plAddFiles(files);
        if (first >= 0 && !g.engine.hasTrack()) playIndex(first);
    }
}

static void loadPlaylistDialog() {
    wchar_t buf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hList ? g.hList : g.hPlayer;
    ofn.lpstrFilter = L"Mequavamp Playlist\0*.mqp\0All Files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) plLoadFrom(buf);
}

// ---------------------------------------------------------------------
// settings persistence
// ---------------------------------------------------------------------
static void iniSet(const wchar_t* key, int v) {
    WritePrivateProfileStringW(L"Main", key, std::to_wstring(v).c_str(), g.iniPath.c_str());
}
static void iniSetF(const wchar_t* key, float v) {
    wchar_t b[32];
    swprintf(b, 32, L"%.1f", v);
    WritePrivateProfileStringW(L"Main", key, b, g.iniPath.c_str());
}
static int iniGet(const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(L"Main", key, def, g.iniPath.c_str());
}
static float iniGetF(const wchar_t* key, float def) {
    wchar_t b[32] = {};
    GetPrivateProfileStringW(L"Main", key, L"", b, 32, g.iniPath.c_str());
    return b[0] ? (float)_wtof(b) : def;
}

static void iniSetStr(const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(L"Main", key, v.c_str(), g.iniPath.c_str());
}
static std::wstring iniGetStr(const wchar_t* key, const std::wstring& def) {
    wchar_t b[512];
    GetPrivateProfileStringW(L"Main", key, def.c_str(), b, 512, g.iniPath.c_str());
    return std::wstring(b);
}

static void saveSettings() {
    iniSet(L"Volume", g.volume);
    iniSet(L"Shuffle", g.shuffle ? 1 : 0);
    iniSet(L"Repeat", g.repeat);
    iniSet(L"ListVisible", g.listVisible ? 1 : 0);
    iniSet(L"VizVisible", g.vizVisible ? 1 : 0);
    iniSet(L"WaveVisible", g.waveVisible ? 1 : 0);
    iniSet(L"DropVisible", g.dropVisible ? 1 : 0);
    iniSet(L"EqVisible", g.eqVisible ? 1 : 0);
    iniSet(L"ArtVisible", g.artVisible ? 1 : 0);
    iniSet(L"SkinsVisible", g.skinsVisible ? 1 : 0);
    iniSet(L"GlobalKeys", g.globalKeys ? 1 : 0);
    iniSetF(L"EqOn", g.engine.eq().enabled() ? 1.0f : 0.0f);
    for (int i = 0; i < EQ_SLIDERS; i++)
        iniSetF((L"EqG" + std::to_wstring(i)).c_str(), g.engine.eq().gain(i));
    RECT r;
    if (g.hPlayer && IsWindow(g.hPlayer)) {
        GetWindowRect(g.hPlayer, &r);
        iniSet(L"PX", r.left);
        iniSet(L"PY", r.top);
    }
    if (g.hList && g.listVisible && IsWindow(g.hList)) {
        GetWindowRect(g.hList, &r);
        iniSet(L"LX", r.left);
        iniSet(L"LY", r.top);
        iniSet(L"LW", (r.right - r.left) / g_uiScale);   // persist the 1x base size
        iniSet(L"LH", (r.bottom - r.top) / g_uiScale);
    }
    if (g.hViz && g.vizVisible && IsWindow(g.hViz)) {
        GetWindowRect(g.hViz, &r);
        iniSet(L"VX", r.left);
        iniSet(L"VY", r.top);
    }
    if (g.hVizWave && g.waveVisible && IsWindow(g.hVizWave)) {
        GetWindowRect(g.hVizWave, &r);
        iniSet(L"WVX", r.left);
        iniSet(L"WVY", r.top);
    }
    if (g.hDrop && g.dropVisible && !dropviz::isFullscreen() && IsWindow(g.hDrop)) {
        GetWindowRect(g.hDrop, &r);
        iniSet(L"DropX", r.left);
        iniSet(L"DropY", r.top);
        iniSet(L"DropW", (r.right - r.left) / g_uiScale);
        iniSet(L"DropH", (r.bottom - r.top) / g_uiScale);
    }
    if (g.hEq && g.eqVisible && IsWindow(g.hEq)) {
        GetWindowRect(g.hEq, &r);
        iniSet(L"EQX", r.left);
        iniSet(L"EQY", r.top);
    }
    if (g.hArt && g.artVisible && IsWindow(g.hArt)) {
        GetWindowRect(g.hArt, &r);
        iniSet(L"AX", r.left);
        iniSet(L"AY", r.top);
    }
    if (g.hSkins && g.skinsVisible && IsWindow(g.hSkins)) {
        GetWindowRect(g.hSkins, &r);
        iniSet(L"SkinX", r.left);
        iniSet(L"SkinY", r.top);
    }
    iniSet(L"ListDock", g_dockList);
    iniSet(L"VizDock", g_dockViz);
    iniSet(L"WaveDock", g_dockWave);
    iniSet(L"DropDock", g_dockDrop);
    iniSet(L"EqDock", g_dockEq);
    iniSet(L"ArtDock", g_dockArt);
    iniSet(L"SkinsDock", g_dockSkins);
    iniSetStr(L"Skin", g_skin.name);
    iniSet(L"Magnets", g_magnets ? 1 : 0);
    iniSet(L"UiScale", g_uiScale);
    iniSet(L"AceVisible", g.aceVisible ? 1 : 0);
    iniSet(L"AceTier", g_aceTier);
    iniSet(L"AceThink", g_aceThink ? 1 : 0);
    iniSet(L"AceInstr", g_aceInstr ? 1 : 0);
    iniSet(L"AceOffload", g_aceOffIdx);
    iniSet(L"AceDur", g_aceDurIdx);
    iniSet(L"AceEngine", g_aceEngine);
    iniSet(L"AceCppGpu", g_cppGpu);
    iniSet(L"AceRamCache", g_aceRamCache);
    iniSet(L"AceFreeIdle", g_aceFreeIdle);
    iniSet(L"AceOrch", g_aceOrch);
    iniSet(L"AceQueueOpen", g_aceQueueOpen ? 1 : 0);
    iniSet(L"AceMax", g_aceMaximized ? 1 : 0);
    iniSet(L"AceUiMode", g_aceUiMode);
    iniSet(L"AceV3Scale", (int)(g_aceV3Scale * 100 + 0.5f));
    iniSetStr(L"LtxHost", g_ltxHost);
    iniSet(L"LtxPort", g_ltxPort);
    ace::writeIdlePolicy();
    if (g.hAce && IsWindow(g.hAce)) {
        RECT r; GetWindowRect(g.hAce, &r);
        g.aceX = r.left; g.aceY = r.top;
        iniSet(L"AceX", r.left);
        iniSet(L"AceY", r.top);
        iniSet(L"AceDock", g_dockAce);
    }
    iniSetStr(L"AceRepo", ace::dirRepo());
    iniSetStr(L"AceModels", ace::dirModels());
    iniSetStr(L"AceOut", ace::dirOut());
}

static void loadSettings() {
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    g_uiScale = iniGet(L"UiScale", 1);           // read BEFORE defaults: S() below
    if (g_uiScale < 1) g_uiScale = 1;
    if (g_uiScale > 3) g_uiScale = 3;
    g_magnets = iniGet(L"Magnets", 1) != 0;
    g.startX = sw - S(PW) - 40;
    g.startY = sh - S(PH) - 120;
    g.listX = g.startX - S(320);
    g.listY = g.startY - S(60);
    g.listW = 300;
    g.listH = 300;
    g.vizX = g.startX;
    g.vizY = g.startY - S(92);
    g.waveX = g.startX;
    g.waveY = g.vizY - S(WAVE_CH) - S(6);
    g.dropX = g.startX - S(DROPW) - S(24);
    g.dropY = g.vizY;
    g.eqX = g.startX + S(PW) + 12;
    g.eqY = g.startY;
    g.artX = g.eqX + S(EQW) + 12;
    g.artY = g.startY;
    g.skinX = g.startX - S(320);
    g.skinY = 160;
    g.aceX = g.startX - S(ACEW) - 12;
    g.aceY = g.startY;

    g.volume = iniGet(L"Volume", 70);
    if (g.volume < 0) g.volume = 0;
    if (g.volume > 100) g.volume = 100;
    g.shuffle = iniGet(L"Shuffle", 0) != 0;
    g.repeat = iniGet(L"Repeat", 0);
    if (g.repeat < 0 || g.repeat > 2) g.repeat = 0;
    g.listVisible = iniGet(L"ListVisible", 0) != 0;
    g.vizVisible = iniGet(L"VizVisible", 0) != 0;
    g.waveVisible = iniGet(L"WaveVisible", 0) != 0;
    g.dropVisible = iniGet(L"DropVisible", 0) != 0;
    g.eqVisible = iniGet(L"EqVisible", 0) != 0;
    g.artVisible = iniGet(L"ArtVisible", 0) != 0;
    g.skinsVisible = iniGet(L"SkinsVisible", 0) != 0;
    g.globalKeys = iniGet(L"GlobalKeys", 1) != 0;

    int px = iniGet(L"PX", INT_MIN), py = iniGet(L"PY", INT_MIN);
    if (px != INT_MIN && py != INT_MIN) { g.startX = px; g.startY = py; }
    // keep the (larger at 2x/3x) player fully on screen
    if (g.startX + S(PW) > sw - 4) g.startX = sw - 4 - S(PW);
    if (g.startX < 4) g.startX = 4;
    if (g.startY + S(PH) > sh - 4) g.startY = sh - 4 - S(PH);
    if (g.startY < 4) g.startY = 4;
    int lx = iniGet(L"LX", INT_MIN), ly = iniGet(L"LY", INT_MIN);
    int lw = iniGet(L"LW", INT_MIN), lh = iniGet(L"LH", INT_MIN);
    if (lx != INT_MIN && ly != INT_MIN) {
        g.listX = lx; g.listY = ly;
        if (lw > 100) g.listW = lw;
        if (lh > 100) g.listH = lh;
    }
    int vx = iniGet(L"VX", INT_MIN), vy = iniGet(L"VY", INT_MIN);
    if (vx != INT_MIN && vy != INT_MIN) { g.vizX = vx; g.vizY = vy; }
    int wvx = iniGet(L"WVX", INT_MIN), wvy = iniGet(L"WVY", INT_MIN);
    if (wvx != INT_MIN && wvy != INT_MIN) { g.waveX = wvx; g.waveY = wvy; }
    int dpx = iniGet(L"DropX", INT_MIN), dpy = iniGet(L"DropY", INT_MIN);
    if (dpx != INT_MIN && dpy != INT_MIN) { g.dropX = dpx; g.dropY = dpy; }
    int dpw = iniGet(L"DropW", INT_MIN), dph = iniGet(L"DropH", INT_MIN);
    if (dpw > 200 && dph > 120) { g.dropW = dpw; g.dropH = dph; }
    int ex = iniGet(L"EQX", INT_MIN), ey = iniGet(L"EQY", INT_MIN);
    if (ex != INT_MIN && ey != INT_MIN) { g.eqX = ex; g.eqY = ey; }
    int ax = iniGet(L"AX", INT_MIN), ay = iniGet(L"AY", INT_MIN);
    if (ax != INT_MIN && ay != INT_MIN) { g.artX = ax; g.artY = ay; }
    int snx = iniGet(L"SkinX", INT_MIN), sny = iniGet(L"SkinY", INT_MIN);
    if (snx != INT_MIN && sny != INT_MIN) { g.skinX = snx; g.skinY = sny; }
    g_dockList = iniGet(L"ListDock", 0);
    g_dockViz = iniGet(L"VizDock", 0);
    g_dockWave = iniGet(L"WaveDock", 0);
    g_dockDrop = iniGet(L"DropDock", 0);
    g_dockEq = iniGet(L"EqDock", 0);
    g_dockArt = iniGet(L"ArtDock", 0);
    g_dockSkins = iniGet(L"SkinsDock", 0);
    if (g_dockList < 0 || g_dockList > 4) g_dockList = 0;
    if (g_dockViz < 0 || g_dockViz > 4) g_dockViz = 0;
    if (g_dockWave < 0 || g_dockWave > 4) g_dockWave = 0;
    if (g_dockDrop < 0 || g_dockDrop > 4) g_dockDrop = 0;
    if (g_dockEq < 0 || g_dockEq > 4) g_dockEq = 0;
    if (g_dockArt < 0 || g_dockArt > 4) g_dockArt = 0;
    if (g_dockSkins < 0 || g_dockSkins > 4) g_dockSkins = 0;
    g_pendingSkin = iniGetStr(L"Skin", L"Blood Moon");
    g.aceVisible = iniGet(L"AceVisible", 0) != 0;
    g_aceTier = iniGet(L"AceTier", 0);
    g_aceThink = iniGet(L"AceThink", 1) != 0;
    g_aceInstr = iniGet(L"AceInstr", 0) != 0;
    g_aceOffIdx = iniGet(L"AceOffload", 0);
    g_aceDurIdx = iniGet(L"AceDur", 0);
    g_aceEngine = iniGet(L"AceEngine", 0);
    if (g_aceEngine != 1) g_aceEngine = 0;
    g_cppGpu = iniGet(L"AceCppGpu", 1);   // GPU is the C++ engine's default device
    if (g_cppGpu != 0) g_cppGpu = 1;
    g_aceRamCache = iniGet(L"AceRamCache", 0);
    g_aceFreeIdle = iniGet(L"AceFreeIdle", 0);
    g_aceOrch = iniGet(L"AceOrch", 1);
    g_aceQueueOpen = iniGet(L"AceQueueOpen", 1) != 0;
    g_aceMaximized = iniGet(L"AceMax", 0) != 0;
    { int m = iniGet(L"AceUiMode", -1); g_aceUiMode = (m >= 0 && m <= 2) ? m : (iniGet(L"AceUiV2", 0) ? 1 : 0); }
    { float v = iniGet(L"AceV3Scale", 100) / 100.0f; if (v < 0.7f) v = 0.7f; if (v > 1.5f) v = 1.5f; g_aceV3Scale = v; }
    g_ltxHost = iniGetStr(L"LtxHost", L"127.0.0.1"); g_ltxPort = iniGet(L"LtxPort", 8791); if (g_ltxPort < 1 || g_ltxPort > 65535) g_ltxPort = 8791;
    ace::writeIdlePolicy();
    if (g_aceTier < 0) g_aceTier = 0;
    if (g_aceTier > 1) g_aceTier = 1;
    if (g_aceOffIdx < 0 || g_aceOffIdx > 2) g_aceOffIdx = 0;
    if (g_aceDurIdx < 0 || g_aceDurIdx > 5) g_aceDurIdx = 0;
    g.aceX = iniGet(L"AceX", g.aceX);
    g.aceY = iniGet(L"AceY", g.aceY);
    g_dockAce = iniGet(L"AceDock", 0);
    ace::setDirs(iniGetStr(L"AceRepo", L""), iniGetStr(L"AceModels", L""), iniGetStr(L"AceOut", L""));
    ace::ensureDirs();
    acecpp::initCompute();   // C++ engine compute device + torch lib path
}

static void loadEqSettings() {
    g.engine.eq().setEnabled(iniGetF(L"EqOn", 0.0f) != 0.0f);
    for (int i = 0; i < EQ_SLIDERS; i++)
        g.engine.eq().setGain(i, iniGetF((L"EqG" + std::to_wstring(i)).c_str(), 0.0f));
}

// ---------------------------------------------------------------------
// global hotkeys
// ---------------------------------------------------------------------
static void applyGlobalKeys() {
    if (!g.hPlayer) return;
    static const struct { int id; DWORD mod; UINT vk; } hks[] = {
        { HK_NEXT, MOD_CONTROL | MOD_ALT, VK_RIGHT },
        { HK_PREV, MOD_CONTROL | MOD_ALT, VK_LEFT },
        { HK_PLAY, MOD_CONTROL | MOD_ALT, 'P' },
        { HK_STOP, MOD_CONTROL | MOD_ALT, 'S' },
        { HK_WAVE, MOD_CONTROL | MOD_ALT, 'W' },
        { HK_DROP, MOD_CONTROL | MOD_ALT, 'D' },
    };
    for (auto& h : hks) {
        if (g.globalKeys) RegisterHotKey(g.hPlayer, h.id, h.mod, h.vk);
        else UnregisterHotKey(g.hPlayer, h.id);
    }
}

// ---------------------------------------------------------------------
// player layout & drawing
// ---------------------------------------------------------------------
struct Layout {
    RECT title;
    RECT bAa, bEq, bPl, bVz, bWv, bDrp, bSkn, bMag, bGen, bSize;
    RECT track;
    RECT bPrev, bPlay, bPause, bStop, bNext;
    RECT bShuf, bRep;
    RECT timeR;
    RECT seek;
    RECT vol;
    RECT info;
    RECT stateR;
};

static Layout computeLayout() {
    Layout L;
    L.title = { 0, 0, S(PW), S(15) };
    int bw = S(19), bh = S(12), by = S(1), gap = S(1);   // 10 title buttons must fit beside the wordmark
    L.bVz = { S(PW) - S(4) - bw, by, S(PW) - S(4), by + bh };
    L.bWv = { L.bVz.left - gap - bw, by, L.bVz.left - gap, by + bh };
    L.bDrp = { L.bWv.left - gap - bw, by, L.bWv.left - gap, by + bh };
    L.bPl = { L.bDrp.left - gap - bw, by, L.bDrp.left - gap, by + bh };
    L.bEq = { L.bPl.left - gap - bw, by, L.bPl.left - gap, by + bh };
    L.bAa = { L.bEq.left - gap - bw, by, L.bEq.left - gap, by + bh };
    L.bSkn = { L.bAa.left - gap - bw, by, L.bAa.left - gap, by + bh };
    L.bMag = { L.bSkn.left - gap - bw, by, L.bSkn.left - gap, by + bh };
    L.bGen = { L.bMag.left - gap - bw, by, L.bMag.left - gap, by + bh };
    L.bSize = { L.bGen.left - gap - bw, by, L.bGen.left - gap, by + bh };
    L.track = { S(4), S(17), S(PW) - S(4), S(31) };
    L.bPrev = { S(4), S(33), S(22), S(49) };
    L.bPlay = { S(24), S(33), S(42), S(49) };
    L.bPause = { S(44), S(33), S(62), S(49) };
    L.bStop = { S(64), S(33), S(82), S(49) };
    L.bNext = { S(84), S(33), S(102), S(49) };
    L.bShuf = { S(106), S(33), S(124), S(49) };
    L.bRep = { S(126), S(33), S(144), S(49) };
    L.timeR = { S(148), S(34), S(PW) - S(4), S(48) };
    L.seek = { S(4), S(52), S(PW) - S(4), S(61) };
    L.vol = { S(20), S(65), S(140), S(73) };
    L.info = { S(146), S(63), S(PW) - S(4), S(75) };
    L.stateR = { S(196), S(80), S(PW) - S(4), S(92) };
    return L;
}

static Widget hitWidget(POINT pt) {
    Layout L = computeLayout();
    if (PtInRect(&L.bPrev, pt)) return W_PREV;
    if (PtInRect(&L.bPlay, pt)) return W_PLAY;
    if (PtInRect(&L.bPause, pt)) return W_PAUSE;
    if (PtInRect(&L.bStop, pt)) return W_STOP;
    if (PtInRect(&L.bNext, pt)) return W_NEXT;
    if (PtInRect(&L.bShuf, pt)) return W_SHUF;
    if (PtInRect(&L.bRep, pt)) return W_REP;
    if (PtInRect(&L.bAa, pt)) return W_AA;
    if (PtInRect(&L.bEq, pt)) return W_EQ;
    if (PtInRect(&L.bPl, pt)) return W_PL;
    if (PtInRect(&L.bVz, pt)) return W_VZ;
    if (PtInRect(&L.bWv, pt)) return W_WV;
    if (PtInRect(&L.bDrp, pt)) return W_DRP;
    if (PtInRect(&L.bSkn, pt)) return W_SKIN;
    if (PtInRect(&L.bMag, pt)) return W_MAG;
    if (PtInRect(&L.bGen, pt)) return W_GEN;
    if (PtInRect(&L.bSize, pt)) return W_SIZE;
    return W_NONE;
}

static void doWidget(int w) {
    switch (w) {
    case W_PREV: advance(-1); break;
    case W_PLAY: togglePlay(); break;
    case W_PAUSE:
        if (g.engine.hasTrack()) g.engine.setPaused(!g.engine.isPaused());
        InvalidateRect(g.hPlayer, nullptr, FALSE);
        break;
    case W_STOP: stopAll(); break;
    case W_NEXT: advance(1); break;
    case W_SHUF: toggleShuffle(); break;
    case W_REP: cycleRepeat(); break;
    case W_EQ: toggleEq(); break;
    case W_PL: toggleList(); break;
    case W_VZ: toggleViz(); break;
    case W_WV: toggleWaveViz(); break;
    case W_DRP: toggleDropViz(); break;
    case W_AA: toggleArt(); break;
    case W_SKIN: toggleSkins(); break;
    case W_MAG: toggleMagnets(); break;
    case W_GEN: toggleStudio(); break;
    case W_SIZE: cycleUiScale(); break;
    default: break;
    }
}

// ---------- drawing helpers ----------
static void fillGrad(HDC dc, const RECT& r, COLORREF top, COLORREF bottom) {
    int h = r.bottom - r.top;
    if (h <= 0) return;
    for (int y = r.top; y < r.bottom; y++) {
        double t = (h > 1) ? (double)(y - r.top) / (double)(h - 1) : 0.0;
        RECT row = { r.left, y, r.right, y + 1 };
        fillR(dc, row, theme::mix(top, bottom, t));
    }
}

static void bevel(HDC dc, const RECT& r, COLORREF light, COLORREF dark) {
    RECT t = { r.left, r.top, r.right, r.top + 1 };
    RECT l = { r.left, r.top, r.left + 1, r.bottom };
    RECT b = { r.left, r.bottom - 1, r.right, r.bottom };
    RECT rr = { r.right - 1, r.top, r.right, r.bottom };
    fillR(dc, t, light);
    fillR(dc, l, light);
    fillR(dc, b, dark);
    fillR(dc, rr, dark);
}

static void polyFill(HDC dc, POINT* p, int n, COLORREF col) {
    HBRUSH ob = (HBRUSH)SelectObject(dc, brushFor(col));
    Polygon(dc, p, n);
    SelectObject(dc, ob);
}

// polyline arc (GDI's Arc() takes endpoint points, not angles)
static void arcLine(HDC dc, int cx, int cy, int rad, double a0deg, double a1deg, COLORREF col) {
    HPEN pen = CreatePen(PS_SOLID, 1, col);
    HPEN old = (HPEN)SelectObject(dc, pen);
    const double PI = 3.14159265358979;
    double a0 = a0deg * PI / 180.0, a1 = a1deg * PI / 180.0;
    int n = 28;
    LONG px = (LONG)(cx + rad * cos(a0)), py = (LONG)(cy - rad * sin(a0));
    for (int i = 1; i <= n; i++) {
        double a = a0 + (a1 - a0) * i / n;
        LONG qx = (LONG)(cx + rad * cos(a)), qy = (LONG)(cy - rad * sin(a));
        MoveToEx(dc, px, py, nullptr);
        LineTo(dc, qx, qy);
        px = qx; py = qy;
    }
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void drawTransport(HDC dc, RECT r, int kind, bool hov, bool prs, bool active) {
    COLORREF bg = prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.5)
                : hov ? theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.08)
                      : theme::PANEL;
    fillR(dc, r, bg);
    bevel(dc, r,
          prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.4) : theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.10),
          prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.6) : theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    if (prs) { cx += 0; cy += S(1); }
    COLORREF col = active ? theme::RED_HI
                        : (hov ? theme::mix(theme::RED, RGB(255, 255, 255), 0.35) : theme::RED);
    if (prs) col = theme::mix(col, RGB(0, 0, 0), 0.3);
    POINT p[4];
    switch (kind) {
    case W_PLAY:
        p[0] = { cx - S(3), cy - S(5) }; p[1] = { cx - S(3), cy + S(5) }; p[2] = { cx + S(5), cy };
        polyFill(dc, p, 3, col);
        break;
    case W_PAUSE: {
        RECT a = { cx - S(4), cy - S(5), cx - S(1), cy + S(5) };
        RECT b = { cx + S(1), cy - S(5), cx + S(4), cy + S(5) };
        FillRect(dc, &a, brushFor(col));
        FillRect(dc, &b, brushFor(col));
        break;
    }
    case W_STOP: {
        RECT a = { cx - S(4), cy - S(4), cx + S(4), cy + S(4) };
        FillRect(dc, &a, brushFor(col));
        break;
    }
    case W_PREV: { // |<
        RECT bar = { cx - S(8), cy - S(5), cx - S(6), cy + S(5) };
        FillRect(dc, &bar, brushFor(col));
        p[0] = { cx + S(2), cy - S(5) }; p[1] = { cx + S(2), cy + S(5) }; p[2] = { cx - S(4), cy };
        polyFill(dc, p, 3, col);
        break;
    }
    case W_NEXT: { // >|
        p[0] = { cx - S(2), cy - S(5) }; p[1] = { cx - S(2), cy + S(5) }; p[2] = { cx + S(4), cy };
        polyFill(dc, p, 3, col);
        RECT bar = { cx + S(6), cy - S(5), cx + S(8), cy + S(5) };
        FillRect(dc, &bar, brushFor(col));
        break;
    }
    default: break;
    }
}

static void drawToggleGlyph(HDC dc, RECT r, int kind, bool on, bool hov, bool prs) {
    COLORREF bg = prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.4)
                : hov ? theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.08)
                      : theme::PANEL;
    fillR(dc, r, bg);
    bevel(dc, r,
          prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.3) : theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.10),
          theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
    FrameRect(dc, &r, brushFor(on ? theme::RED : theme::PANEL2));
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    COLORREF col = on ? theme::RED_HI : (hov ? theme::TEXT : theme::TEXT_DIM);
    POINT p[4];
    if (kind == W_SHUF) {
        // crossing arrows
        HPEN pen = CreatePen(PS_SOLID, 1, col);
        HPEN old = (HPEN)SelectObject(dc, pen);
        MoveToEx(dc, cx - S(6), cy + S(3), nullptr); LineTo(dc, cx + S(3), cy - S(3));
        MoveToEx(dc, cx - S(6), cy - S(3), nullptr); LineTo(dc, cx + S(3), cy + S(3));
        SelectObject(dc, old);
        DeleteObject(pen);
        p[0] = { cx + S(7), cy - S(3) }; p[1] = { cx + S(2), cy - S(5) }; p[2] = { cx + S(2), cy - S(1) };
        polyFill(dc, p, 3, col);
        p[0] = { cx + S(7), cy + S(3) }; p[1] = { cx + S(2), cy + S(1) }; p[2] = { cx + S(2), cy + S(5) };
        polyFill(dc, p, 3, col);
    } else {
        // loop arrow: ~300-degree arc + head at the top-right gap
        arcLine(dc, cx, cy, S(5), 80, -210, col);
        p[0] = { cx + S(6), cy - S(1) }; p[1] = { cx + S(1), cy - S(5) }; p[2] = { cx + S(1), cy + S(1) };
        polyFill(dc, p, 3, col);
    }
}

static void drawTitleBtn(HDC dc, RECT r, const wchar_t* label, bool hov, bool prs, bool active) {
    COLORREF bg = prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.4)
                : hov ? theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.08)
                      : theme::PANEL2;
    fillR(dc, r, bg);
    bevel(dc, r,
          prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.3) : theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.10),
          theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
    FrameRect(dc, &r, brushFor(active ? theme::RED : theme::RED_DIM));
    SelectObject(dc, g.pfSmall);
    SetTextColor(dc, (active || hov || prs) ? theme::RED_HI : theme::TEXT_DIM);
    DrawTextW(dc, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void drawBar(HDC dc, RECT r, double frac, bool isSeek) {
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    fillR(dc, r, theme::LED_BG);
    int w = r.right - r.left;
    int fw = (int)(frac * (double)w);
    if (fw > 1) {
        for (int x = r.left; x < r.left + fw; x++) {
            double t = (double)(x - r.left) / (double)w;
            RECT col1 = { x, r.top, x + 1, r.bottom };
            COLORREF c = isSeek ? theme::mix(theme::RED_DIM, theme::RED, t * 2 > 1 ? 1 : t * 2)
                                : theme::mix(theme::RED_DIM, theme::RED, 0.55);
            fillR(dc, col1, c);
        }
        RECT hi = { r.left, r.top, r.left + fw, r.top + S(1) };
        fillR(dc, hi, theme::mix(theme::RED, RGB(255, 255, 255), isSeek ? 0.22 : 0.12));
    }
    int tx = r.left + fw;
    if (tx > r.right - S(3)) tx = r.right - S(3);
    RECT th = { tx, r.top - S(1), tx + S(3), r.bottom + S(1) };
    fillR(dc, th, theme::mix(theme::WHITE, theme::RED_HI, 0.3));
    bevel(dc, th, theme::mix(theme::WHITE, theme::RED_HI, 0.55), theme::mix(theme::RED, RGB(0, 0, 0), 0.4));
    FrameRect(dc, &r, brushFor(theme::PANEL2));
}

static void drawSpeaker(HDC dc, RECT r) {
    int cx = r.left + S(2), cy = (r.top + r.bottom) / 2;
    COLORREF c = theme::TEXT_DIM;
    RECT box = { cx, cy - S(2), cx + S(3), cy + S(2) };
    FillRect(dc, &box, brushFor(c));
    POINT cone[4] = { { cx + S(3), cy - S(2) }, { cx + S(8), cy - S(5) }, { cx + S(8), cy + S(5) }, { cx + S(3), cy + S(2) } };
    polyFill(dc, cone, 4, c);
    arcLine(dc, cx + S(9), cy, S(3), 55, -55, c);
    arcLine(dc, cx + S(9), cy, S(6), 50, -50, c);
}

static void drawFangs(HDC dc, int x, int y) {
    RECT gum = { x, y, x + S(26), y + S(4) };
    fillR(dc, gum, theme::GUM);
    RECT ghi = { x, y, x + S(26), y + S(1) };
    fillR(dc, ghi, theme::mix(theme::GUM, RGB(255, 255, 255), 0.12));
    // curved fangs (5-point polygons)
    POINT f1[5] = { { x + S(3), y + S(4) }, { x + S(11), y + S(4) }, { x + S(10), y + S(8) }, { x + S(7), y + S(15) }, { x + S(4), y + S(8) } };
    POINT f2[5] = { { x + S(15), y + S(4) }, { x + S(23), y + S(4) }, { x + S(22), y + S(8) }, { x + S(19), y + S(15) }, { x + S(16), y + S(8) } };
    polyFill(dc, f1, 5, theme::FANG);
    polyFill(dc, f2, 5, theme::FANG);
    // subtle shading on the right edge of each fang
    POINT s1[3] = { { x + S(9), y + S(5) }, { x + S(10), y + S(8) }, { x + S(7), y + S(14) } };
    POINT s2[3] = { { x + S(21), y + S(5) }, { x + S(22), y + S(8) }, { x + S(19), y + S(14) } };
    polyFill(dc, s1, 3, theme::mix(theme::FANG, theme::GUM, 0.35));
    polyFill(dc, s2, 3, theme::mix(theme::FANG, theme::GUM, 0.35));
}

static void drawWordmark(HDC dc, RECT wr) {
    SelectObject(dc, g.fWord);
    SetTextColor(dc, RGB(52, 3, 7));
    RECT g1 = { wr.left + S(2), wr.top + S(2), wr.right + S(2), wr.bottom + S(2) };
    DrawTextW(dc, L"MEQUAVAMP", -1, &g1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SetTextColor(dc, RGB(96, 8, 12));
    RECT g2 = { wr.left + S(1), wr.top + S(1), wr.right + S(1), wr.bottom + S(1) };
    DrawTextW(dc, L"MEQUAVAMP", -1, &g2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SetTextColor(dc, theme::RED_HI);
    DrawTextW(dc, L"MEQUAVAMP", -1, &wr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void drawPlayer(HDC target) {
    RECT cr;
    GetClientRect(g.hPlayer, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    HDC dc = mem;
    SetBkMode(dc, TRANSPARENT); // before ANY text: no white boxes behind glyphs

    Layout L = computeLayout();
    // background: subtle vertical gradient for depth
    fillGrad(dc, cr, theme::mix(theme::BG, RGB(30, 8, 10), 0.35), theme::BG);

    // ---- title bar ----
    fillGrad(dc, L.title, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.06), theme::PANEL);
    RECT thi = { 0, 0, cw, 1 };
    fillR(dc, thi, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.14));
    RECT tline = { 0, S(15), cw, S(15) + 1 };
    fillR(dc, tline, theme::RED_DIM);
    SelectObject(dc, g.pfSmall);
    SetTextColor(dc, theme::RED_HI);
    RECT tt = L.title;
    tt.left = S(4);
    DrawTextW(dc, L"MEQUAVAMP", -1, &tt, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    drawTitleBtn(dc, L.bAa, L"ART", g_hover == W_AA, g_press == W_AA, g.artVisible);
    drawTitleBtn(dc, L.bEq, L"EQ", g_hover == W_EQ, g_press == W_EQ, g.eqVisible);
    drawTitleBtn(dc, L.bPl, L"PL", g_hover == W_PL, g_press == W_PL, g.listVisible);
    drawTitleBtn(dc, L.bVz, L"VZ", g_hover == W_VZ, g_press == W_VZ, g.vizVisible);
    drawTitleBtn(dc, L.bWv, L"WV", g_hover == W_WV, g_press == W_WV, g.waveVisible);
    drawTitleBtn(dc, L.bDrp, L"MD", g_hover == W_DRP, g_press == W_DRP, g.dropVisible);
    drawTitleBtn(dc, L.bSkn, L"SKN", g_hover == W_SKIN, g_press == W_SKIN, g.skinsVisible);
    drawTitleBtn(dc, L.bMag, L"MAG", g_hover == W_MAG, g_press == W_MAG, g_magnets);
    drawTitleBtn(dc, L.bGen, L"GEN", g_hover == W_GEN, g_press == W_GEN, g.aceVisible);
    {
        wchar_t szl[3] = { (wchar_t)(L'0' + g_uiScale), L'X', 0 };  // 1X / 2X / 3X
        drawTitleBtn(dc, L.bSize, szl, g_hover == W_SIZE, g_press == W_SIZE, g_uiScale > 1);
    }

    // ---- track row (marquee) with top inner shadow ----
    RECT shadow = { 0, S(16), cw, S(16) + 1 };
    fillR(dc, shadow, theme::mix(theme::BG, RGB(0, 0, 0), 0.5));

    std::wstring trackText;
    if (!g.errMsg.empty() && GetTickCount() < g.errUntil) trackText = g.errMsg;
    else if (g.cur >= 0 && g.cur < (int)g.pl.size()) trackText = g.pl[g.cur].display;
    else if (g.engine.hasTrack()) trackText = baseNameNoExt(g.engine.currentPath());
    else if (!g.pl.empty()) trackText = L"— playlist ready —";
    else trackText = L"add tracks, then press play";

    SelectObject(dc, g.pfUi);
    SetTextColor(dc, theme::TEXT);

    int dcSave = SaveDC(dc);
    IntersectClipRect(dc, L.track.left, L.track.top, L.track.right, L.track.bottom);
    SIZE ts;
    GetTextExtentPoint32W(dc, trackText.c_str(), (int)trackText.size(), &ts);
    int avail = L.track.right - L.track.left;
    if (ts.cx <= avail) {
        DrawTextW(dc, trackText.c_str(), -1, &L.track, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    } else {
        int period = ts.cx + S(60);
        int off = g_marq % period;
        RECT r1 = L.track;
        r1.left -= off; r1.right -= off;
        DrawTextW(dc, trackText.c_str(), -1, &r1, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        RECT r2 = L.track;
        r2.left += period - off; r2.right += period - off;
        DrawTextW(dc, trackText.c_str(), -1, &r2, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }
    RestoreDC(dc, dcSave);

    // ---- transport ----
    bool playing = g.engine.isPlaying();
    bool paused = g.engine.hasTrack() && g.engine.isPaused();
    drawTransport(dc, L.bPrev, W_PREV, g_hover == W_PREV, g_press == W_PREV, false);
    drawTransport(dc, L.bPlay, W_PLAY, g_hover == W_PLAY, g_press == W_PLAY, playing && !paused);
    drawTransport(dc, L.bPause, W_PAUSE, g_hover == W_PAUSE, g_press == W_PAUSE, paused);
    drawTransport(dc, L.bStop, W_STOP, g_hover == W_STOP, g_press == W_STOP, false);
    drawTransport(dc, L.bNext, W_NEXT, g_hover == W_NEXT, g_press == W_NEXT, false);
    drawToggleGlyph(dc, L.bShuf, W_SHUF, g.shuffle, g_hover == W_SHUF, g_press == W_SHUF);
    drawToggleGlyph(dc, L.bRep, W_REP, g.repeat != 0, g_hover == W_REP, g_press == W_REP);

    // ---- LED time panel ----
    fillR(dc, L.timeR, theme::LED_BG);
    bevel(dc, L.timeR, theme::mix(theme::LED_BG, RGB(0, 0, 0), 0.55), theme::mix(theme::LED_BG, RGB(255, 255, 255), 0.07));
    SelectObject(dc, g.fLed);
    double pos = g.engine.position(), dur = g.engine.duration();
    std::wstring tstr;
    if (g_dragSeek && dur > 0) tstr = fmtTime(g_dragFrac * dur) + L" / " + fmtTime(dur);
    else tstr = fmtTime(pos) + L" / " + fmtTime(dur);
    RECT tr2 = L.timeR;
    tr2.right -= S(5);
    SetTextColor(dc, RGB(70, 8, 6));
    RECT ghost = { tr2.left + S(1), tr2.top + S(1), tr2.right + S(1), tr2.bottom + S(1) };
    DrawTextW(dc, tstr.c_str(), -1, &ghost, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SetTextColor(dc, theme::LED_TXT);
    DrawTextW(dc, tstr.c_str(), -1, &tr2, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    // ---- seek + volume ----
    double sfrac = 0;
    if (dur > 0) sfrac = g_dragSeek ? g_dragFrac : (pos / dur);
    drawBar(dc, L.seek, sfrac, true);
    drawBar(dc, L.vol, g.volume / 100.0, false);
    drawSpeaker(dc, { S(4), S(63), S(18), S(75) });

    // seek hover preview
    if (g_seekHoverX >= 0 && !g_dragSeek && dur > 0 && g.engine.hasTrack()) {
        double hf = (double)(g_seekHoverX - L.seek.left) / (double)(L.seek.right - L.seek.left);
        if (hf >= 0 && hf <= 1) {
            std::wstring ht = fmtTime(hf * dur);
            SIZE hs;
            SelectObject(dc, g.pfSmall);
            GetTextExtentPoint32W(dc, ht.c_str(), (int)ht.size(), &hs);
            int hx = g_seekHoverX - hs.cx / 2 - S(4);
            if (hx < S(2)) hx = S(2);
            if (hx > cw - hs.cx - S(12)) hx = cw - hs.cx - S(12);
            RECT hb = { hx, S(41), hx + hs.cx + S(8), S(52) };
            fillR(dc, hb, theme::LED_BG);
            FrameRect(dc, &hb, brushFor(theme::RED_DIM));
            SetTextColor(dc, theme::LED_TXT);
            DrawTextW(dc, ht.c_str(), -1, &hb, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    // ---- codec info ----
    SelectObject(dc, g.pfSmall);
    SetTextColor(dc, theme::TEXT_DIM);
    std::wstring info;
    if (g.engine.hasTrack()) {
        info = g.engine.codec();
        info += L"  ";
        std::wostringstream os;
        os << (g.engine.rate() / 1000.0) << L"kHz";
        info += os.str();
        if (g.engine.bitrateKbps() > 0)
            info += L"  " + std::to_wstring(g.engine.bitrateKbps()) + L"kbps";
        info += (g.engine.sourceChannels() == 1) ? L"  MONO" : L"  STEREO";
        if (g.engine.eq().enabled() && !g.engine.eq().isFlat()) info += L"  EQ";
    } else {
        info = g.noAudio ? L"NO AUDIO DEVICE" : L"MEQUAVAMP v2.0";
    }
    DrawTextW(dc, info.c_str(), -1, &L.info, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    // ---- bottom: fangs, wordmark, state ----
    drawFangs(dc, S(6), S(82));
    RECT wr = { S(36), S(76), S(154), S(98) };
    drawWordmark(dc, wr);

    std::wstring state;
    COLORREF sc;
    if (!g.engine.hasTrack()) { state = g.pl.empty() ? L"READY" : L"STOPPED"; sc = theme::TEXT_DIM; }
    else if (paused) { state = L"PAUSED"; sc = theme::EMBER; }
    else { state = L"PLAYING"; sc = theme::RED_HI; }
    SelectObject(dc, g.fLed);
    SetTextColor(dc, sc);
    SIZE ss;
    GetTextExtentPoint32W(dc, state.c_str(), (int)state.size(), &ss);
    int sx = L.stateR.right - ss.cx;
    DrawTextW(dc, state.c_str(), -1, &L.stateR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    // status dot left of the text
    {
        HBRUSH ob = (HBRUSH)SelectObject(dc, brushFor(sc));
        HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        int dy = (L.stateR.top + L.stateR.bottom) / 2;
        Ellipse(dc, sx - S(11), dy - S(3), sx - S(5), dy + S(3));
        SelectObject(dc, op);
        SelectObject(dc, ob);
    }

    // ---- frame ----
    FrameRect(dc, &cr, brushFor(theme::RED_DIM));
    RECT inner = { 1, 1, cw - 1, chh - 1 };
    // subtle inner top highlight
    RECT ih = { 1, 1, cw - 1, 2 };
    fillR(dc, ih, theme::mix(theme::BG, RGB(255, 255, 255), 0.05));
    (void)inner;

    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}


// Drop handler support: a dropped folder contributes the audio files inside
// it (non-recursive); plain files pass through. Preserves drop order.
static void expandDroppedPaths(std::vector<std::wstring>& out) {
    std::vector<std::wstring> result;
    for (const auto& p : out) {
        DWORD fa = GetFileAttributesW(p.c_str());
        if (fa != INVALID_FILE_ATTRIBUTES && (fa & FILE_ATTRIBUTE_DIRECTORY)) {
            const wchar_t* pats[] = { L"*.mp3", L"*.wav" };
            for (auto pat : pats) {
                std::wstring full = p + L"\\" + pat;
                WIN32_FIND_DATAW fd;
                HANDLE h = FindFirstFileW(full.c_str(), &fd);
                if (h != INVALID_HANDLE_VALUE) {
                    do {
                        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                            result.push_back(p + L"\\" + fd.cFileName);
                    } while (FindNextFileW(h, &fd));
                    FindClose(h);
                }
            }
        } else {
            result.push_back(p);
        }
    }
    out = result;
}

// ---------------------------------------------------------------------
// player window
// ---------------------------------------------------------------------
static void playerMenuCmd(int cmd) {
    switch (cmd) {
    case ID_PLAYPAUSE: togglePlay(); break;
    case ID_STOP: stopAll(); break;
    case ID_PREV: advance(-1); break;
    case ID_NEXT: advance(1); break;
    case ID_ADDF: addFilesDialog(); break;
    case ID_ADDD: addFolderDialog(); break;
    case ID_SHUFC: toggleShuffle(); break;
    case ID_REPC: cycleRepeat(); break;
    case ID_VIZM: toggleViz(); break;
    case ID_WVIZM: toggleWaveViz(); break;
    case ID_DRPM: toggleDropViz(); break;
    case ID_LSTM: toggleList(); break;
    case ID_EQM: toggleEq(); break;
    case ID_MAGM: toggleMagnets(); break;
    case ID_ACEM: toggleStudio(); break;
    case ID_UISCM: cycleUiScale(); break;
    case ID_WEBM: {
        if (web::running()) {
            web::stop();
            web::setOn(false);
        } else {
            std::string werr;
            if (web::start(&werr)) web::setOn(true);
            else { setErrMsg(L"web: " + u8tow(werr.c_str())); web::setOn(false); }
        }
        web::saveConfig();
        saveSettings();
        break;
    }
    case ID_WEBLIBM: web::setLib(!web::cfg().lib); web::saveConfig(); break;
    case ID_WEBGENM: web::setGen(!web::cfg().gen); web::saveConfig(); break;
    case ID_ARTM: toggleArt(); break;
    case ID_SKNM: toggleSkins(); break;
    case ID_GHK:
        g.globalKeys = !g.globalKeys;
        applyGlobalKeys();
        saveSettings();
        break;
    case ID_EXIT:
        if (!g.exiting) { g.exiting = true; saveSettings(); PostQuitMessage(0); }
        break;
    }
}

// ---------------------------------------------------------------------
// system tray (classic Winamp: icon + right-click menu; also the way
// back when the WS_POPUP player is minimized and has no taskbar button)
// ---------------------------------------------------------------------
static void trayAdd() {
    if (!g.hPlayer) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g.hPlayer;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON));
    wcsncpy(nid.szTip, L"MEQUAVAMP", 63);
    Shell_NotifyIconW(NIM_ADD, &nid);
}

static void trayRemove() {
    if (!g.hPlayer) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g.hPlayer;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void trayMenu() {
    POINT pt;
    GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_TRAY_PLAY,
        (g.engine.isPlaying() && !g.engine.isPaused()) ? L"&Pause" : L"&Play");
    AppendMenuW(m, MF_STRING, ID_TRAY_STOP, L"S&top");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_PREV, L"&Previous");
    AppendMenuW(m, MF_STRING, ID_TRAY_NEXT, L"&Next");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_SHOW, L"&Open MEQUAVAMP");
    AppendMenuW(m, MF_STRING, ID_TRAY_EXIT, L"E&xit");
    SetForegroundWindow(g.hPlayer);              // so the menu dismisses on click-away
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hPlayer, nullptr);
    PostMessageW(g.hPlayer, WM_NULL, 0, 0);      // required for correct menu dismissal
    DestroyMenu(m);
    switch (cmd) {
    case ID_TRAY_PLAY: togglePlay(); break;
    case ID_TRAY_STOP: stopAll(); break;
    case ID_TRAY_PREV: advance(-1); break;
    case ID_TRAY_NEXT: advance(1); break;
    case ID_TRAY_SHOW:
        ShowWindow(g.hPlayer, SW_RESTORE);
        SetForegroundWindow(g.hPlayer);
        break;
    case ID_TRAY_EXIT: playerMenuCmd(ID_EXIT); break;
    }
}

static LRESULT CALLBACK PlayerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_msgTaskbarCreated && msg == g_msgTaskbarCreated) { trayAdd(); return 0; }
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 250, nullptr); // position / state refresh
        SetTimer(hwnd, 2, 130, nullptr); // marquee
        SetTimer(hwnd, 3, 400, nullptr); // agent command poll
        DragAcceptFiles(hwnd, TRUE);
        return 0;

    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_PRINTCLIENT:
        drawPlayer((HDC)wp);  // offscreen capture (PrintWindow) — z-order independent
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        Layout L = computeLayout();
        if (PtInRect(&L.bAa, pt) || PtInRect(&L.bEq, pt) ||
            PtInRect(&L.bPl, pt) || PtInRect(&L.bVz, pt) || PtInRect(&L.bWv, pt) ||
            PtInRect(&L.bDrp, pt) || PtInRect(&L.bSkn, pt) ||
            PtInRect(&L.bMag, pt) || PtInRect(&L.bGen, pt) ||
            PtInRect(&L.bSize, pt))
            return HTCLIENT;
        if (pt.y < 15) return HTCAPTION; // system-drag the skinned title bar
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_MOVING:
        dockFollowRect(*(RECT*)lp);  // docked satellites track the player live
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_MOVE:
        dockFollowAll();
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (g_dragSeek || g_dragVol) {
            Layout L = computeLayout();
            if (g_dragSeek) {
                double f = (double)(pt.x - L.seek.left) / (double)(L.seek.right - L.seek.left);
                if (f < 0) f = 0;
                if (f > 1) f = 1;
                g_dragFrac = f;
            }
            if (g_dragVol) {
                double f = (double)(pt.x - L.vol.left) / (double)(L.vol.right - L.vol.left);
                if (f < 0) f = 0;
                if (f > 1) f = 1;
                setVol((int)(f * 100.0 + 0.5));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        Layout L = computeLayout();
        int hoverSeek = PtInRect(&L.seek, pt) ? pt.x : -1;
        if (hoverSeek != g_seekHoverX) {
            g_seekHoverX = hoverSeek;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        int w = hitWidget(pt);
        if (w != g_hover) {
            g_hover = w;
            SetCursor(LoadCursorW(nullptr, w == W_NONE ? IDC_ARROW : IDC_HAND));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSEWHEEL:
        // Winamp-style: the wheel over the main window nudges the volume
        if (GET_WHEEL_DELTA_WPARAM(wp) != 0)
            setVol(g.volume + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 5 : -5));
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        Layout L = computeLayout();
        if (PtInRect(&L.seek, pt)) {
            g_dragSeek = true;
            double f = (double)(pt.x - L.seek.left) / (double)(L.seek.right - L.seek.left);
            if (f < 0) f = 0;
            if (f > 1) f = 1;
            g_dragFrac = f;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (PtInRect(&L.vol, pt)) {
            g_dragVol = true;
            double f = (double)(pt.x - L.vol.left) / (double)(L.vol.right - L.vol.left);
            if (f < 0) f = 0;
            if (f > 1) f = 1;
            setVol((int)(f * 100.0 + 0.5));
            SetCapture(hwnd);
            return 0;
        }
        int w = hitWidget(pt);
        if (w != W_NONE) {
            g_press = w;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_LBUTTONUP: {
        if (g_dragSeek) {
            g_dragSeek = false;
            ReleaseCapture();
            seekCurrent(g_dragFrac * g.engine.duration());
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (g_dragVol) {
            g_dragVol = false;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int w = hitWidget(pt);
        if (g_press != W_NONE) {
            if (w == g_press) doWidget(g_press);
            g_press = W_NONE;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_CAPTURECHANGED:
        g_press = W_NONE;
        g_dragSeek = false;
        g_dragVol = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, ID_PLAYPAUSE, g.engine.isPlaying() ? L"&Pause" : L"&Play");
        AppendMenuW(m, MF_STRING, ID_STOP, L"S&top");
        AppendMenuW(m, MF_STRING, ID_PREV, L"&Previous");
        AppendMenuW(m, MF_STRING, ID_NEXT, L"&Next");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_ADDF, L"Add &File...");
        AppendMenuW(m, MF_STRING, ID_ADDD, L"Add &Folder...");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_SHUFC, L"Shuffle");
        AppendMenuW(m, MF_STRING, ID_REPC,
            g.repeat == 2 ? L"Repeat One" : g.repeat == 1 ? L"Repeat All" : L"Repeat Off");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_EQM, L"&Equalizer");
        AppendMenuW(m, MF_STRING, ID_ARTM, L"Album &Art");
        AppendMenuW(m, MF_STRING, ID_VIZM, L"Visualizer");
        AppendMenuW(m, MF_STRING, ID_WVIZM, L"Waveform visualizer");
        AppendMenuW(m, MF_STRING, ID_DRPM, L"MEGADROP &shader visualizer");
        AppendMenuW(m, MF_STRING, ID_LSTM, L"Playlist");
        AppendMenuW(m, MF_STRING, ID_SKNM, L"&Skins...");
        AppendMenuW(m, MF_STRING, ID_MAGM, L"Magnetic &docking");
        AppendMenuW(m, MF_STRING, ID_ACEM, L"AceStep &Studio...");
        {
            wchar_t ul[32];
            swprintf(ul, 32, L"UI scale: %d00%%", g_uiScale);
            AppendMenuW(m, MF_STRING, ID_UISCM, ul);
        }
        AppendMenuW(m, MF_STRING, ID_WEBM, L"&Web server");
        AppendMenuW(m, MF_STRING, ID_WEBLIBM, L"Web: serve &library");
        AppendMenuW(m, MF_STRING, ID_WEBGENM, L"Web: serve &generator");
        AppendMenuW(m, MF_STRING, ID_GHK, L"Global hotkeys");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_EXIT, L"E&xit");
        CheckMenuItem(m, ID_SHUFC, MF_BYCOMMAND | (g.shuffle ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_REPC, MF_BYCOMMAND | (g.repeat ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_VIZM, MF_BYCOMMAND | (g.vizVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_WVIZM, MF_BYCOMMAND | (g.waveVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_DRPM, MF_BYCOMMAND | (g.dropVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_LSTM, MF_BYCOMMAND | (g.listVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_EQM, MF_BYCOMMAND | (g.eqVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_SKNM, MF_BYCOMMAND | (g.skinsVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_MAGM, MF_BYCOMMAND | (g_magnets ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_ACEM, MF_BYCOMMAND | (g.aceVisible ? MF_CHECKED : MF_UNCHECKED));
        {
            const web::Config& wc = web::cfg();
            CheckMenuItem(m, ID_WEBM, MF_BYCOMMAND | (wc.on ? MF_CHECKED : MF_UNCHECKED));
            CheckMenuItem(m, ID_WEBLIBM, MF_BYCOMMAND | (wc.lib ? MF_CHECKED : MF_UNCHECKED));
            CheckMenuItem(m, ID_WEBGENM, MF_BYCOMMAND | (wc.gen ? MF_CHECKED : MF_UNCHECKED));
        }
        CheckMenuItem(m, ID_GHK, MF_BYCOMMAND | (g.globalKeys ? MF_CHECKED : MF_UNCHECKED));
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(m);
        if (cmd) playerMenuCmd(cmd);
        return 0;
    }

    case WM_KEYDOWN:
        switch (wp) {
        case VK_SPACE: togglePlay(); return 0;
        case 'Z': advance(-1); break;
        case 'X': advance(1); break;
        case 'S': stopAll(); return 0;
        case VK_UP: setVol(g.volume + 5); return 0;
        case VK_DOWN: setVol(g.volume - 5); return 0;
        case VK_LEFT: seekCurrent(g.engine.position() - 5); return 0;
        case VK_RIGHT: seekCurrent(g.engine.position() + 5); return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_HOTKEY:
        switch (wp) {
        case HK_NEXT: advance(1); return 0;
        case HK_PREV: advance(-1); return 0;
        case HK_PLAY: togglePlay(); return 0;
        case HK_STOP: stopAll(); return 0;
        case HK_WAVE: toggleWaveViz(); return 0;
        case HK_DROP: toggleDropViz(); return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_TRAYICON:
        if (LOWORD(lp) == WM_RBUTTONUP) trayMenu();
        else if (LOWORD(lp) == WM_LBUTTONDBLCLK) {
            ShowWindow(g.hPlayer, SW_RESTORE);
            SetForegroundWindow(g.hPlayer);
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        drawPlayer(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_TIMER:
        if (wp == 1) {
            if (!g.errMsg.empty() && GetTickCount() >= g.errUntil) g.errMsg.clear();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == 2) {
            g_marq++;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == 3) {
            agentPoll();
        }
        return 0;

    case WM_MQ_STREAMEND:
        trackEnded();
        return 0;

    case WM_MQ_VOICEERROR:
        setErrMsg(L"audio engine error");
        return 0;

    case WM_DROPFILES: {
        HDROP hDrop = (HDROP)wp;
        std::vector<std::wstring> files;
        UINT n = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; i++) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0 || len > MAX_PATH * 8) continue;
            std::vector<wchar_t> buf(len + 1);
            DragQueryFileW(hDrop, i, buf.data(), len + 1);
            files.push_back(buf.data());
        }
        DragFinish(hDrop);
        expandDroppedPaths(files);
        int skipped = 0;
        for (const auto& f : files)
            if (!isAudioExt(extOf(f))) skipped++;
        int first = plAddFiles(files);
        if (skipped > 0)
            setErrMsg(std::to_wstring(skipped) + L" file(s) skipped (MP3/WAV only)");
        if (first >= 0 && !g.engine.hasTrack()) playIndex(first);
        return 0;
    }

    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;

    case WM_CLOSE:
        if (!g.exiting) {
            g.exiting = true;
            saveSettings();
            PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------
// playlist window
// ---------------------------------------------------------------------
static void listButtonRects(RECT out[6], int cw, int listH) {
    const int gap = S(2), margin = S(4);
    int bw = (cw - 2 * margin - 5 * gap) / 6;
    if (bw < S(20)) bw = S(20);
    for (int i = 0; i < 6; i++) {
        int x = margin + i * (bw + gap);
        out[i] = { x, listH + S(3), x + bw, listH + S(3) + S(16) };
    }
}

static void ensureListVisible() {
    if (!g.hList) return;
    RECT cr;
    GetClientRect(g.hList, &cr);
    int listH = cr.bottom - btnBarH() - hdrH();
    int vis = listH / rowH();
    if (vis < 1) vis = 1;
    int count = (int)g.pl.size();
    int maxTop = count > vis ? count - vis : 0;
    if (g.sel < g.listTop) g.listTop = g.sel;
    else if (g.sel >= g.listTop + vis) g.listTop = g.sel - vis + 1;
    if (g.listTop < 0) g.listTop = 0;
    if (g.listTop > maxTop) g.listTop = maxTop;
}

static void listButtonAction(int i) {
    switch (i) {
    case 0: addFilesDialog(); break;
    case 1: addFolderDialog(); break;
    case 2: removeSelected(); break;
    case 3: clearPlaylist(); break;
    case 4: plSave(); setErrMsg(L"playlist saved"); break;
    case 5: loadPlaylistDialog(); break;
    }
}

static int g_hoverListRow = -1;

static void paintList(HWND hwnd, HDC target) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    HDC dc = mem;
    SetBkMode(dc, TRANSPARENT);

    int listH = chh - btnBarH() - hdrH();
    if (listH < rowH()) listH = rowH();
    fillR(dc, { 0, 0, cw, chh }, theme::BG);

    int count = (int)g.pl.size();
    int vis = listH / rowH();
    if (vis < 1) vis = 1;
    int maxTop = count > vis ? count - vis : 0;
    if (g.listTop > maxTop) g.listTop = maxTop;
    if (g.listTop < 0) g.listTop = 0;

    // title / drag header strip
    {
        RECT hdr = { 0, 0, cw, hdrH() };
        fillGrad(dc, hdr, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.06), theme::PANEL);
        RECT hline = { 0, hdrH() - 1, cw, hdrH() };
        fillR(dc, hline, theme::RED_DIM);
        SelectObject(dc, g.fSmall);
        SetTextColor(dc, theme::RED_HI);
        RECT ht = { S(6), 0, cw - S(78), hdrH() };
        DrawTextW(dc, L"MEQUAVAMP PLAYLIST", -1, &ht,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        SetTextColor(dc, theme::TEXT_DIM);
        RECT hcnt = { cw - S(82), 0, cw - S(6), hdrH() };
        std::wstring cnt = std::to_wstring(count) + (count == 1 ? L" track" : L" tracks");
        DrawTextW(dc, cnt.c_str(), -1, &hcnt,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    }

    SelectObject(dc, g.fUi);
    if (count == 0) {
        SetTextColor(dc, theme::TEXT_DIM);
        RECT hint = { S(10), hdrH() + listH / 2 - S(8), cw - S(10), hdrH() + listH / 2 + S(8) };
        DrawTextW(dc, L"Playlist is empty — ADD files or drop them here",
                  -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    for (int r = 0; r < vis; r++) {
        int idx = g.listTop + r;
        if (idx >= count) break;
        ensureDur(idx);
        RECT rr = { 0, hdrH() + r * rowH(), cw, hdrH() + r * rowH() + rowH() };
        bool selRow = idx == g.sel, curRow = idx == g.cur;
        bool hoverRow = (idx == g_hoverListRow) && !selRow && !curRow;
        COLORREF bg = selRow ? theme::SEL_BG
                    : curRow ? theme::mix(theme::SEL_BG, theme::BG, 0.45)
                    : hoverRow ? theme::mix(theme::PANEL, theme::BG, 0.35)
                    : ((idx & 1) ? theme::PANEL : theme::BG);
        fillR(dc, rr, bg);
        if (selRow) {
            RECT top1 = { 0, rr.top, cw, rr.top + 1 };
            fillR(dc, top1, theme::mix(theme::SEL_BG, RGB(255, 255, 255), 0.10));
        }
        SetTextColor(dc, curRow ? theme::RED_HI : (selRow ? theme::TEXT : theme::TEXT_DIM));

        // index number (dim, right-aligned in a 26px column)
        SelectObject(dc, g.fSmall);
        SetTextColor(dc, curRow ? theme::mix(theme::RED, theme::TEXT_DIM, 0.5) : theme::mix(theme::TEXT_DIM, theme::BG, 0.35));
        RECT ir = { S(4), rr.top, S(30), rr.bottom };
        std::wstring num = std::to_wstring(idx + 1);
        DrawTextW(dc, num.c_str(), -1, &ir, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        // title
        SelectObject(dc, g.fUi);
        SetTextColor(dc, curRow ? theme::RED_HI : (selRow ? theme::TEXT : theme::TEXT));
        RECT tr = rr;
        tr.left += curRow ? S(40) : S(36);
        tr.right -= S(46);
        if (curRow) {
            POINT pm[3] = { { tr.left - S(12), rr.top + S(4) }, { tr.left - S(12), rr.top + S(12) }, { tr.left - S(5), rr.top + S(8) } };
            polyFill(dc, pm, 3, theme::RED_HI);
        } else if (hoverRow) {
            // dim play cue: hovering a row shows it is double-clickable
            POINT pm[3] = { { rr.left + S(26), rr.top + S(4) }, { rr.left + S(26), rr.top + S(12) }, { rr.left + S(33), rr.top + S(8) } };
            polyFill(dc, pm, 3, theme::mix(theme::RED, theme::TEXT_DIM, 0.35));
        }
        DrawTextW(dc, g.pl[idx].display.c_str(), -1, &tr,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        // duration (right, dim LED-ish)
        SelectObject(dc, g.fSmall);
        SetTextColor(dc, curRow ? theme::LED_TXT : theme::mix(theme::TEXT_DIM, theme::BG, 0.25));
        RECT dr = { cw - S(44), rr.top, cw - S(6), rr.bottom };
        std::wstring dtxt = (g.pl[idx].dur > 0) ? fmtTime(g.pl[idx].dur) : L"--:--";
        DrawTextW(dc, dtxt.c_str(), -1, &dr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // drag-reorder insertion line
    if (g_dragging && g_dragInsert >= 0) {
        int r = g_dragInsert - g.listTop;
        if (r >= 0 && r < vis) {
            int y = hdrH() + r * rowH();
            RECT line = { S(30), y, cw - S(44), y + S(2) };
            fillR(dc, line, theme::RED_HI);
        }
    }

    // button bar
    RECT bar = { 0, listH + hdrH(), cw, chh };
    fillGrad(dc, bar, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.05), theme::PANEL2);
    RECT sep = { 0, listH + hdrH(), cw, listH + hdrH() + 1 };
    fillR(dc, sep, theme::RED_DIM);
    RECT btns[6];
    listButtonRects(btns, cw, listH + hdrH());
    const wchar_t* labels[6] = { L"ADD", L"DIR", L"DEL", L"CLR", L"SAVE", L"LOAD" };
    SelectObject(dc, g.fSmall);
    for (int i = 0; i < 6; i++) {
        fillR(dc, btns[i], theme::PANEL);
        bevel(dc, btns[i], theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.10), theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
        SetTextColor(dc, theme::TEXT_DIM);
        DrawTextW(dc, labels[i], -1, &btns[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // scrollbar sync
    SCROLLINFO si = {};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    si.nMin = 0;
    si.nMax = maxTop;
    si.nPage = vis;
    si.nPos = g.listTop;
    si.nTrackPos = g.listTop;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);

    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK ListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        RECT cr;
        GetClientRect(hwnd, &cr);
        // button-bar buttons win over the resize edges
        int listH0 = cr.bottom - btnBarH() - hdrH();
        if (pt.y >= listH0 + hdrH()) {
            RECT btns[6];
            listButtonRects(btns, cr.right, listH0 + hdrH());
            for (int i = 0; i < 6; i++)
                if (PtInRect(&btns[i], pt)) return HTCLIENT;
        }
        const int EDGE = 5;
        bool lE = pt.x < EDGE, rE = pt.x >= cr.right - EDGE;
        bool tE = pt.y < EDGE, bE = pt.y >= cr.bottom - EDGE;
        if (tE && lE) return HTTOPLEFT;
        if (tE && rE) return HTTOPRIGHT;
        if (bE && lE) return HTBOTTOMLEFT;
        if (bE && rE) return HTBOTTOMRIGHT;
        if (lE) return HTLEFT;
        if (rE) return HTRIGHT;
        if (tE) return HTTOP;
        if (bE) return HTBOTTOM;
        if (pt.y < hdrH()) return HTCAPTION;  // drag by the header strip
        return HTCLIENT;
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_CREATE:
        DragAcceptFiles(hwnd, TRUE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = S(240);
        mmi->ptMinTrackSize.y = S(140);
        return 0;
    }

    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paintList(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_VSCROLL: {
        int code = LOWORD(wp);
        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &si);
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        int vis = listH / rowH();
        if (vis < 1) vis = 1;
        int count = (int)g.pl.size();
        int maxTop = count > vis ? count - vis : 0;
        int top = si.nPos;
        switch (code) {
        case SB_LINEUP: top -= 1; break;
        case SB_LINEDOWN: top += 1; break;
        case SB_PAGEUP: top -= vis; break;
        case SB_PAGEDOWN: top += vis; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: top = si.nTrackPos; break;
        case SB_TOP: top = 0; break;
        case SB_BOTTOM: top = maxTop; break;
        }
        if (top < 0) top = 0;
        if (top > maxTop) top = maxTop;
        g.listTop = top;
        si.nPos = top;
        si.fMask = SIF_POS;
        SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        int vis = listH / rowH();
        if (vis < 1) vis = 1;
        int count = (int)g.pl.size();
        int maxTop = count > vis ? count - vis : 0;
        g.listTop -= (delta / 120) * 3;
        if (g.listTop < 0) g.listTop = 0;
        if (g.listTop > maxTop) g.listTop = maxTop;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        // drag-reorder tracking
        if (g_dragRow >= 0) {
            if (!g_dragging && abs(pt.y - g_dragStartY) > 4) {
                g_dragging = true;
                SetCapture(hwnd);
            }
            if (g_dragging) {
                int listH2 = cr.bottom - btnBarH() - hdrH();
                int vis = listH2 / rowH();
                if (vis < 1) vis = 1;
                int count = (int)g.pl.size();
                int ry = pt.y - hdrH();
                if (ry < 0) ry = 0;
                int rel = ry / rowH();
                int ins = g.listTop + rel;
                if (ry * 2 >= (rel * 2 + 1) * rowH()) ins++; // lower half of row
                if (ins < 0) ins = 0;
                if (ins > count) ins = count;
                if (ins != g_dragInsert) { g_dragInsert = ins; InvalidateRect(hwnd, nullptr, FALSE); }
                return 0;
            }
        }
        // hover highlight
        int hover = -1;
        if (pt.y >= hdrH() && pt.y < hdrH() + listH) {
            int idx = g.listTop + (pt.y - hdrH()) / rowH();
            if (idx >= 0 && idx < (int)g.pl.size()) hover = idx;
        }
        if (hover != g_hoverListRow) {
            g_hoverListRow = hover;
            SetCursor(LoadCursorW(nullptr, hover >= 0 ? IDC_HAND : IDC_ARROW));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        if (pt.y >= listH + hdrH()) {
            RECT btns[6];
            listButtonRects(btns, cr.right, listH + hdrH());
            for (int i = 0; i < 6; i++)
                if (PtInRect(&btns[i], pt)) { listButtonAction(i); return 0; }
            return 0;
        }
        if (pt.y < hdrH()) return 0;
        int idx = g.listTop + (pt.y - hdrH()) / rowH();
        if (idx >= 0 && idx < (int)g.pl.size()) {
            POINT spt = pt;
            ClientToScreen(hwnd, &spt);
            DWORD now = GetTickCount();
            bool dbl = (g_lastClickIdx == idx &&
                        now - g_lastClickT <= GetDoubleClickTime() &&
                        abs(spt.x - g_lastClickPt.x) <= 6 &&
                        abs(spt.y - g_lastClickPt.y) <= 6);
            g_lastClickT = now;
            g_lastClickPt = spt;
            g_lastClickIdx = idx;
            if (dbl) {
                // play on double-click; cancel any armed reorder drag so the
                // row never jumps instead of playing
                g.sel = idx;
                g_dragRow = -1;
                g_dragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                playIndex(idx);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            g.sel = idx;
            g_dragRow = idx;
            g_dragStartY = pt.y;
            g_dragging = false;
            g_dragInsert = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (g_dragging) {
            g_dragging = false;
            ReleaseCapture();
            int from = g_dragRow, to = g_dragInsert;
            g_dragRow = -1;
            g_dragInsert = -1;
            if (from >= 0 && to >= 0 && from < (int)g.pl.size()) {
                PlEntry en = g.pl[from];
                g.pl.erase(g.pl.begin() + from);
                int insertAt = to;
                if (from < to) insertAt--;
                if (insertAt < 0) insertAt = 0;
                if (insertAt > (int)g.pl.size()) insertAt = (int)g.pl.size();
                g.pl.insert(g.pl.begin() + insertAt, en);
                // fix selection / current indices
                if (g.cur == from) g.cur = insertAt;
                else {
                    if (g.cur > from && g.cur <= insertAt) g.cur--;
                    else if (g.cur >= insertAt && g.cur < from) g.cur++;
                }
                if (g.sel == from) g.sel = insertAt;
                else {
                    if (g.sel > from && g.sel <= insertAt) g.sel--;
                    else if (g.sel >= insertAt && g.sel < from) g.sel++;
                }
                rebuildOrder();
                plSave();
            }
            g_dragRow = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
            return 0;
        }
        g_dragRow = -1;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        if (pt.y >= hdrH() && pt.y < hdrH() + listH) {
            int idx = g.listTop + (pt.y - hdrH()) / rowH();
            if (idx >= 0 && idx < (int)g.pl.size()) {
                g_dragRow = -1;
                g_dragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                playIndex(idx);
            }
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        // select the right-clicked row so the menu actions target it
        {
            RECT cr; GetClientRect(hwnd, &cr);
            int listH = cr.bottom - btnBarH() - hdrH();
            if (pt.y >= hdrH() && pt.y < hdrH() + listH) {
                int idx = g.listTop + (pt.y - hdrH()) / rowH();
                if (idx >= 0 && idx < (int)g.pl.size() && idx != g.sel) {
                    g.sel = idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
        }
        ClientToScreen(hwnd, &pt);
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, ID_LADD, L"Add &File...");
        AppendMenuW(m, MF_STRING, ID_LDIR, L"Add &Folder...");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_LDEL, L"&Remove Selected");
        AppendMenuW(m, MF_STRING, ID_LCLR, L"Clear Playlist");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_LSAVE, L"&Save Playlist");
        AppendMenuW(m, MF_STRING, ID_LLOAD, L"&Load Playlist...");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_LLATENT, L"Use as &latent base (remix)");
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(m);
        switch (cmd) {
        case ID_LADD: addFilesDialog(); break;
        case ID_LDIR: addFolderDialog(); break;
        case ID_LDEL: removeSelected(); break;
        case ID_LCLR: clearPlaylist(); break;
        case ID_LSAVE: plSave(); setErrMsg(L"playlist saved"); break;
        case ID_LLOAD: loadPlaylistDialog(); break;
        case ID_LLATENT: aceUseAsLatentBase(); break;
        }
        return 0;
    }

    case WM_KEYDOWN: {
        int count = (int)g.pl.size();
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - btnBarH() - hdrH();
        int vis = listH / rowH();
        if (vis < 1) vis = 1;
        switch (wp) {
        case VK_DELETE: removeSelected(); return 0;
        case VK_RETURN:
            if (g.sel >= 0 && g.sel < count) playIndex(g.sel);
            return 0;
        case VK_UP:
            if (g.sel > 0) { g.sel--; ensureListVisible(); InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case VK_DOWN:
            if (g.sel < count - 1) { g.sel++; ensureListVisible(); InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case VK_HOME:
            if (count) { g.sel = 0; g.listTop = 0; InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case VK_END:
            if (count) {
                g.sel = count - 1;
                int maxTop = count > vis ? count - vis : 0;
                g.listTop = maxTop;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case VK_PRIOR: {
            int maxTop = count > vis ? count - vis : 0;
            g.listTop -= vis;
            if (g.listTop < 0) g.listTop = 0;
            if (g.listTop > maxTop) g.listTop = maxTop;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case VK_NEXT: {
            int maxTop = count > vis ? count - vis : 0;
            g.listTop += vis;
            if (g.listTop > maxTop) g.listTop = maxTop;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_DROPFILES: {
        HDROP hDrop = (HDROP)wp;
        std::vector<std::wstring> files;
        UINT n = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; i++) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0 || len > MAX_PATH * 8) continue;
            std::vector<wchar_t> buf(len + 1);
            DragQueryFileW(hDrop, i, buf.data(), len + 1);
            files.push_back(buf.data());
        }
        DragFinish(hDrop);
        expandDroppedPaths(files);
        int skipped = 0;
        for (const auto& f : files)
            if (!isAudioExt(extOf(f))) skipped++;
        plAddFiles(files);
        if (skipped > 0)
            setErrMsg(std::to_wstring(skipped) + L" file(s) skipped (MP3/WAV only)");
        return 0;
    }

    case WM_EXITSIZEMOVE: {
        // keep the 1x base size in sync so the SIZE cycle / dock reposition
        // don't snap the window back to a stale size after a manual resize
        RECT r;
        GetWindowRect(hwnd, &r);
        g.listW = (r.right - r.left) / g_uiScale;
        g.listH = (r.bottom - r.top) / g_uiScale;
        if (g.listW < 100) g.listW = 100;
        if (g.listH < 100) g.listH = 100;
        onSatelliteMoved(hwnd);
        return 0;
    }

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.listVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------
// visualizer window
// ---------------------------------------------------------------------
static float g_disp[64], g_peak[64];
static double g_vizPhase = 0;

static void paintViz(HDC target) {
    RECT cr;
    GetClientRect(g.hViz, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);

    fillGrad(mem, cr, RGB(8, 3, 4), RGB(4, 1, 2));

    bool live = g.engine.hasTrack() && !g.engine.isPaused();
    if (!live) {
        // standby: slow dim wave so the window never looks dead
        g_vizPhase += 0.045;
        int mid = (chh - 3) / 2;
        HPEN pen = CreatePen(PS_SOLID, 1, theme::mix(theme::RED, theme::BG, 0.55));
        HPEN old = (HPEN)SelectObject(mem, pen);
        int prevX = 0;
        int prevY = mid + (int)(sin(prevX * 0.045 + g_vizPhase) * 7.0
                               + sin(prevX * 0.013 - g_vizPhase * 0.7) * 4.0);
        for (int x = 2; x < cw; x += 2) {
            double env = sin(3.14159265 * x / (double)cw);
            int y = mid + (int)(sin(x * 0.045 + g_vizPhase) * 7.0 * env
                               + sin(x * 0.013 - g_vizPhase * 0.7) * 4.0 * env);
            MoveToEx(mem, prevX, prevY, nullptr);
            LineTo(mem, x, y);
            prevX = x;
            prevY = y;
        }
        SelectObject(mem, old);
        DeleteObject(pen);
        RECT bl = { 0, chh - 2, cw, chh };
        fillR(mem, bl, theme::RED_DIM);
        BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        return;
    }

    // samples -> FFT magnitudes
    static std::vector<float> samples;
    g.engine.grabSamples(samples);
    const int N = 1024;
    static FFT1 fft;
    static bool fftReady = false;
    if (!fftReady) { fft.init(N); fftReady = true; }
    static std::vector<double> re(N), im(N);
    static std::vector<double> hann(N);
    static bool hannReady = false;
    if (!hannReady) {
        const double PI2 = 6.283185307179586;
        for (int i = 0; i < N; i++) hann[i] = 0.5 - 0.5 * std::cos(PI2 * (double)i / (double)N);
        hannReady = true;
    }
    size_t n = samples.size();
    size_t off = n > (size_t)N ? n - (size_t)N : 0;
    for (int i = 0; i < N; i++) {
        re[i] = (off + (size_t)i < n) ? (double)samples[off + (size_t)i] * hann[i] : 0.0;
        im[i] = 0.0;
    }
    fft.forward(re, im);
    int half = N / 2;
    static std::vector<double> mag(half);
    for (int k = 0; k < half; k++)
        mag[k] = std::sqrt(re[k] * re[k] + im[k] * im[k]) / (double)N;

    // log-spaced bars
    const int NB = 52;
    static double barVal[NB];
    int bw = (cw - 8) / NB;
    if (bw < 2) bw = 2;
    double rate = g.engine.rate() > 0 ? g.engine.rate() : 44100;
    double binHz = rate / (double)N;
    double fLo = 40.0, fHi = std::min(16000.0, binHz * (half - 1) * 0.95);
    double maxAll = 0;
    for (int b = 0; b < NB; b++) {
        double f0 = fLo * std::pow(fHi / fLo, (double)b / (double)NB);
        double f1 = fLo * std::pow(fHi / fLo, (double)(b + 1) / (double)NB);
        int k0 = (int)(f0 / binHz);
        int k1 = (int)(f1 / binHz);
        if (k1 <= k0) k1 = k0 + 1;
        if (k0 < 0) k0 = 0;
        if (k1 >= half) k1 = half - 1;
        double m = 0;
        for (int k = k0; k <= k1; k++)
            if (mag[k] > m) m = mag[k];
        barVal[b] = m;
        if (m > maxAll) maxAll = m;
    }
    static double peakSeen = 0;
    peakSeen = std::max(std::max(peakSeen * 0.985, maxAll), 0.03);

    int baseY = chh - 3;
    for (int b = 0; b < NB; b++) {
        double v = barVal[b] / peakSeen;
        if (v > 1) v = 1;
        v = std::pow(v, 0.7);
        float tgt = (float)(v * (double)(baseY - 4));
        g_disp[b] = std::max(tgt, g_disp[b] * 0.78f);
        g_peak[b] = std::max(g_peak[b] - 0.5f, g_disp[b]);
        int h = (int)g_disp[b];
        if (h < 1) continue;
        int x = 4 + b * bw;
        COLORREF c = theme::mix(theme::RED_DIM, theme::RED_HI, (double)h / (double)(baseY - 4));
        // glow halo behind the bar
        RECT halo = { x - 1, baseY - h - 1, x + bw, baseY };
        fillR(mem, halo, theme::mix(c, RGB(6, 2, 3), 0.55));
        // main bar
        RECT bar = { x, baseY - h, x + bw - 1, baseY };
        fillR(mem, bar, c);
        if (h > 2) {
            RECT cap = { x, baseY - h, x + bw - 1, baseY - h + 2 };
            fillR(mem, cap, theme::EMBER);
        }
        int ph = (int)g_peak[b];
        if (ph > h + 1 && ph < baseY) {
            RECT pk = { x, baseY - ph, x + bw - 1, baseY - ph + 1 };
            fillR(mem, pk, RGB(255, 240, 235));
        }
    }
    // baseline with glow
    RECT blGlow = { 0, chh - 4, cw, chh - 2 };
    fillR(mem, blGlow, theme::mix(theme::RED_DIM, RGB(6, 2, 3), 0.4));
    RECT bl = { 0, chh - 2, cw, chh };
    fillR(mem, bl, theme::RED_DIM);

    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK VizProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 33, nullptr);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTCAPTION;  // the whole window drags (nothing interactive in it)
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;
    case WM_TIMER:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paintViz(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.vizVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------
// EQ window
// ---------------------------------------------------------------------
static int g_eqDragBand = -1;
static int g_eqHoverBand = -1;

static RECT eqSliderRect(int i) {
    int x = S(EQ_X0) + i * S(EQ_PITCH);
    return { x, S(EQ_SY0), x + S(EQ_SW), S(EQ_SY0) + S(EQ_SH) };
}

static RECT eqOnRect() { return { S(8), S(18), S(44), S(34) }; }
static RECT eqResetRect() { return { S(EQW) - S(44), S(18), S(EQW) - S(8), S(34) }; }

static int eqBandAt(POINT pt) {
    for (int i = 0; i < EQ_SLIDERS; i++) {
        RECT r = eqSliderRect(i);
        r.left -= S(3); r.right += S(3); // forgiving grab area
        if (PtInRect(&r, pt)) return i;
    }
    return -1;
}

static void eqSetBandFromY(int band, int y) {
    RECT r = eqSliderRect(band);
    double frac = (double)(r.bottom - y) / (double)(r.bottom - r.top); // 0 bottom, 1 top
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    float db = (float)(frac * 2.0 * EqBank::MAX_GAIN_DB - EqBank::MAX_GAIN_DB);
    // snap to 0 near center
    if (fabs(db) < 0.4f) db = 0;
    g.engine.eq().setGain(band, db);
    saveSettings();
    InvalidateRect(g.hEq, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void paintEq(HDC target) {
    RECT cr;
    GetClientRect(g.hEq, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    HDC dc = mem;
    SetBkMode(dc, TRANSPARENT);

    fillGrad(dc, cr, theme::mix(theme::BG, RGB(30, 8, 10), 0.35), theme::BG);

    // title strip
    RECT title = { 0, 0, cw, S(14) };
    fillGrad(dc, title, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.06), theme::PANEL);
    RECT thi = { 0, 0, cw, 1 };
    fillR(dc, thi, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.14));
    RECT tline = { 0, S(14), cw, S(14) + 1 };
    fillR(dc, tline, theme::RED_DIM);
    SelectObject(dc, g.fSmall);
    SetTextColor(dc, theme::RED_HI);
    RECT tt = title;
    tt.left = S(4);
    DrawTextW(dc, L"MEQUAVAMP EQUALIZER", -1, &tt, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    // ON/OFF LED button
    bool on = g.engine.eq().enabled();
    RECT onR = eqOnRect();
    fillR(dc, onR, on ? theme::mix(theme::SEL_BG, theme::BG, 0.25) : theme::PANEL);
    bevel(dc, onR, theme::mix(theme::PANEL2, RGB(255, 255, 255), on ? 0.10 : 0.06), theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
    FrameRect(dc, &onR, brushFor(on ? theme::RED : theme::PANEL2));
    SetTextColor(dc, on ? theme::RED_HI : theme::TEXT_DIM);
    DrawTextW(dc, on ? L"ON" : L"OFF", -1, &onR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // RESET button
    RECT rr = eqResetRect();
    fillR(dc, rr, theme::PANEL);
    bevel(dc, rr, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.08), theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
    FrameRect(dc, &rr, brushFor(theme::RED_DIM));
    SetTextColor(dc, theme::TEXT_DIM);
    DrawTextW(dc, L"RESET", -1, &rr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // 0 dB reference line across the slider area
    int zeroY = S(EQ_SY0) + S(EQ_SH) / 2;
    RECT zl = { S(EQ_X0) - S(2), zeroY, S(EQ_X0) + EQ_SLIDERS * S(EQ_PITCH) - (S(EQ_PITCH) - S(EQ_SW)) + S(2), zeroY + 1 };
    fillR(dc, zl, theme::mix(theme::TEXT_DIM, theme::BG, 0.55));

    // sliders
    static const wchar_t* flabels[EQ_SLIDERS] = {
        L"60", L"170", L"310", L"600", L"1k", L"3k", L"6k", L"12k", L"14k", L"16k"
    };
    for (int i = 0; i < EQ_SLIDERS; i++) {
        RECT r = eqSliderRect(i);
        // groove
        int gcx = (r.left + r.right) / 2;
        RECT groove = { gcx - S(2), r.top, gcx + S(2), r.bottom };
        fillR(dc, groove, theme::LED_BG);
        bevel(dc, groove, theme::mix(theme::LED_BG, RGB(0, 0, 0), 0.5), theme::mix(theme::LED_BG, RGB(255, 255, 255), 0.06));
        // gain fill from center to thumb
        float db = g.engine.eq().gain(i);
        double frac = (double)(db + EqBank::MAX_GAIN_DB) / (2.0 * EqBank::MAX_GAIN_DB);
        int thumbY = r.bottom - (int)(frac * (r.bottom - r.top)) - S(3);
        COLORREF fillC = on ? theme::mix(theme::RED_DIM, theme::RED, 0.6 + 0.4 * (db > 0 ? 1 : 0))
                            : theme::mix(theme::RED_DIM, theme::BG, 0.4);
        if (db > 0) {
            RECT f1 = { gcx - S(2), thumbY + S(3), gcx + S(2), zeroY };
            fillR(dc, f1, fillC);
        } else if (db < 0) {
            RECT f2 = { gcx - S(2), zeroY, gcx + S(2), thumbY + S(3) };
            fillR(dc, f2, fillC);
        }
        // thumb
        bool hov = (i == g_eqHoverBand) || (i == g_eqDragBand);
        RECT thumb = { r.left, thumbY, r.right, thumbY + S(6) };
        fillR(dc, thumb, hov ? theme::RED_HI : theme::RED);
        bevel(dc, thumb, theme::mix(theme::RED_HI, RGB(255, 255, 255), 0.25), theme::mix(theme::RED, RGB(0, 0, 0), 0.45));
        // frequency label
        SelectObject(dc, g.fTiny);
        SetTextColor(dc, hov ? theme::RED_HI : theme::TEXT_DIM);
        RECT lr = { r.left - S(4), S(EQ_SY0) + S(EQ_SH) + S(3), r.right + S(4), S(EQ_SY0) + S(EQ_SH) + S(13) };
        DrawTextW(dc, flabels[i], -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    FrameRect(dc, &cr, brushFor(theme::RED_DIM));
    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ---------------------------------------------------------------------
// waveform visualizer window: time-domain scope. Runs alongside the
// spectrum bars (both tap engine.grabSamples) — second viz, own window.
// ---------------------------------------------------------------------
static double g_wavePhase = 0;

static void paintWave(HDC target) {
    RECT cr;
    GetClientRect(g.hVizWave, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    fillGrad(mem, cr, RGB(8, 3, 4), RGB(4, 1, 2));
    int mid = chh / 2;
    bool live = g.engine.hasTrack() && !g.engine.isPaused();

    if (!live) {
        // standby: dim mirrored sine, same spirit as the spectrum window
        g_wavePhase += 0.045;
        HPEN pen = CreatePen(PS_SOLID, 1, theme::mix(theme::RED, theme::BG, 0.55));
        HPEN old = (HPEN)SelectObject(mem, pen);
        int prevX = 0;
        int prevY = mid + (int)(sin(prevX * 0.03 + g_wavePhase) * 6.0);
        for (int x = 2; x < cw; x += 2) {
            double env = sin(3.14159265 * x / (double)cw);
            int y = mid + (int)((sin(x * 0.03 + g_wavePhase) * 6.0
                               + sin(x * 0.011 - g_wavePhase * 0.7) * 3.0) * env);
            MoveToEx(mem, prevX, prevY, nullptr);
            LineTo(mem, x, y);
            prevX = x; prevY = y;
        }
        SelectObject(mem, old);
        DeleteObject(pen);
    } else {
        static std::vector<float> samples;
        g.engine.grabSamples(samples);
        size_t n = samples.size();
        if (n >= 2) {
            size_t Ws = n < 1024 ? n : 1024;
            size_t off = n - Ws;
            // normalize with a floor so quiet passages don't explode
            float amp = 0.05f;
            for (size_t i = off; i < n; i++) {
                float a = std::fabs(samples[i]);
                if (a > amp) amp = a;
            }
            int hMax = mid - S(4);
            if (hMax < 4) hMax = 4;
            float scale = (float)hMax / amp;
            // mirrored envelope fill (per pixel column, max-abs sample)
            for (int x = 0; x < cw; x++) {
                size_t i = off + (size_t)((long long)x * (long long)Ws / (long long)cw);
                if (i >= n) i = n - 1;
                float v = samples[i];
                int h = (int)(std::fabs(v) * scale);
                if (h < 1) continue;
                if (h > hMax) h = hMax;
                COLORREF c = theme::mix(theme::RED_DIM, theme::RED, (double)h / (double)hMax);
                RECT col = { x, mid - h, x + 1, mid + h };
                fillR(mem, col, c);
            }
            // center line
            RECT cl = { 0, mid, cw, mid + 1 };
            fillR(mem, cl, theme::mix(theme::RED_DIM, theme::BG, 0.35));
            // bright signed scope trace over the fill
            HPEN pen = CreatePen(PS_SOLID, 1, theme::RED_HI);
            HPEN old = (HPEN)SelectObject(mem, pen);
            int prevX = 0;
            size_t i0 = off;
            int prevY = mid - (int)(samples[i0] * scale);
            if (prevY < S(2)) prevY = S(2);
            if (prevY > chh - S(2)) prevY = chh - S(2);
            for (int x = 1; x < cw; x++) {
                size_t i = off + (size_t)((long long)x * (long long)Ws / (long long)cw);
                if (i >= n) i = n - 1;
                int y = mid - (int)(samples[i] * scale);
                if (y < S(2)) y = S(2);
                if (y > chh - S(2)) y = chh - S(2);
                MoveToEx(mem, prevX, prevY, nullptr);
                LineTo(mem, x, y);
                prevX = x; prevY = y;
            }
            SelectObject(mem, old);
            DeleteObject(pen);
            // RMS glow strip along the bottom
            double rms = 0;
            for (size_t i = off; i < n; i++) rms += (double)samples[i] * samples[i];
            rms = std::sqrt(rms / (double)Ws);
            int gw = (int)(rms * 6.0 * cw);
            if (gw > cw) gw = cw;
            if (gw > 0) {
                RECT gl = { 0, chh - S(3), gw, chh - S(1) };
                fillR(mem, gl, theme::EMBER);
            }
        }
    }
    RECT bl = { 0, chh - 2, cw, chh };
    fillR(mem, bl, theme::RED_DIM);
    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK WaveProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 33, nullptr);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTCAPTION;  // the whole window drags (nothing interactive)
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;
    case WM_TIMER:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PRINTCLIENT:
        paintWave((HDC)wp);  // offscreen capture (PrintWindow) — z-order independent
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paintWave(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.waveVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------
// MEGADROP: shader visualizer window (dropviz engine — D3D11 + runtime
// HLSL, feedback trails, audio-reactive, 8 presets, borderless fullscreen)
// ---------------------------------------------------------------------
static bool g_dropInited = false;
static std::wstring g_dropErr;

static LRESULT CALLBACK DropProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 16, nullptr);  // ~60 fps render tick
        return 0;
    case WM_TIMER: {
        if (wp != 1) break;
        // lazy init: the D3D device is only touched once the window is shown
        static bool tried = false;
        if (!g_dropInited && !tried && IsWindowVisible(hwnd)) {
            tried = true;
            std::string derr;
            g_dropInited = dropviz::init(hwnd, &derr);
            if (!g_dropInited) g_dropErr = u8tow(derr.c_str());
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (!g_dropInited) {
            InvalidateRect(hwnd, nullptr, FALSE);  // GDI fallback repaint
            break;
        }
        static std::vector<float> smp;
        smp.clear();
        if (g.engine.hasTrack() && !g.engine.isPaused()) g.engine.grabSamples(smp);
        int rate = g.engine.rate() > 0 ? g.engine.rate() : 48000;
        COLORREF cA = theme::RED, cB = theme::RED_HI, cC = theme::EMBER;
        dropviz::renderFrame(hwnd, smp.data(), smp.size(), rate,
                             0xFF000000u | (DWORD)cA, 0xFF000000u | (DWORD)cB,
                             0xFF000000u | (DWORD)cC);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (g_dropInited) {
            RECT cr;
            GetClientRect(hwnd, &cr);
            dropviz::resizeBuffers((UINT)cr.right, (UINT)cr.bottom);
            if (!dropviz::isFullscreen()) {
                g.dropW = cr.right / g_uiScale;
                g.dropH = cr.bottom / g_uiScale;
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = S(320);
        mmi->ptMinTrackSize.y = S(180);
        return 0;
    }
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        RECT cr;
        GetClientRect(hwnd, &cr);
        const int EDGE = 5;
        bool lE = pt.x < EDGE, rE = pt.x >= cr.right - EDGE;
        bool tE = pt.y < EDGE, bE = pt.y >= cr.bottom - EDGE;
        if (tE && lE) return HTTOPLEFT;
        if (tE && rE) return HTTOPRIGHT;
        if (bE && lE) return HTBOTTOMLEFT;
        if (bE && rE) return HTBOTTOMRIGHT;
        if (lE) return HTLEFT;
        if (rE) return HTRIGHT;
        if (tE) return HTTOP;
        if (bE) return HTBOTTOM;
        if (pt.y < S(16)) return HTCAPTION;  // top strip drags (the shader OSD lives here)
        return HTCLIENT;
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (pt.y >= S(16)) {
            dropviz::nextPreset();  // click the canvas to cycle presets
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_RBUTTONUP:
        dropviz::toggleFullscreen();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        if (GET_WHEEL_DELTA_WPARAM(wp) > 0) dropviz::nextPreset();
        else dropviz::prevPreset();
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case 'F': case VK_F11:
            dropviz::toggleFullscreen();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case 'N': case VK_RIGHT: case VK_OEM_PERIOD:
            dropviz::nextPreset();
            return 0;
        case 'P': case VK_LEFT: case VK_OEM_COMMA:
            dropviz::prevPreset();
            return 0;
        case 'X':
            ShowWindow(hwnd, SW_HIDE);
            g.dropVisible = false;
            saveSettings();
            if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
            return 0;
        case VK_ESCAPE:
            if (dropviz::isFullscreen()) {
                dropviz::toggleFullscreen();
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                ShowWindow(hwnd, SW_HIDE);
                g.dropVisible = false;
                saveSettings();
                if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (!g_dropInited) {
            // GDI fallback when no shader backend at all
            RECT cr;
            GetClientRect(hwnd, &cr);
            fillGrad(dc, cr, RGB(8, 3, 4), RGB(4, 1, 2));
            SetBkMode(dc, TRANSPARENT);
            HFONT fo = (HFONT)SelectObject(dc, g.fUi);
            SetTextColor(dc, theme::RED_HI);
            RECT t1 = { 0, cr.bottom / 2 - S(20), cr.right, cr.bottom / 2 - S(4) };
            DrawTextW(dc, L"MEGADROP: shader backend unavailable", -1, &t1,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SetTextColor(dc, theme::TEXT_DIM);
            SelectObject(dc, g.fSmall);
            RECT t2 = { S(10), cr.bottom / 2 + S(2), cr.right - S(10), cr.bottom / 2 + S(20) };
            DrawTextW(dc, g_dropErr.c_str(), -1, &t2,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(dc, fo);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;
    case WM_DESTROY:
        dropviz::shutdown();
        g_dropInited = false;
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.dropVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK EqProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        DragAcceptFiles(hwnd, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        RECT onR = eqOnRect(), rstR = eqResetRect();
        if (PtInRect(&onR, pt) || PtInRect(&rstR, pt)) return HTCLIENT;
        if (pt.y < S(14)) return HTCAPTION;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (g_eqDragBand >= 0) {
            eqSetBandFromY(g_eqDragBand, pt.y);
            return 0;
        }
        int b = eqBandAt(pt);
        if (b != g_eqHoverBand) {
            g_eqHoverBand = b;
            SetCursor(LoadCursorW(nullptr, b >= 0 ? IDC_HAND : IDC_ARROW));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT onR = eqOnRect(), rstR = eqResetRect();
        if (PtInRect(&onR, pt)) {
            g.engine.eq().setEnabled(!g.engine.eq().enabled());
            saveSettings();
            InvalidateRect(hwnd, nullptr, FALSE);
            if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
            return 0;
        }
        if (PtInRect(&rstR, pt)) {
            g.engine.eq().setFlat();
            saveSettings();
            InvalidateRect(hwnd, nullptr, FALSE);
            if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
            return 0;
        }
        int b = eqBandAt(pt);
        if (b >= 0) {
            g_eqDragBand = b;
            SetCapture(hwnd);
            eqSetBandFromY(b, pt.y);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_LBUTTONUP:
        if (g_eqDragBand >= 0) {
            g_eqDragBand = -1;
            ReleaseCapture();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int b = eqBandAt(pt);
        if (b >= 0) {
            g.engine.eq().setGain(b, 0.0f);
            saveSettings();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_CAPTURECHANGED:
        g_eqDragBand = -1;
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paintEq(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.eqVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------
// album art window
// ---------------------------------------------------------------------
static void drawArt(HDC target) {
    RECT cr;
    GetClientRect(g.hArt, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    HDC dc = mem;
    SetBkMode(dc, TRANSPARENT);

    fillGrad(dc, cr, theme::mix(theme::BG, RGB(30, 8, 10), 0.35), theme::BG);

    // title strip (drag handle)
    RECT title = { 0, 0, cw, S(14) };
    fillGrad(dc, title, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.06), theme::PANEL);
    RECT thi = { 0, 0, cw, 1 };
    fillR(dc, thi, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.14));
    RECT tline = { 0, S(14), cw, S(14) + 1 };
    fillR(dc, tline, theme::RED_DIM);
    SelectObject(dc, g.fSmall);
    SetTextColor(dc, theme::RED_HI);
    RECT tt = title;
    tt.left = S(4);
    DrawTextW(dc, L"ALBUM ART", -1, &tt, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    // art well
    RECT artArea = { S(4), S(18), cw - S(4), chh - S(4) };
    fillR(dc, artArea, theme::LED_BG);
    if (g_art.valid()) {
        g_art.drawFit(dc, artArea.left + 1, artArea.top + 1,
                      artArea.right - artArea.left - 2, artArea.bottom - artArea.top - 2);
    } else {
        int acx = (artArea.left + artArea.right) / 2;
        int acy = (artArea.top + artArea.bottom) / 2;
        drawFangs(dc, acx - S(13), acy - S(22));
        SelectObject(dc, g.fSmall);
        SetTextColor(dc, theme::TEXT_DIM);
        RECT hint = { artArea.left, acy + S(2), artArea.right, acy + S(16) };
        DrawTextW(dc, L"no cover art", -1, &hint,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    FrameRect(dc, &artArea, brushFor(theme::PANEL2));

    FrameRect(dc, &cr, brushFor(theme::RED_DIM));
    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK ArtProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (pt.y < S(14)) return HTCAPTION; // drag by the title strip
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        drawArt(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.artVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------
// skin editor window: pick a preset, tweak individual colors live,
// save your own as a custom skin
// ---------------------------------------------------------------------
static const int SKNW = 300, SKNH = 432;
static const int SKN_LIST_Y = 28, SKN_ROW_H = 17, SKN_LIST_MAX = 11;
static const int SKN_GRID_Y = 234, SKN_BTN_Y = 406;
static int g_skinSel = -1;

static int skinsTotal() { return (int)g_presets.size() + (int)g_customSkins.size(); }
static Skin* skinAt(int i) {
    if (i >= 0 && i < (int)g_presets.size()) return &g_presets[i];
    int j = i - (int)g_presets.size();
    if (j >= 0 && j < (int)g_customSkins.size()) return &g_customSkins[j];
    return nullptr;
}
static RECT skinRowRect(int i) {
    int y = S(SKN_LIST_Y) + i * S(SKN_ROW_H);
    return { S(6), y, S(SKNW) - S(6), y + S(SKN_ROW_H) - 1 };
}
static RECT swatchRect(int i) {  // i in 0..SC_COUNT-1, two columns of seven
    int col = i / 7, row = i % 7;
    int x = S(8) + col * S(148), y = S(SKN_GRID_Y) + row * S(24);
    return { x, y, x + S(30), y + S(18) };
}
static RECT skinSaveRect()   { return { S(8),   S(SKN_BTN_Y), S(104), S(SKN_BTN_Y) + S(20) }; }
static RECT skinRevertRect() { return { S(112), S(SKN_BTN_Y), S(208), S(SKN_BTN_Y) + S(20) }; }

static COLORREF parseRGB(const std::wstring& t, COLORREF def) {
    if (t.size() < 6) return def;
    unsigned long v = wcstoul(t.c_str(), nullptr, 16);
    return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}
static std::wstring rgbToHex(COLORREF c) {
    wchar_t b[8];
    swprintf(b, 8, L"%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return b;
}
static std::wstring skinsDir() { return appDataDir() + L"\\skins"; }

static void writeSkinFile(const Skin& sk) {
    std::wstring dir = skinsDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring nm = sk.name;
    for (auto& ch : nm) if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
                            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|')
        ch = L'_';
    std::wstring path = dir + L"\\" + nm + L".mqskin";
    WritePrivateProfileStringW(L"Skin", L"Name", sk.name.c_str(), path.c_str());
    for (int i = 0; i < SC_COUNT; i++) {
        std::wstring k = L"C" + std::to_wstring(i);
        WritePrivateProfileStringW(L"Skin", k.c_str(), rgbToHex(sk.c[i]).c_str(), path.c_str());
    }
    if (!sk.artPath.empty())
        WritePrivateProfileStringW(L"Skin", L"Art", sk.artPath.c_str(), path.c_str());
}

static void loadCustomSkins() {
    g_customSkins.clear();
    std::wstring pat = skinsDir() + L"\\*.mqskin";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring path = skinsDir() + L"\\" + fd.cFileName;
        Skin sk; wchar_t b[512];
        GetPrivateProfileStringW(L"Skin", L"Name", L"", b, 512, path.c_str());
        sk.name = b;
        for (int i = 0; i < SC_COUNT; i++) {
            GetPrivateProfileStringW(L"Skin", (L"C" + std::to_wstring(i)).c_str(),
                                     L"", b, 512, path.c_str());
            sk.c[i] = parseRGB(b, RGB(128, 128, 128));
        }
        GetPrivateProfileStringW(L"Skin", L"Art", L"", b, 512, path.c_str());
        sk.artPath = b;
        if (!sk.name.empty()) g_customSkins.push_back(sk);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void chooseSkinColor(int ci) {
    CHOOSECOLORW cc = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = g.hSkins;
    static COLORREF cust[16] = {};
    cc.lpCustColors = cust;
    cc.rgbResult = g_skin.c[ci];
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        g_skin.c[ci] = cc.rgbResult;
        applySkin(g_skin);
        InvalidateRect(g.hSkins, nullptr, FALSE);
    }
}

static void saveCustomSkinAs() {
    auto exists = [&](const std::wstring& nm) {
        for (auto& c : g_customSkins) if (c.name == nm) return true;
        for (auto& p : g_presets) if (p.name == nm) return true;
        return false;
    };
    int n = 1; std::wstring nm;
    do { nm = L"Custom " + std::to_wstring(n); n++; } while (exists(nm));
    Skin sk = g_skin;
    sk.name = nm;
    writeSkinFile(sk);
    g_customSkins.push_back(sk);
    g_skin = sk;
    g_skinSel = skinsTotal() - 1;
    applySkin(g_skin);
    InvalidateRect(g.hSkins, nullptr, FALSE);
    setErrMsg(L"skin saved: " + nm);
}

static void revertSkin() {
    Skin* sk = skinAt(g_skinSel);
    if (!sk) return;
    g_skin = *sk;             // reload the saved version, dropping edits
    applySkin(g_skin);
    InvalidateRect(g.hSkins, nullptr, FALSE);
}

static void paintSkins(HDC target) {
    RECT cr; GetClientRect(g.hSkins, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    HDC dc = mem;
    SetBkMode(dc, TRANSPARENT);

    fillGrad(dc, cr, theme::mix(theme::BG, RGB(30, 8, 10), 0.35), theme::BG);

    // title strip
    RECT title = { 0, 0, cw, S(14) };
    fillGrad(dc, title, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.06), theme::PANEL);
    RECT thi = { 0, 0, cw, 1 };
    fillR(dc, thi, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.14));
    RECT tline = { 0, S(14), cw, S(14) + 1 };
    fillR(dc, tline, theme::RED_DIM);
    SelectObject(dc, g.fSmall);
    SetTextColor(dc, theme::RED_HI);
    RECT tt = title; tt.left = S(4);
    DrawTextW(dc, L"MEQUAVAMP SKINS", -1, &tt, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    // --- skin list ---
    SetTextColor(dc, theme::TEXT_DIM);
    RECT lab = { S(8), S(16), cw - S(8), S(27) };
    DrawTextW(dc, L"SKINS — click to apply", -1, &lab, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    int total = skinsTotal();
    for (int i = 0; i < total && i < SKN_LIST_MAX; i++) {
        Skin* sk = skinAt(i);
        if (!sk) continue;
        RECT rr = skinRowRect(i);
        bool selected = (i == g_skinSel);
        fillR(dc, rr, selected ? theme::SEL_BG : ((i & 1) ? theme::PANEL : theme::BG));
        if (selected) {
            RECT t1 = { rr.left, rr.top, rr.right, rr.top + 1 };
            fillR(dc, t1, theme::mix(theme::SEL_BG, RGB(255, 255, 255), 0.10));
        }
        SelectObject(dc, g.fUi);
        SetTextColor(dc, selected ? theme::RED_HI : theme::TEXT);
        RECT nm = rr; nm.left += S(6); nm.right -= S(66);
        DrawTextW(dc, sk->name.c_str(), -1, &nm, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        COLORREF dots[4] = { sk->c[SC_BG], sk->c[SC_RED], sk->c[SC_RED_HI], sk->c[SC_EMBER] };
        int dy = (rr.top + rr.bottom) / 2;
        for (int d = 0; d < 4; d++) {
            int dx = rr.right - S(58) + d * S(14);
            HBRUSH ob = (HBRUSH)SelectObject(dc, brushFor(dots[d]));
            HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, dx, dy - S(5), dx + S(10), dy + S(5));
            SelectObject(dc, op); SelectObject(dc, ob);
        }
    }

    // --- color grid ---
    RECT div = { S(4), S(SKN_GRID_Y) - S(16), cw - S(4), S(SKN_GRID_Y) - S(15) };
    fillR(dc, div, theme::RED_DIM);
    SetTextColor(dc, theme::TEXT_DIM);
    RECT clab = { S(8), S(SKN_GRID_Y) - S(14), cw - S(8), S(SKN_GRID_Y) - S(3) };
    DrawTextW(dc, L"COLORS — click a swatch to edit", -1, &clab, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    for (int i = 0; i < SC_COUNT; i++) {
        RECT box = swatchRect(i);
        fillR(dc, box, g_skin.c[i]);
        bevel(dc, box, theme::mix(g_skin.c[i], RGB(255, 255, 255), 0.35),
                     theme::mix(g_skin.c[i], RGB(0, 0, 0), 0.45));
        FrameRect(dc, &box, brushFor(theme::PANEL2));
        SelectObject(dc, g.fTiny);
        SetTextColor(dc, theme::TEXT_DIM);
        RECT lr = { box.right + S(5), box.top, box.right + S(104), box.bottom };
        DrawTextW(dc, skinColorLabel[i], -1, &lr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }

    // --- buttons ---
    struct { RECT r; const wchar_t* label; } btns[2] = {
        { skinSaveRect(),   L"SAVE AS CUSTOM" },
        { skinRevertRect(), L"REVERT" },
    };
    SelectObject(dc, g.fSmall);
    for (auto& b : btns) {
        fillR(dc, b.r, theme::PANEL);
        bevel(dc, b.r, theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.10),
                     theme::mix(theme::PANEL, RGB(0, 0, 0), 0.45));
        FrameRect(dc, &b.r, brushFor(theme::RED_DIM));
        SetTextColor(dc, theme::TEXT);
        DrawTextW(dc, b.label, -1, &b.r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    FrameRect(dc, &cr, brushFor(theme::RED_DIM));
    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK SkinsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (pt.y < S(14)) return HTCAPTION;  // drag by the title strip
        return HTCLIENT;
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paintSkins(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int total = skinsTotal();
        for (int i = 0; i < total && i < SKN_LIST_MAX; i++) {
            RECT rr = skinRowRect(i);
            if (PtInRect(&rr, pt)) {
                Skin* sk = skinAt(i);
                if (sk) { g_skin = *sk; g_skinSel = i; applySkin(g_skin); InvalidateRect(hwnd, nullptr, FALSE); }
                return 0;
            }
        }
        for (int i = 0; i < SC_COUNT; i++) {
            RECT box = swatchRect(i);
            if (PtInRect(&box, pt)) { chooseSkinColor(i); return 0; }
        }
        RECT sv = skinSaveRect();
        if (PtInRect(&sv, pt)) { saveCustomSkinAs(); return 0; }
        RECT rv = skinRevertRect();
        if (PtInRect(&rv, pt)) { revertSkin(); return 0; }
        return 0;
    }
    case WM_EXITSIZEMOVE:
        onSatelliteMoved(hwnd);
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g.skinsVisible = false;
        saveSettings();
        if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void toggleSkins() {
    g.skinsVisible = !g.skinsVisible;
    if (g.hSkins) {
        ShowWindow(g.hSkins, g.skinsVisible ? SW_SHOW : SW_HIDE);
        if (g.skinsVisible) {
            // keep the list highlight in sync with the applied skin
            Skin* cur = skinAt(g_skinSel);
            if (!cur || cur->name != g_skin.name) {
                g_skinSel = -1;
                for (int i = 0; i < skinsTotal(); i++)
                    if (skinAt(i)->name == g_skin.name) { g_skinSel = i; break; }
            }
            InvalidateRect(g.hSkins, nullptr, FALSE);
        }
    }
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

// ---------------------------------------------------------------------
// AI agent support: file-based JSON command protocol.
//   An agent drops command files at  %APPDATA%\Mequavamp\agent\incoming\<id>.json
//   (one JSON object {"cmd":"...", ...}, or an array of them). A 400ms timer
//   polls, executes each command on the UI thread, writes the result to
//   agent\outgoing\<id>.json and archives the command to agent\processed\.
// ---------------------------------------------------------------------
static std::wstring agentDir() { return appDataDir() + L"\\agent"; }
static mj::Ptr okR() { auto r = mj::obj(); r->set("ok", mj::boolean(true)); return r; }
static mj::Ptr errR(const std::string& m) {
    auto r = mj::obj(); r->set("ok", mj::boolean(false)); r->set("error", mj::string(m)); return r;
}
static bool containsNoCase(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty()) return true;
    return lowerWide(hay).find(lowerWide(needle)) != std::wstring::npos;
}

static void sortPlaylist(const std::string& by) {
    int n = (int)g.pl.size();
    if (n < 2) return;
    std::wstring curPath = (g.cur >= 0 && g.cur < n) ? g.pl[g.cur].path : L"";
    std::vector<std::wstring> keys(n);
    if (by == "title" || by == "artist" || by == "album") {
        for (int i = 0; i < n; i++) {
            MediaTags t; readMediaTags(g.pl[i].path, t);
            const std::wstring* v = (by == "title") ? &t.title : (by == "artist") ? &t.artist : &t.album;
            keys[i] = v->empty() ? g.pl[i].display : *v;
        }
    } else if (by == "name" || by == "filename") {
        for (int i = 0; i < n; i++) keys[i] = baseNameNoExt(g.pl[i].path);
    } else if (by == "path") {
        for (int i = 0; i < n; i++) keys[i] = g.pl[i].path;
    } else {
        for (int i = 0; i < n; i++) keys[i] = g.pl[i].display;
    }
    std::vector<int> idx(n);
    for (int i = 0; i < n; i++) idx[i] = i;
    std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return keys[a] < keys[b]; });
    std::vector<PlEntry> old = g.pl;
    g.pl.assign(n, PlEntry{});
    for (int i = 0; i < n; i++) g.pl[i] = old[idx[i]];
    if (!curPath.empty()) {
        g.cur = -1;
        for (int i = 0; i < n; i++)
            if (_wcsicmp(g.pl[i].path.c_str(), curPath.c_str()) == 0) { g.cur = i; break; }
    }
    g.shuffle = false;                 // the sorted order becomes the play order
    rebuildOrder();
    if (g.cur >= 0) prepFollowing(g.cur);
    plSave();
    setCaptionForTrack();
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static mj::Ptr cmdList(const mj::Ptr& cmd) {
    bool withTags = cmd->getB("tags", false);
    auto r = okR();
    auto tracks = mj::arr();
    for (int i = 0; i < (int)g.pl.size(); i++) {
        auto t = mj::obj();
        t->set("index", mj::number(i));
        t->set("playing", mj::boolean(i == g.cur));
        t->set("path", mj::string(wtou8(g.pl[i].path)));
        t->set("display", mj::string(wtou8(g.pl[i].display)));
        t->set("dur", mj::number(g.pl[i].dur));
        if (withTags) {
            MediaTags mt; readMediaTags(g.pl[i].path, mt);
            t->set("title", mj::string(wtou8(mt.title)));
            t->set("artist", mj::string(wtou8(mt.artist)));
            t->set("album", mj::string(wtou8(mt.album)));
            t->set("track", mj::number(mt.track));
            t->set("year", mj::number(mt.year));
        }
        tracks->push(t);
    }
    r->set("tracks", tracks);
    r->set("count", mj::number((int)g.pl.size()));
    return r;
}

static mj::Ptr cmdStatus() {
    auto r = okR();
    r->set("playing", mj::boolean(g.engine.isPlaying()));
    r->set("paused", mj::boolean(g.engine.isPaused()));
    r->set("hasTrack", mj::boolean(g.engine.hasTrack()));
    r->set("cur", mj::number(g.cur));
    r->set("sel", mj::number(g.sel));
    r->set("count", mj::number((int)g.pl.size()));
    r->set("position", mj::number(g.engine.position()));
    r->set("duration", mj::number(g.engine.duration()));
    r->set("volume", mj::number(g.volume));
    r->set("shuffle", mj::boolean(g.shuffle));
    r->set("repeat", mj::number(g.repeat));
    r->set("codec", mj::string(wtou8(g.engine.codec())));
    if (g.cur >= 0 && g.cur < (int)g.pl.size()) {
        r->set("path", mj::string(wtou8(g.pl[g.cur].path)));
        r->set("display", mj::string(wtou8(g.pl[g.cur].display)));
    }
    return r;
}

static mj::Ptr cmdPlay(const mj::Ptr& cmd) {
    if (!cmd->find("index")) return errR("play requires 'index'");
    int i = (int)cmd->getN("index", -1);
    if (i < 0 || i >= (int)g.pl.size()) return errR("index out of range");
    playIndex(i);
    auto r = okR(); r->set("playing", mj::number(g.cur)); return r;
}

static mj::Ptr cmdAdd(const mj::Ptr& cmd) {
    std::vector<std::wstring> paths;
    if (cmd->find("paths") && (*cmd->find("paths"))->isArr()) {
        for (auto& pp : (*cmd->find("paths"))->arr)
            if (pp->isStr()) paths.push_back(u8tow(pp->str.c_str()));
    } else if (cmd->find("path") && (*cmd->find("path"))->isStr()) {
        paths.push_back(u8tow(cmd->getS("path").c_str()));
    } else {
        return errR("add requires 'path' or 'paths'");
    }
    expandDroppedPaths(paths);
    int before = (int)g.pl.size();
    plAddFiles(paths);
    auto r = okR();
    r->set("added", mj::number((int)g.pl.size() - before));
    r->set("count", mj::number((int)g.pl.size()));
    return r;
}

static mj::Ptr cmdRemove(const mj::Ptr& cmd) {
    if (!cmd->find("index")) return errR("remove requires 'index'");
    int i = (int)cmd->getN("index", -1);
    if (i < 0 || i >= (int)g.pl.size()) return errR("index out of range");
    g.sel = i;
    removeSelected();
    auto r = okR(); r->set("count", mj::number((int)g.pl.size())); return r;
}

static mj::Ptr cmdSort(const mj::Ptr& cmd) {
    std::string by = cmd->getS("by", "display");
    for (auto& ch : by) ch = (char)tolower((unsigned char)ch);
    sortPlaylist(by);
    auto r = okR(); r->set("sorted", mj::number((int)g.pl.size())); r->set("by", mj::string(by)); return r;
}

static mj::Ptr cmdBuild(const mj::Ptr& cmd) {
    int n = (int)g.pl.size();
    if (n == 0) return errR("playlist is empty");
    std::vector<int> keep;
    if (cmd->find("filter") && (*cmd->find("filter"))->isObj()) {
        const mj::Ptr& f = *cmd->find("filter");
        std::wstring ac = u8tow(f->getS("artist_contains").c_str());
        std::wstring tc = u8tow(f->getS("title_contains").c_str());
        std::wstring lc = u8tow(f->getS("album_contains").c_str());
        std::wstring pc = u8tow(f->getS("path_contains").c_str());
        if (ac.empty() && tc.empty() && lc.empty() && pc.empty())
            return errR("filter needs at least one *_contains field");
        for (int i = 0; i < n; i++) {
            MediaTags t; readMediaTags(g.pl[i].path, t);
            bool ok = true;
            if (!ac.empty()) ok = ok && containsNoCase(t.artist.empty() ? g.pl[i].display : t.artist, ac);
            if (!tc.empty()) ok = ok && containsNoCase(t.title.empty()  ? g.pl[i].display : t.title,  tc);
            if (!lc.empty()) ok = ok && containsNoCase(t.album.empty()  ? g.pl[i].display : t.album,  lc);
            if (!pc.empty()) ok = ok && containsNoCase(g.pl[i].path, pc);
            if (ok) keep.push_back(i);
        }
    } else if (cmd->find("random") && (*cmd->find("random"))->isObj()) {
        int count = (int)(*cmd->find("random"))->getN("count", n);
        if (count > n) count = n;
        if (count < 0) count = 0;
        std::vector<int> all(n);
        for (int i = 0; i < n; i++) all[i] = i;
        std::mt19937 rng((unsigned)(GetTickCount() ^ GetCurrentProcessId()));
        std::shuffle(all.begin(), all.end(), rng);
        all.resize(count);
        std::sort(all.begin(), all.end());
        keep = all;
    } else if (cmd->find("range") && (*cmd->find("range"))->isObj()) {
        const mj::Ptr& rg = *cmd->find("range");
        int from = (int)rg->getN("from", 0), to = (int)rg->getN("to", n);
        if (from < 0) from = 0;
        if (to > n) to = n;
        for (int i = from; i < to; i++) keep.push_back(i);
    } else {
        return errR("build requires 'filter', 'random', or 'range'");
    }
    if (keep.empty()) return errR("build rule matched no tracks");
    std::wstring curPath = (g.cur >= 0 && g.cur < n) ? g.pl[g.cur].path : L"";
    std::vector<PlEntry> old = g.pl;
    g.pl.clear();
    for (int i : keep) g.pl.push_back(old[i]);
    if (!curPath.empty()) {
        g.cur = -1;
        for (int i = 0; i < (int)g.pl.size(); i++)
            if (_wcsicmp(g.pl[i].path.c_str(), curPath.c_str()) == 0) { g.cur = i; break; }
    }
    if (g.sel >= (int)g.pl.size()) g.sel = (int)g.pl.size() - 1;
    rebuildOrder();
    if (g.cur >= 0) prepFollowing(g.cur);
    plSave();
    setCaptionForTrack();
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
    auto r = okR(); r->set("kept", mj::number((int)g.pl.size())); return r;
}

static mj::Ptr cmdDupes() {
    int n = (int)g.pl.size();
    std::map<std::wstring, std::vector<int>> groups;
    for (int i = 0; i < n; i++) {
        MediaTags t; readMediaTags(g.pl[i].path, t);
        std::wstring key;
        if (!t.title.empty() || !t.artist.empty() || !t.album.empty())
            key = lowerWide(t.title) + L"|" + lowerWide(t.artist) + L"|" + lowerWide(t.album);
        else
            key = L"#" + lowerWide(g.pl[i].path);
        groups[key].push_back(i);
    }
    auto r = okR();
    auto arr = mj::arr();
    int redundant = 0;
    for (auto& kv : groups) {
        if (kv.second.size() < 2) continue;
        redundant += (int)kv.second.size() - 1;
        auto grp = mj::obj();
        grp->set("key", mj::string(wtou8(kv.first)));
        auto tracks = mj::arr();
        for (int i : kv.second) {
            auto t = mj::obj();
            t->set("index", mj::number(i));
            t->set("path", mj::string(wtou8(g.pl[i].path)));
            t->set("display", mj::string(wtou8(g.pl[i].display)));
            tracks->push(t);
        }
        grp->set("tracks", tracks);
        arr->push(grp);
    }
    r->set("groups", arr);
    r->set("redundant", mj::number(redundant));
    return r;
}

static mj::Ptr cmdFixtag(const mj::Ptr& cmd) {
    std::wstring path;
    if (cmd->find("index")) {
        int i = (int)cmd->getN("index", -1);
        if (i < 0 || i >= (int)g.pl.size()) return errR("index out of range");
        path = g.pl[i].path;
    } else if (cmd->find("path") && (*cmd->find("path"))->isStr()) {
        path = u8tow(cmd->getS("path").c_str());
    } else return errR("fixtag requires 'index' or 'path'");

    if (extOf(path) != L".mp3") return errR("ID3 tags are only supported for MP3 files");

    MediaTags cur; readMediaTags(path, cur);
    std::wstring title = cur.title, artist = cur.artist, album = cur.album;
    int track = cur.track, year = cur.year;
    if (cmd->find("title"))  title  = u8tow(cmd->getS("title").c_str());
    if (cmd->find("artist")) artist = u8tow(cmd->getS("artist").c_str());
    if (cmd->find("album"))  album  = u8tow(cmd->getS("album").c_str());
    if (cmd->find("track"))  track  = (int)cmd->getN("track", track);
    if (cmd->find("year"))   year   = (int)cmd->getN("year", year);

    if (!writeId3v23(path, title, artist, album, track, year,
                     cur.art.empty() ? nullptr : &cur.art, &cur.artMime))
        return errR("failed to write tags (file may be locked or read-only)");

    for (int i = 0; i < (int)g.pl.size(); i++) {
        if (_wcsicmp(g.pl[i].path.c_str(), path.c_str()) == 0) {
            g.pl[i].display = displayNameFor(path);
            if (i == g.cur) { setCaptionForTrack(); loadArtForCurrent(); }
        }
    }
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
    auto r = okR();
    r->set("title", mj::string(wtou8(title)));
    r->set("artist", mj::string(wtou8(artist)));
    r->set("album", mj::string(wtou8(album)));
    r->set("track", mj::number(track));
    r->set("year", mj::number(year));
    return r;
}

// ---- ACE-Step generation commands (worker bridge in ace.cpp) ----
static std::wstring uniqueOutPath(const std::wstring& titleIn);  // defined below (Studio gen)
static mj::Ptr cmdGen(const mj::Ptr& cmd) {
    auto job = mj::obj();
    static const char* passthru[] = { "caption", "lyrics", "title", "tier", "dit", "lm",
                                      "keyscale", "vocal_language", "format", "offload", "quant",
                                      "task_type", "src_audio", "reference_audio" };
    for (const char* k : passthru) {
        const mj::Ptr* v = cmd->find(k);
        if (v && (*v)->isStr()) job->set(k, mj::string((*v)->str));
    }
    if (cmd->find("instrumental")) job->set("instrumental", mj::boolean(cmd->getB("instrumental")));
    if (cmd->find("thinking"))     job->set("thinking", mj::boolean(cmd->getB("thinking")));
    if (cmd->find("batch"))        job->set("batch", mj::number(cmd->getN("batch", 1)));
    if (cmd->find("steps"))        job->set("steps", mj::number(cmd->getN("steps", 8)));
    if (cmd->find("bpm"))          job->set("bpm", mj::number(cmd->getN("bpm")));
    if (cmd->find("duration"))     job->set("duration", mj::number(cmd->getN("duration", -1)));
    if (cmd->find("seed"))         job->set("seed", mj::number(cmd->getN("seed", -1)));
    if (cmd->find("guidance"))     job->set("guidance_scale", mj::number(cmd->getN("guidance")));
    if (cmd->find("shift"))        job->set("shift", mj::number(cmd->getN("shift")));
    if (cmd->find("audio_cover_strength")) job->set("audio_cover_strength", mj::number(cmd->getN("audio_cover_strength", 0.5)));
    if (cmd->find("repainting_start"))     job->set("repainting_start", mj::number(cmd->getN("repainting_start", -1)));
    if (cmd->find("repainting_end"))       job->set("repainting_end", mj::number(cmd->getN("repainting_end", -1)));
    // instrumental / lyrics-free needs the LM -> PY engine (C++ kernel is
    // DiT-only); mirrors the Studio's GENERATE routing.
    bool instr = false;
    if (cmd->find("instrumental")) instr = cmd->getB("instrumental");
    std::string lyricsS;
    if (cmd->find("lyrics")) lyricsS = cmd->getS("lyrics");
    std::string srcS;
    if (cmd->find("src_audio")) srcS = cmd->getS("src_audio");
    bool needsLm = instr || lyricsS.empty() || !srcS.empty();
    std::wstring title;
    {
        const mj::Ptr* tv = cmd->find("title");
        if (tv && (*tv)->isStr()) title = u8tow((*tv)->str.c_str());
    }
    if (g_aceEngine == 1 && !needsLm) {
        // internal C++ engine: same routing as the Studio's GENERATE button,
        // so external apps (orchestrator, web, agent) get the selected engine
        if (!acecpp::available()) return errR("internal engine unavailable (kernel or ONNX files missing)");
        std::wstring outPath, idb;
        if (!title.empty()) {
            outPath = uniqueOutPath(title);              // name the track, _N dedup
            size_t sl = outPath.find_last_of(L"\\/");
            idb = (sl == std::wstring::npos) ? outPath : outPath.substr(sl + 1);
        } else {
            SYSTEMTIME st;
            GetLocalTime(&st);
            wchar_t b[64];
            swprintf(b, 64, L"cpp%02d%02d%02d-%lu", st.wHour, st.wMinute, st.wSecond,
                     (unsigned long)GetTickCount());
            idb = b;
            outPath = ace::dirOut() + L"\\" + idb + L".wav";
        }
        std::string cerr;
        if (!acecpp::queueGenerate(job, outPath, &cerr)) return errR("internal: " + cerr);
        auto r = okR();
        r->set("id", mj::string(wtou8(idb.c_str())));
        r->set("engine", mj::string("internal"));
        r->set("state", mj::string("queued"));
        return r;
    }
    std::string err;
    if (!ace::startWorker(&err)) return errR("ace worker: " + err);
    std::string id = ace::queueJob(job);
    if (id.empty()) return errR("ace: failed to queue job");
    auto r = okR();
    r->set("id", mj::string(id));
    r->set("state", mj::string("queued"));
    return r;
}

static mj::Ptr cmdGenStatus(const mj::Ptr&) {
    ace::Status st = ace::readStatus();
    auto w = mj::obj();
    w->set("alive", mj::boolean(ace::workerAlive()));
    w->set("state", mj::string(st.fileOk ? st.state : "offline"));
    w->set("pct", mj::number(st.pct));
    w->set("desc", mj::string(st.desc));
    w->set("msg", mj::string(st.msg));
    w->set("vram_mb", mj::number(st.vramMb));
    w->set("dit", mj::string(st.dit));
    w->set("lm", mj::string(st.lm));
    int pending = 0;
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((ace::jobsDir() + L"\\incoming\\*.json").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) pending++; }
            while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    auto takes = ace::scanTakes(10);
    auto ta = mj::arr();
    for (auto& t : takes) {
        auto o = mj::obj();
        o->set("id", mj::string(t.id));
        o->set("file", mj::string(t.file));
        o->set("seed", mj::number(t.seed));
        o->set("bpm", mj::number(t.bpm));
        o->set("duration", mj::number(t.duration));
        o->set("keyscale", mj::string(t.keyscale));
        o->set("tier", mj::string(t.tier));
        o->set("secs", mj::number(t.secs));
        ta->push(o);
    }
    auto r = okR();
    r->set("worker", w);
    r->set("pending", mj::number(pending));
    r->set("takes", ta);
    return r;
}

static mj::Ptr cmdGenAdd(const mj::Ptr& cmd) {
    std::string id = cmd->getS("id");
    if (id.empty()) return errR("genadd requires 'id'");
    std::vector<std::string> files;
    ace::Take meta;
    if (!ace::takeById(id, &files, &meta) || files.empty())
        return errR("no such take: " + id);
    std::vector<std::wstring> paths;
    for (auto& f : files) paths.push_back(u8tow(f.c_str()));
    int first = plAddFiles(paths);
    updateListCaption();
    auto r = okR();
    r->set("added", mj::number((int)files.size()));
    r->set("first", mj::number(first));
    r->set("count", mj::number((int)g.pl.size()));
    r->set("file", mj::string(files[0]));
    return r;
}

// ---- Web server control (embedded HTTP deck; see src/web.cpp) ----
static mj::Ptr cmdWeb(const mj::Ptr& cmd) {
    if (cmd->find("on")) {
        bool want = cmd->getB("on");
        if (want) {
            std::string err;
            if (!web::start(&err)) { web::setOn(false); return errR("web: " + err); }
            web::setOn(true);
        } else {
            web::stop();
            web::setOn(false);
        }
    }
    if (cmd->find("lib")) web::setLib(cmd->getB("lib"));
    if (cmd->find("gen")) web::setGen(cmd->getB("gen"));
    if (cmd->find("port")) {
        if (!web::setPort((int)cmd->getN("port"))) return errR("web: bad port");
    }
    if (cmd->find("host")) {
        if (!web::setHost(u8tow(cmd->getS("host").c_str()))) return errR("web: bad host");
    }
    web::saveConfig();
    auto r = okR();
    r->set("running", mj::boolean(web::running()));
    r->set("port", mj::number(web::listenPort() ? web::listenPort() : web::cfg().port));
    r->set("lib", mj::boolean(web::cfg().lib));
    r->set("gen", mj::boolean(web::cfg().gen));
    return r;
}

static mj::Ptr cmdState(const mj::Ptr& cmd) {
    auto r = mj::obj();
    r->set("ok", mj::boolean(true));
    r->set("status", cmdStatus());
    r->set("list", cmdList(cmd));
    return r;
}

// ---- visualizer toggles (headless control for agents/tests) ----
static mj::Ptr cmdWaveviz(const mj::Ptr& cmd) {
    if (cmd->find("on")) {
        bool want = cmd->getB("on");
        if (want != g.waveVisible) toggleWaveViz();
    } else {
        toggleWaveViz();
    }
    auto r = okR();
    r->set("waveVisible", mj::boolean(g.waveVisible));
    return r;
}

// ---- orchestrator: queue/memory state + coordination commands ----
static mj::Ptr cmdOrch(const mj::Ptr& cmd) {
    std::string action = cmd->getS("action");
    auto r = okR();
    if (action == "free_vram") {
        std::string why;
        bool ok = ace::freeVramNow(&why);
        r->set("freed", mj::boolean(ok));
        if (!ok) r->set("why", mj::string(why));
        return r;
    }
    if (action == "hold")  { ace::setHold(true);  r->set("hold", mj::boolean(true));  return r; }
    if (action == "release") { ace::setHold(false); r->set("hold", mj::boolean(false)); return r; }
    std::string data;
    if (readTextFileW(ace::jobsDir() + L"\\orchestrator.json", data))
        r->set("state", mj::string(data));
    else
        r->set("state", mj::string(""));
    r->set("hold", mj::boolean(ace::hold()));
    r->set("engine", mj::string(g_aceEngine == 1 ? "internal" : "python"));
    return r;
}

// ---- AceStep engine mode + first-run model setup ----
static mj::Ptr cmdAimode(const mj::Ptr& cmd) {
    std::string e = cmd->getS("engine");
    if (e == "python") g_aceEngine = 0;
    else if (e == "internal" || e == "cpp" || e == "c++") g_aceEngine = 1;
    else return errR("engine must be 'python' or 'internal'");
    saveSettings();
    auto r = okR();
    r->set("engine", mj::string(g_aceEngine ? "internal" : "python"));
    r->set("available", mj::boolean(acecpp::available()));
    r->set("backend", mj::string(acecpp::backend()));
    return r;
}

static mj::Ptr cmdCppGpu(const mj::Ptr& cmd) {
    if (cmd->find("compute")) {
        std::string c = cmd->getS("compute");
        if (c != "gpu" && c != "cpu") return errR("compute must be 'gpu' or 'cpu'");
        g_cppGpu = (c == "gpu") ? 1 : 0;
        acecpp::setGpu(g_cppGpu != 0);
        saveSettings();
    } else if (cmd->find("gpu")) {
        g_cppGpu = cmd->getB("gpu", true) ? 1 : 0;
        acecpp::setGpu(g_cppGpu != 0);
        saveSettings();
    }
    auto r = okR();
    r->set("compute", mj::string(g_cppGpu ? "gpu" : "cpu"));
    r->set("active", mj::boolean(acecpp::gpuActive()));
    r->set("backend", mj::string(acecpp::backend()));
    if (g_cppGpu && !acecpp::gpuActive()) r->set("why", mj::string(acecpp::gpuWhy()));
    return r;
}

static mj::Ptr cmdAcesetup(const mj::Ptr& cmd) {
    auto r = okR();
    if (cmd->find("folder")) {
        std::wstring f = u8tow(cmd->getS("folder").c_str());
        if (f.empty()) return errR("folder must be a path");
        ace::setDirs(std::wstring(), f, std::wstring());
        iniSetStr(L"AceModels", f);
        ace::stopWorker();  // next generate loads from the new folder
        g_aceMissing = aceFastSetMissing();
        r->set("models", mj::string(wtou8(f).c_str()));
    }
    if (cmd->find("component")) {
        std::wstring wn = u8tow(cmd->getS("component").c_str());
        std::vector<dl::Component> all(dl::fastSet());
        all.insert(all.end(), dl::qualityExtra().begin(), dl::qualityExtra().end());
        all.insert(all.end(), dl::optionalLMs().begin(), dl::optionalLMs().end());
        all.insert(all.end(), dl::onnxSet().begin(), dl::onnxSet().end());
        const dl::Component* found = nullptr;
        for (auto& c : all) if (c.name == wn) { found = &c; break; }
        if (!found) return errR("unknown component: " + cmd->getS("component"));
        std::vector<dl::Component> one;
        one.push_back(*found);
        if (!aceStartDownload(one, wn)) return errR("download already running");
        r->set("started", mj::string(wtou8(wn.c_str())));
    } else if (cmd->find("set")) {
        std::string set = cmd->getS("set");
        std::vector<dl::Component> comps(dl::fastSet());
        if (set == "fast") {
            // fast set only — already the default contents
        } else if (set == "quality" || set == "all") {
            comps.insert(comps.end(), dl::qualityExtra().begin(), dl::qualityExtra().end());
        } else {
            return errR("set must be 'fast', 'quality' or 'all'");
        }
        if (!aceStartDownload(comps, u8tow(set.c_str())))
            return errR("download already running");
        r->set("started", mj::string(set));
    }
    // status block (always present; acesetup with no action params is a pure query)
    DlSnap ds = dlSnapshot();
    r->set("active", mj::boolean(ds.active));
    r->set("done", mj::boolean(ds.ok));
    r->set("pct", mj::number(ds.pct));
    r->set("bytesDone", mj::number((double)ds.bytesDone));
    r->set("bytesTotal", mj::number((double)ds.bytesTotal));
    r->set("current", mj::string(wtou8(ds.currentFile).c_str()));
    if (!ds.err.empty()) r->set("error", mj::string(wtou8(ds.err).c_str()));
    r->set("modelsMissing", mj::boolean(aceFastSetMissing()));
    r->set("engine", mj::string(g_aceEngine ? "internal" : "python"));
    return r;
}

// ---- MEGADROP shader visualizer control ----
static mj::Ptr cmdDropviz(const mj::Ptr& cmd) {
    auto r = okR();
    if (cmd->find("on")) {
        bool want = cmd->getB("on");
        if (want != g.dropVisible) toggleDropViz();
    }
    if (cmd->find("fullscreen")) {
        bool want = cmd->getB("fullscreen");
        if (want != dropviz::isFullscreen()) dropviz::toggleFullscreen();
    }
    if (cmd->find("preset")) {
        int pr = (int)cmd->getN("preset");
        if (pr >= 0 && pr < dropviz::presetCount()) dropviz::setPreset(pr);
    }
    dropviz::Status st = dropviz::status();
    r->set("visible", mj::boolean(g.dropVisible));
    r->set("available", mj::boolean(st.available));
    r->set("backend", mj::string(st.backend));
    r->set("preset", mj::number(st.preset));
    r->set("presetCount", mj::number(st.presetCount));
    r->set("presetName", mj::string(wtou8(std::wstring(dropviz::presetName(st.preset)))));
    r->set("fullscreen", mj::boolean(st.fullscreen));
    r->set("fps", mj::number(st.fps));
    r->set("frames", mj::number((double)st.frames));
    if (!st.error.empty()) r->set("error", mj::string(st.error));
    return r;
}

static mj::Ptr agentExec(const mj::Ptr& cmd) {
    if (!cmd || !cmd->isObj()) return errR("command must be a JSON object");
    std::string c = cmd->getS("cmd");
    for (auto& ch : c) ch = (char)tolower((unsigned char)ch);

    if (c == "list")   return cmdList(cmd);
    if (c == "status") return cmdStatus();
    if (c == "play")   return cmdPlay(cmd);
    if (c == "stop")   { stopAll(); return okR(); }
    if (c == "pause")  { if (g.engine.hasTrack()) { g.engine.setPaused(true);  InvalidateRect(g.hPlayer, nullptr, FALSE); } return okR(); }
    if (c == "resume" || c == "unpause") { g.engine.setPaused(false); InvalidateRect(g.hPlayer, nullptr, FALSE); return okR(); }
    if (c == "playpause" || c == "toggle") { togglePlay(); return okR(); }
    if (c == "next")   { advance(1, false);  return okR(); }
    if (c == "prev" || c == "previous") { advance(-1, false); return okR(); }
    if (c == "volume" || c == "vol") {
        if (!cmd->find("level")) return errR("volume requires 'level' (0-100)");
        setVol((int)cmd->getN("level", g.volume));
        auto r = okR(); r->set("volume", mj::number(g.volume)); return r;
    }
    if (c == "seek") {
        double t = cmd->getN("seconds", cmd->getN("position", 0.0));
        seekCurrent(t);
        auto r = okR(); r->set("position", mj::number(g.engine.position())); return r;
    }
    if (c == "shuffle") {
        g.shuffle = cmd->getB("on", !g.shuffle);
        rebuildOrder(); saveSettings();
        InvalidateRect(g.hPlayer, nullptr, FALSE);
        if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
        auto r = okR(); r->set("shuffle", mj::boolean(g.shuffle)); return r;
    }
    if (c == "repeat") {
        if (cmd->find("mode")) {
            std::string m = cmd->getS("mode");
            for (auto& ch : m) ch = (char)tolower((unsigned char)ch);
            if (m == "off" || m == "0") g.repeat = 0;
            else if (m == "all" || m == "1") g.repeat = 1;
            else if (m == "one" || m == "2") g.repeat = 2;
            else return errR("repeat mode must be off/all/one");
        } else if (cmd->find("level")) {
            g.repeat = (int)cmd->getN("level", g.repeat);
            if (g.repeat < 0 || g.repeat > 2) return errR("repeat level must be 0-2");
        } else return errR("repeat requires 'mode' or 'level'");
        saveSettings();
        InvalidateRect(g.hPlayer, nullptr, FALSE);
        auto r = okR(); r->set("repeat", mj::number(g.repeat)); return r;
    }
    if (c == "clear") { int n = (int)g.pl.size(); clearPlaylistForce(); auto r = okR(); r->set("cleared", mj::number(n)); return r; }
    if (c == "add")    return cmdAdd(cmd);
    if (c == "gen")       return cmdGen(cmd);
    if (c == "genstatus") return cmdGenStatus(cmd);
    if (c == "genadd")    return cmdGenAdd(cmd);
    if (c == "web")       return cmdWeb(cmd);
    if (c == "state")     return cmdState(cmd);
    if (c == "aimode")    return cmdAimode(cmd);
    if (c == "cppgpu")    return cmdCppGpu(cmd);
    if (c == "acesetup")  return cmdAcesetup(cmd);
    if (c == "dropviz")   return cmdDropviz(cmd);
    if (c == "orch")      return cmdOrch(cmd);
    if (c == "waveviz")   return cmdWaveviz(cmd);
    if (c == "remove" || c == "rm" || c == "del" || c == "delete") return cmdRemove(cmd);
    if (c == "sort")   return cmdSort(cmd);
    if (c == "build")  return cmdBuild(cmd);
    if (c == "dupes" || c == "duplicates") return cmdDupes();
    if (c == "fixtag" || c == "tag" || c == "settags") return cmdFixtag(cmd);
    return errR("unknown command: " + c);
}

static void agentPoll() {
    std::wstring dir = agentDir();
    std::wstring inc = dir + L"\\incoming";
    std::wstring outg = dir + L"\\outgoing";
    std::wstring done = dir + L"\\processed";
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW(inc.c_str(), nullptr);
    CreateDirectoryW(outg.c_str(), nullptr);
    CreateDirectoryW(done.c_str(), nullptr);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((inc + L"\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> files;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end());

    for (auto& fname : files) {
        std::wstring src = inc + L"\\" + fname;
        std::string text;
        if (!readTextFileW(src, text)) continue;
        mj::Ptr root, result;
        std::string perr;
        if (!mj::parse(text, root, perr)) {
            result = errR("invalid JSON: " + perr);
        } else if (root->isArr()) {
            auto results = mj::arr();
            for (auto& cc : root->arr) results->push(agentExec(cc));
            result = mj::obj();
            result->set("ok", mj::boolean(true));
            result->set("results", results);
        } else {
            result = agentExec(root);
        }
        writeTextFileW(outg + L"\\" + fname, mj::dump(result, 2));
        std::wstring dst = done + L"\\" + fname;
        DeleteFileW(dst.c_str());
        MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
        logLine(L"agent: ran " + fname);
    }
}

// ---------------------------------------------------------------------
// ACE studio: generate music with ACE-Step (worker bridge in ace.cpp)
// ---------------------------------------------------------------------
struct AceRects {
    RECT tierFast, tierQual, think, instr, ramCache, freeIdle, orch, durBtn, offBtn, gen, folder;
    RECT prog, statusLine, jobsLbl, modelsTxt, ledTxt, ledBox, xClose, xMax, v2Btn;
    RECT engPy, engCpp, setupBtn;
    RECT wizStatus, wizNote, wizProg, wizFolder, wizFast, wizQual, wizCancel;
    RECT wizTitle, wizPyLbl, wizPyPath, wizOnnxLbl, wizOnnxPath, wizLocOnnx, wizDlOnnx, wizCompute;
    RECT titleFrame, framePrompt, frameLyric, nowBar, nowArrow;
    RECT remixBtn, remixClr;
    RECT row[6], rowAdd[6], rowPlay[6], rowLyr[6], rowPrm[6], rowSng[6];
};

static void aceRects(AceRects& R) {
    // right anchor RB (buttons) + content edge RW - both maximize-aware
    int winW = S(ACEW);
    if (g_aceMaximized && g.hAce && IsWindow(g.hAce)) {
        RECT wr; GetWindowRect(g.hAce, &wr);
        winW = wr.right - wr.left;
    }
    int RB = winW - S(6);
    int RW = RB - S(6);
    R.xMax       = { RB - S(50), S(4), RB - S(26), S(20) };
    R.v2Btn      = { RB - S(78), S(4), RB - S(54), S(20) };
    R.xClose     = { RB - S(18), S(4), RB,          S(20) };
    R.titleFrame = { S(6),   S(38),  RW,  S(56)  };   // TITLE (names the output file)
    R.framePrompt= { S(6),   S(118), RW,  S(164) };
    R.frameLyric = { S(6),   S(174), RW,  S(226) };
    R.tierFast   = { S(8),   S(72),  S(120), S(106) };
    R.tierQual   = { S(126), S(72),  S(238), S(106) };
    R.ledBox     = { S(244), S(72),  RW,  S(106) };
    R.ledTxt     = { S(262), S(72),  RW - S(6), S(106) };
    R.think      = { S(8),   S(240), S(118), S(258) };
    R.instr      = { S(124), S(240), S(252), S(258) };
    R.ramCache   = { S(8),   S(262), S(148), S(280) };
    R.freeIdle   = { S(152), S(262), S(288), S(280) };
    R.orch       = { S(292), S(262), S(380), S(280) };
    R.durBtn     = { S(8),   S(284), S(112), S(302) };
    R.offBtn     = { S(118), S(284), S(234), S(302) };
    R.remixBtn   = { S(240), S(284), S(330), S(302) };
    R.remixClr   = { S(334), S(284), S(352), S(302) };
    R.gen        = { S(8),   S(306), S(300), S(336) };
    R.folder     = { S(306), S(306), S(384), S(336) };
    R.setupBtn   = { S(388), S(306), S(462), S(336) };
    R.prog       = { S(8),   S(340), RW,  S(350) };
    R.statusLine = { S(8),   S(344), RW,  S(356) };
    R.nowBar     = { S(8),   S(360), RW,  S(392) };   // NOW: current generation, always clear
    R.nowArrow   = { RB - S(38), S(360), RB - S(6), S(392) };  // dropdown toggle (queue detail)
    R.jobsLbl    = R.nowBar;                             // compat alias
    int ey = g_aceQueueOpen ? S(484) : S(396);           // engine row rises when collapsed
    R.engPy      = { S(8),   ey,     S(58),  ey + S(18) };
    R.engCpp     = { S(62),  ey,     S(114), ey + S(18) };
    R.modelsTxt  = { S(122), ey,     RW,     ey + S(18) };
    R.wizTitle   = { S(14),  S(34),  S(300), S(54)  };
    R.wizPyLbl   = { S(14),  S(66),  S(240), S(82)  };
    R.wizPyPath  = { S(14),  S(84),  S(456), S(100) };
    R.wizFolder  = { S(14),  S(104), S(104), S(126) };
    R.wizFast    = { S(112), S(104), S(244), S(126) };
    R.wizQual    = { S(252), S(104), S(396), S(126) };
    R.wizOnnxLbl = { S(14),  S(138), S(240), S(154) };
    R.wizOnnxPath= { S(14),  S(156), S(456), S(172) };
    R.wizLocOnnx = { S(14),  S(176), S(104), S(198) };
    R.wizDlOnnx  = { S(112), S(176), S(244), S(198) };
    R.wizCompute = { S(252), S(176), S(396), S(198) };
    R.wizStatus  = { S(14),  S(208), S(456), S(224) };
    R.wizProg    = { S(14),  S(226), S(456), S(240) };
    R.wizNote    = { S(14),  S(242), S(456), S(258) };
    R.wizCancel  = { S(376), S(264), S(456), S(286) };
    for (int i = 0; i < 6; i++) {
        int y = S(396) + i * S(14);
        R.row[i]     = { S(8),        y, RB - S(216), y + S(13) };
        R.rowAdd[i]  = { RB - S(212), y, RB - S(172), y + S(13) };
        R.rowPlay[i] = { RB - S(169), y, RB - S(129), y + S(13) };
        R.rowLyr[i]  = { RB - S(126), y, RB - S(86),  y + S(13) };
        R.rowPrm[i]  = { RB - S(83),  y, RB - S(43),  y + S(13) };
        R.rowSng[i]  = { RB - S(40),  y, RB,          y + S(13) };
    }
}

static HWND g_hAceCap = nullptr, g_hAceLrc = nullptr, g_hAceTitle = nullptr;

static int aceEditRight() {   // right edge for the EDIT children (maximize-aware)
    int rw = S(456);
    if (g_aceMaximized && g.hAce && IsWindow(g.hAce)) {
        RECT wr; GetWindowRect(g.hAce, &wr);
        rw = (wr.right - wr.left) - S(14);
    }
    return rw;
}
// ---------------- V3 layout: proper ltx-strata-style 2-column interface ----------------
// Left column = creation (title / prompt / lyrics / model+options / GENERATE),
// right column = results (NOW / queue of takes / console + engine settings).
// Flex heights so it always fits the large V3 window at any UiScale.
struct AceRectsV3 {
    RECT v2Btn, xMax, xClose, zOut, zLbl, zIn;
    RECT engPy, engCpp, setupBtn;
    RECT titleCard, promptCard, lyricCard, modelCard, genBtn;
    RECT titleEdit, promptEdit, lyricEdit;
    RECT tierFast, tierQual, think, instr, durBtn, offBtn, remixBtn, remixClr;
    RECT resultCard, queueCard, consoleCard, nowBar;
    RECT ramCache, freeIdle, orch;
    RECT row[6], rowAdd[6], rowPlay[6], rowLyr[6], rowPrm[6], rowSng[6], rowLtx[6];
    RECT wizTitle, wizPyLbl, wizPyPath, wizFolder, wizFast, wizQual;
    RECT wizOnnxLbl, wizOnnxPath, wizLocOnnx, wizDlOnnx, wizCompute;
    RECT wizStatus, wizNote, wizProg, wizCancel;
};
static void aceRectsV3(AceRectsV3& R) {
    RECT cr; GetClientRect(g.hAce, &cr);
    int cw = cr.right, ch = cr.bottom;
    int M = S3(14), TB = S3(48), GAP = S3(10), LW = S3(420);
    if (LW * 2 + M * 3 > cw) LW = (cw - M * 3) / 2;          // narrow screens: shrink left col
    // topbar window buttons (right-aligned)
    int bx = cw - M;
    R.xClose = { bx - S3(34), S3(9), bx, S3(39) };            bx -= S3(34) + S3(6);
    R.xMax   = { bx - S3(34), S3(9), bx, S3(39) };            bx -= S3(34) + S3(6);
    R.v2Btn  = { bx - S3(46), S3(9), bx, S3(39) };            bx -= S3(46) + S3(10);
    R.setupBtn = { bx - S3(64), S3(11), bx, S3(37) };         bx -= S3(64) + S3(8);
    R.engCpp = { bx - S3(46), S3(11), bx, S3(37) };           bx -= S3(46) + S3(6);
    R.engPy  = { bx - S3(40), S3(11), bx, S3(37) };           bx -= S3(40) + S3(12);
    R.zIn    = { bx - S3(30), S3(11), bx, S3(37) };            bx -= S3(30) + S3(6);
    R.zLbl   = { bx - S3(48), S3(11), bx, S3(37) };            bx -= S3(48) + S3(8);
    R.zOut   = { bx - S3(30), S3(11), bx, S3(37) };
    // left column
    int lx = M, lw = LW, ltop = TB + GAP, lbot = ch - M;
    int genH = S3(50), titleH = S3(44), modelH = S3(168);
    R.genBtn     = { lx, lbot - genH, lx + lw, lbot };
    R.titleCard  = { lx, ltop, lx + lw, ltop + titleH };
    R.modelCard  = { lx, R.genBtn.top - GAP - modelH, lx + lw, R.genBtn.top - GAP };
    int midTop = R.titleCard.bottom + GAP, midBot = R.modelCard.top - GAP;
    int midH = midBot - midTop; if (midH < S3(80)) midH = S3(80);
    int promptH = midH * 46 / 100;
    R.promptCard = { lx, midTop, lx + lw, midTop + promptH };
    R.lyricCard  = { lx, R.promptCard.bottom + GAP, lx + lw, midBot };
    // EDIT wells (inside cards, under their labels)
    R.titleEdit  = { R.titleCard.left + S3(12),  R.titleCard.top + S3(22),  R.titleCard.right - S3(12),  R.titleCard.bottom - S3(8) };
    R.promptEdit = { R.promptCard.left + S3(12), R.promptCard.top + S3(22), R.promptCard.right - S3(12), R.promptCard.bottom - S3(8) };
    R.lyricEdit  = { R.lyricCard.left + S3(12),  R.lyricCard.top + S3(22),  R.lyricCard.right - S3(12),  R.lyricCard.bottom - S3(8) };
    // model card internals: label / tier row / option checkboxes / dur-off-remix row
    int mx = R.modelCard.left + S3(12), mw = lw - S3(24), my = R.modelCard.top + S3(24);
    int tierH = S3(38);
    R.tierFast = { mx, my, mx + (mw - S3(8)) / 2, my + tierH };
    R.tierQual = { R.tierFast.right + S3(8), my, mx + mw, my + tierH };
    my += tierH + S3(9);
    int chkH = S3(25), chkW = (mw - S3(8)) / 2;
    R.think = { mx, my, mx + chkW, my + chkH };
    R.instr = { R.think.right + S3(8), my, mx + mw, my + chkH };
    my += chkH + S3(9);
    int obH = S3(28), obW = (mw - S3(16)) / 3;
    R.durBtn  = { mx, my, mx + obW, my + obH };
    R.offBtn  = { R.durBtn.right + S3(8), my, R.durBtn.right + S3(8) + obW, my + obH };
    R.remixBtn = { R.offBtn.right + S3(8), my, mx + mw, my + obH };
    R.remixClr = R.remixBtn;
    // right column
    int rx = lx + lw + GAP, rw = cw - rx - M, rtop = TB + GAP, rbot = ch - M;
    int resH = S3(104), conH = S3(118);
    R.resultCard  = { rx, rtop, rx + rw, rtop + resH };
    R.consoleCard = { rx, rbot - conH, rx + rw, rbot };
    R.queueCard   = { rx, R.resultCard.bottom + GAP, rx + rw, R.consoleCard.top - GAP };
    R.nowBar = { R.resultCard.left + S3(14), R.resultCard.top + S3(36), R.resultCard.right - S3(14), R.resultCard.bottom - S3(12) };
    // console card: engine settings pills along the bottom, log line above
    int cy = R.consoleCard.bottom - S3(10) - S3(26);
    int cw3 = (rw - S3(28) - S3(8) * 2) / 3;
    R.ramCache = { R.consoleCard.left + S3(14), cy, R.consoleCard.left + S3(14) + cw3, cy + S3(26) };
    R.freeIdle = { R.ramCache.right + S3(8), cy, R.ramCache.right + S3(8) + cw3, cy + S3(26) };
    R.orch     = { R.freeIdle.right + S3(8), cy, R.consoleCard.right - S3(14), cy + S3(26) };
    // queue rows: text + 5 action pills
    int qy = R.queueCard.top + S3(32), rowH = S3(30), actW = S3(38), agap = S3(5);
    int textW = rw - S3(24) - (actW * 6 + agap * 6);
    if (textW < S3(120)) textW = S3(120);
    for (int i = 0; i < 6; i++) {
        R.row[i]     = { R.queueCard.left + S3(12), qy, R.queueCard.left + S3(12) + textW, qy + rowH };
        int ax = R.row[i].right + S3(6);
        R.rowAdd[i]  = { ax, qy, ax + actW, qy + rowH }; ax += actW + agap;
        R.rowPlay[i] = { ax, qy, ax + actW, qy + rowH }; ax += actW + agap;
        R.rowLyr[i]  = { ax, qy, ax + actW, qy + rowH }; ax += actW + agap;
        R.rowPrm[i]  = { ax, qy, ax + actW, qy + rowH }; ax += actW + agap;
        R.rowSng[i]  = { ax, qy, ax + actW, qy + rowH }; ax += actW + agap;
        R.rowLtx[i]  = { ax, qy, ax + actW, qy + rowH };
        qy += rowH + S3(5);
    }
    // model-setup overlay: panel below the drag strip, two engine sections
    // + status/progress, cancel pinned bottom-right (S3-scaled)
    {
        RECT panel = { S3(8), S3(46), cw - S3(8), ch - S3(8) };
        int wx = panel.left + S3(22), ww = (panel.right - panel.left) - S3(44);
        int wy = panel.top + S3(16);
        int bw = S3(148), bh = S3(26), bgap = S3(10);
        R.wizTitle    = { wx, wy, wx + S3(320), wy + S3(26) };  wy += S3(40);
        R.wizPyLbl    = { wx, wy, wx + ww, wy + S3(15) };       wy += S3(19);
        R.wizPyPath   = { wx, wy, wx + ww - S3(3 * (bw + bgap)), wy + S3(15) }; wy += S3(19);
        R.wizFolder   = { wx, wy, wx + bw, wy + bh };
        R.wizFast     = { wx + bw + bgap, wy, wx + 2 * bw + bgap, wy + bh };
        R.wizQual     = { wx + 2 * (bw + bgap), wy, wx + 3 * bw + 2 * bgap, wy + bh };
        wy += bh + S3(16);
        R.wizOnnxLbl  = { wx, wy, wx + ww, wy + S3(15) };       wy += S3(19);
        R.wizOnnxPath = { wx, wy, wx + ww - S3(3 * (bw + bgap)), wy + S3(15) }; wy += S3(19);
        R.wizLocOnnx  = { wx, wy, wx + bw, wy + bh };
        R.wizDlOnnx   = { wx + bw + bgap, wy, wx + 2 * bw + bgap, wy + bh };
        R.wizCompute  = { wx + 2 * (bw + bgap), wy, wx + 3 * bw + 2 * bgap, wy + bh };
        wy += bh + S3(14);
        R.wizStatus   = { wx, wy, wx + ww, wy + S3(15) };       wy += S3(17);
        R.wizNote     = { wx, wy, wx + ww, wy + S3(15) };       wy += S3(19);
        R.wizProg     = { wx, wy, wx + ww, wy + S3(9) };
        R.wizCancel   = { panel.right - S3(22) - S3(120), panel.bottom - S3(14) - S3(26),
                          panel.right - S3(22), panel.bottom - S3(14) };
    }
}
static int aceHitAtV3(const POINT& pt) {
    AceRectsV3 R; aceRectsV3(R);
    if (PtInRect(&R.xClose, pt)) return AH_XCLOSE;
    if (PtInRect(&R.xMax, pt))   return AH_MAX;
    if (PtInRect(&R.v2Btn, pt))  return AH_UITOGL;
    if (PtInRect(&R.zIn, pt))    return AH_V3ZIN;
    if (PtInRect(&R.zOut, pt))   return AH_V3ZOUT;
    if (PtInRect(&R.setupBtn, pt)) return AH_SETUP;
    if (PtInRect(&R.engPy, pt))  return AH_ENGPY;
    if (PtInRect(&R.engCpp, pt)) return AH_ENGCPP;
    DlSnap ds = dlSnapshot();
    if (ds.active || g_aceMissing || g_aceWizForced) {   // overlay: header stays live, rest is swallowed
        if (PtInRect(&R.wizFolder, pt))  return AH_WFOLDER;
        if (PtInRect(&R.wizFast, pt))    return AH_WFAST;
        if (PtInRect(&R.wizQual, pt))    return AH_WQUAL;
        if (PtInRect(&R.wizLocOnnx, pt)) return AH_WLOC_ONNX;
        if (PtInRect(&R.wizDlOnnx, pt))  return AH_WDL_ONNX;
        if (PtInRect(&R.wizCompute, pt)) return AH_WCOMPUTE;
        if (PtInRect(&R.wizCancel, pt))  return AH_WCANCEL;
        return AH_NONE;
    }
    if (PtInRect(&R.tierFast, pt)) return AH_TF;
    if (PtInRect(&R.tierQual, pt)) return AH_TQ;
    if (PtInRect(&R.think, pt))  return AH_THINK;
    if (PtInRect(&R.instr, pt))  return AH_INSTR;
    if (PtInRect(&R.durBtn, pt)) return AH_DUR;
    if (PtInRect(&R.offBtn, pt)) return AH_OFF;
    if (!g_aceRemixSrc.empty() && PtInRect(&R.remixClr, pt)) return AH_REMIX_CLR;
    if (PtInRect(&R.remixBtn, pt)) return AH_REMIX;
    if (PtInRect(&R.genBtn, pt))  return AH_GEN;
    if (PtInRect(&R.ramCache, pt)) return AH_RAMCACHE;
    if (PtInRect(&R.freeIdle, pt)) return AH_FREEIDLE;
    if (PtInRect(&R.orch, pt))    return AH_ORCH;
    for (int i = 0; i < 6; i++) {
        if (PtInRect(&R.row[i], pt))     return AH_ROW0 + i;
        if (PtInRect(&R.rowAdd[i], pt))  return AH_ADD0 + i;
        if (PtInRect(&R.rowPlay[i], pt)) return AH_PLAY0 + i;
        if (PtInRect(&R.rowLyr[i], pt))  return AH_LYR0 + i;
        if (PtInRect(&R.rowPrm[i], pt))  return AH_PRM0 + i;
        if (PtInRect(&R.rowSng[i], pt))  return AH_SNG0 + i;
        if (g_ltxOk && PtInRect(&R.rowLtx[i], pt)) return AH_LTX0 + i;
    }
    return AH_NONE;
}
static int aceHitAt(const POINT& pt, const AceRects& R);  // fwd (V1/V2 hit-test defined below)
static int aceHitAtMode(const POINT& pt) {
    if (g_aceUiMode == 2) return aceHitAtV3(pt);
    AceRects R; aceRects(R); return aceHitAt(pt, R);
}

static void acePlaceEdits() {
    if (g_aceUiMode == 2) {
        AceRectsV3 R3; aceRectsV3(R3);
        if (g_hAceTitle) MoveWindow(g_hAceTitle, R3.titleEdit.left, R3.titleEdit.top, R3.titleEdit.right - R3.titleEdit.left, R3.titleEdit.bottom - R3.titleEdit.top, TRUE);
        if (g_hAceCap)   MoveWindow(g_hAceCap,   R3.promptEdit.left, R3.promptEdit.top, R3.promptEdit.right - R3.promptEdit.left, R3.promptEdit.bottom - R3.promptEdit.top, TRUE);
        if (g_hAceLrc)   MoveWindow(g_hAceLrc,   R3.lyricEdit.left, R3.lyricEdit.top, R3.lyricEdit.right - R3.lyricEdit.left, R3.lyricEdit.bottom - R3.lyricEdit.top, TRUE);
        return;
    }
    int rw = aceEditRight();
    if (g_hAceTitle) MoveWindow(g_hAceTitle, S(8), S(40), rw - S(8), S(14), TRUE);
    if (g_hAceCap) MoveWindow(g_hAceCap, S(8), S(120), rw - S(8), S(40), TRUE);
    if (g_hAceLrc) MoveWindow(g_hAceLrc, S(8), S(176), rw - S(8), S(46), TRUE);
}

// EDIT children composite OVER the parent paint — hide them while the modal
// setup overlay is up, or the overlay renders as broken/empty boxes.
static bool g_aceChromeOverlay = false;
static void aceUpdateChrome(HWND hwnd) {
    DlSnap ds = dlSnapshot();
    bool overlay = ds.active || g_aceMissing || g_aceWizForced;
    if (overlay == g_aceChromeOverlay) return;
    g_aceChromeOverlay = overlay;
    if (g_hAceTitle) ShowWindow(g_hAceTitle, overlay ? SW_HIDE : SW_SHOW);
    if (g_hAceCap) ShowWindow(g_hAceCap, overlay ? SW_HIDE : SW_SHOW);
    if (g_hAceLrc) ShowWindow(g_hAceLrc, overlay ? SW_HIDE : SW_SHOW);
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

// hover tooltips for every studio control
static const wchar_t* aceTipFor(int h) {
    switch (h) {
    case AH_TF:     return L"FAST tier: acestep-v15-turbo 2B DiT - quick drafts (~11 s for 12 s of audio on a 3060)";
    case AH_TQ:     return L"QUALITY tier: acestep-v15-xl-turbo 4B DiT - richer audio; needs the ~19 GB XL models (SETUP > DOWNLOAD QUALITY)";
    case AH_THINK:  return L"THINKING: run the 5 Hz language model first - better song structure and vocals, but slower. Off = DiT only";
    case AH_INSTR:  return L"INSTRUMENTAL: generate without vocals";
    case AH_DUR:    return L"DUR: length of the clip - AUTO lets the model choose; 15-300 = seconds";
    case AH_OFF:    return L"OFFLOAD: move model parts between VRAM and RAM - AUTO picks the right setting for your GPU";
    case AH_GEN:    return L"GENERATE: queue this prompt with the selected options (starts the worker on demand)";
    case AH_FOLDER: return L"FOLDER: where the ACE-Step models live";
    case AH_ENGPY:  return L"PY engine: generation runs in the Python worker (ace/worker.py)";
    case AH_ENGCPP: return L"C++ engine: generation runs inside MEQUAVAMP (native ONNX kernel - compute device GPU/CPU toggles under SETUP > COMPUTE; needs the onnx-internal-engine download)";
    case AH_SETUP:  return L"SETUP: model folder and downloads - the first-run wizard";
    case AH_QUEUE_TOGGLE: return g_aceQueueOpen
        ? L"HIDE DETAIL: collapse the queue + generated list (the NOW bar above still shows the current song)"
        : L"SHOW DETAIL: expand the full queue + generated-tracks list";
    case AH_XCLOSE: return L"Close the studio - reopen it with the ACE button on the player";
    case AH_MAX:    return L"MAXIMIZE / RESTORE: the studio is fixed-size - normal window or maximized (no drag-resizing)";
    case AH_UITOGL: return L"Toggle the studio look: V1 classic vampire deck  /  V2 fancy AI-generator UI";
    case AH_V3ZIN:  return L"Enlarge the V3 studio interface - fine decimal zoom (independent of the main UI scale)";
    case AH_V3ZOUT: return L"Shrink the V3 studio interface - fine decimal zoom (independent of the main UI scale)";
    case AH_REMIX:  return L"REMIX SOURCE: pick an audio file (or press SNG on a take) - the next GENERATE uses it as the base latent (cover, PY engine)";
    case AH_REMIX_CLR: return L"CLEAR REMIX SOURCE: the next GENERATE goes back to plain text2music";
    case AH_RAMCACHE: return L"RAM CACHE: keep the engine models resident in system RAM - reloads are instant (first load happens in the background)";
    case AH_FREEIDLE: return L"FREE ON IDLE: release model memory when the queue is empty - frees VRAM/RAM for ComfyUI, LLMs and video jobs; the next generation reloads (fast with RAM CACHE on)";
    case AH_ORCH: return L"ORCHESTRATOR: publish the job queue + model memory state (ace\\orchestrator.json and /api/orch) so ComfyUI, LLM tools and video jobs can coordinate GPU usage - hold the queue or free VRAM on demand";
    case AH_WFOLDER:return L"LOCATE: point at the folder holding the PY engine models - verifies what is present";
    case AH_WFAST:  return L"Download the fast set (~27 GB): turbo 2B DiT + LM 1.7B + VAE + text encoder";
    case AH_WQUAL:  return L"Download the quality set (~46 GB): adds the XL 4B DiT";
    case AH_WLOC_ONNX:return L"LOCATE: point at the folder holding the C++ engine ONNX models - verifies what is present";
    case AH_WDL_ONNX:return L"Download the C++ ONNX engine set (~14 GB) into the ONNX folder";
    case AH_WCOMPUTE: return L"COMPUTE DEVICE for the C++ engine: GPU (CUDA - default) or CPU. GPU jobs take the shared-card lock and fall back to CPU automatically when CUDA can't initialize";
    case AH_WCANCEL:return L"Cancel the running download, or close this panel";
    default: break;
    }
    if (h >= AH_ROW0 && h < AH_ADD0) return L"Select: shows the file / state of this job (double-click adds it to the playlist)";
    if (h >= AH_ADD0 && h < AH_PLAY0) return L"ADD: push this take into the playlist";
    if (h >= AH_PLAY0 && h < AH_PLAY0 + 6) return L"PLAY: play this take now";
    if (h >= AH_LYR0 && h < AH_PRM0) return L"REUSE LYRICS: copy this take's lyrics into the LYRICS box";
    if (h >= AH_PRM0 && h < AH_SNG0) return L"REUSE PROMPT: copy this take's prompt into the PROMPT box";
    if (h >= AH_SNG0 && h < AH_SNG0 + 6) return L"REUSE SONG: use this take as the REMIX SOURCE (base latent) for the next GENERATE";
    if (h >= AH_LTX0 && h < AH_LTX0 + 6) return L"SEND TO LTX-STRATA: load this track into ltx-strata's audio drive (staged - nothing renders yet; set prompt/images/knobs there and press Generate; uploads the file if ltx-strata is remote)";
    return nullptr;
}

// Tooltips live in their own topmost popup window: EDIT children composite
// OVER anything painted into the studio window, so an in-window bubble over
// the prompt/lyrics boxes would be invisible. Click-through + no-activate.
static HWND g_hTip = nullptr;
static const wchar_t* g_tipText = L"";

static LRESULT CALLBACK TipProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr;
        GetClientRect(hwnd, &cr);
        fillR(dc, cr, theme::LED_BG);
        FrameRect(dc, &cr, brushFor(theme::RED_DIM));
        SetBkMode(dc, TRANSPARENT);
        HFONT fo = (HFONT)SelectObject(dc, g.fTiny);
        SetTextColor(dc, theme::TEXT);
        RECT tr = { S(5), S(3), cr.right - S(5), cr.bottom - S(3) };
        DrawTextW(dc, g_tipText, -1, &tr, DT_NOPREFIX | DT_WORDBREAK | DT_LEFT | DT_TOP);
        SelectObject(dc, fo);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void aceTipHide();

static void aceTipShow(const POINT& clientPt, const wchar_t* text, HWND owner) {
    if (!text || !owner) { aceTipHide(); return; }
    if (!g_hTip) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = TipProc;
        wc.lpszClassName = L"MqvTip";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
        g_hTip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                                 L"MqvTip", L"", WS_POPUP,
                                 0, 0, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
        if (!g_hTip) return;
    }
    g_tipText = text;
    HDC dc = GetDC(owner);
    HFONT fo = (HFONT)SelectObject(dc, g.fTiny);
    RECT m = { 0, 0, S(430), 0 };
    DrawTextW(dc, text, -1, &m, DT_CALCRECT | DT_WORDBREAK);
    int tw = (m.right - m.left) + S(10);
    int th = (m.bottom - m.top) + S(8);
    SelectObject(dc, fo);
    ReleaseDC(owner, dc);
    POINT sp = clientPt;
    ClientToScreen(owner, &sp);
    RECT wr;
    GetWindowRect(owner, &wr);
    int x = sp.x + S(14);
    int y = sp.y + S(18);
    if (x + tw > wr.right - S(2)) x = wr.right - S(2) - tw;
    if (x < wr.left + S(2)) x = wr.left + S(2);
    if (y + th > wr.bottom - S(2)) y = sp.y - th - S(10);
    if (y < wr.top + S(2)) y = wr.top + S(2);
    SetWindowPos(g_hTip, HWND_TOPMOST, x, y, tw, th, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void aceTipHide() {
    if (g_hTip) ShowWindow(g_hTip, SW_HIDE);
}

static void aceBtn(HDC dc, const RECT& rrIn, const wchar_t* label, bool hov, bool prs,
                   bool active, HFONT f, COLORREF txt) {
    RECT rr = rrIn;
    COLORREF bg = prs ? theme::RED_DIM : (active ? theme::RED : (hov ? theme::PANEL2 : theme::PANEL));
    fillR(dc, rr, bg);
    FrameRect(dc, &rr, brushFor((active || hov || prs) ? theme::RED_HI : theme::RED_DIM));
    SetBkMode(dc, TRANSPARENT);
    HFONT fo = (HFONT)SelectObject(dc, f);
    SetTextColor(dc, txt);
    DrawTextW(dc, label, -1, &rr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    SelectObject(dc, fo);
}

static void aceCheck(HDC dc, const RECT& r, const wchar_t* label, bool on) {
    RECT box = { r.left, r.top + (S(14) - S(10)) / 2, r.left + S(10), r.top + (S(14) + S(10)) / 2 };
    fillR(dc, box, on ? theme::RED : theme::LED_BG);
    FrameRect(dc, &box, brushFor(theme::RED_DIM));
    if (on) {
        HPEN pen = CreatePen(PS_SOLID, 2, theme::EMBER);
        HPEN op = (HPEN)SelectObject(dc, pen);
        MoveToEx(dc, box.left + 2, box.top + (box.bottom - box.top) / 2, nullptr);
        LineTo(dc, box.left + (box.right - box.left) / 2 - 1, box.bottom - 3);
        LineTo(dc, box.right - 2, box.top + 2);
        SelectObject(dc, op);
        DeleteObject(pen);
    }
    SetBkMode(dc, TRANSPARENT);
    HFONT fo = (HFONT)SelectObject(dc, g.fSmall);
    SetTextColor(dc, theme::TEXT);
    RECT tr = { box.right + S(6), r.top, r.right, r.bottom };
    DrawTextW(dc, label, -1, &tr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    SelectObject(dc, fo);
}

static void aceNote(const std::string& msg) {
    g_aceNote = u8tow(msg.c_str());
    g_aceNoteUntil = GetTickCount() + 6000;
    if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
}

// Derive a safe, non-clobbering output path from a user title: strip illegal
// filename chars, then append _1, _2, ... until the name is free in the outputs
// dir, so a title that already exists never overwrites an earlier take.
static std::wstring uniqueOutPath(const std::wstring& titleIn) {
    auto bad = [](wchar_t c) {
        return c == (wchar_t)92 || c == (wchar_t)47 || c == (wchar_t)58 || c == (wchar_t)42 ||
               c == (wchar_t)63 || c == (wchar_t)34 || c == (wchar_t)60 || c == (wchar_t)62 ||
               c == (wchar_t)124;
    };
    std::wstring clean;
    for (wchar_t c : titleIn) clean += bad(c) ? L'_' : c;
    while (!clean.empty() && (clean.front() == L' ' || clean.front() == (wchar_t)9)) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == (wchar_t)9)) clean.pop_back();
    if (clean.empty()) clean = L"track";
    if (clean.size() > 80) clean.resize(80);
    std::wstring sep(1, (wchar_t)92);
    std::wstring dir = ace::dirOut();
    std::wstring cand = dir + sep + clean + L".wav";
    for (int n = 1; GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES && n < 10000; ++n)
        cand = dir + sep + clean + L"_" + std::to_wstring(n) + L".wav";
    return cand;
}

static void aceGenerate() {
    wchar_t cap[1200], lrc[4200], ttl[256];
    GetWindowTextW(g_hAceCap, cap, 1200);
    GetWindowTextW(g_hAceLrc, lrc, 4200);
    if (g_hAceTitle) GetWindowTextW(g_hAceTitle, ttl, 256);
    std::string caption = wtou8(cap), lyrics = wtou8(lrc);
    std::wstring title = ttl;
    if (caption.empty() && lyrics.empty() && !g_aceInstr && g_aceRemixSrc.empty()) {
        aceNote("need a prompt, lyrics, INSTRUMENTAL, or a REMIX source");
        return;
    }
    auto job = mj::obj();
    if (!title.empty()) job->set("title", mj::string(wtou8(title.c_str())));
    if (!caption.empty()) job->set("caption", mj::string(caption));
    if (!lyrics.empty()) job->set("lyrics", mj::string(lyrics));
    if (g_aceInstr) job->set("instrumental", mj::boolean(true));
    if (!g_aceRemixSrc.empty()) {
        job->set("src_audio", mj::string(wtou8(g_aceRemixSrc.c_str())));
        job->set("task_type", mj::string("cover"));
        job->set("audio_cover_strength", mj::number(0.5));
    }
    job->set("tier", mj::string(g_aceTier ? "quality" : "fast"));
    job->set("thinking", mj::boolean(g_aceThink));
    job->set("offload", mj::string(wtou8(ACE_OFFS[g_aceOffIdx])));
    if (g_aceDurIdx > 0) {
        double d = 0;
        if (swscanf(ACE_DURS[g_aceDurIdx], L"%lf", &d) == 1 && d > 0)
            job->set("duration", mj::number(d));
    }
    // Instrumental / lyrics-free generation needs the LM for musical
    // structure — the C++ kernel is DiT-only (no LM glue yet), so route those
    // to the PY engine automatically instead of refusing.
    bool needsLm = g_aceInstr || lyrics.empty() || !g_aceRemixSrc.empty();
    if (g_aceEngine == 1 && !needsLm) {
        if (!acecpp::available()) {
            aceNote("internal C++ engine: kernel not in this build yet "
                    "(switch to PY, or wait for the ONNX backend)");
            return;
        }
        std::wstring outPath, idb;
        if (!title.empty()) {
            outPath = uniqueOutPath(title);              // name the track, _N dedup
            size_t sl = outPath.find_last_of(L"\\/");
            idb = (sl == std::wstring::npos) ? outPath : outPath.substr(sl + 1);
        } else {
            SYSTEMTIME st;
            GetLocalTime(&st);
            wchar_t b[64];
            swprintf(b, 64, L"cpp%02d%02d%02d-%lu", st.wHour, st.wMinute, st.wSecond,
                     (unsigned long)GetTickCount());
            idb = b;
            outPath = ace::dirOut() + L"\\" + idb + L".wav";
        }
        std::string cerr;
        if (!acecpp::queueGenerate(job, outPath, &cerr)) { aceNote("internal: " + cerr); return; }
        aceNote(wtou8((std::wstring(L"internal engine: queued ") + idb).c_str()));
        InvalidateRect(g.hAce, nullptr, FALSE);
        return;
    }
    if (g_aceEngine == 1 && needsLm)
        aceNote("instrumental / no lyrics / remix -> PY engine (C++ kernel is DiT-only)");
    if (g_aceTier == 1 && aceQualitySetMissing()) {
        aceNote("quality models missing — press SETUP to download them");
        return;
    }
    std::string err;
    if (!ace::startWorker(&err)) { aceNote("worker: " + err); return; }
    std::string id = ace::queueJob(job);
    if (id.empty()) { aceNote("queue write failed"); return; }
    aceNote("queued " + id);
    g_aceSt = ace::readStatus();
    InvalidateRect(g.hAce, nullptr, FALSE);
}

// ===================== ltx-strata bridge =====================
// Send a generated track to ltx-strata (default port 8791) as the source-audio
// driver for a FULL music-video generation. Local ltx-strata -> hand it the file
// path directly; remote -> upload the audio first, then generate from the path
// it returns. A background thread probes GET /api/status every 5 s (g_ltxOk).
static bool ltxHttp(const std::wstring& method, const std::wstring& path,
                    const std::string& body, std::string& resp, int timeoutMs) {
    resp.clear();
    HINTERNET ses = WinHttpOpen(L"MEQUAVAMP/2.2", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return false;
    WinHttpSetTimeouts(ses, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET conn = WinHttpConnect(ses, g_ltxHost.c_str(), (INTERNET_PORT)g_ltxPort, 0);
    if (!conn) { WinHttpCloseHandle(ses); return false; }
    HINTERNET req = WinHttpOpenRequest(conn, method.c_str(), path.c_str(), nullptr,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!req) { WinHttpCloseHandle(conn); WinHttpCloseHandle(ses); return false; }
    BOOL sent;
    if (body.empty())
        sent = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    else
        sent = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                  (VOID*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0);
    if (sent && WinHttpReceiveResponse(req, nullptr)) {
        DWORD avail = 0; char buf[8192];
        while (WinHttpQueryDataAvailable(req, &avail) && avail) {
            DWORD rd = avail < (DWORD)sizeof(buf) ? avail : (DWORD)sizeof(buf), got = 0;
            if (!WinHttpReadData(req, buf, rd, &got) || !got) break;
            resp.append(buf, got);
        }
    }
    WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(ses);
    return !resp.empty();
}
static std::string b64enc(const std::string& in) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; o.reserve(((in.size() + 2) / 3) * 4);
    size_t i = 0, n = in.size();
    while (i + 3 <= n) {
        unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
        o += T[(v >> 18) & 63]; o += T[(v >> 12) & 63]; o += T[(v >> 6) & 63]; o += T[v & 63];
        i += 3;
    }
    size_t rem = n - i;
    if (rem == 1) { unsigned v = (unsigned char)in[i] << 16;
        o += T[(v >> 18) & 63]; o += T[(v >> 12) & 63]; o += "=="; }
    else if (rem == 2) { unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8;
        o += T[(v >> 18) & 63]; o += T[(v >> 12) & 63]; o += T[(v >> 6) & 63]; o += '='; }
    return o;
}
static bool ltxProbeNow() { std::string resp; return ltxHttp(L"GET", L"/api/status", "", resp, 900); }
static DWORD WINAPI ltxProbeThread(LPVOID) {
    while (true) { InterlockedExchange(&g_ltxOk, ltxProbeNow() ? 1 : 0); Sleep(5000); }
}
// --- ltx-strata transport: get a track's audio to ltx-strata and hand back a
// --- path ltx-strata can use. Local -> the file's own path (no copy). Remote ->
// --- upload the file, return its server-side path. Shared by EVERY ltx action
// --- (auto-generate today, the staging pipeline next) so transport lives once.
static bool ltxIsLocal() {
    std::wstring h = g_ltxHost;
    return h == L"127.0.0.1" || h == L"localhost" || h == L"::1";
}
static bool ltxDeliverAudio(const std::wstring& file, std::string& outPath, std::string& err) {
    if (ltxIsLocal()) { outPath = wtou8(file.c_str()); return true; }
    std::string bytes;
    if (!readTextFileW(file, bytes) || bytes.empty()) { err = "cannot read the audio file"; return false; }
    std::wstring fnFull = baseNameNoExt(file.c_str()) + extOf(file.c_str());
    std::string upBody = "name:" + wtou8(fnFull.c_str()) + "\ndata:" + b64enc(bytes) + "\n";
    std::string resp;
    aceNote("uploading to ltx-strata (" + std::to_string((long)(bytes.size() / 1024)) + " KB)...");
    if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
    if (!ltxHttp(L"POST", L"/api/upload", upBody, resp, 60000)) { err = "upload failed"; return false; }
    mj::Ptr v; std::string e;
    if (!mj::parse(resp, v, e) || !v || !v->isObj() || !v->getB("ok", false)) {
        err = "upload rejected: " + ((v && v->isObj()) ? v->getS("error") : resp);
        if (err.size() > 120) err = err.substr(0, 117) + "...";
        return false;
    }
    outPath = v->getS("path");
    if (outPath.empty()) { err = "upload returned no path"; return false; }
    return true;
}
static void aceTakeSendToLtx(int row) {
    if (row < 0 || row >= (int)g_aceJobs.size()) return;
    const AceJobRow& r = g_aceJobs[row];
    if (!r.playable || r.file.empty()) { aceNote("LTX: that row has no audio file"); return; }
    if (!ltxProbeNow()) { InterlockedExchange(&g_ltxOk, 0);
        aceNote("ltx-strata not reachable at " + wtou8(g_ltxHost.c_str()) + ":" + std::to_string(g_ltxPort)); return; }
    InterlockedExchange(&g_ltxOk, 1);
    // Transport: file -> a path ltx-strata can use (local path, or uploaded path).
    std::string audioPath, derr;
    if (!ltxDeliverAudio(r.file, audioPath, derr)) { aceNote("LTX: " + derr); return; }
    // ============================== ACTION ==============================
    // STAGING: hand the delivered audio path to /api/audio-import — ltx-strata
    // loads it into its UI audio drive WITHOUT auto-running. The user sets
    // prompt/images/knobs there and presses Generate themselves.
    std::string impBody = "path:" + audioPath + "\n";
    std::string resp;
    if (!ltxHttp(L"POST", L"/api/audio-import", impBody, resp, 20000)) {
        aceNote("LTX: audio-import request failed"); return;
    }
    mj::Ptr v; std::string e;
    if (mj::parse(resp, v, e) && v && v->isObj() && v->getB("ok", false)) {
        aceNote("-> ltx-strata: audio loaded into the UI audio drive — set prompt/images there and press Generate");
    } else {
        std::string err = (v && v->isObj()) ? v->getS("error") : resp;
        if (err.size() > 120) err = err.substr(0, 117) + "...";
        aceNote("ltx-strata: " + err);
    }
}

static void aceTakeAdd(int row, bool play) {
    // rows are the merged JOBS view; only done rows carry a playable file
    if (row < 0 || row >= (int)g_aceJobs.size()) return;
    const AceJobRow& r = g_aceJobs[row];
    if (!r.playable || r.file.empty()) return;
    std::vector<std::wstring> paths;
    paths.push_back(r.file);
    int first = plAddFiles(paths);
    updateListCaption();
    if (play && first >= 0) playIndex(first);
    else if (!play) aceNote("added to playlist");
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

// PLAY = preview WITHOUT adding to the playlist (that is what ADD is for).
static void aceTakePlay(int row) {
    if (row < 0 || row >= (int)g_aceJobs.size()) return;
    const AceJobRow& r = g_aceJobs[row];
    if (!r.playable || r.file.empty()) return;
    // already in the playlist? play it from there, keeping the selection in sync
    for (int i = 0; i < (int)g.pl.size(); i++) {
        if (_wcsicmp(g.pl[i].path.c_str(), r.file.c_str()) == 0) {
            g.sel = i;
            playIndex(i);
            InvalidateRect(g.hPlayer, nullptr, FALSE);
            if (g.listVisible && g.hList) InvalidateRect(g.hList, nullptr, FALSE);
            return;
        }
    }
    // not in the playlist: one-shot preview straight through the engine
    if (!g.engine.ready()) { setErrMsg(L"no audio device"); return; }
    if (g.engine.loadAndPlay(r.file, 0.0)) {
        g.cur = -1;   // a preview, not a playlist track
        setCaptionForTrack();
        aceNote("previewing (not added): " + wtou8(baseNameNoExt(r.file.c_str()).c_str()));
        InvalidateRect(g.hPlayer, nullptr, FALSE);
    } else {
        setErrMsg(L"cannot play: " + baseNameNoExt(r.file.c_str()));
    }
}

// Playlist right-click: use the selected track as the remix base latent
// (same as the studio's SNG button). The next GENERATE covers it (PY engine).
static void aceUseAsLatentBase() {
    if (g.sel < 0 || g.sel >= (int)g.pl.size()) { setErrMsg(L"select a track first"); return; }
    g_aceRemixSrc = g.pl[g.sel].path;
    setErrMsg(L"latent base: " + baseNameNoExt(g_aceRemixSrc) + L"  -  open AceStep Studio, GENERATE to remix");
    if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
}

// Generic folder browse — returns the picked path (empty on cancel/fail).
static std::wstring aceBrowseFolder(HWND owner, const wchar_t* title, const std::wstring& current) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOpenDialog, (LPVOID*)&dlg)))
        return L"";
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS);
    if (title) dlg->SetTitle(title);
    IShellItem* si = nullptr;
    if (!current.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_IShellItem, (LPVOID*)&si))) {
        dlg->SetFolder(si);
        si->Release();
    }
    std::wstring result;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* res = nullptr;
        if (SUCCEEDED(dlg->GetResult(&res))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                result = path;
                CoTaskMemFree(path);
            }
            res->Release();
        }
    }
    dlg->Release();
    return result;
}

// "What's in this folder" reports for the setup overlay.
static std::wstring acePyModelsReport() {
    int found = 0, total = 0;
    std::wstring missing;
    for (auto& c : dl::fastSet()) {
        total++;
        if (dl::componentPresent(ace::dirModels(), c.name)) found++;
        else { if (!missing.empty()) missing += L", "; missing += c.name; }
    }
    if (found == total) return L"all present";
    return std::to_wstring(found) + L"/" + std::to_wstring(total) + L" - missing " + missing;
}
// LOCATE / set the PY models folder (browse -> set -> verify -> report).
static void acePickModelsDir() {
    std::wstring picked = aceBrowseFolder(g.hAce, L"Locate the ACE-Step models folder (PY engine)",
                                          ace::dirModels());
    if (picked.empty()) { InvalidateRect(g.hAce, nullptr, FALSE); return; }
    ace::setDirs(std::wstring(), picked, std::wstring());
    iniSetStr(L"AceModels", picked);
    ace::stopWorker();   // next generate loads from the new folder
    g_aceMissing = aceFastSetMissing();
    aceNote("PY models -> " + wtou8(picked) + " (" + wtou8(acePyModelsReport()) + ")");
    InvalidateRect(g.hAce, nullptr, FALSE);
}

// LOCATE / set the C++ engine's ONNX folder (browse -> set -> verify -> report).
static void acePickOnnxDir() {
    std::wstring picked = aceBrowseFolder(g.hAce, L"Locate the ONNX models folder (C++ engine)",
                                          acecpp::onnxDirPath());
    if (picked.empty()) { InvalidateRect(g.hAce, nullptr, FALSE); return; }
    acecpp::setOnnxDir(picked);
    acecpp::releaseNow();  // drop sessions loaded from the old folder
    std::wstring why;
    bool ready = acecpp::onnxReady(&why);
    aceNote("ONNX models -> " + wtou8(picked) + " (" + wtou8(ready ? L"C++ engine ready" : why) + ")");
    InvalidateRect(g.hAce, nullptr, FALSE);
}

// Download the C++ (ONNX) engine set into the onnx folder.
static void aceWizOnnx() {
    std::vector<dl::Component> set(dl::onnxSet());
    if (aceStartDownload(set, L"C++ ONNX engine"))
        aceNote("downloading C++ ONNX engine (~14 GB) to " + wtou8(acecpp::onnxDirPath()) + "...");
    else aceNote("download already running");
}

// Toggle the C++ engine's compute device (GPU default / CPU) - the SETUP
// overlay button, the agent (cppgpu) and the ini all funnel through here.
static void aceToggleCompute() {
    g_cppGpu = g_cppGpu ? 0 : 1;
    acecpp::setGpu(g_cppGpu != 0);
    saveSettings();
    aceNote(g_cppGpu ? "C++ engine compute -> GPU (CUDA)"
                     : "C++ engine compute -> CPU");
    InvalidateRect(g.hAce, nullptr, FALSE);
}

static void aceWizFast() {
    std::vector<dl::Component> set(dl::fastSet());
    if (aceStartDownload(set, L"fast set")) aceNote("downloading fast set (~27 GB)...");
    else aceNote("download already running");
}
static void aceWizQuality() {
    std::vector<dl::Component> set(dl::fastSet());
    set.insert(set.end(), dl::qualityExtra().begin(), dl::qualityExtra().end());
    if (aceStartDownload(set, L"quality set")) aceNote("downloading quality set (~46 GB)...");
    else aceNote("download already running");
}

static int aceHitAt(const POINT& pt, const AceRects& R) {
    if (PtInRect(&R.xClose, pt)) return AH_XCLOSE;
    if (PtInRect(&R.xMax, pt)) return AH_MAX;
    if (PtInRect(&R.v2Btn, pt)) return AH_UITOGL;
    // the setup overlay swallows everything while it is up
    DlSnap ds = dlSnapshot();
    if (ds.active || g_aceMissing || g_aceWizForced) {
        if (PtInRect(&R.wizFolder, pt)) return AH_WFOLDER;
        if (PtInRect(&R.wizFast, pt)) return AH_WFAST;
        if (PtInRect(&R.wizQual, pt)) return AH_WQUAL;
        if (PtInRect(&R.wizLocOnnx, pt)) return AH_WLOC_ONNX;
        if (PtInRect(&R.wizDlOnnx, pt)) return AH_WDL_ONNX;
        if (PtInRect(&R.wizCompute, pt)) return AH_WCOMPUTE;
        if (PtInRect(&R.wizCancel, pt)) return AH_WCANCEL;
        return AH_NONE;
    }
    if (PtInRect(&R.tierFast, pt)) return AH_TF;
    if (PtInRect(&R.tierQual, pt)) return AH_TQ;
    if (PtInRect(&R.think, pt)) return AH_THINK;
    if (PtInRect(&R.instr, pt)) return AH_INSTR;
    if (PtInRect(&R.ramCache, pt)) return AH_RAMCACHE;
    if (PtInRect(&R.freeIdle, pt)) return AH_FREEIDLE;
    if (PtInRect(&R.orch, pt)) return AH_ORCH;
    if (PtInRect(&R.durBtn, pt)) return AH_DUR;
    if (PtInRect(&R.offBtn, pt)) return AH_OFF;
    if (PtInRect(&R.remixBtn, pt)) return AH_REMIX;
    if (!g_aceRemixSrc.empty() && PtInRect(&R.remixClr, pt)) return AH_REMIX_CLR;
    if (PtInRect(&R.gen, pt)) return AH_GEN;
    if (PtInRect(&R.folder, pt)) return AH_FOLDER;
    if (PtInRect(&R.engPy, pt)) return AH_ENGPY;
    if (PtInRect(&R.engCpp, pt)) return AH_ENGCPP;
    if (PtInRect(&R.setupBtn, pt)) return AH_SETUP;
    if (PtInRect(&R.nowArrow, pt)) return AH_QUEUE_TOGGLE;
    if (g_aceQueueOpen) {
        for (int i = 0; i < 6; i++) {
            if (PtInRect(&R.rowSng[i], pt)) return AH_SNG0 + i;
            if (PtInRect(&R.rowPrm[i], pt)) return AH_PRM0 + i;
            if (PtInRect(&R.rowLyr[i], pt)) return AH_LYR0 + i;
            if (PtInRect(&R.rowAdd[i], pt)) return AH_ADD0 + i;
            if (PtInRect(&R.rowPlay[i], pt)) return AH_PLAY0 + i;
        }
        for (int i = 0; i < 6; i++)
            if (PtInRect(&R.row[i], pt)) return AH_ROW0 + i;
    }
    return AH_NONE;
}

// Reuse actions on a done row: 0 = lyrics, 1 = prompt, 2 = song (remix source).
static void aceTakeReuse(int row, int what) {
    if (row < 0 || row >= (int)g_aceJobs.size()) return;
    const AceJobRow& r = g_aceJobs[row];
    if (!r.playable || r.file.empty()) return;
    std::wstring nm = baseNameNoExt(r.file.c_str());
    if (what == 0) {
        if (r.lyrics.empty()) { aceNote("no lyrics saved for this take (older take)"); return; }
        SetWindowTextW(g_hAceLrc, u8tow(r.lyrics.c_str()).c_str());
        aceNote("lyrics copied from " + wtou8(nm.c_str()));
    } else if (what == 1) {
        if (r.prompt.empty()) { aceNote("no prompt saved for this take (older take)"); return; }
        SetWindowTextW(g_hAceCap, u8tow(r.prompt.c_str()).c_str());
        aceNote("prompt copied from " + wtou8(nm.c_str()));
    } else {
        g_aceRemixSrc = r.file;
        aceNote("REMIX SOURCE: " + wtou8(nm.c_str()) + " - next GENERATE covers it (PY engine)");
    }
    InvalidateRect(g.hAce, nullptr, FALSE);
}

// Pick any audio file as the remix source (base latent for the next GENERATE).
static void acePickRemixSrc() {
    wchar_t file[1024] = L"";
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = g.hAce;
    ofn.lpstrFilter = L"Audio files\0*.wav;*.mp3;*.flac;*.ogg;*.m4a;*.aac\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) {
        g_aceRemixSrc = file;
        aceNote("REMIX SOURCE: " + wtou8(baseNameNoExt(g_aceRemixSrc).c_str()) +
                " - next GENERATE covers it (PY engine)");
        InvalidateRect(g.hAce, nullptr, FALSE);
    }
}

// Maximize / restore - the studio is fixed-size: normal window OR maximized.
static void aceSetMaximized(bool max);   // fwd (aceApplyModeSize uses it)
// V3 window sizing: a proper large interface, not the tight 470px deck
static void aceV3Size(int& w, int& h) {
    // Content-driven: the V3 layout is designed around ~1080x720 at scale 1.0.
    // The window scales with g_aceV3Scale so content always fills it proportionally
    // (fixes "too small at 1x / too big at 2x" from the old screen-relative sizing).
    w = (int)(1080 * g_aceV3Scale + 0.5f);
    h = (int)(720 * g_aceV3Scale + 0.5f);
    MONITORINFO mi; mi.cbSize = sizeof(mi);
    int aw = 1280, ah = 860;
    if (g.hAce) {
        auto m = MonitorFromWindow(g.hAce, MONITOR_DEFAULTTONEAREST);
        if (m && GetMonitorInfoW(m, &mi)) { aw = mi.rcWork.right - mi.rcWork.left; ah = mi.rcWork.bottom - mi.rcWork.top; }
    }
    if (w > (int)(aw * 0.94)) w = (int)(aw * 0.94);
    if (h > (int)(ah * 0.94)) h = (int)(ah * 0.94);
    if (w < S3(760)) w = S3(760);
    if (h < S3(520)) h = S3(520);
}
static void aceApplyModeSize() {
    if (!g.hAce || !IsWindow(g.hAce)) return;
    if (g_aceMaximized) { aceSetMaximized(true); return; }
    int w, h, x, y;
    if (g_aceUiMode == 2) {
        aceV3Size(w, h);
        MONITORINFO mi; mi.cbSize = sizeof(mi);
        auto m = MonitorFromWindow(g.hAce, MONITOR_DEFAULTTONEAREST);
        if (m && GetMonitorInfoW(m, &mi)) {
            int aw = mi.rcWork.right - mi.rcWork.left, ah = mi.rcWork.bottom - mi.rcWork.top;
            x = mi.rcWork.left + (aw - w) / 2; y = mi.rcWork.top + (ah - h) / 2;
        } else { x = g.aceX; y = g.aceY; }
    } else { w = S(ACEW); h = S(aceH()); x = g.aceX; y = g.aceY; }
    SetWindowPos(g.hAce, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    g_aceNormalRect = { x, y, x + w, y + h };
    acePlaceEdits();
    InvalidateRect(g.hAce, nullptr, FALSE);
}

static void aceSetMaximized(bool max) {
    if (!g.hAce || !IsWindow(g.hAce)) return;
    RECT wr; GetWindowRect(g.hAce, &wr);
    if (max) {
        if ((g_aceNormalRect.right - g_aceNormalRect.left) < S(100)) g_aceNormalRect = wr;
        MONITORINFO mi; mi.cbSize = sizeof(mi);
        auto m = MonitorFromWindow(g.hAce, MONITOR_DEFAULTTONEAREST);
        if (m && GetMonitorInfoW(m, &mi))
            SetWindowPos(g.hAce, HWND_TOP, mi.rcWork.left, mi.rcWork.top,
                         mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        int nw, nh;
        if (g_aceUiMode == 2) aceV3Size(nw, nh); else { nw = S(ACEW); nh = S(aceH()); }
        RECT nr = g_aceNormalRect;
        if ((nr.right - nr.left) < S(100) || (nr.bottom - nr.top) < S(100)) {
            nr.left = g.aceX; nr.top = g.aceY;
            nr.right = nr.left + nw; nr.bottom = nr.top + nh;
        }
        SetWindowPos(g.hAce, nullptr, nr.left, nr.top, nw, nh,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    g_aceMaximized = max;
    saveSettings();
    acePlaceEdits();
    dockFollowAll();
    InvalidateRect(g.hAce, nullptr, FALSE);
}

static void aceClick(int h) {
    switch (h) {
    case AH_TF:    g_aceTier = 0; saveSettings(); break;
    case AH_TQ:    g_aceTier = 1; saveSettings(); break;
    case AH_THINK: g_aceThink = !g_aceThink; saveSettings(); break;
    case AH_INSTR: g_aceInstr = !g_aceInstr; saveSettings(); break;
    case AH_DUR:   g_aceDurIdx = (g_aceDurIdx + 1) % 6; saveSettings(); break;
    case AH_OFF:   g_aceOffIdx = (g_aceOffIdx + 1) % 3; saveSettings(); break;
    case AH_GEN:   aceGenerate(); break;
    case AH_FOLDER: acePickModelsDir(); break;  // report + g_aceMissing set inside
    case AH_ENGPY:
        g_aceEngine = 0; saveSettings();
        aceNote("engine: python worker");
        break;
    case AH_ENGCPP:
        g_aceEngine = 1; saveSettings();
        aceNote("engine: internal C++ (" + acecpp::backend() + ")");
        break;
    case AH_SETUP: g_aceWizForced = true; break;
    case AH_QUEUE_TOGGLE:
        g_aceQueueOpen = !g_aceQueueOpen;
        saveSettings();
        if (!g_aceMaximized && g.hAce && IsWindow(g.hAce)) {
            RECT wr; GetWindowRect(g.hAce, &wr);
            int nh = S(aceH()), nw = wr.right - wr.left, nt = wr.top;
            int sh = GetSystemMetrics(SM_CYSCREEN);
            if (nt + nh > sh - 8) nt = sh - 8 - nh;
            if (nt < 8) nt = 8;
            SetWindowPos(g.hAce, nullptr, wr.left, nt, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
            acePlaceEdits();
            dockFollowAll();
        }
        break;
    case AH_MAX: aceSetMaximized(!g_aceMaximized); break;
    case AH_V3ZIN:
        g_aceV3Scale += 0.1f; if (g_aceV3Scale > 1.5f) g_aceV3Scale = 1.5f;
        recreateV3Fonts(); aceApplyEditFonts(); aceApplyModeSize(); saveSettings();
        if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
        break;
    case AH_V3ZOUT:
        g_aceV3Scale -= 0.1f; if (g_aceV3Scale < 0.7f) g_aceV3Scale = 0.7f;
        recreateV3Fonts(); aceApplyEditFonts(); aceApplyModeSize(); saveSettings();
        if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
        break;
    case AH_UITOGL:
        g_aceUiMode = (g_aceUiMode + 1) % 3; saveSettings();
        aceApplyEditFonts();
        aceNote(g_aceUiMode == 0 ? "studio UI: V1 (classic)" : (g_aceUiMode == 1 ? "studio UI: V2 (fancy)" : "studio UI: V3 (full interface)"));
        aceApplyModeSize();
        if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
        break;
    case AH_REMIX: acePickRemixSrc(); break;
    case AH_REMIX_CLR:
        g_aceRemixSrc.clear();
        aceNote("remix source cleared - next GENERATE is plain text2music");
        break;
    case AH_XCLOSE: toggleStudio(); break;
    case AH_RAMCACHE:
        g_aceRamCache = !g_aceRamCache;
        saveSettings();
        if (g_aceRamCache) {
            if (g_aceEngine == 1) acecpp::preloadAsync();
            else ace::preloadModelsAsync();
        }
        aceNote(g_aceRamCache ? "RAM cache on — models stay resident / page-cache warm"
                              : "RAM cache off");
        break;
    case AH_ORCH:
        g_aceOrch = !g_aceOrch;
        saveSettings();
        aceNote(g_aceOrch ? "orchestrator on — queue + memory state published "
                           "(ace\\orchestrator.json, /api/orch)"
                          : "orchestrator off");
        break;
    case AH_FREEIDLE:
        g_aceFreeIdle = !g_aceFreeIdle;
        saveSettings();
        if (g_aceFreeIdle) {
            if (g_aceEngine == 1) {
                if (acecpp::releaseNow()) aceNote("internal engine: models freed from memory");
                else aceNote("free-on-idle on — releases when the queue drains");
            } else {
                ace::Status wst = ace::readStatus();
                if (!ace::workerAlive() || wst.state == "idle" || wst.state == "error") {
                    ace::stopWorker();  // the worker holds the VRAM — stop it to free
                    aceNote("python worker stopped — VRAM freed (restarts on next GENERATE)");
                } else {
                    aceNote("free-on-idle on — releases when the queue drains");
                }
            }
        } else {
            aceNote("free-on-idle off — models stay cached");
        }
        break;
    case AH_WFOLDER: acePickModelsDir(); break;
    case AH_WFAST: aceWizFast(); break;
    case AH_WQUAL: aceWizQuality(); break;
    case AH_WLOC_ONNX: acePickOnnxDir(); break;
    case AH_WDL_ONNX: aceWizOnnx(); break;
    case AH_WCOMPUTE: aceToggleCompute(); break;
    case AH_WCANCEL:
        if (dlSnapshot().active) aceWizCancelClick();
        else g_aceWizForced = false;
        break;
    default:
        if (h >= AH_ROW0 && h < AH_ADD0) {
            g_aceSel = h - AH_ROW0;
            if (g_aceSel >= 0 && g_aceSel < (int)g_aceJobs.size()) {
                const AceJobRow& r = g_aceJobs[g_aceSel];
                if (!r.file.empty()) {
                    aceNote("file: " + wtou8(r.file.c_str()));
                } else {
                    std::string e = r.text;
                    if (e.size() > 120) e = e.substr(0, 117) + "...";
                    aceNote(r.state + "  -  " + e + "  -  id " + r.id);
                }
            }
            break;
        }
        if (h >= AH_ADD0 && h < AH_PLAY0) { aceTakeAdd(h - AH_ADD0, false); break; }
        if (h >= AH_PLAY0 && h < AH_PLAY0 + 6) { aceTakePlay(h - AH_PLAY0); break; }
        if (h >= AH_LYR0 && h < AH_PRM0) { aceTakeReuse(h - AH_LYR0, 0); break; }
        if (h >= AH_PRM0 && h < AH_SNG0) { aceTakeReuse(h - AH_PRM0, 1); break; }
        if (h >= AH_SNG0 && h < AH_SNG0 + 6) { aceTakeReuse(h - AH_SNG0, 2); break; }
        if (h >= AH_LTX0 && h < AH_LTX0 + 6) { aceTakeSendToLtx(h - AH_LTX0); break; }
    }
    aceUpdateChrome(g.hAce);
    InvalidateRect(g.hAce, nullptr, FALSE);
}

// Full studio paint — shared by WM_PAINT and WM_PRINTCLIENT (probe capture).
// Section label with a hairline running to the right edge.
static void sectionLabel(HDC dc, const RECT& lblIn, const wchar_t* text, int cw) {
    RECT lbl = lblIn;
    SetBkMode(dc, TRANSPARENT);
    HFONT fo = (HFONT)SelectObject(dc, g.fTiny);
    SetTextColor(dc, theme::TEXT_DIM);
    RECT m = lbl;
    DrawTextW(dc, text, -1, &m, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    int tw = m.right - m.left;
    DrawTextW(dc, text, -1, &lbl, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    SelectObject(dc, fo);
    HPEN pen = CreatePen(PS_SOLID, 1, theme::RED_DIM);
    HPEN op = (HPEN)SelectObject(dc, pen);
    int hy = (lbl.top + lbl.bottom) / 2;
    MoveToEx(dc, lbl.left + tw + S(8), hy, nullptr);
    LineTo(dc, cw - S(8), hy);
    SelectObject(dc, op);
    DeleteObject(pen);
}

// Model tier card: name + sub-label, active/hover states.
static void aceTierCard(HDC dc, const RECT& r, const wchar_t* title, const wchar_t* sub,
                        bool hov, bool active) {
    RECT rr = r;
    fillR(dc, rr, active ? theme::PANEL2 : theme::PANEL);
    FrameRect(dc, &rr, brushFor(active ? theme::RED_HI : (hov ? theme::RED : theme::RED_DIM)));
    SetBkMode(dc, TRANSPARENT);
    HFONT fo = (HFONT)SelectObject(dc, g.fUi);
    SetTextColor(dc, active ? theme::EMBER : (hov ? theme::TEXT : theme::TEXT_DIM));
    int halfY = rr.top + (rr.bottom - rr.top) / 2;
    RECT tr = { rr.left + S(8), rr.top + S(2), rr.right - S(6), halfY };
    DrawTextW(dc, title, -1, &tr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    SelectObject(dc, g.fTiny);
    SetTextColor(dc, theme::TEXT_DIM);
    RECT sr = { rr.left + S(8), halfY, rr.right - S(6), rr.bottom - S(2) };
    DrawTextW(dc, sub, -1, &sr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    SelectObject(dc, fo);
}

// Full studio paint — shared by WM_PAINT and WM_PRINTCLIENT (probe capture).
// Polished vampire-deck layout. ALL state comes from cached globals — the
// poller thread does the disk I/O; paint NEVER touches disk (a J: hiccup
// used to freeze this window mid-paint: blank frames + WER AppHang).
static void acePaintAll(HDC dc) {
    RECT cr;
    GetClientRect(g.hAce, &cr);
    int cw = cr.right;
    fillR(dc, cr, theme::BG);
    AceRects R;
    aceRects(R);

    // ---- header: gradient strip, title, close ----
    {
        int hh = S(24);
        for (int y = 0; y < hh; y++) {
            int t = (hh > 1) ? (y * 255) / (hh - 1) : 0;
            COLORREF c = RGB(
                (GetRValue(theme::PANEL2) * (255 - t) + GetRValue(theme::BG) * t) / 255,
                (GetGValue(theme::PANEL2) * (255 - t) + GetGValue(theme::BG) * t) / 255,
                (GetBValue(theme::PANEL2) * (255 - t) + GetBValue(theme::BG) * t) / 255);
            RECT ln = { 0, y, cw, y + 1 };
            fillR(dc, ln, c);
        }
        RECT hl = { 0, hh, cw, hh + 1 };
        fillR(dc, hl, theme::RED_DIM);
        SetBkMode(dc, TRANSPARENT);
        HFONT fo = (HFONT)SelectObject(dc, g.fUi);
        SetTextColor(dc, theme::RED_HI);
        RECT tt = { S(8), 0, S(300), hh };
        DrawTextW(dc, L"ACE\u00b7STEP STUDIO", -1, &tt,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        SelectObject(dc, g.fTiny);
        SetTextColor(dc, theme::TEXT_DIM);
        RECT st = { cw - S(240), 0, cw - S(88), hh };
        DrawTextW(dc, L"neural music generation", -1, &st,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        SelectObject(dc, fo);
        RECT vb = R.v2Btn;
        if (g_aceHov == AH_UITOGL) fillR(dc, vb, theme::RED_DIM);
        SetBkMode(dc, TRANSPARENT);
        HFONT v2fo = (HFONT)SelectObject(dc, g.fSmall);
        SetTextColor(dc, g_aceHov == AH_UITOGL ? theme::WHITE : (g_aceUiMode ? theme::EMBER : theme::TEXT_DIM));
        DrawTextW(dc, g_aceUiMode == 0 ? L"V1" : (g_aceUiMode == 1 ? L"V2" : L"V3"), -1, &vb,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, v2fo);
        RECT mb = R.xMax;
        if (g_aceHov == AH_MAX) fillR(dc, mb, theme::RED_DIM);
        SetBkMode(dc, TRANSPARENT);
        fo = (HFONT)SelectObject(dc, g.fSmall);
        SetTextColor(dc, g_aceHov == AH_MAX ? theme::WHITE : theme::TEXT_DIM);
        DrawTextW(dc, g_aceMaximized ? L"RES" : L"MAX", -1, &mb,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        RECT xb = R.xClose;
        if (g_aceHov == AH_XCLOSE) fillR(dc, xb, theme::RED_DIM);
        SetBkMode(dc, TRANSPARENT);
        fo = (HFONT)SelectObject(dc, g.fSmall);
        SetTextColor(dc, g_aceHov == AH_XCLOSE ? theme::WHITE : theme::TEXT_DIM);
        DrawTextW(dc, L"\u00d7", -1, &xb,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, fo);
    }

    // ---- TITLE (names the output file; _N suffix appended if it exists) ----
    sectionLabel(dc, { S(8), S(27), S(230), S(37) }, L"TITLE  (optional \u2014 names the file)", cw);
    FrameRect(dc, &R.titleFrame, brushFor(theme::RED_DIM));

    // ---- MODEL: tier cards + worker LED ----
    sectionLabel(dc, { S(8), S(60), S(200), S(70) }, L"MODEL", cw);
    aceTierCard(dc, R.tierFast, L"FAST", L"2B turbo - quick drafts",
                g_aceHov == AH_TF, g_aceTier == 0);
    aceTierCard(dc, R.tierQual, L"QUALITY", L"4B XL turbo - richer audio",
                g_aceHov == AH_TQ, g_aceTier == 1);
    {
        RECT lb2 = R.ledBox;
        fillR(dc, lb2, theme::LED_BG);
        FrameRect(dc, &lb2, brushFor(theme::RED_DIM));
        COLORREF led = theme::RED_DIM;
        if (g_aceAlive) {
            const std::string& st = g_aceSt.state;
            if (st == "generating") led = theme::LED_TXT;
            else if (st == "loading" || st == "boot") led = theme::EMBER;
            else if (st == "idle") led = theme::RED_HI;
            else led = theme::EMBER;
        }
        int ls = S(8);
        int cy = (lb2.top + lb2.bottom) / 2;
        RECT lr = { lb2.left + S(8), cy - ls / 2, lb2.left + S(8) + ls, cy + ls / 2 };
        FillRect(dc, &lr, brushFor(led));
        FrameRect(dc, &lr, brushFor(theme::RED_DIM));
        std::wstring ledTxt;
        if (!g_aceAlive) ledTxt = L"WORKER OFFLINE";
        else if (g_aceSt.state == "generating") { wchar_t b[32]; swprintf(b, 32, L"GENERATING %d%%", g_aceSt.pct); ledTxt = b; }
        else if (g_aceSt.state == "loading" || g_aceSt.state == "boot") ledTxt = L"LOADING MODELS";
        else if (g_aceSt.state == "idle") ledTxt = L"READY";
        else ledTxt = u8tow(g_aceSt.state.c_str());
        SetBkMode(dc, TRANSPARENT);
        HFONT fo2 = (HFONT)SelectObject(dc, g.fLed);
        SetTextColor(dc, g_aceAlive ? theme::LED_TXT : theme::TEXT_DIM);
        RECT lt = { lr.right + S(8), lb2.top, lb2.right - S(6), lb2.bottom };
        DrawTextW(dc, ledTxt.c_str(), -1, &lt,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        SelectObject(dc, fo2);
    }

    // ---- PROMPT / LYRICS (EDIT children; frames drawn here) ----
    sectionLabel(dc, { S(8), S(110), S(200), S(120) }, L"PROMPT", cw);
    FrameRect(dc, &R.framePrompt, brushFor(theme::RED_DIM));
    sectionLabel(dc, { S(8), S(166), S(340), S(176) }, L"LYRICS  (empty = auto)", cw);
    FrameRect(dc, &R.frameLyric, brushFor(theme::RED_DIM));

    // ---- OPTIONS ----
    sectionLabel(dc, { S(8), S(228), S(200), S(238) }, L"OPTIONS", cw);
    aceCheck(dc, R.think, L"THINKING", g_aceThink);
    aceCheck(dc, R.instr, L"INSTRUMENTAL", g_aceInstr);
    aceCheck(dc, R.ramCache, L"RAM CACHE", g_aceRamCache != 0);
    aceCheck(dc, R.freeIdle, L"FREE IDLE", g_aceFreeIdle != 0);
    aceCheck(dc, R.orch, L"ORCH", g_aceOrch != 0);
    {
        wchar_t b[64];
        swprintf(b, 64, L"DUR: %s", ACE_DURS[g_aceDurIdx]);
        aceBtn(dc, R.durBtn, b, g_aceHov == AH_DUR, false, false, g.fTiny, theme::TEXT);
        swprintf(b, 64, L"OFFLOAD: %s", ACE_OFFS[g_aceOffIdx]);
        aceBtn(dc, R.offBtn, b, g_aceHov == AH_OFF, false, false, g.fTiny, theme::TEXT);
        aceBtn(dc, R.remixBtn, g_aceRemixSrc.empty() ? L"REMIX…" : L"♪ REMIX",
               g_aceHov == AH_REMIX, false, !g_aceRemixSrc.empty(), g.fTiny,
               g_aceRemixSrc.empty() ? theme::TEXT_DIM : theme::EMBER);
        if (!g_aceRemixSrc.empty())
            aceBtn(dc, R.remixClr, L"✕", g_aceHov == AH_REMIX_CLR, false, false, g.fTiny, theme::TEXT_DIM);
    }

    // ---- GENERATE row ----
    {
        bool genActive = g_aceAlive && g_aceSt.state == "generating";
        bool hov = g_aceHov == AH_GEN;
        RECT gr = R.gen;
        fillR(dc, gr, genActive ? theme::RED : (hov ? theme::PANEL2 : theme::PANEL));
        FrameRect(dc, &gr, brushFor(genActive || hov ? theme::RED_HI : theme::RED_DIM));
        if (hov && !genActive) {
            RECT gr2 = { gr.left - S(1), gr.top - S(1), gr.right + S(1), gr.bottom + S(1) };
            FrameRect(dc, &gr2, brushFor(theme::RED_DIM));
        }
        SetBkMode(dc, TRANSPARENT);
        HFONT fo4 = (HFONT)SelectObject(dc, g.fUi);
        SetTextColor(dc, genActive ? theme::WHITE : theme::EMBER);
        DrawTextW(dc, g_aceRemixSrc.empty() ? L"GENERATE" : L"GENERATE (REMIX)", -1, &gr,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, fo4);
    }
    aceBtn(dc, R.folder, L"FOLDER", g_aceHov == AH_FOLDER, false, false, g.fTiny, theme::TEXT);
    aceBtn(dc, R.setupBtn, L"SETUP", g_aceHov == AH_SETUP, false, false, g.fTiny, theme::TEXT);

    // (generation progress + status now live in the NOW bar below)

    // ---- status line ----
    {
        std::wstring statline;
        if (!g_aceNote.empty() && GetTickCount() < g_aceNoteUntil) {
            statline = g_aceNote;
        } else {
            std::wstring state = L"offline";
            if (g_aceAlive) {
                const std::string& s2 = g_aceSt.state;
                if (s2 == "generating") state = L"GENERATING";
                else if (s2 == "loading") state = L"LOADING MODELS";
                else if (s2 == "boot") state = L"STARTING";
                else if (s2 == "idle") state = L"READY";
                else if (s2 == "error") state = L"ERROR";
                else state = u8tow(s2.c_str());
            }
            statline = state;
            if (!g_aceSt.desc.empty()) statline += L"  \u00b7  " + u8tow(g_aceSt.desc.c_str());
            if (g_aceSt.pct > 0) { wchar_t b[16]; swprintf(b, 16, L" %d%%", g_aceSt.pct); statline += b; }
            if (g_aceSt.vramMb > 0) { wchar_t b[24]; swprintf(b, 24, L" \u00b7 VRAM %dMB", g_aceSt.vramMb); statline += b; }
            if (!g_aceSt.dit.empty()) statline += L" \u00b7 " + u8tow(g_aceSt.dit.c_str());
        }
        SetBkMode(dc, TRANSPARENT);
        HFONT fo6 = (HFONT)SelectObject(dc, g.fTiny);
        SetTextColor(dc, theme::TEXT_DIM);
        DrawTextW(dc, statline.c_str(), -1, &R.statusLine,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        SelectObject(dc, fo6);
    }

    // ---- NOW bar: the song being generated / queued, impossible to miss ----
    {
        int nq = 0, nd = 0;
        for (const auto& r : g_aceJobs) {
            if (r.state == "done") nd++;
            else if (r.state == "queued") nq++;
        }
        const AceJobRow* act = nullptr;
        for (const auto& r : g_aceJobs) if (r.state == "generating") { act = &r; break; }
        if (!act) for (const auto& r : g_aceJobs) if (r.state == "queued") { act = &r; break; }
        bool busy = g_aceAlive && (g_aceSt.state == "generating" || g_aceSt.state == "loading" || g_aceSt.state == "boot");
        std::wstring state, title;
        COLORREF scol = theme::TEXT_DIM;
        wchar_t glyph = L'\u2014';
        int pct = 0;
        if (act && act->state == "generating") {
            state = L"GENERATING"; glyph = L'\u25b8'; scol = theme::LED_TXT;
            title = u8tow(act->text.c_str()); pct = act->pct;
        } else if (busy && g_aceSt.state == "generating") {
            state = L"GENERATING"; glyph = L'\u25b8'; scol = theme::LED_TXT; pct = g_aceSt.pct;
            title = g_aceSt.desc.empty() ? L"" : u8tow(g_aceSt.desc.c_str());
        } else if (busy) {
            state = L"LOADING"; glyph = L'\u25cc'; scol = theme::EMBER;
            title = g_aceSt.desc.empty() ? L"loading models\u2026" : u8tow(g_aceSt.desc.c_str());
        } else if (act && act->state == "queued") {
            state = L"IN QUEUE"; glyph = L'\u2022'; scol = theme::EMBER;
            title = u8tow(act->text.c_str());
        } else if (g_aceAlive && g_aceSt.state == "error") {
            state = L"ERROR"; glyph = L'\u2715'; scol = theme::RED_HI;
            title = g_aceSt.desc.empty() ? L"last run failed" : u8tow(g_aceSt.desc.c_str());
        } else {
            const AceJobRow* fr = nullptr;
            for (const auto& r : g_aceJobs)
                if (r.state == "failed" || r.state == "error") { fr = &r; break; }
            if (fr) {
                state = L"FAILED"; glyph = L'✕'; scol = theme::RED_HI;
                title = u8tow(fr->text.c_str());
            } else {
            state = L"IDLE"; title = L"ready \u2014 queue a song with GENERATE";
            }
        }
        bool active = (state != L"IDLE");
        RECT nb = R.nowBar;
        fillR(dc, nb, active ? theme::PANEL2 : theme::PANEL);
        FrameRect(dc, &nb, brushFor(active ? theme::RED : theme::RED_DIM));
        RECT acc = { nb.left + S(1), nb.top + S(1), nb.left + S(4), nb.bottom - S(1) };
        fillR(dc, acc, active ? theme::RED : theme::RED_DIM);
        SetBkMode(dc, TRANSPARENT);
        HFONT fo = (HFONT)SelectObject(dc, g.fSmall);
        std::wstring l1;
        l1 += glyph; l1 += L"  "; l1 += state;
        if (!title.empty()) { l1 += L"   "; l1 += title; }
        SetTextColor(dc, scol);
        RECT r1 = { nb.left + S(9), nb.top + S(2), R.nowArrow.left - S(6), nb.top + S(16) };
        DrawTextW(dc, l1.c_str(), -1, &r1, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        RECT pb = { nb.left + S(9), nb.bottom - S(13), nb.left + S(238), nb.bottom - S(3) };
        fillR(dc, pb, theme::LED_BG);
        int pw = pb.right - pb.left - S(2);
        int fw = pct > 0 ? pw * (pct > 100 ? 100 : pct) / 100 : 0;
        if (fw > 0) { RECT fr = { pb.left + S(1), pb.top + S(1), pb.left + S(1) + fw, pb.bottom - S(1) }; fillR(dc, fr, theme::RED); }
        SelectObject(dc, g.fTiny);
        SetTextColor(dc, active ? theme::LED_TXT : theme::TEXT_DIM);
        RECT pr = { pb.right + S(3), pb.top - S(1), pb.right + S(33), pb.bottom + S(1) };
        wchar_t pbuf[8]; swprintf(pbuf, 8, L"%d%%", pct);
        DrawTextW(dc, pbuf, -1, &pr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        wchar_t cb[40]; swprintf(cb, 40, L"%d queued \u00b7 %d done", nq, nd);
        RECT cr = { pb.right + S(37), pb.top - S(1), R.nowArrow.left - S(6), pb.bottom + S(1) };
        SetTextColor(dc, theme::TEXT_DIM);
        DrawTextW(dc, cb, -1, &cr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS);
        SelectObject(dc, fo);
        HFONT fo2 = (HFONT)SelectObject(dc, g.fSmall);
        SetTextColor(dc, g_aceHov == AH_QUEUE_TOGGLE ? theme::RED_HI : theme::TEXT_DIM);
        RECT ar = R.nowArrow;
        DrawTextW(dc, g_aceQueueOpen ? L"\u25bc" : L"\u25b6", -1, &ar, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, fo2);
    }
    if (g_aceQueueOpen)
    for (int i = 0; i < 6 && i < (int)g_aceJobs.size(); i++) {
        const AceJobRow& r = g_aceJobs[i];
        RECT rr = R.row[i];
        fillR(dc, rr, i == g_aceSel ? theme::SEL_BG : ((i % 2) ? theme::PANEL : theme::PANEL2));
        if (i == g_aceSel) {
            RECT bar = { rr.left, rr.top, rr.left + S(2), rr.bottom };
            fillR(dc, bar, theme::RED);
        }
        std::wstring line;
        COLORREF col = theme::TEXT_DIM;
        if (r.state == "generating") {
            wchar_t b[24];
            swprintf(b, 24, L"GENERATING %d%%", r.pct);
            line = std::wstring(L"▸ ") + b + L"  ·  " + u8tow(r.text.c_str());
            col = theme::LED_TXT;
        } else if (r.state == "queued") {
            line = L"• QUEUED  ·  " + u8tow(r.text.c_str());
        } else if (r.state == "failed" || r.state == "error") {
            line = L"✕ FAILED  ·  " + u8tow(r.text.c_str());
            col = theme::RED_HI;
        } else {
            line = u8tow(r.text.c_str());
            col = i == g_aceSel ? theme::TEXT : theme::TEXT_DIM;
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, col);
        RECT tr3 = { rr.left + S(6), rr.top, rr.right - S(2), rr.bottom };
        DrawTextW(dc, line.c_str(), -1, &tr3,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        if (r.playable) {
            COLORREF bc = i == g_aceSel ? theme::TEXT : theme::TEXT_DIM;
            bool isSrc = !g_aceRemixSrc.empty() && r.file == g_aceRemixSrc;
            aceBtn(dc, R.rowAdd[i],  L"ADD",  g_aceHov == AH_ADD0 + i,  false, false, g.fTiny, bc);
            aceBtn(dc, R.rowPlay[i], L"PLAY", g_aceHov == AH_PLAY0 + i, false, false, g.fTiny, bc);
            aceBtn(dc, R.rowLyr[i],  L"LYR",  g_aceHov == AH_LYR0 + i,  false, false, g.fTiny, bc);
            aceBtn(dc, R.rowPrm[i],  L"PRM",  g_aceHov == AH_PRM0 + i,  false, false, g.fTiny, bc);
            aceBtn(dc, R.rowSng[i],  L"SNG",  g_aceHov == AH_SNG0 + i,  false, isSrc, g.fTiny,
                   isSrc ? theme::EMBER : bc);
        }
    }

    // ---- bottom: engine + models dir ----
    aceBtn(dc, R.engPy, L"PY", g_aceHov == AH_ENGPY, false, g_aceEngine == 0, g.fTiny,
           g_aceEngine == 0 ? theme::TEXT : theme::TEXT_DIM);
    aceBtn(dc, R.engCpp, L"C++", g_aceHov == AH_ENGCPP, false, g_aceEngine == 1, g.fTiny,
           g_aceEngine == 1 ? theme::TEXT : theme::TEXT_DIM);
    {
        SetBkMode(dc, TRANSPARENT);
        HFONT fo7 = (HFONT)SelectObject(dc, g.fTiny);
        SetTextColor(dc, theme::TEXT_DIM);
        DrawTextW(dc, g_aceModelsDir.c_str(), -1, &R.modelsTxt,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        SelectObject(dc, fo7);
    }

    // ---- model setup overlay (first run / manual / download active) ----
    {
        DlSnap ds = dlSnapshot();
        if (ds.active || g_aceMissing || g_aceWizForced) {
            RECT panel = { S(4), S(28), cw - S(4), cr.bottom - S(8) };
            fillR(dc, panel, theme::PANEL2);
            FrameRect(dc, &panel, brushFor(theme::RED_HI));
            RECT panel2 = { panel.left + S(2), panel.top + S(2), panel.right - S(2), panel.bottom - S(2) };
            FrameRect(dc, &panel2, brushFor(theme::RED_DIM));
            SetBkMode(dc, TRANSPARENT);

            // --- title + separator ---
            {
                HFONT fo = (HFONT)SelectObject(dc, g.fUi);
                SetTextColor(dc, theme::RED_HI);
                DrawTextW(dc, L"MODEL SETUP", -1, &R.wizTitle,
                          DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
                SelectObject(dc, fo);
            }
            {
                HPEN hp = CreatePen(PS_SOLID, 1, theme::RED_DIM);
                HPEN ho = (HPEN)SelectObject(dc, hp);
                MoveToEx(dc, panel.left + S(8), panel.top + S(28), nullptr);
                LineTo(dc, panel.right - S(8), panel.top + S(28));
                SelectObject(dc, ho);
                DeleteObject(hp);
            }

            // section header (colored label + underline) + path line helpers
            auto sectionHdr = [&](RECT& rr, const wchar_t* text) {
                HFONT fo = (HFONT)SelectObject(dc, g.fUi);
                SetTextColor(dc, theme::RED_HI);
                DrawTextW(dc, text, -1, &rr, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
                SelectObject(dc, fo);
                HPEN hp = CreatePen(PS_SOLID, 1, theme::RED_DIM);
                HPEN ho = (HPEN)SelectObject(dc, hp);
                MoveToEx(dc, rr.left, rr.bottom + S(2), nullptr);
                LineTo(dc, cw - S(14), rr.bottom + S(2));
                SelectObject(dc, ho);
                DeleteObject(hp);
            };
            auto pathLine = [&](RECT& rr, const std::wstring& path) {
                HFONT fo = (HFONT)SelectObject(dc, g.fTiny);
                SetTextColor(dc, theme::TEXT_DIM);
                DrawTextW(dc, path.empty() ? L"..." : path.c_str(), -1, &rr,
                          DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
                SelectObject(dc, fo);
            };

            // --- PY engine section ---
            sectionHdr(R.wizPyLbl, L"PY ENGINE   (fast / quality tiers)");
            pathLine(R.wizPyPath, g_aceModelsDir);
            aceBtn(dc, R.wizFolder, L"LOCATE", g_aceHov == AH_WFOLDER, false, false, g.fTiny, theme::TEXT);
            aceBtn(dc, R.wizFast, L"DOWNLOAD FAST", g_aceHov == AH_WFAST, false, ds.active, g.fTiny, theme::TEXT);
            aceBtn(dc, R.wizQual, L"DOWNLOAD QUALITY", g_aceHov == AH_WQUAL, false, ds.active, g.fTiny, theme::TEXT);

            // --- C++ engine (ONNX) section ---
            sectionHdr(R.wizOnnxLbl, L"C++ ENGINE   (ONNX internal)");
            pathLine(R.wizOnnxPath, g_aceOnnxDir);
            aceBtn(dc, R.wizLocOnnx, L"LOCATE", g_aceHov == AH_WLOC_ONNX, false, false, g.fTiny, theme::TEXT);
            aceBtn(dc, R.wizDlOnnx, L"DOWNLOAD C++", g_aceHov == AH_WDL_ONNX, false, ds.active, g.fTiny, theme::TEXT);
            aceBtn(dc, R.wizCompute, g_cppGpu ? L"COMPUTE: GPU" : L"COMPUTE: CPU",
                   g_aceHov == AH_WCOMPUTE, false, g_cppGpu != 0, g.fTiny, theme::TEXT);

            // --- status / progress / note (all cached - no disk in paint) ---
            {
                HFONT fo = (HFONT)SelectObject(dc, g.fTiny);
                std::wstring stat;
                if (ds.active) {
                    wchar_t b[192];
                    swprintf(b, 192, L"downloading %s  %d%%", wtou8(ds.target).c_str(), ds.pct);
                    stat = b;
                } else if (!ds.err.empty()) {
                    stat = L"error: " + ds.err;
                } else {
                    std::wstring py = g_aceMissing ? L"PY: missing models" : L"PY: ready";
                    stat = py + L"      C++: " +
                           (g_aceOnnxReport.empty() ? std::wstring(L"...") : g_aceOnnxReport);
                }
                SetTextColor(dc, (ds.active || ds.err.empty()) ? theme::TEXT : theme::RED_HI);
                DrawTextW(dc, stat.c_str(), -1, &R.wizStatus,
                          DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
                if (ds.active) {
                    std::wstring note = ds.currentFile;
                    if (ds.bytesTotal > 0) {
                        wchar_t b[96];
                        swprintf(b, 96, L"   %lld / %lld MB",
                                 ds.bytesDone / 1048576, ds.bytesTotal / 1048576);
                        note += b;
                    }
                    SetTextColor(dc, theme::TEXT_DIM);
                    DrawTextW(dc, note.c_str(), -1, &R.wizNote,
                              DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
                }
                SelectObject(dc, fo);
            }
            {
                RECT tr2 = R.wizProg;
                fillR(dc, tr2, theme::LED_BG);
                FrameRect(dc, &tr2, brushFor(theme::RED_DIM));
                if (ds.active && ds.bytesTotal > 0) {
                    int pw3 = R.wizProg.right - R.wizProg.left - 4;
                    int fw3 = (int)((long long)pw3 * ds.bytesDone / ds.bytesTotal);
                    if (fw3 > 0) {
                        RECT fr3 = { R.wizProg.left + 2, R.wizProg.top + 2,
                                     R.wizProg.left + 2 + fw3, R.wizProg.bottom - 2 };
                        fillR(dc, fr3, theme::RED);
                    }
                }
            }
            if (ds.active)
                aceBtn(dc, R.wizCancel, L"CANCEL", g_aceHov == AH_WCANCEL, false, false, g.fTiny, theme::TEXT);
            else
                aceBtn(dc, R.wizCancel, L"CLOSE", g_aceHov == AH_WCANCEL, false, false, g.fTiny, theme::TEXT);
        }
    }
}

// ---------- V2 studio palette + paint helpers (fancy AI-generator look) ----------
namespace v2pal {
    static const COLORREF BG    = RGB(10, 12, 17);
    static const COLORREF BG2   = RGB(13, 16, 23);
    static const COLORREF CARD  = RGB(18, 22, 31);
    static const COLORREF CARD2 = RGB(22, 27, 38);
    static const COLORREF LINE  = RGB(40, 47, 62);
    static const COLORREF TEXT  = RGB(238, 241, 247);
    static const COLORREF MUTED = RGB(174, 182, 196);
    static const COLORREF MUTED2= RGB(133, 141, 157);
    static const COLORREF INDIGO= RGB(99, 102, 241);
    static const COLORREF PURPLE= RGB(168, 85, 247);
    static const COLORREF PINK  = RGB(236, 72, 153);
    static const COLORREF CYAN  = RGB(34, 211, 238);
    static const COLORREF GREEN = RGB(52, 211, 153);
    static const COLORREF RED   = RGB(248, 113, 113);
    static const COLORREF AMBER = RGB(251, 191, 36);
    static const COLORREF WHITE = RGB(255, 255, 255);
}
static inline Gdiplus::Color v2c(COLORREF c, BYTE a = 255) {
    return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}
static void v2Round(Gdiplus::GraphicsPath& p, const RECT& r, float rad) {
    float x = (float)r.left, y = (float)r.top;
    float w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
    float d = rad * 2; if (d > w) d = w; if (d > h) d = h; if (d < 1) d = 1;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

// V2 (fancy) studio paint - ltx-strata-style: deep-space dark, rounded cards,
// indigo->purple->pink gradient accents, cyan/pink highlights, ambient glow.
// Same rects/hit-testing as V1 (aceRects); only the look changes. Single GDI+
// pass (shapes + DrawString). All state from cached globals - no disk in paint.
static void acePaintAllV2(HDC dc) {
    RECT cr; GetClientRect(g.hAce, &cr);
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;
    AceRects R; aceRects(R);
    using namespace Gdiplus;
    using namespace v2pal;
    Graphics gfx(dc);
    gfx.SetSmoothingMode(SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    HFONT fBig = g.fUi, fSm = g.fSmall, fXs = g.fTiny;

    auto TXT = [&](const wchar_t* s, const RECT& r, COLORREF col, HFONT fnt, int align, bool ellip) {
        GdiFlush();   // commit pending GDI+ shapes, then paint GDI text on top
        SetBkMode(dc, TRANSPARENT);
        HFONT om = (HFONT)SelectObject(dc, fnt);
        SetTextColor(dc, col);
        UINT df = DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER
                | (align == 1 ? DT_CENTER : (align == 2 ? DT_RIGHT : DT_LEFT))
                | (ellip ? DT_END_ELLIPSIS : 0);
        RECT rc = r;
        DrawTextW(dc, s, -1, &rc, df);
        SelectObject(dc, om);
    };
    auto card = [&](const RECT& r, COLORREF fill, REAL rad, COLORREF border, REAL bw) {
        GraphicsPath p; v2Round(p, r, rad);
        SolidBrush fb(v2c(fill)); gfx.FillPath(&fb, &p);
        if (border) { Pen pen(v2c(border), bw); gfx.DrawPath(&pen, &p); }
    };
    auto pill = [&](const RECT& r, COLORREF fill, COLORREF border, REAL bw) {
        GraphicsPath p; v2Round(p, r, (REAL)(r.bottom - r.top) / 2);
        SolidBrush fb(v2c(fill)); gfx.FillPath(&fb, &p);
        if (border) { Pen pen(v2c(border), bw); gfx.DrawPath(&pen, &p); }
    };
    auto grad = [&](const RECT& r, COLORREF c1, COLORREF c2, REAL rad, bool halo) {
        GraphicsPath p; v2Round(p, r, rad);
        if (halo) { Pen hp(v2c(c1, 70), 4); gfx.DrawPath(&hp, &p); }
        RectF fr((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
        LinearGradientBrush lb(fr, v2c(c1), v2c(c2), LinearGradientModeForwardDiagonal);
        gfx.FillPath(&lb, &p);
    };

    // ===== background + ambient glow =====
    gfx.Clear(v2c(BG));
    {
        struct GL { float cx, cy, rad; COLORREF c; int a; };
        GL glows[] = {
            { (float)cw * 0.10f, (float)-S(30), (float)S(330), PURPLE, 34 },
            { (float)cw * 0.95f, (float)S(20),  (float)S(290), CYAN,   22 },
            { (float)cw * 0.55f, (float)ch + S(40), (float)S(350), PINK, 18 },
        };
        for (auto& gl : glows) {
            GraphicsPath gp; gp.AddEllipse(gl.cx - gl.rad, gl.cy - gl.rad, gl.rad * 2, gl.rad * 2);
            PathGradientBrush pgb(&gp);
            pgb.SetCenterColor(v2c(gl.c, (BYTE)gl.a));
            Color sur = v2c(BG); INT scCnt = 1; pgb.SetSurroundColors(&sur, &scCnt);
            gfx.FillPath(&pgb, &gp);
        }
    }

    // ===== header =====
    {
        Pen ln(v2c(LINE), 1); gfx.DrawLine(&ln, 0.0f, (REAL)S(24) - 0.5f, (REAL)cw, (REAL)S(24) - 0.5f);
        RECT logo = { S(8), S(5), S(22), S(19) };
        grad(logo, INDIGO, PINK, (REAL)S(4), false);
        TXT(L"\u266b", logo, WHITE, fSm, 1, false);
        TXT(L"ACE\u00b7STEP STUDIO", { S(28), 0, S(220), S(24) }, TEXT, fBig, 0, false);
        // status pill (right of title, left of the window buttons)
        std::wstring pillTxt;
        COLORREF pillCol = MUTED2;
        if (!g_aceAlive) { pillTxt = L"worker offline"; pillCol = RED; }
        else if (g_aceSt.state == "generating") { pillTxt = L"generating"; pillCol = CYAN; }
        else if (g_aceSt.state == "loading" || g_aceSt.state == "boot") { pillTxt = L"loading"; pillCol = AMBER; }
        else if (g_aceSt.state == "idle") { pillTxt = L"ready"; pillCol = GREEN; }
        else { pillTxt = u8tow(g_aceSt.state.c_str()).c_str(); pillCol = MUTED; }
        SIZE ps; { HDC mdc = CreateCompatibleDC(dc); HFONT om = (HFONT)SelectObject(mdc, fXs);
            GetTextExtentPoint32W(mdc, pillTxt.c_str(), (int)pillTxt.size(), &ps); SelectObject(mdc, om); DeleteDC(mdc); }
        int pw = ps.cx + S(20);
        RECT sp = { R.v2Btn.left - S(8) - pw, S(5), R.v2Btn.left - S(8), S(19) };
        pill(sp, CARD2, LINE, 1);
        { int dy = (sp.top + sp.bottom) / 2;
          SolidBrush db(v2c(pillCol)); gfx.FillEllipse(&db, (REAL)(sp.left + S(6)), (REAL)(dy - S(2.5)), (REAL)S(5), (REAL)S(5)); }
        TXT(pillTxt.c_str(), { sp.left + S(14), sp.top, sp.right - S(4), sp.bottom }, pillCol, fXs, 0, false);
        // window buttons: V2/V1 toggle, MAX, X - as ghost pills
        auto winbtn = [&](const RECT& r, const wchar_t* label, int id, COLORREF col) {
            bool hov = (g_aceHov == id);
            pill(r, hov ? CARD2 : BG, hov ? LINE : BG, 1);
            if (hov) { GraphicsPath p; v2Round(p, r, (REAL)(r.bottom - r.top) / 2); Pen pen(v2c(LINE), 1); gfx.DrawPath(&pen, &p); }
            TXT(label, r, col, fSm, 1, false);
        };
        winbtn(R.v2Btn, g_aceUiMode == 0 ? L"V1" : (g_aceUiMode == 1 ? L"V2" : L"V3"), AH_UITOGL, g_aceUiMode ? AMBER : MUTED);
        winbtn(R.xMax, g_aceMaximized ? L"RES" : L"MAX", AH_MAX, MUTED);
        winbtn(R.xClose, L"\u2715", AH_XCLOSE, MUTED);
    }

    // ===== section card helper =====
    auto sect = [&](const RECT& inner, const wchar_t* label) {
        RECT outer = { inner.left - S(4), inner.top - S(13), inner.right + S(4), inner.bottom + S(4) };
        card(outer, CARD, (REAL)S(7), LINE, 1);
        if (label) TXT(label, { outer.left + S(8), outer.top + S(1), outer.right - S(8), outer.top + S(12) }, MUTED2, fXs, 0, false);
    };

    // ===== TITLE =====
    sect(R.titleFrame, L"TITLE  (optional \u2014 names the file)");
    card({ R.titleFrame.left + S(3), R.titleFrame.top + S(13), R.titleFrame.right - S(3), R.titleFrame.bottom - S(3) }, BG2, (REAL)S(4), LINE, 1);

    // ===== MODEL: tier cards + LED =====
    TXT(L"MODEL", { S(8), S(60), S(200), S(70) }, MUTED2, fXs, 0, false);
    {
        auto tier2 = [&](const RECT& r, const wchar_t* title, const wchar_t* sub, bool active) {
            if (active) grad(r, INDIGO, PURPLE, (REAL)S(7), true);
            else card(r, CARD2, (REAL)S(7), LINE, 1);
            TXT(title, { r.left + S(8), r.top + S(3), r.right - S(6), r.top + S(15) }, active ? WHITE : TEXT, fSm, 0, false);
            TXT(sub, { r.left + S(8), r.top + S(15), r.right - S(6), r.bottom - S(2) }, active ? WHITE : MUTED, fXs, 0, true);
        };
        tier2(R.tierFast, L"FAST", L"2B turbo \u00b7 quick drafts", g_aceTier == 0);
        tier2(R.tierQual, L"QUALITY", L"4B XL turbo \u00b7 richer audio", g_aceTier == 1);
    }
    {   // LED / worker status card
        card(R.ledBox, CARD2, (REAL)S(7), LINE, 1);
        COLORREF led = MUTED2;
        std::wstring ledTxt = L"WORKER OFFLINE";
        if (g_aceAlive) {
            const std::string& st = g_aceSt.state;
            if (st == "generating") { led = CYAN;  wchar_t b[32]; swprintf(b, 32, L"GENERATING %d%%", g_aceSt.pct); ledTxt = b; }
            else if (st == "loading" || st == "boot") { led = AMBER; ledTxt = L"LOADING MODELS"; }
            else if (st == "idle") { led = GREEN; ledTxt = L"READY"; }
            else { led = AMBER; ledTxt = u8tow(st.c_str()); }
        }
        int dy = (R.ledBox.top + R.ledBox.bottom) / 2;
        SolidBrush db(v2c(led, g_aceAlive ? 255 : 120));
        gfx.FillEllipse(&db, (REAL)(R.ledBox.left + S(9)), (REAL)(dy - S(4)), (REAL)S(8), (REAL)S(8));
        if (g_aceAlive) { Pen rp(v2c(led, 90), 2); GraphicsPath rp2; rp2.AddEllipse((REAL)(R.ledBox.left + S(7)), (REAL)(dy - S(6)), (REAL)S(12), (REAL)S(12)); gfx.DrawPath(&rp, &rp2); }
        TXT(ledTxt.c_str(), { R.ledBox.left + S(22), R.ledBox.top, R.ledBox.right - S(6), R.ledBox.bottom }, g_aceAlive ? TEXT : MUTED2, fXs, 0, true);
    }

    // ===== PROMPT / LYRICS wells =====
    TXT(L"PROMPT", { S(8), S(110), S(200), S(120) }, MUTED2, fXs, 0, false);
    card({ R.framePrompt.left + S(3), R.framePrompt.top + S(2), R.framePrompt.right - S(3), R.framePrompt.bottom - S(2) }, BG2, (REAL)S(5), LINE, 1);
    TXT(L"LYRICS  (empty = auto)", { S(8), S(166), S(340), S(176) }, MUTED2, fXs, 0, false);
    card({ R.frameLyric.left + S(3), R.frameLyric.top + S(2), R.frameLyric.right - S(3), R.frameLyric.bottom - S(2) }, BG2, (REAL)S(5), LINE, 1);

    // ===== OPTIONS =====
    TXT(L"OPTIONS", { S(8), S(228), S(200), S(238) }, MUTED2, fXs, 0, false);
    auto check = [&](const RECT& r, const wchar_t* label, bool on) {
        pill(r, on ? RGB(20, 40, 52) : CARD2, on ? CYAN : LINE, 1);
        // little indicator dot
        int dy = (r.top + r.bottom) / 2;
        SolidBrush db(v2c(on ? CYAN : MUTED2));
        gfx.FillEllipse(&db, (REAL)(r.left + S(6)), (REAL)(dy - S(2.5)), (REAL)S(5), (REAL)S(5));
        TXT(label, { r.left + S(14), r.top, r.right - S(4), r.bottom }, on ? TEXT : MUTED, fXs, 0, false);
    };
    check(R.think, L"THINKING", g_aceThink);
    check(R.instr, L"INSTRUMENTAL", g_aceInstr);
    check(R.ramCache, L"RAM CACHE", g_aceRamCache != 0);
    check(R.freeIdle, L"FREE IDLE", g_aceFreeIdle != 0);
    check(R.orch, L"ORCH", g_aceOrch != 0);
    auto optbtn = [&](const RECT& r, const wchar_t* label, int id, bool active, COLORREF col) {
        bool hov = (g_aceHov == id);
        pill(r, hov ? CARD2 : CARD, active ? col : LINE, 1);
        TXT(label, r, active ? WHITE : (hov ? TEXT : MUTED), fXs, 1, false);
    };
    { wchar_t b[64]; swprintf(b, 64, L"DUR %s", ACE_DURS[g_aceDurIdx]);
      optbtn(R.durBtn, b, AH_DUR, false, INDIGO); }
    { wchar_t b[64]; swprintf(b, 64, L"OFF %s", ACE_OFFS[g_aceOffIdx]);
      optbtn(R.offBtn, b, AH_OFF, false, INDIGO); }
    optbtn(R.remixBtn, g_aceRemixSrc.empty() ? L"REMIX" : L"\u266a REMIX", AH_REMIX, !g_aceRemixSrc.empty(), PINK);
    if (!g_aceRemixSrc.empty())
        optbtn(R.remixClr, L"\u2715", AH_REMIX_CLR, false, RED);

    // ===== GENERATE (gradient CTA) + FOLDER / SETUP =====
    {
        bool genActive = g_aceAlive && g_aceSt.state == "generating";
        bool hov = (g_aceHov == AH_GEN);
        if (genActive) grad(R.gen, PURPLE, PINK, (REAL)S(8), true);
        else if (hov)  grad(R.gen, INDIGO, PURPLE, (REAL)S(8), true);
        else           grad(R.gen, INDIGO, PINK, (REAL)S(8), false);
        TXT(g_aceRemixSrc.empty() ? L"GENERATE" : L"GENERATE \u00b7 REMIX", R.gen, WHITE, fBig, 1, false);
    }
    optbtn(R.folder, L"FOLDER", AH_FOLDER, false, INDIGO);
    optbtn(R.setupBtn, L"SETUP", AH_SETUP, false, INDIGO);

    // ===== status line =====
    {
        std::wstring statline;
        if (!g_aceNote.empty() && GetTickCount() < g_aceNoteUntil) statline = g_aceNote;
        else {
            std::wstring state = L"offline";
            if (g_aceAlive) {
                const std::string& s2 = g_aceSt.state;
                if (s2 == "generating") state = L"GENERATING";
                else if (s2 == "loading") state = L"LOADING MODELS";
                else if (s2 == "boot") state = L"STARTING";
                else if (s2 == "idle") state = L"READY";
                else if (s2 == "error") state = L"ERROR";
                else state = u8tow(s2.c_str());
            }
            statline = state;
            if (!g_aceSt.desc.empty()) statline += L"  \u00b7  " + u8tow(g_aceSt.desc.c_str());
            if (g_aceSt.pct > 0) { wchar_t b[16]; swprintf(b, 16, L" %d%%", g_aceSt.pct); statline += b; }
            if (g_aceSt.vramMb > 0) { wchar_t b[24]; swprintf(b, 24, L" \u00b7 VRAM %dMB", g_aceSt.vramMb); statline += b; }
            if (!g_aceSt.dit.empty()) statline += L" \u00b7 " + u8tow(g_aceSt.dit.c_str());
        }
        TXT(statline.c_str(), R.statusLine, MUTED2, fXs, 0, true);
    }

    // ===== NOW bar =====
    {
        int nq = 0, nd = 0;
        for (const auto& r : g_aceJobs) { if (r.state == "done") nd++; else if (r.state == "queued") nq++; }
        const AceJobRow* act = nullptr;
        for (const auto& r : g_aceJobs) if (r.state == "generating") { act = &r; break; }
        if (!act) for (const auto& r : g_aceJobs) if (r.state == "queued") { act = &r; break; }
        bool busy = g_aceAlive && (g_aceSt.state == "generating" || g_aceSt.state == "loading" || g_aceSt.state == "boot");
        std::wstring state, title; COLORREF scol = MUTED2; wchar_t glyph = L'\u2014'; int pct = 0;
        if (act && act->state == "generating") { state = L"GENERATING"; glyph = L'\u25b8'; scol = CYAN; title = u8tow(act->text.c_str()); pct = act->pct; }
        else if (busy && g_aceSt.state == "generating") { state = L"GENERATING"; glyph = L'\u25b8'; scol = CYAN; pct = g_aceSt.pct; title = g_aceSt.desc.empty() ? L"" : u8tow(g_aceSt.desc.c_str()); }
        else if (busy) { state = L"LOADING"; glyph = L'\u25cc'; scol = AMBER; title = g_aceSt.desc.empty() ? L"loading models\u2026" : u8tow(g_aceSt.desc.c_str()); }
        else if (act && act->state == "queued") { state = L"IN QUEUE"; glyph = L'\u2022'; scol = AMBER; title = u8tow(act->text.c_str()); }
        else if (g_aceAlive && g_aceSt.state == "error") { state = L"ERROR"; glyph = L'\u2715'; scol = RED; title = g_aceSt.desc.empty() ? L"last run failed" : u8tow(g_aceSt.desc.c_str()); }
        else {
            const AceJobRow* fr = nullptr;
            for (const auto& r : g_aceJobs) if (r.state == "failed" || r.state == "error") { fr = &r; break; }
            if (fr) { state = L"FAILED"; glyph = L'\u2715'; scol = RED; title = u8tow(fr->text.c_str()); }
            else { state = L"IDLE"; title = L"ready \u2014 queue a song with GENERATE"; }
        }
        bool active = (state != L"IDLE");
        card(R.nowBar, active ? CARD2 : CARD, (REAL)S(8), active ? PURPLE : LINE, 1);
        // gradient left accent
        { GraphicsPath p; RECT acc = { R.nowBar.left + S(2), R.nowBar.top + S(3), R.nowBar.left + S(5), R.nowBar.bottom - S(3) };
          v2Round(p, acc, S(1.5f));
          RectF fr((REAL)acc.left, (REAL)acc.top, (REAL)(acc.right-acc.left), (REAL)(acc.bottom-acc.top));
          LinearGradientBrush lb(fr, v2c(active ? INDIGO : MUTED2), v2c(active ? PINK : MUTED2), LinearGradientModeVertical);
          gfx.FillPath(&lb, &p); }
        std::wstring l1; l1 += glyph; l1 += L"  "; l1 += state; if (!title.empty()) { l1 += L"   "; l1 += title; }
        TXT(l1.c_str(), { R.nowBar.left + S(10), R.nowBar.top + S(2), R.nowArrow.left - S(6), R.nowBar.top + S(16) }, scol, fSm, 0, true);
        // progress track (gradient fill)
        RECT pb = { R.nowBar.left + S(10), R.nowBar.bottom - S(12), R.nowBar.left + S(238), R.nowBar.bottom - S(3) };
        card(pb, BG, (REAL)S(3), LINE, 1);
        int pw = pb.right - pb.left - S(2);
        int fw = pct > 0 ? pw * (pct > 100 ? 100 : pct) / 100 : 0;
        if (fw > 0) { RECT fr2 = { pb.left + S(1), pb.top + S(1), pb.left + S(1) + fw, pb.bottom - S(1) };
            GraphicsPath p; v2Round(p, fr2, S(2));
            RectF frf((REAL)fr2.left, (REAL)fr2.top, (REAL)(fr2.right-fr2.left), (REAL)(fr2.bottom-fr2.top));
            LinearGradientBrush lb(frf, v2c(CYAN), v2c(PINK), LinearGradientModeHorizontal);
            gfx.FillPath(&lb, &p); }
        { wchar_t b[8]; swprintf(b, 8, L"%d%%", pct);
          TXT(b, { pb.right + S(4), pb.top - S(1), pb.right + S(34), pb.bottom + S(1) }, active ? TEXT : MUTED2, fXs, 0, false); }
        { wchar_t cb[40]; swprintf(cb, 40, L"%d queued \u00b7 %d done", nq, nd);
          TXT(cb, { pb.right + S(38), pb.top - S(1), R.nowArrow.left - S(6), pb.bottom + S(1) }, MUTED2, fXs, 2, true); }
        TXT(g_aceQueueOpen ? L"\u25bc" : L"\u25b6", R.nowArrow, g_aceHov == AH_QUEUE_TOGGLE ? TEXT : MUTED2, fSm, 1, false);
    }

    // ===== queue rows =====
    if (g_aceQueueOpen)
    for (int i = 0; i < 6 && i < (int)g_aceJobs.size(); i++) {
        const AceJobRow& r = g_aceJobs[i];
        RECT rr = R.row[i];
        bool sel = (i == g_aceSel);
        card(rr, sel ? CARD2 : CARD, (REAL)S(5), sel ? PURPLE : LINE, 1);
        // state-colored left tick
        { COLORREF tc = MUTED2;
          if (r.state == "generating") tc = CYAN; else if (r.state == "queued") tc = AMBER;
          else if (r.state == "failed" || r.state == "error") tc = RED; else if (r.playable) tc = GREEN;
          RECT tick = { rr.left + S(3), rr.top + S(3), rr.left + S(5), rr.bottom - S(3) };
          SolidBrush tb(v2c(tc)); GraphicsPath tp; v2Round(tp, tick, S(1)); gfx.FillPath(&tb, &tp); }
        std::wstring line; COLORREF col = MUTED;
        if (r.state == "generating") { wchar_t b[24]; swprintf(b, 24, L"GENERATING %d%%", r.pct); line = std::wstring(L"\u25b8 ") + b + L"  \u00b7  " + u8tow(r.text.c_str()); col = CYAN; }
        else if (r.state == "queued") { line = L"\u2022 QUEUED  \u00b7  " + u8tow(r.text.c_str()); col = AMBER; }
        else if (r.state == "failed" || r.state == "error") { line = L"\u2715 FAILED  \u00b7  " + u8tow(r.text.c_str()); col = RED; }
        else { line = u8tow(r.text.c_str()); col = sel ? TEXT : MUTED; }
        TXT(line.c_str(), { rr.left + S(9), rr.top, rr.right - S(2), rr.bottom }, col, fXs, 0, true);
        if (r.playable) {
            bool isSrc = !g_aceRemixSrc.empty() && r.file == g_aceRemixSrc;
            auto ab = [&](const RECT& br, const wchar_t* lbl, int id, bool act, COLORREF ac) {
                bool hov = (g_aceHov == id);
                pill(br, act ? ac : (hov ? CARD2 : BG), act ? ac : (hov ? LINE : BG), 1);
                TXT(lbl, br, act ? WHITE : (hov ? TEXT : MUTED2), fXs, 1, false);
            };
            ab(R.rowAdd[i],  L"ADD",  AH_ADD0 + i,  false, INDIGO);
            ab(R.rowPlay[i], L"PLAY", AH_PLAY0 + i, false, INDIGO);
            ab(R.rowLyr[i],  L"LYR",  AH_LYR0 + i,  false, CYAN);
            ab(R.rowPrm[i],  L"PRM",  AH_PRM0 + i,  false, CYAN);
            ab(R.rowSng[i],  L"SNG",  AH_SNG0 + i,  isSrc, PINK);
        }
    }

    // ===== bottom: engine + models dir =====
    {
        auto eng = [&](const RECT& r, const wchar_t* lbl, int id, bool on) {
            bool hov = (g_aceHov == id);
            pill(r, on ? RGB(24, 30, 44) : (hov ? CARD2 : CARD), on ? CYAN : LINE, 1);
            TXT(lbl, r, on ? TEXT : MUTED2, fXs, 1, false);
        };
        eng(R.engPy, L"PY", AH_ENGPY, g_aceEngine == 0);
        eng(R.engCpp, L"C++", AH_ENGCPP, g_aceEngine == 1);
        TXT(g_aceModelsDir.c_str(), R.modelsTxt, MUTED2, fXs, 0, true);
    }

    // ===== model setup overlay (fancy) =====
    {
        DlSnap ds = dlSnapshot();
        if (ds.active || g_aceMissing || g_aceWizForced) {
            RECT panel = { S(4), S(28), cw - S(4), cr.bottom - S(8) };
            card(panel, BG2, (REAL)S(9), PURPLE, 1);
            TXT(L"MODEL SETUP", R.wizTitle, TEXT, fBig, 0, false);
            auto sect2 = [&](const RECT& rr, const wchar_t* t) { TXT(t, rr, MUTED, fXs, 0, false); };
            auto pathl = [&](const RECT& rr, const std::wstring& pth) { TXT(pth.empty() ? L"..." : pth.c_str(), rr, MUTED2, fXs, 0, true); };
            sect2(R.wizPyLbl, L"PY ENGINE  (fast / quality tiers)");
            pathl(R.wizPyPath, g_aceModelsDir);
            auto wb = [&](const RECT& r, const wchar_t* lbl, int id, bool act) {
                bool hov = (g_aceHov == id);
                pill(r, act ? RGB(24,30,44) : (hov ? CARD2 : CARD), act ? CYAN : LINE, 1);
                TXT(lbl, r, act ? TEXT : MUTED, fXs, 1, false);
            };
            wb(R.wizFolder, L"LOCATE", AH_WFOLDER, false);
            wb(R.wizFast, L"DOWNLOAD FAST", AH_WFAST, ds.active);
            wb(R.wizQual, L"DOWNLOAD QUALITY", AH_WQUAL, ds.active);
            sect2(R.wizOnnxLbl, L"C++ ENGINE  (ONNX internal)");
            pathl(R.wizOnnxPath, g_aceOnnxDir);
            wb(R.wizLocOnnx, L"LOCATE", AH_WLOC_ONNX, false);
            wb(R.wizDlOnnx, L"DOWNLOAD C++", AH_WDL_ONNX, ds.active);
            wb(R.wizCompute, g_cppGpu ? L"COMPUTE: GPU" : L"COMPUTE: CPU", AH_WCOMPUTE, g_cppGpu != 0);
            {
                std::wstring stat; COLORREF sc = TEXT;
                if (ds.active) { wchar_t b[192]; swprintf(b, 192, L"downloading %s  %d%%", wtou8(ds.target).c_str(), ds.pct); stat = b; }
                else if (!ds.err.empty()) { stat = L"error: " + ds.err; sc = RED; }
                else { stat = (g_aceMissing ? L"PY: missing models" : std::wstring(L"PY: ready")) + L"      C++: " + (g_aceOnnxReport.empty() ? std::wstring(L"...") : g_aceOnnxReport); }
                TXT(stat.c_str(), R.wizStatus, sc, fXs, 0, true);
                if (ds.active) {
                    std::wstring note = ds.currentFile;
                    if (ds.bytesTotal > 0) { wchar_t b[96]; swprintf(b, 96, L"   %lld / %lld MB", ds.bytesDone/1048576, ds.bytesTotal/1048576); note += b; }
                    TXT(note.c_str(), R.wizNote, MUTED2, fXs, 0, true);
                }
            }
            card(R.wizProg, BG, (REAL)S(3), LINE, 1);
            if (ds.active && ds.bytesTotal > 0) {
                int pw3 = R.wizProg.right - R.wizProg.left - 4;
                int fw3 = (int)((long long)pw3 * ds.bytesDone / ds.bytesTotal);
                if (fw3 > 0) { RECT fr3 = { R.wizProg.left+2, R.wizProg.top+2, R.wizProg.left+2+fw3, R.wizProg.bottom-2 };
                    GraphicsPath p; v2Round(p, fr3, S(2));
                    RectF frf((REAL)fr3.left,(REAL)fr3.top,(REAL)(fr3.right-fr3.left),(REAL)(fr3.bottom-fr3.top));
                    LinearGradientBrush lb(frf, v2c(CYAN), v2c(PINK), LinearGradientModeHorizontal);
                    gfx.FillPath(&lb, &p); }
            }
            wb(R.wizCancel, ds.active ? L"CANCEL" : L"CLOSE", AH_WCANCEL, false);
        }
    }
}

// V3 (full ltx-strata interface) paint — proper 2-column creation/results layout.
static void acePaintAllV3(HDC dc) {
    RECT cr; GetClientRect(g.hAce, &cr);
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;
    AceRectsV3 R; aceRectsV3(R);
    using namespace Gdiplus;
    using namespace v2pal;
    Graphics gfx(dc);
    gfx.SetSmoothingMode(SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    HFONT fBig = g.fUi3 ? g.fUi3 : g.fUi, fSm = g.fSmall3 ? g.fSmall3 : g.fSmall, fXs = g.fTiny3 ? g.fTiny3 : g.fTiny;

    auto TXT = [&](const wchar_t* s, const RECT& r, COLORREF col, HFONT fnt, int align, bool ellip) {
        GdiFlush();
        SetBkMode(dc, TRANSPARENT);
        HFONT om = (HFONT)SelectObject(dc, fnt);
        SetTextColor(dc, col);
        UINT df = DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER
                | (align == 1 ? DT_CENTER : (align == 2 ? DT_RIGHT : DT_LEFT))
                | (ellip ? DT_END_ELLIPSIS : 0);
        RECT rc = r;
        DrawTextW(dc, s, -1, &rc, df);
        SelectObject(dc, om);
    };
    auto card = [&](const RECT& r, COLORREF fill, float rad, COLORREF border, float bw) {
        GraphicsPath p; v2Round(p, r, rad);
        SolidBrush fb(v2c(fill)); gfx.FillPath(&fb, &p);
        if (border) { Pen pen(v2c(border), bw); gfx.DrawPath(&pen, &p); }
    };
    auto pill = [&](const RECT& r, COLORREF fill, COLORREF border, float bw) {
        GraphicsPath p; v2Round(p, r, (float)(r.bottom - r.top) / 2);
        SolidBrush fb(v2c(fill)); gfx.FillPath(&fb, &p);
        if (border) { Pen pen(v2c(border), bw); gfx.DrawPath(&pen, &p); }
    };
    auto grad = [&](const RECT& r, COLORREF c1, COLORREF c2, float rad, bool halo) {
        GraphicsPath p; v2Round(p, r, rad);
        if (halo) { Pen hp(v2c(c1, 70), 4); gfx.DrawPath(&hp, &p); }
        RectF fr((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
        LinearGradientBrush lb(fr, v2c(c1), v2c(c2), LinearGradientModeForwardDiagonal);
        gfx.FillPath(&lb, &p);
    };
    auto cardLabel = [&](const RECT& c, const wchar_t* label) {
        TXT(label, { c.left + S3(12), c.top + S3(6), c.right - S3(12), c.top + S3(20) }, MUTED2, fXs, 0, false);
    };

    // ===== background + ambient glow =====
    gfx.Clear(v2c(BG));
    {
        struct GL { float cx, cy, rad; COLORREF c; int a; };
        GL glows[] = {
            { (float)cw * 0.07f, (float)-S3(30), (float)S3(420), PURPLE, 30 },
            { (float)cw * 0.96f, (float)S3(10),  (float)S3(380), CYAN,   20 },
            { (float)cw * 0.60f, (float)ch + S3(60), (float)S3(440), PINK, 16 },
        };
        for (auto& gl : glows) {
            GraphicsPath gp; gp.AddEllipse(gl.cx - gl.rad, gl.cy - gl.rad, gl.rad * 2, gl.rad * 2);
            PathGradientBrush pgb(&gp);
            pgb.SetCenterColor(v2c(gl.c, (BYTE)gl.a));
            Color sur = v2c(BG); INT sc = 1; pgb.SetSurroundColors(&sur, &sc);
            gfx.FillPath(&pgb, &gp);
        }
    }

    // ===== topbar =====
    {
        Pen ln(v2c(LINE), 1); gfx.DrawLine(&ln, 0.0f, (REAL)S3(48) - 0.5f, (REAL)cw, (REAL)S3(48) - 0.5f);
        RECT logo = { S3(14), S3(11), S3(37), S3(37) };
        grad(logo, INDIGO, PINK, (REAL)S3(5), false);
        TXT(L"\u266b", logo, WHITE, fSm, 1, false);
        TXT(L"ACE\u00b7STEP STUDIO", { S3(46), S3(7), S3(320), S3(27) }, TEXT, fBig, 0, false);
        TXT(L"neural music generation", { S3(46), S3(26), S3(320), S3(42) }, MUTED2, fXs, 0, false);
        auto winbtn = [&](const RECT& r, const wchar_t* label, int id, COLORREF col) {
            bool hov = (g_aceHov == id);
            pill(r, hov ? CARD2 : BG, hov ? LINE : BG, 1);
            if (hov) { GraphicsPath p; v2Round(p, r, (float)(r.bottom - r.top) / 2); Pen pen(v2c(LINE), 1); gfx.DrawPath(&pen, &p); }
            TXT(label, r, col, fSm, 1, false);
        };
        winbtn(R.xClose, L"\u2715", AH_XCLOSE, MUTED);
        winbtn(R.xMax, g_aceMaximized ? L"RES" : L"MAX", AH_MAX, MUTED);
        winbtn(R.v2Btn, g_aceUiMode == 0 ? L"V1" : (g_aceUiMode == 1 ? L"V2" : L"V3"), AH_UITOGL, g_aceUiMode ? AMBER : MUTED);
        auto engp = [&](const RECT& r, const wchar_t* lbl, int id, bool on) {
            bool hov = (g_aceHov == id);
            pill(r, on ? RGB(24, 30, 44) : (hov ? CARD2 : CARD), on ? CYAN : LINE, 1);
            TXT(lbl, r, on ? TEXT : MUTED2, fXs, 1, false);
        };
        engp(R.engPy, L"PY", AH_ENGPY, g_aceEngine == 0);
        engp(R.engCpp, L"C++", AH_ENGCPP, g_aceEngine == 1);
        { bool hov = (g_aceHov == AH_SETUP); pill(R.setupBtn, hov ? CARD2 : CARD, hov ? LINE : LINE, 1);
          TXT(L"SETUP", R.setupBtn, hov ? TEXT : MUTED2, fXs, 1, false); }
        { bool hov = (g_aceHov == AH_V3ZOUT); pill(R.zOut, hov ? CARD2 : CARD, hov ? LINE : LINE, 1);
          TXT(L"\u2212", R.zOut, hov ? TEXT : MUTED2, fBig, 1, false); }
        { wchar_t pct[16]; swprintf(pct, 16, L"%d%%", (int)(g_aceV3Scale * 100 + 0.5f));
          TXT(pct, R.zLbl, MUTED2, fXs, 1, false); }
        { bool hov = (g_aceHov == AH_V3ZIN); pill(R.zIn, hov ? CARD2 : CARD, hov ? LINE : LINE, 1);
          TXT(L"+", R.zIn, hov ? TEXT : MUTED2, fBig, 1, false); }
    }

    // ===== left column: creation =====
    card(R.titleCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.titleCard, L"TITLE  (optional \u2014 names the file)");
    card(R.promptCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.promptCard, L"PROMPT");
    card(R.lyricCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.lyricCard, L"LYRICS  (empty = auto)");

    card(R.modelCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.modelCard, L"MODEL & OPTIONS");
    auto tier = [&](const RECT& r, const wchar_t* t, const wchar_t* sub, bool active) {
        if (active) grad(r, INDIGO, PURPLE, (float)S3(6), true);
        else card(r, CARD2, (float)S3(6), LINE, 1);
        TXT(t, { r.left + S3(9), r.top + S3(3), r.right - S3(6), r.top + S3(16) }, active ? WHITE : TEXT, fSm, 0, false);
        TXT(sub, { r.left + S3(9), r.top + S3(16), r.right - S3(6), r.bottom - S3(2) }, active ? WHITE : MUTED, fXs, 0, true);
    };
    tier(R.tierFast, L"FAST", L"2B turbo \u00b7 drafts", g_aceTier == 0);
    tier(R.tierQual, L"QUALITY", L"4B XL \u00b7 richer", g_aceTier == 1);
    auto check = [&](const RECT& r, const wchar_t* label, bool on) {
        pill(r, on ? RGB(20, 40, 52) : CARD2, on ? CYAN : LINE, 1);
        int dy = (r.top + r.bottom) / 2;
        SolidBrush db(v2c(on ? CYAN : MUTED2));
        gfx.FillEllipse(&db, (REAL)(r.left + S3(8)), (REAL)(dy - S3(2.5)), (REAL)S3(5), (REAL)S3(5));
        TXT(label, { r.left + S3(17), r.top, r.right - S3(4), r.bottom }, on ? TEXT : MUTED, fXs, 0, false);
    };
    check(R.think, L"THINKING", g_aceThink);
    check(R.instr, L"INSTRUMENTAL", g_aceInstr);
    auto optbtn = [&](const RECT& r, const wchar_t* label, int id, bool active, COLORREF col) {
        bool hov = (g_aceHov == id);
        pill(r, hov ? CARD2 : CARD, active ? col : LINE, 1);
        TXT(label, r, active ? WHITE : (hov ? TEXT : MUTED), fXs, 1, false);
    };
    { wchar_t b[64]; swprintf(b, 64, L"DUR %s", ACE_DURS[g_aceDurIdx]); optbtn(R.durBtn, b, AH_DUR, false, INDIGO); }
    { wchar_t b[64]; swprintf(b, 64, L"OFF %s", ACE_OFFS[g_aceOffIdx]); optbtn(R.offBtn, b, AH_OFF, false, INDIGO); }
    optbtn(R.remixBtn, g_aceRemixSrc.empty() ? L"REMIX" : L"\u266a REMIX", AH_REMIX, !g_aceRemixSrc.empty(), PINK);
    if (!g_aceRemixSrc.empty()) optbtn(R.remixClr, L"\u2715", AH_REMIX_CLR, false, RED);
    {
        bool genActive = g_aceAlive && g_aceSt.state == "generating";
        bool hov = (g_aceHov == AH_GEN);
        if (genActive)      grad(R.genBtn, PURPLE, PINK, (float)S3(9), true);
        else if (hov)       grad(R.genBtn, INDIGO, PURPLE, (float)S3(9), true);
        else                grad(R.genBtn, INDIGO, PINK, (float)S3(9), false);
        TXT(g_aceRemixSrc.empty() ? L"GENERATE" : L"GENERATE \u00b7 REMIX", R.genBtn, WHITE, fBig, 1, false);
    }

    // ===== right column: results =====
    // RESULT card (NOW)
    card(R.resultCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.resultCard, L"NOW");
    {
        int nq = 0, nd = 0;
        for (const auto& r : g_aceJobs) { if (r.state == "done") nd++; else if (r.state == "queued") nq++; }
        const AceJobRow* act = nullptr;
        for (const auto& r : g_aceJobs) if (r.state == "generating") { act = &r; break; }
        if (!act) for (const auto& r : g_aceJobs) if (r.state == "queued") { act = &r; break; }
        bool busy = g_aceAlive && (g_aceSt.state == "generating" || g_aceSt.state == "loading" || g_aceSt.state == "boot");
        std::wstring state, title; COLORREF scol = MUTED2; wchar_t glyph = L'\u2014'; int pct = 0;
        if (act && act->state == "generating") { state = L"GENERATING"; glyph = L'\u25b8'; scol = CYAN; title = u8tow(act->text.c_str()); pct = act->pct; }
        else if (busy && g_aceSt.state == "generating") { state = L"GENERATING"; glyph = L'\u25b8'; scol = CYAN; pct = g_aceSt.pct; title = g_aceSt.desc.empty() ? L"" : u8tow(g_aceSt.desc.c_str()); }
        else if (busy) { state = L"LOADING"; glyph = L'\u25cc'; scol = AMBER; title = g_aceSt.desc.empty() ? L"loading models\u2026" : u8tow(g_aceSt.desc.c_str()); }
        else if (act && act->state == "queued") { state = L"IN QUEUE"; glyph = L'\u2022'; scol = AMBER; title = u8tow(act->text.c_str()); }
        else if (g_aceAlive && g_aceSt.state == "error") { state = L"ERROR"; glyph = L'\u2715'; scol = RED; title = g_aceSt.desc.empty() ? L"last run failed" : u8tow(g_aceSt.desc.c_str()); }
        else {
            const AceJobRow* fr = nullptr;
            for (const auto& r : g_aceJobs) if (r.state == "failed" || r.state == "error") { fr = &r; break; }
            if (fr) { state = L"FAILED"; glyph = L'\u2715'; scol = RED; title = u8tow(fr->text.c_str()); }
            else { state = L"IDLE"; title = L"ready \u2014 queue a song with GENERATE"; }
        }
        bool active = (state != L"IDLE");
        std::wstring l1; l1 += glyph; l1 += L"  "; l1 += state; if (!title.empty()) { l1 += L"   "; l1 += title; }
        TXT(l1.c_str(), { R.nowBar.left, R.nowBar.top, R.nowBar.right, R.nowBar.top + S3(18) }, scol, fSm, 0, true);
        // progress track (gradient fill)
        RECT pb = { R.nowBar.left, R.nowBar.bottom - S3(13), R.nowBar.left + (R.nowBar.right - R.nowBar.left) - S3(52), R.nowBar.bottom - S3(2) };
        card(pb, BG, (float)S3(3), LINE, 1);
        int pw = pb.right - pb.left - S3(2);
        int fw = pct > 0 ? pw * (pct > 100 ? 100 : pct) / 100 : 0;
        if (fw > 0) { RECT fr2 = { pb.left + S3(1), pb.top + S3(1), pb.left + S3(1) + fw, pb.bottom - S3(1) };
            GraphicsPath p; v2Round(p, fr2, S3(2));
            RectF frf((REAL)fr2.left, (REAL)fr2.top, (REAL)(fr2.right - fr2.left), (REAL)(fr2.bottom - fr2.top));
            LinearGradientBrush lb(frf, v2c(CYAN), v2c(PINK), LinearGradientModeHorizontal);
            gfx.FillPath(&lb, &p); }
        { wchar_t b[8]; swprintf(b, 8, L"%d%%", pct);
          TXT(b, { pb.right + S3(6), pb.top - S3(2), pb.right + S3(46), pb.bottom + S3(2) }, active ? TEXT : MUTED2, fXs, 0, false); }
        { wchar_t cb[40]; swprintf(cb, 40, L"%d queued \u00b7 %d done", nq, nd);
          TXT(cb, { pb.right + S3(50), pb.top - S3(2), R.nowBar.right, pb.bottom + S3(2) }, MUTED2, fXs, 2, true); }
    }

    // QUEUE card (generated takes)
    card(R.queueCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.queueCard, L"GENERATED");
    if (g_aceJobs.empty()) {
        TXT(L"nothing generated yet \u2014 hits will appear here", { R.queueCard.left + S3(14), R.queueCard.top + S3(34), R.queueCard.right - S3(14), R.queueCard.top + S3(56) }, MUTED2, fXs, 0, true);
    }
    for (int i = 0; i < 6 && i < (int)g_aceJobs.size(); i++) {
        const AceJobRow& r = g_aceJobs[i];
        bool sel = (i == g_aceSel);
        RECT rr = R.row[i];
        if (sel) card({ rr.left - S3(4), rr.top - S3(1), R.rowLtx[i].right + S3(4), rr.bottom + S3(1) }, CARD2, (float)S3(5), PURPLE, 1);
        COLORREF tc = MUTED2;
        if (r.state == "generating") tc = CYAN; else if (r.state == "queued") tc = AMBER;
        else if (r.state == "failed" || r.state == "error") tc = RED; else if (r.playable) tc = GREEN;
        RECT tick = { rr.left - S3(1), rr.top + S3(3), rr.left + S3(1), rr.bottom - S3(3) };
        { SolidBrush tb(v2c(tc)); GraphicsPath tp; v2Round(tp, tick, S3(1)); gfx.FillPath(&tb, &tp); }
        std::wstring line; COLORREF col = MUTED;
        if (r.state == "generating") { wchar_t b[24]; swprintf(b, 24, L"GENERATING %d%%", r.pct); line = std::wstring(L"\u25b8 ") + b + L"  \u00b7  " + u8tow(r.text.c_str()); col = CYAN; }
        else if (r.state == "queued") { line = L"\u2022 QUEUED  \u00b7  " + u8tow(r.text.c_str()); col = AMBER; }
        else if (r.state == "failed" || r.state == "error") { line = L"\u2715 FAILED  \u00b7  " + u8tow(r.text.c_str()); col = RED; }
        else { line = u8tow(r.text.c_str()); col = sel ? TEXT : MUTED; }
        TXT(line.c_str(), { rr.left + S3(8), rr.top, rr.right, rr.bottom }, col, fXs, 0, true);
        if (r.playable) {
            bool isSrc = !g_aceRemixSrc.empty() && r.file == g_aceRemixSrc;
            auto ab = [&](const RECT& br, const wchar_t* lbl, int id, bool act, COLORREF ac) {
                bool hov = (g_aceHov == id);
                pill(br, act ? ac : (hov ? CARD2 : BG), act ? ac : (hov ? LINE : BG), 1);
                TXT(lbl, br, act ? WHITE : (hov ? TEXT : MUTED2), fXs, 1, false);
            };
            ab(R.rowAdd[i],  L"ADD",  AH_ADD0 + i,  false, INDIGO);
            ab(R.rowPlay[i], L"PLAY", AH_PLAY0 + i, false, INDIGO);
            ab(R.rowLyr[i],  L"LYR",  AH_LYR0 + i,  false, CYAN);
            ab(R.rowPrm[i],  L"PRM",  AH_PRM0 + i,  false, CYAN);
            ab(R.rowSng[i],  L"SNG",  AH_SNG0 + i,  isSrc, PINK);
            if (g_ltxOk) ab(R.rowLtx[i], L"LTX", AH_LTX0 + i, false, AMBER);
        }
    }

    // CONSOLE card (log + engine settings)
    card(R.consoleCard, CARD, (float)S3(7), LINE, 1);
    cardLabel(R.consoleCard, L"CONSOLE");
    {
        std::wstring log; COLORREF lc = MUTED;
        if (!g_aceNote.empty() && GetTickCount() < g_aceNoteUntil) { log = g_aceNote; lc = TEXT; }
        else if (g_aceAlive && !g_aceSt.desc.empty()) { log = u8tow(g_aceSt.desc.c_str()); lc = g_aceAlive ? MUTED : RED; }
        else if (!g_aceAlive) { log = L"worker offline \u2014 open SETUP to check models"; lc = RED; }
        else { log = L"engine idle \u2014 output will stream here"; }
        TXT(log.c_str(), { R.consoleCard.left + S3(14), R.consoleCard.top + S3(24), R.consoleCard.right - S3(14), R.consoleCard.top + S3(46) }, lc, fXs, 0, true);
    }
    auto setpill = [&](const RECT& r, const wchar_t* lbl, bool on, int id) {
        bool hov = (g_aceHov == id);
        pill(r, on ? RGB(20, 40, 52) : (hov ? CARD2 : CARD), on ? CYAN : LINE, 1);
        TXT(lbl, r, on ? TEXT : MUTED2, fXs, 1, false);
    };
    setpill(R.ramCache, L"RAM CACHE", g_aceRamCache != 0, AH_RAMCACHE);
    setpill(R.freeIdle, L"FREE IDLE", g_aceFreeIdle != 0, AH_FREEIDLE);
    setpill(R.orch, L"ORCH", g_aceOrch != 0, AH_ORCH);

    // ===== model setup overlay (V3) =====
    {
        DlSnap ds = dlSnapshot();
        if (ds.active || g_aceMissing || g_aceWizForced) {
            RECT panel = { S3(8), S3(46), cw - S3(8), ch - S3(8) };
            card(panel, BG2, (float)S3(9), PURPLE, 1);
            TXT(L"MODEL SETUP", R.wizTitle, TEXT, fBig, 0, false);
            auto sect3 = [&](const RECT& rr, const wchar_t* t) { TXT(t, rr, MUTED, fXs, 0, false); };
            auto pathl3 = [&](const RECT& rr, const std::wstring& pth) { TXT(pth.empty() ? L"..." : pth.c_str(), rr, MUTED2, fXs, 0, true); };
            auto wb3 = [&](const RECT& r, const wchar_t* lbl, int id, bool act) {
                bool hov = (g_aceHov == id);
                pill(r, act ? RGB(24, 30, 44) : (hov ? CARD2 : CARD), act ? CYAN : LINE, 1);
                TXT(lbl, r, act ? TEXT : MUTED, fXs, 1, false);
            };
            sect3(R.wizPyLbl, L"PY ENGINE  (fast / quality tiers)");
            pathl3(R.wizPyPath, g_aceModelsDir);
            wb3(R.wizFolder, L"LOCATE", AH_WFOLDER, false);
            wb3(R.wizFast, L"DOWNLOAD FAST", AH_WFAST, ds.active);
            wb3(R.wizQual, L"DOWNLOAD QUALITY", AH_WQUAL, ds.active);
            sect3(R.wizOnnxLbl, L"C++ ENGINE  (ONNX internal)");
            pathl3(R.wizOnnxPath, g_aceOnnxDir);
            wb3(R.wizLocOnnx, L"LOCATE", AH_WLOC_ONNX, false);
            wb3(R.wizDlOnnx, L"DOWNLOAD C++", AH_WDL_ONNX, ds.active);
            wb3(R.wizCompute, g_cppGpu ? L"COMPUTE: GPU" : L"COMPUTE: CPU", AH_WCOMPUTE, g_cppGpu != 0);
            {
                std::wstring stat; COLORREF sc = TEXT;
                if (ds.active) { wchar_t b[192]; swprintf(b, 192, L"downloading %s  %d%%", wtou8(ds.target).c_str(), ds.pct); stat = b; }
                else if (!ds.err.empty()) { stat = L"error: " + ds.err; sc = RED; }
                else { stat = (g_aceMissing ? L"PY: missing models" : std::wstring(L"PY: ready")) + L"      C++: " + (g_aceOnnxReport.empty() ? std::wstring(L"...") : g_aceOnnxReport); }
                if (g_cppGpu && !acecpp::gpuActive()) stat += L"      (GPU fell back to CPU)";
                TXT(stat.c_str(), R.wizStatus, sc, fXs, 0, true);
                if (ds.active) {
                    std::wstring note = ds.currentFile;
                    if (ds.bytesTotal > 0) { wchar_t b[96]; swprintf(b, 96, L"   %lld / %lld MB", ds.bytesDone/1048576, ds.bytesTotal/1048576); note += b; }
                    TXT(note.c_str(), R.wizNote, MUTED2, fXs, 0, true);
                }
            }
            card(R.wizProg, BG, (float)S3(3), LINE, 1);
            if (ds.active && ds.bytesTotal > 0) {
                int pw = R.wizProg.right - R.wizProg.left - 4;
                int fw = (int)((long long)pw * ds.bytesDone / ds.bytesTotal);
                if (fw > 0) { RECT fr = { R.wizProg.left+2, R.wizProg.top+2, R.wizProg.left+2+fw, R.wizProg.bottom-2 };
                    GraphicsPath p; v2Round(p, fr, S3(2));
                    RectF frf((REAL)fr.left, (REAL)fr.top, (REAL)(fr.right-fr.left), (REAL)(fr.bottom-fr.top));
                    LinearGradientBrush lb(frf, v2c(CYAN), v2c(PINK), LinearGradientModeHorizontal);
                    gfx.FillPath(&lb, &p); }
            }
            wb3(R.wizCancel, ds.active ? L"CANCEL" : L"CLOSE", AH_WCANCEL, false);
        }
    }
}

static LRESULT CALLBACK AceProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        HINSTANCE hi = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        g_hAceTitle = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL | ES_NOHIDESEL,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_ACE_TITLE, hi, nullptr);
        g_hAceCap = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_ACE_CAP, hi, nullptr);
        g_hAceLrc = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_ACE_LRC, hi, nullptr);
        if (g_hAceTitle) { ShowWindow(g_hAceTitle, SW_SHOW); SetWindowPos(g_hAceTitle, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
        if (g_hAceCap) { ShowWindow(g_hAceCap, SW_SHOW); SetWindowPos(g_hAceCap, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
        if (g_hAceLrc) { ShowWindow(g_hAceLrc, SW_SHOW); SetWindowPos(g_hAceLrc, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
        acePlaceEdits();
        aceApplyEditFonts();
        SetTimer(hwnd, 1, 500, nullptr);
        return 0;
    }
    case WM_SHOWWINDOW:
        // Poller lifecycle follows VISIBILITY, not the toggle: the startup
        // AceVisible restore shows the studio without going through
        // toggleStudio — the poller must run there too (or takes/status
        // stay frozen and the take rows are dead).
        if (wParam) {
            ace::ensureDirs();
            acePollStart();
            if (g_aceEngine == 1) {
                if (g_aceRamCache) acecpp::preloadAsync();
            } else if (g_aceRamCache) {
                ace::preloadModelsAsync();
            }
        } else {
            InterlockedIncrement(&g_acePollGen);  // hidden -> let it exit
        }
        return 0;
    case WM_TIMER: {
        // state comes from the poller thread — zero disk I/O on the UI thread
        AcePollState snap;
        acePollLock();
        snap = g_aps;
        acePollUnlock();
        g_aceSt = snap.st;
        g_aceAlive = snap.alive;
        g_aceTakes = snap.takes;
        g_aceJobs = snap.jobs;
        g_aceMissing = snap.missing;
        g_aceMissingNames = snap.missingNames;
        g_aceModelsDir = snap.modelsDir;
        g_aceOnnxDir = snap.onnxDir;
        g_aceOnnxReport = snap.onnxReport;
        aceUpdateChrome(hwnd);
        // tooltip: separate topmost popup window (EDIT children would
        // composite over anything painted into the studio window)
        if (g_aceHov != AH_NONE && !g_aceTipOn && GetTickCount() - g_aceTipT >= 450)
            g_aceTipOn = true;
        if (g_aceTipOn && g_aceHov != AH_NONE)
            aceTipShow(g_aceTipPt, aceTipFor(g_aceHov), hwnd);
        else
            aceTipHide();
        // stale-hover guard: the cursor over an EDIT child never sends the
        // parent WM_MOUSEMOVE — re-derive hover from the real cursor
        {
            POINT cp2;
            GetCursorPos(&cp2);
            ScreenToClient(hwnd, &cp2);
            RECT wr2;
            GetWindowRect(hwnd, &wr2);
            bool inside = cp2.x >= 0 && cp2.y >= 0 &&
                          cp2.x < wr2.right - wr2.left && cp2.y < wr2.bottom - wr2.top;
            int h2 = inside ? aceHitAtMode(cp2) : AH_NONE;
            if (inside) g_aceTipPt = cp2;  // real cursor is authoritative —
                                           // WM_MOUSEMOVE can coalesce/never arrive
            if (h2 != g_aceHov) {
                g_aceHov = h2;
                g_aceTipT = GetTickCount();
                g_aceTipOn = false;
                aceTipHide();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SIZE:
        acePlaceEdits();
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wParam;
        if (g_aceUiMode >= 1) {   // V2/V3: dark input wells to match the fancy theme
            SetTextColor(dc, RGB(238, 241, 247));
            SetBkColor(dc, RGB(13, 16, 23));
            return (LRESULT)brushFor(RGB(13, 16, 23));
        }
        SetTextColor(dc, theme::TEXT);
        SetBkColor(dc, theme::LED_BG);
        return (LRESULT)brushFor(theme::LED_BG);
    }
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        g_aceTipPt = pt;
        int h = aceHitAtMode(pt);
        if (h != g_aceHov) {
            g_aceHov = h;
            g_aceTipT = GetTickCount();
            g_aceTipOn = false;
            aceTipHide();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        aceClick(aceHitAtMode(pt));
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        int h = aceHitAtMode(pt);
        if (h >= AH_ROW0 && h < AH_ADD0) aceTakePlay(h - AH_ROW0);
        return 0;
    }
    case WM_NCHITTEST: {
        POINT sp = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT wr; GetWindowRect(hwnd, &wr);
        // header buttons live inside the drag strip - they must win
        POINT cl = { sp.x - wr.left, sp.y - wr.top };
        if (g_aceUiMode == 2) {
            AceRectsV3 R3; aceRectsV3(R3);
            if (PtInRect(&R3.xClose, cl) || PtInRect(&R3.xMax, cl) || PtInRect(&R3.v2Btn, cl) ||
                PtInRect(&R3.setupBtn, cl) || PtInRect(&R3.engPy, cl) || PtInRect(&R3.engCpp, cl) ||
                PtInRect(&R3.zIn, cl) || PtInRect(&R3.zOut, cl) || PtInRect(&R3.zLbl, cl)) return HTCLIENT;
        } else {
            AceRects R; aceRects(R);
            if (PtInRect(&R.xClose, cl) || PtInRect(&R.xMax, cl) || PtInRect(&R.v2Btn, cl)) return HTCLIENT;
        }
        if (sp.y >= wr.top && sp.y < wr.top + S(16) && sp.x >= wr.left && sp.x < wr.right)
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOVING:
        onSatelliteMoved(hwnd);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_PRINTCLIENT:
        if (g_aceUiMode == 2) acePaintAllV3((HDC)wParam); else if (g_aceUiMode == 1) acePaintAllV2((HDC)wParam); else acePaintAll((HDC)wParam);  // offscreen capture (PrintWindow)
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        // double-buffered: paint into a memory bitmap, one BitBlt —
        // no flicker from the timer-driven repaints
        static HDC s_mdc = nullptr;
        static HBITMAP s_mbmp = nullptr;
        static int s_mw = 0, s_mh = 0;
        RECT cr2;
        GetClientRect(hwnd, &cr2);
        if (!s_mdc) s_mdc = CreateCompatibleDC(dc);
        if (s_mw != cr2.right || s_mh != cr2.bottom) {
            if (s_mbmp) DeleteObject(s_mbmp);
            s_mbmp = CreateCompatibleBitmap(dc, cr2.right, cr2.bottom);
            s_mw = cr2.right; s_mh = cr2.bottom;
            SelectObject(s_mdc, s_mbmp);
        }
        if (g_aceUiMode == 2) acePaintAllV3(s_mdc); else if (g_aceUiMode == 1) acePaintAllV2(s_mdc); else acePaintAll(s_mdc);
        BitBlt(dc, 0, 0, cr2.right, cr2.bottom, s_mdc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void toggleStudio() {
    g.aceVisible = !g.aceVisible;
    if (g.hAce) {
        if (g.aceVisible) {
            ace::ensureDirs();
            g_aceMissing = aceFastSetMissing();
            g_aceModelsDir = ace::dirModels();
            acePlaceEdits();
            aceUpdateChrome(g.hAce);
            acePollStart();   // background state poller — J: I/O never touches the UI thread
            int bw, bh;
            if (g_aceUiMode == 2) aceV3Size(bw, bh); else { bw = S(ACEW); bh = S(aceH()); }
            SetWindowPos(g.hAce, nullptr, g.aceX, g.aceY, bw, bh, SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(g.hAce, SW_SHOW);
            if (g_aceMaximized) aceSetMaximized(true);
            SetTimer(g.hAce, 1, 500, nullptr);
            if (g_aceEngine == 0) ace::startWorker(nullptr);  // warm the worker (python mode)
        } else {
            KillTimer(g.hAce, 1);
            ShowWindow(g.hAce, SW_HIDE);
            aceTipHide();
            InterlockedIncrement(&g_acePollGen);  // let the poller exit on its own
        }
    }
    dockFollowAll();
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

// ---------------------------------------------------------------------
// UI scale modes: 1x / 2x / 3x for every satellite window (the player
// itself stays 1x — its fonts are the separate pf* set).
// ---------------------------------------------------------------------
static void resizeSatellites() {
    RECT r;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    auto fit = [&](RECT& rr, int w, int h) {
        if (rr.left + w > sw - 4) rr.left = sw - 4 - w;
        if (rr.left < 4) rr.left = 4;
        if (rr.top + h > sh - 4) rr.top = sh - 4 - h;
        if (rr.top < 4) rr.top = 4;
    };
    if (g.hPlayer && IsWindow(g.hPlayer)) {
        GetWindowRect(g.hPlayer, &r); fit(r, S(PW), S(PH));
        SetWindowPos(g.hPlayer, nullptr, r.left, r.top, S(PW), S(PH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hList && IsWindow(g.hList)) {
        GetWindowRect(g.hList, &r); fit(r, S(g.listW), S(g.listH));
        SetWindowPos(g.hList, nullptr, r.left, r.top, S(g.listW), S(g.listH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hViz && IsWindow(g.hViz)) {
        GetWindowRect(g.hViz, &r); fit(r, S(VIZ_CW), S(VIZ_CH));
        SetWindowPos(g.hViz, nullptr, r.left, r.top, S(VIZ_CW), S(VIZ_CH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hVizWave && IsWindow(g.hVizWave)) {
        GetWindowRect(g.hVizWave, &r); fit(r, S(WAVE_CW), S(WAVE_CH));
        SetWindowPos(g.hVizWave, nullptr, r.left, r.top, S(WAVE_CW), S(WAVE_CH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hDrop && IsWindow(g.hDrop) && !dropviz::isFullscreen()) {
        GetWindowRect(g.hDrop, &r); fit(r, S(g.dropW), S(g.dropH));
        SetWindowPos(g.hDrop, nullptr, r.left, r.top, S(g.dropW), S(g.dropH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hEq && IsWindow(g.hEq)) {
        GetWindowRect(g.hEq, &r); fit(r, S(EQW), S(EQH));
        SetWindowPos(g.hEq, nullptr, r.left, r.top, S(EQW), S(EQH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hArt && IsWindow(g.hArt)) {
        GetWindowRect(g.hArt, &r); fit(r, S(ARTW), S(ATH));
        SetWindowPos(g.hArt, nullptr, r.left, r.top, S(ARTW), S(ATH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hSkins && IsWindow(g.hSkins)) {
        GetWindowRect(g.hSkins, &r); fit(r, S(SKNW), S(SKNH));
        SetWindowPos(g.hSkins, nullptr, r.left, r.top, S(SKNW), S(SKNH), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g.hAce && IsWindow(g.hAce)) {
        GetWindowRect(g.hAce, &r); fit(r, S(ACEW), S(aceH()));
        SetWindowPos(g.hAce, nullptr, r.left, r.top, S(ACEW), S(aceH()), SWP_NOZORDER | SWP_NOACTIVATE);
        acePlaceEdits();  // reposition the studio's EDIT children
    }
    dockFollowAll();
}

static void cycleUiScale() {
    g_uiScale = (g_uiScale % 3) + 1;   // 1 -> 2 -> 3 -> 1
    recreateScaledFonts();
    // EDIT controls keep the font they were given at creation — re-point them
    aceApplyEditFonts();
    resizeSatellites();
    saveSettings();
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hViz) InvalidateRect(g.hViz, nullptr, FALSE);
    if (g.hEq) InvalidateRect(g.hEq, nullptr, FALSE);
    if (g.hArt) InvalidateRect(g.hArt, nullptr, FALSE);
    if (g.hSkins) InvalidateRect(g.hSkins, nullptr, FALSE);
    if (g.hAce) InvalidateRect(g.hAce, nullptr, FALSE);
}

// ---------------------------------------------------------------------
// fonts & entry point
// ---------------------------------------------------------------------
static HFONT makeFont(int height, const wchar_t* face, int weight, bool italic) {
    LOGFONTW lf = {};
    lf.lfHeight = height;
    lf.lfWeight = weight;
    lf.lfItalic = italic ? TRUE : FALSE;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_PRECIS;
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    lf.lfQuality = ANTIALIASED_QUALITY;
    lf.lfPitchAndFamily = (face && (face[0] == L'C' || face[0] == L'G')) ? (DEFAULT_PITCH | FF_MODERN) : (DEFAULT_PITCH | FF_SWISS);
    wcsncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    return CreateFontIndirectW(&lf);
}

// All UI fonts live at g_uiScale — satellite set (f*) AND player set (pf*),
// plus the LED/wordmark faces. The player window itself is resized by
// resizeSatellites(); its paint reads computeLayout(), which is S()-based.
static void recreateScaledFonts() {
    if (g.fUi) DeleteObject(g.fUi);
    if (g.fSmall) DeleteObject(g.fSmall);
    if (g.fTiny) DeleteObject(g.fTiny);
    g.fUi = makeFont(-12 * g_uiScale, L"Segoe UI", FW_NORMAL, false);
    g.fSmall = makeFont(-10 * g_uiScale, L"Segoe UI", FW_NORMAL, false);
    g.fTiny = makeFont(-9 * g_uiScale, L"Segoe UI", FW_NORMAL, false);
    if (g.pfUi) DeleteObject(g.pfUi);
    if (g.pfSmall) DeleteObject(g.pfSmall);
    if (g.pfTiny) DeleteObject(g.pfTiny);
    if (g.fLed) DeleteObject(g.fLed);
    if (g.fWord) DeleteObject(g.fWord);
    g.pfUi = makeFont(-12 * g_uiScale, L"Segoe UI", FW_NORMAL, false);
    g.pfSmall = makeFont(-10 * g_uiScale, L"Segoe UI", FW_NORMAL, false);
    g.pfTiny = makeFont(-9 * g_uiScale, L"Segoe UI", FW_NORMAL, false);
    g.fLed = makeFont(-11 * g_uiScale, L"Consolas", FW_BOLD, false);
    g.fWord = makeFont(-16 * g_uiScale, L"Georgia", FW_BOLD, true);
}

// V3 studio fonts scale with g_aceV3Scale (decimal), fully independent of g_uiScale.
static void recreateV3Fonts() {
    if (g.fUi3) DeleteObject(g.fUi3);
    if (g.fSmall3) DeleteObject(g.fSmall3);
    if (g.fTiny3) DeleteObject(g.fTiny3);
    g.fUi3    = makeFont(-(int)(12.0f * g_aceV3Scale + 0.5f), L"Segoe UI", FW_NORMAL, false);
    g.fSmall3 = makeFont(-(int)(10.0f * g_aceV3Scale + 0.5f), L"Segoe UI", FW_NORMAL, false);
    g.fTiny3  = makeFont(-(int)(9.0f * g_aceV3Scale + 0.5f), L"Segoe UI", FW_NORMAL, false);
}
// Point the studio EDIT children at the right font for the current UI mode.
static void aceApplyEditFonts() {
    HFONT f = (g_aceUiMode == 2 && g.fUi3) ? g.fUi3 : g.fUi;
    if (g_hAceTitle) SendMessageW(g_hAceTitle, WM_SETFONT, (WPARAM)f, TRUE);
    if (g_hAceCap)   SendMessageW(g_hAceCap,   WM_SETFONT, (WPARAM)f, TRUE);
    if (g_hAceLrc)   SendMessageW(g_hAceLrc,   WM_SETFONT, (WPARAM)f, TRUE);
}

// Shutdown watchdog — see the exit block in wWinMain.
static DWORD WINAPI exitWatchdog(LPVOID) {
    Sleep(10000);
    logLine(L"exit: WATCHDOG fired - cleanup hung, force exit");
    ExitProcess(0);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    logLine(L"[boot] wWinMain entered");
    // Single instance: a second launch would double the audio and fight over
    // the ini/playlist. If one is already running, focus it and exit.
    g_instanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\MEQUAVAMP_SingleInstance");
    if (g_instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        logLine(L"[boot] GUARD FIRED - another instance holds the lock; exiting");
        CloseHandle(g_instanceMutex);
        g_instanceMutex = nullptr;
        HWND existing = FindWindowW(L"MqvPlayer", nullptr);
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return 0;
    }
    logLine(L"[boot] first instance - proceeding to init");

    g.iniPath = appDataDir() + L"\\mequavamp.ini";
    g.plPath = appDataDir() + L"\\playlist.mqp";

    g.fLed = makeFont(-11, L"Consolas", FW_BOLD, false);
    g.pfUi = makeFont(-12, L"Segoe UI", FW_NORMAL, false);
    g.pfSmall = makeFont(-10, L"Segoe UI", FW_NORMAL, false);
    g.pfTiny = makeFont(-9, L"Segoe UI", FW_NORMAL, false);
    g.fWord = makeFont(-16, L"Georgia", FW_BOLD, true);

    loadSettings();
    recreateScaledFonts();  // satellite fonts at the persisted UI scale
    recreateV3Fonts();      // V3 studio fonts at its own decimal scale
    CreateThread(nullptr, 0, ltxProbeThread, nullptr, 0, nullptr);  // ltx-strata presence probe
    web::loadConfig();
    artGdiplusStartup();

    HICON hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.hIcon = hIcon;
    wc.hIconSm = hIcon;

    wc.lpfnWndProc = PlayerProc;
    wc.lpszClassName = L"MqvPlayer";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = ListProc;
    wc.lpszClassName = L"MqvList";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = VizProc;
    wc.lpszClassName = L"MqvViz";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = WaveProc;
    wc.lpszClassName = L"MqvVizWave";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = EqProc;
    wc.lpszClassName = L"MqvEq";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = ArtProc;
    wc.lpszClassName = L"MqvArt";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = SkinsProc;
    wc.lpszClassName = L"MqvSkins";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = AceProc;
    wc.lpszClassName = L"MqvAce";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = DropProc;
    wc.lpszClassName = L"MqvDrop";
    RegisterClassExW(&wc);

    g.hPlayer = CreateWindowExW(0, L"MqvPlayer", L"MEQUAVAMP",
        WS_POPUP | WS_MINIMIZEBOX,
        g.startX, g.startY, S(PW), S(PH), nullptr, nullptr, hInst, nullptr);
    if (!g.hPlayer) return 1;

    g.noAudio = !g.engine.init(g.hPlayer, WM_MQ_STREAMEND);
    g.engine.setVolume(g.volume / 100.0f);
    loadEqSettings();

    g.hList = CreateWindowExW(0, L"MqvList", L"MEQUAVAMP Playlist",
        WS_POPUP,
        g.listX, g.listY, S(g.listW), S(g.listH), nullptr, nullptr, hInst, nullptr);

    g.hViz = CreateWindowExW(0, L"MqvViz", L"MEQUAVAMP Visualizer",
        WS_POPUP,
        g.vizX, g.vizY, S(VIZ_CW), S(VIZ_CH), nullptr, nullptr, hInst, nullptr);

    g.hVizWave = CreateWindowExW(0, L"MqvVizWave", L"MEQUAVAMP Waveform",
        WS_POPUP,
        g.waveX, g.waveY, S(WAVE_CW), S(WAVE_CH), nullptr, nullptr, hInst, nullptr);

    g.hDrop = CreateWindowExW(0, L"MqvDrop", L"MEQUAVAMP MEGADROP",
        WS_POPUP,
        g.dropX, g.dropY, S(g.dropW), S(g.dropH), nullptr, nullptr, hInst, nullptr);
    if (g.hDrop && g.dropVisible) ShowWindow(g.hDrop, SW_SHOW);

    g.hEq = CreateWindowExW(0, L"MqvEq", L"MEQUAVAMP Equalizer",
        WS_POPUP | WS_MINIMIZEBOX,
        g.eqX, g.eqY, S(EQW), S(EQH), nullptr, nullptr, hInst, nullptr);

    g.hArt = CreateWindowExW(0, L"MqvArt", L"MEQUAVAMP Album Art",
        WS_POPUP | WS_MINIMIZEBOX,
        g.artX, g.artY, S(ARTW), S(ATH), nullptr, nullptr, hInst, nullptr);

    {   // keep the editor fully on-screen regardless of saved pos / screen size
        int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        if (g.skinX + S(SKNW) > sw - 8) g.skinX = sw - S(SKNW) - 8;
        if (g.skinX < 8) g.skinX = 8;
        if (g.skinY + S(SKNH) > sh - 8) g.skinY = sh - S(SKNH) - 8;
        if (g.skinY < 8) g.skinY = 8;
    }
    g.hSkins = CreateWindowExW(0, L"MqvSkins", L"MEQUAVAMP Skins",
        WS_POPUP | WS_MINIMIZEBOX,
        g.skinX, g.skinY, S(SKNW), S(SKNH), nullptr, nullptr, hInst, nullptr);

    {   // studio: keep fully on-screen like the skins editor
        int sw2 = GetSystemMetrics(SM_CXSCREEN), sh2 = GetSystemMetrics(SM_CYSCREEN);
        if (g.aceX + S(ACEW) > sw2 - 8) g.aceX = sw2 - S(ACEW) - 8;
        if (g.aceX < 8) g.aceX = 8;
        if (g.aceY + S(aceH()) > sh2 - 8) g.aceY = sh2 - S(aceH()) - 8;
        if (g.aceY < 8) g.aceY = 8;
    }
    g.hAce = CreateWindowExW(0, L"MqvAce", L"MEQUAVAMP AceStep Studio",
        WS_POPUP | WS_MINIMIZEBOX | WS_CLIPCHILDREN,  // CLIPCHILDREN: EDIT kids survive the parent's full-client paint
        g.aceX, g.aceY, S(ACEW), S(aceH()), nullptr, nullptr, hInst, nullptr);

    plLoadFrom(g.plPath);
    updateListCaption();
    applyGlobalKeys();
    if (web::cfg().on) {
        std::string werr;
        if (!web::start(&werr)) logLine(L"web: start failed: " + u8tow(werr.c_str()));
    }
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    trayAdd();

    buildPresetSkins();
    loadCustomSkins();
    {
        const Skin* target = nullptr;
        for (auto& p : g_presets) if (p.name == g_pendingSkin) { target = &p; break; }
        if (!target) for (auto& c : g_customSkins) if (c.name == g_pendingSkin) { target = &c; break; }
        applySkin(target ? *target : g_presets[0]);
        for (int i = 0; i < skinsTotal(); i++)   // highlight the active skin in the editor list
            if (skinAt(i)->name == g_skin.name) { g_skinSel = i; break; }
    }

    ShowWindow(g.hPlayer, SW_SHOW);
    if (g.listVisible && g.hList) ShowWindow(g.hList, SW_SHOW);
    if (g.vizVisible && g.hViz) ShowWindow(g.hViz, SW_SHOW);
    if (g.waveVisible && g.hVizWave) ShowWindow(g.hVizWave, SW_SHOW);
    if (g.eqVisible && g.hEq) ShowWindow(g.hEq, SW_SHOW);
    if (g.artVisible && g.hArt) ShowWindow(g.hArt, SW_SHOW);
    if (g.skinsVisible && g.hSkins) ShowWindow(g.hSkins, SW_SHOW);
    if (g.aceVisible && g.hAce) { ShowWindow(g.hAce, SW_SHOW); aceApplyModeSize(); SetTimer(g.hAce, 1, 500, nullptr); }
    UpdateWindow(g.hPlayer);
    dockFollowAll();  // place any docked satellites against the player

    logLine(L"=== MEQUAVAMP 2.0 start ===");

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Hard deadline: if ANY cleanup step below hangs (a stuck join, a stalled
    // volume), the watchdog ends the process before WER records an AppHang —
    // the user-visible "the app crashed when I closed it" scenario. 10 s is
    // far beyond every bounded wait's sum, so it only ever fires on a real
    // hang; a normal exit's ExitProcess(0) below kills it first.
    CreateThread(nullptr, 0, exitWatchdog, nullptr, 0, nullptr);
    // Per-step logging: a shutdown hang (WER AppHang 05:40) left no trace of
    // where it stopped. Each step now logs on entry.
    logLine(L"exit: saveSettings");
    saveSettings();
    logLine(L"exit: web::stop");
    web::stop();
    logLine(L"exit: dl thread");
    if (g_dl.cancel) SetEvent(g_dl.cancel);
    if (g_dlThread) { WaitForSingleObject(g_dlThread, 2000); CloseHandle(g_dlThread); g_dlThread = nullptr; }
    logLine(L"exit: poller");
    InterlockedIncrement(&g_acePollGen);
    if (g_hAcePoll) { WaitForSingleObject(g_hAcePoll, 1500); CloseHandle(g_hAcePoll); g_hAcePoll = nullptr; }
    logLine(L"exit: stopWorker");
    acecpp::cancel();   // let an in-flight internal-engine job unwind
    ace::stopWorker();
    logLine(L"exit: tray");
    trayRemove();
    logLine(L"exit: engine");
    g.engine.shutdown();
    g_art.clear();
    artGdiplusShutdown();
    applyGlobalKeys(); // unregister
    if (g.fLed) DeleteObject(g.fLed);
    if (g.fUi) DeleteObject(g.fUi);
    if (g.fSmall) DeleteObject(g.fSmall);
    if (g.fTiny) DeleteObject(g.fTiny);
    if (g.pfUi) DeleteObject(g.pfUi);
    if (g.pfSmall) DeleteObject(g.pfSmall);
    if (g.pfTiny) DeleteObject(g.pfTiny);
    if (g.fWord) DeleteObject(g.fWord);
    logLine(L"=== exit ===");
    ExitProcess(0);   // safety net: never outlive the log via stragglers/destructors
    return (int)msg.wParam;
}
