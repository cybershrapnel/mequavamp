// MEQUAVAMP - internal C++ AceStep engine implementation.
// KERNEL PENDING: the native inference kernel (ONNX Runtime backend over the
// exported ACE-Step graphs) is being prepared separately; this file is the
// stable API the Studio/agent layer routes through. When the kernel lands it
// replaces the bodies below — call sites never change.
#include "acecpp.h"
#include "ace.h"
#include "common.h"

namespace acecpp {
namespace {

// Flip to true (and fill in the kernel) when the ONNX backend is compiled in.
constexpr bool kKernelBuilt = false;

}  // namespace

Status status() {
    Status s;
    s.available = kKernelBuilt;
    s.state = kKernelBuilt ? "idle" : "not-built";
    s.desc = kKernelBuilt ? "" : "internal C++ engine kernel not present in this build";
    return s;
}

bool available() { return kKernelBuilt; }

std::string backend() { return kKernelBuilt ? "onnxruntime-cpu" : "none"; }

bool queueGenerate(const mj::Ptr& params, const std::wstring& outPath, std::string* err) {
    (void)params;
    (void)outPath;
    if (err) *err = "internal C++ engine kernel not present in this build yet "
                    "(use engine=python, or wait for the ONNX backend)";
    return false;
}

void cancel() {}

}  // namespace acecpp
