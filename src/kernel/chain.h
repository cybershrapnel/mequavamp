// MEQUAVAMP - ACE-Step native DiT chain (ONNX Runtime, GPU or CPU).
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
    std::string lyrics;        // raw lyric text (v1: must be non-empty — guarded upstream)
    std::string language = "unknown";  // vocal_language for the lyrics template
    int durationSec = 10;              // metas duration string (v1: T=250 = 10 s)
    std::wstring embedBin;             // MQEMB001 kit; default onnxDir\verify\qwen3_embed.bin
    long long seed = 1;
    int T = 250;               // latent frames = round(durationSec * 25);
                               // dynamic-T graph covers 125..15000 (5..600 s);
                               // T=375 hits a RoPE mask quirk — pre-avoided
    bool preferDynDiT = true;  // use dit/dit_dyn/ when present, else static T=250
    bool useInjectedNoise = false;  // parity testing: use noiseBin as x0 instead
    std::wstring noiseBin;     // [T,64] float32 raw, when useInjectedNoise
    std::wstring traceDir;     // debug: dump enc_h/context/per-step tensors here
    std::function<void(int pct, const std::wstring& stage)> progress;
    const std::atomic<bool>* cancel = nullptr;
};

// Fast existence checks — no ORT, no model loads. why = first missing piece.
bool chainReady(const std::wstring& onnxDir, const std::wstring& silenceBin,
                std::wstring* why);

bool runChain(const ChainParams& p, const std::wstring& outWavF32, std::wstring* err);

// Session memory policy (the kernel's "VRAM" is its ~10 GB of resident
// session weights — host RAM on the CPU EP, VRAM on the CUDA EP):
//   sessionsLoaded()  — are the graphs resident right now?
//   releaseSessions() — free them (call when the queue is empty and the
//                       FREE-ON-IDLE policy is on; next gen cold-loads).
//   preloadSessions() — load them now (background thread; RAM-CACHE policy
//                       warms them at studio open so gen #1 is fast too).
bool sessionsLoaded();
void releaseSessions();
bool preloadSessions(const std::wstring& onnxDir, std::wstring* err);

}  // namespace kernel
