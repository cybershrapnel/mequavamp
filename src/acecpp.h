// MEQUAVAMP - internal C++ AceStep engine (no Python at runtime)
// Second generation backend for the Studio: instead of driving the Python
// worker (ace.h), generation runs inside the player via a native inference
// kernel (ONNX Runtime backend planned — see docs/ACE_INTERNAL.md).
// Until the kernel lands, available() is false and queueGenerate() reports
// why; the Studio and agent layer already route through this API.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <string>
#include <vector>
#include "json.h"

namespace acecpp {

struct Status {
    bool available = false;          // kernel built into this binary?
    std::string state = "not-built"; // not-built | idle | generating | error
    std::string desc;
    int pct = 0;
};

// Kernel presence + live state (generation runs async once a kernel exists).
Status status();
bool available();

// Queue a generation. `params` uses the same JSON shape as the Python worker
// jobs (caption/lyrics/instrumental/tier/thinking/steps/seed/duration/bpm/
// keyscale/format...). Output WAV lands in ace::dirOut(). Returns false with
// *err set when no kernel is present or the queue is busy.
bool queueGenerate(const mj::Ptr& params, const std::wstring& outPath, std::string* err);

// Cancel the in-flight internal generation (no-op without a kernel).
void cancel();

// Backend description for the UI ("onnxruntime-cpu", "none", ...).
std::string backend();

// ---- queue (the internal engine processes jobs sequentially) ----
struct JobInfo {
    std::string id;
    std::string caption;   // display text (truncated caption / id)
    std::string state;     // queued | generating
    int pct = 0;
    long long seed = 0;
};
std::vector<JobInfo> queueSnapshot();  // queued + the running job (live pct)
bool queueBusy();                      // a job thread is running
int  queueDepth();

// ---- model memory policy (the kernel's resident sessions ARE its memory
// footprint: ~10 GB of host RAM on the CPU backend) ----
bool sessionsResident();   // graphs loaded right now?
void preloadAsync();       // RAM-CACHE: warm the sessions on a background thread
bool releaseNow();         // FREE: drop sessions — only when the queue is empty

// ---- orchestrator hooks (other apps coordinate GPU usage through these) ----
void setHold(bool hold);   // pause/resume queue processing
bool held();

// ---- model folder management (Studio setup UI + agent) ----
std::wstring onnxDirPath();                 // ONNX model root (ini AceOnnx)
void setOnnxDir(const std::wstring& dir);   // persist ini AceOnnx
bool onnxReady(std::wstring* why);          // C++ engine ONNX set complete? why = first missing piece

// ---- compute device (GPU default, automatic CPU fallback) ----
void initCompute();   // startup: ini AceCppGpu/AceTorchLib -> kernel
void setGpu(bool on); // toggle + persist ini AceCppGpu + re-resolve provider
bool gpuWanted();     // user's toggle state
bool gpuActive();     // CUDA EP resolved for the current sessions?
std::string gpuWhy(); // fallback reason when wanted but not active
}  // namespace acecpp
