// MEQUAVAMP - ACE-Step native DiT chain (ONNX Runtime, CPU).
// Port of the verified community chain (verify_chain.py — corr 0.9967 vs the
// author's published reference): tokenize -> Qwen3-Embedding -> condition
// encoder -> 8-step Euler DiT -> VAE decoder -> float32 stereo WAV
// (WAVE_FORMAT_IEEE_FLOAT, 48 kHz — the engine's fmtTag-3 path).
#pragma once
#include <string>
#include <vector>
#include <functional>
#include <atomic>

namespace kernel {

struct ChainParams {
    std::wstring onnxDir;      // root containing dit/ encoders/ vae/ tokenizer/
    std::wstring silenceBin;   // MQSIL001 kit bin: [frames,64] float32
    std::string prompt;
    std::string lyrics;        // may be empty; "[Instrumental]" for instrumental
    long long seed = 1;
    int T = 250;               // latent frames (250 = 10 s @ 25 Hz) — v1 fixed
    bool useInjectedNoise = false;  // parity testing: use noiseBin as x0 instead
    std::wstring noiseBin;     // [T,64] float32 raw, when useInjectedNoise
    std::function<void(int pct, const std::wstring& stage)> progress;
    const std::atomic<bool>* cancel = nullptr;
};

// Fast existence checks — no ORT, no model loads. why = first missing piece.
bool chainReady(const std::wstring& onnxDir, const std::wstring& silenceBin,
                std::wstring* why);

bool runChain(const ChainParams& p, const std::wstring& outWavF32, std::wstring* err);

}  // namespace kernel
