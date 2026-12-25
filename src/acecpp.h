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

}  // namespace acecpp
