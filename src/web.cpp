// MEQUAVAMP - embedded web server implementation
// Single listener thread + one thread per connection. Player commands are
// executed through the agent file protocol (UI thread picks them up), so no
// cross-thread UI state is ever touched here.
#include <winsock2.h>
#include "web.h"
#include "web_ui.h"
#include "common.h"
#include "ace.h"
#include "json.h"
#include <ws2tcpip.h>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cwctype>
#include <algorithm>

namespace web {
namespace {

Config g_cfg;
CRITICAL_SECTION g_cs = {};
bool g_csInit = false;
HANDLE g_hStop = nullptr;
HANDLE g_hThread = nullptr;
SOCKET g_listener = INVALID_SOCKET;
int g_listenPort = 0;
LONG g_jobSeq = 0;

void lock() {
    if (!g_csInit) { InitializeCriticalSection(&g_cs); g_csInit = true; }
    EnterCriticalSection(&g_cs);
}
void unlock() { LeaveCriticalSection(&g_cs); }

// Thin Win32 ini wrappers (main.cpp's ini helpers are TU-local statics).
std::wstring iniPath() { return appDataDir() + L"\\mequavamp.ini"; }
int iniGetI(const wchar_t* key, int def) {
    wchar_t buf[64];
    wchar_t db[16];
    swprintf(db, 16, L"%d", def);
    GetPrivateProfileStringW(L"Main", key, db, buf, 64, iniPath().c_str());
    return _wtoi(buf);
}
void iniSetI(const wchar_t* key, int v) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%d", v);
    WritePrivateProfileStringW(L"Main", key, buf, iniPath().c_str());
}
std::wstring iniGetS(const wchar_t* key, const wchar_t* def) {
    wchar_t buf[512];
    GetPrivateProfileStringW(L"Main", key, def, buf, 512, iniPath().c_str());
    return buf;
}
void iniSetS(const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(L"Main", key, v.c_str(), iniPath().c_str());
}

bool isGenCmd(const std::string& c) {
    return c == "gen" || c == "genstatus" || c == "genadd";
}

std::string lower(std::string s) {
    for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
    return s;
}

// ---------------------------------------------------------------- responses
std::string buildHead(const char* statusLine, const std::string& ctype,
                      long long clen, const std::string& extra = "") {
    char b[640];
    snprintf(b, sizeof(b),
             "%s\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
             "Cache-Control: no-store\r\nConnection: close\r\n%s\r\n",
             statusLine, ctype.c_str(), clen, extra.c_str());
    return b;
}

bool sendAll(SOCKET s, const char* data, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(s, data + sent, len - sent, 0);
        if (n == SOCKET_ERROR || n == 0) return false;
        sent += n;
    }
    return true;
}
bool sendAll(SOCKET s, const std::string& str) {
    return sendAll(s, str.data(), (int)str.size());
}

void respond(SOCKET s, int code, const std::string& ctype, const std::string& body) {
    const char* st = code == 200 ? "HTTP/1.1 200 OK"
                   : code == 400 ? "HTTP/1.1 400 Bad Request"
                   : code == 403 ? "HTTP/1.1 403 Forbidden"
                   : code == 404 ? "HTTP/1.1 404 Not Found"
                   : code == 405 ? "HTTP/1.1 405 Method Not Allowed"
                   : code == 416 ? "HTTP/1.1 416 Range Not Satisfiable"
                                 : "HTTP/1.1 500 Internal Server Error";
    sendAll(s, buildHead(st, ctype, (long long)body.size()));
    sendAll(s, body);
}

void respondJson(SOCKET s, int code, const std::string& json) {
    respond(s, code, "application/json; charset=utf-8", json);
}

void respondErr(SOCKET s, int code, const std::string& msg) {
    mj::Ptr o = mj::obj();
    o->set("ok", mj::boolean(false));
    o->set("error", mj::string(msg));
    respondJson(s, code, mj::dump(*o));
}

std::string contentTypeFor(const std::wstring& path) {
    std::wstring e;
    size_t d = path.find_last_of(L'.');
    if (d != std::wstring::npos) e = path.substr(d);
    for (auto& ch : e) ch = (wchar_t)towlower(ch);
    if (e == L".mp3") return "audio/mpeg";
    if (e == L".wav" || e == L".wave") return "audio/wav";
    if (e == L".flac") return "audio/flac";
    if (e == L".ogg") return "audio/ogg";
    if (e == L".m4a" || e == L".mp4") return "audio/mp4";
    return "application/octet-stream";
}

