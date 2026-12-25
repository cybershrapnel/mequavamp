// MEQUAVAMP - common definitions & helpers
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <unordered_map>

// ---------- string helpers (source is UTF-8; Win32 is UTF-16) ----------
inline std::wstring u8tow(const char* s) {
    if (!s || !*s) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}
inline std::string wtou8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
inline std::wstring lowerWide(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}
inline std::wstring extOf(const std::wstring& p) {
    size_t d = p.find_last_of(L'.');
    if (d == std::wstring::npos) return std::wstring();
    return lowerWide(p.substr(d));
}
inline std::wstring baseNameNoExt(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    std::wstring n = (s == std::wstring::npos) ? p : p.substr(s + 1);
    size_t d = n.find_last_of(L'.');
    if (d != std::wstring::npos && d > 0) n = n.substr(0, d);
    return n;
}
inline bool isAudioExt(const std::wstring& e) {
    return e == L".mp3" || e == L".wav" || e == L".wave";
}

inline std::wstring fmtTime(double sec) {
    if (!(sec >= 0.0) || sec > 99999.0) sec = 0.0;
    long t = (long)sec;
    int h = (int)(t / 3600), m = (int)((t % 3600) / 60), s = (int)(t % 60);
    std::wostringstream os;
    if (h > 0)
        os << h << ':' << std::setw(2) << std::setfill(L'0') << m << ':' << std::setw(2) << std::setfill(L'0') << s;
    else
        os << m << ':' << std::setw(2) << std::setfill(L'0') << s;
    return os.str();
}

inline uint64_t handleFileSize(HANDLE h) {
    LARGE_INTEGER li; li.QuadPart = 0;
    if (!GetFileSizeEx(h, &li)) return 0;
    return (uint64_t)li.QuadPart;
}

inline bool setFilePos64(HANDLE h, uint64_t pos) {
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)pos;
    return SetFilePointerEx(h, li, nullptr, FILE_BEGIN) != 0;
}

inline std::wstring appDataDir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    std::wstring dir = (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(buf[0]))) ? std::wstring(buf, n) : std::wstring(L".");
    dir += L"\\Mequavamp";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline bool writeTextFileW(const std::wstring& path, const std::string& utf8) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    WriteFile(h, utf8.data(), (DWORD)utf8.size(), &got, nullptr);
    CloseHandle(h);
    return got == utf8.size();
}
inline bool readTextFileW(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char tmp[65536]; DWORD got = 0;
    while (ReadFile(h, tmp, (DWORD)sizeof(tmp), &got, nullptr) && got) out.append(tmp, got);
    CloseHandle(h);
    return true;
}

// ---------- tiny rotating log (%APPDATA%\Mequavamp\mequavamp.log) ----------
inline void logLine(const std::wstring& line) {
    static std::wstring path;
    if (path.empty()) path = appDataDir() + L"\\mequavamp.log";
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t ts[48];
    swprintf(ts, 48, L"[%04d-%02d-%02d %02d:%02d:%02d] ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::string out = wtou8(ts) + wtou8(line) + "\n";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        GetFileSizeEx(h, &sz);
        if (sz.QuadPart > 262144) { // rotate: start over
            CloseHandle(h);
            DeleteFileW(path.c_str());
            h = INVALID_HANDLE_VALUE;
        } else {
            LARGE_INTEGER end; end.QuadPart = sz.QuadPart;
            SetFilePointerEx(h, end, nullptr, FILE_BEGIN);
        }
    }
    if (h == INVALID_HANDLE_VALUE)
        h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        WriteFile(h, out.data(), (DWORD)out.size(), &got, nullptr);
        CloseHandle(h);
    }
}

// ---------- cached solid brushes ----------
inline HBRUSH brushFor(COLORREF c) {
    static std::unordered_map<DWORD, HBRUSH> cache;
    auto it = cache.find((DWORD)c);
    if (it != cache.end()) return it->second;
    HBRUSH b = CreateSolidBrush(c);
    cache[(DWORD)c] = b;
    return b;
}
inline void fillR(HDC dc, const RECT& r, COLORREF c) { FillRect(dc, &r, brushFor(c)); }

// ---------- the house style: blood on the void ----------
namespace theme {
    inline COLORREF BG       = RGB(10, 5, 7);      // near-black, red undertone
    inline COLORREF PANEL    = RGB(22, 9, 12);
    inline COLORREF PANEL2   = RGB(32, 13, 16);
    inline COLORREF RED      = RGB(158, 18, 26);
    inline COLORREF RED_HI   = RGB(232, 58, 52);
    inline COLORREF RED_DIM  = RGB(84, 14, 18);
    inline COLORREF EMBER    = RGB(255, 122, 60);
    inline COLORREF TEXT     = RGB(238, 224, 218);
    inline COLORREF TEXT_DIM = RGB(150, 128, 124);
    inline COLORREF LED_BG   = RGB(16, 3, 5);
    inline COLORREF LED_TXT  = RGB(255, 64, 48);
    inline COLORREF SEL_BG   = RGB(74, 10, 14);
    inline COLORREF FANG     = RGB(240, 235, 230);
    inline COLORREF WHITE    = RGB(255, 255, 255);
    inline COLORREF BLACK    = RGB(0, 0, 0);
    inline COLORREF GUM      = RGB(122, 4, 10);

    inline COLORREF mix(COLORREF a, COLORREF b, double t) {
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        int r = GetRValue(a) + (int)((GetRValue(b) - GetRValue(a)) * t);
        int g = GetGValue(a) + (int)((GetGValue(b) - GetGValue(a)) * t);
        int bl = GetBValue(a) + (int)((GetBValue(b) - GetBValue(a)) * t);
        if (r < 0) r = 0;
        if (r > 255) r = 255;
        if (g < 0) g = 0;
        if (g > 255) g = 255;
        if (bl < 0) bl = 0;
        if (bl > 255) bl = 255;
        return RGB(r, g, bl);
    }
}
