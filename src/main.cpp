// MEQUAVAMP - a vampire's jukebox. Winamp-shaped, blood-dark, zero mercy
// for silence. Win32 + GDI + XAudio2 + minimp3.
#include "common.h"
#include "engine.h"
#include "decoders.h"
#include "tags.h"
#include "fft.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <random>
#include <cmath>

#define WM_MQ_STREAMEND (WM_APP + 1)
#define WM_MQ_VOICEERROR (WM_APP + 2)

constexpr int PW = 275, PH = 110;
constexpr int VIZ_CW = 275, VIZ_CH = 64;
constexpr int ROW_H = 16, LIST_BTN_H = 22;

enum Widget { W_NONE = 0, W_PREV, W_PLAY, W_PAUSE, W_STOP, W_NEXT, W_SHUF, W_REP, W_ADD, W_PL, W_VZ };

enum {
    ID_PLAYPAUSE = 1001, ID_STOP, ID_PREV, ID_NEXT, ID_ADDF, ID_ADDD,
    ID_SHUFC, ID_REPC, ID_VIZM, ID_LSTM, ID_EXIT,
    ID_LADD, ID_LDIR, ID_LDEL, ID_LCLR, ID_LSAVE, ID_LLOAD
};

struct PlEntry { std::wstring path, display; };

struct AppState {
    AudioEngine engine;
    std::vector<PlEntry> pl;
    int sel = -1, cur = -1, listTop = 0;
    bool shuffle = false;
    int repeat = 0; // 0 off, 1 all, 2 one
    std::vector<int> order;
    int orderPos = -1;
    int volume = 70;
    bool vizVisible = false, listVisible = false;
    bool noAudio = false;
    std::wstring errMsg;
    DWORD errUntil = 0;
    HWND hPlayer = nullptr, hList = nullptr, hViz = nullptr;
    HFONT fLed = nullptr, fUi = nullptr, fSmall = nullptr, fWord = nullptr;
    std::wstring iniPath, plPath;
    bool exiting = false;
    // startup geometry
    int startX = 0, startY = 0, listX = 0, listY = 0, listW = 300, listH = 300, vizX = 0, vizY = 0;
};
static AppState g;

static int g_hover = W_NONE, g_press = W_NONE;
static bool g_dragSeek = false, g_dragVol = false;
static double g_dragFrac = 0;
static int g_marq = 0;

// ---------------------------------------------------------------------
// forward decls
// ---------------------------------------------------------------------
static void playIndex(int i);
static void advance(int dir);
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
static void addFolderDialog();
static void loadPlaylistDialog();
static void toggleShuffle();
static void cycleRepeat();
static void toggleList();
static void toggleViz();
static void saveSettings();
static void setErrMsg(const std::wstring& m);