uint16_t rd16u(const uint8_t* d) { return (uint16_t)(d[0] | (d[1] << 8)); }
uint32_t rd32u(const uint8_t* d) {
    return (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
}

bool readWholeFile(const std::wstring& path, std::string& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 512 * 1024 * 1024) {
        CloseHandle(f);
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    DWORD got = 0;
    BOOL ok = ReadFile(f, &out[0], (DWORD)out.size(), &got, nullptr);
    CloseHandle(f);
    return ok && got == (DWORD)out.size();
}

// Browsers are unreliable with 32-bit-float WAV in <audio>, so transcode to
// PCM16 on the fly (takes are a few MB — this costs milliseconds). Returns
// "" when the file is not float32 WAV or reading fails (caller falls back to
// raw streaming for mp3 / PCM wav).
std::string transcodeFloatWavToPcm16(const std::wstring& path) {
    std::string raw;
    if (!readWholeFile(path, raw)) return "";
    if (raw.size() < 44 || raw.compare(0, 4, "RIFF") != 0 || raw.compare(8, 4, "WAVE") != 0) return "";
    size_t cur = 12;
    int tag = -1, ch = 0, bits = 0, rate = 0;
    size_t dataOff = 0, dataSize = 0;
    bool haveFmt = false, haveData = false;
    while (cur + 8 <= raw.size()) {
        uint32_t csize = rd32u((const uint8_t*)raw.data() + cur + 4);
        bool isFmt = raw.compare(cur, 4, "fmt ") == 0;
        bool isData = raw.compare(cur, 4, "data") == 0;
        if (isFmt && csize >= 16) {
            tag = rd16u((const uint8_t*)raw.data() + cur + 8);
            ch = rd16u((const uint8_t*)raw.data() + cur + 10);
            rate = (int)rd32u((const uint8_t*)raw.data() + cur + 12);
            bits = rd16u((const uint8_t*)raw.data() + cur + 22);
            if (tag == 0xFFFE && csize >= 40) {  // extensible: check subformat
                uint32_t d0 = rd32u((const uint8_t*)raw.data() + cur + 32);
                uint16_t d1 = rd16u((const uint8_t*)raw.data() + cur + 36);
                if (d0 == 1 && d1 == 0) tag = 1;
                else if (d0 == 3 && d1 == 0) tag = 3;
            }
            haveFmt = true;
        } else if (isData) {
            dataOff = cur + 8;
            dataSize = csize;
            haveData = true;
            break;
        }
        cur += 8 + csize + (csize & 1);
    }
    if (!haveFmt || !haveData || tag != 3 || bits != 32 || ch < 1 || ch > 8 || rate < 4000) return "";
    if (dataSize > raw.size() - dataOff) dataSize = raw.size() - dataOff;
    size_t nsamp = dataSize / 4;  // interleaved float32 samples
    std::string out;
    out.reserve(64 + nsamp * 2);
    auto put16 = [&out](int v) {
        out.push_back((char)(v & 0xFF));
        out.push_back((char)((v >> 8) & 0xFF));
    };
    auto put32 = [&out](uint32_t v) {
        out.push_back((char)(v & 0xFF));
        out.push_back((char)((v >> 8) & 0xFF));
        out.push_back((char)((v >> 16) & 0xFF));
        out.push_back((char)((v >> 24) & 0xFF));
    };
    uint32_t pcmSize = (uint32_t)(nsamp * 2);
    out.append("RIFF", 4); put32(36 + pcmSize); out.append("WAVE", 4);
    out.append("fmt ", 4); put32(16); put16(1); put16(ch); put32((uint32_t)rate);
    put32((uint32_t)(rate * ch * 2)); put16(ch * 2); put16(16);
    out.append("data", 4); put32(pcmSize);
    const float* src = (const float*)(raw.data() + dataOff);
    for (size_t i = 0; i < nsamp; i++) {
        float v = src[i];
        if (!(v == v)) v = 0.0f;  // NaN guard
        float scaled = v * 32767.0f;
        int iv = (int)(scaled >= 0 ? scaled + 0.5f : scaled - 0.5f);
        if (iv > 32767) iv = 32767;
        if (iv < -32768) iv = -32768;
        out.push_back((char)(iv & 0xFF));
        out.push_back((char)((iv >> 8) & 0xFF));
    }
    return out;
}

// Serve an in-memory buffer, honouring an optional byte range.
void streamBuffer(SOCKET s, const std::string& ctype, const std::string& buf,
                  long long rstart, long long rend) {
    long long total = (long long)buf.size();
    bool range = rstart >= 0;
    if (range) {
        if (rend < 0 || rend >= total) rend = total - 1;
        if (rstart > rend || rstart >= total) {
            respond(s, 416, "text/plain", "range not satisfiable");
            return;
        }
    }
    long long len = range ? (rend - rstart + 1) : total;
    std::string extra = "Accept-Ranges: bytes\r\n";
    if (range) {
        extra += "Content-Range: bytes " + std::to_string(rstart) + "-" +
                 std::to_string(rend) + "/" + std::to_string(total) + "\r\n";
    }
    sendAll(s, buildHead(range ? "HTTP/1.1 206 Partial Content" : "HTTP/1.1 200 OK",
                         ctype, len, extra));
    if (len > 0) sendAll(s, buf.data() + (range ? rstart : 0), (int)len);
}

// Stream a file, honouring an optional byte range (rstart/rend, -1 = whole).
void streamFile(SOCKET s, const std::wstring& path, long long rstart, long long rend) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { respondErr(s, 404, "file not found"); return; }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0) { CloseHandle(f); respondErr(s, 500, "file size failed"); return; }
    long long total = sz.QuadPart;
    bool range = rstart >= 0;
    if (range) {
        if (rend < 0 || rend >= total) rend = total - 1;
        if (rstart > rend || rstart >= total) {
            CloseHandle(f);
            respond(s, 416, "text/plain", "range not satisfiable");
            return;
        }
    }
    long long len = range ? (rend - rstart + 1) : total;
    std::string extra = "Accept-Ranges: bytes\r\n";
    if (range) {
        extra += "Content-Range: bytes " + std::to_string(rstart) + "-" +
                 std::to_string(rend) + "/" + std::to_string(total) + "\r\n";
    }
    sendAll(s, buildHead(range ? "HTTP/1.1 206 Partial Content" : "HTTP/1.1 200 OK",
                         contentTypeFor(path), len, extra));
    if (len > 0) {
        LARGE_INTEGER off; off.QuadPart = range ? rstart : 0;
        SetFilePointerEx(f, off, nullptr, FILE_BEGIN);
        std::vector<char> buf(65536);
        long long left = len;
        while (left > 0) {
            DWORD want = (DWORD)std::min<long long>(left, (long long)buf.size());
            DWORD got = 0;
            if (!ReadFile(f, buf.data(), want, &got, nullptr) || got == 0) break;
            if (!sendAll(s, buf.data(), (int)got)) break;
            left -= got;
        }
    }
    CloseHandle(f);
}

