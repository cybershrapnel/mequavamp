// MEQUAVAMP - ACE-Step generation bridge
// Manages the Python generation worker (ace/worker.py) as a child process and
// talks to it purely through files: %APPDATA%\Mequavamp\ace\{incoming,done,failed}
// + status.json heartbeat. No sockets, no COM — same pattern as the agent queue.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <string>
#include <vector>
#include <windows.h>
#include "json.h"

namespace ace {

struct Status {
    bool fileOk = false;
    std::string state = "offline";   // offline|boot|idle|loading|generating|error
    std::string desc, msg, dit, lm;
    int pct = 0;
    int vramMb = 0;
    double ts = 0;                   // worker heartbeat (epoch seconds)
};

struct Take {
    std::string id;                  // job id ("#i" suffix for batch items)
    std::string file;                // absolute path of the generated audio
    long long seed = -1;                  // ACE-Step seeds are uint32 — don't overflow int
    int bpm = 0;
    double duration = 0;
    double secs = 0;                 // generation wall time
    std::string keyscale, tier, dit, lm;
    std::string prompt;              // caption used (REUSE PROMPT)
    std::string lyrics;              // lyrics used ("[Instrumental]" for instrumentals)
    bool instrumental = false;
    std::string title;               // user-chosen title (may be empty)
};

// --- directories (defaults point at J:\AceStep; the player overrides from ini) ---
void setDirs(const std::wstring& repo, const std::wstring& models, const std::wstring& out);
std::wstring dirRepo();
std::wstring dirModels();
std::wstring dirOut();
std::wstring jobsDir();              // %APPDATA%\Mequavamp\ace
std::wstring workerPy();             // <exe dir>\ace\worker.py
std::wstring pythonExe();            // <repo>\.venv\Scripts\python.exe
void ensureDirs();

// --- worker process ---
bool startWorker(std::string* err);  // spawn if not alive; true = process started
void stopWorker();                   // terminate our child + any pid-locked orphan
bool workerAlive();                  // child running AND heartbeat < 12s old
Status readStatus();                 // parse status.json (fileOk=false when missing)

// --- jobs ---
std::string queueJob(const mj::Ptr& job);   // injects "id", writes incoming/<id>.json
bool takeById(const std::string& id, std::vector<std::string>* files, Take* meta);
std::vector<Take> scanTakes(int max = 64);  // done/*.json flattened, newest first
std::vector<std::wstring> listModelDirs();  // immediate subdirectories of models dir
bool modelPresent(const std::wstring& name);

// --- idle policy / orchestrator (shared by Studio, web server, agent) ---
void writeIdlePolicy();             // (re)write ace\idle_policy.json from ini + hold
void setHold(bool h);               // pause/resume queue processing (both engines)
bool hold();
bool freeVramNow(std::string* why); // coordinate: release ALL model memory when idle
void preloadModelsAsync();          // RAM CACHE (python): warm the OS page cache

}  // namespace ace