// ---------------------------------------------------------------------
// playlist logic
// ---------------------------------------------------------------------
static void setErrMsg(const std::wstring& m) {
    g.errMsg = m;
    g.errUntil = GetTickCount() + 4000;
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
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

static void playIndex(int i) {
    if (i < 0 || i >= (int)g.pl.size()) return;
    if (!g.engine.ready()) { setErrMsg(L"no audio device"); return; }
    if (!g.engine.loadAndPlay(g.pl[i].path, 0.0)) {
        setErrMsg(L"cannot play: " + g.pl[i].display);
        return;
    }
    g.cur = i;
    g.sel = i;
    for (int k = 0; k < (int)g.order.size(); k++)
        if (g.order[k] == i) { g.orderPos = k; break; }
    g_marq = 0;
    if (g.listVisible && g.hList) {
        RECT cr; GetClientRect(g.hList, &cr);
        int listH = cr.bottom - LIST_BTN_H;
        int vis = listH / ROW_H;
        if (vis < 1) vis = 1;
        if (i < g.listTop) g.listTop = i;
        else if (i >= g.listTop + vis) g.listTop = i - vis + 1;
        InvalidateRect(g.hList, nullptr, FALSE);
    }
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void stopAll() {
    g.engine.stopPlayback();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
    if (g.listVisible && g.hList) InvalidateRect(g.hList, nullptr, FALSE);
}

static void advance(int dir) {
    if (g.pl.empty()) return;
    if (g.order.empty()) rebuildOrder();
    if (g.orderPos < 0) {
        g.orderPos = 0;
    } else {
        g.orderPos += dir;
        if (g.orderPos >= (int)g.order.size()) {
            if (g.repeat == 1) g.orderPos = 0;
            else {
                g.engine.stopPlayback();
                g.cur = -1;
                g.orderPos = -1;
                InvalidateRect(g.hPlayer, nullptr, FALSE);
                if (g.listVisible && g.hList) InvalidateRect(g.hList, nullptr, FALSE);
                return;
            }
        }
        if (g.orderPos < 0) g.orderPos = (int)g.order.size() - 1;
    }
    playIndex(g.order[g.orderPos]);
}

static void trackEnded() {
    if (!g.engine.hasTrack()) return; // raced with a stop
    if (g.repeat == 2) {
        if (g.cur >= 0) playIndex(g.cur);
        return;
    }
    advance(1);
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
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void toggleViz() {
    g.vizVisible = !g.vizVisible;
    if (g.hViz) ShowWindow(g.hViz, g.vizVisible ? SW_SHOW : SW_HIDE);
    saveSettings();
    InvalidateRect(g.hPlayer, nullptr, FALSE);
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
                g.pl.push_back(en);
            }
        }
        if (nl == std::string::npos) break;
        i = nl + 1;
    }
    rebuildOrder();
    updateListCaption();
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
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
}

static void clearPlaylist() {
    if (g.pl.empty()) return;
    g.engine.stopPlayback();
    g.pl.clear();
    g.cur = -1;
    g.sel = -1;
    g.listTop = 0;
    rebuildOrder();
    plSave();
    updateListCaption();
    if (g.hList) InvalidateRect(g.hList, nullptr, FALSE);
    if (g.hPlayer) InvalidateRect(g.hPlayer, nullptr, FALSE);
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
static int iniGet(const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(L"Main", key, def, g.iniPath.c_str());
}

static void saveSettings() {
    iniSet(L"Volume", g.volume);
    iniSet(L"Shuffle", g.shuffle ? 1 : 0);
    iniSet(L"Repeat", g.repeat);
    iniSet(L"ListVisible", g.listVisible ? 1 : 0);
    iniSet(L"VizVisible", g.vizVisible ? 1 : 0);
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
        iniSet(L"LW", r.right - r.left);
        iniSet(L"LH", r.bottom - r.top);
    }
    if (g.hViz && g.vizVisible && IsWindow(g.hViz)) {
        GetWindowRect(g.hViz, &r);
        iniSet(L"VX", r.left);
        iniSet(L"VY", r.top);
    }
}

static void loadSettings() {
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    g.startX = sw - PW - 40;
    g.startY = sh - PH - 120;
    g.listX = g.startX - 320;
    g.listY = g.startY - 60;
    g.listW = 300;
    g.listH = 300;
    g.vizX = g.startX;
    g.vizY = g.startY - 92;

    g.volume = iniGet(L"Volume", 70);
    if (g.volume < 0) g.volume = 0;
    if (g.volume > 100) g.volume = 100;
    g.shuffle = iniGet(L"Shuffle", 0) != 0;
    g.repeat = iniGet(L"Repeat", 0);
    if (g.repeat < 0 || g.repeat > 2) g.repeat = 0;
    g.listVisible = iniGet(L"ListVisible", 0) != 0;
    g.vizVisible = iniGet(L"VizVisible", 0) != 0;

    int px = iniGet(L"PX", INT_MIN), py = iniGet(L"PY", INT_MIN);
    if (px != INT_MIN && py != INT_MIN) { g.startX = px; g.startY = py; }
    int lx = iniGet(L"LX", INT_MIN), ly = iniGet(L"LY", INT_MIN);
    int lw = iniGet(L"LW", INT_MIN), lh = iniGet(L"LH", INT_MIN);
    if (lx != INT_MIN && ly != INT_MIN) {
        g.listX = lx; g.listY = ly;
        if (lw > 100) g.listW = lw;
        if (lh > 100) g.listH = lh;
    }
    int vx = iniGet(L"VX", INT_MIN), vy = iniGet(L"VY", INT_MIN);
    if (vx != INT_MIN && vy != INT_MIN) { g.vizX = vx; g.vizY = vy; }
}