// ---------------------------------------------------------------- request
struct Request {
    std::string method, target, version, headers, body, path, query;
};

bool readRequest(SOCKET s, Request& rq) {
    std::string buf;
    char tmp[4096];
    size_t hdrEnd = std::string::npos;
    long long contentLength = 0;
    while (true) {
        if (hdrEnd == std::string::npos) {
            int n = recv(s, tmp, (int)sizeof(tmp), 0);
            if (n <= 0) return false;
            buf.append(tmp, n);
            hdrEnd = buf.find("\r\n\r\n");
            if (hdrEnd != std::string::npos) {
                std::string hl = lower(buf.substr(0, hdrEnd));
                size_t p = hl.find("content-length:");
                if (p != std::string::npos) contentLength = atoll(hl.c_str() + p + 15);
                if (contentLength > 4 * 1024 * 1024) return false;
            }
        } else {
            long long have = (long long)buf.size() - (long long)(hdrEnd + 4);
            if (have >= contentLength) break;
            int n = recv(s, tmp, (int)std::min<long long>((long long)sizeof(tmp), contentLength - have), 0);
            if (n <= 0) break;
            buf.append(tmp, n);
        }
        if (buf.size() > 8 * 1024 * 1024) return false;
    }
    std::string line = buf.substr(0, buf.find("\r\n"));
    size_t s1 = line.find(' ');
    if (s1 == std::string::npos) return false;
    size_t s2 = line.find(' ', s1 + 1);
    rq.method = line.substr(0, s1);
    rq.target = (s2 == std::string::npos) ? line.substr(s1 + 1) : line.substr(s1 + 1, s2 - s1 - 1);
    rq.version = (s2 == std::string::npos) ? "" : line.substr(s2 + 1);
    rq.headers = buf.substr(0, hdrEnd);
    rq.body = (hdrEnd == std::string::npos) ? "" : buf.substr(hdrEnd + 4, (size_t)std::max<long long>(0, contentLength));
    size_t q = rq.target.find('?');
    rq.path = (q == std::string::npos) ? rq.target : rq.target.substr(0, q);
    rq.query = (q == std::string::npos) ? "" : rq.target.substr(q + 1);
    return true;
}

