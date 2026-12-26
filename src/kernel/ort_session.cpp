// MEQUAVAMP - ORT session wrapper implementation.
#include "kernel/ort_session.h"
#include <mutex>

namespace kernel {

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
    try {
        Ort::SessionOptions so;
        so.SetExecutionMode(ORT_SEQUENTIAL);  // deterministic, predictable memory
        so.SetGraphOptimizationLevel(ORT_ENABLE_EXTENDED);
        if (intraOpThreads > 0) so.SetIntraOpNumThreads(intraOpThreads);
        sess_ = std::make_unique<Ort::Session>(ortEnv(), path.c_str(), so);
        path_ = path;
        return true;
    } catch (const Ort::Exception& e) {
        if (err) *err = std::string("ORT load failed: ") + e.what();
        return false;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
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