// ---------------------------------------------------------------------
// player layout & drawing
// ---------------------------------------------------------------------
struct Layout {
    RECT title;
    RECT bAdd, bPl, bVz;
    RECT track;
    RECT bPrev, bPlay, bPause, bStop, bNext;
    RECT timeR;
    RECT seek;
    RECT vol;
    RECT info;
    RECT bShuf, bRep;
    RECT stateR;
};

static Layout computeLayout() {
    Layout L;
    L.title = { 0, 0, PW, 15 };
    int bw = 24, bh = 12, by = 1, gap = 2;
    L.bVz = { PW - 4 - bw, by, PW - 4, by + bh };
    L.bPl = { L.bVz.left - gap - bw, by, L.bVz.left - gap, by + bh };
    L.bAdd = { L.bPl.left - gap - bw, by, L.bPl.left - gap, by + bh };
    L.track = { 4, 17, PW - 4, 31 };
    L.bPrev = { 4, 33, 22, 49 };
    L.bPlay = { 24, 33, 42, 49 };
    L.bPause = { 44, 33, 62, 49 };
    L.bStop = { 64, 33, 82, 49 };
    L.bNext = { 84, 33, 102, 49 };
    L.timeR = { 106, 33, PW - 4, 51 };
    L.seek = { 4, 53, PW - 4, 60 };
    L.vol = { 18, 64, 140, 71 };
    L.info = { 146, 62, PW - 4, 73 };
    L.bShuf = { 154, 78, 174, 90 };
    L.bRep = { 176, 78, 196, 90 };
    L.stateR = { 200, 78, PW - 4, 90 };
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
    if (PtInRect(&L.bAdd, pt)) return W_ADD;
    if (PtInRect(&L.bPl, pt)) return W_PL;
    if (PtInRect(&L.bVz, pt)) return W_VZ;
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
    case W_ADD: addFilesDialog(); break;
    case W_PL: toggleList(); break;
    case W_VZ: toggleViz(); break;
    default: break;
    }
}

static void polyFill(HDC dc, POINT* p, COLORREF col) {
    HBRUSH ob = (HBRUSH)SelectObject(dc, brushFor(col));
    Polygon(dc, p, 3);
    SelectObject(dc, ob);
}

static void drawTransport(HDC dc, RECT r, int kind, bool hov, bool prs, bool active) {
    COLORREF bg = prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.5)
                : hov ? theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.07)
                      : theme::PANEL;
    fillR(dc, r, bg);
    FrameRect(dc, &r, brushFor(theme::RED_DIM));
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    COLORREF col = active ? theme::RED_HI
                        : (hov ? theme::mix(theme::RED, RGB(255, 255, 255), 0.3) : theme::RED);
    if (prs) col = theme::mix(col, RGB(0, 0, 0), 0.35);
    POINT p[3];
    switch (kind) {
    case W_PLAY:
        p[0] = { cx - 3, cy - 5 }; p[1] = { cx - 3, cy + 5 }; p[2] = { cx + 5, cy };
        polyFill(dc, p, col);
        break;
    case W_PAUSE: {
        RECT a = { cx - 4, cy - 5, cx - 1, cy + 5 };
        RECT b = { cx + 1, cy - 5, cx + 4, cy + 5 };
        FillRect(dc, &a, brushFor(col));
        FillRect(dc, &b, brushFor(col));
        break;
    }
    case W_STOP: {
        RECT a = { cx - 4, cy - 4, cx + 4, cy + 4 };
        FillRect(dc, &a, brushFor(col));
        break;
    }
    case W_PREV: { // |<
        RECT bar = { cx - 8, cy - 5, cx - 6, cy + 5 };
        FillRect(dc, &bar, brushFor(col));
        p[0] = { cx + 1, cy - 5 }; p[1] = { cx + 1, cy + 5 }; p[2] = { cx - 4, cy };
        polyFill(dc, p, col);
        break;
    }
    case W_NEXT: { // >|
        p[0] = { cx - 1, cy - 5 }; p[1] = { cx - 1, cy + 5 }; p[2] = { cx + 4, cy };
        polyFill(dc, p, col);
        RECT bar = { cx + 6, cy - 5, cx + 8, cy + 5 };
        FillRect(dc, &bar, brushFor(col));
        break;
    }
    default: break;
    }
}