std::string urlDecode(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int v = 0;
            if (sscanf(s.substr(i + 1, 2).c_str(), "%x", &v) == 1) { o += (char)v; i += 2; }
            else o += s[i];
        } else if (s[i] == '+') o += ' ';
        else o += s[i];
    }
    return o;
}

std::string queryGet(const std::string& q, const std::string& key) {
    size_t p = 0;
    while (p < q.size()) {
        size_t e = q.find('&', p);
        std::string kv = q.substr(p, (e == std::string::npos ? q.size() : e) - p);
        size_t eq = kv.find('=');
        if (eq != std::string::npos && urlDecode(kv.substr(0, eq)) == key)
            return urlDecode(kv.substr(eq + 1));
        if (e == std::string::npos) break;
        p = e + 1;
    }
    return "";
}

// "bytes=a-b" | "bytes=a-" | "bytes=-n"  (first range only)
bool parseRange(const std::string& headers, long long total, long long& rs, long long& re) {
    std::string hl = lower(headers);
    size_t p = hl.find("range: bytes=");
    if (p == std::string::npos) return false;
    std::string spec = hl.substr(p + 13);
    size_t comma = spec.find(',');
    if (comma != std::string::npos) spec = spec.substr(0, comma);
    size_t dash = spec.find('-');
    if (dash == std::string::npos) return false;
    std::string a = spec.substr(0, dash), b = spec.substr(dash + 1);
    auto trim = [](std::string x) {
        size_t s2 = x.find_first_not_of(" \t");
        size_t e2 = x.find_last_not_of(" \t");
        return (s2 == std::string::npos) ? std::string() : x.substr(s2, e2 - s2 + 1);
    };
    a = trim(a); b = trim(b);
    if (a.empty() && !b.empty()) {           // suffix: last N bytes
        long long n = atoll(b.c_str());
        if (n <= 0) return false;
        rs = std::max<long long>(0, total - n); re = total - 1;
    } else if (!a.empty()) {
        rs = atoll(a.c_str());
        re = b.empty() ? total - 1 : atoll(b.c_str());
    } else return false;
    return true;
}

// ---------------------------------------------------------------- agent bridge
std::string agentCallImpl(const std::string& cmdJson, int timeoutMs, bool* ok) {
    if (ok) *ok = false;
    std::wstring dir = appDataDir();
    std::wstring in = dir + L"\\agent\\incoming";
    std::wstring out = dir + L"\\agent\\outgoing";
    CreateDirectoryW(in.c_str(), nullptr);
    CreateDirectoryW(out.c_str(), nullptr);
    int seq = (int)InterlockedIncrement(&g_jobSeq);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t idb[64];
    swprintf(idb, 64, L"web%02d%02d%02d-%ld", st.wHour, st.wMinute, st.wSecond, (long)seq);
    std::wstring id = idb;
    std::wstring ipath = in + L"\\" + id + L".json";
    std::wstring opath = out + L"\\" + id + L".json";
    DeleteFileW(opath.c_str());
    if (!writeTextFileW(ipath, cmdJson)) return "";
    ULONGLONG t0 = GetTickCount64();
    std::string result;
    while (GetTickCount64() - t0 < (ULONGLONG)timeoutMs) {
        if (readTextFileW(opath, result) && !result.empty()) {
            DeleteFileW(opath.c_str());  // keep outgoing/ from accumulating web results
            if (ok) *ok = true;
            return result;
        }
        Sleep(40);
    }
    DeleteFileW(ipath.c_str());  // never executed: drop it before the player sees it
    return "";
}

