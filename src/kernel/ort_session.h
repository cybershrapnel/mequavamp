// MEQUAVAMP - thin ONNX Runtime session wrapper for the ACE-Step kernel.
// Errors never throw across the boundary: load/run return false + *err.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <onnxruntime_cxx_api.h>
#include <string>
#include <vector>
#include <memory>
#include <cstdint>

namespace kernel {

// One global Ort::Env, lazily created and shared by every session.
Ort::Env& ortEnv();

struct ITensor {
    std::string name;
    bool isInt64 = false;      // false = float32
    const void* data = nullptr;
    std::vector<int64_t> shape;
};

struct OTensor {
    std::vector<float> f32;    // when elementType == FLOAT
    std::vector<int64_t> i64;  // when elementType == INT64
    std::vector<int64_t> shape;
    int elementType = 1;       // ONNX_TENSOR_ELEMENT_DATA_TYPE_*
};

class OrtSession {
public:
    OrtSession() = default;
    ~OrtSession();
    OrtSession(const OrtSession&) = delete;
    OrtSession& operator=(const OrtSession&) = delete;

    bool load(const std::wstring& path, int intraOpThreads, std::string* err);
    bool loaded() const { return sess_ != nullptr; }

    std::vector<std::string> inputNames() const;
    std::vector<std::string> outputNames() const;

    bool run(const std::vector<ITensor>& ins,
             const std::vector<std::string>& outNames,
             std::vector<OTensor>* outs,
             std::string* err);

private:
    std::unique_ptr<Ort::Session> sess_;
    std::wstring path_;
};

}  // namespace kernel