static void drawTitleBtn(HDC dc, RECT r, const wchar_t* label, bool hov, bool prs, bool active) {
    COLORREF bg = prs ? theme::mix(theme::PANEL, RGB(0, 0, 0), 0.4)
                : hov ? theme::mix(theme::PANEL2, RGB(255, 255, 255), 0.08)
                      : theme::PANEL2;
    fillR(dc, r, bg);
    FrameRect(dc, &r, brushFor(active ? theme::RED : theme::RED_DIM));
    SelectObject(dc, g.fSmall);
    SetTextColor(dc, (active || hov || prs) ? theme::RED_HI : theme::TEXT_DIM);
    DrawTextW(dc, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void drawBar(HDC dc, RECT r, double frac, bool isSeek) {
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    fillR(dc, r, theme::LED_BG);
    int w = r.right - r.left;
    int fw = (int)(frac * (double)w);
    if (fw > 0) {
        RECT f = { r.left, r.top, r.left + fw, r.bottom };
        fillR(dc, f, isSeek ? theme::RED : theme::RED_DIM);
        if (isSeek) {
            RECT f2 = { r.left, r.top, r.left + fw, r.top + 1 };
            fillR(dc, f2, theme::mix(theme::RED, RGB(255, 255, 255), 0.15));
        }
    }
    int tx = r.left + fw;
    if (tx > r.right - 2) tx = r.right - 2;
    RECT th = { tx, r.top, tx + 2, r.bottom };
    fillR(dc, th, theme::mix(theme::WHITE, theme::RED_HI, 0.35));
    FrameRect(dc, &r, brushFor(theme::PANEL2));
}

static void drawToggle(HDC dc, RECT r, const wchar_t* label, bool on) {
    fillR(dc, r, on ? theme::mix(theme::SEL_BG, theme::BG, 0.3) : theme::PANEL);
    FrameRect(dc, &r, brushFor(on ? theme::RED : theme::PANEL2));
    SelectObject(dc, g.fSmall);
    SetTextColor(dc, on ? theme::RED_HI : theme::TEXT_DIM);
    DrawTextW(dc, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void drawFangs(HDC dc, int x, int y) {
    RECT gum = { x, y, x + 26, y + 4 };
    fillR(dc, gum, theme::GUM);
    POINT f1[3] = { { x + 4, y + 4 }, { x + 10, y + 4 }, { x + 7, y + 13 } };
    POINT f2[3] = { { x + 16, y + 4 }, { x + 22, y + 4 }, { x + 19, y + 13 } };
    HBRUSH ob = (HBRUSH)SelectObject(dc, brushFor(theme::FANG));
    Polygon(dc, f1, 3);
    Polygon(dc, f2, 3);
    SelectObject(dc, ob);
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
    fillR(dc, cr, theme::BG);

    // ---- title bar ----
    fillR(dc, L.title, theme::PANEL);
    RECT tline = { 0, 15, cw, 16 };
    fillR(dc, tline, theme::RED_DIM);
    SelectObject(dc, g.fSmall);
    SetTextColor(dc, theme::RED_HI);
    RECT tt = L.title;
    tt.left = 4;
    DrawTextW(dc, L"MEQUAVAMP", -1, &tt, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    drawTitleBtn(dc, L.bAdd, L"ADD", g_hover == W_ADD, g_press == W_ADD, false);
    drawTitleBtn(dc, L.bPl, L"PL", g_hover == W_PL, g_press == W_PL, g.listVisible);
    drawTitleBtn(dc, L.bVz, L"VZ", g_hover == W_VZ, g_press == W_VZ, g.vizVisible);

    // ---- track row (marquee) ----
    std::wstring trackText;
    if (!g.errMsg.empty() && GetTickCount() < g.errUntil) trackText = g.errMsg;
    else if (g.cur >= 0 && g.cur < (int)g.pl.size()) trackText = g.pl[g.cur].display;
    else if (!g.pl.empty()) trackText = L"— playlist ready —";
    else trackText = L"add tracks, then press play";

    SelectObject(dc, g.fUi);
    SetTextColor(dc, theme::TEXT);

    int dcSave = SaveDC(dc);
    IntersectClipRect(dc, L.track.left, L.track.top, L.track.right, L.track.bottom);

    SIZE ts;
    GetTextExtentPoint32W(dc, trackText.c_str(), (int)trackText.size(), &ts);
    int avail = L.track.right - L.track.left;
    if (ts.cx <= avail) {
        DrawTextW(dc, trackText.c_str(), -1, &L.track, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    } else {
        int period = ts.cx + 60;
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

    // ---- time ----
    SelectObject(dc, g.fLed);
    SetTextColor(dc, theme::LED_TXT);
    double pos = g.engine.position(), dur = g.engine.duration();
    std::wstring tstr;
    if (g_dragSeek && dur > 0) tstr = fmtTime(g_dragFrac * dur) + L" / " + fmtTime(dur);
    else tstr = fmtTime(pos) + L" / " + fmtTime(dur);
    DrawTextW(dc, tstr.c_str(), -1, &L.timeR, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    // ---- seek + volume ----
    double sfrac = 0;
    if (dur > 0) sfrac = g_dragSeek ? g_dragFrac : (pos / dur);
    drawBar(dc, L.seek, sfrac, true);
    drawBar(dc, L.vol, g.volume / 100.0, false);
    SelectObject(dc, g.fUi);
    SetTextColor(dc, theme::TEXT_DIM);
    RECT note = { 4, 62, 17, 73 };
    DrawTextW(dc, L"\u266A", -1, &note, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // ---- codec info ----
    SelectObject(dc, g.fSmall);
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
    } else {
        info = g.noAudio ? L"NO AUDIO DEVICE" : L"MEQUAVAMP v1.0";
    }
    DrawTextW(dc, info.c_str(), -1, &L.info, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    // ---- bottom: fangs, wordmark, toggles, state ----
    drawFangs(dc, 6, 80);
    SelectObject(dc, g.fWord);
    RECT wr = { 34, 73, 152, 95 };
    SetTextColor(dc, RGB(70, 4, 8));
    RECT g1 = { wr.left + 1, wr.top + 1, wr.right + 1, wr.bottom + 1 };
    DrawTextW(dc, L"MEQUAVAMP", -1, &g1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RECT g2 = { wr.left - 1, wr.top - 1, wr.right - 1, wr.bottom - 1 };
    DrawTextW(dc, L"MEQUAVAMP", -1, &g2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SetTextColor(dc, theme::RED_HI);
    DrawTextW(dc, L"MEQUAVAMP", -1, &wr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    drawToggle(dc, L.bShuf, L"SH", g.shuffle);
    drawToggle(dc, L.bRep, L"RP", g.repeat != 0);

    std::wstring state;
    COLORREF sc;
    if (!g.engine.hasTrack()) { state = g.pl.empty() ? L"READY" : L"STOPPED"; sc = theme::TEXT_DIM; }
    else if (paused) { state = L"PAUSED"; sc = theme::EMBER; }
    else { state = L"PLAYING"; sc = theme::RED_HI; }
    SelectObject(dc, g.fLed);
    SetTextColor(dc, sc);
    DrawTextW(dc, state.c_str(), -1, &L.stateR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // ---- frame ----
    FrameRect(dc, &cr, brushFor(theme::RED_DIM));

    BitBlt(target, 0, 0, cw, chh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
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
    case ID_LSTM: toggleList(); break;
    case ID_EXIT:
        if (!g.exiting) { g.exiting = true; saveSettings(); PostQuitMessage(0); }
        break;
    }
}

static LRESULT CALLBACK PlayerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 250, nullptr); // position / state refresh
        SetTimer(hwnd, 2, 130, nullptr); // marquee
        DragAcceptFiles(hwnd, TRUE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        Layout L = computeLayout();
        if (PtInRect(&L.bAdd, pt) || PtInRect(&L.bPl, pt) || PtInRect(&L.bVz, pt))
            return HTCLIENT;
        if (pt.y < 15) return HTCAPTION; // system-drag the skinned title bar
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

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
        int w = hitWidget(pt);
        if (w != g_hover) {
            g_hover = w;
            SetCursor(LoadCursorW(nullptr, w == W_NONE ? IDC_ARROW : IDC_HAND));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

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
        AppendMenuW(m, MF_STRING, ID_VIZM, L"Visualizer");
        AppendMenuW(m, MF_STRING, ID_LSTM, L"Playlist");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_EXIT, L"E&xit");
        CheckMenuItem(m, ID_SHUFC, MF_BYCOMMAND | (g.shuffle ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_REPC, MF_BYCOMMAND | (g.repeat ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_VIZM, MF_BYCOMMAND | (g.vizVisible ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(m, ID_LSTM, MF_BYCOMMAND | (g.listVisible ? MF_CHECKED : MF_UNCHECKED));
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(m);
        if (cmd) playerMenuCmd(cmd);
        return 0;
    }

    case WM_KEYDOWN:
        switch (wp) {
        case VK_SPACE: togglePlay(); return 0;
        case 'Z': advance(-1); return 0;
        case 'X': advance(1); return 0;
        case 'S': stopAll(); return 0;
        case VK_UP: setVol(g.volume + 5); return 0;
        case VK_DOWN: setVol(g.volume - 5); return 0;
        case VK_LEFT: seekCurrent(g.engine.position() - 5); return 0;
        case VK_RIGHT: seekCurrent(g.engine.position() + 5); return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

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
        int first = plAddFiles(files);
        if (first >= 0 && !g.engine.hasTrack()) playIndex(first);
        return 0;
    }

    case WM_EXITSIZEMOVE:
        saveSettings();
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
    const int gap = 2, margin = 4;
    int bw = (cw - 2 * margin - 5 * gap) / 6;
    if (bw < 20) bw = 20;
    for (int i = 0; i < 6; i++) {
        int x = margin + i * (bw + gap);
        out[i] = { x, listH + 3, x + bw, listH + 3 + 16 };
    }
}

static void ensureListVisible() {
    if (!g.hList) return;
    RECT cr;
    GetClientRect(g.hList, &cr);
    int listH = cr.bottom - LIST_BTN_H;
    int vis = listH / ROW_H;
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

static void paintList(HWND hwnd, HDC target) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
    HDC dc = mem;

    int listH = chh - LIST_BTN_H;
    if (listH < ROW_H) listH = ROW_H;
    fillR(dc, { 0, 0, cw, chh }, theme::BG);

    int count = (int)g.pl.size();
    int vis = listH / ROW_H;
    if (vis < 1) vis = 1;
    int maxTop = count > vis ? count - vis : 0;
    if (g.listTop > maxTop) g.listTop = maxTop;
    if (g.listTop < 0) g.listTop = 0;

    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g.fUi);
    if (count == 0) {
        SetTextColor(dc, theme::TEXT_DIM);
        RECT hint = { 10, listH / 2 - 8, cw - 10, listH / 2 + 8 };
        DrawTextW(dc, L"Playlist is empty — ADD files or drop them here",
                  -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    for (int r = 0; r < vis; r++) {
        int idx = g.listTop + r;
        if (idx >= count) break;
        RECT rr = { 0, r * ROW_H, cw, r * ROW_H + ROW_H };
        bool selRow = idx == g.sel, curRow = idx == g.cur;
        COLORREF bg = selRow ? theme::SEL_BG
                    : curRow ? theme::mix(theme::SEL_BG, theme::BG, 0.45)
                    : ((idx & 1) ? theme::PANEL : theme::BG);
        fillR(dc, rr, bg);
        SetTextColor(dc, curRow ? theme::RED_HI : (selRow ? theme::TEXT : theme::TEXT_DIM));
        RECT tr = rr;
        tr.left += curRow ? 22 : 10;
        if (curRow) {
            POINT pm[3] = { { tr.left - 14, rr.top + 4 }, { tr.left - 14, rr.top + 12 }, { tr.left - 7, rr.top + 8 } };
            HBRUSH ob = (HBRUSH)SelectObject(dc, brushFor(theme::RED_HI));
            Polygon(dc, pm, 3);
            SelectObject(dc, ob);
        }
        DrawTextW(dc, g.pl[idx].display.c_str(), -1, &tr,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }

    // button bar
    RECT bar = { 0, listH, cw, chh };
    fillR(dc, bar, theme::PANEL2);
    RECT sep = { 0, listH, cw, listH + 1 };
    fillR(dc, sep, theme::RED_DIM);
    RECT btns[6];
    listButtonRects(btns, cw, listH);
    const wchar_t* labels[6] = { L"ADD", L"DIR", L"DEL", L"CLR", L"SAVE", L"LOAD" };
    SelectObject(dc, g.fSmall);
    for (int i = 0; i < 6; i++) {
        fillR(dc, btns[i], theme::PANEL);
        FrameRect(dc, &btns[i], brushFor(theme::RED_DIM));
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
    case WM_CREATE:
        DragAcceptFiles(hwnd, TRUE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = 220;
        mmi->ptMinTrackSize.y = 140;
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
        int listH = cr.bottom - LIST_BTN_H;
        int vis = listH / ROW_H;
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
        int listH = cr.bottom - LIST_BTN_H;
        int vis = listH / ROW_H;
        if (vis < 1) vis = 1;
        int count = (int)g.pl.size();
        int maxTop = count > vis ? count - vis : 0;
        g.listTop -= (delta / 120) * 3;
        if (g.listTop < 0) g.listTop = 0;
        if (g.listTop > maxTop) g.listTop = maxTop;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - LIST_BTN_H;
        if (pt.y >= listH) {
            RECT btns[6];
            listButtonRects(btns, cr.right, listH);
            for (int i = 0; i < 6; i++)
                if (PtInRect(&btns[i], pt)) { listButtonAction(i); return 0; }
            return 0;
        }
        int idx = g.listTop + pt.y / ROW_H;
        if (idx >= 0 && idx < (int)g.pl.size()) {
            g.sel = idx;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - LIST_BTN_H;
        if (pt.y < listH) {
            int idx = g.listTop + pt.y / ROW_H;
            if (idx >= 0 && idx < (int)g.pl.size()) playIndex(idx);
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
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
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(m);
        switch (cmd) {
        case ID_LADD: addFilesDialog(); break;
        case ID_LDIR: addFolderDialog(); break;
        case ID_LDEL: removeSelected(); break;
        case ID_LCLR: clearPlaylist(); break;
        case ID_LSAVE: plSave(); setErrMsg(L"playlist saved"); break;
        case ID_LLOAD: loadPlaylistDialog(); break;
        }
        return 0;
    }

    case WM_KEYDOWN: {
        int count = (int)g.pl.size();
        RECT cr;
        GetClientRect(hwnd, &cr);
        int listH = cr.bottom - LIST_BTN_H;
        int vis = listH / ROW_H;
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
        plAddFiles(files);
        return 0;
    }

    case WM_EXITSIZEMOVE:
        saveSettings();
        return 0;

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
static void paintViz(HDC target) {
    RECT cr;
    GetClientRect(g.hViz, &cr);
    int cw = cr.right, chh = cr.bottom;
    if (cw <= 0 || chh <= 0) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, cw, chh);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);

    fillR(mem, cr, RGB(6, 2, 3));
    RECT band = { 0, chh - 12, cw, chh };
    fillR(mem, band, RGB(24, 5, 8));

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
    static float disp[NB], peak[NB];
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
        disp[b] = std::max(tgt, disp[b] * 0.78f);
        peak[b] = std::max(peak[b] - 0.5f, disp[b]);
        int h = (int)disp[b];
        if (h < 1) continue;
        int x = 4 + b * bw;
        RECT bar = { x, baseY - h, x + bw - 1, baseY };
        COLORREF c = theme::mix(theme::RED_DIM, theme::RED_HI, (double)h / (double)(baseY - 4));
        fillR(mem, bar, c);
        if (h > 2) {
            RECT cap = { x, baseY - h, x + bw - 1, baseY - h + 2 };
            fillR(mem, cap, theme::EMBER);
        }
        int ph = (int)peak[b];
        if (ph > h + 1 && ph < baseY) {
            RECT pk = { x, baseY - ph, x + bw - 1, baseY - ph + 1 };
            fillR(mem, pk, RGB(255, 240, 235));
        }
    }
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
    lf.lfPitchAndFamily = (face && face[0] == L'C') ? (DEFAULT_PITCH | FF_MODERN) : (DEFAULT_PITCH | FF_SWISS);
    wcsncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    return CreateFontIndirectW(&lf);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    g.iniPath = appDataDir() + L"\\mequavamp.ini";
    g.plPath = appDataDir() + L"\\playlist.mqp";

    g.fLed = makeFont(-11, L"Consolas", FW_BOLD, false);
    g.fUi = makeFont(-12, L"Segoe UI", FW_NORMAL, false);
    g.fSmall = makeFont(-10, L"Segoe UI", FW_NORMAL, false);
    g.fWord = makeFont(-16, L"Georgia", FW_BOLD, true);

    loadSettings();

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;

    wc.lpfnWndProc = PlayerProc;
    wc.lpszClassName = L"MqvPlayer";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = ListProc;
    wc.lpszClassName = L"MqvList";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = VizProc;
    wc.lpszClassName = L"MqvViz";
    RegisterClassExW(&wc);

    g.hPlayer = CreateWindowExW(0, L"MqvPlayer", L"MEQUAVAMP",
        WS_POPUP | WS_MINIMIZEBOX,
        g.startX, g.startY, PW, PH, nullptr, nullptr, hInst, nullptr);
    if (!g.hPlayer) return 1;

    g.noAudio = !g.engine.init(g.hPlayer, WM_MQ_STREAMEND);
    g.engine.setVolume(g.volume / 100.0f);

    g.hList = CreateWindowExW(0, L"MqvList", L"MEQUAVAMP Playlist",
        WS_OVERLAPPEDWINDOW,
        g.listX, g.listY, g.listW, g.listH, nullptr, nullptr, hInst, nullptr);
    g.hViz = CreateWindowExW(0, L"MqvViz", L"MEQUAVAMP Visualizer",
        WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        g.vizX, g.vizY, VIZ_CW, VIZ_CH + 30, nullptr, nullptr, hInst, nullptr);

    plLoadFrom(g.plPath);
    updateListCaption();

    ShowWindow(g.hPlayer, SW_SHOW);
    if (g.listVisible && g.hList) ShowWindow(g.hList, SW_SHOW);
    if (g.vizVisible && g.hViz) ShowWindow(g.hViz, SW_SHOW);
    UpdateWindow(g.hPlayer);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    saveSettings();
    g.engine.shutdown();
    if (g.fLed) DeleteObject(g.fLed);
    if (g.fUi) DeleteObject(g.fUi);
    if (g.fSmall) DeleteObject(g.fSmall);
    if (g.fWord) DeleteObject(g.fWord);
    return (int)msg.wParam;
}