// ---------------------------------------------------------------- routing
void route(SOCKET s, const Request& rq) {
    Config c;
    { lock(); c = g_cfg; unlock(); }
    const std::string& path = rq.path;

    if (path == "/" || path == "/index.html") {
        respond(s, 200, "text/html; charset=utf-8", WEB_UI_HTML);
        return;
    }
    if (path == "/favicon.ico") { respondErr(s, 404, "no favicon"); return; }

    if (path == "/api/state") {
        if (!c.lib) { respondErr(s, 403, "library serving disabled"); return; }
        bool ok = false;
        std::string r = agentCallImpl("{\"cmd\":\"state\"}", 15000, &ok);
        if (!ok) { respondErr(s, 500, "player did not respond"); return; }
        respondJson(s, 200, r);
        return;
    }
    if (path == "/api/list") {
        if (!c.lib) { respondErr(s, 403, "library serving disabled"); return; }
        bool ok = false;
        std::string r = agentCallImpl("{\"cmd\":\"list\"}", 15000, &ok);
        if (!ok) { respondErr(s, 500, "player did not respond"); return; }
        respondJson(s, 200, r);
        return;
    }
    if (path == "/api/gen/status") {
        if (!c.gen) { respondErr(s, 403, "generator serving disabled"); return; }
        bool ok = false;
        std::string r = agentCallImpl("{\"cmd\":\"genstatus\"}", 15000, &ok);
        if (!ok) { respondErr(s, 500, "player did not respond"); return; }
        respondJson(s, 200, r);
        return;
    }
    if (path == "/api/cmd" && rq.method == "POST") {
        mj::Ptr v;
        std::string perr;
        if (!mj::parse(rq.body, v, perr) || !v || !v->isObj()) {
            respondErr(s, 400, "body must be a JSON object");
            return;
        }
        std::string name = v->getS("cmd");
        if (name.empty()) { respondErr(s, 400, "missing 'cmd'"); return; }
        if (isGenCmd(name)) {
            if (!c.gen) { respondErr(s, 403, "generator serving disabled"); return; }
        } else if (!c.lib) {
            respondErr(s, 403, "library serving disabled");
            return;
        }
        bool ok = false;
        std::string r = agentCallImpl(rq.body, 20000, &ok);
        if (!ok) { respondErr(s, 500, "player did not respond"); return; }
        respondJson(s, 200, r);
        return;
    }
    if (path == "/api/orch") {
        // orchestrator state + commands for other apps (gated by [Main] AceOrch)
        std::wstring jd = ace::jobsDir();
        size_t pp = jd.find_last_of(L"\\");
        std::wstring ipath = (pp == std::wstring::npos ? jd : jd.substr(0, pp)) + L"\\mequavamp.ini";
        wchar_t ob[8] = L"0";
        GetPrivateProfileStringW(L"Main", L"AceOrch", L"0", ob, 8, ipath.c_str());
        if (ob[0] != L'1') { respondErr(s, 404, "orchestrator off"); return; }
        if (rq.method == "POST") {
            mj::Ptr v;
            std::string perr;
            if (!mj::parse(rq.body, v, perr) || !v || !v->isObj()) {
                respondErr(s, 400, "body must be a JSON object");
                return;
            }
            std::string name = v->getS("cmd");
            if (name == "free_vram") {
                std::string why;
                bool ok = ace::freeVramNow(&why);
                respondJson(s, 200, std::string("{\"ok\":") + (ok ? "true" : "false") +
                            ",\"why\":\"" + why + "\"}");
            } else if (name == "hold") {
                ace::setHold(true);
                respondJson(s, 200, "{\"ok\":true,\"hold\":true}");
            } else if (name == "release") {
                ace::setHold(false);
                respondJson(s, 200, "{\"ok\":true,\"hold\":false}");
            } else {
                respondErr(s, 400, "cmd must be free_vram|hold|release");
            }
            return;
        }
        FILE* f = _wfopen((ace::jobsDir() + L"\\orchestrator.json").c_str(), L"rb");
        if (!f) { respondErr(s, 404, "no orchestrator state yet"); return; }
        std::string body;
        char bb[4096];
        size_t rd;
        while ((rd = fread(bb, 1, sizeof(bb), f)) > 0) body.append(bb, rd);
        fclose(f);
        respondJson(s, 200, body);
        return;
    }
    if (path == "/api/audio") {
        if (!c.lib && !c.gen) { respondErr(s, 403, "serving disabled"); return; }
        std::string p = urlDecode(queryGet(rq.query, "path"));
        if (p.empty()) { respondErr(s, 400, "path query required"); return; }
        std::wstring wpath = u8tow(p.c_str());
        if (!audioPathAllowed(wpath)) { respondErr(s, 403, "path not allowed"); return; }
        DWORD attr = GetFileAttributesW(wpath.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) { respondErr(s, 404, "file not found"); return; }
        HANDLE f = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        long long total = 0;
        if (f != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz;
            if (GetFileSizeEx(f, &sz)) total = sz.QuadPart;
            CloseHandle(f);
        }
        // float32 WAV -> PCM16 on the fly (browsers are unreliable with float
        // WAV in <audio>); mp3 / PCM wav stream as-is.
        std::wstring le = wpath;
        for (auto& c2 : le) c2 = (wchar_t)towlower(c2);
        if (le.size() >= 4 && le.compare(le.size() - 4, 4, L".wav") == 0) {
            std::string pcm = transcodeFloatWavToPcm16(wpath);
            if (!pcm.empty()) {
                long long rs2 = -1, re2 = -1;
                parseRange(rq.headers, (long long)pcm.size(), rs2, re2);
                streamBuffer(s, "audio/wav", pcm, rs2, re2);
                return;
            }
        }
        long long rs = -1, re = -1;
        parseRange(rq.headers, total, rs, re);
        streamFile(s, wpath, rs, re);
        return;
    }
    respondErr(s, 404, "not found: " + path);
}

