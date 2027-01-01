// MEQUAVAMP - ORT session wrapper implementation.
#include "kernel/ort_session.h"
#include <mutex>
#include <atomic>
#include <string>
#include <windows.h>

namespace kernel {

namespace {
enum GpuState { GS_UNRESOLVED = 0, GS_GPU = 1, GS_CPU = 2 };
std::atomic<bool> g_useGpu{false};
std::atomic<int> g_gpuState{GS_UNRESOLVED};
std::mutex g_gpuMtx;
std::string g_gpuWhy;
std::wstring g_torchLib;
std::atomic<bool> g_torchPathDone{false};

// cublas/cudart/cudnn ship inside torch's lib dir (the ACE-Step venv); ORT
// loads the CUDA provider DLL on demand, so prepending that dir to PATH
// before the first probe is all the GPU runtime the app needs.
void ensureTorchPath() {
    bool expected = false;
    if (!g_torchPathDone.compare_exchange_strong(expected, true)) return;
    std::wstring dir;
    { std::lock_guard<std::mutex> lk(g_gpuMtx); dir = g_torchLib; }
    if (dir.empty() || GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    wchar_t cur[8192] = L"";
    DWORD n = GetEnvironmentVariableW(L"PATH", cur, 8191);
    if (n == 0 || n >= 8191) return;   // PATH unreadable - leave it alone
    SetEnvironmentVariableW(L"PATH", (dir + L";" + std::wstring(cur, n)).c_str());
}
}  // namespace

void setUseGpu(bool on) {
    std::lock_guard<std::mutex> lk(g_gpuMtx);
    g_useGpu = on;
    g_gpuState = GS_UNRESOLVED;
    g_gpuWhy.clear();
}
bool useGpu() { return g_useGpu.load(); }
bool gpuActive() { return g_gpuState.load() == GS_GPU; }
std::string gpuWhy() { std::lock_guard<std::mutex> lk(g_gpuMtx); return g_gpuWhy; }
void gpuResolutionReset() {
    std::lock_guard<std::mutex> lk(g_gpuMtx);
    g_gpuState = GS_UNRESOLVED;
    g_gpuWhy.clear();
}
void setTorchLibDir(const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(g_gpuMtx);
    g_torchLib = dir;
}

Ort::Env& ortEnv() {
    static Ort::Env* env = nullptr;
    static std::once_flag once;
    std::call_once(once, [] {
        env = new Ort::Env(ORT_LOGGING_LEVEL_WARNING, "mequavamp-ace");
    });
    return *env;
}

OrtSession::~OrtSession() = default;

bool OrtSession::load(const std::wstring& path, int intraOpThreads, std::string* err) {
    // Device resolution: the first load of a cycle probes CUDA when the user
    // wants GPU; the outcome pins every session in the cycle (all-or-nothing -
    // a running chain never mixes EPs; a mid-cycle GPU failure fails the job
    // loudly and the NEXT cycle runs clean on CPU).
    for (int attempt = 0; attempt < 2; attempt++) {
        bool wantGpu = false;
        if (g_useGpu.load()) {
            int st = g_gpuState.load();
            if (st == GS_UNRESOLVED) {
                ensureTorchPath();
                {
                    std::lock_guard<std::mutex> lk(g_gpuMtx);
                    st = g_gpuState.load();
                    if (st == GS_UNRESOLVED) g_gpuState = GS_GPU;  // tentative pin
                }
            }
            wantGpu = (g_gpuState.load() == GS_GPU);
        }
        try {
            Ort::SessionOptions so;
            so.SetExecutionMode(ORT_SEQUENTIAL);  // deterministic, predictable memory
            so.SetGraphOptimizationLevel(ORT_ENABLE_EXTENDED);
            if (intraOpThreads > 0) so.SetIntraOpNumThreads(intraOpThreads);
            if (wantGpu) {
                OrtCUDAProviderOptions cpo;  // C++ ctor fills ORT's defaults
                cpo.device_id = 0;
                so.AppendExecutionProvider_CUDA(cpo);
            }
            sess_ = std::make_unique<Ort::Session>(ortEnv(), path.c_str(), so);
            path_ = path;
            return true;
        } catch (const Ort::Exception& e) {
            if (wantGpu) {
                // provider missing / CUDA init failed / OOM: fall the whole
                // cycle back to CPU and retry once on the same session.
                std::lock_guard<std::mutex> lk(g_gpuMtx);
                g_gpuState = GS_CPU;
                g_gpuWhy = e.what();
                continue;
            }
            if (err) *err = std::string("ORT load failed: ") + e.what();
            return false;
        } catch (const std::exception& e) {
            if (err) *err = e.what();
            return false;
        }
    }
    if (err) *err = "ORT load failed";
    return false;
}
std::vector<std::string> OrtSession::inputNames() const {
    if (!sess_) return {};
    try { return sess_->GetInputNames(); } catch (...) { return {}; }
}

std::vector<std::string> OrtSession::outputNames() const {
    if (!sess_) return {};
    try { return sess_->GetOutputNames(); } catch (...) { return {}; }
}

bool OrtSession::run(const std::vector<ITensor>& ins,
                     const std::vector<std::string>& outNames,
                     std::vector<OTensor>* outs,
                     std::string* err) {
    if (!sess_) { if (err) *err = "session not loaded"; return false; }
    try {
        Ort::MemoryInfo mi = Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeCPU);
        // name storage must outlive the Run call
        std::vector<std::string> nameStore;
        nameStore.reserve(ins.size() + outNames.size());
        for (const auto& t : ins) nameStore.push_back(t.name);
        for (const auto& nm : outNames) nameStore.push_back(nm);

        std::vector<const char*> inNamePtrs(ins.size());
        std::vector<Ort::Value> inVals;
        inVals.reserve(ins.size());
        for (size_t i = 0; i < ins.size(); i++) {
            inNamePtrs[i] = nameStore[i].c_str();
            const ITensor& t = ins[i];
            size_t n = 1;
            for (auto d : t.shape) n *= (size_t)d;
            if (t.isInt64) {
                inVals.push_back(Ort::Value::CreateTensor<int64_t>(
                    mi, const_cast<int64_t*>(static_cast<const int64_t*>(t.data)),
                    n, t.shape.data(), t.shape.size()));
            } else {
                inVals.push_back(Ort::Value::CreateTensor<float>(
                    mi, const_cast<float*>(static_cast<const float*>(t.data)),
                    n, t.shape.data(), t.shape.size()));
            }
        }
        std::vector<const char*> outNamePtrs(outNames.size());
        for (size_t i = 0; i < outNames.size(); i++)
            outNamePtrs[i] = nameStore[ins.size() + i].c_str();

        std::vector<Ort::Value> res = sess_->Run(Ort::RunOptions{nullptr},
                                                 inNamePtrs.data(), inVals.data(), ins.size(),
                                                 outNamePtrs.data(), outNames.size());
        if (outs) {
            outs->clear();
            outs->reserve(res.size());
            for (auto& v : res) {
                OTensor ot;
                auto info = v.GetTensorTypeAndShapeInfo();
                ot.shape = info.GetShape();
                ot.elementType = static_cast<int>(info.GetElementType());
                size_t n = 1;
                for (auto d : ot.shape) n *= (size_t)d;
                if (ot.elementType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
                    const float* p = v.GetTensorMutableData<float>();
                    ot.f32.assign(p, p + n);
                } else if (ot.elementType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64) {
                    const int64_t* p = v.GetTensorMutableData<int64_t>();
                    ot.i64.assign(p, p + n);
                }
                outs->push_back(std::move(ot));
            }
        }
        return true;
    } catch (const Ort::Exception& e) {
        if (err) *err = std::string("ORT run failed: ") + e.what();
        return false;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

}  // namespace kernel
