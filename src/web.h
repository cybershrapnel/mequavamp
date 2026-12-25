// MEQUAVAMP - optional embedded web server (HTTP/1.1, no dependencies)
// Serves the vampire web deck + player/generator APIs. All player commands
// run through the existing agent file protocol (incoming/outgoing JSON), so
// the web thread never touches UI-thread state directly.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <string>
#include <windows.h>

namespace web {

struct Config {
    bool on = false;          // master switch
    int port = 8181;
    std::wstring host = L"127.0.0.1";  // "0.0.0.0" for LAN access
    bool lib = true;          // serve library endpoints/commands
    bool gen = true;          // serve generator endpoints/commands
};

void loadConfig();                      // ini: WebOn/WebPort/WebHost/WebLib/WebGen
void saveConfig();
const Config& cfg();
bool setOn(bool v);                     // record the master flag (start/stop is separate)
bool setLib(bool v);                    // live; persists
bool setGen(bool v);
bool setPort(int p);                    // restarts the listener if running
bool setHost(const std::wstring& h);

bool start(std::string* err);           // spawn listener; true = already running
void stop();
bool running();
int  listenPort();

// Run an agent command through the player's file protocol and wait for the
// outgoing result. Returns the raw JSON text; *ok=false on timeout/IO error.
std::string agentCall(const std::string& cmdJson, int timeoutMs, bool* ok);

// True if `path` may be streamed: any track currently in the playlist, or
// anything under the ACE-Step outputs directory.
bool audioPathAllowed(const std::wstring& path);

}  // namespace web