DWORD WINAPI connThread(LPVOID p) {
    SOCKET s = (SOCKET)(uintptr_t)p;
    DWORD tv = 20000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
    Request rq;
    if (readRequest(s, rq)) route(s, rq);
    closesocket(s);
    return 0;
}

DWORD WINAPI listenerThread(LPVOID) {
    while (true) {
        SOCKET c = accept(g_listener, nullptr, nullptr);
        if (c == INVALID_SOCKET) {
            if (WaitForSingleObject(g_hStop, 0) == WAIT_OBJECT_0) break;
            int e = WSAGetLastError();
            if (e == WSAEINTR || e == 10004 || e == WSAECONNABORTED) continue;
            break;
        }
        HANDLE ht = CreateThread(nullptr, 0, connThread, (LPVOID)(uintptr_t)c, 0, nullptr);
        if (ht) CloseHandle(ht);
    }
    return 0;
}

std::wstring normPath(std::wstring s) {
    for (auto& ch : s) {
        if (ch == L'/') ch = L'\\';
        ch = (wchar_t)towlower(ch);
    }
    return s;
}

}  // namespace

// ---------------------------------------------------------------- public API
void loadConfig() {
    lock();
    g_cfg.on = iniGetI(L"WebOn", 0) != 0;
    g_cfg.port = iniGetI(L"WebPort", 8181);
    g_cfg.host = iniGetS(L"WebHost", L"127.0.0.1");
    g_cfg.lib = iniGetI(L"WebLib", 1) != 0;
    g_cfg.gen = iniGetI(L"WebGen", 1) != 0;
    if (g_cfg.port < 1 || g_cfg.port > 65535) g_cfg.port = 8181;
    unlock();
}

void saveConfig() {
    Config c;
    { lock(); c = g_cfg; unlock(); }
    iniSetI(L"WebOn", c.on ? 1 : 0);
    iniSetI(L"WebPort", c.port);
    iniSetS(L"WebHost", c.host);
    iniSetI(L"WebLib", c.lib ? 1 : 0);
    iniSetI(L"WebGen", c.gen ? 1 : 0);
}

const Config& cfg() {
    static Config copy;
    lock();
    copy = g_cfg;
    unlock();
    return copy;
}

bool setOn(bool v) { { lock(); g_cfg.on = v; unlock(); } return true; }
bool setLib(bool v) { { lock(); g_cfg.lib = v; unlock(); } return true; }
bool setGen(bool v) { { lock(); g_cfg.gen = v; unlock(); } return true; }

bool setPort(int p) {
    if (p < 1 || p > 65535) return false;
    bool restart = false;
    { lock(); g_cfg.port = p; restart = running() && p != g_listenPort; unlock(); }
    if (restart) { std::string e; stop(); start(&e); }
    return true;
}

bool setHost(const std::wstring& h) {
    if (h.empty()) return false;
    bool restart = false;
    { lock(); g_cfg.host = h; restart = running(); unlock(); }
    if (restart) { std::string e; stop(); start(&e); }
    return true;
}

bool running() {
    return g_hThread != nullptr && WaitForSingleObject(g_hThread, 0) == WAIT_TIMEOUT;
}

int listenPort() { return g_listenPort; }

bool start(std::string* err) {
    if (err) err->clear();
    if (running()) return true;
    static bool wsaDone = false;
    if (!wsaDone) {
        WSADATA wd;
        if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) {
            if (err) *err = "WSAStartup failed";
            return false;
        }
        wsaDone = true;
    }
    Config c;
    { lock(); c = g_cfg; unlock(); }
    if (c.port < 1 || c.port > 65535) { if (err) *err = "bad port"; return false; }

    g_hStop = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_hStop) { if (err) *err = "CreateEvent failed"; return false; }

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        if (err) *err = "socket failed (" + std::to_string(WSAGetLastError()) + ")";
        CloseHandle(g_hStop); g_hStop = nullptr;
        return false;
    }
    BOOL reuse = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    std::string hostA = wtou8(c.host.c_str());
    u_long inaddr = inet_addr(hostA.c_str());
    if (inaddr == INADDR_NONE && hostA != "0.0.0.0") {
        closesocket(ls);
        CloseHandle(g_hStop); g_hStop = nullptr;
        if (err) *err = "bad host: " + hostA;
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)c.port);
    addr.sin_addr.s_addr = (hostA == "0.0.0.0") ? INADDR_ANY : inaddr;

    if (bind(ls, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        int e = WSAGetLastError();
        closesocket(ls);
        CloseHandle(g_hStop); g_hStop = nullptr;
        if (err) *err = "bind " + hostA + ":" + std::to_string(c.port) + " failed (" +
                        std::to_string(e) + ") — already in use?";
        return false;
    }
    if (listen(ls, 16) == SOCKET_ERROR) {
        int e = WSAGetLastError();
        closesocket(ls);
        CloseHandle(g_hStop); g_hStop = nullptr;
        if (err) *err = "listen failed (" + std::to_string(e) + ")";
        return false;
    }
    g_listener = ls;
    g_listenPort = c.port;
    g_hThread = CreateThread(nullptr, 0, listenerThread, nullptr, 0, nullptr);
    if (!g_hThread) {
        closesocket(ls); g_listener = INVALID_SOCKET;
        CloseHandle(g_hStop); g_hStop = nullptr;
        if (err) *err = "CreateThread failed";
        return false;
    }
    logLine(L"web: listening on " + c.host + L":" + std::to_wstring(c.port) +
            (c.lib ? L" (lib+" : L" (") + (c.gen ? L"gen)" : L"-)") );
    return true;
}

void stop() {
    if (g_hStop) SetEvent(g_hStop);
    if (g_listener != INVALID_SOCKET) {
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
    }
    if (g_hThread) {
        WaitForSingleObject(g_hThread, 3000);
        CloseHandle(g_hThread);
        g_hThread = nullptr;
    }
    if (g_hStop) {
        CloseHandle(g_hStop);
        g_hStop = nullptr;
    }
    g_listenPort = 0;
    logLine(L"web: stopped");
}

std::string agentCall(const std::string& cmdJson, int timeoutMs, bool* ok) {
    return agentCallImpl(cmdJson, timeoutMs, ok);
}

bool audioPathAllowed(const std::wstring& path) {
    std::wstring npath = normPath(path);
    // 1) anything under the ACE-Step outputs directory
    std::wstring out = normPath(ace::dirOut());
    if (!out.empty() && npath.size() >= out.size() && npath.compare(0, out.size(), out) == 0)
        return true;
    // 2) any track in the current playlist
    std::string plText;
    if (readTextFileW(appDataDir() + L"\\playlist.mqp", plText)) {
        std::wstring wpl = u8tow(plText.c_str());
        size_t p = 0;
        while (p < wpl.size()) {
            size_t e = wpl.find(L'\n', p);
            std::wstring line = wpl.substr(p, (e == std::wstring::npos ? wpl.size() : e) - p);
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            // playlist lines may carry a leading BOM or quotes from some writers
            if (!line.empty() && (line[0] == (wchar_t)0xFEFF || line[0] == L'"'))
                line = line.substr(1);
            if (!line.empty() && normPath(line) == npath) return true;
            if (e == std::wstring::npos) break;
            p = e + 1;
        }
    }
    return false;
}

}  // namespace web
